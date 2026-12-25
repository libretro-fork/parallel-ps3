#pragma once

#include "../gcm_enums.h"
#include "word_swap.h"

#include <span>

/*
 * If primitive mode is not supported and need to be emulated (using an index buffer) returns false.
 */
bool is_primitive_native(rsx::primitive_type m_draw_mode);

/*
 * Returns true if adjacency information does not matter for this type. Allows optimizations e.g removal of primitive restart index
 */
bool is_primitive_disjointed(rsx::primitive_type draw_mode);

/**
 * Returns a fixed index count for emulated primitive, otherwise returns initial_index_count
 */
u32 get_index_count(rsx::primitive_type m_draw_mode, u32 initial_index_count);

/**
 * The most indices write_index_array_data_to_buffer writes for an emulated primitive: get_index_count, and for a
 * line loop with a restart index one more for each part it may have
 */
u32 get_index_room(rsx::primitive_type draw_mode, u32 initial_index_count, bool restart_index_enabled);

/**
 * Returns index type size in byte
 */
u32 get_index_type_size(rsx::index_array_type type);

/**
 * Write count indexes using (first, first + count) ranges.
 * Returns min/max index found during the process and the number of valid indices written to the buffer.
 * The function expands index buffer for non native primitive type if expand is set: the caller's own answer for
 * draw_mode (it was a std::function asked it on every indexed draw).
 */
std::tuple<u32, u32, u32> write_index_array_data_to_buffer(std::span<std::byte> dst, std::span<const std::byte> src,
	rsx::index_array_type, rsx::primitive_type draw_mode, bool restart_index_enabled, u32 restart_index,
	bool expand);

/**
 * Write index data needed to emulate non indexed non native primitive mode.
 */
void write_index_array_for_non_indexed_non_native_primitive_to_buffer(char* dst, rsx::primitive_type draw_mode, unsigned count);

// What the processor has, for word_swap.h and index_expand.h
extern const int g_rsx_simd;

// Copy and swap data in 32-bit units; dst may be src
inline void copy_data_swap_u32(u32* dst, const u32* src, u32 count)
{
	rsx_words_swap(dst, src, count, g_rsx_simd);
}

// Copy and swap data in 32-bit units, return true if changed
inline bool copy_data_swap_u32_cmp(u32* dst, const u32* src, u32 count)
{
	return rsx_words_swap_differ(dst, src, count, g_rsx_simd) != 0;
}
