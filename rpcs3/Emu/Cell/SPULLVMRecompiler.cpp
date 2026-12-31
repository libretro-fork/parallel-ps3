#include "stdafx.h"
#include "SPURecompiler.h"

#include "Emu/System.h"
#include "Emu/system_config.h"
#include "Emu/IdManager.h"
#include "Emu/Cell/timers.hpp"
#include "Emu/Cell/lv2/sys_time.h"
#include "Emu/Memory/vm_reservation.h"
#include "Emu/RSX/Core/RSXReservationLock.hpp"
#include "Emu/RSX/Common/shared_memory.h"
#include <lrc_hash.h>
#include "Utilities/JIT.h"

#include "SPUThread.h"
#include "SPUAnalyser.h"
#include "SPUInterpreter.h"
#include "spu_cg.h"
#include "spu_delay_loop.h"
#include <algorithm>
#include <span>
#include <thread>

#include "util/asm.hpp"
#include "util/v128.hpp"
#include "util/simd.hpp"
#include "util/sysinfo.hpp"
#include "util/pair_list.h"

const extern spu_decoder<spu_itype> g_spu_itype;
const extern spu_decoder<spu_iname> g_spu_iname;
const extern spu_decoder<spu_iflag> g_spu_iflag;

// What the code of SPU programs calls
struct spu_code_host
{
	union putllc16_or_0_info
	{
		enum where : u32
		{
			v_const = 0,
			v_relative = 1,
			v_reg_offs = 2,
			v_reg2 = 3,
		};

		u64 data;
		bf_t<u64, 32, 18> required_pc;
		bf_t<u64, 30, 2> type;
		bf_t<u64, 29, 1> runtime16_select;
		bf_t<u64, 28, 1> no_notify;
		bf_t<u64, 18, 8> reg;
		bf_t<u64, 0, 18> off18;
		bf_t<u64, 0, 8> reg2;
	};

	static void exec_putllc_failed(spu_thread* _spu, u32 addr)
	{
		if (const u32 raddr = _spu->raddr)
		{
			// Last check for event before we clear the reservation
			if (~_spu->load_events().events & SPU_EVENT_LR)
			{
				if (raddr == addr)
				{
					_spu->set_events(SPU_EVENT_LR);
				}
				else
				{
					_spu->get_events(SPU_EVENT_LR);
				}
			}

			_spu->raddr = 0;
		}
	}

	// PUTLLC of 16 bytes for rsx_accurate_res_access. False: not done
	static bool exec_putllc16_rsx(spu_thread* _spu, u32 ls_dst, u32 lsa, u32 eal, u32 notify)
	{
		const u32 raddr = eal;

		const v128 rdata = read_from_ptr<v128>(_spu->rdata, ls_dst % 0x80);
		const v128 to_write = _spu->_ref<const nse_t<v128>>(ls_dst);

		const auto dest = raddr | (ls_dst & 127);
		nse_t<v128>* const _dest = vm::get_super_ptr<nse_t<v128>>(dest);

		if (rdata == to_write || ((lsa ^ ls_dst) & (SPU_LS_SIZE - 128)))
		{
			vm::reservation_update(raddr);
			_spu->ch_atomic_stat.set_value(MFC_PUTLLC_SUCCESS);
			_spu->raddr = 0;
			return true;
		}

		const auto res = vm::reservation_word(eal);

		if (vm::reservation_load(res) % 128)
		{
			return false;
		}

		{
			rsx::reservation_lock rsx_lock(raddr, 128, rsx_shared_memory_locks(g_cfg.core.rsx_accurate_res_access.get(), raddr));

			// Touch memory
			utils::trigger_write_page_fault(vm::base(dest ^ (4096 / 2)));

			auto [old_res, ok] = vm::reservation_fetch_op(res, [&](u64& rval)
			{
				if (rval % 128)
				{
					return false;
				}

				rval |= 127;
				return true;
			});

			if (!ok)
			{
				return false;
			}

			if (!vm::guest_cas(*_dest, rdata, to_write))
			{
				vm::reservation_release(res, old_res);
				return false;
			}

			// Success
			vm::reservation_release(res, old_res + 128);
		}

		_spu->ch_atomic_stat.set_value(MFC_PUTLLC_SUCCESS);
		_spu->raddr = 0;

		if (notify)
		{
			retro_waitaddr_notify_all(res);
		}

		return true;
	}

	enum : u32
	{
		putllc16_silent = 1, // Nobody waits for it
		putllc16_or_0 = 2, // Maybe what is written is somewhere else, and nothing of the reservation changes
	};

	// A PUTLLC that changes 16 bytes at most, those that are at ls_dst: what putllc16_pattern makes, as a function
	static void exec_putllc16(spu_thread* _spu, u32 ls_dst, u32 how)
	{
		const u32 eal = _spu->ch_mfc_cmd.eal & -128;
		const u32 lsa = _spu->ch_mfc_cmd.lsa & 0x3ff80;

		const auto done = [&]()
		{
			if (!eal || _spu->raddr != eal)
			{
				return false;
			}

			if (g_cfg.core.rsx_accurate_res_access)
			{
				return exec_putllc16_rsx(_spu, ls_dst, lsa, eal, !(how & putllc16_silent));
			}

			const auto res = vm::reservation_word(eal);
			const u64 rtime = _spu->rtime;
			const u32 diff = ls_dst - lsa;

			if (how & putllc16_or_0 && diff >= 128)
			{
				return vm::reservation_cas(res, rtime, rtime + 128);
			}

			const v128 rdata = read_from_ptr<v128>(_spu->rdata, diff & 0x70);
			const v128 to_write = _spu->_ref<const nse_t<v128>>(ls_dst);

			// Touch memory (on the opposite side of the page)
			utils::trigger_write_page_fault(vm::base(eal ^ (4096 / 2)));

			// Lock reservation
			if (!vm::reservation_cas(res, rtime, rtime | 127))
			{
				return false;
			}

			if (!vm::guest_cas(*vm::get_super_ptr<nse_t<v128>>(eal + diff), rdata, to_write))
			{
				vm::reservation_release(res, rtime);
				return false;
			}

			vm::reservation_release(res, rtime + 128);

			if (!(how & putllc16_silent) && rdata != to_write)
			{
				retro_waitaddr_notify_all(res);
			}

			return true;
		}();

		if (done)
		{
			_spu->ch_atomic_stat.set_value(MFC_PUTLLC_SUCCESS);
			_spu->raddr = 0;
		}
		else
		{
			exec_putllc_failed(_spu, eal);
			_spu->ch_atomic_stat.set_value(MFC_PUTLLC_FAILURE);
		}
	}

	static bool exec_check_state(spu_thread* _spu)
	{
		return _spu->check_state();
	}

	[[noreturn]] static void exec_unk(spu_thread*, u32 op)
	{
		fmt::throw_exception("Unknown/Illegal instruction (0x%08x)", op);
	}

	static void exec_stop(spu_thread* _spu, u32 code)
	{
		if (!_spu->stop_and_signal(code) || _spu->state & cpu_flag::again)
		{
			spu_runtime::g_escape(_spu);
		}

		if (_spu->test_stopped())
		{
			_spu->pc += 4;
			spu_runtime::g_escape(_spu);
		}
	}

	static u32 exec_rdch(spu_thread* _spu, u32 ch)
	{
		const s64 result = _spu->get_ch_value(ch);

		if (result < 0 || _spu->state & cpu_flag::again)
		{
			spu_runtime::g_escape(_spu);
		}

		static_cast<void>(_spu->test_stopped());
		return static_cast<u32>(result & 0xffffffff);
	}

	static u32 exec_read_in_mbox(spu_thread* _spu)
	{
		// TODO
		return exec_rdch(_spu, SPU_RdInMbox);
	}

	static u32 exec_read_dec(spu_thread* _spu)
	{
		const u32 res = _spu->read_dec().first;

		if (res > 1500 && g_cfg.core.spu_loop_detection)
		{
			// Marked as waiting and checked, as before, with no host yield between
			_spu->state += cpu_flag::wait;
			static_cast<void>(_spu->test_stopped());
		}

		return res;
	}

	// The decrementer, for a loop that only waits until it has gone down by @enough from @base (spu_delay_loop.h).
	// Given back when that may be so, or sooner: the loop looks for itself
	static u32 exec_read_dec_delay(spu_thread* _spu, u32 base, u32 enough)
	{
		const u32 res = exec_read_dec(_spu);
		const u32 passed = base - res;

		if (passed >= enough || _spu->is_dec_frozen)
		{
			return res;
		}

		if (u32 word; libretro_guest_clock_stands(word))
		{
			// The guest's time stands still until retro_run grants a frame: nothing ends the loop before
			const auto old = +_spu->state;

			if (!(old - cpu_flag::wait))
			{
				_spu->state += cpu_flag::wait;

				thread_ctrl::wait_on_custom<2>([&](retro_waitaddr_t* list)
				{
					list[0] = thread_ctrl::waitaddr(_spu->state, old + cpu_flag::wait);
					list[1] = {libretro_guest_clock_word(), word};
				});
			}

			static_cast<void>(_spu->test_stopped());
			return _spu->read_dec().first;
		}

#if defined(ARCH_X64)
		static const bool can_watch = utils::has_waitpkg() || utils::has_waitx();

		if (can_watch)
		{
			// At rest for what is left of it, less what it takes to go on: UMWAIT or MWAITX, on the word the next
			// frame changes. No longer than 50 us at once, for a thread that wants this one to stop
			if (const u64 left = libretro_timebase_wait_as_host(enough - passed); left > 2)
			{
				const auto& clock = *static_cast<const u32*>(libretro_guest_clock_word());
				utils::spin_on_cacheline_once(clock, static_cast<u32>(retro_atomic_load_acquire_int(static_cast<retro_atomic_int_t*>(const_cast<void*>(libretro_guest_clock_word())))), std::min<u64>(left - 1, 50));
				return _spu->read_dec().first;
			}
		}
#endif

		return res;
	}

	static u32 exec_read_events(spu_thread* _spu)
	{
		// TODO
		return exec_rdch(_spu, SPU_RdEventStat);
	}

	static u32 exec_rchcnt(spu_thread* _spu, u32 ch)
	{
		return _spu->get_ch_count(ch);
	}

	static u32 exec_get_events(spu_thread* _spu, u32 mask)
	{
		return _spu->get_events(mask).count;
	}

	static u32 exec_wait_channel(spu_thread* _spu, spu_channel* ch, u32 is_read)
	{
		if (is_read)
		{
			ch->pop_wait(*_spu, false);
		}
		else
		{
			ch->push_wait(*_spu, 0, false);
		}

		return ch->get_count();
	}

	static u32 exec_wait_in_mbox(spu_thread* _spu, spu_channel_4_t* ch)
	{
		return ch->pop_wait(*_spu, false), ch->get_count();
	}

	static void exec_wrch(spu_thread* _spu, u32 ch, u32 value)
	{
		if (!_spu->set_ch_value(ch, value) || _spu->state & cpu_flag::again)
		{
			spu_runtime::g_escape(_spu);
		}

		static_cast<void>(_spu->test_stopped());
	}

	static void exec_list_unstall(spu_thread* _spu, u32 tag)
	{
		for (u32 i = 0; i < _spu->mfc_size; i++)
		{
			if (_spu->mfc_queue[i].tag == (tag | 0x80))
			{
				_spu->mfc_queue[i].tag &= 0x7f;
			}
		}

		_spu->do_mfc();
	}

	template <bool Saveable>
	static void exec_mfc_cmd(spu_thread* _spu)
	{
		if constexpr (!Saveable)
		{
			_spu->unsavable = true;
		}

		if (!_spu->process_mfc_cmd() || _spu->state & cpu_flag::again)
		{
			fmt::throw_exception("exec_mfc_cmd(): Should not abort!");
		}

		static_cast<void>(_spu->test_stopped());

		if constexpr (!Saveable)
		{
			_spu->unsavable = false;
		}
	}

	static void exec_memcpy(u8* dst, const u8* src, u32 size)
	{
		std::memcpy(dst, src, size);
	}

	// TODO
	static u32 exec_check_interrupts(spu_thread* _spu, u32 addr)
	{
		_spu->set_interrupt_status(true);

		if (_spu->load_events().count)
		{
			_spu->interrupts_enabled = false;
			_spu->srr0 = addr;

			// Test for BR/BRA instructions (they are equivalent at zero pc)
			const u32 br = _spu->_ref<const u32>(0);

			if ((br & 0xfd80007f) == 0x30000000)
			{
				return (br >> 5) & 0x3fffc;
			}

			return 0;
		}

		return addr;
	}
};

// SPU programs as the processor's own code, by the core's own code generator (spu_cg.h)
class spu_code_recompiler final : public spu_recompiler_base, private spu_code_host
{
	// Where the code goes. What it calls is asked for as it is put there
	jit_compiler m_jit{[this](std::string_view name) { return find_place(name); }, false};

	// (their memory is kept from one program to the next)
	jit_maker m_maker;
	std::unique_ptr<spu_cg, decltype(&spu_cg_free)> m_program{ensure(spu_cg_new()), &spu_cg_free};
	spu_cg_input m_input{};

	// The program's name, and what the profiler has for it
	std::string m_hash;
	std::string m_chunk_name;

public:
	virtual void init() override
	{
		if (m_spurt)
		{
			return;
		}

		m_spurt = &g_fxo->get<spu_runtime>();

		spu_cg_input& in = m_input;
		in.has = jit_compiler::features();
		in.flags = (in.has & CG_HAS_FMA ? SPU_CG_FMA : 0) | (utils::has_avx() ? SPU_CG_AVX : 0) | (in.has & CG_HAS_AVX512 ? SPU_CG_AVX512 : 0)
			| (utils::has_avx512_icl() ? SPU_CG_AVX512_ICL : 0) | (in.has & CG_HAS_GFNI ? SPU_CG_GFNI : 0) | (in.has & (CG_HAS_VNNI | CG_HAS_AVXVNNI) ? SPU_CG_VNNI : 0)
			| (utils::has_fast_vperm2b() ? SPU_CG_FAST_PERMB2 : 0)
			| (g_cfg.core.use_accurate_dfma ? SPU_CG_EXACT_DFMA : 0)
			| (g_cfg.core.precise_spu_verification ? SPU_CG_EXACT_CHECK : 0)
			| (g_cfg.core.spu_accurate_dma ? SPU_CG_EXACT_DMA : 0)
			| (g_cfg.savestate.compatible_mode ? SPU_CG_SAVE_ANYWHERE : 0)
			| (g_cfg.core.spu_block_size != spu_block_size_type::safe ? SPU_CG_WHOLE : 0)
			| (g_cfg.core.spu_xfloat_accuracy == xfloat_accuracy::relaxed ? SPU_CG_LOOSE | SPU_CG_RELAXED : g_cfg.core.spu_xfloat_accuracy == xfloat_accuracy::inaccurate ? SPU_CG_LOOSE :
				g_cfg.core.spu_xfloat_accuracy == xfloat_accuracy::accurate ? SPU_CG_ACCURATE : 0)
			| (g_cfg.core.spu_verification ? 0 : SPU_CG_UNCHECKED)
			| (g_cfg.core.spu_prof || g_cfg.core.spu_debug ? SPU_CG_SAYS_WHERE : 0)
			| (g_cfg.core.mfc_debug ? SPU_CG_ASKS_DMA : 0);

		in.at[SPU_CG_AT_PC] = ::offset32(&spu_thread::pc);
		in.at[SPU_CG_AT_STATE] = ::offset32(&spu_thread::state);
		in.at[SPU_CG_AT_COUNTER] = ::offset32(&spu_thread::block_counter);
		in.at[SPU_CG_AT_MIRROR] = ::offset32(&spu_thread::stack_mirror);
		in.at[SPU_CG_AT_FAILURE] = ::offset32(&spu_thread::block_failure);
		in.at[SPU_CG_AT_GPR] = ::offset32(&spu_thread::gpr);
		in.at[SPU_CG_AT_UNSAVABLE] = ::offset32(&spu_thread::unsavable);
		in.at[SPU_CG_AT_MEMORY] = ::offset32(&spu_thread::memory_base_addr);
		in.at[SPU_CG_AT_MFC_CMD] = ::offset32(&spu_thread::ch_mfc_cmd, &spu_mfc_cmd::cmd);
		in.at[SPU_CG_AT_MFC_TAG] = ::offset32(&spu_thread::ch_mfc_cmd, &spu_mfc_cmd::tag);
		in.at[SPU_CG_AT_MFC_SIZE] = ::offset32(&spu_thread::ch_mfc_cmd, &spu_mfc_cmd::size);
		in.at[SPU_CG_AT_MFC_LSA] = ::offset32(&spu_thread::ch_mfc_cmd, &spu_mfc_cmd::lsa);
		in.at[SPU_CG_AT_MFC_EAL] = ::offset32(&spu_thread::ch_mfc_cmd, &spu_mfc_cmd::eal);
		in.at[SPU_CG_AT_QUEUED] = ::offset32(&spu_thread::mfc_size);
		in.at[SPU_CG_AT_QUEUE] = ::offset32(&spu_thread::mfc_queue);
		in.at[SPU_CG_AT_FENCE] = ::offset32(&spu_thread::mfc_fence);
		in.at[SPU_CG_AT_BARRIER] = ::offset32(&spu_thread::mfc_barrier);
		in.at[SPU_CG_AT_LAST_FADDR] = ::offset32(&spu_thread::last_faddr);
		in.at[SPU_CG_AT_SRR0] = ::offset32(&spu_thread::srr0);
		in.at[SPU_CG_AT_TAG_STAT] = ::offset32(&spu_thread::ch_tag_stat);
		in.at[SPU_CG_AT_TAG_MASK] = ::offset32(&spu_thread::ch_tag_mask);
		in.at[SPU_CG_AT_TAG_UPD] = ::offset32(&spu_thread::ch_tag_upd);
		in.at[SPU_CG_AT_ATOMIC_STAT] = ::offset32(&spu_thread::ch_atomic_stat);
		in.at[SPU_CG_AT_STALL_STAT] = ::offset32(&spu_thread::ch_stall_stat);
		in.at[SPU_CG_AT_STALL_MASK] = ::offset32(&spu_thread::ch_stall_mask);
		in.at[SPU_CG_AT_SNR1] = ::offset32(&spu_thread::ch_snr1);
		in.at[SPU_CG_AT_SNR2] = ::offset32(&spu_thread::ch_snr2);
		in.at[SPU_CG_AT_IN_MBOX] = ::offset32(&spu_thread::ch_in_mbox);
		in.at[SPU_CG_AT_OUT_MBOX] = ::offset32(&spu_thread::ch_out_mbox);
		in.at[SPU_CG_AT_OUT_INTR_MBOX] = ::offset32(&spu_thread::ch_out_intr_mbox);
		in.at[SPU_CG_AT_EVENTS] = ::offset32(&spu_thread::ch_events);
		in.at[SPU_CG_AT_INTERRUPTS] = ::offset32(&spu_thread::interrupts_enabled);
		in.at[SPU_CG_AT_THREAD_TYPE] = ::offset32(&spu_thread::thread_type);
		in.at[SPU_CG_AT_DEC_START] = ::offset32(&spu_thread::ch_dec_start_timestamp);
		in.at[SPU_CG_AT_DEC_VALUE] = ::offset32(&spu_thread::ch_dec_value);
		in.at[SPU_CG_AT_DEC_FROZEN] = ::offset32(&spu_thread::is_dec_frozen);
		in.at[SPU_CG_AT_WHERE] = ::offset32(&spu_thread::block_hash);
		static_assert(spu_channel::off_count == 63);

		in.command_size = sizeof(spu_mfc_cmd);
		in.cmd_tag = ::offset32(&spu_mfc_cmd::tag);
		in.cmd_size = ::offset32(&spu_mfc_cmd::size);
		in.cmd_lsa = ::offset32(&spu_mfc_cmd::lsa);
		in.cmd_eal = ::offset32(&spu_mfc_cmd::eal);
		in.lut_frest = spu_frest_fraction_lut;
		in.lut_frsqest = spu_frsqest_fraction_lut;

		// What the analyser found, as it has it
		in.user = this;
		in.block = [](void* user, u32 addr, spu_cg_info* info) -> int
		{
			const auto self = static_cast<spu_code_recompiler*>(user);
			const auto found = self->m_bbs.find(addr);

			if (found == self->m_bbs.end())
			{
				return 0;
			}

			const auto& bb = found->second;
			static_assert(s_reg_max == SPU_CG_REGS && s_reg_mfc_eal == SPU_CG_EAL && s_reg_mfc_lsa == SPU_CG_LSA && s_reg_mfc_tag == SPU_CG_TAG && s_reg_mfc_size == SPU_CG_SIZE);
			info->inf_preds = bb.preds.data();
			info->preds_count = ::size32(bb.preds);
			info->inf_origin = bb.reg_origin.data();
			return 1;
		};
		in.begins = [](void* user, u32 addr) -> int
		{
			const auto self = static_cast<spu_code_recompiler*>(user);
			return addr < SPU_LS_SIZE ? (self->m_block_info[addr / 4] ? 1 : 0) | (self->m_entry_info[addr / 4] ? 2 : 0) : 0;
		};
		in.leads = [](void* user, u32 addr, u32 pos) -> int
		{
			const auto self = static_cast<spu_code_recompiler*>(user);
			const auto found = self->m_preds.find(addr);
			return found != self->m_preds.end() && std::find(found->second.begin(), found->second.end(), pos) != found->second.end();
		};
		in.targets = [](void* user, u32 pos, const u32** to) -> u32
		{
			const auto self = static_cast<spu_code_recompiler*>(user);
			const auto found = self->m_targets.find(pos);

			if (found == self->m_targets.end() || found->second.empty())
			{
				return 0;
			}

			*to = &found->second[0];
			return ::size32(found->second);
		};
		in.pattern = [](void* user, u32 pos, spu_cg_writes* writes) -> int
		{
			const auto self = static_cast<spu_code_recompiler*>(user);
			const u32 at = pos - self->m_input.lower;

			switch (self->m_inst_attrs[at / 4])
			{
			case inst_attr::none: return SPU_CG_NOTHING;
			case inst_attr::rchcnt_loop: return SPU_CG_WAITS;
			case inst_attr::putllc16:
			{
				const auto info = std::bit_cast<putllc16_or_0_info>(self->m_patterns.at(at).info);

				static_assert(putllc16_or_0_info::v_const == +SPU_CG_THERE && putllc16_or_0_info::v_relative == +SPU_CG_FROM_PC && putllc16_or_0_info::v_reg_offs == +SPU_CG_FROM_REG);
				writes->wr_where = static_cast<u32>(info.type);
				writes->wr_offset = static_cast<u32>(info.off18);
				writes->wr_reg = static_cast<u32>(info.reg);
				writes->wr_reg2 = static_cast<u32>(info.reg2);
				writes->wr_only_at = info.type == putllc16_or_0_info::v_relative && info.required_pc != SPU_LS_SIZE ? static_cast<u32>(info.required_pc) : 0;
				writes->wr_info = (info.no_notify ? putllc16_silent : 0) | (info.runtime16_select ? putllc16_or_0 : 0);
				return SPU_CG_WRITES_16;
			}
			default: return SPU_CG_NOT_HERE;
			}
		};
	}

	u64 find_place(std::string_view name) const
	{
		for (u32 i = 0; i < SPU_CG_HOST_COUNT; i++)
		{
			if (name == spu_cg_host_names[i])
			{
				return host_place(i);
			}
		}

		// Another program, once it is known which: "-pp-" and a number after this one's name
		if (name.starts_with(m_hash) && name.substr(m_hash.size()).starts_with("-pp-"))
		{
			return reinterpret_cast<u64>(m_spurt->make_branch_patchpoint());
		}

		return 0;
	}

	// Where what it calls is
	static u64 host_place(u32 host)
	{
		switch (host)
		{
		case SPU_CG_ESCAPE: return reinterpret_cast<u64>(spu_runtime::g_escape);
		case SPU_CG_DISPATCH: return reinterpret_cast<u64>(spu_runtime::tr_dispatch);
		case SPU_CG_DISPATCHER: return reinterpret_cast<u64>(spu_runtime::tr_all);
		case SPU_CG_CHECK_STATE: return reinterpret_cast<u64>(&exec_check_state);
		case SPU_CG_SYSCALL: return reinterpret_cast<u64>(&exec_stop);
		case SPU_CG_UNKNOWN: return reinterpret_cast<u64>(&exec_unk);
		case SPU_CG_READ_CHANNEL: return reinterpret_cast<u64>(&exec_rdch);
		case SPU_CG_READ_IN_MBOX: return reinterpret_cast<u64>(&exec_read_in_mbox);
		case SPU_CG_READ_DEC: return reinterpret_cast<u64>(&exec_read_dec);
		case SPU_CG_READ_DEC_DELAY: return reinterpret_cast<u64>(&exec_read_dec_delay);
		case SPU_CG_READ_EVENTS: return reinterpret_cast<u64>(&exec_read_events);
		case SPU_CG_READ_COUNT: return reinterpret_cast<u64>(&exec_rchcnt);
		case SPU_CG_GET_EVENTS: return reinterpret_cast<u64>(&exec_get_events);
		case SPU_CG_WRITE_CHANNEL: return reinterpret_cast<u64>(&exec_wrch);
		case SPU_CG_LIST_UNSTALL: return reinterpret_cast<u64>(&exec_list_unstall);
		case SPU_CG_MFC_CMD: return reinterpret_cast<u64>(&exec_mfc_cmd<false>);
		case SPU_CG_MFC_CMD_SAVEABLE: return reinterpret_cast<u64>(&exec_mfc_cmd<true>);
		case SPU_CG_MEMCPY: return reinterpret_cast<u64>(&exec_memcpy);
		case SPU_CG_TIME: return reinterpret_cast<u64>(&get_timebased_time);
		case SPU_CG_CHECK_INTERRUPTS: return reinterpret_cast<u64>(&exec_check_interrupts);
		case SPU_CG_WAIT_CHANNEL: return reinterpret_cast<u64>(&exec_wait_channel);
		case SPU_CG_WAIT_IN_MBOX: return reinterpret_cast<u64>(&exec_wait_in_mbox);
		case SPU_CG_PUTLLC16: return reinterpret_cast<u64>(&exec_putllc16);
		case SPU_CG_FMA_F64: return reinterpret_cast<u64>(static_cast<double (*)(double, double, double)>(&::fma));
		case SPU_CG_CODE_BASE: return reinterpret_cast<u64>(jit_runtime::alloc(0, 0));
		default: fmt::throw_exception("Unknown function (%u)", host);
		}
	}

	// Makes the program's code and puts it where it is to run
	bool make(const spu_program& func)
	{
		spu_cg& program = *m_program;
		m_maker.begin();

		m_chunk_name = fmt::format("%s", fmt::base57(be_t<u64>{m_hash_start}));
		m_input.code = func.data.data();
		m_input.code_count = ::size32(func.data);
		m_input.lower = func.lower_bound;
		m_input.entry = func.entry_point;
		m_input.name = m_hash.data();
		m_input.name_length = m_hash.size();
		m_input.chunk_name = m_chunk_name.data();
		m_input.chunk_name_length = m_chunk_name.size();
		m_input.where[0] = static_cast<u32>(m_hash_start & -65536);
		m_input.where[1] = static_cast<u32>(m_hash_start >> 32);

		if (!spu_cg_translate(&program, &m_maker.object(), &m_input))
		{
			return false;
		}

		for (u32 i = 0; i < spu_cg_count(&program); i++)
		{
			u32 symbol = 0;
			int inside = 0;

			// (the names are the object's already, and who is not to be seen by others is known there)
			if (cg_function& f = *spu_cg_function(&program, i, &symbol, &inside); !m_maker.compile(f, symbol))
			{
				return false;
			}
		}

		if (!m_jit.add(m_maker.take()))
		{
			return false;
		}

		m_jit.fin();
		return true;
	}

	void put_in_file(spu_cache& cache, const spu_program& func)
	{
		if (m_at_once)
		{
			write_later(func);
			return;
		}

		cache.add(func);
	}

	virtual spu_function_t compile(spu_program&& _func) override
	{
		if (_func.data.empty())
		{
			return nullptr;
		}

		const u32 start0 = _func.entry_point;
		const auto add_loc = m_spurt->add_empty(std::move(_func));

		if (!add_loc)
		{
			return nullptr;
		}

		const spu_program& func = add_loc->data;

		if (func.entry_point != start0)
		{
			// Wait for the duplicate
			return add_loc->wait_compiled();
		}

		// Six SPUs can come to the same program at once
		if (const spu_function_t fn = add_loc->get_compiled())
		{
			return fn;
		}

		if (!spu_item::take_once(add_loc->claimed))
		{
			return add_loc->wait_compiled();
		}

		const usz func_size = func.data.size();
		auto& cache = g_fxo->get<spu_cache>();
		bool add_to_file = false;

		if (cache && g_cfg.core.spu_cache && spu_item::take_once(add_loc->cached))
		{
			add_to_file = true;

			if (g_cfg.core.spu_debug)
			{
				add_to_file = false;
				cache.add(func);
				spu_log.success("New SPU block detected (size=%u)", func_size);
			}
		}

		{
			sha1_state ctx;
			u8 output[20];

			sha1_stream_init(&ctx);
			sha1_stream_update(&ctx, reinterpret_cast<const u8*>(func.data.data()), func.data.size() * 4);
			sha1_stream_final(&ctx, output);

			m_hash.clear();
			fmt::append(m_hash, "__spu-0x%05x-%s", func.entry_point, fmt::base57(output));

			be_t<u64> hash_start;
			std::memcpy(&hash_start, output, sizeof(hash_start));
			m_hash_start = hash_start;
		}

		spu_log.notice("Building function 0x%x... (size %u, %s)", func.entry_point, func.data.size(), m_hash);

		if (g_cfg.core.spu_debug && spu_item::take_once(add_loc->logged))
		{
			std::string text;
			this->dump(func, text);

			if (!fs::write_file(m_spurt->get_cache_path() + "spu.log", fs::write + fs::append, text))
			{
				// Fallback: write to main log
				spu_log.notice("Function %s dump:\n%s", m_hash, text);
			}
		}

		if (make(func))
		{
			const spu_function_t fn = reinterpret_cast<spu_function_t>(ensure(m_jit.get(m_hash)));

			// Install unconditionally, possibly replacing existing one from spu_fast
			add_loc->set_compiled(fn);
			add_loc->notify_compiled();

			// Rebuild trampoline if necessary
			const bool rebuilt = m_spurt->rebuild_ubertrampoline(func.data[0]);

			if (cache && add_to_file)
			{
				put_in_file(cache, func);
			}

			if (!rebuilt)
			{
				return nullptr;
			}

			spu_log.success("New SPU block compiled successfully (size=%u)", func_size);
			return fn;
		}

		fmt::throw_exception("Failed to compile the SPU program %s", m_hash);
	}
};

std::unique_ptr<spu_recompiler_base> spu_recompiler_base::make_recompiler()
{
	return std::make_unique<spu_code_recompiler>();
}
