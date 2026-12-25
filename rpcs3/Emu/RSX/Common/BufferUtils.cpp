#include "stdafx.h"
#include "BufferUtils.h"
#include "index_expand.h"
#include "util/sysinfo.hpp"

#if defined(ARCH_X64)
const int g_rsx_simd = utils::has_avx512_icl() ? RSX_SIMD_VBMI2
	: utils::has_avx512() ? RSX_SIMD_AVX512
	: utils::has_avx2() ? RSX_SIMD_AVX2
	: utils::has_sse41() ? RSX_SIMD_SSE41
	: RSX_SIMD_NONE;
#else
const int g_rsx_simd = RSX_SIMD_NONE;
#endif

// Only handle quads and triangle fan now
bool is_primitive_native(rsx::primitive_type draw_mode)
{
	switch (draw_mode)
	{
	case rsx::primitive_type::points:
	case rsx::primitive_type::lines:
	case rsx::primitive_type::line_strip:
	case rsx::primitive_type::triangles:
	case rsx::primitive_type::triangle_strip:
	case rsx::primitive_type::quad_strip:
		return true;
	case rsx::primitive_type::line_loop:
	case rsx::primitive_type::polygon:
	case rsx::primitive_type::triangle_fan:
	case rsx::primitive_type::quads:
		return false;
	}

	fmt::throw_exception("Wrong primitive type");
}

bool is_primitive_disjointed(rsx::primitive_type draw_mode)
{
	switch (draw_mode)
	{
	case rsx::primitive_type::line_loop:
	case rsx::primitive_type::line_strip:
	case rsx::primitive_type::polygon:
	case rsx::primitive_type::quad_strip:
	case rsx::primitive_type::triangle_fan:
	case rsx::primitive_type::triangle_strip:
		return false;
	default:
		return true;
	}
}

u32 get_index_count(rsx::primitive_type draw_mode, u32 initial_index_count)
{
	// Index count
	if (is_primitive_native(draw_mode))
		return initial_index_count;

	switch (draw_mode)
	{
	case rsx::primitive_type::line_loop:
		return initial_index_count + 1;
	case rsx::primitive_type::polygon:
	case rsx::primitive_type::triangle_fan:
		return rsx_index_fan_count(initial_index_count);
	case rsx::primitive_type::quads:
		return rsx_index_quads_count(initial_index_count);
	default:
		return 0;
	}
}

u32 get_index_room(rsx::primitive_type draw_mode, u32 initial_index_count, bool restart_index_enabled)
{
	return draw_mode == rsx::primitive_type::line_loop
		? rsx_index_loop_count(initial_index_count, restart_index_enabled)
		: get_index_count(draw_mode, initial_index_count);
}

u32 get_index_type_size(rsx::index_array_type type)
{
	switch (type)
	{
	case rsx::index_array_type::u16: return sizeof(u16);
	case rsx::index_array_type::u32: return sizeof(u32);
	}
	fmt::throw_exception("Wrong index type");
}

void write_index_array_for_non_indexed_non_native_primitive_to_buffer(char* dst, rsx::primitive_type draw_mode, unsigned count)
{
	auto typedDst = reinterpret_cast<u32*>(dst);
	switch (draw_mode)
	{
	case rsx::primitive_type::line_loop:
		rsx_index_make_loop(typedDst, count);
		return;
	case rsx::primitive_type::triangle_fan:
	case rsx::primitive_type::polygon:
		rsx_index_make_fan(typedDst, count);
		return;
	case rsx::primitive_type::quads:
		rsx_index_make_quads(typedDst, count);
		return;
	case rsx::primitive_type::quad_strip:
	case rsx::primitive_type::points:
	case rsx::primitive_type::lines:
	case rsx::primitive_type::line_strip:
	case rsx::primitive_type::triangles:
	case rsx::primitive_type::triangle_strip:
		fmt::throw_exception("Native primitive type doesn't require expansion");
	}

	fmt::throw_exception("Tried to load invalid primitive type");
}

std::tuple<u32, u32, u32> write_index_array_data_to_buffer(std::span<std::byte> dst, std::span<const std::byte> src,
	rsx::index_array_type type, rsx::primitive_type draw_mode, bool restart_index_enabled, u32 restart_index,
	bool expand)
{
	// (a restart index that does not fit the type never comes up)
	const u64 restart = restart_index_enabled ? u64{restart_index} : RSX_INDEX_NO_RESTART;
	const u32 size = get_index_type_size(type);
	const u32 count = ::size32(src) / size;
	rsx_index_span span;

	if (!expand) [[likely]]
	{
		if (restart_index_enabled && is_primitive_disjointed(draw_mode))
		{
			rsx_index_skip(dst.data(), src.data(), count, size, restart, g_rsx_simd, &span);
		}
		else
		{
			rsx_index_copy(dst.data(), src.data(), count, size, restart, g_rsx_simd, &span);
		}
	}
	else
	{
		ensure(dst.size() / size >= get_index_room(draw_mode, count, restart_index_enabled));

		switch (draw_mode)
		{
		case rsx::primitive_type::line_loop:
			rsx_index_loop(dst.data(), src.data(), count, size, restart, &span);
			break;
		case rsx::primitive_type::polygon:
		case rsx::primitive_type::triangle_fan:
			rsx_index_fan(dst.data(), src.data(), count, size, restart, &span);
			break;
		case rsx::primitive_type::quads:
			rsx_index_quads(dst.data(), src.data(), count, size, restart, g_rsx_simd, &span);
			break;
		default:
			fmt::throw_exception("Unknown draw mode (0x%x)", static_cast<u8>(draw_mode));
		}
	}

	return {span.index_min, span.index_max, span.index_written};
}
