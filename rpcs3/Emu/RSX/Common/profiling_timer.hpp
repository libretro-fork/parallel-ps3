#pragma once

#include <util/types.hpp>
#include "Emu/Cell/timers.hpp"

// overlay_perf_metrics.cpp: one look at where every SPU thread is, for the performance overlay
extern void rsx_look_at_spu_threads();
extern void rsx_forget_spu_threads();

namespace rsx
{
	struct profiling_timer
	{
		// What start() does, in one byte so that it is one test where neither is wanted: timing (the debug overlay's
		// figures), and looking at the SPU threads (the performance overlay's "where SPU time goes": the renderer
		// starts this timer several times a draw, so the looks are spread over the frame's drawing)
		enum : u8
		{
			timing = 1,
			looking = 2,
		};

		u8 mode = 0;
		u64 last;

		profiling_timer() = default;

		void start()
		{
			if (mode) [[unlikely]]
			{
				if (mode & timing)
				{
					last = get_system_time();
				}

				if (mode & looking)
				{
					rsx_look_at_spu_threads();
				}
			}
		}

		s64 duration()
		{
			if (!(mode & timing)) [[likely]]
			{
				return 0ll;
			}

			auto old = last;
			last = get_system_time();
			return static_cast<s64>(last - old);
		}
	};
}
