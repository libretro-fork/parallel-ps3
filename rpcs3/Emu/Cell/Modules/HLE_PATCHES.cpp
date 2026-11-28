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

// A big copy of memory, done by the host: a game's entry in the patch file calls this (jumpf) where the game would
// hand the copy to an SPU. Dark Souls' own copy routine for its graphics data makes a SPURS task for every copy of
// 16 KiB or more whose two ends are aligned alike - the task moves the data by DMA - and waits for an event flag.
// The areas may not overlap for the game's routine; here it would not matter. Returns where it copied to, as the
// game's memcpy does
u32 GuestMemoryCopy(u32 dst, u32 src, u32 size)
{
	std::memmove(vm::_ptr<u8>(dst), vm::_ptr<const u8>(src), size);
	return dst;
}

DECLARE(ppu_module_manager::hle_patches)("RPCS3_HLE_LIBRARY", []()
{
	REG_FUNC(RPCS3_HLE_LIBRARY, WaitForSPUsToEmptySNRs);
	REG_FUNC(RPCS3_HLE_LIBRARY, EdgeZlibInflateElement);
	REG_FUNC(RPCS3_HLE_LIBRARY, EdgeZlibInflateFile);
	REG_FUNC(RPCS3_HLE_LIBRARY, GuestMemoryCopy);
});
