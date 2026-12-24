#pragma once

#include "util/types.hpp"
#include "util/vm.hpp"
#include "StrFmt.h"
#include "range_list.h"
#include <algorithm>

namespace utils
{
	class address_range_vector32;

	/**
	 * Helpers
	 */
	template <typename T>
	T page_start(T addr)
	{
		return addr & ~static_cast<T>(get_page_size() - 1);
	}

	template <typename T>
	static inline T next_page(T addr)
	{
		return page_start(addr) + static_cast<T>(get_page_size());
	}

	template <typename T>
	static inline T page_end(T addr)
	{
		return next_page(addr) - 1;
	}

	template <typename T>
	static inline T is_page_aligned(T val)
	{
		return (val & static_cast<T>(get_page_size() - 1)) == 0;
	}


	/**
	 * Address Range utility class
	 */
	template <typename T>
	class address_range
	{
	public:
		T start = umax; // First address in range
		T end = 0; // Last address

		using signed_type_t = std::make_signed<T>::type;

	private:
		// Helper constexprs
		static constexpr inline bool range_overlaps(T start1, T end1, T start2, T end2)
		{
			return (start1 <= end2 && start2 <= end1);
		}

		static constexpr inline bool address_overlaps(T address, T start, T end)
		{
			return (start <= address && address <= end);
		}

		static constexpr inline bool range_inside_range(T start1, T end1, T start2, T end2)
		{
			return (start1 >= start2 && end1 <= end2);
		}

		constexpr address_range(T _start, T _end) : start(_start), end(_end) {}

	public:
		// Constructors
		constexpr address_range() = default;

		static constexpr address_range start_length(T _start, T _length)
		{
			if (!_length)
			{
				return {};
			}

			const T _end = static_cast<T>(_start + _length - 1);
			return {_start, _end};
		}

		static constexpr address_range start_end(T _start, T _end)
		{
			return {_start, _end};
		}

		// Length
		T length() const
		{
			AUDIT(valid());
			return end - start + 1;
		}

		void set_length(const T new_length)
		{
			end = start + new_length - 1;
			ensure(valid());
		}

		T next_address() const
		{
			return end + 1;
		}

		T prev_address() const
		{
			return start - 1;
		}

		// Overlapping checks
		bool overlaps(const address_range<T>& other) const
		{
			AUDIT(valid() && other.valid());
			return range_overlaps(start, end, other.start, other.end);
		}

		bool overlaps(const T addr) const
		{
			AUDIT(valid());
			return address_overlaps(addr, start, end);
		}

		bool inside(const address_range<T>& other) const
		{
			AUDIT(valid() && other.valid());
			return range_inside_range(start, end, other.start, other.end);
		}

		inline bool inside(const address_range_vector32& vec) const;
		inline bool overlaps(const address_range_vector32& vec) const;

		bool touches(const address_range<T>& other) const
		{
			AUDIT(valid() && other.valid());
			// returns true if there is overlap, or if sections are side-by-side
			return overlaps(other) || other.start == next_address() || other.end == prev_address();
		}

		// Utilities
		signed_type_t signed_distance(const address_range<T>& other) const
		{
			if (touches(other))
			{
				return 0;
			}

			// other after this
			if (other.start > end)
			{
				return static_cast<signed_type_t>(other.start - end - 1);
			}

			// this after other
			AUDIT(start > other.end);
			return -static_cast<signed_type_t>(start - other.end - 1);
		}

		T distance(const address_range<T>& other) const
		{
			if (touches(other))
			{
				return 0;
			}

			// other after this
			if (other.start > end)
			{
				return (other.start - end - 1);
			}

			// this after other
			AUDIT(start > other.end);
			return (start - other.end - 1);
		}

		address_range<T> get_min_max(const address_range<T>& other) const
		{
			return {
				std::min(valid() ? start : umax, other.valid() ? other.start : umax),
				std::max(valid() ? end : 0, other.valid() ? other.end : 0)
			};
		}

		void set_min_max(const address_range<T>& other)
		{
			*this = get_min_max(other);
		}

		bool is_page_range() const
		{
			return (valid() && is_page_aligned(start) && is_page_aligned(length()));
		}

		address_range<T> to_page_range() const
		{
			AUDIT(valid());
			return { page_start(start), page_end(end) };
		}

		void page_align()
		{
			AUDIT(valid());
			start = page_start(start);
			end = page_end(end);
			AUDIT(is_page_range());
		}

		address_range<T> get_intersect(const address_range<T>& clamp) const
		{
			if (!valid() || !clamp.valid())
			{
				return {};
			}

			return { std::max(start, clamp.start), std::min(end, clamp.end) };
		}

		void intersect(const address_range<T>& clamp)
		{
			if (!clamp.valid())
			{
				invalidate();
			}
			else
			{
				start = std::max(start, clamp.start);
				end = std::min(end, clamp.end);
			}
		}

		// Validity
		bool valid() const
		{
			return (start <= end);
		}

		void invalidate()
		{
			start = umax;
			end = 0;
		}

		// Comparison Operators
		bool operator ==(const address_range<T>& other) const
		{
			return (start == other.start && end == other.end);
		}

		/**
		 * Debug
		 */
		std::string str() const
		{
			return fmt::format("{0x%x->0x%x}", start, end);
		}
	};

	using address_range16 = address_range<u16>;
	using address_range32 = address_range<u32>;
	using address_range64 = address_range<u64>;

	template <typename T>
	static inline address_range<T> page_for(T addr)
	{
		return address_range<T>::start_end(page_start(addr), page_end(addr));
	}


	/**
	 * Address Range Vector utility class
	 *
	 * The list is C89's (range_list.h): it has room for a few ranges in itself, where this was a std::vector that
	 * allocated for the first. Its places are address ranges; one that is not valid is a free place.
	 */
	class address_range_vector32
	{
		static_assert(sizeof(address_range32) == sizeof(range_list_range) && alignof(address_range32) == alignof(range_list_range));

		range_list m_list;

	public:
		using iterator = address_range32*;
		using const_iterator = const address_range32*;

		address_range_vector32() { range_list_init(&m_list); }
		address_range_vector32(const address_range_vector32& other) { range_list_init(&m_list); ensure(range_list_copy(&m_list, &other.m_list)); }
		~address_range_vector32() { range_list_free(&m_list); }

		address_range_vector32& operator=(const address_range_vector32& other)
		{
			ensure(range_list_copy(&m_list, &other.m_list));
			return *this;
		}

		void reserve(usz count) { ensure(range_list_reserve(&m_list, static_cast<u32>(count))); }
		void clear() { range_list_clear(&m_list); }
		usz size() const { return m_list.list_count; }
		bool empty() const { return !m_list.list_count; }
		iterator begin() { return reinterpret_cast<iterator>(range_list_ranges(&m_list)); }
		iterator end() { return begin() + m_list.list_count; }
		const_iterator begin() const { return reinterpret_cast<const_iterator>(range_list_ranges_const(&m_list)); }
		const_iterator end() const { return begin() + m_list.list_count; }

		// Adds a range, merged with those it touches
		void merge(const address_range32& range) { ensure(range_list_merge(&m_list, range.start, range.end)); }

		// Cuts ranges out of these
		void exclude(const address_range32& range) { ensure(range_list_exclude(&m_list, range.start, range.end)); }

		void exclude(const address_range_vector32& other)
		{
			for (const address_range32& range : other)
			{
				exclude(range);
			}
		}

		bool overlaps(const address_range32& range) const { return !!range_list_overlaps(&m_list, range.start, range.end); }

		bool overlaps(const address_range_vector32& other) const
		{
			return std::any_of(other.begin(), other.end(), [this](const address_range32& range) { return range.valid() && overlaps(range); });
		}

		// Whether all of a range is in these. (It was asked the other way round: whether one of these is in the range)
		bool contains(const address_range32& range) const { return !!range_list_contains(&m_list, range.start, range.end); }

		// Whether all of these are in a range
		bool inside(const address_range32& range) const { return !!range_list_inside(&m_list, range.start, range.end); }
	};


	// These declarations must be done after address_range_vector32 has been defined
	template <typename T>
	bool address_range<T>::inside(const address_range_vector32& vec) const
	{
		return vec.contains(*this);
	}

	template <typename T>
	bool address_range<T>::overlaps(const address_range_vector32& vec) const
	{
		return vec.overlaps(*this);
	}

} // namespace utils


namespace std
{
	static_assert(sizeof(usz) >= 2 * sizeof(u32), "usz must be at least twice the size of u32");

	template <>
	struct hash<utils::address_range32>
	{
		usz operator()(const utils::address_range32& k) const
		{
			// we can guarantee a unique hash since our type is 64 bits and usz as well
			return (usz{ k.start } << 32) | usz{ k.end };
		}
	};
}
