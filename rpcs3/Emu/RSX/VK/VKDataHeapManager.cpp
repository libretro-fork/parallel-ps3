#include "stdafx.h"
#include "VKDataHeapManager.h"

#include "vkutils/data_heap.h"
#include <unordered_set>

namespace vk::data_heap_manager
{
	std::unordered_set<vk::data_heap*> g_managed_heaps;

	rsx::simple_array<vk::data_heap*> to_list()
	{
		rsx::simple_array<vk::data_heap*> result;
		result.resize(::size32(g_managed_heaps));
		std::copy(g_managed_heaps.begin(), g_managed_heaps.end(), result.begin());
		return result;
	}

	void register_ring_buffer(vk::data_heap& heap)
	{
		g_managed_heaps.insert(&heap);
	}

	void register_ring_buffers(std::initializer_list<std::reference_wrapper<vk::data_heap>> heaps)
	{
		for (auto&& heap : heaps)
		{
			register_ring_buffer(heap);
		}
	}

	void get_heap_snapshot(managed_heap_snapshot_t& snapshot)
	{
		snapshot.clear();
		for (auto& heap : g_managed_heaps)
		{
			snapshot.push_back(managed_heap_position_t{ heap, static_cast<s64>(heap->get_current_put_pos_minus_one()) });
		}
	}

	void restore_snapshot(const managed_heap_snapshot_t& snapshot)
	{
		for (auto& heap : g_managed_heaps)
		{
			// A dozen of them
			const auto found = std::find_if(snapshot.begin(), snapshot.end(), [&](const auto& entry) { return entry.heap == heap; });
			if (found == snapshot.end())
			{
				continue;
			}

			heap->set_get_pos(found->position);
			heap->notify();
		}
	}

	void reset_heap_allocations()
	{
		for (auto& heap : g_managed_heaps)
		{
			heap->reset_allocation_stats();
		}
	}

	void reset()
	{
		for (auto& heap : g_managed_heaps)
		{
			heap->destroy();
		}

		g_managed_heaps.clear();
	}
}
