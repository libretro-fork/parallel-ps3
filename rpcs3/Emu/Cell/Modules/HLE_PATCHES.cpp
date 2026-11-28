#include "stdafx.h"
#include "Emu/IdManager.h"
#include "Emu/Cell/PPUModule.h"
#include "Utilities/Thread.h"

#include "Emu/Cell/lv2/sys_spu.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "Emu/Cell/Modules/cellSpurs.h"
#include "Emu/Memory/vm_reservation.h"
#include "edge_inflate.h"

#include "util/asm.hpp"

// SONIC THE HEDGEDOG: a fix for a race condition between SPUs and PPUs causing missing graphics (SNR is overriden when non-empty)
void WaitForSPUsToEmptySNRs(ppu_thread& ppu, u32 spu_id, u32 snr_mask)
{
	ppu.state += cpu_flag::wait;

	auto [spu, group] = lv2_spu_group::get_thread(spu_id);

	if ((!spu && spu_id != umax) || snr_mask % 4 == 0)
	{
		return;
	}

	// Wait until specified SNRs are reported empty at least once
	// Between looks: until the first busy SNR's word changes (the SPU's read of it is a store the line watch sees:
	// UMWAIT, MWAITX or WFE), else a timed wait of 100 us; where it yielded the host's thread
	const retro_atomic_64_t* busy_word = nullptr;
	u64 busy_seen = 0;

	for (bool has_busy = true; has_busy && !ppu.is_stopped();)
	{
		if (busy_word)
		{
			utils::spin_on_cacheline_once(*static_cast<const u64*>(static_cast<const void*>(busy_word)), busy_seen, 100);
		}

		has_busy = false;
		busy_word = nullptr;

		auto for_one = [&](u32, spu_thread& spu)
		{
			if (has_busy)
			{
				return;
			}

			for (auto* ch : {(snr_mask & 1) ? &spu.ch_snr1 : nullptr, (snr_mask & 2) ? &spu.ch_snr2 : nullptr})
			{
				if (!ch)
				{
					continue;
				}

				const u64 seen = ch->load();

				if (ch->get_count())
				{
					has_busy = true;
					busy_word = &ch->data;
					busy_seen = seen;
					return;
				}
			}
		};

		if (spu)
		{
			// Wait for a single SPU
			for_one(spu->id, *spu);
		}
		else
		{
			// Wait for all SPUs
			idm::select<named_thread<spu_thread>>(for_one);
		}
	}
}

// EDGE zlib's edgeZlibAddInflateQueueElement, done on the calling thread: a
// game's entry in the patch file puts this at that function's start (jumpf)
// and a return after it. The game's call asks for one segment of a compressed
// file to be decoded by a SPURS task on an SPU, which then takes 1 from a
// counter of segments and, at 0, sets an event flag the game waits on. Here
// the segment is decoded at once, from the game's buffer into the game's
// buffer (edge_inflate.c), and the counter and the flag are left as the task
// would leave them; the task is never given the segment. The arguments are
// that function's: its ninth, on the stack, is 1 for a deflated segment and 0
// for a stored one (the game passes bit 0 of the segment's flags in the
// file's table, where its files have 1 for every deflated segment)
s32 EdgeZlibInflateElement(ppu_thread& ppu, u32 /*queue*/, u32 in, u32 in_size, u32 out, u32 out_size, u32 counter, u32 event_flag, u16 bits)
{
	const u32 how = vm::read32(static_cast<u32>(ppu.gpr[1]) + 0x74);
	const u32 counter_addr = counter & ~3u;
	const bool stored = ((counter | how) & 1) == 0;

	// A segment whose buffers are not the game's to read and write is left
	// alone, as a task that faulted on it would leave it; the game is told
	// it is done all the same, so that it does not wait for ever
	if (in_size && out_size && vm::check_addr(in, vm::page_readable, in_size) && vm::check_addr(out, vm::page_writable, out_size))
	{
		edge_inflate_segment(vm::_ptr<const u8>(in), in_size, vm::_ptr<u8>(out), out_size, stored);
	}

	if (counter_addr)
	{
		if (!vm::check_addr(counter_addr, vm::page_writable, 4) || guest_atomic_fetch_add_be32(vm::_ptr<u8>(counter_addr), 0u - 1) != 1)
		{
			// Segments of this batch are still to come
			return CELL_OK;
		}
	}

	if (!event_flag || !vm::check_addr(event_flag, vm::page_writable, sizeof(CellSpursEventFlag)))
	{
		return CELL_OK;
	}

	// The flag set as the task sets it: the bits, and a PPU thread that
	// waits for them already (another thread than this one) told so through
	// the flag's event queue
	const vm::ptr<CellSpursEventFlag> flag = vm::cast(event_flag);
	bool send = false;
	u8 wait_slot = 0;
	u16 woken_with = 0;

	vm::atomic_op(flag->ctrl, [&](CellSpursEventFlag::ControlSyncVar& ctrl)
	{
		send = false;

		if (ctrl.ppuWaitMask)
		{
			const u16 relevant = (ctrl.events | bits) & ctrl.ppuWaitMask;

			if ((ctrl.ppuWaitMask & ~relevant) == 0 || ((ctrl.ppuWaitSlotAndMode & 0x0F) == CELL_SPURS_EVENT_FLAG_OR && relevant != 0))
			{
				ctrl.ppuPendingRecv = 1;
				ctrl.ppuWaitMask = 0;
				woken_with = relevant;
				wait_slot = ctrl.ppuWaitSlotAndMode >> 4;
				send = true;
			}
		}

		ctrl.events |= bits;

		if (send && flag->clearMode == CELL_SPURS_EVENT_FLAG_CLEAR_AUTO)
		{
			ctrl.events &= ~woken_with;
		}
	});

	if (send)
	{
		flag->pendingRecvTaskEvents[wait_slot] = woken_with;

		if (auto queue = idm::get_unlocked<lv2_obj, lv2_event_queue>(flag->eventQueueId))
		{
			queue->send(0, 0, 0, 0);
		}
	}

	return CELL_OK;
}

// The routine that decompresses a whole file held in memory with EDGE zlib
// (FromSoftware's Dantelion engine: Demon's Souls, Dark Souls), done on the
// calling thread: a game's entry in the patch file puts this at that
// routine's start (jumpf) and a return after it. The game's routine checks
// the file's table of segments ("EgdT": at 0x10 the size of a decoded segment,
// 64 KiB at most; the count at 0x1c and segments from 0x24 in version 0x10100,
// at 0x18 and from 0x20 otherwise; a segment is its offset in 8 octets, its
// size and whether it is deflated), makes a SPURS taskset with inflate tasks
// and their memory, queues every segment, waits for an event flag, shuts the
// taskset down, joins it and frees the memory; then it notes the decoded size
// and one of its arguments in its object and returns 1, or -0x10000 for a
// table it will not take. Here: the same checks, the segments decoded one
// after the other from the game's buffer into the game's buffer, the same two
// notes and the same answers - and no taskset. The arguments are the
// routine's: its object, where to decode to, how much, the compressed data,
// a value it only keeps, and the header in front of the table
s32 EdgeZlibInflateFile(ppu_thread&, u32 self, u32 out, u32 out_size, u32 in, u32 kept, u32 header)
{
	constexpr s32 refused = -0x10000;

	if (!header || !vm::check_addr(header + 8, vm::page_readable, 0x24))
	{
		return refused;
	}

	const u32 table = header + 8;

	if (vm::read32(table) != 0x45676454u) // "EgdT"
	{
		return refused;
	}

	const bool newer = vm::read32(table + 4) == 0x10100u;
	const u32 count = vm::read32(table + (newer ? 0x1c : 0x18));
	const u32 segment_size = vm::read32(table + 0x10);

	if (!count || !segment_size || segment_size > 0x10000 || (out & 0x7f))
	{
		return refused;
	}

	const u32 segments = table + (newer ? 0x24 : 0x20);

	if (count > 0x100000 || !vm::check_addr(segments, vm::page_readable, count * 16) || !vm::check_addr(self, vm::page_writable, 0x1c))
	{
		return refused;
	}

	u32 done = 0;

	for (u32 i = 0; i < count; i++, done += segment_size)
	{
		// The last segment is what is left of the decoded size
		if (done >= out_size)
		{
			break;
		}

		const u32 size = std::min<u32>(segment_size, out_size - done);
		const u32 from = in + static_cast<u32>(vm::read64(segments + i * 16));
		const u32 from_size = vm::read32(segments + i * 16 + 8);
		const bool stored = !(vm::read32(segments + i * 16 + 12) & 1);

		// A segment outside the game's memory is left alone, as a task that
		// faulted on it would leave it
		if (from_size && vm::check_addr(from, vm::page_readable, from_size) && vm::check_addr(out + done, vm::page_writable, size))
		{
			edge_inflate_segment(vm::_ptr<const u8>(from), from_size, vm::_ptr<u8>(out + done), size, stored);
		}
	}

	// The counter of segments still to do, which the tasks bring to 0
	if (const u32 counter = vm::read32(self + 0xc); counter && vm::check_addr(counter, vm::page_writable, 4))
	{
		vm::write32(counter, 0);
	}

	vm::write32(self + 0x18, kept);
	vm::write32(self + 0x14, out_size);
	return 1;
}

#ifdef LIBRETRO_GUEST_PROFILE
// Where a game's time goes, for a build made to measure (make GUEST_PROFILE=1;
// nothing of this is in the core otherwise). A function of the game listed
// here has its first instruction replaced by a call to GuestProfileEnter,
// which does what that instruction did, notes the time and has the function
// return to GuestProfileExit, which takes the time again and returns to the
// function's caller. Counted per function, for the game's main thread and for
// its other threads apart: the calls, the time inside (with what the function
// calls; a function inside itself counted once) and the longest single call.
// Written to the log when the game is unloaded. The current address of the
// recompiled code is not kept up to date between calls, so sampling it would
// tell nothing; this is exact, at the cost of two calls into the core a call
#include "util/tsc.hpp"
#include "util/sysinfo.hpp"

LOG_CHANNEL(guest_profile_log, "PROFILE");

extern bool ppu_form_branch_to_code(u32 entry, u32 target, bool link, bool with_toc, std::string module_name);
void GuestProfileExit(ppu_thread& ppu, ppu_opcode_t, be_t<u32>*, ppu_intrp_func*);

namespace guest_profile
{
	struct site
	{
		u32 addr;   // the function's first instruction
		u32 opcode; // that instruction: stdu r1, d(r1), mfcr r12 or li r0, n
		const char* name;
	};

	struct game
	{
		const char* hash;
		const site* sites;
		u32 count;
	};

	constexpr u32 max_sites = 32;
	constexpr u32 max_depth = 128;

	// Dark Souls: Prepare to Die Edition (EU, BLES01765)
	const site s_dark_souls[] =
	{
		{0x00479668, 0x380001F0, "characters: the world's pass over them, once a frame"},
		{0x00473360, 0x7D800026, "characters: the update loop"},
		{0x00415680, 0xF821FEB1, "characters: one character's update"},
		{0x00353EB8, 0x7D800026, "physics: one character body's step"},
		{0x0048D508, 0x380000A0, "feet on the ground (IK)"},
		{0x00ED8590, 0xF821FF01, "Lua: the interpreter (luaV_execute)"},
		{0x00EC0120, 0xF821FF21, "Lua: a full memory clear-out (luaC_collectgarbage)"},
		{0x012D0F68, 0x7D800026, "Havok: waiting for its jobs on the SPUs"},
		{0x00D3D5B0, 0xF821FF51, "picture: the flip (draw thread)"},
	};

	const game s_games[] =
	{
		{"PPU-d764d35ca136442f72228ab715a629f26994e641", s_dark_souls, static_cast<u32>(std::size(s_dark_souls))},
	};

	const site* s_sites = nullptr;
	u32 s_count = 0;

	struct site_stat
	{
		retro_atomic_64_t calls;
		retro_atomic_64_t ticks;
		retro_atomic_64_t longest;
	};

	// [0] the game's main thread, [1] every other
	site_stat s_stats[2][max_sites];
	retro_atomic_64_t s_first_tick;
	retro_atomic_64_t s_last_tick;

	struct frame
	{
		u32 site;
		u32 sp;
		u64 lr;
		u64 entered;
	};

	struct thread_frames
	{
		frame frames[max_depth];
		u32 count;
		u16 inside[max_sites];
	};

	thread_local thread_frames tl_frames{};

	// The note of a call is found again by the stack pointer the call was made with, wherever it is in the list: a
	// function left without returning (a longjmp past it, as Lua's errors are) leaves its note behind, and a game
	// that runs several stacks on one thread does not return in the order it called
	void forget(thread_frames& t, u32 at)
	{
		t.inside[t.frames[at].site]--;
		t.count--;

		for (u32 i = at; i < t.count; i++)
		{
			t.frames[i] = t.frames[i + 1];
		}
	}

	// The newest note made with this stack pointer, or max_depth
	u32 find(const thread_frames& t, u32 sp)
	{
		for (u32 i = t.count; i--;)
		{
			if (t.frames[i].sp == sp)
			{
				return i;
			}
		}

		return max_depth;
	}
}

void GuestProfileEnter(ppu_thread& ppu)
{
	using namespace guest_profile;

	auto& call = ppu.hle_func_calls_with_toc_info.back();
	const u32 sp = static_cast<u32>(ppu.gpr[1]);
	u32 index = 0;

	while (index < s_count && s_sites[index].addr != call.cia)
	{
		index++;
	}

	ensure(index < s_count);

	// What the function's first instruction did
	if (const u32 op = s_sites[index].opcode; (op & 0xFFFF0003) == 0xF8210001)
	{
		const u64 ea = ppu.gpr[1] + static_cast<s64>(static_cast<s16>(op & 0xFFFC));
		vm::write64(static_cast<u32>(ea), ppu.gpr[1]);
		ppu.gpr[1] = ea;
	}
	else if (op == 0x7D800026)
	{
		ppu.gpr[12] = ppu.cr.pack();
	}
	else
	{
		ppu.gpr[0] = static_cast<s64>(static_cast<s16>(op & 0xFFFF));
	}

	auto& t = tl_frames;

	// A note left by a call from this same place on the stack that never returned
	if (const u32 old = find(t, sp); old != max_depth)
	{
		forget(t, old);
	}

	// Where GuestProfileExit is in the game's memory: asked for now, not as the functions are given their calls,
	// which is before the core's functions have been given their places there (it is 0 until then, and a
	// function sent back to 0 is the end of the game)
	const u32 exit_addr = g_fxo->get<ppu_function_manager>().func_addr(FIND_FUNC(GuestProfileExit), true);

	if (!exit_addr)
	{
		// Nowhere to return through yet: this call is not timed
		return;
	}

	if (t.count == max_depth)
	{
		// Full of notes: the oldest is one left behind
		forget(t, 0);
	}

	frame& f = t.frames[t.count++];
	f.site = index;
	f.sp = sp;
	f.lr = call.saved_lr;
	f.entered = utils::get_tsc();
	t.inside[index]++;

	// The function returns to GuestProfileExit
	call.saved_lr = exit_addr;
}

void GuestProfileExit(ppu_thread& ppu, ppu_opcode_t, be_t<u32>*, ppu_intrp_func*)
{
	using namespace guest_profile;

	const u64 now = utils::get_tsc();
	const u32 sp = static_cast<u32>(ppu.gpr[1]);
	auto& t = tl_frames;

	const u32 at = find(t, sp);

	if (at == max_depth)
	{
		// The note of this call is gone, and with it where the function was to return to: nothing to do but stop
		fmt::throw_exception("GUEST_PROFILE: a timed function returned (sp=0x%x) with no note of its call", sp);
	}

	const frame f = t.frames[at];
	const bool outermost = t.inside[f.site] == 1;
	forget(t, at);

	if (outermost)
	{
		site_stat& st = s_stats[ppu.id == 0x1000000 ? 0 : 1][f.site];
		const s64 took = static_cast<s64>(now - f.entered);
		retro_atomic_fetch_add_64(&st.calls, 1);
		retro_atomic_fetch_add_64(&st.ticks, took);

		for (s64 longest = retro_atomic_load_acquire_64(&st.longest); took > longest && !retro_atomic_cas_64(&st.longest, longest, took);)
		{
			longest = retro_atomic_load_acquire_64(&st.longest);
		}

		if (!retro_atomic_load_acquire_64(&s_first_tick))
		{
			retro_atomic_cas_64(&s_first_tick, 0, static_cast<s64>(f.entered));
		}

		retro_atomic_store_release_64(&s_last_tick, static_cast<s64>(now));
	}

	ppu.cia = static_cast<u32>(f.lr) & ~3u;
}

// The functions of the game with this executable, if it is one listed, given their calls (as its patches are applied)
void guest_profile_install(const std::string& hash)
{
	using namespace guest_profile;

	s_sites = nullptr;
	s_count = 0;
	std::memset(static_cast<void*>(s_stats), 0, sizeof(s_stats));
	retro_atomic_store_release_64(&s_first_tick, 0);
	retro_atomic_store_release_64(&s_last_tick, 0);

	for (const game& g : s_games)
	{
		if (hash != g.hash)
		{
			continue;
		}

		s_sites = g.sites;
		s_count = g.count;

		for (u32 i = 0; i < g.count; i++)
		{
			const site& at = g.sites[i];

			if (!vm::check_addr(at.addr, vm::page_executable) || vm::read32(at.addr) != at.opcode ||
				!ppu_form_branch_to_code(at.addr, ppu_generate_id("GuestProfileEnter"), true, true, "RPCS3_HLE_LIBRARY"))
			{
				guest_profile_log.error("\"%s\" (0x%08x) could not be given its call: not timed", at.name, at.addr);
			}
		}

		guest_profile_log.always()("%u functions of %s are timed", g.count, hash);
	}
}

// What was counted, to the log (the game is unloaded)
void guest_profile_report()
{
	using namespace guest_profile;

	if (!s_count)
	{
		return;
	}

	const double per_ms = utils::get_tsc_freq() / 1000.0;
	const double span_ms = per_ms > 0 ? (retro_atomic_load_acquire_64(&s_last_tick) - retro_atomic_load_acquire_64(&s_first_tick)) / per_ms : 0;

	guest_profile_log.always()("from the first timed call to the last: %.1f s", span_ms / 1000.0);

	for (u32 kind = 0; kind < 2; kind++)
	{
		for (u32 i = 0; i < s_count; i++)
		{
			const site_stat& st = s_stats[kind][i];
			const s64 calls = retro_atomic_load_acquire_64(&st.calls);

			if (!calls || per_ms <= 0)
			{
				continue;
			}

			const double total_ms = retro_atomic_load_acquire_64(&st.ticks) / per_ms;
			guest_profile_log.always()("%s | %s | calls %lld | total %.1f ms (%.2f%% of the time) | each %.2f us | longest %.3f ms",
				kind ? "other threads" : "main thread", s_sites[i].name, static_cast<long long>(calls), total_ms,
				span_ms > 0 ? total_ms * 100.0 / span_ms : 0.0, total_ms * 1000.0 / calls, retro_atomic_load_acquire_64(&st.longest) / per_ms);
		}
	}

	s_count = 0;
}
#endif

DECLARE(ppu_module_manager::hle_patches)("RPCS3_HLE_LIBRARY", []()
{
	REG_FUNC(RPCS3_HLE_LIBRARY, WaitForSPUsToEmptySNRs);
	REG_FUNC(RPCS3_HLE_LIBRARY, EdgeZlibInflateElement);
	REG_FUNC(RPCS3_HLE_LIBRARY, EdgeZlibInflateFile);
#ifdef LIBRETRO_GUEST_PROFILE
	REG_FUNC(RPCS3_HLE_LIBRARY, GuestProfileEnter);
	REG_HIDDEN_FUNC_PURE(GuestProfileExit);
#endif
});
