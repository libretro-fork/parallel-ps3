#include "stdafx.h"
#include "Emu/Memory/vm.h"
#include "TextureUtils.h"
#include "texture_formats.h"
#include "texture_layout.h"
#include "texture_rows.h"
#include "texture_texels.h"
#include "../RSXThread.h"
#include "../Utils/rsx_utils.h"
#include "../Utils/color_utils.hpp"
#include "../Utils/image_utils.hpp"

#include "util/asm.hpp"
#include "util/sysinfo.hpp"

namespace utils
{
	template <typename T> requires(std::is_integral_v<T> && std::is_unsigned_v<T>)
	bool is_power_of_2(T value)
	{
		return !(value & (value - 1));
	}
}

namespace
{

// A level whose blocks stay what they are, straight to where they go: put in
// rows when it is swizzled, and the bytes of its words (word_size of 2 or 4)
// turned over
void copy_level_rows(std::span<std::byte> dst, std::span<const std::byte> src, u32 block_size, u32 word_size,
	u32 width_in_block, u32 row_count, u32 depth, u32 border, u32 dst_pitch_in_block, u32 src_pitch_in_block, bool is_swizzled)
{
	static const bool s_has_ssse3 = utils::has_ssse3();

	rsx_texture_rows rows{};
	rows.rows_from = src.data();
	rows.rows_to = dst.data();
	rows.rows_to_pitch = usz{dst_pitch_in_block} * block_size;
	rows.rows_word = word_size;
	rows.rows_ssse3 = s_has_ssse3;

	if (is_swizzled)
	{
		// Maximum block size on RSX is 4 bytes. Wider blocks are stored as multiple texels.
		const u32 texels_per_block = block_size > 4 ? block_size / 4 : 1;
		const u32 padded_width = border ? rsx::next_pow2(width_in_block + border + border) : width_in_block;
		const u32 padded_height = border ? rsx::next_pow2(row_count + border + border) : row_count;

		rows.rows_texel = block_size / texels_per_block;
		rows.rows_width = width_in_block * texels_per_block;
		rows.rows_height = row_count;
		rows.rows_depth = depth;
		rsx_texture_rows_swizzled(&rows, padded_width * texels_per_block, padded_height, border * texels_per_block, border);
		return;
	}

	rows.rows_texel = block_size;
	rows.rows_width = width_in_block;
	rows.rows_from_pitch = usz{src_pitch_in_block} * block_size;
	rows.rows_depth = 1;

	const usz row_size = usz{width_in_block} * block_size;
	const auto rows_in = [&](usz size, usz pitch) -> usz
	{
		return size < row_size ? 0 : pitch ? (size - row_size) / pitch + 1 : 1;
	};

	if (!border)
	{
		rows.rows_height = static_cast<u32>(std::min<usz>({ usz{row_count} * depth, rows_in(src.size(), rows.rows_from_pitch), rows_in(dst.size(), rows.rows_to_pitch) }));
		rsx_texture_rows_linear(&rows);
		return;
	}

	rows.rows_height = row_count;

	for (u32 layer = 0; layer < depth; ++layer)
	{
		rows.rows_from = src.data() + (usz{layer} * (row_count + border + border) + border) * rows.rows_from_pitch + border * block_size;
		rows.rows_to = dst.data() + usz{layer} * row_count * rows.rows_to_pitch;
		rsx_texture_rows_linear(&rows);
	}
}

// A level whose texels are made into others (texture_texels.h). block_size
// is what a block, or a texel, is in the console's memory; to_pitch the bytes
// from one row to the next
rsx_texture_texels level_texels(std::span<std::byte> dst, const rsx::subresource_layout& layout, u32 block_size, usz to_pitch)
{
	rsx_texture_texels texels{};
	texels.texels_from = layout.data.as_span<const std::byte>().data();
	texels.texels_to = dst.data();
	texels.texels_to_pitch = to_pitch;
	texels.texels_from_pitch = usz{layout.pitch_in_block} * block_size;
	texels.texels_width = layout.width_in_block;
	texels.texels_height = layout.height_in_block;
	texels.texels_depth = layout.depth;
	texels.texels_border = layout.border;
	return texels;
}

template<typename T>
u32 get_row_pitch_in_block(u16 width_in_block, usz alignment)
{
	if (const usz pitch = width_in_block * sizeof(T);
		pitch == alignment)
	{
		return width_in_block;
	}
	else
	{
		usz divided = (pitch + alignment - 1) / alignment;
		return static_cast<u32>(divided * alignment / sizeof(T));
	}
}

u32 get_row_pitch_in_block(u16 block_size_in_bytes, u16 width_in_block, usz alignment)
{
	if (const usz pitch = width_in_block * block_size_in_bytes;
		pitch == alignment)
	{
		return width_in_block;
	}
	else
	{
		usz divided = (pitch + alignment - 1) / alignment;
		return static_cast<u32>(divided * alignment / block_size_in_bytes);
	}
}

/**
 * Since rsx ignore unused dimensionality some app set them to 0.
 * Use 1 value instead to be more general.
 */
template<typename RsxTextureType>
std::tuple<u16, u16, u8> get_height_depth_layer(const RsxTextureType &tex)
{
	switch (tex.get_extended_texture_dimension())
	{
	case rsx::texture_dimension_extended::texture_dimension_1d: return std::make_tuple(1, 1, 1);
	case rsx::texture_dimension_extended::texture_dimension_2d: return std::make_tuple(tex.height(), 1, 1);
	case rsx::texture_dimension_extended::texture_dimension_cubemap: return std::make_tuple(tex.height(), 1, 6);
	case rsx::texture_dimension_extended::texture_dimension_3d: return std::make_tuple(tex.height(), tex.depth(), 1);
	}
	fmt::throw_exception("Unsupported texture dimension");
}

// A texture as texture_layout.h is told it. Compressed ones have no border
rsx_texture_shape get_texture_shape(u32 format, u32 w, u32 h, u32 depth, u32 layers, u32 levels, u32 pitch, bool is_swizzled, bool has_border)
{
	rsx_texture_shape shape{};
	shape.shape_width = w;
	shape.shape_height = h;
	shape.shape_depth = depth;
	shape.shape_levels = levels;
	shape.shape_faces = layers;
	shape.shape_pitch = pitch;
	shape.shape_block_bytes = rsx::get_format_block_size_in_bytes(format);
	shape.shape_block_width = rsx::get_format_block_size_in_texel(format);
	shape.shape_block_height = rsx::get_format_texel_rows_per_line(format);
	shape.shape_swizzled = is_swizzled;
	shape.shape_border = has_border && shape.shape_block_height == 1;
	return shape;
}

// The levels of each layer, one after another
void get_subresources_layout_impl(
	std::vector<rsx::subresource_layout>& result,
	const std::byte* pixels,
	u32 format,
	u16 w, u16 h, u16 depth,
	u8 layer, u16 mipmap_count, u32 pitch,
	bool is_swizzled, bool has_border)
{
	if (!is_swizzled)
	{
		if (const auto packed_pitch = rsx::get_format_packed_pitch(format, w, has_border, false); pitch < packed_pitch) [[unlikely]]
		{
			if (pitch)
			{
				const u32 real_width_in_block = pitch / rsx::get_format_block_size_in_bytes(format);
				w = std::max<u16>(real_width_in_block * rsx::get_format_block_size_in_texel(format), 1);
			}
			else
			{
				h = depth = 1;
				pitch = packed_pitch;
			}
		}
	}

	const auto shape = get_texture_shape(format, w, h, depth, layer, mipmap_count, pitch, is_swizzled, has_border);
	rsx_texture_place place;
	rsx_texture_place_first(&shape, &place);

	result.clear();

	for (u32 face = 0; face < layer; ++face)
	{
		if (face)
		{
			rsx_texture_place_face(&shape, &place);
		}

		for (u32 level = 0; level < mipmap_count; ++level)
		{
			if (level)
			{
				rsx_texture_place_level(&shape, &place);
			}

			auto& layout = result.emplace_back();
			layout.data = { pixels + place.place_offset, place.place_size };
			layout.width_in_texel = static_cast<u16>(place.place_width);
			layout.height_in_texel = static_cast<u16>(place.place_height);
			layout.width_in_block = static_cast<u16>(place.place_blocks_across);
			layout.height_in_block = static_cast<u16>(place.place_blocks_down);
			layout.depth = static_cast<u16>(place.place_depth);
			layout.level = static_cast<u16>(level);
			layout.layer = static_cast<u16>(face);
			layout.border = static_cast<u8>(place.place_border);
			layout.pitch_in_block = place.place_pitch;
		}
	}
}
}

template<typename RsxTextureType>
void get_subresources_layout_impl(std::vector<rsx::subresource_layout>& result, const RsxTextureType &texture)
{
	const auto [h, depth, layer] = get_height_depth_layer(texture);
	const u32 texaddr = rsx::get_address(texture.offset(), texture.location());

	get_subresources_layout_impl(
		result,
		vm::_ptr<const std::byte>(texaddr),
		texture.format() & ~(CELL_GCM_TEXTURE_LN | CELL_GCM_TEXTURE_UN),
		texture.width(), h, depth, layer,
		texture.get_exact_mipmap_count(),
		texture.pitch(),
		!(texture.format() & CELL_GCM_TEXTURE_LN),
		!texture.border_type());
}

namespace rsx
{
	void typeless_xfer::analyse()
	{
		// TODO: This method needs to be re-evaluated
		// Check if scaling hints match, which likely means internal formats match as well
		// Only possible when doing RTT->RTT transfer with non-base-type formats like WZYX16/32
		if (src_is_typeless && dst_is_typeless && src_gcm_format == dst_gcm_format)
		{
			if (fcmp(src_scaling_hint, dst_scaling_hint) && !fcmp(src_scaling_hint, 1.f))
			{
				src_is_typeless = dst_is_typeless = false;
				src_scaling_hint = dst_scaling_hint = 1.f;
			}
		}
	}

	bool texture_format_ex::hw_SNORM_possible() const
	{
		return (texel_remap_control & SEXT_MASK) == (get_host_format_snorm_mask(format()) << SEXT_OFFSET);
	}

	bool texture_format_ex::hw_SRGB_possible() const
	{
		return encoded_remap == RSX_TEXTURE_REMAP_IDENTITY &&
			(texel_remap_control & GAMMA_CTRL_MASK) == GAMMA_RGB_MASK;
	}

	void get_subresources_layout(std::vector<rsx::subresource_layout>& result, const rsx::fragment_texture& texture)
	{
		get_subresources_layout_impl(result, texture);
	}

	void get_subresources_layout(std::vector<rsx::subresource_layout>& result, const rsx::vertex_texture& texture)
	{
		get_subresources_layout_impl(result, texture);
	}

	void get_subresources_layout(std::vector<rsx::subresource_layout>& result, const rsx::image_section_attributes_t& attrs, rsx::texture_dimension_extended type)
	{
		u16 height = attrs.height;
		u16 depth = 1;
		u8 layer = 1;

		switch (type)
		{
		case rsx::texture_dimension_extended::texture_dimension_1d:
			height = 1;
			break;
		case rsx::texture_dimension_extended::texture_dimension_2d:
			break;
		case rsx::texture_dimension_extended::texture_dimension_cubemap:
			layer = 6;
			break;
		case rsx::texture_dimension_extended::texture_dimension_3d:
			depth = attrs.depth;
			break;
		default:
			fmt::throw_exception("Unsupported texture dimension");
		}

		// NOTE: This variant goes through the hv pointer.
		get_subresources_layout_impl(
			result,
			vm::get_super_ptr<const std::byte>(attrs.address),
			attrs.gcm_format,
			attrs.width, height, depth, layer,
			attrs.mipmaps,
			attrs.pitch,
			attrs.swizzled,
			false);
	}

	const std::byte* get_unconverted_subresource(const rsx::subresource_layout& layout, int format, bool is_swizzled, const texture_uploader_capabilities& caps, u32* row_pitch)
	{
		const bool is_3d = layout.depth > 1;

		switch (format)
		{
		case CELL_GCM_TEXTURE_B8:
			if (is_swizzled)
			{
				return nullptr;
			}
			break;
		case CELL_GCM_TEXTURE_COMPRESSED_DXT1:
		case CELL_GCM_TEXTURE_COMPRESSED_DXT23:
		case CELL_GCM_TEXTURE_COMPRESSED_DXT45:
			// (a volume's blocks may be in the console's own order)
			if (!caps.supports_dxt || is_3d)
			{
				return nullptr;
			}
			break;
		default:
			// Of words, which are in the console's byte order
			return nullptr;
		}

		const u32 pitch = layout.pitch_in_block * get_format_block_size_in_bytes(format);

		if (layout.border || layout.width_in_block > layout.pitch_in_block ||
			layout.data.size() < usz{pitch} * layout.height_in_block * layout.depth)
		{
			return nullptr;
		}

		*row_pitch = pitch;
		return reinterpret_cast<const std::byte*>(layout.data.data());
	}

	texture_memory_info upload_texture_subresource(rsx::io_buffer& dst_buffer, const rsx::subresource_layout& src_layout, int format, bool is_swizzled, texture_uploader_capabilities& caps)
	{
		u16 w = src_layout.width_in_block;
		u16 h = src_layout.height_in_block;
		u16 depth = src_layout.depth;
		u32 pitch = src_layout.pitch_in_block;

		texture_memory_info result{};

		// Ignore when texture width > pitch
		if (w > pitch)
			return result;

		// Check if we can use a fast path
		int word_size = 0;
		int words_per_block;
		u32 dst_pitch_in_block;

		switch (format)
		{
		case CELL_GCM_TEXTURE_B8:
		{
			word_size = words_per_block = 1;
			dst_pitch_in_block = get_row_pitch_in_block<u8>(w, caps.alignment);
			break;
		}

		case CELL_GCM_TEXTURE_COMPRESSED_B8R8_G8R8:
		case CELL_GCM_TEXTURE_COMPRESSED_R8B8_R8G8:
		{
			const auto texels = level_texels(dst_buffer.as_span<std::byte>(), src_layout, 4, usz{get_row_pitch_in_block<u32>(src_layout.width_in_texel, caps.alignment)} * 4);
			rsx_texels_pairs(&texels, format == CELL_GCM_TEXTURE_COMPRESSED_B8R8_G8R8);
			break;
		}

#if !defined(__APPLE__) || !defined(ARCH_X64)
		case CELL_GCM_TEXTURE_R6G5B5:
		{
			const auto texels = level_texels(dst_buffer.as_span<std::byte>(), src_layout, 2, usz{get_row_pitch_in_block<u16>(w, caps.alignment)} * 2);
			rsx_texels_convert(&texels, RSX_TEXELS_R6G5B5_R5G6B5, is_swizzled);
			break;
		}

		case CELL_GCM_TEXTURE_D1R5G5B5:
		case CELL_GCM_TEXTURE_A1R5G5B5:
		case CELL_GCM_TEXTURE_A4R4G4B4:
		case CELL_GCM_TEXTURE_R5G5B5A1:
		case CELL_GCM_TEXTURE_R5G6B5:
#else
		// convert the following formats to B8G8R8A8_UNORM, because they are not supported by Metal
		case CELL_GCM_TEXTURE_R6G5B5:
		case CELL_GCM_TEXTURE_D1R5G5B5:
		case CELL_GCM_TEXTURE_A1R5G5B5:
		case CELL_GCM_TEXTURE_A4R4G4B4:
		case CELL_GCM_TEXTURE_R5G5B5A1:
		case CELL_GCM_TEXTURE_R5G6B5:
		{
			const auto kind =
				format == CELL_GCM_TEXTURE_R6G5B5 ? RSX_TEXELS_R6G5B5 :
				format == CELL_GCM_TEXTURE_D1R5G5B5 ? RSX_TEXELS_D1R5G5B5 :
				format == CELL_GCM_TEXTURE_A1R5G5B5 ? RSX_TEXELS_A1R5G5B5 :
				format == CELL_GCM_TEXTURE_A4R4G4B4 ? RSX_TEXELS_A4R4G4B4 :
				format == CELL_GCM_TEXTURE_R5G5B5A1 ? RSX_TEXELS_R5G5B5A1 : RSX_TEXELS_R5G6B5;
			const auto texels = level_texels(dst_buffer.as_span<std::byte>(), src_layout, 2, usz{get_row_pitch_in_block<u32>(w, caps.alignment)} * 4);
			rsx_texels_convert(&texels, kind, is_swizzled);
			break;
		}
#endif
		case CELL_GCM_TEXTURE_COMPRESSED_HILO8:
		case CELL_GCM_TEXTURE_COMPRESSED_HILO_S8:
			// TODO: Test if the HILO compressed formats support swizzling (other compressed_* formats ignore this option)
		case CELL_GCM_TEXTURE_DEPTH16:
		case CELL_GCM_TEXTURE_DEPTH16_FLOAT: // Untested
		case CELL_GCM_TEXTURE_G8B8:
		{
			word_size = 2;
			words_per_block = 1;
			dst_pitch_in_block = get_row_pitch_in_block<u16>(w, caps.alignment);
			break;
		}

		case CELL_GCM_TEXTURE_A8R8G8B8:
		case CELL_GCM_TEXTURE_D8R8G8B8:
		case CELL_GCM_TEXTURE_DEPTH24_D8:
		case CELL_GCM_TEXTURE_DEPTH24_D8_FLOAT: // Untested
		{
			word_size = 4;
			words_per_block = 1;
			dst_pitch_in_block = get_row_pitch_in_block<u32>(w, caps.alignment);
			break;
		}

		// NOTE: Textures with WZYX notations refer to arbitrary data and not color swizzles as in common GPU lang
		// WZYX actually maps directly as a RGBA16 format in Cell memory! R=W, not R=X

		case CELL_GCM_TEXTURE_X16:
		case CELL_GCM_TEXTURE_Y16_X16:
		case CELL_GCM_TEXTURE_Y16_X16_FLOAT:
		case CELL_GCM_TEXTURE_W16_Z16_Y16_X16_FLOAT:
		{
			const u16 block_size = get_format_block_size_in_bytes(format);
			word_size = 2;
			words_per_block = block_size / 2;
			dst_pitch_in_block = get_row_pitch_in_block(block_size, w, caps.alignment);
			break;
		}

		case CELL_GCM_TEXTURE_X32_FLOAT:
		case CELL_GCM_TEXTURE_W32_Z32_Y32_X32_FLOAT:
		{
			const u16 block_size = get_format_block_size_in_bytes(format);
			word_size = 4;
			words_per_block = block_size / 4;
			dst_pitch_in_block = get_row_pitch_in_block(block_size, w, caps.alignment);
			break;
		}

		case CELL_GCM_TEXTURE_COMPRESSED_DXT1:
		case CELL_GCM_TEXTURE_COMPRESSED_DXT23:
		case CELL_GCM_TEXTURE_COMPRESSED_DXT45:
		{
			const u32 block_size = format == CELL_GCM_TEXTURE_COMPRESSED_DXT1 ? 8 : 16;

			if (!caps.supports_dxt)
			{
				const auto texels = level_texels(dst_buffer.as_span<std::byte>(), src_layout, block_size, usz{get_row_pitch_in_block<u32>(w, caps.alignment)} * 4);
				rsx_texels_blocks(&texels, format == CELL_GCM_TEXTURE_COMPRESSED_DXT1 ? 1 : format == CELL_GCM_TEXTURE_COMPRESSED_DXT23 ? 2 : 3);
				break;
			}

			const bool is_3d = depth > 1;
			const bool is_po2 = utils::is_power_of_2(src_layout.width_in_texel) && utils::is_power_of_2(src_layout.height_in_texel);
			dst_pitch_in_block = get_row_pitch_in_block(static_cast<u16>(block_size), w, caps.alignment);

			if (is_3d && is_po2 != caps.supports_vtc_decoding)
			{
				// The console uses the Nvidia VTC memory layout for compressed 3D textures with sides of powers of two,
				// four slices together, and a linear one for others. Nvidia's OpenGL takes the first alone, all others
				// the second alone.
				const auto texels = level_texels(dst_buffer.as_span<std::byte>(), src_layout, block_size, usz{dst_pitch_in_block} * block_size);
				if (is_po2)
				{
					rsx_texels_volume_apart(&texels, block_size);
				}
				else
				{
					rsx_texels_volume_together(&texels, block_size);
				}
				break;
			}

			if (caps.supports_zero_copy && dst_pitch_in_block == src_layout.pitch_in_block)
			{
				result.require_upload = true;
				result.upload_from = src_layout.data.data();
				result.upload_size = pitch * block_size * h * depth;
				break;
			}

			copy_level_rows(dst_buffer.as_span<std::byte>(), src_layout.data.as_span<const std::byte>(), block_size, 1, w, h, depth, 0, dst_pitch_in_block, src_layout.pitch_in_block, false);
			break;
		}

		default:
			fmt::throw_exception("Wrong format 0x%x", format);
		}

		if (!word_size)
		{
			return result;
		}

		result.element_size = word_size;
		result.block_length = words_per_block;

		// A border is left out as the rows are copied, which the GPU's part
		// knows nothing of: a swizzled level has it all through its texels
		const bool gpu_deswizzle = caps.supports_hw_deswizzle && is_swizzled && !src_layout.border;
		bool require_cpu_swizzle = is_swizzled && !gpu_deswizzle;
		bool require_cpu_byteswap = word_size > 1 && !caps.supports_byteswap;

		if (gpu_deswizzle)
		{
			result.require_deswizzle = true;
		}

		if (!require_cpu_byteswap && !require_cpu_swizzle)
		{
			result.require_swap = (word_size > 1);

			if (caps.supports_zero_copy && !src_layout.border && dst_pitch_in_block == src_layout.pitch_in_block)
			{
				result.require_upload = true;
				result.upload_from = src_layout.data.data();
				result.upload_size = pitch * word_size * words_per_block * h * depth;
			}
			else
			{
				copy_level_rows(dst_buffer.as_span<std::byte>(), src_layout.data.as_span<const std::byte>(), word_size * words_per_block, 1,
					w, h, depth, src_layout.border, dst_pitch_in_block, src_layout.pitch_in_block, false);
			}

			return result;
		}

		copy_level_rows(dst_buffer.as_span<std::byte>(), src_layout.data.as_span<const std::byte>(), word_size * words_per_block, word_size,
			w, h, depth, src_layout.border, dst_pitch_in_block, src_layout.pitch_in_block, is_swizzled);

		return result;
	}

	// (texture_formats.h has what the formats are)
	bool is_compressed_host_format(const texture_uploader_capabilities& caps, u32 texture_format)
	{
		const auto* format = rsx_texture_format_of(texture_format);
		if (!format->format_block_bytes)
		{
			fmt::throw_exception("Unknown format 0x%x", texture_format);
		}

		// Those of pairs of texels are taken apart before they are uploaded
		return format->format_block_height > 1 && caps.supports_dxt;
	}

	rsx::flags32_t get_format_features(u32 texture_format)
	{
		const auto* format = rsx_texture_format_of(texture_format);
		if (!format->format_block_bytes)
		{
			fmt::throw_exception("Unknown format 0x%x", texture_format);
		}

		static_assert(RSX_FORMAT_CAN_SIGNED == RSX_FORMAT_FEATURE_SIGNED_COMPONENTS && RSX_FORMAT_CAN_BIASED == RSX_FORMAT_FEATURE_BIASED_NORMALIZATION &&
			RSX_FORMAT_CAN_GAMMA == RSX_FORMAT_FEATURE_GAMMA_CORRECTION && RSX_FORMAT_CAN_16BITS == RSX_FORMAT_FEATURE_16BIT_CHANNELS);
		return format->format_can;
	}

	u32 get_host_format_snorm_mask(u32 format)
	{
		return rsx_texture_format_of(format)->format_signed;
	}

	u8 get_format_block_size_in_bytes(int format)
	{
		const u8 bytes = rsx_texture_format_of(static_cast<u32>(format))->format_block_bytes;
		if (!bytes)
		{
			rsx_log.error("Unimplemented block size for texture format: 0x%x", format);
			return 1;
		}

		return bytes;
	}

	u8 get_format_block_size_in_texel(int format)
	{
		return rsx_texture_format_of(static_cast<u32>(format))->format_block_width;
	}

	u8 get_format_block_size_in_bytes(rsx::surface_color_format format)
	{
		const u8 bytes = rsx_colour_format_of(static_cast<u32>(format))->colour_bytes;
		if (!bytes)
		{
			fmt::throw_exception("Invalid color format 0x%x", static_cast<u32>(format));
		}

		return bytes;
	}

	u8 get_format_block_size_in_bytes(rsx::surface_depth_format2 format)
	{
		return is_depth_stencil_format(format) ? 4 : 2;
	}

	u8 get_format_sample_count(rsx::surface_antialiasing antialias)
	{
		switch (antialias)
		{
		case rsx::surface_antialiasing::center_1_sample:
			return 1;
		case rsx::surface_antialiasing::diagonal_centered_2_samples:
			return 2;
		case rsx::surface_antialiasing::square_centered_4_samples:
		case rsx::surface_antialiasing::square_rotated_4_samples:
			return 4;
		default:
			fmt::throw_exception("Unreachable");
		}
	}

	bool is_depth_stencil_format(rsx::surface_depth_format2 format)
	{
		switch (format)
		{
		case rsx::surface_depth_format2::z24s8_uint:
		case rsx::surface_depth_format2::z24s8_float:
			return true;
		default:
			return false;
		}
	}

	u8 get_format_texel_rows_per_line(u32 format)
	{
		return rsx_texture_format_of(format)->format_block_height;
	}

	u32 get_format_packed_pitch(u32 format, u16 width, bool border, bool swizzled)
	{
		const auto texels_per_block = get_format_block_size_in_texel(format);
		const auto bytes_per_block = get_format_block_size_in_bytes(format);

		auto width_in_block = ((width + texels_per_block - 1) / texels_per_block);
		if (border)
		{
			width_in_block = swizzled ? rsx::next_pow2(width_in_block + 8) :
				width_in_block + 2;
		}

		return width_in_block * bytes_per_block;
	}

	static usz get_texture_size(u32 format, u16 width, u16 height, u16 depth, u32 pitch, u16 mipmaps, u16 layers, u8 border)
	{
		const auto gcm_format = format & ~(CELL_GCM_TEXTURE_LN | CELL_GCM_TEXTURE_UN);
		const bool packed = !(format & CELL_GCM_TEXTURE_LN);
		const bool has_border = !!border;

		if (!pitch && !packed)
		{
			if (width > 1 || height > 1)
			{
				// If width == 1, the scanning just returns texel 0, so it is a valid setup
				rsx_log.warning("Invalid texture pitch setup, width=%d, height=%d, format=0x%x(0x%x)",
					width, height, format, gcm_format);
			}

			pitch = get_format_packed_pitch(gcm_format, width, has_border, packed);
		}

		const auto shape = get_texture_shape(gcm_format, width, height, depth, layers, mipmaps, pitch, packed, has_border);
		return rsx_texture_shape_size(&shape);
	}

	usz get_texture_size_with_mipmaps(const RSXTexture auto& texture, u16 mipmaps)
	{
		return get_texture_size(texture.format(), texture.width(), texture.height(), texture.depth(),
			texture.pitch(), mipmaps, texture.cubemap() ? 6 : 1,
			texture.border_type() ^ 1);
	}

	usz get_texture_size_impl(const RSXTexture auto& texture, u8 mip_level)
	{
		const auto max_levels = texture.get_exact_mipmap_count();
		if (mip_level != RSX_GCM_MIP_LEVEL_IGNORED &&
			mip_level >= max_levels)
		{
			// Mip level out of bounds
			return 0;
		}

		const auto base_levels = (mip_level != RSX_GCM_MIP_LEVEL_IGNORED)
			? static_cast<u16>(mip_level + 1)
			: max_levels;

		const auto base_size = get_texture_size_with_mipmaps(texture, base_levels);
		if (mip_level == 0 || mip_level == RSX_GCM_MIP_LEVEL_IGNORED)
		{
			return base_size;
		}

		const auto leading_size = get_texture_size_with_mipmaps(texture, base_levels - 1);
		return base_size - leading_size;
	}

	usz get_texture_size(const rsx::fragment_texture& texture, u8 mip_level)
	{
		return get_texture_size_impl(texture, mip_level);
	}

	usz get_texture_size(const rsx::vertex_texture& texture, u8 mip_level)
	{
		return get_texture_size_impl(texture, mip_level);
	}

	std::pair<u32, bool> get_compatible_gcm_format(rsx::surface_color_format format)
	{
		// NOTE: HW tests prove that all multibyte formats need to swap bytes
		const auto* colour = rsx_colour_format_of(static_cast<u32>(format));
		if (!colour->colour_bytes)
		{
			fmt::throw_exception("Unhandled surface format 0x%x", static_cast<u32>(format));
		}

		return { colour->colour_texture, colour->colour_bytes > 1 };
	}

	std::pair<u32, bool> get_compatible_gcm_format(rsx::surface_depth_format2 format)
	{
		switch (format)
		{
		case rsx::surface_depth_format2::z16_uint:
			return{ CELL_GCM_TEXTURE_DEPTH16, true };
		case rsx::surface_depth_format2::z24s8_uint:
			return{ CELL_GCM_TEXTURE_DEPTH24_D8, true };
		case rsx::surface_depth_format2::z16_float:
			return{ CELL_GCM_TEXTURE_DEPTH16_FLOAT, true };
		case rsx::surface_depth_format2::z24s8_float:
			return{ CELL_GCM_TEXTURE_DEPTH24_D8_FLOAT, true };
		default:
			fmt::throw_exception("Unreachable");
		}
	}

	rsx::format_class classify_format(rsx::surface_depth_format2 format)
	{
		switch (format)
		{
		case rsx::surface_depth_format2::z16_uint:
			return RSX_FORMAT_CLASS_DEPTH16_UNORM;
		case rsx::surface_depth_format2::z24s8_uint:
			return RSX_FORMAT_CLASS_DEPTH24_UNORM_X8_PACK32;
		case rsx::surface_depth_format2::z16_float:
			return RSX_FORMAT_CLASS_DEPTH16_FLOAT;
		case rsx::surface_depth_format2::z24s8_float:
			return RSX_FORMAT_CLASS_DEPTH24_FLOAT_X8_PACK32;
		default:
			return RSX_FORMAT_CLASS_COLOR;
		}
	}

	rsx::format_class classify_format(u32 gcm_format)
	{
		static_assert(RSX_FORMAT_IS_COLOUR == RSX_FORMAT_CLASS_COLOR && RSX_FORMAT_IS_DEPTH16 == RSX_FORMAT_CLASS_DEPTH16_UNORM && RSX_FORMAT_IS_DEPTH16F == RSX_FORMAT_CLASS_DEPTH16_FLOAT &&
			RSX_FORMAT_IS_DEPTH24 == RSX_FORMAT_CLASS_DEPTH24_UNORM_X8_PACK32 && RSX_FORMAT_IS_DEPTH24F == RSX_FORMAT_CLASS_DEPTH24_FLOAT_X8_PACK32);
		return static_cast<rsx::format_class>(rsx_texture_format_of(gcm_format)->format_kind);
	}

	rsx::surface_color_format get_compatible_surface_color_format(u32 gcm_format)
	{
		const u8 surface = rsx_texture_format_of(gcm_format)->format_surface;
		if (!surface)
		{
			fmt::throw_exception("Unhandled surface format 0x%x", gcm_format);
		}

		return static_cast<rsx::surface_color_format>(surface);
	}

	rsx::surface_depth_format2 get_compatible_surface_depth_format(u32 gcm_format)
	{
		switch (gcm_format)
		{
		case RSX_FORMAT_CLASS_DEPTH16_UNORM:
			return rsx::surface_depth_format2::z16_uint;
		case RSX_FORMAT_CLASS_DEPTH24_UNORM_X8_PACK32:
			return rsx::surface_depth_format2::z24s8_uint;
		case RSX_FORMAT_CLASS_DEPTH16_FLOAT:
			return rsx::surface_depth_format2::z16_float;
		case RSX_FORMAT_CLASS_DEPTH24_FLOAT_X8_PACK32:
			return rsx::surface_depth_format2::z24s8_float;
		default:
			fmt::throw_exception("Invalid depth format 0x%x", gcm_format);
		}
	}

	u32 get_max_depth_value(rsx::surface_depth_format2 format)
	{
		return get_format_block_size_in_bytes(format) == 2 ? 0xFFFF : 0xFFFFFF;
	}

	bool is_texcoord_wrapping_mode(rsx::texture_wrap_mode mode)
	{
		switch (mode)
		{
			// Clamping modes
			default:
				rsx_log.error("Unknown texture wrap mode: %d", static_cast<int>(mode));
				[[ fallthrough ]];
			case rsx::texture_wrap_mode::border:
			case rsx::texture_wrap_mode::clamp:
			case rsx::texture_wrap_mode::clamp_to_edge:
			case rsx::texture_wrap_mode::mirror_once_clamp_to_edge:
			case rsx::texture_wrap_mode::mirror_once_border:
			case rsx::texture_wrap_mode::mirror_once_clamp:
				return false;
			// Wrapping modes
			case rsx::texture_wrap_mode::wrap:
			case rsx::texture_wrap_mode::mirror:
				return true;
		}
	}

	bool is_border_clamped_texture(
		rsx::texture_wrap_mode wrap_s,
		rsx::texture_wrap_mode wrap_t,
		rsx::texture_wrap_mode wrap_r,
		rsx::texture_dimension dimension)
	{
		// Technically we should check border and mirror_once_border
		// However, the latter is not implemented in any modern API, so we can just ignore it (emulated with mirror_once_clamp).
		switch (dimension)
		{
		case rsx::texture_dimension::dimension1d:
			return wrap_s == rsx::texture_wrap_mode::border;
		case rsx::texture_dimension::dimension2d:
			return wrap_s == rsx::texture_wrap_mode::border || wrap_t == rsx::texture_wrap_mode::border;
		case rsx::texture_dimension::dimension3d:
			return wrap_s == rsx::texture_wrap_mode::border || wrap_t == rsx::texture_wrap_mode::border || wrap_r == rsx::texture_wrap_mode::border;
		default:
			return false;
		}
	}

	u32 get_ROP_output_shuffle_index(rsx::surface_color_format format)
	{
		static_assert(static_cast<u32>(ROP_channel_remap::BBBB) == 1 && static_cast<u32>(ROP_channel_remap::GBGB) == 2 &&
			static_cast<u32>(ROP_channel_remap::RGB1) == 3 && static_cast<u32>(ROP_channel_remap::RGB0) == 4);
		return rsx_colour_format_of(static_cast<u32>(format))->colour_out;
	}
}
