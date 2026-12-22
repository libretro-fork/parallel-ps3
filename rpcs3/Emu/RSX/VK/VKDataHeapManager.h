#pragma once

#include <util/types.hpp>
#include "Emu/RSX/Common/simple_array.hpp"

namespace vk
{
	class data_heap;

	namespace data_heap_manager
	{
		struct managed_heap_position_t
		{
			const vk::data_heap* heap;
			s64 position;
		};

		using managed_heap_snapshot_t = rsx::simple_array<managed_heap_position_t>;

		// Submit ring buffer for management
		void register_ring_buffer(vk::data_heap& heap);

		// Bulk registration
		void register_ring_buffers(std::initializer_list<std::reference_wrapper<vk::data_heap>> heaps);

		// Capture managed ring buffers snapshot at current time, into one whose memory is used again
		void get_heap_snapshot(managed_heap_snapshot_t& snapshot);

		// Synchronize heap with snapshot
		void restore_snapshot(const managed_heap_snapshot_t& snapshot);

		// Reset all managed heap allocations
		void reset_heap_allocations();

		// Cleanup
		void reset();

		// Retrieve as list
		rsx::simple_array<vk::data_heap*> to_list();
	}
}
