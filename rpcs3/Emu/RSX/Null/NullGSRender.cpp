#include "stdafx.h"
#include "NullGSRender.h"

u64 NullGSRender::get_cycles()
{
	return thread_ctrl::get_cycles(static_cast<named_thread<NullGSRender>&>(*this));
}

NullGSRender::NullGSRender(utils::serial* ar) noexcept : GSRender(ar)
{
}

void NullGSRender::end()
{
	execute_nop_draw();
	rsx::thread::end();
}

#ifdef _WIN32

#include "Emu/RSX/rsx_methods.h"
#include "Emu/RSX/RSXOffload.h"
#include "Emu/RSX/Common/BufferUtils.h"
#include "Emu/RSX/Program/GLSLTypes.h"
#include "Emu/RSX/Program/SPIRVCommon.h"
#include "Emu/RSX/Program/ProgramStateCache.h"
#include "Emu/RSX/rsx_cache.h"
#include "Emu/RSX/Overlays/Shaders/shader_loading_dialog_native.h"
#include "Emu/RSX/VK/VKVertexProgram.h"
#include "Emu/RSX/VK/VKFragmentProgram.h"
#include "Emu/RSX/VK/VKPipelineCompiler.h"
#include "Emu/RSX/D3D11/d3d11_heap.h"
#include "Emu/RSX/D3D11/d3d11_state.h"
#include "Emu/RSX/D3D11/d3d11_target.h"
#include "Emu/RSX/D3D11/d3d11_texture.h"
#include "Emu/RSX/D3D11/d3d11_readback.h"
#include "Emu/RSX/D3D11/d3d11_queries.h"
#include "Emu/RSX/D3D11/d3d11_pace.h"
#include "Emu/RSX/Common/TextureUtils.h"
#include "Emu/RSX/Common/guest_page_locks.h"
#include "Emu/RSX/Common/guest_faults.h"
#include "Emu/RSX/Common/rsx_frames_lack.h"
#include "Emu/RSX/Common/drawn_memory.h"
#include "Emu/RSX/Host/MM.h"
#include "Emu/Memory/vm.h"
#include "Emu/Memory/vm_locking.h"
#include "util/vm.hpp"
#include <retro_atomic.h>
// libretro-common's headers are C, with C's casts
#ifndef _MSC_VER
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#endif
#include <encodings/xxh3.h>
#ifndef _MSC_VER
#pragma GCC diagnostic pop
#endif
#include "libretro/libretro_d3d11_device.h"
#include "libretro/libretro_d3d11_frames.h"
#include "libretro/libretro_d3d12_device.h"
#include "Emu/RSX/D3D12/d3d12_commands.h"
#include "Emu/RSX/D3D12/d3d12_heap.h"
#include "Emu/RSX/D3D12/d3d12_bind.h"
#include "Emu/RSX/D3D12/d3d12_pipeline.h"
#include "Emu/RSX/D3D12/d3d12_target.h"
#include "Emu/RSX/D3D12/d3d12_texture.h"
#include "Emu/RSX/D3D12/d3d12_upscaler.h"
#include "Emu/RSX/D3D12/d3d12_readback.h"
#include "Emu/RSX/D3D12/d3d12_queries.h"
#include "Emu/RSX/Common/draw_history.h"
#include "Emu/RSX/Common/call_workers.h"
#include "Emu/RSX/Common/image_copy.h"
#include "Emu/RSX/Overlays/overlay_manager.h"
#include "Emu/RSX/Program/RSXOverlay.h"
#include "Emu/RSX/Common/swizzle_part.h"
#include "Emu/RSX/Common/vertex_ranges.h"
#include "libretro/libretro_upscaler.h"
#include "libretro/rsx_fp_patch.h"
#include "Emu/system_config.h"
#include "Emu/Cell/Modules/cellVideoOut.h"
#include "Emu/cache_utils.hpp"
#include "Utilities/object_pack.h"
#include "Utilities/File.h"

// The recording of the draws on a thread of its own (libretro_core.cpp)
extern bool g_libretro_record_thread;

namespace
{
	// The game's programs as Direct3D runs them: what the Vulkan renderer's
	// decompilers write when they are told the bytecode is Direct3D's
	// (glsl::g_glsl_bytecode), compiled by the core's own compiler to a
	// bytecode container, and made a shader object of. With no handle the
	// program could not be made, and what would be drawn with it is not.
	// What a Direct3D renderer keeps on disk between runs of a game, in one
	// file (Utilities/object_pack.h) beside the Vulkan renderer's: each
	// program's bytecode by the hash of the text it is compiled from, so
	// that the text is compiled once and not once a run. A record's name
	// starts with its kind and the build of the core: another build can make
	// other bytecode of the same text, and starts the file anew. What it is
	// made from - the game's own programs, and what they were drawn with - is
	// kept beside it whatever the build is (rsx_cache.h), so that the next run
	// has all of it before the game draws, with a new build as well.
	struct d3d_pack
	{
		fs::file file;
		object_pack pack{};
		u32 tag = 0;

		d3d_pack()
		{
			object_pack_open(&pack, nullptr);
		}

		~d3d_pack()
		{
			object_pack_close(&pack);
		}

		void open(const char* renderer)
		{
			// The build, and the layout of what is kept
			static const char build[] = "3 "
#ifdef RPCS3_LIBRETRO_VERSION
				RPCS3_LIBRETRO_VERSION
#endif
				;
			tag = static_cast<u32>(xxh3_64(build, sizeof(build), 0));

			if (g_cfg.video.disable_on_disk_shader_cache)
			{
				return;
			}

			std::string path = rpcs3::cache::get_ppu_cache();
			if (path.empty())
			{
				return;
			}

			path += "shaders_cache/";
			fs::create_path(path);
			path += renderer;
			path += ".pack";

			if (!file.open(path, fs::read + fs::write + fs::create))
			{
				return;
			}

			read(path);

			const name_t mark = name('B', "", 0);
			if (!object_pack_find(&pack, mark.bytes, mark.size))
			{
				// Another build's, or none yet
				object_pack_close(&pack);
				object_pack_open(&pack, nullptr);
				file.trunc(0);
				read(path);
				object_pack_add(&pack, mark.bytes, mark.size, "", 1);
			}
		}

		void read(const std::string& path)
		{
			// Mapped where it can be: bytecode is then read from the
			// file's own pages when it is asked for
			auto mapped = new fs::file;
			if (!mapped->open(path, fs::read))
			{
				delete mapped;
				mapped = nullptr;
			}

			object_pack_close(&pack);
			const object_pack_io io = mapped ? object_pack_io_of(file, mapped) : object_pack_io_of(file);
			object_pack_open(&pack, &io);
		}

		struct name_t
		{
			char bytes[240];
			u32 size;
		};

		name_t name(char kind, const void* key, u32 key_size) const
		{
			name_t n;
			n.bytes[0] = kind;
			std::memcpy(n.bytes + 1, &tag, 4);
			n.size = 5 + std::min<u32>(key_size, sizeof(n.bytes) - 5);
			std::memcpy(n.bytes + 5, key, n.size - 5);
			return n;
		}

		// The record of a kind and a key as it lies in the file: lent
		// until the renderer is done. nullptr for none, and for one added
		// in this run.
		const u8* find(char kind, const void* key, u32 key_size, usz* size) const
		{
			const name_t n = name(kind, key, key_size);
			if (const auto* entry = object_pack_find(&pack, n.bytes, n.size))
			{
				*size = entry->size;
				return object_pack_lent(&pack, entry);
			}

			return nullptr;
		}

		void put(char kind, const void* key, u32 key_size, const void* data, usz size)
		{
			const name_t n = name(kind, key, key_size);
			if (size && !object_pack_find(&pack, n.bytes, n.size))
			{
				object_pack_add(&pack, n.bytes, n.size, data, size);
			}
		}
	};

	// The renderer's, for where its programs are compiled
	d3d_pack* s_d3d_pack = nullptr;

	// A program's bytecode: as an earlier run left it, lent from the file,
	// or compiled now from its text (lent by the compiler until this thread
	// compiles again) and kept for the next run. kind: the stage and the
	// bytecode, one letter. False when the compiler does not take the text.
	bool d3d_bytecode(char kind, const std::string& source, ::glsl::program_domain domain, ::glsl::glsl_bytecode bytecode,
		const u8*& bytes, usz& size, u64& hash, bool& lent)
	{
		hash = xxh3_64(source.data(), source.size(), static_cast<u64>(kind));
		lent = false;

		if (s_d3d_pack)
		{
			if ((bytes = s_d3d_pack->find(kind, &hash, 8, &size)))
			{
				lent = true;
				return true;
			}
		}

		if (!spirv::compile_glsl_bytecode_lent(bytes, size, source, domain, bytecode))
		{
			return false;
		}

		if (s_d3d_pack)
		{
			s_d3d_pack->put(kind, &hash, 8, bytes, size);
		}

		return true;
	}

	// The program that makes a scaled copy of a picture: a rectangle over
	// the viewport, each of its pixels a texel of the picture, whose part
	// it takes comes as four numbers in the push block's place
	const char* const s_image_vertex_text =
		"#version 450\n"
		"layout(push_constant) uniform image_block\n"
		"{\n"
		"	float image_left;\n"
		"	float image_top;\n"
		"	float image_across;\n"
		"	float image_down;\n"
		"};\n"
		"layout(location=0) out vec2 image_at;\n"
		"void main()\n"
		"{\n"
		"	vec2 at = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));\n"
		"	image_at = vec2(image_left + at.x * image_across, image_top + at.y * image_down);\n"
		"	gl_Position = vec4(at.x * 2. - 1., 1. - at.y * 2., 0., 1.);\n"
		"}\n";
	const char* const s_image_fragment_text =
		"#version 450\n"
		"layout(set=1, binding=0) uniform sampler2D image_from;\n"
		"layout(location=0) in vec2 image_at;\n"
		"layout(location=0) out vec4 image_to;\n"
		"void main()\n"
		"{\n"
		"	image_to = textureLod(image_from, image_at, 0.);\n"
		"}\n";

	// The program that clears what Direct3D has no clear for - some of the
	// channels, or a part of a buffer: a rectangle over the viewport, of
	// the colour in the push block's place. Which channels is the blend
	// factor's, one or nothing in each, so that one pipeline does for all;
	// depth is the viewport's
	const char* const s_fill_vertex_text =
		"#version 450\n"
		"layout(push_constant) uniform fill_block\n"
		"{\n"
		"	float fill_red;\n"
		"	float fill_green;\n"
		"	float fill_blue;\n"
		"	float fill_alpha;\n"
		"};\n"
		"layout(location=0) out vec4 fill_colour;\n"
		"void main()\n"
		"{\n"
		"	vec2 at = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));\n"
		"	fill_colour = vec4(fill_red, fill_green, fill_blue, fill_alpha);\n"
		"	gl_Position = vec4(at.x * 2. - 1., 1. - at.y * 2., 0., 1.);\n"
		"}\n";
	const char* const s_fill_fragment_text =
		"#version 450\n"
		"layout(location=0) in vec4 fill_colour;\n"
		"layout(location=0) out vec4 fill_to;\n"
		"void main()\n"
		"{\n"
		"	fill_to = fill_colour;\n"
		"}\n";

	// ---- the emulator's own pictures over the game's ----

	// Messages the game has the console show, the lists of its save data,
	// how far a compilation is, the performance overlay: what the overlays
	// (RSX/Overlays) are made of, drawn over the frame. The fragment program
	// is the one the other renderers have (OverlayRenderFS.glsl). A program
	// reads the corners out of a constant buffer by their number, four to a
	// rectangle, which makes one list of triangles of any number of them.
	constexpr u32 d3d_overlay_corners = 1024;

	const char* const s_overlay_vertex_text =
		"#version 450\n"
		"layout(std140, set=0, binding=0) uniform overlay_block\n"
		"{\n"
		"	vec4 overlay_scale;\n"
		"	vec4 overlay_albedo;\n"
		"	vec4 overlay_viewport;\n"
		"	vec4 overlay_clip;\n"
		"	uint overlay_snap;\n"
		"	uint overlay_quads;\n"
		"	uint overlay_unused0;\n"
		"	uint overlay_unused1;\n"
		"};\n"
		"layout(std140, set=0, binding=2) uniform overlay_corners_block\n"
		"{\n"
		"	vec4 overlay_corners[1024];\n"
		"};\n"
		"layout(location=0) out vec2 tc0;\n"
		"layout(location=1) out vec4 color;\n"
		"layout(location=2) out vec4 clip_rect;\n"
		"void main()\n"
		"{\n"
		"	int number = gl_VertexIndex;\n"
		"	if (overlay_quads != 0u)\n"
		"	{\n"
		"		int which = number % 6;\n"
		"		number = (number / 6) * 4 + (which < 3 ? which : (which == 3 ? 2 : (which == 4 ? 1 : 3)));\n"
		"	}\n"
		"	vec4 corner = overlay_corners[number];\n"
		"	vec2 at = corner.xy * overlay_scale.zw / overlay_scale.xy;\n"
		"	vec4 clip = overlay_clip / overlay_scale.xyxy * overlay_viewport.xyxy + overlay_viewport.zwzw;\n"
		"	if (overlay_snap != 0u)\n"
		"		at = floor(at * overlay_viewport.xy + vec2(0.5)) / overlay_viewport.xy;\n"
		"	tc0 = corner.zw;\n"
		"	color = overlay_albedo;\n"
		"	clip_rect = vec4(min(clip.xy, clip.zw), max(clip.xy, clip.zw));\n"
		"	gl_Position = vec4(at.x * 2. - 1., 1. - at.y * 2., 0.5, 1.);\n"
		"}\n";

	std::string d3d_overlay_fragment_text()
	{
		static const char* const text =
#include "Emu/RSX/Program/GLSLSnippets/OverlayRenderFS.glsl"
			;
		return fmt::replace_all(text + (*text == '\n' ? 1 : 0),
		{
			{ "%preprocessor", "#define VULKAN 1" },
			{ "%push_block_offset", "" },
			{ "%push_block", "std140, set=0, binding=2" }
		});
	}

	struct d3d_overlay_vertex_block
	{
		f32 scale[4];
		f32 albedo[4];
		f32 viewport[4];
		f32 clip[4];
		u32 snap;
		u32 quads;
		u32 unused[2];
	};

	struct d3d_overlay_fragment_block
	{
		u32 config;
		f32 time;
		f32 blur;
		u32 unused;
		f32 sdf[4];
		f32 sdf_origin[4];
		f32 sdf_border[4];
	};

	rsx_d3d11_blend_key d3d_overlay_blend()
	{
		rsx_d3d11_blend_key key;
		std::memset(&key, 0, sizeof(key));
		key.blend_targets = 1;
		key.blend_enabled = 1;
		key.blend_write[0] = 15;
		key.blend_sfactor_rgb = CELL_GCM_SRC_ALPHA;
		key.blend_sfactor_a = CELL_GCM_ZERO;
		key.blend_dfactor_rgb = CELL_GCM_ONE_MINUS_SRC_ALPHA;
		key.blend_dfactor_a = CELL_GCM_ONE;
		key.blend_equation_rgb = key.blend_equation_a = CELL_GCM_FUNC_ADD;
		return key;
	}

	// The overlays' pictures: the letters of a font, the symbols that come
	// with the emulator, an overlay's own. Kept by what they are of, and an
	// overlay's until it is gone
	template <typename Picture>
	struct d3d_overlay_pictures
	{
		struct entry
		{
			u64 key;
			u32 owner;
			u32 width, height, layers;
			Picture picture;
		};

		std::vector<entry> entries;

		entry* find(u64 key)
		{
			for (auto& e : entries)
			{
				if (e.key == key) return &e;
			}
			return nullptr;
		}
	};

	// One overlay, drawn over a frame of width by height that Backend has
	// set as what is drawn to (overlay_begin)
	template <typename Backend>
	void d3d_draw_overlay(Backend& draw, rsx::overlays::overlay& ui, u32 width, u32 height)
	{
		using namespace rsx::overlays;
		using picture = decltype(draw.overlay_pictures.entries[0].picture);

		ui.set_render_viewport(static_cast<u16>(std::min<u32>(width, 0xFFFF)), static_cast<u16>(std::min<u32>(height, 0xFFFF)));

		if (ui.status_flags & status_bits::invalidate_image_cache)
		{
			draw.overlay_forget(ui.uid);
			ui.status_flags.clear(status_bits::invalidate_image_cache);
		}

		const compiled_resource* const kept = ui.get_compiled_kept();
		compiled_resource made;
		if (!kept)
		{
			made = ui.get_compiled();
		}

		const sizef virtual_size{ static_cast<f32>(ui.get_virtual_width()), static_cast<f32>(ui.get_virtual_height()) };

		for (const auto& command : (kept ? *kept : made).draw_commands)
		{
			const auto& config = command.config;
			auto mode = texture_sampling_mode::texture2D;
			const picture* flat = nullptr;
			const picture* deep = nullptr;

			const auto get = [&](u64 key, u32 owner, u32 w, u32 h, u32 layers, bool font, bool changed, const void* texels) -> const picture*
			{
				auto* found = draw.overlay_pictures.find(key);
				if (found && !changed && found->width == w && found->height == h && found->layers == layers)
				{
					return &found->picture;
				}

				picture fresh{};
				if (!draw.overlay_picture_make(fresh, std::max(w, 1u), std::max(h, 1u), std::max(layers, 1u), font && layers > 1, font, w && h && layers ? texels : nullptr))
				{
					return nullptr;
				}

				if (found)
				{
					draw.overlay_picture_free(found->picture);
					*found = { key, owner, w, h, layers, fresh };
					return &found->picture;
				}

				draw.overlay_pictures.entries.push_back({ key, owner, w, h, layers, fresh });
				return &draw.overlay_pictures.entries.back().picture;
			};

			switch (config.texture_ref)
			{
			case image_resource_id::game_icon:
			case image_resource_id::backbuffer:
			case image_resource_id::none:
				mode = texture_sampling_mode::none;
				break;
			case image_resource_id::font_file:
			{
				const auto size = config.font_ref->get_glyph_data_dimensions();
				const u64 key = reinterpret_cast<u64>(config.font_ref);
				const auto* found = draw.overlay_pictures.find(key);
				const bool as_it_was = found && found->width == size.width && found->height == size.height && found->layers == size.depth;
				const auto* letters = as_it_was ? &found->picture
					: get(key, umax, size.width, size.height, size.depth, true, false, config.font_ref->get_glyph_data().data());
				(size.depth > 1 ? deep : flat) = letters;
				mode = size.depth > 1 ? texture_sampling_mode::font3D : texture_sampling_mode::font2D;
				break;
			}
			case image_resource_id::raw_image:
			{
				const auto* image = static_cast<const image_info_base*>(config.external_data_ref);
				const bool changed = std::exchange(image->dirty, false);
				flat = get(reinterpret_cast<u64>(image), ui.uid, image->w, image->h, 1, false, changed, image->get_data());
				break;
			}
			default:
				if (auto* found = draw.overlay_pictures.find(config.texture_ref))
				{
					flat = &found->picture;
				}
				break;
			}

			if (mode != texture_sampling_mode::none && !flat && !deep)
			{
				continue;
			}

			d3d_overlay_vertex_block vertex{};
			vertex.scale[0] = virtual_size.width;
			vertex.scale[1] = virtual_size.height;
			vertex.scale[2] = vertex.scale[3] = 1.f;
			std::memcpy(vertex.albedo, config.color.rgba, sizeof(vertex.albedo));
			vertex.viewport[0] = static_cast<f32>(width);
			vertex.viewport[1] = static_cast<f32>(height);
			vertex.clip[0] = config.clip_rect.x1;
			vertex.clip[1] = config.clip_rect.y1;
			vertex.clip[2] = config.clip_rect.x2;
			vertex.clip[3] = config.clip_rect.y2;
			vertex.snap = !config.disable_vertex_snap;

			auto sdf = config.sdf_config;
			sdf.transform(areaf{ 0.f, 0.f, static_cast<f32>(width), static_cast<f32>(height) }, virtual_size);

			fragment_options options{};
			d3d_overlay_fragment_block fragment{};
			fragment.config = options
				.texture_mode(mode)
				.clip_fragments(config.clip_region)
				.pulse_glow(config.pulse_glow)
				.set_sdf(sdf.func)
				.get();
			fragment.time = config.get_sinus_value();
			fragment.blur = static_cast<f32>(config.blur_strength) * 0.01f;
			fragment.sdf[0] = sdf.hx;
			fragment.sdf[1] = sdf.hy;
			fragment.sdf[2] = sdf.br;
			fragment.sdf[3] = sdf.bw;
			fragment.sdf_origin[0] = sdf.cx;
			fragment.sdf_origin[1] = sdf.cy;
			std::memcpy(fragment.sdf_border, sdf.border_color.rgba, sizeof(fragment.sdf_border));

			// As lists of triangles or of lines, in as many draws as the
			// corners take
			const auto* corners = command.verts.data();
			const u32 count = ::size32(command.verts);
			auto& list = draw.overlay_list;
			list.clear();

			switch (config.primitives)
			{
			case primitive_type::quad_list:
				vertex.quads = 1;
				break;
			case primitive_type::triangle_strip:
				for (u32 i = 2; i < count; ++i) { list.push_back(corners[i - 2]); list.push_back(corners[i - 1]); list.push_back(corners[i]); }
				break;
			case primitive_type::triangle_fan:
				for (u32 i = 2; i < count; ++i) { list.push_back(corners[0]); list.push_back(corners[i - 1]); list.push_back(corners[i]); }
				break;
			case primitive_type::line_strip:
				for (u32 i = 1; i < count; ++i) { list.push_back(corners[i - 1]); list.push_back(corners[i]); }
				break;
			case primitive_type::line_list:
				break;
			}

			const bool lines = config.primitives == primitive_type::line_list || config.primitives == primitive_type::line_strip;
			const auto* from = list.empty() ? corners : list.data();
			const u32 unit = vertex.quads ? 4 : lines ? 2 : 3;
			const u32 all = (list.empty() ? count : ::size32(list)) / unit * unit;
			const u32 most = d3d_overlay_corners / unit * unit;

			for (u32 at = 0; at < all; at += most)
			{
				const u32 now = std::min(all - at, most);
				if (!draw.overlay_draw(vertex, fragment, from + at, now, vertex.quads ? now / 4 * 6 : now, lines, flat, deep))
				{
					return;
				}
			}
		}
	}

	template <typename Backend>
	void d3d_overlays_init(Backend& draw)
	{
		rsx::overlays::resource_config resources;
		resources.load_files();

		u64 key = 1;
		for (const auto& res : resources.texture_raw_data)
		{
			decltype(draw.overlay_pictures.entries[0].picture) picture{};
			const bool some = res->w > 0 && res->h > 0;
			if (draw.overlay_picture_make(picture, some ? res->w : 1, some ? res->h : 1, 1, false, false, some ? res->get_data() : nullptr))
			{
				draw.overlay_pictures.entries.push_back({ key, umax, static_cast<u32>(res->w), static_cast<u32>(res->h), 1, picture });
			}
			key++;
		}

		resources.free_resources();
	}

	// Those shown now, over the frame; and what those taken off had is let
	// go of
	template <typename Backend>
	void d3d_draw_overlays(Backend& draw, rsx::overlays::display_manager* manager, u32 width, u32 height)
	{
		if (manager->has_visible() && draw.overlay_begin(width, height))
		{
			const rsx::overlays::display_manager::reader lists(*manager);
			for (const auto& view : lists.views())
			{
				d3d_draw_overlay(draw, *view, width, height);
			}
			draw.overlay_end();
		}

		if (manager->has_dirty())
		{
			std::vector<u32> gone;
			{
				const rsx::overlays::display_manager::reader lists(*manager);
				for (const auto& view : lists.dirty())
				{
					draw.overlay_forget(view->uid);
					gone.push_back(view->uid);
				}
			}
			manager->dispose(gone);
		}
	}

	rsx_d3d11_blend_key d3d_fill_blend()
	{
		rsx_d3d11_blend_key key;
		std::memset(&key, 0, sizeof(key));
		key.blend_targets = 1;
		key.blend_enabled = 1;
		key.blend_write[0] = 15;
		key.blend_sfactor_rgb = CELL_GCM_CONSTANT_COLOR;
		key.blend_sfactor_a = CELL_GCM_CONSTANT_ALPHA;
		key.blend_dfactor_rgb = CELL_GCM_ONE_MINUS_CONSTANT_COLOR;
		key.blend_dfactor_a = CELL_GCM_ONE_MINUS_CONSTANT_ALPHA;
		key.blend_equation_rgb = key.blend_equation_a = CELL_GCM_FUNC_ADD;
		return key;
	}

	// What a clear is to clear of the colour buffers
	struct d3d_clear
	{
		f32 colour[4]{};
		f32 channels[4]{};  // 1 in those that are cleared
		bool any = false;
		bool whole = false; // all that the format has
	};

	// A part of a buffer, counted in the game's pixels, as a buffer of that
	// scale has it: no less than a pixel, where it was any
	template <typename Rect>
	void d3d_rect_scaled(Rect& rect, u32 percent)
	{
		if (percent == 100)
		{
			return;
		}

		const bool across = rect.right > rect.left;
		const bool down = rect.bottom > rect.top;
		rect.left = static_cast<LONG>(rsx_image_scaled(static_cast<u32>(rect.left), percent));
		rect.top = static_cast<LONG>(rsx_image_scaled(static_cast<u32>(rect.top), percent));
		rect.right = static_cast<LONG>(rsx_image_scaled(static_cast<u32>(rect.right), percent));
		rect.bottom = static_cast<LONG>(rsx_image_scaled(static_cast<u32>(rect.bottom), percent));
		rect.right = std::max<LONG>(rect.right, across ? rect.left + 1 : rect.left);
		rect.bottom = std::max<LONG>(rect.bottom, down ? rect.top + 1 : rect.top);
	}

	// Where in a buffer of that scale a copied region goes
	template <typename Rect>
	Rect d3d_image_rect(u32 x, u32 y, const rsx_image_region& region, u32 percent)
	{
		Rect rect{ static_cast<LONG>(x), static_cast<LONG>(y), static_cast<LONG>(x + region.region_width), static_cast<LONG>(y + region.region_height) };
		d3d_rect_scaled(rect, percent);
		return rect;
	}

	// An exact region as the texels Direct3D copies: false when the two
	// buffers have not the same there, one drawn at another scale or a
	// place that is between two texels at theirs
	template <typename Target>
	bool d3d_image_copies(const Target& from, const Target& to, u32 to_x, u32 to_y, rsx_image_region& region, u32& scaled_x, u32& scaled_y)
	{
		const u32 percent = from.target_scale;
		scaled_x = to_x;
		scaled_y = to_y;

		if (percent != to.target_scale)
		{
			return false;
		}

		if (percent == 100)
		{
			return true;
		}

		if ((region.region_x != to_x && (region.region_x * percent % 100 || to_x * percent % 100)) ||
			(region.region_y != to_y && (region.region_y * percent % 100 || to_y * percent % 100)))
		{
			return false;
		}

		const u32 right = rsx_image_scaled(region.region_x + region.region_width, percent);
		const u32 bottom = rsx_image_scaled(region.region_y + region.region_height, percent);
		region.region_x = rsx_image_scaled(region.region_x, percent);
		region.region_y = rsx_image_scaled(region.region_y, percent);
		region.region_width = right - region.region_x;
		region.region_height = bottom - region.region_y;
		scaled_x = rsx_image_scaled(to_x, percent);
		scaled_y = rsx_image_scaled(to_y, percent);
		return region.region_width && region.region_height;
	}

	// The part of the buffers a clear is of
	template <typename Targets, typename Rect>
	bool d3d_clear_rect(const Targets& targets, Rect& rect)
	{
		const auto& regs = rsx::method_registers;
		rect.left = regs.scissor_origin_x();
		rect.top = regs.scissor_origin_y();
		rect.right = std::min<LONG>(rect.left + regs.scissor_width(), targets.targets_now_width);
		rect.bottom = std::min<LONG>(rect.top + regs.scissor_height(), targets.targets_now_height);

		if (rect.right <= rect.left || rect.bottom <= rect.top)
		{
			return false;
		}

		d3d_rect_scaled(rect, targets.targets_now_scale);
		return true;
	}

	// Whether a clear is of all of the buffers' pixels
	template <typename Targets>
	bool d3d_clear_everywhere(const Targets& targets)
	{
		const auto& regs = rsx::method_registers;
		return !regs.scissor_origin_x() && !regs.scissor_origin_y() &&
			regs.scissor_width() >= targets.targets_now_width && regs.scissor_height() >= targets.targets_now_height;
	}

	// The same for depth, which Direct3D makes no copy of a part of
	const char* const s_image_depth_text =
		"#version 450\n"
		"layout(set=1, binding=0) uniform sampler2D image_from;\n"
		"layout(location=0) in vec2 image_at;\n"
		"void main()\n"
		"{\n"
		"	gl_FragDepth = textureLod(image_from, image_at, 0.).x;\n"
		"}\n";

	// And between the two kinds, as the console's memory has them: depth in
	// the upper 24 bits of a word, which are a colour's alpha, red and
	// green, and stencil in the lowest eight, its blue
	const char* const s_image_depth_colour_text =
		"#version 450\n"
		"layout(set=1, binding=0) uniform sampler2D image_from;\n"
		"layout(set=1, binding=1) uniform usampler2D image_stencil;\n"
		"layout(location=0) in vec2 image_at;\n"
		"layout(location=0) out vec4 image_to;\n"
		"void main()\n"
		"{\n"
		"	ivec2 at = ivec2(image_at * vec2(textureSize(image_stencil, 0)));\n"
		"	uint depth = uint(round(texelFetch(image_from, at, 0).x * 16777215.));\n"
		"	uint stencil = texelFetch(image_stencil, at, 0).y;\n"
		"	image_to = vec4(float((depth >> 8) & 255u), float(depth & 255u), float(stencil), float(depth >> 16)) / 255.;\n"
		"}\n";
	const char* const s_image_colour_depth_text =
		"#version 450\n"
		"layout(set=1, binding=0) uniform sampler2D image_from;\n"
		"layout(location=0) in vec2 image_at;\n"
		"void main()\n"
		"{\n"
		"	uvec4 texel = uvec4(texelFetch(image_from, ivec2(image_at * vec2(textureSize(image_from, 0))), 0) * 255. + 0.5);\n"
		"	uint depth = (texel.w << 16) | (texel.x << 8) | texel.y;\n"
		// depth / (2^24 - 1) to the nearest float, which is always the one
		// after depth / 2^24: a GPU need not divide exactly
		"	gl_FragDepth = depth != 0u ? uintBitsToFloat(floatBitsToUint(float(depth) * 0.000000059604644775390625) + 1u) : 0.;\n"
		"}\n";

	// A pixel shader need not be able to write stencil: it is written bit
	// by bit, and a pixel that has not the bit is left out. The bit is the
	// viewport's depth, in eighths
	const char* const s_image_stencil_text =
		"#version 450\n"
		"layout(set=1, binding=0) uniform usampler2D image_from;\n"
		"layout(location=0) in vec2 image_at;\n"
		"void main()\n"
		"{\n"
		"	uint stencil = texelFetch(image_from, ivec2(image_at * vec2(textureSize(image_from, 0))), 0).y;\n"
		"	if (((stencil >> uint(gl_FragCoord.z * 8. + 0.5)) & 1u) == 0u) discard;\n"
		"}\n";
	const char* const s_image_colour_stencil_text =
		"#version 450\n"
		"layout(set=1, binding=0) uniform sampler2D image_from;\n"
		"layout(location=0) in vec2 image_at;\n"
		"void main()\n"
		"{\n"
		"	uint stencil = uint(texelFetch(image_from, ivec2(image_at * vec2(textureSize(image_from, 0))), 0).z * 255. + 0.5);\n"
		"	if (((stencil >> uint(gl_FragCoord.z * 8. + 0.5)) & 1u) == 0u) discard;\n"
		"}\n";

	// What drawing depth does to the stencil: none of it is left, and then
	// one bit of it is set (bit), or it is all set to nothing with the
	// depth (8 and above)
	rsx_d3d11_depth_key d3d_image_depth_key(u32 bit)
	{
		rsx_d3d11_depth_key key;
		std::memset(&key, 0, sizeof(key));
		key.depth_func = CELL_GCM_ALWAYS;
		key.depth_test = key.depth_write = bit >= 8;
		key.depth_stencil_test = 1;
		key.depth_stencil_read = 0xFF;
		key.depth_stencil_write = static_cast<u8>(bit >= 8 ? 0xFF : 1u << bit);
		key.depth_front = { CELL_GCM_ALWAYS, CELL_GCM_REPLACE, CELL_GCM_REPLACE, CELL_GCM_REPLACE };
		key.depth_back = key.depth_front;
		return key;
	}

	template <typename Target> bool d3d_is_depth(const Target& target) { return target.target_format == DXGI_FORMAT_UNKNOWN; }

	// The part of a picture a copy takes, as that program is told it
	void d3d_image_words(const rsx_image_region& region, u32 width, u32 height, f32* words)
	{
		words[0] = region.region_left / static_cast<f32>(width);
		words[1] = region.region_top / static_cast<f32>(height);
		words[2] = (region.region_right - region.region_left) / static_cast<f32>(width);
		words[3] = (region.region_bottom - region.region_top) / static_cast<f32>(height);
	}

	// How many of the console's texels one of a buffer's is
	template <typename Target> u32 d3d_across(const Target& target) { return std::max<u32>(target.target_across, 1); }
	template <typename Target> u32 d3d_down(const Target& target) { return std::max<u32>(target.target_down, 1); }

	const f32 s_d3d_nothing[4]{};

	template <typename Target> int d3d_drawn_texel(const Target& target);

	// Whether a buffer has what was drawn to it, and nothing was written to
	// that memory since; and where it is there. One whose place another
	// took has it as well
	template <typename Target>
	bool d3d_holds(const Target& target)
	{
		return target.target_texture && target.target_writes && target.target_pitch && (target.target_address ? !target.target_stale : target.target_kept);
	}

	template <typename Target> u32 d3d_place(const Target& target) { return target.target_address ? target.target_address : target.target_was; }

	// Whether the memory of a buffer is all in that of another
	template <typename Target>
	bool d3d_covers(const Target& other, const Target& target)
	{
		const u32 pitch = target.target_pitch;
		const u32 at = d3d_place(other);
		const u32 place = d3d_place(target);
		if (!pitch || other.target_pitch != pitch || at > place)
		{
			return false;
		}

		const u32 x = (place - at) % pitch;
		const u32 y = (place - at) / pitch;
		return x + target.target_width * d3d_across(target) * target.target_texel <= other.target_width * d3d_across(other) * other.target_texel &&
			y + target.target_height * d3d_down(target) <= other.target_height * d3d_down(other);
	}

	// A part of a buffer, counted in the console's texels, counted in the
	// buffer's own
	template <typename Target>
	void d3d_image_samples(const Target& target, rsx_image_region& region)
	{
		const u32 across = d3d_across(target);
		const u32 down = d3d_down(target);
		if (across == 1 && down == 1)
		{
			return;
		}

		region.region_left /= across;
		region.region_right /= across;
		region.region_top /= down;
		region.region_bottom /= down;

		// Made smaller by just that much, it is texel for texel: how the
		// game makes a picture of its samples
		const f32 x = std::floor(region.region_left);
		const f32 y = std::floor(region.region_top);
		region.region_exact = x >= 0.f && y >= 0.f && x == region.region_left && y == region.region_top &&
			region.region_right - x == static_cast<f32>(region.region_width) && region.region_bottom - y == static_cast<f32>(region.region_height) &&
			region.region_right <= static_cast<f32>(target.target_width) && region.region_bottom <= static_cast<f32>(target.target_height);
		region.region_x = region.region_exact ? static_cast<u32>(x) : 0;
		region.region_y = region.region_exact ? static_cast<u32>(y) : 0;
	}

	// The top left of a picture, as much of it as another has room for
	// Bytes of a colour buffer's texel
	u32 d3d_format_size(DXGI_FORMAT format)
	{
		switch (format)
		{
		case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
		case DXGI_FORMAT_R16G16B16A16_FLOAT: return 8;
		case DXGI_FORMAT_R8G8_UNORM: return 2;
		case DXGI_FORMAT_R8_UNORM: return 1;
		default: return 4;
		}
	}

	bool d3d_image_whole(u32 width, u32 height, u32 to_width, u32 to_height, rsx_image_region& region)
	{
		rsx_image_copy copy{};
		copy.copy_width = copy.copy_scaled_width = width;
		copy.copy_height = copy.copy_scaled_height = height;
		copy.copy_clip_width = to_width;
		copy.copy_clip_height = to_height;
		return rsx_image_region_of(&copy, 0, 0, width, height, &region);
	}

	template <typename Target>
	bool d3d_image_shown(const Target& target, u32 to_width, u32 to_height, rsx_image_region& region)
	{
		if (!d3d_image_whole(target.target_width * d3d_across(target), target.target_height * d3d_down(target), to_width, to_height, region))
		{
			return false;
		}

		d3d_image_samples(target, region);
		return true;
	}

	// Its sampler: the nearest texel or a mixture, and none past the edge
	rsx_d3d11_sampler_key d3d_image_sampler(bool interpolate)
	{
		rsx_d3d11_sampler_key key;
		std::memset(&key, 0, sizeof(key));
		key.sampler_min = interpolate ? 2 : 1;  // CELL_GCM_TEXTURE_LINEAR, NEAREST
		key.sampler_mag = interpolate ? 2 : 1;
		key.sampler_wrap_s = 3;                 // CELL_GCM_TEXTURE_CLAMP_TO_EDGE
		key.sampler_wrap_t = 3;
		key.sampler_wrap_r = 3;
		key.sampler_anisotropy = 1;
		return key;
	}

	// The workers that make programs that are new while the game goes on,
	// when they run: nothing is drawn with such a program, or read of it,
	// until it is made.
	rsx_call_workers* s_d3d11_workers = nullptr;

	template <typename Shader>
	struct d3d11_shader
	{
		Shader* d3d_handle = nullptr;

		// The game's program: the cache's own copy, which stays
		const void* d3d_game = nullptr;

		// Set last: until it is, all of the program is the worker's
		mutable retro_atomic_int_t d3d_ready;

		d3d11_shader()
		{
			retro_atomic_store_release_int(&d3d_ready, 0);
		}

		~d3d11_shader()
		{
			if (d3d_handle) d3d_handle->Release();
		}

		bool usable() const
		{
			return !!retro_atomic_load_acquire_int(&d3d_ready);
		}
	};

	// What a worker is given: the call of a program's kind, with it
	struct d3d11_new_program
	{
		void (*make)(d3d11_new_program* self) = nullptr;
	};

	struct d3d11_vertex_program : d3d11_new_program, VKVertexProgram, d3d11_shader<ID3D11VertexShader>
	{
		using game_type = RSXVertexProgram;
		static constexpr char d3d_kind = 'v';
		static constexpr auto d3d_domain = ::glsl::glsl_vertex_program;

		HRESULT create(const u8* bytes, usz size)
		{
			return lr_d3d11_device()->CreateVertexShader(bytes, size, nullptr, &d3d_handle);
		}
	};

	struct d3d11_fragment_program : d3d11_new_program, VKFragmentProgram, d3d11_shader<ID3D11PixelShader>
	{
		using game_type = RSXFragmentProgram;
		static constexpr char d3d_kind = 'f';
		static constexpr auto d3d_domain = ::glsl::glsl_fragment_program;

		HRESULT create(const u8* bytes, usz size)
		{
			return lr_d3d11_device()->CreatePixelShader(bytes, size, nullptr, &d3d_handle);
		}
	};

	// From the game's code to its text, from that to the bytecode, and the
	// shader object: any thread, once for a program
	template <typename Program>
	void d3d11_program_make(d3d11_new_program* self)
	{
		auto& program = *static_cast<Program*>(self);
		const u8* bytes = nullptr;
		usz size = 0;
		u64 hash = 0;
		bool lent = false;

		program.Decompile(*static_cast<const typename Program::game_type*>(program.d3d_game));

		if (!d3d_bytecode(Program::d3d_kind, program.shader.get_source(), Program::d3d_domain, ::glsl::glsl_bytecode_dxbc, bytes, size, hash, lent) ||
			FAILED(program.create(bytes, size)) || !program.d3d_handle)
		{
			program.d3d_handle = nullptr;
			rsx_log.error("Direct3D 11: %s program %u could not be made", Program::d3d_kind == 'v' ? "vertex" : "fragment", program.id);
			return;
		}

		retro_atomic_store_release_int(&program.d3d_ready, 1);
	}

	void d3d11_worker_call(void* thing)
	{
		auto* program = static_cast<d3d11_new_program*>(thing);
		program->make(program);
	}

	// Direct3D 11 links nothing: a draw has a vertex shader and a pixel
	// shader, and its state apart from them. The cache's pipelines are not
	// used.
	struct d3d11_no_pipeline
	{
	};

	// A frame that lacks something for a program that is new to this
	// computer (Common/rsx_frames_lack.h), with the renderers' own targets
	struct d3d_frames_lack : rsx_frames_lack
	{
		template <typename Targets>
		static u32 addresses(const Targets& targets, u32 (&to)[5])
		{
			u32 count = 0;

			for (; count < targets.targets_now_colours_count && count < 4; ++count)
			{
				to[count] = targets.targets_now_colours[count]->target_address;
			}

			if (targets.targets_now_depth)
			{
				to[count++] = targets.targets_now_depth->target_address;
			}

			return count;
		}

		// A draw to these was left out
		template <typename Targets>
		void skipped(const Targets& targets)
		{
			u32 to[5];
			rsx_frames_lack_left_out(this, to, addresses(targets, to));
		}

		// What is drawn to these is of a picture that lacks something, since then
		template <typename Targets>
		void lacks(const Targets& targets, u32 since)
		{
			u32 to[5];
			rsx_frames_lack_pass(this, since, to, addresses(targets, to));
		}

		// One picture copied into another, or a part of it
		void copied(u32 from, u32 to)
		{
			if (rsx_frames_lack_recent(this))
			{
				rsx_frames_lack_pass(this, rsx_frames_lack_since(this, from), &to, 1);
			}
		}

		bool shown(const rsx::display_flip_info_t& info)
		{
			return !info.emu_flip || rsx_frames_lack_shown(this, info.buffer);
		}
	};

	struct d3d11_no_properties
	{
		u32 unused;
		bool operator==(const d3d11_no_properties&) const = default;
	};

	struct d3d11_traits
	{
		using vertex_program_type = d3d11_vertex_program;
		using fragment_program_type = d3d11_fragment_program;
		using pipeline_type = d3d11_no_pipeline;
		using pipeline_storage_type = std::unique_ptr<d3d11_no_pipeline>;
		using pipeline_properties = d3d11_no_properties;

		template <typename Program>
		static void make(const typename Program::game_type& game, Program& program, usz ID)
		{
			program.id = static_cast<u32>(ID);
			program.d3d_game = &game;
			program.make = &d3d11_program_make<Program>;

			const auto give = [&]
			{
				const auto thing = static_cast<d3d11_new_program*>(&program);
				return rsx::current_draw_goes_first() ? rsx_call_workers_give_first(s_d3d11_workers, thing) : rsx_call_workers_give(s_d3d11_workers, thing);
			};

			if (!s_d3d11_workers || !give())
			{
				// No workers, or they have all they can hold
				program.make(&program);
			}
		}

		static void recompile_fragment_program(const RSXFragmentProgram& RSXFP, fragment_program_type& program, usz ID)
		{
			make(RSXFP, program, ID);
		}

		static void recompile_vertex_program(const RSXVertexProgram& RSXVP, vertex_program_type& program, usz ID)
		{
			make(RSXVP, program, ID);
		}

		static void validate_pipeline_properties(const vertex_program_type&, const fragment_program_type&, pipeline_properties&)
		{
		}
	};

	struct d3d11_program_cache : public program_state_cache<d3d11_traits>
	{
		const d3d11_vertex_program& vertex_program(rsx::program_cache_hint_t* hint, const RSXVertexProgram& vp)
		{
			const auto found = search_vertex_program(hint, vp);
			made_new |= !std::get<1>(found);
			return std::get<0>(found);
		}

		const d3d11_fragment_program& fragment_program(rsx::program_cache_hint_t* hint, const RSXFragmentProgram& fp)
		{
			const auto found = search_fragment_program(hint, fp);
			made_new |= !std::get<1>(found);
			return std::get<0>(found);
		}

		// Whether one was asked for that was not there
		bool made_new = false;

		// What the game's programs are kept by between runs (rsx_cache.h)
		u64 get_hash(const RSXVertexProgram& vp) { return program_hash_util::vertex_program_utils::get_vertex_program_ucode_hash(vp); }
		u64 get_hash(const RSXFragmentProgram& fp) { return program_hash_util::fragment_program_utils::get_fragment_program_ucode_hash(fp); }

		void preload_programs(rsx::program_cache_hint_t* hint, const RSXVertexProgram& vp, const RSXFragmentProgram& fp)
		{
			search_vertex_program(hint, vp);
			search_fragment_program(hint, fp);
		}

		u64 get_hash(const d3d11_no_properties&) { return 0; }

		void add_pipeline_entry(const RSXVertexProgram&, const RSXFragmentProgram&, const d3d11_no_properties&)
		{
			// The two programs are all there is of it
		}
	};

	// A texture as a draw has it: of no format when there is none this
	// renderer can give the program, which is what makes the program's
	// lookups of it not counted
	struct d3d11_sampled_texture : rsx::sampled_image_descriptor_base
	{
		ID3D11ShaderResourceView* view = nullptr;
		ID3D11ShaderResourceView* stencil = nullptr; // of a depth buffer
		ID3D11SamplerState* sampler = nullptr;
		rsx_d3d11_target* surface = nullptr; // what it is of, when the game drew it
		// The order its channels are read in, as the program is told it
		u32 swizzle_bits = 0;

		u32 encoded_component_map() const override { return swizzle_bits; }
	};

	// A guest thread that wrote to a texture's memory could leave no note of
	// it (guest_page_locks.h): every texture is then read again
	retro_atomic_int_t s_d3d11_textures_all_written;

	// How many buffers have closed their memory to the game (d3d_memory_close)
	retro_atomic_int_t s_d3d_closed;

	// The pages of that memory each as what is counted for it says: closed,
	// read-only or neither, a run of them at a time. fewer: what is counted
	// still, and is about to be given up. A page that is somebody else's is
	// left.
	void d3d_memory_protect(u32 first, u32 last, u32 fewer_read_only, u32 fewer_no_access)
	{
		u32 run_start = 0;
		u32 run_pages = 0;
		utils::protection run_as = utils::protection::rw;

		const auto flush_run = [&]()
		{
			if (run_pages)
			{
				rsx::mm_protect(vm::base(run_start), u64{run_pages} * 4096u, run_as);
				run_pages = 0;
			}
		};

		for (u64 page = first; page <= last; page += 4096)
		{
			u32 read_only = 0;
			u32 no_access = 0;
			rsx_page_locks_get(static_cast<u32>(page), &read_only, &no_access);

			if (rsx_page_locks_held(static_cast<u32>(page)))
			{
				flush_run();
				continue;
			}

			const auto as = no_access > fewer_no_access ? utils::protection::no : read_only > fewer_read_only ? utils::protection::ro : utils::protection::rw;
			if (run_pages && as != run_as)
			{
				flush_run();
			}

			if (!run_pages)
			{
				run_start = static_cast<u32>(page);
				run_as = as;
			}

			run_pages++;
		}

		flush_run();
	}

	// Writes to that memory are told of from here on: its pages are
	// counted as locked and made read-only (the count first, so that a
	// guest thread that faults there finds it), to be done before the
	// memory is read. For a texture, or for a buffer the game draws to.
	void d3d11_memory_watch(u32* watched_first, u32* watched_last, bool* watched, u32 first, u32 last)
	{
		*watched_first = first & ~4095u;
		*watched_last = last | 4095u;
		*watched = true;

		rsx_page_locks_add(*watched_first, *watched_last, 0);

		if (retro_atomic_load_acquire_int(&s_d3d_closed))
		{
			// Some of it may be closed, which it stays
			d3d_memory_protect(*watched_first, *watched_last, 0, 0);
			return;
		}

		rsx::mm_protect(vm::base(*watched_first), u64{*watched_last} - *watched_first + 1, utils::protection::ro);
	}

	// No longer: the pages nothing else has locked are made writable, a run
	// of them at a time, and then the count is given up - in that order, so
	// that no page is read-only with nobody counted for it. unmapped: the
	// memory is going, and its protection with it.
	void d3d11_memory_unwatch(u32 watched_first, u32 watched_last, bool* watched, bool unmapped)
	{
		if (!*watched)
		{
			return;
		}

		if (!unmapped)
		{
			u32 run_start = 0;
			u32 run_pages = 0;

			const auto flush_run = [&]()
			{
				if (run_pages)
				{
					utils::memory_protect(vm::base(run_start), u64{run_pages} * 4096u, utils::protection::rw);
					run_pages = 0;
				}
			};

			for (u64 page = watched_first; page <= watched_last; page += 4096)
			{
				u32 read_only = 0;
				u32 no_access = 0;
				rsx_page_locks_get(static_cast<u32>(page), &read_only, &no_access);

				if (read_only <= 1 && !no_access && !rsx_page_locks_held(static_cast<u32>(page)))
				{
					if (!run_pages)
					{
						run_start = static_cast<u32>(page);
					}

					run_pages++;
				}
				else
				{
					flush_run();
				}
			}

			flush_run();
		}

		rsx_page_locks_remove(watched_first, watched_last, 0);
		*watched = false;
	}

	template <typename Texture>
	void d3d11_texture_unwatch(Texture* texture, bool unmapped)
	{
		d3d11_memory_unwatch(texture->texture_first, texture->texture_last, &texture->texture_watched, unmapped);
	}

	// The colour buffers and after them the depth buffers, by one number
	constexpr u32 d3d_targets_all = RSX_D3D11_TARGETS_MAX * 2;
	template <typename Backend>
	auto& d3d_target_of(Backend& draw, u32 number)
	{
		return number < RSX_D3D11_TARGETS_MAX ? draw.targets.targets_colour[number] : draw.targets.targets_depth[number - RSX_D3D11_TARGETS_MAX];
	}

	// The bytes of the console's memory a buffer stands for
	template <typename Target>
	u32 d3d_memory_size(const Target& target)
	{
		return target.target_tiled_size ? target.target_tiled_size
			: target.target_pitch * (target.target_height * d3d_down(target) - 1) + target.target_width * d3d_across(target) * target.target_texel;
	}

	// What is in memory of a buffer in a page it does not fill; 0 for one it
	// does, or is not in
	template <typename Target>
	u64 d3d_memory_edge(const Target& target, u32 page)
	{
		const u64 place = d3d_place(target);
		const u64 end = place + d3d_memory_size(target);
		const u64 first = std::max<u64>(place, page);
		const u64 last = std::min<u64>(end, u64{page} + 4096);
		return first >= last || last - first == 4096 ? 0 : xxh3_64(vm::get_super_ptr<u8>(static_cast<u32>(first)), last - first, 1) | 1;
	}

	template <typename Target>
	void d3d_memory_edges(Target* target)
	{
		if (target->target_pitch && target->target_height && d3d_place(*target))
		{
			const u32 place = d3d_place(*target);
			target->target_edges[0] = d3d_memory_edge(*target, place & ~4095u);
			target->target_edges[1] = d3d_memory_edge(*target, (place + d3d_memory_size(*target) - 1) & ~4095u);
		}
	}

	// d3d11_memory_watch for a buffer, whose edges are then looked at when a
	// write in their pages is told of
	template <typename Target>
	void d3d_target_watch(Target* target, u32 first, u32 last)
	{
		d3d11_memory_watch(&target->target_first, &target->target_last, &target->target_watched, first, last);
		d3d_memory_edges(target);
	}

	// Whether the game wrote to the buffer's memory, when it wrote somewhere
	// in that page: a page it begins or ends in has other things too - often a
	// program, which the game changes for every draw
	template <typename Target>
	bool d3d_memory_touched(const Target& target, u32 page)
	{
		const u32 place = d3d_place(target);
		if (!target.target_pitch || !target.target_height || !place)
		{
			return true;
		}

		const u64 end = u64{place} + d3d_memory_size(target);
		if (page >= end || u64{page} + 4096 <= place)
		{
			return false;
		}

		const u64 edge = d3d_memory_edge(target, page);
		return !edge || edge != target.target_edges[page == (place & ~4095u) ? 0 : 1];
	}

	// The memory of a buffer that was drawn to is not what was drawn: closed
	// to the game, which asks for it by reading it (on_access_violation).
	// first, last: its bytes. The page it ends in, when it does not fill it, is
	// left open but for one that has no other: what is behind it there is
	// often read, and whoever reads the picture comes to the others first
	template <typename Target>
	void d3d_memory_close(Target* target, u32 first, u32 last)
	{
		target->target_behind_first = first & ~4095u;
		target->target_behind_last = last | 4095u;
		if (const u32 end = (last + 1) & ~4095u; last + 1 > last && end > target->target_behind_first)
		{
			target->target_behind_last = end - 1;
		}

		target->target_behind = true;
		retro_atomic_fetch_add_int(&s_d3d_closed, 1);
		rsx_page_locks_add(target->target_behind_first, target->target_behind_last, 1);
		rsx::mm_protect(vm::base(target->target_behind_first), u64{target->target_behind_last} - target->target_behind_first + 1, utils::protection::no);
	}

	// It is, or never will be: open again. unmapped: the memory is going
	template <typename Target>
	void d3d_memory_open(Target* target, bool unmapped)
	{
		if (!target->target_behind)
		{
			return;
		}

		if (!unmapped)
		{
			d3d_memory_protect(target->target_behind_first, target->target_behind_last, 0, 1);
		}

		rsx_page_locks_remove(target->target_behind_first, target->target_behind_last, 1);
		retro_atomic_fetch_sub_int(&s_d3d_closed, 1);
		target->target_behind = false;
		target->target_back = 0;
		target->target_back_asked = false;
	}

	// The game wrote where the buffer stands, or that memory is going: what
	// was drawn is no longer what is there
	template <typename Target>
	void d3d11_target_unwatch(Target* target, bool unmapped)
	{
		if (unmapped)
		{
			d3d_memory_open(target, true);
		}

		if (target->target_watched)
		{
			d3d11_memory_unwatch(target->target_first, target->target_last, &target->target_watched, unmapped);
			target->target_stale = true;
			target->target_unsure = false;
			target->target_kept = false;
		}
	}

	void d3d11_target_release(void*, rsx_d3d11_target* target)
	{
		d3d_memory_open(target, false);
		d3d11_memory_unwatch(target->target_first, target->target_last, &target->target_watched, false);
	}

	void d3d11_texture_release(void*, rsx_d3d11_texture* texture)
	{
		d3d11_texture_unwatch(texture, false);
	}

	// A block on a heap, and whether it is still there
	struct d3d_block
	{
		u32 offset = 0;
		u32 epoch = umax;
	};

	// The blocks a draw's programs read as constant buffers
	enum class d3d_env : u32
	{
		vertex_env,
		vertex_constants,
		fragment_env,
		fragment_constants,
		texture_params,
		// what the vertex program ran with the frame before, for a draw
		// that says where its vertices were
		vertex_before,
		count
	};

	// A draw's geometry as it was put on the heaps, for the renderer to
	// draw
	struct d3d_geometry
	{
		rsx::primitive_type primitive;
		// RSX_SHADER_CONTROL_WIDE bits: drawn as wide_primitives quads
		u32 wide;
		u32 wide_primitives;
		// Through indices: index_count of them, of two bytes or four, at
		// index_offset of the heap's; game_indices when they are the
		// game's own and not ones made here
		bool indexed;
		bool index_short;
		bool game_indices;
		u32 index_offset;
		u32 index_count;
		// How often it is drawn, each with its own constants
		u32 instances;
	};

	// One draw's parameters, as the vertex program reads them (std430)
#pragma pack(push, 1)
	struct d3d_draw_parameters
	{
		u32 vertex_base_index;
		u32 vertex_index_offset;
		u32 draw_id;
		u32 xform_constants_offset;
		u32 vs_context_offset;
		u32 fs_constants_offset;
		u32 fs_context_offset;
		u32 fs_texture_base_index;
		u32 fs_stipple_pattern_offset;
		u32 reserved;
		s32 attrib_data[32];
	};
#pragma pack(pop)

	static_assert(sizeof(d3d_draw_parameters) == 168);

	constexpr u32 d3d_vertex_env_size = 96;
	constexpr u32 d3d_fragment_env_size = 32;
	constexpr u32 d3d_texture_params_size = 768;

	// How Direct3D 11 draws a primitive of the console's: its own kind where
	// it has one, else triangles or a line strip through indices made for it
	D3D11_PRIMITIVE_TOPOLOGY d3d11_topology(rsx::primitive_type mode)
	{
		switch (mode)
		{
		case rsx::primitive_type::points:
			return D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
		case rsx::primitive_type::lines:
			return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
		case rsx::primitive_type::line_loop:
		case rsx::primitive_type::line_strip:
			return D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP;
		case rsx::primitive_type::triangle_strip:
		case rsx::primitive_type::quad_strip:
			return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
		default:
			return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
		}
	}
}

struct D3D11GSRender::draw_state
{
	// The programs' bytecode as earlier runs left it: lent to the programs,
	// and here before them, so that it goes after they do
	d3d_pack pack;

	ID3D11Device* device = nullptr;
	ID3D11DeviceContext* context = nullptr;

	rsx_d3d11_heap_caps caps{};
	rsx_d3d11_states states{};
	rsx_d3d11_targets targets{};
	rsx_d3d11_textures textures{};
	// A level's texels on their way from the console's memory to Direct3D;
	// grown to the largest level seen and kept
	std::vector<u8> texels;
	// A frame the game wrote into memory itself, on its way to be shown
	rsx_d3d11_frame_upload frame_upload{};

	// A draw of points of a size or of lines of a width (wide_mode: one of
	// the vertex program's RSX_SHADER_CONTROL_WIDE bits, or none), and room
	// to work out its list of vertices in
	u32 wide_mode = 0;
	std::vector<u32> wide_stream;
	// The levels of the texture being made
	std::vector<rsx::subresource_layout> layouts;
	// The vertex data of this frame that is on the heap already
	rsx_vertex_ranges vertex_ranges{};
	// Writes to a texture's memory are told of (the host's pages are the
	// size the page table is kept by); else its contents are looked at
	// once between two flips, of which this is the count
	bool watch_textures = false;
	u32 frame = 1;
	// The swizzles the texture parameters were last written with
	u32 swizzles[16]{};
	bool ready = false;

	// A draw's vertex data, read by the vertex program as texels
	rsx_d3d11_heap attributes{};
	// Its parameters, read as words
	rsx_d3d11_heap parameters{};
	// Its indices
	rsx_d3d11_heap indices{};
	// The blocks its programs read as constant buffers, each kind on a heap
	// of its own: a block then starts a window (or, where Direct3D binds no
	// window, the buffer), and the place the program is told is always 0
	rsx_d3d11_heap vertex_env{};
	rsx_d3d11_heap vertex_constants{};
	rsx_d3d11_heap fragment_env{};
	rsx_d3d11_heap fragment_constants{};
	rsx_d3d11_heap texture_params{};
	rsx_d3d11_heap draw_index{};
	// The polygon stipple pattern, read as words by the fragment program
	rsx_d3d11_heap stipple{};
	// The instanced draws': where each constant of each instance is, and
	// the constants
	rsx_d3d11_heap instance_lookup{};
	rsx_d3d11_heap instance_constants{};
	u32 instance_lookup_offset = 0;
	u32 instance_constants_offset = 0;

	d3d_block vertex_env_block;
	d3d_block vertex_constants_block;
	d3d_block fragment_env_block;
	d3d_block fragment_constants_block;
	d3d_block texture_params_block;
	d3d_block stipple_block;
	u32 vertex_constants_size = 0;
	u32 fragment_constants_size = 0;

	d3d11_program_cache programs;
	std::unique_ptr<rsx::shaders_cache<d3d11_no_properties, d3d11_program_cache>> kept_programs;
	rsx_call_workers workers{};
	d3d_frames_lack frames_lack{};
	const d3d11_vertex_program* vertex_program = nullptr;
	const d3d11_fragment_program* fragment_program = nullptr;

	rsx::vertex_input_layout vertex_layout{};
	u32 parameters_offset = 0;
	u32 draw_index_offset = 0;

	// ---- what D3DGSRender asks of a renderer's draw_state ----

	using texture_type = rsx_d3d11_texture;
	using target_type = rsx_d3d11_target;
	using sampled_type = d3d11_sampled_texture;

	target_type* target_colour_at(u32 address) { return rsx_d3d11_targets_colour_at(&targets, address); }
	target_type* target_depth_at(u32 address) { return rsx_d3d11_targets_depth_at(&targets, address); }

	texture_type* texture_find(const rsx_d3d11_texture_key& key)
	{
		return rsx_d3d11_textures_find(&textures, &key);
	}

	texture_type* texture_add(const rsx_d3d11_texture_key& key, const rsx_d3d11_texture_format& format)
	{
		return rsx_d3d11_textures_add(&textures, device, &key, format.format_dxgi, format.format_view_dxgi);
	}

	// Where a level's texels are decoded to, in rows *row_pitch apart:
	// room of the renderer's, which Direct3D copies from
	void* texture_level_begin(texture_type*, u32, u32, u32 natural_pitch, u32 rows, u32 depth, bool, u32* row_pitch)
	{
		const usz level_size = usz{natural_pitch} * rows * depth;
		if (texels.size() < level_size + 8)
		{
			texels.resize(level_size + 8);
		}

		*row_pitch = natural_pitch;
		return texels.data();
	}

	// A level that needs nothing done to it, copied by Direct3D from where
	// the game has it
	void texture_level_lent(texture_type* texture, u32 level, u32 layer, const void* data, u32 row_pitch, u32 rows)
	{
		rsx_d3d11_texture_write(texture, context, level, layer, data, row_pitch, row_pitch * rows);
	}

	void texture_level_end(texture_type* texture, u32 level, u32 layer, void* data, u32 row_pitch, u32 rows, u32 depth, u8 fix)
	{
		rsx_d3d11_texel_copy(data, data, usz{row_pitch} * rows * depth, fix);
		rsx_d3d11_texture_write(texture, context, level, layer, data, row_pitch, row_pitch * rows);
	}

	void texture_done(texture_type*) {}

	void texture_copy_out(texture_type* texture, u32 level, u32 layer, target_type* to)
	{
		rsx_d3d11_texture_copy_out(texture, context, level, layer, to->target_texture);
	}

	// Room for two more textures: adding the second does not empty the
	// table the first is in
	void textures_room()
	{
		rsx_d3d11_textures_room(&textures, 2);
	}

	void texture_copy(texture_type* texture, u32 level, u32 layer, u32 x, u32 y, u32 z, target_type* from, u32 from_x, u32 from_y, u32 width, u32 height)
	{
		rsx_d3d11_texture_copy(texture, context, level, layer, x, y, z, from->target_texture, from_x, from_y, width, height);
	}

	void sampled_clear(sampled_type* sampled)
	{
		sampled->view = nullptr;
		sampled->stencil = nullptr;
		sampled->sampler = nullptr;
		sampled->surface = nullptr;
	}

	void sampled_set(sampled_type* sampled, texture_type* texture, target_type* surface, const rsx_d3d11_sampler_key& sampler)
	{
		sampled->view = surface ? surface->target_resource_view : texture->texture_view;
		sampled->stencil = surface ? surface->target_stencil_view : nullptr;
		sampled->surface = surface;
		sampled->sampler = rsx_d3d11_state_sampler(&states, &sampler);
	}

	rsx_d3d11_heap& env_heap(d3d_env kind)
	{
		switch (kind)
		{
		case d3d_env::vertex_env: return vertex_env;
		case d3d_env::vertex_constants: return vertex_constants;
		case d3d_env::fragment_env: return fragment_env;
		case d3d_env::fragment_constants: return fragment_constants;
		default: return texture_params;
		}
	}

	d3d_block& env_block(d3d_env kind)
	{
		switch (kind)
		{
		case d3d_env::vertex_env: return vertex_env_block;
		case d3d_env::vertex_constants: return vertex_constants_block;
		case d3d_env::fragment_env: return fragment_env_block;
		case d3d_env::fragment_constants: return fragment_constants_block;
		default: return texture_params_block;
		}
	}

	// A block is written when what it holds changed, and again when its
	// heap was started over since
	void env_begin() {}
	bool env_again() { return false; }

	bool env_gone(d3d_env kind)
	{
		return env_block(kind).epoch != env_heap(kind).heap_epoch;
	}

	void* env_alloc(d3d_env kind, u32 size)
	{
		auto& heap = env_heap(kind);
		auto& block = env_block(kind);
		void* mapping = rsx_d3d11_heap_alloc(&heap, context, size, RSX_D3D11_HEAP_WINDOW_ALIGN, &block.offset);
		if (mapping)
		{
			block.epoch = heap.heap_epoch;
		}

		return mapping;
	}

	bool stipple_gone() const
	{
		return stipple_block.epoch != stipple.heap_epoch;
	}

	void* stipple_alloc()
	{
		// 128 bytes at a time and nothing else: its place is a whole number
		// of the pattern's rows
		void* mapping = rsx_d3d11_heap_alloc(&stipple, context, 128, 16, &stipple_block.offset);
		if (mapping)
		{
			stipple_block.epoch = stipple.heap_epoch;
		}

		return mapping;
	}

	// The blocks written: each to the register its program names it by
	void env_bind(u32 vertex_constants_bytes, u32 fragment_constants_bytes)
	{
		const auto& vp = *vertex_program;
		const auto& fp = *fragment_program;

		rsx_d3d11_heap_flush(&stipple, context);
		context->PSSetShaderResources(fp.binding_table.polygon_stipple_params_location, 1, &stipple.heap_view);

		rsx_d3d11_heap_flush(&vertex_env, context);
		rsx_d3d11_heap_flush(&vertex_constants, context);
		rsx_d3d11_heap_flush(&fragment_env, context);
		rsx_d3d11_heap_flush(&fragment_constants, context);
		rsx_d3d11_heap_flush(&texture_params, context);

		rsx_d3d11_heap_bind_window(&vertex_env, &caps, context, 0,
			vp.binding_table.context_buffer_location, vertex_env_block.offset, d3d_vertex_env_size);

		if (vp.binding_table.cbuf_location != umax && vertex_constants_bytes)
		{
			rsx_d3d11_heap_bind_window(&vertex_constants, &caps, context, 0,
				vp.binding_table.cbuf_location, vertex_constants_block.offset, vertex_constants_bytes);
		}

		rsx_d3d11_heap_bind_window(&fragment_env, &caps, context, 1,
			fp.binding_table.context_buffer_location, fragment_env_block.offset, d3d_fragment_env_size);

		if (fp.binding_table.cbuf_location != umax && fragment_constants_bytes)
		{
			rsx_d3d11_heap_bind_window(&fragment_constants, &caps, context, 1,
				fp.binding_table.cbuf_location, fragment_constants_block.offset, fragment_constants_bytes);
		}

		rsx_d3d11_heap_bind_window(&texture_params, &caps, context, 1,
			fp.binding_table.tex_param_location, texture_params_block.offset, d3d_texture_params_size);
	}

	void* indices_alloc(u32 bytes, u32* offset)
	{
		return rsx_d3d11_heap_alloc(&indices, context, bytes, 256, offset);
	}

	void* attributes_alloc(u32 bytes, u32* offset)
	{
		return rsx_d3d11_heap_alloc(&attributes, context, bytes, 256, offset);
	}

	u32 attributes_epoch() const
	{
		return attributes.heap_epoch;
	}

	// The draw's parameters: one block of the heap's, which holds nothing
	// else, so that its place is a whole number of them
	d3d_draw_parameters* parameters_alloc()
	{
		return static_cast<d3d_draw_parameters*>(rsx_d3d11_heap_alloc(&parameters, context, 168u, 8, &parameters_offset));
	}

	// What an instanced draw's program reads: see d3d_load_instances
	void* instance_lookup_alloc(u32 bytes)
	{
		return rsx_d3d11_heap_alloc(&instance_lookup, context, bytes, 16, &instance_lookup_offset);
	}

	void* instance_constants_alloc(u32 bytes)
	{
		return rsx_d3d11_heap_alloc(&instance_constants, context, bytes, 16, &instance_constants_offset);
	}

	// The block that says which parameters, and where a wide draw's list is
	u32* draw_index_alloc()
	{
		return static_cast<u32*>(rsx_d3d11_heap_alloc(&draw_index, context, 16, RSX_D3D11_HEAP_WINDOW_ALIGN, &draw_index_offset));
	}

	// ---- copies of pictures (D3DGSRender::d3d_copy_image) ----

	ID3D11VertexShader* image_vertex = nullptr;
	ID3D11PixelShader* image_fragment = nullptr;
	ID3D11PixelShader* image_depth = nullptr;
	ID3D11PixelShader* image_stencil = nullptr;
	ID3D11PixelShader* image_depth_colour = nullptr;
	ID3D11PixelShader* image_colour_depth = nullptr;
	ID3D11PixelShader* image_colour_stencil = nullptr;

	bool image_ready() const { return image_vertex && image_fragment; }
	bool image_depth_ready() const { return image_vertex && image_depth && image_stencil; }
	bool image_kinds_ready() const { return image_vertex && image_depth_colour && image_colour_depth && image_colour_stencil; }
	// Whether a buffer can be drawn into one of that format (one Direct3D
	// has no such buffers of is not made)
	bool image_into(DXGI_FORMAT) const { return image_ready(); }

	bool textures_drew = false; // whether a draw's textures needed any drawing

	void image_init()
	{
		const u8* bytes = nullptr;
		usz size = 0;
		u64 hash = 0;
		bool lent = false;

		if (!d3d_bytecode('v', s_image_vertex_text, ::glsl::glsl_vertex_program, ::glsl::glsl_bytecode_dxbc, bytes, size, hash, lent) ||
			FAILED(device->CreateVertexShader(bytes, size, nullptr, &image_vertex)))
		{
			image_vertex = nullptr;
		}

		if (!d3d_bytecode('f', s_image_fragment_text, ::glsl::glsl_fragment_program, ::glsl::glsl_bytecode_dxbc, bytes, size, hash, lent) ||
			FAILED(device->CreatePixelShader(bytes, size, nullptr, &image_fragment)))
		{
			image_fragment = nullptr;
		}

		const std::pair<const char*, ID3D11PixelShader**> rest[] =
		{
			{ s_image_depth_text, &image_depth },
			{ s_image_stencil_text, &image_stencil },
			{ s_image_depth_colour_text, &image_depth_colour },
			{ s_image_colour_depth_text, &image_colour_depth },
			{ s_image_colour_stencil_text, &image_colour_stencil }
		};

		for (const auto& [text, shader] : rest)
		{
			if (!d3d_bytecode('f', text, ::glsl::glsl_fragment_program, ::glsl::glsl_bytecode_dxbc, bytes, size, hash, lent) ||
				FAILED(device->CreatePixelShader(bytes, size, nullptr, shader)))
			{
				*shader = nullptr;
			}
		}

		if (!image_ready() || !image_depth_ready() || !image_kinds_ready())
		{
			rsx_log.warning("Direct3D 11: the program for scaled copies could not be made; they are made in memory");
		}
	}

	// ---- logic operations (d3d_logic_targets) ----

	target_type* logic_from[4]{};
	u32 logic_now = 3;

	// ---- clears Direct3D has not (clear_surface) ----

	ID3D11VertexShader* fill_vertex = nullptr;
	ID3D11PixelShader* fill_fragment = nullptr;

	void fill_init()
	{
		const u8* bytes = nullptr;
		usz size = 0;
		u64 hash = 0;
		bool lent = false;

		if (!d3d_bytecode('v', s_fill_vertex_text, ::glsl::glsl_vertex_program, ::glsl::glsl_bytecode_dxbc, bytes, size, hash, lent) ||
			FAILED(device->CreateVertexShader(bytes, size, nullptr, &fill_vertex)))
		{
			fill_vertex = nullptr;
		}

		if (!d3d_bytecode('f', s_fill_fragment_text, ::glsl::glsl_fragment_program, ::glsl::glsl_bytecode_dxbc, bytes, size, hash, lent) ||
			FAILED(device->CreatePixelShader(bytes, size, nullptr, &fill_fragment)))
		{
			fill_fragment = nullptr;
		}

		if (!fill_vertex || !fill_fragment)
		{
			rsx_log.warning("Direct3D 11: the program for clears of a part could not be made; they are left out");
		}
	}

	// Clears the scissor's part of the buffers that are drawn to by drawing
	// over it: colour (when it is not null), depth and stencil. Every draw
	// of the game's sets all of this again
	void fill(const d3d_clear* colour, bool clear_depth, f32 depth_value, bool clear_stencil, u8 stencil_value)
	{
		D3D11_RECT rect{};
		u32 words_at = 0;

		if (!fill_vertex || !fill_fragment || !d3d_clear_rect(targets, rect))
		{
			return;
		}

		f32* words = static_cast<f32*>(rsx_d3d11_heap_alloc(&draw_index, context, 16, RSX_D3D11_HEAP_WINDOW_ALIGN, &words_at));
		if (!words)
		{
			return;
		}

		const d3d_clear none{};
		const d3d_clear& to = colour ? *colour : none;
		std::memcpy(words, to.colour, 16);
		rsx_d3d11_heap_flush(&draw_index, context);

		const D3D11_VIEWPORT viewport{ static_cast<f32>(rect.left), static_cast<f32>(rect.top),
			static_cast<f32>(rect.right - rect.left), static_cast<f32>(rect.bottom - rect.top), depth_value, depth_value };
		const rsx_d3d11_blend_key blend = d3d_fill_blend();
		rsx_d3d11_depth_key keep;
		rsx_d3d11_depth_key set;
		rsx_d3d11_raster_key raster;
		std::memset(&keep, 0, sizeof(keep));
		std::memset(&raster, 0, sizeof(raster));
		std::memset(&set, 0, sizeof(set));
		set.depth_func = CELL_GCM_ALWAYS;
		set.depth_test = set.depth_write = clear_depth;
		set.depth_stencil_test = clear_stencil;
		set.depth_stencil_read = set.depth_stencil_write = 0xFF;
		set.depth_front = { CELL_GCM_ALWAYS, CELL_GCM_REPLACE, CELL_GCM_REPLACE, CELL_GCM_REPLACE };
		set.depth_back = set.depth_front;

		rsx_d3d11_queries_pause(&queries);
		context->RSSetViewports(1, &viewport);
		context->RSSetScissorRects(1, &rect);
		context->OMSetBlendState(rsx_d3d11_state_blend(&states, &blend), to.channels, 0xFFFFFFFFu);
		context->RSSetState(rsx_d3d11_state_raster(&states, &raster));
		context->VSSetShader(fill_vertex, nullptr, 0);
		context->PSSetShader(fill_fragment, nullptr, 0);
		rsx_d3d11_heap_bind_window(&draw_index, &caps, context, 0, 1, words_at, 16);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		if (colour)
		{
			context->OMSetDepthStencilState(rsx_d3d11_state_depth(&states, &keep), 0);

			for (u32 i = 0; i < targets.targets_now_colours_count; ++i)
			{
				auto* view = static_cast<ID3D11RenderTargetView*>(targets.targets_now_colours[i]->target_view);
				context->OMSetRenderTargets(1, &view, nullptr);
				context->Draw(3, 0);
			}
		}

		if ((clear_depth || clear_stencil) && targets.targets_now_depth)
		{
			context->OMSetDepthStencilState(rsx_d3d11_state_depth(&states, &set), stencil_value);
			context->OMSetRenderTargets(0, nullptr, static_cast<ID3D11DepthStencilView*>(targets.targets_now_depth->target_view));
			context->Draw(3, 0);
		}
	}

	// unscaled: at the game's own size, whatever the resolution scale is
	target_type* image_make(u32 address, u32 width, u32 height, DXGI_FORMAT format, target_type* keep, bool unscaled = false)
	{
		targets.targets_unscaled = unscaled;
		auto* made = rsx_d3d11_targets_colour_make(&targets, device, context, address, width, height, format, keep);
		targets.targets_unscaled = false;
		return made;
	}

	// width by height texels into its top left, from what write puts at a
	// row's start and as far apart as it is told
	template <typename Write>
	bool image_fill(target_type* to, u32 width, u32 height, Write write)
	{
		const u32 row_pitch = utils::align(width * d3d_format_size(to->target_format), 4u);
		if (texels.size() < usz{row_pitch} * height)
		{
			texels.resize(usz{row_pitch} * height);
		}

		write(texels.data(), row_pitch);
		const D3D11_BOX box{ 0, 0, 0, width, height, 1 };
		context->UpdateSubresource(to->target_texture, 0, &box, texels.data(), row_pitch, 0);
		return true;
	}

	void image_clear(target_type* to, const f32* colour = s_d3d_nothing)
	{
		context->ClearRenderTargetView(static_cast<ID3D11RenderTargetView*>(to->target_view), colour);
	}

	// Texel for texel; drawn where the two buffers are not of one scale
	void image_copy(target_type* from, target_type* to, u32 to_x, u32 to_y, const rsx_image_region& region)
	{
		rsx_image_region texels_region = region;
		u32 x = 0;
		u32 y = 0;

		if (d3d_image_copies(*from, *to, to_x, to_y, texels_region, x, y))
		{
			rsx_d3d11_targets_copy(context, from, texels_region.region_x, texels_region.region_y, to, x, y, texels_region.region_width, texels_region.region_height);
		}
		else if (d3d_is_depth(*to))
		{
			image_draw_depth(from, to, to_x, to_y, region);
		}
		else
		{
			image_draw(from, to, to_x, to_y, region, false);
		}
	}

	// What was seen of what the game draws
	rsx_d3d11_queries queries{};
	bool query_depends = false;   // draws are skipped by the GPU (rsx_d3d11_queries_skip)

	// How far ahead of the GPU it is drawn, and when the GPU starts
	rsx_d3d11_pace pace{};

	// A copy for the CPU to read (D3DGSRender::d3d_memory_back)
	rsx_d3d11_readback readback{};

	bool back_copy(u32 slot, target_type* from) { return rsx_d3d11_readback_copy(&readback, device, context, slot, from); }
	void back_kick() { context->Flush(); }
	const void* back_begin(u32 slot, bool wait, u32* row_pitch, const u8**, u32*) { return rsx_d3d11_readback_texels(&readback, context, slot, wait, row_pitch); }
	void back_end(u32 slot) { rsx_d3d11_readback_end(&readback, context, slot); }

	// Whether that copy is there; and for a thread of the game to wait for
	// it, later than until the one it has to: false, it cannot
	bool back_done(u32 slot)
	{
		u32 row_pitch = 0;
		const bool done = rsx_d3d11_readback_texels(&readback, context, slot, false, &row_pitch) != nullptr;
		if (done)
		{
			rsx_d3d11_readback_end(&readback, context, slot);
		}
		return done;
	}

	bool back_later(u32 slot, rsx_guest_later_t& later)
	{
		UINT64 value = 0;
		if (later.later_fence && later.later_value >= readback.readback_slots[slot].slot_value)
		{
			return readback.readback_slots[slot].slot_value != 0;
		}

		void* fence = rsx_d3d11_readback_fence_of(&readback, slot, &value);
		if (!fence)
		{
			return false;
		}

		back_later_drop(later);
		later = { &rsx_d3d11_readback_wait, fence, value };
		return true;
	}

	static void back_later_drop(rsx_guest_later_t& later)
	{
		if (later.later_fence)
		{
			rsx_d3d11_readback_wait(later.later_fence, 0); // (not for long)
		}
		later = {};
	}

	// Every draw of the game's sets all of this again
	void image_draw(target_type* from, target_type* to, u32 to_x, u32 to_y, const rsx_image_region& region, bool interpolate)
	{
		image_draw(from, to, d3d_image_rect<D3D11_RECT>(to_x, to_y, region, to->target_scale), region, interpolate);
	}

	// Into that part of to's own texels
	void image_draw(target_type* from, target_type* to, const RECT& part, const rsx_image_region& region, bool interpolate)
	{
		image_pass(from, static_cast<ID3D11RenderTargetView*>(to->target_view), nullptr, part, region, interpolate, 8, to->target_format);
	}

	target_type* image_make_depth(u32 address, u32 width, u32 height, target_type* keep, bool unscaled = false)
	{
		targets.targets_unscaled = unscaled;
		auto* made = rsx_d3d11_targets_depth_make(&targets, device, context, address, width, height, keep);
		targets.targets_unscaled = false;
		return made;
	}

	void image_clear_depth(target_type* to, f32 depth = 1.f, u8 stencil = 255)
	{
		context->ClearDepthStencilView(static_cast<ID3D11DepthStencilView*>(to->target_view), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, depth, stencil);
	}

	// The nearest texel always: between two depths there is nothing. From
	// depth or from colour, and the stencil with it
	void image_draw_depth(target_type* from, target_type* to, u32 to_x, u32 to_y, const rsx_image_region& region)
	{
		image_draw_depth(from, to, d3d_image_rect<D3D11_RECT>(to_x, to_y, region, to->target_scale), region);
	}

	void image_draw_depth(target_type* from, target_type* to, const RECT& part, const rsx_image_region& region)
	{
		for (u32 bit = 9; bit--;)
		{
			image_pass(from, nullptr, static_cast<ID3D11DepthStencilView*>(to->target_view), part, region, false, bit);
		}
	}

	// Into the one or the other, its part scissor. bit: of the stencil, or 8 for the depth
	void image_pass(target_type* from, ID3D11RenderTargetView* target, ID3D11DepthStencilView* target_depth, const D3D11_RECT& scissor, const rsx_image_region& region, bool interpolate, u32 bit = 8, DXGI_FORMAT to_format = DXGI_FORMAT_B8G8R8A8_UNORM)
	{
		const bool from_depth = d3d_is_depth(*from);
		// Depth of 16 bits is one channel of them as it is read
		const bool as_colour = from_depth && to_format != DXGI_FORMAT_R16_UNORM;
		u32 words_at = 0;
		void* words = rsx_d3d11_heap_alloc(&draw_index, context, 16, RSX_D3D11_HEAP_WINDOW_ALIGN, &words_at);
		if (!words)
		{
			return;
		}

		d3d_image_words(region, from->target_width, from->target_height, static_cast<f32*>(words));
		rsx_d3d11_heap_flush(&draw_index, context);

		const D3D11_VIEWPORT viewport{ static_cast<f32>(scissor.left), static_cast<f32>(scissor.top),
			static_cast<f32>(scissor.right - scissor.left), static_cast<f32>(scissor.bottom - scissor.top), bit < 8 ? bit / 8.f : 0.f, bit < 8 ? bit / 8.f : 1.f };
		const rsx_d3d11_sampler_key sampler_key = d3d_image_sampler(interpolate);
		ID3D11SamplerState* sampler = rsx_d3d11_state_sampler(&states, &sampler_key);
		const f32 factor[4]{};
		rsx_d3d11_blend_key blend;
		rsx_d3d11_depth_key depth;
		rsx_d3d11_raster_key raster;
		std::memset(&blend, 0, sizeof(blend));
		std::memset(&depth, 0, sizeof(depth));
		std::memset(&raster, 0, sizeof(raster));
		blend.blend_targets = 1;
		blend.blend_write[0] = 15;
		depth.depth_func = CELL_GCM_ALWAYS;
		if (target_depth)
		{
			depth = d3d_image_depth_key(bit);
		}

		rsx_d3d11_queries_pause(&queries);
		context->OMSetRenderTargets(target ? 1 : 0, target ? &target : nullptr, target_depth);
		context->RSSetViewports(1, &viewport);
		context->RSSetScissorRects(1, &scissor);
		context->OMSetBlendState(rsx_d3d11_state_blend(&states, &blend), factor, 0xFFFFFFFFu);
		context->OMSetDepthStencilState(rsx_d3d11_state_depth(&states, &depth), bit < 8 ? 0xFF : 0);
		context->RSSetState(rsx_d3d11_state_raster(&states, &raster));
		context->VSSetShader(image_vertex, nullptr, 0);
		context->PSSetShader(!target_depth ? (as_colour ? image_depth_colour : image_fragment)
			: bit < 8 ? (from_depth ? image_stencil : image_colour_stencil)
			: (from_depth ? image_depth : image_colour_depth), nullptr, 0);
		rsx_d3d11_heap_bind_window(&draw_index, &caps, context, 0, 1, words_at, 16);
		ID3D11ShaderResourceView* const views[2] = { bit < 8 && from_depth ? from->target_stencil_view : from->target_resource_view, from->target_stencil_view };
		context->PSSetShaderResources(0, 2, views);
		context->PSSetSamplers(0, 1, &sampler);
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->Draw(3, 0);

		// The game may draw to the picture next
		ID3D11ShaderResourceView* const none[2]{};
		context->PSSetShaderResources(0, 2, none);
	}

	// ---- the overlays (d3d_draw_overlay) ----

	ID3D11VertexShader* overlay_vertex = nullptr;
	ID3D11PixelShader* overlay_fragment = nullptr;
	ID3D11ShaderResourceView* overlay_none[2]{};    // read where a draw has no picture: one, and an array
	ID3D11RenderTargetView* overlay_target = nullptr;
	d3d_overlay_pictures<ID3D11ShaderResourceView*> overlay_pictures;
	std::vector<vertex> overlay_list;

	bool overlay_picture_make(ID3D11ShaderResourceView*& picture, u32 width, u32 height, u32 layers, bool array, bool font, const void* texels)
	{
		picture = rsx_d3d11_picture_make(device, context, width, height, layers, array, font ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM, texels);
		return !!picture;
	}

	void overlay_picture_free(ID3D11ShaderResourceView*& picture)
	{
		if (picture) picture->Release();
		picture = nullptr;
	}

	void overlay_forget(u32 owner)
	{
		for (usz i = 0; i < overlay_pictures.entries.size();)
		{
			auto& entry = overlay_pictures.entries[i];
			if (entry.owner != owner)
			{
				i++;
				continue;
			}
			overlay_picture_free(entry.picture);
			entry = overlay_pictures.entries.back();
			overlay_pictures.entries.pop_back();
		}
	}

	void overlay_init()
	{
		const u8* bytes = nullptr;
		usz size = 0;
		u64 hash = 0;
		bool lent = false;

		if (!d3d_bytecode('v', s_overlay_vertex_text, ::glsl::glsl_vertex_program, ::glsl::glsl_bytecode_dxbc, bytes, size, hash, lent) ||
			FAILED(device->CreateVertexShader(bytes, size, nullptr, &overlay_vertex)))
		{
			overlay_vertex = nullptr;
		}

		if (!d3d_bytecode('f', d3d_overlay_fragment_text(), ::glsl::glsl_fragment_program, ::glsl::glsl_bytecode_dxbc, bytes, size, hash, lent) ||
			FAILED(device->CreatePixelShader(bytes, size, nullptr, &overlay_fragment)))
		{
			overlay_fragment = nullptr;
		}

		if (!overlay_vertex || !overlay_fragment ||
			!overlay_picture_make(overlay_none[0], 1, 1, 1, false, false, nullptr) || !overlay_picture_make(overlay_none[1], 1, 1, 1, true, true, nullptr))
		{
			rsx_log.error("Direct3D 11: the program for the emulator's own messages could not be made; they are not shown");
			return;
		}

		d3d_overlays_init(*this);
	}

	void overlay_free()
	{
		for (auto& entry : overlay_pictures.entries)
		{
			overlay_picture_free(entry.picture);
		}
		overlay_pictures.entries.clear();
		overlay_picture_free(overlay_none[0]);
		overlay_picture_free(overlay_none[1]);
		if (overlay_vertex) overlay_vertex->Release();
		if (overlay_fragment) overlay_fragment->Release();
	}

	// Every draw of the game's sets all of this again
	bool overlay_begin(u32 width, u32 height)
	{
		if (!overlay_vertex || !overlay_fragment || !overlay_none[1] || !overlay_target)
		{
			return false;
		}

		const D3D11_VIEWPORT viewport{ 0.f, 0.f, static_cast<f32>(width), static_cast<f32>(height), 0.f, 1.f };
		const D3D11_RECT all{ 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
		const rsx_d3d11_sampler_key sampler_key = d3d_image_sampler(true);
		ID3D11SamplerState* const sampler = rsx_d3d11_state_sampler(&states, &sampler_key);
		ID3D11SamplerState* const samplers[2] = { sampler, sampler };
		const f32 factor[4]{};
		const rsx_d3d11_blend_key blend = d3d_overlay_blend();
		rsx_d3d11_depth_key depth;
		rsx_d3d11_raster_key raster;
		std::memset(&depth, 0, sizeof(depth));
		std::memset(&raster, 0, sizeof(raster));
		depth.depth_func = CELL_GCM_ALWAYS;

		context->OMSetRenderTargets(1, &overlay_target, nullptr);
		context->RSSetViewports(1, &viewport);
		context->RSSetScissorRects(1, &all);
		context->OMSetBlendState(rsx_d3d11_state_blend(&states, &blend), factor, 0xFFFFFFFFu);
		context->OMSetDepthStencilState(rsx_d3d11_state_depth(&states, &depth), 0);
		context->RSSetState(rsx_d3d11_state_raster(&states, &raster));
		context->VSSetShader(overlay_vertex, nullptr, 0);
		context->PSSetShader(overlay_fragment, nullptr, 0);
		context->PSSetSamplers(0, 2, samplers);
		return true;
	}

	bool overlay_draw(const d3d_overlay_vertex_block& vertex_block, const d3d_overlay_fragment_block& fragment_block,
		const vertex* corners, u32 count, u32 vertices, bool lines, ID3D11ShaderResourceView* const* flat, ID3D11ShaderResourceView* const* deep)
	{
		static_assert(sizeof(vertex_block) <= RSX_D3D11_HEAP_WINDOW_ALIGN && sizeof(fragment_block) <= RSX_D3D11_HEAP_WINDOW_ALIGN);
		constexpr u32 step = RSX_D3D11_HEAP_WINDOW_ALIGN;
		u32 at = 0;
		u8* const to = static_cast<u8*>(rsx_d3d11_heap_alloc(&vertex_constants, context, step * 2 + count * 16, step, &at));
		if (!to)
		{
			return false;
		}

		std::memcpy(to, &vertex_block, sizeof(vertex_block));
		std::memcpy(to + step, &fragment_block, sizeof(fragment_block));
		std::memcpy(to + step * 2, corners, usz{count} * 16);
		rsx_d3d11_heap_flush(&vertex_constants, context);
		rsx_d3d11_heap_bind_window(&vertex_constants, &caps, context, 0, 0, at, sizeof(vertex_block));
		rsx_d3d11_heap_bind_window(&vertex_constants, &caps, context, 1, 2, at + step, sizeof(fragment_block));
		rsx_d3d11_heap_bind_window(&vertex_constants, &caps, context, 0, 2, at + step * 2, count * 16);

		ID3D11ShaderResourceView* const views[2] = { flat ? *flat : overlay_none[0], deep ? *deep : overlay_none[1] };
		context->PSSetShaderResources(0, 2, views);
		rsx_d3d11_queries_pause(&queries);
		context->IASetPrimitiveTopology(lines ? D3D11_PRIMITIVE_TOPOLOGY_LINELIST : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		context->Draw(vertices, 0);
		return true;
	}

	void overlay_end()
	{
		ID3D11ShaderResourceView* const none[2]{};
		context->PSSetShaderResources(0, 2, none);
	}

	void submit(const d3d_geometry& geometry, rsx::draw_clause& draw_call)
	{
		rsx_d3d11_queries_count(&queries);

		if (query_depends)
		{
			rsx_d3d11_queries_skip(&queries, true);
			submit_draws(geometry, draw_call);
			rsx_d3d11_queries_skip(&queries, false);
			return;
		}

		submit_draws(geometry, draw_call);
	}

	void submit_draws(const d3d_geometry& geometry, rsx::draw_clause& draw_call)
	{
		rsx_d3d11_heap_flush(&attributes, context);
		rsx_d3d11_heap_flush(&parameters, context);
		rsx_d3d11_heap_flush(&indices, context);
		rsx_d3d11_heap_flush(&draw_index, context);

		// The vertex program's streams and parameters, and the block that
		// says which parameters (register 1, the push block's)
		const u32 streams = vertex_program->binding_table.vertex_buffers_location;
		ID3D11ShaderResourceView* const views[3] =
		{
			attributes.heap_view,
			attributes.heap_view,
			parameters.heap_view
		};
		context->VSSetShaderResources(streams, 3, views);
		rsx_d3d11_heap_bind_window(&draw_index, &caps, context, 0, 1, draw_index_offset, 16);

		if (const auto& at = vertex_program->binding_table; at.instanced_cbuf_location != umax)
		{
			rsx_d3d11_heap_flush(&instance_lookup, context);
			rsx_d3d11_heap_flush(&instance_constants, context);
			context->VSSetShaderResources(at.instanced_lut_buffer_location, 1, &instance_lookup.heap_view);
			context->VSSetShaderResources(at.instanced_cbuf_location, 1, &instance_constants.heap_view);
		}

		if (geometry.wide)
		{
			context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			context->Draw(geometry.wide_primitives * 6u, 0);
			return;
		}

		context->IASetPrimitiveTopology(d3d11_topology(geometry.primitive));

		if (!geometry.indexed)
		{
			if (geometry.instances > 1)
				context->DrawInstanced(geometry.index_count, geometry.instances, 0, 0);
			else
				context->Draw(geometry.index_count, 0);
			return;
		}

		context->IASetIndexBuffer(indices.heap_buffer, geometry.index_short ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, geometry.index_offset);

		if (geometry.instances > 1)
		{
			context->DrawIndexedInstanced(geometry.index_count, geometry.instances, 0, 0, 0);
			return;
		}

		if (draw_call.is_single_draw())
		{
			context->DrawIndexed(geometry.index_count, 0, 0);
			return;
		}

		u32 first_index = 0;
		for (const auto& range : draw_call.get_subranges())
		{
			const u32 count = get_index_count(geometry.primitive, range.count);
			context->DrawIndexed(count, first_index, 0);
			first_index += count;
		}
	}

	~draw_state()
	{
		if (context)
		{
			context->ClearState();
		}

		rsx_d3d11_queries_free(&queries);
		rsx_d3d11_pace_free(&pace);
		rsx_d3d11_readback_free(&readback);
		rsx_d3d11_heap_free(&attributes);
		rsx_d3d11_heap_free(&parameters);
		rsx_d3d11_heap_free(&indices);
		rsx_d3d11_heap_free(&vertex_env);
		rsx_d3d11_heap_free(&vertex_constants);
		rsx_d3d11_heap_free(&fragment_env);
		rsx_d3d11_heap_free(&fragment_constants);
		rsx_d3d11_heap_free(&texture_params);
		rsx_d3d11_heap_free(&draw_index);
		rsx_d3d11_heap_free(&stipple);
		rsx_d3d11_heap_free(&instance_lookup);
		rsx_d3d11_heap_free(&instance_constants);
		rsx_d3d11_frame_free(&frame_upload);
		rsx_vertex_ranges_free(&vertex_ranges);
		if (image_vertex) image_vertex->Release();
		if (image_fragment) image_fragment->Release();
		if (image_depth) image_depth->Release();
		if (image_stencil) image_stencil->Release();
		if (image_depth_colour) image_depth_colour->Release();
		if (image_colour_depth) image_colour_depth->Release();
		if (image_colour_stencil) image_colour_stencil->Release();
		if (fill_vertex) fill_vertex->Release();
		if (fill_fragment) fill_fragment->Release();
		overlay_free();
		rsx_d3d11_targets_free(&targets, context);
		rsx_d3d11_textures_free(&textures);
		rsx_d3d11_states_free(&states);
	}
};

u64 D3D11GSRender::get_cycles()
{
	return thread_ctrl::get_cycles(static_cast<named_thread<D3D11GSRender>&>(*this));
}

D3D11GSRender::D3D11GSRender(utils::serial* ar) noexcept : D3DGSRender(ar)
{
	g_fxo->need<rsx::dma_manager>();

	// The programs are written for Direct3D bytecode from here on
	::glsl::g_glsl_bytecode = ::glsl::glsl_bytecode_dxbc;

	// Direct3D weighs a triangle's corners as the console does, and has
	// alpha to coverage; the first vertex of a primitive is the one a flat
	// colour comes from, not the last
	backend_config.supports_normalized_barycentrics = true;
	backend_config.supports_hw_a2c = true;

	for (auto& descriptor : fs_sampler_state)
	{
		descriptor = std::make_unique<d3d11_sampled_texture>();
	}

	for (auto& descriptor : vs_sampler_state)
	{
		descriptor = std::make_unique<d3d11_sampled_texture>();
	}
}

D3D11GSRender::~D3D11GSRender()
{
	::glsl::g_glsl_bytecode = ::glsl::glsl_bytecode_spirv;
}

void D3D11GSRender::on_init_thread()
{
	GSRender::on_init_thread();
	zcull_ctrl.reset(static_cast<::rsx::reports::ZCULL_control*>(this));

	auto draw = std::make_unique<draw_state>();
	draw->device = lr_d3d11_device();
	draw->context = lr_d3d11_device_context();
	draw->pack.open("d3d11");
	s_d3d_pack = &draw->pack;

	if (draw->device && draw->context)
	{
		rsx_d3d11_heap_caps_of(&draw->caps, draw->device, lr_d3d11_device_context1());

		// A constant buffer bound whole is no larger than a program can read
		const u32 constants_size = draw->caps.caps_append_constants ? 0x100000u : u32{RSX_D3D11_HEAP_WINDOW_MAX};

		draw->ready =
			rsx_d3d11_states_make(&draw->states, draw->device) &&
			rsx_d3d11_textures_make(&draw->textures) &&
			rsx_d3d11_heap_make(&draw->attributes, draw->device, &draw->caps, RSX_D3D11_HEAP_TEXELS, 0x2000000u) &&
			rsx_d3d11_heap_make(&draw->parameters, draw->device, &draw->caps, RSX_D3D11_HEAP_RAW, 168u * 0x2000u /* a multiple of 256 too */) &&
			rsx_d3d11_heap_make(&draw->indices, draw->device, &draw->caps, RSX_D3D11_HEAP_INDICES, 0x800000u) &&
			rsx_d3d11_heap_make(&draw->vertex_env, draw->device, &draw->caps, RSX_D3D11_HEAP_CONSTANTS, constants_size) &&
			rsx_d3d11_heap_make(&draw->vertex_constants, draw->device, &draw->caps, RSX_D3D11_HEAP_CONSTANTS, constants_size * 4) &&
			rsx_d3d11_heap_make(&draw->fragment_env, draw->device, &draw->caps, RSX_D3D11_HEAP_CONSTANTS, constants_size) &&
			rsx_d3d11_heap_make(&draw->fragment_constants, draw->device, &draw->caps, RSX_D3D11_HEAP_CONSTANTS, constants_size) &&
			rsx_d3d11_heap_make(&draw->texture_params, draw->device, &draw->caps, RSX_D3D11_HEAP_CONSTANTS, constants_size) &&
			rsx_d3d11_heap_make(&draw->draw_index, draw->device, &draw->caps, RSX_D3D11_HEAP_CONSTANTS, constants_size) &&
			rsx_d3d11_heap_make(&draw->stipple, draw->device, &draw->caps, RSX_D3D11_HEAP_RAW, 0x10000u) &&
			rsx_d3d11_heap_make(&draw->instance_lookup, draw->device, &draw->caps, RSX_D3D11_HEAP_RAW, 0x200000u) &&
			rsx_d3d11_heap_make(&draw->instance_constants, draw->device, &draw->caps, RSX_D3D11_HEAP_RAW, 0x800000u);
	}

	if (draw->ready && !rsx_d3d11_queries_make(&draw->queries, draw->device, draw->context))
	{
		rsx_log.warning("Direct3D 11: no visibility queries; all that is drawn is taken as seen");
	}

	if (draw->ready && !rsx_d3d11_pace_make(&draw->pace, draw->device))
	{
		rsx_log.warning("Direct3D 11: nothing to pace the frames by; the driver says how far behind the GPU can be");
	}

	if (draw->ready)
	{
		draw->image_init();
		draw->fill_init();
		if (m_overlay_manager) draw->overlay_init();
	}

	if (!g_cfg.video.disable_vertex_cache)
	{
		rsx_vertex_ranges_make(&draw->vertex_ranges);
	}

	draw->textures.textures_release = &d3d11_texture_release;
	draw->targets.targets_release = &d3d11_target_release;
	draw->watch_textures = utils::get_page_size() == 4096;

	// Threads that read what is drawn ask this one for it from here on
	rsx_guest_faults_open();


	if (!draw->ready)
	{
		rsx_log.error("Direct3D 11: the renderer's heaps and state tables could not be made; nothing will be drawn");
	}

	m_d3d11 = std::move(draw);

	// The programs earlier runs of the game had, made before it draws
	m_d3d11->kept_programs = std::make_unique<rsx::shaders_cache<d3d11_no_properties, d3d11_program_cache>>(m_d3d11->programs, "direct3d11", "v1");
	if (m_d3d11->ready)
	{
		d3d_load_kept(*m_d3d11);
		m_d3d11->programs.made_new = false;

		// From here on one no earlier run had is made by a worker, with
		// Shader Mode at an asynchronous setting
		const auto mode = g_cfg.video.shadermode.get();
		if ((mode == shader_mode::async_recompiler || mode == shader_mode::async_with_interpreter) &&
			rsx_call_workers_start(&m_d3d11->workers, static_cast<unsigned>(vk::decay_num_worker_threads(g_cfg.video.shader_compiler_threads_count)), &d3d11_worker_call))
		{
			s_d3d11_workers = &m_d3d11->workers;
		}
	}
}

void D3D11GSRender::on_exit()
{
	// The programs and all that is bound go before the device does, and
	// the workers before the programs
	s_d3d11_workers = nullptr;
	if (m_d3d11) rsx_call_workers_stop(&m_d3d11->workers);
	s_d3d_pack = nullptr;
	m_d3d11.reset();
	GSRender::on_exit();
	zcull_ctrl.release();
}

namespace
{
	// How the console's colour buffer formats are drawn to: with the
	// precision they have, and in the channels a texture made of such
	// memory has them in, so that one reads as the other. The 16-bit ones
	// are drawn with 8 bits a channel, which every device blends.
	struct d3d_surface_format
	{
		DXGI_FORMAT format;
		u8 texel;   // bytes of one in the console's memory
	};

	d3d_surface_format d3d_surface_format_of(rsx::surface_color_format format)
	{
		switch (format)
		{
		case rsx::surface_color_format::w16z16y16x16: return { DXGI_FORMAT_R16G16B16A16_FLOAT, 8 };
		case rsx::surface_color_format::w32z32y32x32: return { DXGI_FORMAT_R32G32B32A32_FLOAT, 16 };
		case rsx::surface_color_format::x32: return { DXGI_FORMAT_R32_FLOAT, 4 };
		case rsx::surface_color_format::b8: return { DXGI_FORMAT_R8_UNORM, 1 };
		case rsx::surface_color_format::g8b8: return { DXGI_FORMAT_R8G8_UNORM, 2 };
		case rsx::surface_color_format::r5g6b5:
		case rsx::surface_color_format::x1r5g5b5_o1r5g5b5:
		case rsx::surface_color_format::x1r5g5b5_z1r5g5b5: return { DXGI_FORMAT_B8G8R8A8_UNORM, 2 };
		default: return { DXGI_FORMAT_B8G8R8A8_UNORM, 4 };
		}
	}

	// Whether a texture of that format is what a buffer drawn as that
	// surface format holds
	bool d3d_surface_reads_as(rsx::surface_color_format surface, u32 gcm_format)
	{
		switch (gcm_format)
		{
		case CELL_GCM_TEXTURE_W16_Z16_Y16_X16_FLOAT: return surface == rsx::surface_color_format::w16z16y16x16;
		case CELL_GCM_TEXTURE_W32_Z32_Y32_X32_FLOAT: return surface == rsx::surface_color_format::w32z32y32x32;
		case CELL_GCM_TEXTURE_X32_FLOAT: return surface == rsx::surface_color_format::x32;
		case CELL_GCM_TEXTURE_B8: return surface == rsx::surface_color_format::b8;
		case CELL_GCM_TEXTURE_G8B8: return surface == rsx::surface_color_format::g8b8;
		case CELL_GCM_TEXTURE_R5G6B5: return surface == rsx::surface_color_format::r5g6b5;
		case CELL_GCM_TEXTURE_A1R5G5B5:
		case CELL_GCM_TEXTURE_D1R5G5B5:
			return surface == rsx::surface_color_format::x1r5g5b5_o1r5g5b5 || surface == rsx::surface_color_format::x1r5g5b5_z1r5g5b5;
		case CELL_GCM_TEXTURE_A8R8G8B8:
		case CELL_GCM_TEXTURE_D8R8G8B8:
			// the ones of 32 bits that are neither a float nor of 16
			return d3d_surface_format_of(surface).texel == 4 && surface != rsx::surface_color_format::x32;
		default: return false;
		}
	}

	// The alpha a buffer reads with: its own, or what the format says it
	// has none of
	u8 d3d_surface_alpha(rsx::surface_color_format surface)
	{
		switch (surface)
		{
		case rsx::surface_color_format::r5g6b5:
		case rsx::surface_color_format::x1r5g5b5_o1r5g5b5:
		case rsx::surface_color_format::x8r8g8b8_o8r8g8b8:
		case rsx::surface_color_format::x8b8g8r8_o8b8g8r8:
			return RSX_D3D11_SWIZZLE_ONE;
		case rsx::surface_color_format::x1r5g5b5_z1r5g5b5:
		case rsx::surface_color_format::x8r8g8b8_z8r8g8b8:
		case rsx::surface_color_format::x8b8g8r8_z8b8g8r8:
			return RSX_D3D11_SWIZZLE_ZERO;
		default:
			return RSX_D3D11_SWIZZLE_A;
		}
	}

	// The float formats are not cleared by the console's clear.
	d3d_clear d3d_clear_of(u32 arg)
	{
		d3d_clear clear{};
		u8 a = rsx::method_registers.clear_color_a();
		u8 r = rsx::method_registers.clear_color_r();
		u8 g = rsx::method_registers.clear_color_g();
		u8 b = rsx::method_registers.clear_color_b();
		u32 mask = arg & RSX_GCM_CLEAR_COLOR_RGBA_MASK;
		u32 whole = RSX_GCM_CLEAR_COLOR_RGBA_MASK;

		switch (rsx::method_registers.surface_color())
		{
		case rsx::surface_color_format::x32:
		case rsx::surface_color_format::w16z16y16x16:
		case rsx::surface_color_format::w32z32y32x32:
			return clear;
		case rsx::surface_color_format::b8:
			rsx::get_b8_clear_color(r, g, b, a);
			mask = rsx::get_b8_clearmask(mask);
			whole = RSX_GCM_CLEAR_RED_BIT;
			break;
		case rsx::surface_color_format::g8b8:
			rsx::get_g8b8_clear_color(r, g, b, a);
			mask = rsx::get_g8b8_r8g8_clearmask(mask);
			whole = RSX_GCM_CLEAR_COLOR_RG_MASK;
			break;
		case rsx::surface_color_format::r5g6b5:
			rsx::get_rgb565_clear_color(r, g, b, a);
			whole = RSX_GCM_CLEAR_COLOR_RGB_MASK;
			break;
		case rsx::surface_color_format::x1r5g5b5_o1r5g5b5:
			rsx::get_a1rgb555_clear_color(r, g, b, a, 255);
			break;
		case rsx::surface_color_format::x1r5g5b5_z1r5g5b5:
			rsx::get_a1rgb555_clear_color(r, g, b, a, 0);
			break;
		case rsx::surface_color_format::a8b8g8r8:
		case rsx::surface_color_format::x8b8g8r8_o8b8g8r8:
		case rsx::surface_color_format::x8b8g8r8_z8b8g8r8:
			rsx::get_abgr8_clear_color(r, g, b, a);
			mask = rsx::get_abgr8_clearmask(mask);
			break;
		default:
			break;
		}

		mask &= whole;
		clear.colour[0] = r / 255.f;
		clear.colour[1] = g / 255.f;
		clear.colour[2] = b / 255.f;
		clear.colour[3] = a / 255.f;
		clear.channels[0] = mask & RSX_GCM_CLEAR_RED_BIT ? 1.f : 0.f;
		clear.channels[1] = mask & RSX_GCM_CLEAR_GREEN_BIT ? 1.f : 0.f;
		clear.channels[2] = mask & RSX_GCM_CLEAR_BLUE_BIT ? 1.f : 0.f;
		clear.channels[3] = mask & RSX_GCM_CLEAR_ALPHA_BIT ? 1.f : 0.f;
		clear.any = !!mask;
		clear.whole = mask == whole;
		return clear;
	}
}

namespace
{
	// All of the buffers drawn to is that colour now: the word their memory
	// is all of, for the buffers of other formats there
	template <typename Targets>
	void d3d_targets_cleared(Targets& targets, const f32* colour)
	{
		const auto part = [&](u32 channel) { return static_cast<u32>(colour[channel] * 255.f + 0.5f); };

		for (u32 i = 0; i < targets.targets_now_colours_count; ++i)
		{
			auto* target = targets.targets_now_colours[i];
			if (target->target_format == DXGI_FORMAT_B8G8R8A8_UNORM && target->target_texel == 4)
			{
				target->target_cleared = target->target_writes;
				target->target_clear_word = part(3) << 24 | part(0) << 16 | part(1) << 8 | part(2);
			}
		}
	}
}

void D3D11GSRender::clear_surface(u32 arg)
{
	if (arg & RSX_GCM_CLEAR_COLOR_RGBA_MASK)
	{
		m_clear_color[0] = rsx::method_registers.clear_color_r() / 255.f;
		m_clear_color[1] = rsx::method_registers.clear_color_g() / 255.f;
		m_clear_color[2] = rsx::method_registers.clear_color_b() / 255.f;
		m_clear_color[3] = rsx::method_registers.clear_color_a() / 255.f;
	}

	auto* draw = m_d3d11.get();
	if (!draw || !draw->ready || skip_current_frame)
	{
		return;
	}

	if (draw->watch_textures)
	{
		d3d_sync_texture_writes(*draw);
	}

	if (!d3d11_set_targets())
	{
		return;
	}

	const d3d_clear clear = d3d_clear_of(arg);
	const bool clear_depth = !!(arg & RSX_GCM_CLEAR_DEPTH_BIT);
	const bool clear_stencil = (arg & RSX_GCM_CLEAR_STENCIL_BIT) && rsx::method_registers.stencil_mask();
	const bool clear_part = !d3d_clear_everywhere(draw->targets);
	d3d_targets_current(*draw, clear.any && (clear_part || !clear.whole), clear_part && (clear_depth || clear_stencil));
	d3d_targets_written(*draw, clear.any, clear_depth || clear_stencil);
	if (clear.whole && !clear_part)
	{
		d3d_targets_cleared(draw->targets, clear.colour);
	}

	const u32 max_depth = rsx::method_registers.surface_depth_fmt() == rsx::surface_depth_format2::z16_uint ||
		rsx::method_registers.surface_depth_fmt() == rsx::surface_depth_format2::z16_float ? 0xFFFFu : 0xFFFFFFu;

	const f32 depth_value = static_cast<f32>(rsx::method_registers.z_clear_value(max_depth == 0xFFFFFFu)) / static_cast<f32>(max_depth);

	const u32 left = rsx_d3d11_targets_clear(&draw->targets, draw->context, draw->caps.caps_context1,
		rsx::method_registers.scissor_origin_x(), rsx::method_registers.scissor_origin_y(),
		rsx::method_registers.scissor_width(), rsx::method_registers.scissor_height(),
		clear.whole ? clear.colour : nullptr, clear_depth, depth_value,
		clear_stencil, rsx::method_registers.stencil_clear_value());

	const bool draw_colour = (clear.any && !clear.whole) || (left & RSX_D3D11_CLEAR_LEFT_COLOUR);
	const bool draw_depth = !!(left & RSX_D3D11_CLEAR_LEFT_DEPTH);

	if (draw_colour || draw_depth)
	{
		draw->fill(draw_colour ? &clear : nullptr, draw_depth && clear_depth, depth_value,
			draw_depth && clear_stencil, rsx::method_registers.stencil_clear_value());
	}

	d3d_targets_behind(*draw, clear.any, clear_depth || clear_stencil);
}

namespace
{
	// Which of the game's four colour surfaces a draw writes, in the order
	// of the fragment program's outputs: how many
	u32 d3d_colour_surfaces(u8* surfaces)
	{
		switch (rsx::method_registers.surface_color_target())
		{
		case rsx::surface_target::none:
			return 0;
		case rsx::surface_target::surface_b:
			surfaces[0] = 1;
			return 1;
		case rsx::surface_target::surfaces_a_b:
			surfaces[0] = 0; surfaces[1] = 1;
			return 2;
		case rsx::surface_target::surfaces_a_b_c:
			surfaces[0] = 0; surfaces[1] = 1; surfaces[2] = 2;
			return 3;
		case rsx::surface_target::surfaces_a_b_c_d:
			surfaces[0] = 0; surfaces[1] = 1; surfaces[2] = 2; surfaces[3] = 3;
			return 4;
		default:
			surfaces[0] = 0;
			return 1;
		}
	}
}

u32 D3DGSRender::d3d_colour_addresses(u32* addresses)
{
	const auto all = get_color_surface_addresses();
	u8 surfaces[4]{};
	const u32 count = d3d_colour_surfaces(surfaces);

	for (u32 i = 0; i < count; ++i)
	{
		addresses[i] = all[surfaces[i]];
	}

	return count;
}

namespace
{
	// The logic operation colours are written with, as the low four bits of
	// its number: 3, the plain writing of them, when there is none. The
	// float formats have none.
	u32 d3d_logic_operation()
	{
		const auto& regs = rsx::method_registers;
		if (!regs.logic_op_enabled())
		{
			return 3;
		}

		switch (regs.surface_color())
		{
		case rsx::surface_color_format::x32:
		case rsx::surface_color_format::w16z16y16x16:
		case rsx::surface_color_format::w32z32y32x32:
			return 3;
		default:
			return static_cast<u32>(regs.logic_operation()) & 15u;
		}
	}

	// Whether the fragment program makes it: all but the ones that write
	// nothing, the colour or zero, which need not know what is there
	// (d3d_state_keys)
	bool d3d_logic_in_program(u32 operation)
	{
		return operation != 0 && operation != 3 && operation != 5;
	}
}

// Direct3D has logic operations for buffers of integers alone, which none
// of the console's formats can be seen as. The fragment program makes them,
// from a copy of each colour buffer as it is before the draw. True when
// copies were made: what is drawn to is then to be set again. (Where one
// draw covers a pixel twice, the second time is over the copy as well.)
template <typename Backend>
bool D3DGSRender::d3d_logic_targets(Backend& backend)
{
	auto* draw = &backend;
	const u32 count = draw->targets.targets_now_colours_count;

	for (auto& from : draw->logic_from)
	{
		from = nullptr;
	}

	if (!count || !d3d_logic_in_program(d3d_logic_operation()))
	{
		return false;
	}

	typename Backend::target_type* colours[4]{};
	for (u32 i = 0; i < count; ++i)
	{
		colours[i] = draw->targets.targets_now_colours[i];
	}

	for (u32 i = 0; i < count; ++i)
	{
		// At no place of the console's (1 is d3d_copy_image's)
		auto* from = colours[i];
		auto* copy = draw->image_make(2 + i, from->target_width, from->target_height, from->target_format, from);
		rsx_image_region all{};

		if (copy && d3d_image_whole(from->target_width, from->target_height, from->target_width, from->target_height, all))
		{
			draw->image_copy(from, copy, 0, 0, all);
			copy->target_stale = true;
			copy->target_pitch = 0;
			draw->logic_from[i] = copy;
		}
	}

	return true;
}

bool D3DGSRender::d3d_tiled_region(u32 address, u32 size, rsx_tiled_region& region, u32& offset) const
{
	if (!g_cfg.video.handle_tiled_memory || !size)
	{
		return false;
	}

	const auto tiled = get_tiled_memory_region(utils::address_range32::start_length(address, size));

	if (!tiled || tiled.tile->pitch < 256 || address < tiled.base_address || !vm::check_addr(tiled.base_address, vm::page_readable, tiled.tile->size))
	{
		return false;
	}

	region.tiled_memory = vm::get_super_ptr<u8>(tiled.base_address);
	region.tiled_address = tiled.base_address;
	region.tiled_size = tiled.tile->size;
	region.tiled_pitch = tiled.tile->pitch;
	region.tiled_bank = tiled.tile->bank;
	offset = address - tiled.base_address;
	return true;
}

// In how many bytes from address on a buffer's rows are in tiled memory: to
// the end of the last row of tiles, of 64 lines each; and how many before it
// from where the first one begins. 0: it is not tiled
void D3DGSRender::d3d_target_tiled(u32 address, u32 pitch, u32 rows, u32& size, u32& lead) const
{
	rsx_tiled_region region{};
	u32 offset = 0;
	size = lead = 0;

	if (d3d_tiled_region(address, pitch, region, offset) && region.tiled_pitch == pitch)
	{
		const u64 end = utils::align<u64>(offset + u64{pitch} * rows, u64{pitch} * 64);
		size = static_cast<u32>(std::min<u64>(end, region.tiled_size) - offset);
		lead = offset % (pitch * 64);
	}
}

template <typename Backend>
void D3DGSRender::d3d_watch_targets(Backend& backend)
{
	auto* draw = &backend;

	// What is drawn there is what is there (d3d_targets_written), until
	// the game writes to that memory itself - which is told of, as for a
	// texture
	u8 across = 1;
	u8 down = 1;
	switch (rsx::method_registers.surface_antialias())
	{
	case rsx::surface_antialiasing::diagonal_centered_2_samples:
		across = 2;
		break;
	case rsx::surface_antialiasing::square_centered_4_samples:
	case rsx::surface_antialiasing::square_rotated_4_samples:
		across = down = 2;
		break;
	default:
		break;
	}

	u8 surfaces[4]{};
	const u32 surfaces_count = d3d_colour_surfaces(surfaces);

	for (u32 i = 0; i < draw->targets.targets_now_colours_count; ++i)
	{
		auto* colour = draw->targets.targets_now_colours[i];
		colour->target_across = across;
		colour->target_down = down;

		const auto surface = rsx::method_registers.surface_color();
		colour->target_surface = static_cast<u8>(surface);
		colour->target_texel = d3d_surface_format_of(surface).texel;

		const u32 index = i < surfaces_count ? u32{surfaces[i]} : 0u;
		const u32 pitch = std::max<u32>(rsx::method_registers.surface_pitch(index), colour->target_width * across * colour->target_texel);
		colour->target_pitch = pitch;
		d3d_target_tiled(colour->target_address, pitch, colour->target_height * down, colour->target_tiled_size, colour->target_tiled_lead);

		if (!colour->target_watched && draw->watch_textures)
		{
			const u64 last = u64{colour->target_address} + std::max<u64>(u64{pitch} * colour->target_height * down, colour->target_tiled_size) - 1;

			if (last <= 0xFFFFFFFFull && vm::check_addr(colour->target_address, vm::page_readable, static_cast<u32>(last - colour->target_address + 1)))
			{
				d3d_target_watch(colour, colour->target_address - colour->target_tiled_lead, static_cast<u32>(last));
			}
		}
	}

	if (auto* depth = draw->targets.targets_now_depth)
	{
		depth->target_across = across;
		depth->target_down = down;

		const auto depth_format = rsx::method_registers.surface_depth_fmt();
		depth->target_surface = static_cast<u8>(depth_format);
		depth->target_texel = depth_format == rsx::surface_depth_format2::z16_uint || depth_format == rsx::surface_depth_format2::z16_float ? 2 : 4;

		const u32 pitch = std::max<u32>(rsx::method_registers.surface_z_pitch(), depth->target_width * across * depth->target_texel);
		depth->target_pitch = pitch;
		d3d_target_tiled(depth->target_address, pitch, depth->target_height * down, depth->target_tiled_size, depth->target_tiled_lead);

		if (!depth->target_watched && draw->watch_textures)
		{
			const u64 last = u64{depth->target_address} + std::max<u64>(u64{pitch} * depth->target_height * down, depth->target_tiled_size) - 1;

			if (last <= 0xFFFFFFFFull && vm::check_addr(depth->target_address, vm::page_readable, static_cast<u32>(last - depth->target_address + 1)))
			{
				d3d_target_watch(depth, depth->target_address - depth->target_tiled_lead, static_cast<u32>(last));
			}
		}
	}
}

template <typename Backend>
void D3DGSRender::d3d_target_current(Backend& backend, typename Backend::target_type* target)
{
	auto* draw = &backend;
	const bool is_depth = target >= draw->targets.targets_depth && target < draw->targets.targets_depth + RSX_D3D11_TARGETS_MAX;
	const u32 place = d3d_place(*target);
	const u32 pitch = target->target_pitch;
	const u32 texel = target->target_texel;
	const u32 seen = target->target_seen;
	typename Backend::target_type* newer[RSX_D3D11_TARGETS_MAX * 2];
	u32 count = 0;

	target->target_seen = m_d3d_writes;

	if (seen == m_d3d_writes || !place || !pitch || !texel)
	{
		return;
	}

	bool target_now = target == draw->targets.targets_now_depth;
	for (u32 k = 0; k < draw->targets.targets_now_colours_count; ++k)
	{
		target_now = target_now || target == draw->targets.targets_now_colours[k];
	}

	const u32 across = d3d_across(*target);
	const u32 down = d3d_down(*target);
	const u32 width = target->target_width * across;
	const u32 height = target->target_height * down;

	// Cleared as a buffer of another format, as games do with the float
	// ones, which the console clears none of: so is this one
	const typename Backend::target_type* cleared = nullptr;
	if (!is_depth && target->target_format != DXGI_FORMAT_B8G8R8A8_UNORM)
	{
		for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX; ++i)
		{
			const auto& other = draw->targets.targets_colour[i];
			if (d3d_holds(other) && other.target_cleared == other.target_writes && m_d3d_writes - other.target_writes < m_d3d_writes - seen &&
				(!cleared || m_d3d_writes - other.target_writes < m_d3d_writes - cleared->target_writes) && d3d_covers(other, *target))
			{
				cleared = &other;
			}
		}

		f32 colour[4];
		if (cleared && rsx_drawn_cleared(colour, cleared->target_clear_word, d3d_drawn_texel(*target)))
		{
			draw->image_clear(target, colour);
		}
		else
		{
			cleared = nullptr;
		}
	}

	for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX * 2; ++i)
	{
		auto& other = i < RSX_D3D11_TARGETS_MAX ? draw->targets.targets_colour[i] : draw->targets.targets_depth[i - RSX_D3D11_TARGETS_MAX];
		if (!d3d_holds(other) || &other == target || m_d3d_writes - other.target_writes >= m_d3d_writes - seen ||
			other.target_pitch != pitch || other.target_texel != texel)
		{
			continue;
		}

		if (cleared && m_d3d_writes - other.target_writes > m_d3d_writes - cleared->target_writes)
		{
			// Before that clear
			continue;
		}

		// A colour buffer in place of a depth buffer or the other way: a
		// game writes depth as colour. In 32 bits of the common format
		if (other.target_format != target->target_format &&
			(d3d_is_depth(other) == is_depth || texel != 4 || !draw->image_kinds_ready() ||
			(is_depth ? other : *target).target_format != DXGI_FORMAT_B8G8R8A8_UNORM))
		{
			continue;
		}

		// (two that are drawn to at once are left as they are)
		bool now = target_now && &other == draw->targets.targets_now_depth;
		for (u32 k = 0; k < draw->targets.targets_now_colours_count; ++k)
		{
			now = now || (target_now && &other == draw->targets.targets_now_colours[k]);
		}

		const u32 at = d3d_place(other);
		if (now || u64{at} + u64{pitch} * other.target_height * d3d_down(other) <= place || u64{place} + u64{pitch} * height <= at)
		{
			continue;
		}

		u32 to = count++;
		for (; to && m_d3d_writes - newer[to - 1]->target_writes < m_d3d_writes - other.target_writes; --to)
		{
			newer[to] = newer[to - 1];
		}
		newer[to] = &other;
	}

	bool copied = false;

	if (cleared)
	{
		// (written, though nothing was drawn to it)
		target->target_stale = false;
		target->target_unsure = false;
		target->target_writes = m_d3d_writes;
		copied = true;
	}

	for (u32 i = 0; i < count; ++i)
	{
		auto* from = newer[i];
		const u32 from_across = d3d_across(*from);
		const u32 from_down = d3d_down(*from);
		const u32 from_width = from->target_width * from_across;
		const u32 from_height = from->target_height * from_down;
		const u32 at = d3d_place(*from);
		u32 x = 0;
		u32 y = 0;
		u32 to_x = 0;
		u32 to_y = 0;

		if (!(at <= place
			? rsx_image_texel_at(place, at, pitch, texel, from_width, from_height, &x, &y)
			: rsx_image_texel_at(at, place, pitch, texel, width, height, &to_x, &to_y)) ||
			to_x % across || to_y % down)
		{
			continue;
		}

		// The part both have, texel for texel of the console's
		rsx_image_copy part{};
		rsx_image_region region{};
		part.copy_width = part.copy_clip_width = std::min(width - to_x, from_width - x) / across * across;
		part.copy_height = part.copy_clip_height = std::min(height - to_y, from_height - y) / down * down;
		part.copy_scaled_width = part.copy_clip_width = part.copy_width / across;
		part.copy_scaled_height = part.copy_clip_height = part.copy_height / down;

		if (!rsx_image_region_of(&part, x, y, from_width, from_height, &region))
		{
			continue;
		}

		d3d_image_samples(*from, region);

		// Two texels for one: the first, and not whichever the middle
		// between them is rounded to
		if (across > from_across)
		{
			const f32 quarter = 25.f / static_cast<f32>(from->target_scale);
			region.region_left -= quarter;
			region.region_right -= quarter;
		}

		if (down > from_down)
		{
			const f32 quarter = 25.f / static_cast<f32>(from->target_scale);
			region.region_top -= quarter;
			region.region_bottom -= quarter;
		}

		to_x /= across;
		to_y /= down;

		if (is_depth)
		{
			// Whole, or drawn
			if (d3d_is_depth(*from) && region.region_exact && !region.region_x && !region.region_y && !to_x && !to_y &&
				region.region_width == target->target_width && region.region_height == target->target_height &&
				from->target_width == target->target_width && from->target_height == target->target_height)
			{
				draw->image_copy(from, target, 0, 0, region);
			}
			else if (draw->image_depth_ready())
			{
				draw->image_draw_depth(from, target, to_x, to_y, region);
			}
			else
			{
				continue;
			}
		}
		else if (d3d_is_depth(*from))
		{
			draw->image_draw(from, target, to_x, to_y, region, false);
		}
		else if (region.region_exact)
		{
			draw->image_copy(from, target, to_x, to_y, region);
		}
		else if (draw->image_ready() && target->target_format == DXGI_FORMAT_B8G8R8A8_UNORM)
		{
			draw->image_draw(from, target, to_x, to_y, region, false);
		}
		else
		{
			continue;
		}

		copied = true;
	}

	if (copied && target->target_writes)
	{
		// Another picture than it was, and the newest there. (One nothing
		// was drawn to is not what is there beside that part)
		target->target_writes = ++m_d3d_writes ? m_d3d_writes : ++m_d3d_writes;
		target->target_seen = target->target_writes;
	}
}

template <typename Backend>
void D3DGSRender::d3d_targets_current(Backend& backend, bool colour, bool depth)
{
	auto* draw = &backend;
	const u32 kinds = (colour ? 1u : 0u) | (depth ? 2u : 0u);

	const bool read_colour = colour && g_cfg.video.read_color_buffers;
	const bool read_depth = depth && g_cfg.video.read_depth_buffer;
	if (read_colour || read_depth)
	{
		d3d_targets_from_memory(backend, read_colour, read_depth);
	}

	// Nothing was drawn to others while the same ones are drawn to
	if (m_d3d_current_writes == m_d3d_writes && m_d3d_current_clock == draw->targets.targets_clock && (m_d3d_current_kinds & kinds) == kinds)
	{
		return;
	}

	if (depth && draw->targets.targets_now_depth)
	{
		d3d_target_current(backend, draw->targets.targets_now_depth);
	}

	for (u32 i = 0; colour && i < draw->targets.targets_now_colours_count; ++i)
	{
		d3d_target_current(backend, draw->targets.targets_now_colours[i]);
	}

	m_d3d_current_writes = m_d3d_writes;
	m_d3d_current_clock = draw->targets.targets_clock;
	m_d3d_current_kinds = kinds;
}

namespace
{
	bool d3d_draw_writes_colour()
	{
		const auto& regs = rsx::method_registers;
		return regs.color_write_enabled(0) || regs.color_write_enabled(1) || regs.color_write_enabled(2) || regs.color_write_enabled(3);
	}

	bool d3d_draw_writes_depth()
	{
		const auto& regs = rsx::method_registers;
		return (regs.depth_test_enabled() && regs.depth_write_enabled()) ||
			(regs.stencil_test_enabled() && (regs.stencil_mask() || (regs.two_sided_stencil_test_enabled() && regs.back_stencil_mask())));
	}
}

template <typename Backend>
void D3DGSRender::d3d_draw_current(Backend& backend)
{
	const auto& regs = rsx::method_registers;

	d3d_targets_current(backend, d3d_draw_writes_colour(), regs.depth_test_enabled() || regs.stencil_test_enabled());
}

template <typename Backend>
void D3DGSRender::d3d_targets_written(Backend& backend, bool colour, bool depth)
{
	auto* draw = &backend;
	const bool current = m_d3d_current_writes == m_d3d_writes;

	const auto written = [this, &backend](auto* target)
	{
		if (target->target_back_asked) [[unlikely]]
		{
			// A thread of the game waits for it as it was before this: now
			// or never
			d3d_memory_back(backend, target->target_behind_first);
		}

		target->target_stale = false;
		target->target_unsure = false;
		target->target_writes = ++m_d3d_writes ? m_d3d_writes : ++m_d3d_writes;
		target->target_seen = target->target_writes;
	};

	if (depth && draw->targets.targets_now_depth)
	{
		written(draw->targets.targets_now_depth);
	}

	for (u32 i = 0; colour && i < draw->targets.targets_now_colours_count; ++i)
	{
		written(draw->targets.targets_now_colours[i]);
	}

	if (current)
	{
		m_d3d_current_writes = m_d3d_writes;
	}
}

template <typename Backend>
void D3DGSRender::d3d_draw_writes(Backend& backend)
{
	// A buffer that is only set, or only tested against, is not what is in
	// that memory
	d3d_targets_written(backend, d3d_draw_writes_colour(), d3d_draw_writes_depth());
}

namespace
{
	// -1: no format that is known
	template <typename Target>
	int d3d_drawn_texel(const Target& target)
	{
		if (d3d_is_depth(target))
		{
			switch (static_cast<rsx::surface_depth_format2>(target.target_surface))
			{
			case rsx::surface_depth_format2::z24s8_uint: return target.target_texel == 4 ? RSX_DRAWN_Z24S8 : -1;
			case rsx::surface_depth_format2::z24s8_float: return target.target_texel == 4 ? RSX_DRAWN_Z24FS8 : -1;
			case rsx::surface_depth_format2::z16_uint: return target.target_texel == 2 ? RSX_DRAWN_Z16 : -1;
			case rsx::surface_depth_format2::z16_float: return target.target_texel == 2 ? RSX_DRAWN_Z16F : -1;
			default: return -1;
			}
		}

		switch (target.target_format)
		{
		case DXGI_FORMAT_R8_UNORM: return RSX_DRAWN_BYTES1;
		case DXGI_FORMAT_R8G8_UNORM: return RSX_DRAWN_HALF1;
		case DXGI_FORMAT_R32_FLOAT: return RSX_DRAWN_WORD1;
		case DXGI_FORMAT_R16G16B16A16_FLOAT: return RSX_DRAWN_HALF4;
		case DXGI_FORMAT_R32G32B32A32_FLOAT: return RSX_DRAWN_WORD4;
		case DXGI_FORMAT_B8G8R8A8_UNORM:
			return target.target_texel == 4 ? RSX_DRAWN_WORD1 :
				target.target_surface == static_cast<u8>(rsx::surface_color_format::r5g6b5) ? RSX_DRAWN_R5G6B5 : RSX_DRAWN_X1R5G5B5;
		default: return -1;
		}
	}
}

// A copy of what was drawn there, into the slot of its place
template <typename Backend>
bool D3DGSRender::d3d_back_copy(Backend& backend, typename Backend::target_type* target, u32 slot, bool ahead)
{
	auto* draw = &backend;

	for (u32 i = 0; i < d3d_targets_all; ++i)
	{
		if (auto& other = d3d_target_of(*draw, i); other.target_back == slot + 1)
		{
			other.target_back = 0;
		}
	}

	if (!draw->back_copy(slot, target))
	{
		return false;
	}

	target->target_back = static_cast<u8>(slot + 1);
	target->target_back_writes = target->target_writes;
	target->target_back_ahead = ahead;
	m_d3d_backs = m_d3d_backs || ahead;
	return true;
}

// It is drawn to no more for now: copied, when the game reads it. True when
// there is a copy that was not there
template <typename Backend>
bool D3DGSRender::d3d_back_begin(Backend& backend, typename Backend::target_type* target)
{
	if (!m_d3d_reads.reads_count || !target->target_behind || (target->target_back && target->target_back_writes == target->target_writes))
	{
		return false;
	}

	int ahead = 0;
	const int slot = rsx_drawn_reads_drawn(&m_d3d_reads, d3d_place(*target), &ahead);
	return slot >= 0 && d3d_back_copy(backend, target, slot, !!ahead);
}

// Before other buffers are drawn to: those that were until now
template <typename Backend>
void D3DGSRender::d3d_targets_left(Backend& backend, const u32* addresses, u32 count, u32 depth_address)
{
	auto* draw = &backend;
	bool copies = false;

	for (u32 i = 0; m_d3d_reads.reads_count && i < draw->targets.targets_now_colours_count; ++i)
	{
		auto* target = draw->targets.targets_now_colours[i];
		if (std::find(addresses, addresses + count, target->target_address) == addresses + count)
		{
			copies |= d3d_back_begin(backend, target);
		}
	}

	if (auto* target = draw->targets.targets_now_depth; target && m_d3d_reads.reads_count && target->target_address != depth_address)
	{
		copies |= d3d_back_begin(backend, target);
	}

	if (copies)
	{
		draw->back_kick();
	}
}

// From a copy to the memory it is of
template <typename Backend>
bool D3DGSRender::d3d_back_write(Backend& backend, typename Backend::target_type* target, bool wait)
{
	auto* draw = &backend;
	const u32 slot = target->target_back - 1u;
	u32 row_pitch = 0;
	u32 stencil_pitch = 0;
	const u8* stencil = nullptr;
	const void* texels = draw->back_begin(slot, wait, &row_pitch, &stencil, &stencil_pitch);
	if (!texels)
	{
		return false;
	}

	const u32 place = d3d_place(*target);
	rsx_drawn_picture picture{};
	picture.picture_texels = texels;
	picture.picture_row_pitch = row_pitch;
	picture.picture_scaled_width = target->target_scaled_width;
	picture.picture_scaled_height = target->target_scaled_height;
	picture.picture_width = target->target_width;
	picture.picture_height = target->target_height;
	picture.picture_across = d3d_across(*target);
	picture.picture_down = d3d_down(*target);
	picture.picture_texel = d3d_drawn_texel(*target);
	picture.picture_stencil = stencil;
	picture.picture_stencil_pitch = stencil_pitch;

	// (through the other view of it: this one is closed)
	rsx_tiled_region tiled{};
	u32 offset = 0;
	if (target->target_tiled_size && d3d_tiled_region(place, target->target_tiled_size, tiled, offset))
	{
		// In rows first, then each piece of them to its place
		const u32 row_size = picture.picture_width * picture.picture_across * target->target_texel;
		const u32 rows = picture.picture_height * picture.picture_down;
		if (m_d3d_rows.size() < usz{row_size} * rows)
		{
			m_d3d_rows.resize(usz{row_size} * rows);
		}

		rsx_drawn_to_memory(m_d3d_rows.data(), row_size, &picture);
		rsx_tiled_rows_write(&tiled, offset, m_d3d_rows.data(), row_size, row_size, rows);
	}
	else
	{
		rsx_drawn_to_memory(vm::get_super_ptr<u8>(place), target->target_pitch, &picture);
	}

	draw->back_end(slot);
	d3d_memory_edges(target);
	return true;
}

// Copies that were made ahead and have arrived. Only looked at
template <typename Backend>
void D3DGSRender::d3d_backs_arrived(Backend& backend)
{
	auto* draw = &backend;
	m_d3d_backs = false;

	for (u32 i = 0; i < d3d_targets_all; ++i)
	{
		auto& target = d3d_target_of(*draw, i);
		if (!target.target_back || !target.target_back_ahead)
		{
			continue;
		}

		if (!target.target_behind || target.target_back_writes != target.target_writes)
		{
			target.target_back = 0;
			continue;
		}

		// One drawn before it over the same memory would be written over
		// this: left until the game asks
		const u32 place = d3d_place(target);
		const u32 size = d3d_memory_size(target);
		bool alone = true;
		for (u32 k = 0; k < d3d_targets_all; ++k)
		{
			auto& other = d3d_target_of(*draw, k);
			alone = alone && (&other == &target || !other.target_behind || d3d_place(other) >= place + u64{size} || d3d_place(other) + u64{d3d_memory_size(other)} <= place);
		}

		if (!alone)
		{
			target.target_back_ahead = false;
			continue;
		}

		if (!d3d_back_write(backend, &target, false))
		{
			m_d3d_backs = true;
			continue;
		}

		d3d_memory_open(&target, false);
	}
}

// For a thread of the game that asks for these: the copies are made, and it
// waits for the GPU itself while the renderer goes on drawing. It then asks
// again, or finds them there (d3d_backs_arrived). False: they are there, or
// it cannot be done
template <typename Backend, typename Covered>
bool D3DGSRender::d3d_memory_later(Backend& backend, typename Backend::target_type** back, u32 count, const Covered& is_covered)
{
	auto* draw = &backend;
	u32 slots = 0;
	bool copies = false;

	for (u32 k = 0; k < count; ++k)
	{
		auto* target = back[k];
		if (is_covered(k))
		{
			continue;
		}

		const bool current = target->target_back && target->target_back_writes == target->target_writes;
		const u32 slot = rsx_drawn_reads_asked(&m_d3d_reads, d3d_place(*target));

		if ((target->target_back_asked && !current) || (slots & (1u << slot)))
		{
			// Drawn over since it was asked for first, or two of one place
			return false;
		}

		if (!current || target->target_back != slot + 1)
		{
			if (!d3d_back_copy(backend, target, slot, false))
			{
				return false;
			}

			copies = true;
		}

		slots |= 1u << slot;
	}

	if (copies)
	{
		draw->back_kick();
	}

	rsx_guest_later_t later{};
	bool done = true;

	for (u32 slot = 0; slot < RSX_DRAWN_READS; ++slot)
	{
		if ((slots & (1u << slot)) && !draw->back_done(slot))
		{
			done = false;

			if (!draw->back_later(slot, later))
			{
				draw->back_later_drop(later);
				return false;
			}
		}
	}

	if (done)
	{
		return false;
	}

	for (u32 k = 0; k < count; ++k)
	{
		if (!is_covered(k))
		{
			back[k]->target_back_asked = true;
			back[k]->target_back_ahead = true;
		}
	}

	m_d3d_backs = true;
	m_guest_fault_later = later;
	return true;
}

// What was drawn over that page into it, now: the game reads there, or
// writes beside it. Here the GPU is waited for, unless it was copied ahead
// or the thread that asks can (d3d_memory_later)
template <typename Backend>
bool D3DGSRender::d3d_memory_back(Backend& backend, u32 page)
{
	auto* draw = &backend;
	using target_type = typename Backend::target_type;
	target_type* back[d3d_targets_all];
	bool taken[d3d_targets_all]{};
	u32 count = 0;

	const auto take = [&](u32 i)
	{
		// In the order they were drawn to
		auto* target = &d3d_target_of(*draw, i);
		taken[i] = true;

		u32 to = count++;
		for (; to && m_d3d_writes - back[to - 1]->target_writes < m_d3d_writes - target->target_writes; --to)
		{
			back[to] = back[to - 1];
		}
		back[to] = target;
	};

	for (u32 i = 0; i < d3d_targets_all; ++i)
	{
		const auto& target = d3d_target_of(*draw, i);
		if (target.target_behind && target.target_behind_first <= (page | 4095u) && target.target_behind_last >= (page & ~4095u))
		{
			take(i);
		}
	}

	if (!count)
	{
		return false;
	}

	// and those drawn before one of them over the same memory, which would
	// else go over it later
	for (bool more = true; more;)
	{
		more = false;

		for (u32 i = 0; i < d3d_targets_all; ++i)
		{
			const auto& target = d3d_target_of(*draw, i);
			if (!target.target_behind || taken[i])
			{
				continue;
			}

			const u32 place = d3d_place(target);
			const u32 size = d3d_memory_size(target);
			for (u32 k = 0; k < count && !taken[i]; ++k)
			{
				if (m_d3d_writes - target.target_writes > m_d3d_writes - back[k]->target_writes &&
					d3d_place(*back[k]) < place + u64{size} && place < d3d_place(*back[k]) + u64{d3d_memory_size(*back[k])})
				{
					take(i);
					more = true;
				}
			}
		}
	}

	const auto is_covered = [&](u32 k)
	{
		const auto* target = back[k];
		bool covered = !target->target_writes;

		for (u32 j = k + 1; j < count && !covered; ++j)
		{
			covered = d3d_place(*back[j]) == d3d_place(*target) && back[j]->target_pitch == target->target_pitch &&
				back[j]->target_width * d3d_across(*back[j]) * back[j]->target_texel >= target->target_width * d3d_across(*target) * target->target_texel &&
				back[j]->target_height * d3d_down(*back[j]) >= target->target_height * d3d_down(*target);
		}

		return covered;
	};

	if (m_serving_guest_fault && d3d_memory_later(backend, back, count, is_covered))
	{
		return true;
	}

	for (u32 k = 0; k < count; ++k)
	{
		auto* target = back[k];

		if (!is_covered(k))
		{
			const u32 slot = rsx_drawn_reads_asked(&m_d3d_reads, d3d_place(*target));

			if ((target->target_back == slot + 1 && target->target_back_writes == target->target_writes) || d3d_back_copy(backend, target, slot, false))
			{
				d3d_back_write(backend, target, true);
			}
		}

		d3d_memory_open(target, false);
	}

	return true;
}

template <typename Backend>
bool D3DGSRender::d3d_page_ajar(Backend& backend, u32 address, bool is_writing)
{
	auto* draw = &backend;
	const u32 first = address & ~4095u;
	const u32 last = address | 4095u;

	const u32 at = static_cast<u32>(std::find(m_d3d_ajar, m_d3d_ajar + m_d3d_ajar_count, first) - m_d3d_ajar);
	if (at == std::size(m_d3d_ajar))
	{
		return false;
	}

	for (u32 i = 0; i < d3d_targets_all; ++i)
	{
		const auto& target = d3d_target_of(*draw, i);
		if (target.target_behind && target.target_behind_first <= last && target.target_behind_last >= first)
		{
			// (one that is all in this page would be open to the game too)
			const u32 place = d3d_place(target);
			const u32 begins = place - target.target_tiled_lead;
			if (target.target_behind_first == first && target.target_behind_last == last)
			{
				return false;
			}

			// Not beside it, or for a write not certain to end before it
			if (begins <= (is_writing ? last : std::min(address | 63u, last)) && u64{place} + d3d_memory_size(target) > address)
			{
				return false;
			}
		}
	}

	if (is_writing)
	{
		// What a note of the write would have done, but for the buffers it
		// is only beside
		for (u32 i = 0; i < RSX_D3D11_TEXTURES_SLOTS; ++i)
		{
			auto* texture = &draw->textures.textures_slots[i];
			if (texture->texture_resource && texture->texture_watched && texture->texture_first <= last && texture->texture_last >= first)
			{
				d3d11_texture_unwatch(texture, false);
			}
		}

		for (auto* targets : { draw->targets.targets_colour, draw->targets.targets_depth })
		{
			for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX; ++i)
			{
				auto& target = targets[i];
				if (target.target_texture && target.target_watched && target.target_first <= last && target.target_last >= first && target.target_pitch &&
					d3d_place(target) <= last && u64{d3d_place(target)} + d3d_memory_size(target) > address)
				{
					d3d11_target_unwatch(&target, false);
				}
			}
		}
	}

	m_d3d_ajar[at] = first;
	m_d3d_ajar_count = std::max(m_d3d_ajar_count, at + 1);
	utils::memory_protect(vm::base(first), 4096, is_writing ? utils::protection::rw : utils::protection::ro);
	return true;
}

// The renderer is about to read that memory, or to have the driver read it:
// what was drawn there is put there first. In a fault it could not be, with
// the driver in the middle of a call
template <typename Backend>
void D3DGSRender::d3d_memory_wanted(Backend& backend, u32 first, u32 last)
{
	if (!retro_atomic_load_acquire_int(&s_d3d_closed))
	{
		return;
	}

	for (u64 page = first & ~4095u; page <= last; page += 4096)
	{
		u32 read_only = 0;
		u32 no_access = 0;
		rsx_page_locks_get(static_cast<u32>(page), &read_only, &no_access);

		if (!no_access)
		{
			continue;
		}

		bool drawn = false;
		for (u32 i = 0; i < d3d_targets_all; ++i)
		{
			const auto& target = d3d_target_of(backend, i);
			drawn = drawn || (target.target_behind && d3d_place(target) <= last && u64{d3d_place(target)} + d3d_memory_size(target) > first);
		}

		if (drawn || !d3d_page_ajar(backend, static_cast<u32>(std::max<u64>(page, first)), false))
		{
			d3d_memory_back(backend, static_cast<u32>(page));
		}
	}
}

void D3DGSRender::d3d_pages_shut()
{
	while (m_d3d_ajar_count)
	{
		const u32 page = m_d3d_ajar[--m_d3d_ajar_count];
		d3d_memory_protect(page, page, 0, 0);
	}
}

// What was just drawn is not in memory
template <typename Backend>
void D3DGSRender::d3d_target_behind(Backend& backend, typename Backend::target_type* target)
{
	auto* draw = &backend;

	if (target->target_behind || !target->target_watched || !target->target_pitch || !(d3d_is_depth(*target) ? g_cfg.video.write_depth_buffer : g_cfg.video.write_color_buffers) || d3d_drawn_texel(*target) < 0)
	{
		return;
	}

	const u32 place = d3d_place(*target) - target->target_tiled_lead;
	const u64 last = d3d_place(*target) + u64{d3d_memory_size(*target)} - 1;
	if (place < target->target_first || last > target->target_last)
	{
		return;
	}

	d3d_memory_close(target, place, static_cast<u32>(last));

	// A texture made of it as it was is to be made again, when it is used
	for (u32 i = 0; i < RSX_D3D11_TEXTURES_SLOTS; ++i)
	{
		auto* texture = &draw->textures.textures_slots[i];
		if (texture->texture_watched && texture->texture_resource && texture->texture_first <= last && texture->texture_last >= place)
		{
			d3d11_texture_unwatch(texture, false);
		}
	}
}

// The same for the buffers now drawn to, after the draw: a page beside them
// can be read for it
template <typename Backend>
void D3DGSRender::d3d_targets_behind(Backend& backend, bool colour, bool depth)
{
	auto* draw = &backend;
	// (not rows, in memory: what is copied back is)
	const bool rows = rsx::method_registers.surface_type() != rsx::surface_raster_type::swizzle;

	for (u32 i = 0; colour && i < draw->targets.targets_now_colours_count; ++i)
	{
		if (rows)
		{
			d3d_target_behind(backend, draw->targets.targets_now_colours[i]);
		}
		else
		{
			d3d_memory_open(draw->targets.targets_now_colours[i], false);
		}
	}

	if (depth && rows && draw->targets.targets_now_depth)
	{
		d3d_target_behind(backend, draw->targets.targets_now_depth);
	}
}

bool D3D11GSRender::d3d11_set_targets()
{
	auto* draw = m_d3d11.get();

	u32 colour_addresses[4]{};
	const u32 colours = d3d_colour_addresses(colour_addresses);

	draw->targets.targets_scale = resolution_scaling_config.scale_percent;
	draw->targets.targets_scale_over = resolution_scaling_config.min_scalable_dimension;

	d3d_targets_left(*draw, colour_addresses, colours, get_zeta_surface_address());

	if (!rsx_d3d11_targets_set_many(&draw->targets, draw->device, draw->context,
			colour_addresses, colours, d3d_surface_format_of(rsx::method_registers.surface_color()).format, get_zeta_surface_address(),
			rsx::method_registers.surface_clip_width(), rsx::method_registers.surface_clip_height()))
	{
		return false;
	}

	d3d_watch_targets(*draw);
	return true;
}

void D3DGSRender::do_local_task(rsx::FIFO::state state)
{
	if (m_d3d_ajar_count)
	{
		d3d_pages_shut();
	}

	// Threads that wait for what was drawn (on_access_violation)
	serve_guest_faults();

	GSRender::do_local_task(state);

	if (rsx_guest_faults_pending())
	{
		// Come after that look, and their interrupt was just cleared
		m_eng_interrupt_mask |= rsx::backend_interrupt;
	}

	if (m_overlay_manager && (async_flip_requested & flip_request::native_ui) &&
		(!in_begin_end || state == rsx::FIFO::state::empty) && !is_stopped())
	{
		rsx::display_flip_info_t info{};
		info.buffer = current_display_buffer;
		flip(info);
	}
}

void D3DGSRender::on_semaphore_acquire_wait()
{
	if ((async_flip_requested & flip_request::emu_requested) || rsx_guest_faults_pending())
	{
		do_local_task(rsx::FIFO::state::lock_wait);
	}
}

// ---- how much of what the game drew was seen ----

D3DGSRender::D3DGSRender(utils::serial* ar) noexcept : GSRender(ar)
{
	static_assert(::rsx::reports::occlusion_query_count <= RSX_QUERIES);

	for (u32 i = 0; i < m_occlusion_query_data.size(); ++i)
	{
		m_occlusion_query_data[i].driver_handle = i;
	}

	backend_config.supports_hw_conditional_render = true;
}

void D3DGSRender::begin_occlusion_query(rsx::reports::occlusion_query_info* query)
{
	query->result = 0;
	m_query_now = query;
	query_begin(query->driver_handle);
}

void D3DGSRender::end_occlusion_query(rsx::reports::occlusion_query_info* query)
{
	ensure(query == m_query_now);
	m_query_now = nullptr;
	query_end();
}

void D3DGSRender::discard_occlusion_query(rsx::reports::occlusion_query_info* query)
{
	if (query == m_query_now)
	{
		end_occlusion_query(query);
	}

	query_drop(query->driver_handle);
}

bool D3DGSRender::check_occlusion_query_status(rsx::reports::occlusion_query_info* query)
{
	return !query->num_draws || query_done(query->driver_handle);
}

void D3DGSRender::get_occlusion_query_result(rsx::reports::occlusion_query_info* query)
{
	if (query->num_draws)
	{
		query->result += query_result(query->driver_handle);
	}

	query_drop(query->driver_handle);
}

void D3DGSRender::sync_hint(rsx::FIFO::interrupt_hint hint, rsx::reports::sync_hint_payload_t payload)
{
	rsx::thread::sync_hint(hint, payload);

	// (for a draw that depends on it, the GPU has it as it is)
	if (hint == rsx::FIFO::interrupt_hint::zcull_sync)
	{
		query_send(payload.query->driver_handle);
	}
}

void D3DGSRender::begin_conditional_rendering(const std::vector<rsx::reports::occlusion_query_info*>& sources)
{
	u32 count = 0;
	for (const auto* source : sources)
	{
		if (count < m_query_sources.size())
		{
			m_query_sources[count++] = static_cast<u16>(source->driver_handle);
		}
	}

	m_query_unseen = query_depend(m_query_sources.data(), count) == 0;
	rsx::thread::begin_conditional_rendering(sources);
}

void D3DGSRender::end_conditional_rendering()
{
	m_query_unseen = false;
	query_depend_end();
	rsx::thread::end_conditional_rendering();
}

void D3D11GSRender::query_begin(u32 query) { if (m_d3d11) rsx_d3d11_queries_begin(&m_d3d11->queries, query); }
void D3D11GSRender::query_end() { if (m_d3d11) rsx_d3d11_queries_end(&m_d3d11->queries); }
void D3D11GSRender::query_drop(u32 query) { if (m_d3d11) rsx_query_slots_drop(&m_d3d11->queries.queries_slots, query); }
bool D3D11GSRender::query_done(u32 query) { return !m_d3d11 || !m_d3d11->queries.queries_device || rsx_d3d11_queries_done(&m_d3d11->queries, query); }
u32 D3D11GSRender::query_result(u32 query) { return m_d3d11 ? rsx_d3d11_queries_result(&m_d3d11->queries, query) : 1; }

void D3D11GSRender::query_send(u32 query)
{
	if (!query_done(query))
	{
		m_d3d11->context->Flush();
	}
}

int D3D11GSRender::query_depend(const u16* queries, u32 count)
{
	const int depends = m_d3d11 ? rsx_d3d11_queries_depend(&m_d3d11->queries, queries, count) : -1;
	if (depends > 0)
	{
		m_d3d11->query_depends = true;
	}

	return depends;
}

void D3D11GSRender::query_depend_end()
{
	if (m_d3d11)
	{
		m_d3d11->query_depends = false;
	}
}

bool D3DGSRender::on_access_violation(u32 address, bool is_writing)
{
	// Any thread. A write to a page that textures were made from: the
	// thread makes the page writable itself and leaves a note, which the
	// renderer takes before its next draw. Nothing is waited for.
	if (is_writing && utils::get_page_size() == 4096)
	{
		switch (rsx_page_locks_begin_write(address))
		{
		case 0:
			break;
		case 1:
			utils::memory_protect(vm::base(address & ~4095u), 4096, utils::protection::rw);
			if (!rsx_page_locks_end_write(address))
			{
				// No room for a note
				retro_atomic_store_release_int(&s_d3d11_textures_all_written, 1);
			}
			return true;
		default:
			// Another thread has just done it
			return true;
		}
	}

	// What was drawn there is not in memory yet: only the renderer can put it
	// there, and the thread waits for it
	if (retro_atomic_load_acquire_int(&s_d3d_closed))
	{
		u32 read_only = 0;
		u32 no_access = 0;
		rsx_page_locks_get(address, &read_only, &no_access);

		if (no_access)
		{
			if (is_current_thread())
			{
				if (memory_back(address, is_writing))
				{
					return true;
				}
			}
			else
			{
				rsx_guest_fault_t fault;
				if (rsx_guest_faults_post(&fault, address, is_writing))
				{
					m_eng_interrupt_mask |= rsx::backend_interrupt;
					attend();
					vm::temporary_unlock();
					rsx_guest_fault_wait(&fault);
				}

				// Tried again: there is no more to it, or it is another's
				return true;
			}
		}
	}

	if (!is_current_thread() && zcull_ctrl && zcull_ctrl->may_own(address))
	{
		// A page of the game's reports, which only the renderer opens
		rsx_guest_fault_t fault;
		if (rsx_guest_faults_post(&fault, address, is_writing))
		{
			m_eng_interrupt_mask |= rsx::backend_interrupt;
			attend();
			vm::temporary_unlock();
			return !!rsx_guest_fault_wait(&fault);
		}

		// The renderer is going: tried again without it
		return true;
	}

	if (is_current_thread() && zcull_ctrl && zcull_ctrl->on_access_violation(address))
	{
		// A page somebody else holds. When a texture shares it, nobody
		// left a note of the write
		u32 read_only = 0;
		u32 no_access = 0;
		rsx_page_locks_get(address, &read_only, &no_access);
		if (read_only)
		{
			retro_atomic_store_release_int(&s_d3d11_textures_all_written, 1);
		}

		return true;
	}

	return false;
}

template <typename Backend>
void D3DGSRender::d3d_invalidate_range(Backend& backend, const utils::address_range32& range)
{
	auto* draw = &backend;

	// The memory goes: what was made from it is not found there again
	for (u32 i = 0; i < RSX_D3D11_TEXTURES_SLOTS; ++i)
	{
		auto* texture = &draw->textures.textures_slots[i];
		if (texture->texture_resource && texture->texture_watched &&
			texture->texture_first <= range.end && texture->texture_last >= range.start)
		{
			d3d11_texture_unwatch(texture, true);
		}
	}

	for (auto* targets : { draw->targets.targets_colour, draw->targets.targets_depth })
	{
		for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX; ++i)
		{
			auto& target = targets[i];
			if (target.target_texture && target.target_watched &&
				target.target_first <= range.end && target.target_last >= range.start)
			{
				d3d11_target_unwatch(&target, true);
			}
		}
	}
}

bool D3D11GSRender::memory_back(u32 address, bool is_writing)
{
	return m_d3d11 && m_d3d11->ready && ((!m_serving_guest_fault && d3d_page_ajar(*m_d3d11, address, is_writing)) || d3d_memory_back(*m_d3d11, address));
}

void D3D11GSRender::on_invalidate_memory_range(const utils::address_range32& range, rsx::invalidation_cause cause)
{
	auto* draw = m_d3d11.get();
	if (!draw || !draw->textures.textures_slots || cause != rsx::invalidation_cause::unmap)
	{
		return;
	}

	d3d_invalidate_range(*draw, range);
}

template <typename Backend>
void D3DGSRender::d3d_sync_texture_writes(Backend& backend)
{
	auto* draw = &backend;

	if (m_d3d_ajar_count)
	{
		d3d_pages_shut();
	}

	if (m_d3d_backs)
	{
		d3d_backs_arrived(backend);
	}

	// Buffers that were not told of a copy beside them, or of one they have
	// themselves, are watched again from here on: after the pages that were
	// written until now, that copy's among them, are gone through
	const auto watch_again = [&]()
	{
		if (!m_d3d_watch_again) [[likely]]
		{
			return;
		}

		m_d3d_watch_again = false;

		for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX * 2; ++i)
		{
			auto& target = i < RSX_D3D11_TARGETS_MAX ? draw->targets.targets_colour[i] : draw->targets.targets_depth[i - RSX_D3D11_TARGETS_MAX];
			if (d3d_holds(target) && !target.target_watched && target.target_first < target.target_last)
			{
				d3d_target_watch(&target, target.target_first, target.target_last);
			}
		}
	};

	if (retro_atomic_load_acquire_int(&s_d3d11_textures_all_written)) [[unlikely]]
	{
		retro_atomic_store_release_int(&s_d3d11_textures_all_written, 0);

		for (u32 i = 0; i < RSX_D3D11_TEXTURES_SLOTS; ++i)
		{
			auto* texture = &draw->textures.textures_slots[i];
			if (texture->texture_resource)
			{
				d3d11_texture_unwatch(texture, false);
			}
		}

		for (auto* targets : { draw->targets.targets_colour, draw->targets.targets_depth })
		{
			for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX; ++i)
			{
				if (targets[i].target_texture && targets[i].target_watched)
				{
					d3d11_target_unwatch(&targets[i], false);
					targets[i].target_unsure = true;
				}
			}
		}
	}

	if (!rsx_page_locks_pending()) [[likely]]
	{
		watch_again();
		return;
	}

	// The pages guest threads wrote to since: the textures made from them
	// are read again when next used. All of them in one go: a game writes
	// its textures from several threads, and the pages come in any order
	const auto* runs = m_d3d_written;
	const u32 count = rsx_page_locks_take_runs(m_d3d_written);

	for (u32 i = 0; i < RSX_D3D11_TEXTURES_SLOTS; ++i)
	{
		auto* texture = &draw->textures.textures_slots[i];
		if (texture->texture_resource && texture->texture_watched &&
			rsx_page_runs_find(runs, count, texture->texture_first, texture->texture_last) != count)
		{
			d3d11_texture_unwatch(texture, false);
		}
	}

	for (u32 i = 0; i < d3d_targets_all; ++i)
	{
		auto& target = d3d_target_of(*draw, i);
		if (!target.target_texture || !target.target_watched)
		{
			continue;
		}

		const u32 first = target.target_first & ~4095u;
		const u32 last = target.target_last | 4095u;
		for (u32 k = rsx_page_runs_find(runs, count, first, last); k < count && runs[k].run_first <= last && target.target_watched; ++k)
		{
			const u32 end = std::min(last, runs[k].run_last);
			for (u64 page = std::max(first, runs[k].run_first); page <= end && target.target_watched; page += 4096)
			{
				// Told of the next write before this one is looked at
				d3d_memory_protect(static_cast<u32>(page), static_cast<u32>(page), 0, 0);

				if (d3d_memory_touched(target, static_cast<u32>(page)))
				{
					d3d11_target_unwatch(&target, false);
				}
			}
		}
	}

	watch_again();
}

template <typename Backend>
bool D3DGSRender::d3d_frame_in_memory(Backend& backend, u32 address, u32 pitch, u32 width, u32 height)
{
	auto* draw = &backend;

	if (draw->watch_textures)
	{
		// A game that shows frames of its own may draw nothing between
		// them: what it wrote is taken note of here too
		d3d_sync_texture_writes(backend);
	}

	if (auto* target = draw->target_colour_at(address); target && target->target_writes)
	{
		if (!target->target_stale)
		{
			d3d_target_current(backend, target);
			return false;
		}

		if (target->target_unsure)
		{
			// Some write was not told of, and it was most likely not to
			// this buffer: what was drawn is shown, and the memory is
			// watched again for one that is
			if (!target->target_watched)
			{
				d3d_target_watch(target, target->target_first, target->target_last);
			}

			return false;
		}
	}

	const u64 size = u64{pitch} * (height - 1) + u64{width} * 4;
	return address && pitch >= width * 4 && address + size <= 0x100000000ull &&
		vm::check_addr(address, vm::page_readable, static_cast<u32>(size));
}

void D3DGSRender::d3d_write_frame(void* to, u32 row_pitch, u32 address, u32 pitch, u32 width, u32 height, u8 format)
{
	const u8* from = vm::_ptr<const u8>(address);
	u8* row = static_cast<u8*>(to);

	for (u32 y = 0; y < height; ++y, from += pitch, row += row_pitch)
	{
		if (format == CELL_VIDEO_OUT_BUFFER_COLOR_FORMAT_X8B8G8R8)
		{
			// Unused, blue, green, red in memory: red and blue change places
			const auto* texels = reinterpret_cast<const be_t<u32>*>(from);
			for (u32 x = 0; x < width; ++x)
			{
				const u32 texel = texels[x];
				reinterpret_cast<u32*>(row)[x] = (texel & 0xFF00FF00u) | ((texel >> 16) & 0xFFu) | ((texel & 0xFFu) << 16);
			}
		}
		else
		{
			copy_data_swap_u32(reinterpret_cast<u32*>(row), reinterpret_cast<const u32*>(from), width);
		}
	}
}

namespace
{
	// The first of the places, none of the console's, that the copies of
	// what a draw both reads and writes are at: 1 is d3d_copy_image's, the
	// four from 2 on d3d_logic_targets'
	constexpr u32 d3d_read_address = 6;

	// and the place of a picture that is brought from memory
	constexpr u32 d3d_memory_address = 10;

	// and, from here on, of what is drawn on its way into a texture: one
	// for each format there is
	constexpr u32 d3d_texture_address = 11;

	// and of the levels of a texture that is made at a raised resolution
	constexpr u32 d3d_raised_address = 19;
}

// One buffer of width by height texels at address, made of all those that
// have a part of it and that takes says yes to, when wants does to one of
// them, and when it is more than already texels
template <typename Backend, typename Takes, typename Wants>
bool D3DGSRender::d3d_gather(Backend& backend, u32 address, u32 pitch, u32 texel, u32 width, u32 height, u64 already, Takes takes, Wants wants)
{
	auto* draw = &backend;
	const u64 last = u64{address} + u64{pitch} * (height - 1) + u64{width} * texel - 1;

	if (pitch < width * texel || last > 0xFFFFFFFFull || !draw->watch_textures)
	{
		return false;
	}

	// The buffers that have a part of it, and how much of it all have
	typename Backend::target_type* newest = nullptr;
	u64 covered = 0;
	bool wanted = false;

	for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX * 2; ++i)
	{
		const bool is_depth = i >= RSX_D3D11_TARGETS_MAX;
		auto& target = is_depth ? draw->targets.targets_depth[i - RSX_D3D11_TARGETS_MAX] : draw->targets.targets_colour[i];
		const u32 place = d3d_place(target);
		u32 x = 0;
		u32 y = 0;
		u32 to_x = 0;
		u32 to_y = 0;

		if (!d3d_holds(target) || target.target_texel != texel || target.target_pitch != pitch || place <= d3d_read_address + RSX_D3D11_TARGETS_DRAWN ||
			place > last || !takes(target, is_depth))
		{
			continue;
		}

		const u32 target_width = target.target_width * d3d_across(target);
		const u32 target_height = target.target_height * d3d_down(target);
		if (!(place <= address
			? rsx_image_texel_at(address, place, pitch, texel, target_width, target_height, &x, &y)
			: rsx_image_texel_at(place, address, pitch, texel, width, height, &to_x, &to_y)))
		{
			continue;
		}

		covered += u64{std::min(width - to_x, target_width - x)} * std::min(height - to_y, target_height - y);
		wanted = wanted || wants(target, is_depth);

		if (!newest || m_d3d_writes - target.target_writes < m_d3d_writes - newest->target_writes)
		{
			newest = &target;
		}
	}

	const bool is_depth = newest && d3d_is_depth(*newest);

	// (what is in memory besides is not read: of colour, most of it is to
	// be there. A game has no depth in memory)
	if (!wanted || covered <= already || (!is_depth && covered * 4 < u64{width} * height * 3) || !vm::check_addr(address, vm::page_readable, static_cast<u32>(last - address + 1)))
	{
		return false;
	}

	const u8 surface = newest->target_surface;
	auto* all = is_depth
		? draw->image_make_depth(address, width, height, newest)
		: draw->image_make(address, width, height, newest->target_format, newest);

	if (!all)
	{
		return true;
	}

	if (!all->target_writes || all->target_pitch != pitch || all->target_texel != texel || d3d_across(*all) != 1 || d3d_down(*all) != 1)
	{
		if (is_depth)
		{
			// as memory nothing was drawn to
			draw->image_clear_depth(all, 0.f, 0);
		}
		else
		{
			draw->image_clear(all);
		}

		all->target_writes = 0;
		all->target_seen = 0;
	}

	all->target_pitch = pitch;
	all->target_texel = static_cast<u8>(texel);
	all->target_surface = surface;
	all->target_across = all->target_down = 1;
	d3d_target_current(backend, all);

	all->target_stale = false;
	all->target_unsure = false;
	all->target_writes = ++m_d3d_writes ? m_d3d_writes : ++m_d3d_writes;
	all->target_seen = all->target_writes;

	if (!all->target_watched)
	{
		d3d_target_watch(all, address, static_cast<u32>(last));
	}

	return true;
}

// A picture the game has in memory, copied to a part of a buffer that was
// drawn here: brought into a buffer of its own, for the copy to be made on
// the GPU. Written into memory it would take the rest of the buffer's
// picture with it, which memory has not. The copy is then counted in the
// buffer's texels.
namespace
{
	// Texels of the game's memory as the common format has them
	void d3d_texels_from_memory(u32* row, const void* from, u32 width, u32 texel)
	{
		if (texel == 4)
		{
			copy_data_swap_u32(row, static_cast<const u32*>(from), width);
			return;
		}

		const auto* texels = static_cast<const be_t<u16>*>(from);
		for (u32 x = 0; x < width; ++x)
		{
			// R5G6B5: each channel's upper bits again below it
			const u32 value = texels[x];
			const u32 red = value >> 11;
			const u32 green = (value >> 5) & 63;
			const u32 blue = value & 31;
			row[x] = 0xFF000000u | (((red << 3) | (red >> 2)) << 16) | (((green << 2) | (green >> 4)) << 8) | ((blue << 3) | (blue >> 2));
		}
	}
}

// The picture in memory where a buffer is, into that buffer
template <typename Backend>
bool D3DGSRender::d3d_target_from_memory(Backend& backend, typename Backend::target_type* target)
{
	auto* draw = &backend;
	const u32 address = target->target_address;
	const u32 pitch = target->target_pitch;
	const u32 across = d3d_across(*target);
	const u32 down = d3d_down(*target);
	const u32 width = target->target_width;
	const u32 height = target->target_height;
	const bool is_depth = d3d_is_depth(*target);
	const int texel = d3d_drawn_texel(*target);

	if (texel < 0 || (is_depth && !draw->image_kinds_ready()))
	{
		return false;
	}

	const u32 texel_size = rsx_drawn_texel_size(texel);
	const u32 row_size = width * across * texel_size;
	const u32 rows = height * down;
	const bool swizzled = rsx::method_registers.surface_type() == rsx::surface_raster_type::swizzle;
	const u64 size = swizzled ? u64{row_size} * rows : u64{pitch} * (rows - 1) + row_size;
	if (address + size > 0x100000000ull || !vm::check_addr(address, vm::page_readable, static_cast<u32>(size)))
	{
		return false;
	}

	// (through the view that is never closed)
	const u8* from = vm::get_super_ptr<u8>(address);
	u32 from_pitch = pitch;
	rsx_tiled_region tiled{};
	u32 offset = 0;
	const bool is_tiled = !swizzled && target->target_tiled_size && d3d_tiled_region(address, target->target_tiled_size, tiled, offset);

	if (swizzled || is_tiled)
	{
		// In rows first, in memory of ours
		if (m_d3d_rows.size() < usz{row_size} * rows)
		{
			m_d3d_rows.resize(usz{row_size} * rows);
		}

		if (is_tiled)
		{
			rsx_tiled_rows_read(&tiled, offset, m_d3d_rows.data(), row_size, row_size, rows);
		}
		else if (!rsx_swizzle_part_read(from, width * across, rows, 0, 0, width * across, rows, m_d3d_rows.data(), row_size, texel_size))
		{
			return false;
		}

		from = m_d3d_rows.data();
		from_pitch = row_size;
	}

	// Depth comes as the colour whose words are the same
	const DXGI_FORMAT format = is_depth ? DXGI_FORMAT_B8G8R8A8_UNORM : target->target_format;
	const auto* before = draw->target_colour_at(d3d_memory_address);
	auto* picture = draw->image_make(d3d_memory_address,
		before ? std::max(width, before->target_width) : width, before ? std::max(height, before->target_height) : height,
		format, target, true);

	if (!picture || !draw->image_fill(picture, width, height, [&](u8* row, u32 row_pitch)
	{
		// (of several samples that a texel of the buffer is, the first)
		for (u32 y = 0; y < height; ++y, row += row_pitch, from += usz{from_pitch} * down)
		{
			rsx_drawn_from_memory(row, from, across * texel_size, width, texel);
		}
	}))
	{
		return false;
	}

	picture->target_stale = true;
	picture->target_pitch = 0;
	picture->target_across = picture->target_down = 1;

	rsx_image_region region{};
	if (!d3d_image_whole(picture->target_width, picture->target_height, width, height, region))
	{
		return false;
	}

	if (is_depth)
	{
		draw->image_draw_depth(picture, target, 0, 0, region);
	}
	else
	{
		draw->image_copy(picture, target, 0, 0, region);
	}

	return true;
}

template <typename Backend>
void D3DGSRender::d3d_targets_from_memory(Backend& backend, bool colour, bool depth)
{
	auto* draw = &backend;
	bool loaded = false;

	const auto load = [&](typename Backend::target_type* target)
	{
		if ((target->target_writes && !target->target_stale) || target->target_behind || !target->target_pitch || !target->target_height)
		{
			return;
		}

		// What was drawn over all of it since, as another format, is what is
		// there and not in memory: a clear is taken over (d3d_target_current)
		// and the rest is left, as without this option
		for (u32 i = 0; i < d3d_targets_all; ++i)
		{
			const auto& other = d3d_target_of(*draw, i);
			if (&other != target && d3d_holds(other) && m_d3d_writes - other.target_writes < m_d3d_writes - target->target_seen &&
				(other.target_format != target->target_format || other.target_texel != target->target_texel) && d3d_covers(other, *target))
			{
				return;
			}
		}

		// Told of a write from here on, before it is read
		if (!target->target_watched && draw->watch_textures)
		{
			const u64 last = u64{target->target_address} + std::max<u64>(u64{target->target_pitch} * target->target_height * d3d_down(*target), target->target_tiled_size) - 1;

			if (last <= 0xFFFFFFFFull && vm::check_addr(target->target_address, vm::page_readable, static_cast<u32>(last - target->target_address + 1)))
			{
				d3d_target_watch(target, target->target_address - target->target_tiled_lead, static_cast<u32>(last));
			}
		}

		if (d3d_target_from_memory(backend, target))
		{
			// (target_seen is left: what was drawn over that memory since,
			// and is not in it, comes after: d3d_target_current)
			target->target_stale = false;
			target->target_unsure = false;
			target->target_writes = ++m_d3d_writes ? m_d3d_writes : ++m_d3d_writes;
			loaded = true;
		}
	};

	if (depth && draw->targets.targets_now_depth)
	{
		load(draw->targets.targets_now_depth);
	}

	for (u32 i = 0; colour && i < draw->targets.targets_now_colours_count; ++i)
	{
		load(draw->targets.targets_now_colours[i]);
	}

	if (loaded)
	{
		set_targets();
	}
}

// All of a swizzled surface as it is in memory, into a buffer of its size.
// keep: does not give way to the picture it goes through
template <typename Backend>
bool D3DGSRender::d3d_memory_swizzled(Backend& backend, u32 address, u32 texel, typename Backend::target_type* to, typename Backend::target_type* keep)
{
	auto* draw = &backend;
	const u32 width = to->target_width;
	const u32 height = to->target_height;
	const u32 size = width * height * texel;

	if (to->target_format != DXGI_FORMAT_B8G8R8A8_UNORM || (texel != 2 && texel != 4) || u64{address} + size > 0x100000000ull ||
		!vm::check_addr(address, vm::page_readable, size))
	{
		return false;
	}

	const auto* before = draw->target_colour_at(d3d_memory_address);
	auto* picture = draw->image_make(d3d_memory_address,
		before ? std::max(width, before->target_width) : width, before ? std::max(height, before->target_height) : height,
		DXGI_FORMAT_B8G8R8A8_UNORM, keep, true);

	// (in rows first, in memory of ours: what the GPU copies from is not
	// for reading)
	if (m_d3d_rows.size() < size)
	{
		m_d3d_rows.resize(size);
	}

	if (!picture || !rsx_swizzle_part_read(vm::_ptr<const u8>(address), width, height, 0, 0, width, height, m_d3d_rows.data(), width * texel, texel) ||
		!draw->image_fill(picture, width, height, [&](u8* row, u32 row_pitch)
	{
		for (u32 y = 0; y < height; ++y, row += row_pitch)
		{
			d3d_texels_from_memory(reinterpret_cast<u32*>(row), m_d3d_rows.data() + usz{y} * width * texel, width, texel);
		}
	}))
	{
		return false;
	}

	picture->target_stale = true;
	picture->target_pitch = 0;
	picture->target_across = picture->target_down = 1;

	rsx_image_region region{};
	if (!d3d_image_whole(picture->target_width, picture->target_height, width, height, region))
	{
		return false;
	}

	draw->image_copy(picture, to, 0, 0, region);
	return true;
}

template <typename Backend>
typename Backend::target_type* D3DGSRender::d3d_memory_picture(Backend& backend, u32 src_address, u32 src_pitch, u32 dst_address, u32 dst_pitch, rsx_image_copy& copy, u32& unit, u32& to_unit)
{
	auto* draw = &backend;
	typename Backend::target_type* to = nullptr;
	u32 to_x = 0;
	u32 to_y = 0;

	if (copy.copy_mirror_y || !copy.copy_width || !copy.copy_height || copy.copy_width > 16384 || copy.copy_height > 16384)
	{
		return nullptr;
	}

	for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX * 2; ++i)
	{
		auto& target = i < RSX_D3D11_TARGETS_MAX ? draw->targets.targets_colour[i] : draw->targets.targets_depth[i - RSX_D3D11_TARGETS_MAX];
		u32 x = 0;
		u32 y = 0;
		if (d3d_holds(target) && target.target_pitch == dst_pitch && (!to || m_d3d_writes - target.target_writes < m_d3d_writes - to->target_writes) &&
			rsx_image_texel_at(dst_address, d3d_place(target), dst_pitch, target.target_texel, target.target_width * d3d_across(target), target.target_height * d3d_down(target), &x, &y))
		{
			to = &target;
			to_x = x;
			to_y = y;
		}
	}

	if (!to || to->target_format != DXGI_FORMAT_B8G8R8A8_UNORM ||
		(to->target_texel == 2 && to->target_surface != static_cast<u8>(rsx::surface_color_format::r5g6b5)))
	{
		return nullptr;
	}

	rsx_image_copy as = copy;
	u32 texel = unit;
	if (unit == 1)
	{
		// bytes: a whole number of texels, one for one
		texel = to->target_texel;
		if (copy.copy_width % texel || copy.copy_scaled_width != copy.copy_width || copy.copy_scaled_height != copy.copy_height ||
			copy.copy_clip_x || copy.copy_clip_width < copy.copy_width)
		{
			return nullptr;
		}

		as.copy_width = as.copy_scaled_width = as.copy_clip_width = copy.copy_width / texel;
	}
	else if (to->target_texel != to_unit)
	{
		return nullptr;
	}

	const u32 written_width = std::min(as.copy_clip_width, as.copy_scaled_width);
	const u32 written_height = std::min(as.copy_clip_height, as.copy_scaled_height);
	if (!to_x && !to_y && written_width >= to->target_width * d3d_across(*to) && written_height >= to->target_height * d3d_down(*to))
	{
		// All of it: what is in memory is then all there is
		return nullptr;
	}

	const u64 size = u64{src_pitch} * (as.copy_height - 1) + u64{as.copy_width} * texel;
	if (src_pitch < as.copy_width * texel || src_address + size > 0x100000000ull || !vm::check_addr(src_address, vm::page_readable, static_cast<u32>(size)))
	{
		return nullptr;
	}

	// As large as it has been; but no larger where it is read between
	// texels
	const auto* before = draw->target_colour_at(d3d_memory_address);
	const bool scaled = as.copy_scaled_width != as.copy_width || as.copy_scaled_height != as.copy_height;
	auto* picture = draw->image_make(d3d_memory_address,
		scaled || !before ? as.copy_width : std::max(as.copy_width, before->target_width),
		scaled || !before ? as.copy_height : std::max(as.copy_height, before->target_height), DXGI_FORMAT_B8G8R8A8_UNORM, to, true);

	if (!picture)
	{
		return nullptr;
	}

	if (!draw->image_fill(picture, as.copy_width, as.copy_height, [&](u8* row, u32 row_pitch)
	{
		const u8* from = vm::_ptr<const u8>(src_address);
		for (u32 y = 0; y < as.copy_height; ++y, row += row_pitch, from += src_pitch)
		{
			d3d_texels_from_memory(reinterpret_cast<u32*>(row), from, as.copy_width, texel);
		}
	}))
	{
		return nullptr;
	}

	picture->target_stale = true;
	picture->target_pitch = 0;
	picture->target_texel = static_cast<u8>(texel);
	picture->target_surface = static_cast<u8>(texel == 2 ? rsx::surface_color_format::r5g6b5 : rsx::surface_color_format::a8r8g8b8);
	picture->target_across = picture->target_down = 1;

	copy = as;
	if (unit == 1)
	{
		unit = to_unit = texel;
	}

	return picture;
}

template <typename Backend>
bool D3DGSRender::d3d_copy_image(Backend& backend, u32 src_address, u32 src_pitch, u32 dst_address, u32 dst_pitch, rsx_image_copy& copy, u32 unit, u32 to_unit, bool interpolate, const rsx::blit_dst_info* swizzled)
{
	auto* draw = &backend;

	if (draw->watch_textures)
	{
		d3d_sync_texture_writes(backend);
	}

	// The picture copied: one that was drawn here, and is what the game
	// would find in that memory
	typename Backend::target_type* from = nullptr;
	typename Backend::target_type* to = nullptr;
	rsx_image_region region{};

	// Of several over the same memory, the one drawn to last is what is there
	const auto newer = [&](const auto& target, const auto* than) -> bool
	{
		return !than || m_d3d_writes - target.target_writes < m_d3d_writes - than->target_writes;
	};

	// From texels of one size to the other: between R5G6B5 and the common
	// format, which are both drawn as the latter
	bool converts = unit != to_unit;
	const bool scaled = copy.copy_mirror_x || copy.copy_mirror_y || copy.copy_scaled_width != copy.copy_width || copy.copy_scaled_height != copy.copy_height;

	// (and how many of its texels are in that buffer, and are not)
	u64 has = 0;
	bool part = false;

	const auto find = [&]()
	{
		from = nullptr;
		for (auto* targets : { draw->targets.targets_colour, draw->targets.targets_depth })
		{
			for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX; ++i)
			{
				auto& target = targets[i];
				const u32 texel = target.target_texel;
				u32 x = 0;
				u32 y = 0;
				const u32 target_width = target.target_width * d3d_across(target);
				const u32 target_height = target.target_height * d3d_down(target);
				if (!d3d_holds(target) || !newer(target, from) || target.target_pitch != src_pitch ||
					!rsx_image_texel_at(src_address, d3d_place(target), src_pitch, texel, target_width, target_height, &x, &y))
				{
					continue;
				}

				if (converts && (texel != unit || target.target_format != DXGI_FORMAT_B8G8R8A8_UNORM ||
					(unit == 2 && target.target_surface != static_cast<u8>(rsx::surface_color_format::r5g6b5))))
				{
					continue;
				}

				rsx_image_copy whole = copy;
				if (texel != unit)
				{
					// Counted in texels of another size than the buffer's: texel
					// for texel, and a whole number of the buffer's
					const u32 across = copy.copy_width * unit;
					const u32 clip_x = copy.copy_clip_x * unit;
					const u32 clip_width = copy.copy_clip_width * unit;

					if (scaled || across % texel || clip_x % texel || clip_width % texel)
					{
						continue;
					}

					whole.copy_width = whole.copy_scaled_width = across / texel;
					whole.copy_clip_x = clip_x / texel;
					whole.copy_clip_width = clip_width / texel;
				}

				if (rsx_image_region found{}; rsx_image_region_of(&whole, x, y, target_width, target_height, &found))
				{
					d3d_image_samples(target, found);
					from = &target;
					region = found;
					has = u64{std::min(whole.copy_width, target_width - x)} * std::min(whole.copy_height, target_height - y);
					part = has < u64{whole.copy_width} * whole.copy_height;
				}
			}
		}
	};

	find();

	if (from && part && !copy.copy_mirror_x && !copy.copy_mirror_y)
	{
		// The rest of it may be in others beside that one
		const u32 texel = from->target_texel;
		const auto format = from->target_format;
		const bool as_depth = d3d_is_depth(*from);
		const u8 surface = from->target_surface;

		if (!(copy.copy_width * unit % texel) && d3d_gather(backend, src_address, src_pitch, texel, copy.copy_width * unit / texel, copy.copy_height, has,
			[&](const auto& target, bool is_depth) { return is_depth == as_depth && target.target_format == format && (is_depth || target.target_surface == surface); },
			[](const auto&, bool) { return true; }))
		{
			find();
		}
	}

	const bool from_memory = !from;

	if (!from)
	{
		from = d3d_memory_picture(backend, src_address, src_pitch, dst_address, dst_pitch, copy, unit, to_unit);
		if (!from || !rsx_image_region_of(&copy, 0, 0, from->target_width, from->target_height, &region))
		{
			return false;
		}

		converts = unit != to_unit;
	}
	else
	{
		d3d_target_current(backend, from);
	}

	// Where it goes: into a buffer that is there and holds the place, or
	// one made for it - all of a buffer the game shows, though this copy
	// may be a part of it
	const bool is_depth = from >= draw->targets.targets_depth && from < draw->targets.targets_depth + RSX_D3D11_TARGETS_MAX;
	const u32 texel = from->target_texel;
	const u32 to_texel = converts ? to_unit : texel;
	u32 to_x = 0;
	u32 to_y = 0;

	// What cannot be copied is drawn, into a buffer of the common format or
	// into depth, of which a part cannot be copied at all
	if (!region.region_exact && (is_depth ? !draw->image_depth_ready() : (!draw->image_ready() || from->target_format != DXGI_FORMAT_B8G8R8A8_UNORM)))
	{
		return false;
	}

	for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX; ++i)
	{
		auto& target = (is_depth ? draw->targets.targets_depth : draw->targets.targets_colour)[i];
		u32 x = 0;
		u32 y = 0;
		if (target.target_texture && newer(target, to) && !target.target_stale && target.target_pitch == dst_pitch &&
			d3d_across(target) == 1 && d3d_down(target) == 1 &&
			target.target_format == from->target_format && target.target_texel == to_texel &&
			(!converts || to_unit != 2 || target.target_surface == static_cast<u8>(rsx::surface_color_format::r5g6b5)) &&
			rsx_image_texel_at(dst_address, target.target_address, dst_pitch, to_texel, target.target_width, target.target_height, &x, &y) &&
			region.region_width <= target.target_width - x && region.region_height <= target.target_height - y)
		{
			to = &target;
			to_x = x;
			to_y = y;
		}
	}

	// A copy within one buffer, or one that takes the place of what it is
	// made from, goes through a buffer that is at no place of the console's:
	// what is copied is there first, as it will be
	constexpr u32 aside_address = 1;
	const auto aside = [&]() -> bool
	{
		if (is_depth && !draw->image_depth_ready())
		{
			return false;
		}

		// As large as it has been: one is made once
		auto* through = is_depth ? draw->target_depth_at(aside_address) : draw->target_colour_at(aside_address);
		const u32 width = std::max({ from->target_width, region.region_width, through ? through->target_width : 0u });
		const u32 height = std::max({ from->target_height, region.region_height, through ? through->target_height : 0u });
		through = is_depth
			? draw->image_make_depth(aside_address, width, height, from)
			: draw->image_make(aside_address, width, height, from->target_format, from);
		if (!through)
		{
			return false;
		}

		if (is_depth)
		{
			draw->image_draw_depth(from, through, 0, 0, region);
		}
		else if (region.region_exact)
		{
			draw->image_copy(from, through, 0, 0, region);
		}
		else
		{
			draw->image_draw(from, through, 0, 0, region, interpolate);
		}

		// No copy or texture finds it
		through->target_stale = true;
		draw->frames_lack.copied(from->target_address, aside_address);
		through->target_pitch = 0;
		through->target_texel = from->target_texel;
		through->target_surface = from->target_surface;
		through->target_across = through->target_down = 1;

		rsx_image_copy rest{};
		rest.copy_width = rest.copy_scaled_width = rest.copy_clip_width = region.region_width;
		rest.copy_height = rest.copy_scaled_height = rest.copy_clip_height = region.region_height;
		from = through;
		return rsx_image_region_of(&rest, 0, 0, through->target_width, through->target_height, &region);
	};

	// Whether a depth buffer can be copied to one of that size: whole
	const auto whole_depth = [&](u32 width, u32 height) -> bool
	{
		return region.region_exact && !region.region_x && !region.region_y && !to_x && !to_y &&
			region.region_width == width && region.region_height == height && from->target_width == width && from->target_height == height;
	};

	bool made = false;
	const bool was_there = !!to;

	if (!to)
	{
		u32 address = dst_address;
		u32 width = region.region_width;
		u32 height = region.region_height;
		to_x = to_y = 0;

		if (region.region_exact && !region.region_x && !region.region_y && unit > 1 && width * texel == 1024 * unit &&
			from->target_width > width && from->target_width * to_texel <= dst_pitch)
		{
			// The unit's copies are made 1024 texels wide at the most by
			// the console's library: the first of several
			width = from->target_width;
			height = from->target_height;
		}

		for (u32 i = 0; i < display_buffers_count; ++i)
		{
			const u32 shown_width = display_buffers[i].width;
			const u32 shown_height = display_buffers[i].height;
			const u32 shown = rsx::get_address(display_buffers[i].offset, CELL_GCM_LOCATION_LOCAL);
			u32 x = 0;
			u32 y = 0;

			if (!is_depth && to_texel == 4 && from->target_format == DXGI_FORMAT_B8G8R8A8_UNORM && display_buffers[i].pitch == dst_pitch &&
				rsx_image_texel_at(dst_address, shown, dst_pitch, 4, shown_width, shown_height, &x, &y) &&
				region.region_width <= shown_width - x && region.region_height <= shown_height - y)
			{
				address = shown;
				width = shown_width;
				height = shown_height;
				to_x = x;
				to_y = y;
				break;
			}
		}

		// A part of a swizzled surface: a buffer for all of it, or a texture
		// of it would not find the part
		typename Backend::target_type* start = nullptr;

		if (swizzled)
		{
			if (from->target_format != DXGI_FORMAT_B8G8R8A8_UNORM || (to_texel != 2 && to_texel != 4))
			{
				return false;
			}

			address = swizzled->rsx_address;
			width = swizzled->swizzled_width;
			height = swizzled->swizzled_height;
			to_x = swizzled->offset_x;
			to_y = swizzled->offset_y;

			// Its first part, which was a surface of its own until now, is
			// there in the same order when it is square or twice as wide
			start = draw->target_colour_at(address);
			if (start && (start == from || !d3d_holds(*start) || start->target_format != from->target_format || start->target_texel != to_texel ||
				d3d_across(*start) != 1 || d3d_down(*start) != 1 || start->target_pitch != start->target_width * to_texel ||
				start->target_width > width || start->target_height > height || (start->target_width & (start->target_width - 1)) ||
				(start->target_width != start->target_height && start->target_width != start->target_height * 2)))
			{
				start = nullptr;
			}
		}

		if (address == from->target_address)
		{
			// Over itself, at another size
			if (!aside())
			{
				return true;
			}
		}

		if (is_depth && !whole_depth(width, height) && !draw->image_depth_ready())
		{
			return false;
		}

		to = is_depth ? draw->image_make_depth(address, width, height, from) : draw->image_make(address, width, height, from->target_format, from);
		if (!to)
		{
			return false;
		}

		if (to != from && (!to->target_writes || to->target_pitch != dst_pitch || to->target_texel != to_texel ||
			d3d_across(*to) != 1 || d3d_down(*to) != 1))
		{
			// It has nothing of what is there: that is put in below, and
			// where nothing was drawn there is nothing
			if (is_depth)
			{
				if (!whole_depth(width, height))
				{
					draw->image_clear_depth(to);
				}
			}
			else if (region.region_width < to->target_width || region.region_height < to->target_height)
			{
				if (!swizzled || !d3d_memory_swizzled(backend, address, to_texel, to, from))
				{
					draw->image_clear(to);
				}

				if (rsx_image_region all{}; start && start != to && start->target_texture && d3d_place(*start) == address &&
					d3d_image_whole(start->target_width, start->target_height, width, height, all))
				{
					draw->image_copy(start, to, 0, 0, all);
				}
			}

			made = to->target_texel != to_texel;
			to->target_writes = 0;
			to->target_seen = 0;
			to->target_pitch = dst_pitch;
			to->target_texel = to_texel;
			to->target_across = to->target_down = 1;
		}
	}

	if (to != from)
	{
		draw->frames_lack.copied(from->target_address, to->target_address);
	}

	if (to != from && (region.region_width < to->target_width || region.region_height < to->target_height))
	{
		d3d_target_current(backend, to);
	}

	if (to == from)
	{
		if (region.region_exact && region.region_x == to_x && region.region_y == to_y)
		{
			// Onto itself
			return true;
		}

		// Within one buffer, which Direct3D copies no part of over another.
		// In memory it would be made of what is not there.
		if (!aside())
		{
			return true;
		}
	}

	if (is_depth && !whole_depth(to->target_width, to->target_height))
	{
		if (!draw->image_depth_ready())
		{
			return false;
		}

		draw->image_draw_depth(from, to, to_x, to_y, region);
	}
	else if (region.region_exact)
	{
		draw->image_copy(from, to, to_x, to_y, region);
	}
	else
	{
		draw->image_draw(from, to, to_x, to_y, region, interpolate);
	}

	// What is there now is this, until the game writes there itself
	to->target_stale = false;
	to->target_unsure = false;
	to->target_writes = ++m_d3d_writes ? m_d3d_writes : ++m_d3d_writes;
	to->target_seen = to->target_writes;
	to->target_across = to->target_down = 1;
	to->target_pitch = dst_pitch;
	if (!converts)
	{
		to->target_surface = from->target_surface;
	}
	else if (made || to->target_texel != to_texel || (region.region_width == to->target_width && region.region_height == to->target_height))
	{
		// R5G6B5 has no alpha to give; beside what is there already, that
		// is left
		to->target_surface = static_cast<u8>(to_unit == 2 ? rsx::surface_color_format::r5g6b5 : rsx::surface_color_format::x8r8g8b8_o8r8g8b8);
	}
	to->target_texel = to_texel;

	if (!to->target_watched && draw->watch_textures)
	{
		const u64 last = u64{to->target_address} + u64{dst_pitch} * (to->target_height - 1) + u64{to->target_width} * to->target_texel - 1;

		if (last <= 0xFFFFFFFFull && vm::check_addr(to->target_address, vm::page_readable, static_cast<u32>(last - to->target_address + 1)))
		{
			d3d_target_watch(to, to->target_address, static_cast<u32>(last));
		}
	}

	if (from_memory)
	{
		// It goes to memory as well, for whoever reads that as something
		// else than the buffer. That is not a write the buffers are to be
		// told of
		const u64 first = dst_address;
		const u64 last = first + u64{dst_pitch} * region.region_height;

		for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX * 2; ++i)
		{
			auto& target = i < RSX_D3D11_TARGETS_MAX ? draw->targets.targets_colour[i] : draw->targets.targets_depth[i - RSX_D3D11_TARGETS_MAX];
			if (target.target_texture && target.target_watched && target.target_first <= last && target.target_last >= first)
			{
				d3d11_memory_unwatch(target.target_first, target.target_last, &target.target_watched, false);
				m_d3d_watch_again = true;
			}
		}

		return false;
	}

	if (!is_depth)
	{
		if (swizzled)
		{
			// Not rows, in memory
			d3d_memory_open(to, false);
		}
		else if (was_there || (region.region_width == to->target_width && region.region_height == to->target_height))
		{
			// (of a buffer made larger than this, the rest is not known)
			d3d_target_behind(backend, to);
			if (d3d_back_begin(backend, to))
			{
				draw->back_kick();
			}
		}
	}

	return true;
}

// The renderer itself writes there next, height rows of width bytes: what was
// made of that memory is let go of in one go, where each page of it would
// fault first
template <typename Backend>
void D3DGSRender::d3d_memory_to_write(Backend& backend, u32 address, u32 pitch, u32 width, u32 height)
{
	auto* draw = &backend;
	const u64 last = u64{address} + u64{pitch} * (std::max(height, 1u) - 1) + width - 1;

	// (a page is soon done, or some are none of its)
	if (!width || !height || last > 0xFFFFFFFFull || last - address < 4096 || (height > 1 && pitch >= u64{width} + 4096))
	{
		return;
	}

	// In tiles it is all over the rows of them that it is in, of 64 rows each
	u32 first_written = address;
	u32 last_written = static_cast<u32>(last);
	if (const auto tiled = get_tiled_memory_region(utils::address_range32::start_length(address, static_cast<u32>(last - address + 1))))
	{
		const u32 row = u32{tiled.tile->pitch} * 64;
		first_written = tiled.base_address + (address - tiled.base_address) / row * row;
		last_written = tiled.base_address + static_cast<u32>(std::min<u64>(((last - tiled.base_address) / row + 1) * u64{row}, tiled.tile->size)) - 1;
	}

	for (u32 i = 0; i < RSX_D3D11_TEXTURES_SLOTS; ++i)
	{
		auto* texture = &draw->textures.textures_slots[i];
		if (texture->texture_resource && texture->texture_watched && texture->texture_first <= last_written && texture->texture_last >= first_written)
		{
			d3d11_texture_unwatch(texture, false);
		}
	}

	// Not one that is only in the same page
	const auto is_there = [&](const auto& target)
	{
		return target.target_texture && target.target_first <= last && target.target_last >= address &&
			d3d_place(target) <= last && u64{d3d_place(target)} + d3d_memory_size(target) > address;
	};

	// What was drawn and is not in memory yet need not go there when all of
	// it is written over: the GPU is not waited for. Else it goes now
	for (u32 i = 0; i < d3d_targets_all; ++i)
	{
		auto& target = d3d_target_of(*draw, i);
		if (target.target_behind && is_there(target) && !target.target_tiled_size && d3d_place(target) == address &&
			(target.target_pitch == pitch || height == 1) && target.target_height * d3d_down(target) <= height &&
			target.target_width * d3d_across(target) * target.target_texel <= width)
		{
			d3d_memory_open(&target, false);
		}
	}

	for (u32 i = 0; i < d3d_targets_all; ++i)
	{
		auto& target = d3d_target_of(*draw, i);
		if (target.target_behind && is_there(target))
		{
			d3d_memory_back(backend, target.target_behind_first);
		}
	}

	for (u32 i = 0; i < d3d_targets_all; ++i)
	{
		auto& target = d3d_target_of(*draw, i);
		if (target.target_watched && is_there(target))
		{
			d3d11_target_unwatch(&target, false);
		}
	}
}

template <typename Backend>
bool D3DGSRender::d3d_scaled_image(Backend& backend, const rsx::blit_src_info& src, const rsx::blit_dst_info& dst, bool interpolate)
{
	// Some of a swizzled surface: not from its start; or from there, and the
	// whole of it is a buffer already
	bool part = false;

	if (dst.swizzled && dst.swizzled_width)
	{
		part = dst.offset_x || dst.offset_y;

		if (!part && (dst.clip_width < dst.swizzled_width || dst.clip_height < dst.swizzled_height))
		{
			const auto* whole = backend.target_colour_at(dst.rsx_address);
			part = whole && d3d_holds(*whole) && whole->target_width == dst.swizzled_width && whole->target_height == dst.swizzled_height &&
				whole->target_pitch == u32{dst.swizzled_width} * dst.bpp;
		}
	}

	const u32 dst_pitch = part ? u32{dst.swizzled_width} * dst.bpp : dst.pitch;

	if (dst.swizzled && !part)
	{
		// In the swizzled order of a texture: all of one, which is then
		// read where it was made, in whatever order the game has it
		if (dst.offset_x || dst.offset_y || dst.clip_x || dst.clip_y || dst.clip_width != dst.width || dst.clip_height != dst.height ||
			dst.pitch != dst.clip_width * dst.bpp || (dst.clip_width & (dst.clip_width - 1)) || (dst.clip_height & (dst.clip_height - 1)))
		{
			return false;
		}
	}

	rsx_image_copy copy{};
	copy.copy_width = src.width;
	copy.copy_height = src.height;
	copy.copy_scaled_width = dst.width;
	copy.copy_scaled_height = dst.height;
	copy.copy_clip_x = dst.clip_x;
	copy.copy_clip_y = dst.clip_y;
	copy.copy_clip_width = dst.clip_width;
	copy.copy_clip_height = dst.clip_height;
	copy.copy_mirror_x = dst.scale_x < 0.f;
	copy.copy_mirror_y = dst.scale_y < 0.f;

	const u32 dst_address = dst.rsx_address + dst.offset_y * dst_pitch + dst.offset_x * u32{dst.bpp};

	if (d3d_copy_image(backend,
		src.rsx_address + src.offset_y * src.pitch + src.offset_x * u32{src.bpp}, src.pitch,
		dst_address, dst_pitch, copy, u32{src.bpp}, u32{dst.bpp}, interpolate, part ? &dst : nullptr))
	{
		return true;
	}

	if (!dst.swizzled)
	{
		d3d_written_beside(backend, dst_address, dst_pitch, u32{dst.clip_width} * dst.bpp, dst.clip_height);
	}

	return false;
}

// A picture the console's 2D units write into memory, now: the buffers it is
// beside, in the same rows, are not to take that for a write over them, which
// the pages of memory alone do not tell apart
template <typename Backend>
void D3DGSRender::d3d_written_beside(Backend& backend, u32 address, u32 pitch, u32 width, u32 height)
{
	auto* draw = &backend;

	if (!width || !height)
	{
		return;
	}

	const u64 last = u64{address} + u64{pitch} * (height - 1) + width - 1;

	for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX * 2; ++i)
	{
		auto& target = i < RSX_D3D11_TARGETS_MAX ? draw->targets.targets_colour[i] : draw->targets.targets_depth[i - RSX_D3D11_TARGETS_MAX];

		// (by whole pages, of which it may be only in the same)
		if (target.target_watched && d3d_holds(target) && (target.target_pitch == pitch || height == 1) &&
			(target.target_first & ~4095u) <= last && (target.target_last | 4095u) >= address &&
			rsx_image_apart(d3d_place(target), target.target_width * d3d_across(target) * target.target_texel, target.target_height * d3d_down(target),
				address, width, height, target.target_pitch))
		{
			d3d11_memory_unwatch(target.target_first, target.target_last, &target.target_watched, false);
			m_d3d_watch_again = true;
		}
	}
}

template <typename Backend>
bool D3DGSRender::d3d_buffer(Backend& backend, u32 src_address, u32 src_pitch, u32 dst_address, u32 dst_pitch, u32 line_length, u32 line_count)
{
	rsx_image_copy copy{};

	if (line_count == 1 || (src_pitch == line_length && dst_pitch == line_length))
	{
		// Memory in one piece: a picture when it is one, from its start
		const auto* target = backend.target_colour_at(src_address);
		if (const auto* depth = backend.target_depth_at(src_address); depth && depth->target_writes && !depth->target_stale &&
			(!target || !target->target_writes || target->target_stale || m_d3d_writes - depth->target_writes < m_d3d_writes - target->target_writes))
		{
			target = depth;
		}

		if (!target || !target->target_pitch || !target->target_texel || !d3d_holds(*target))
		{
			// From memory: whole rows of a buffer that was drawn here
			const auto* to = backend.target_colour_at(dst_address);
			for (u32 i = 0; !to && i < RSX_D3D11_TARGETS_MAX; ++i)
			{
				auto& other = backend.targets.targets_colour[i];
				u32 x = 0;
				u32 y = 0;
				if (d3d_holds(other) && rsx_image_texel_at(dst_address, d3d_place(other), other.target_pitch, other.target_texel, other.target_width, other.target_height * d3d_down(other), &x, &y) && !x)
				{
					to = &other;
				}
			}

			const u64 length = u64{line_length} * line_count;
			if (!to || !d3d_holds(*to) || !to->target_texel || length < to->target_pitch || length % to->target_pitch)
			{
				return false;
			}

			src_pitch = dst_pitch = to->target_pitch;
			copy.copy_width = copy.copy_scaled_width = copy.copy_clip_width = to->target_width * d3d_across(*to) * to->target_texel;
			copy.copy_height = copy.copy_scaled_height = copy.copy_clip_height = static_cast<u32>(length / to->target_pitch);
			return d3d_copy_image(backend, src_address, src_pitch, dst_address, dst_pitch, copy, 1, 1, false);
		}

		src_pitch = dst_pitch = target->target_pitch;
		copy.copy_width = target->target_width * d3d_across(*target) * target->target_texel;
		copy.copy_height = static_cast<u32>(std::min<u64>((u64{line_length} * line_count + src_pitch - copy.copy_width) / src_pitch, target->target_height * d3d_down(*target)));
	}
	else
	{
		copy.copy_width = line_length;
		copy.copy_height = line_count;
	}

	copy.copy_scaled_width = copy.copy_clip_width = copy.copy_width;
	copy.copy_scaled_height = copy.copy_clip_height = copy.copy_height;
	if (d3d_copy_image(backend, src_address, src_pitch, dst_address, dst_pitch, copy, 1, 1, false))
	{
		return true;
	}

	d3d_written_beside(backend, dst_address, dst_pitch, line_length, line_count);
	return false;
}

bool D3D11GSRender::scaled_image_from_memory(const rsx::blit_src_info& src, const rsx::blit_dst_info& dst, bool interpolate)
{
	if (!(m_d3d11 && m_d3d11->ready))
	{
		return false;
	}

	if (d3d_scaled_image(*m_d3d11, src, dst, interpolate))
	{
		return true;
	}

	// (some of a swizzled surface is all over it)
	if (!(dst.swizzled && dst.swizzled_width && (dst.offset_x || dst.offset_y)))
	{
		d3d_memory_to_write(*m_d3d11, dst.rsx_address + dst.offset_y * dst.pitch + dst.offset_x * u32{dst.bpp}, dst.pitch, u32{dst.clip_width} * dst.bpp, dst.clip_height);
	}

	return false;
}

bool D3D11GSRender::buffer_from_memory(u32 src_address, u32 src_pitch, u32 dst_address, u32 dst_pitch, u32 line_length, u32 line_count)
{
	if (!(m_d3d11 && m_d3d11->ready))
	{
		return false;
	}

	if (d3d_buffer(*m_d3d11, src_address, src_pitch, dst_address, dst_pitch, line_length, line_count))
	{
		return true;
	}

	d3d_memory_to_write(*m_d3d11, dst_address, dst_pitch, line_length, line_count);
	return false;
}

namespace
{
	// What a vertex program's texture has no setting for
	bool d3d_texture_alpha_kill(const rsx::fragment_texture& tex) { return tex.alpha_kill_enabled(); }
	bool d3d_texture_alpha_kill(const rsx::vertex_texture&) { return false; }
	rsx::comparison_function d3d_texture_zfunc(const rsx::fragment_texture& tex) { return tex.zfunc(); }
	rsx::comparison_function d3d_texture_zfunc(const rsx::vertex_texture&) { return rsx::comparison_function::never; }
	rsx::texture_max_anisotropy d3d_texture_aniso(const rsx::fragment_texture& tex) { return tex.max_aniso(); }
	rsx::texture_max_anisotropy d3d_texture_aniso(const rsx::vertex_texture&) { return rsx::texture_max_anisotropy::x1; }
	void d3d_texture_format_ex(rsx::sampled_image_descriptor_base* sampled, const rsx::fragment_texture& tex) { sampled->format_ex = tex.format_ex(); }
	void d3d_texture_format_ex(rsx::sampled_image_descriptor_base*, const rsx::vertex_texture&) {}
}

namespace
{
	// A part of a buffer of from_width by from_height, texel for texel
	bool d3d_image_part(u32 width, u32 height, u32 from_x, u32 from_y, u32 from_width, u32 from_height, rsx_image_region& region)
	{
		rsx_image_copy part{};
		part.copy_width = part.copy_scaled_width = part.copy_clip_width = width;
		part.copy_height = part.copy_scaled_height = part.copy_clip_height = height;
		return rsx_image_region_of(&part, from_x, from_y, from_width, from_height, &region);
	}

	// Whether what is in a buffer can be put into a texture of that format:
	// as it is, or drawn into one of the texture's format first
	template <typename Backend, typename Target>
	bool d3d_texture_takes(const Backend& backend, const Target& target, bool is_depth, const rsx_d3d11_texture_format& format, u32 gcm_format)
	{
		if (is_depth)
		{
			switch (gcm_format)
			{
			case CELL_GCM_TEXTURE_DEPTH24_D8:
			case CELL_GCM_TEXTURE_DEPTH24_D8_FLOAT: return target.target_texel == 4 && backend.image_depth_ready();
			case CELL_GCM_TEXTURE_DEPTH16:
			case CELL_GCM_TEXTURE_DEPTH16_FLOAT: return target.target_texel == 2 && backend.image_into(format.format_dxgi);
			case CELL_GCM_TEXTURE_A8R8G8B8:
			case CELL_GCM_TEXTURE_D8R8G8B8: return target.target_texel == 4 && backend.image_kinds_ready();
			default: return false;
			}
		}

		return d3d_surface_reads_as(static_cast<rsx::surface_color_format>(target.target_surface), gcm_format) &&
			((target.target_format == format.format_dxgi && d3d_across(target) == 1 && d3d_down(target) == 1 && target.target_scale == 100) || backend.image_into(format.format_dxgi));
	}
}

template <typename Backend, typename Texture>
typename Backend::texture_type* D3DGSRender::d3d_texture_drawn(Backend& backend, const Texture& tex, typename Backend::texture_type* texture,
	const rsx_d3d11_texture_format& format, u32 gcm_format, u8* alpha)
{
	auto* draw = &backend;
	typename Backend::target_type* pieces[RSX_D3D11_TARGETS_MAX * 2];
	u32 count = 0;
	const bool reads_depth = gcm_format == CELL_GCM_TEXTURE_DEPTH24_D8 || gcm_format == CELL_GCM_TEXTURE_DEPTH24_D8_FLOAT;

	if (texture->texture_first >= texture->texture_last)
	{
		return texture;
	}

	// The buffers over the texture's memory that hold what is there, in the
	// order they were drawn to
	for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX * 2; ++i)
	{
		const bool is_depth = i >= RSX_D3D11_TARGETS_MAX;
		auto& target = is_depth ? draw->targets.targets_depth[i - RSX_D3D11_TARGETS_MAX] : draw->targets.targets_colour[i];
		if (!d3d_holds(target) || d3d_place(target) > texture->texture_last ||
			u64{d3d_place(target)} + u64{target.target_pitch} * target.target_height * d3d_down(target) <= texture->texture_first ||
			!d3d_texture_takes(backend, target, is_depth, format, gcm_format))
		{
			continue;
		}

		u32 at = count++;
		for (; at && m_d3d_writes - pieces[at - 1]->target_writes < m_d3d_writes - target.target_writes; --at)
		{
			pieces[at] = pieces[at - 1];
		}
		pieces[at] = &target;
	}

	if (!count)
	{
		return texture;
	}

	u64 mark = 1;
	for (u32 i = 0; i < count; ++i)
	{
		const u32 words[2] = { pieces[i]->target_writes, d3d_place(*pieces[i]) };
		mark = xxh3_64(words, sizeof(words), mark);
		pieces[i]->target_used = draw->targets.targets_clock;
	}
	// (its two lowest bits: that there is one, and that something was
	// copied)
	mark = (mark << 2) | 1;

	const u8 alpha_drawn = d3d_is_depth(*pieces[count - 1]) ? u8{RSX_D3D11_SWIZZLE_A}
		: d3d_surface_alpha(static_cast<rsx::surface_color_format>(pieces[count - 1]->target_surface));

	const bool linear = !!(tex.format() & CELL_GCM_TEXTURE_LN);
	const u32 texel = format.format_texel_size;

	// Which of what is drawn on its way into a texture is of its format
	const u32 kind = texel == 4 ? 0 : texel != 2 ? 4 : format.format_dxgi == DXGI_FORMAT_B5G6R5_UNORM ? 1 : format.format_dxgi == DXGI_FORMAT_R16_UNORM ? 2 : 3;

	// Where a buffer and a level at address have the same memory: x and y
	// in the level, from_x and from_y in the buffer
	const auto placed = [&](typename Backend::target_type* from, u32 address, u32 pitch, u32 width, u32 height, u32& x, u32& y, u32& from_x, u32& from_y) -> bool
	{
		const u32 from_address = d3d_place(*from);
		const u32 from_width = from->target_width * d3d_across(*from);
		const u32 from_height = from->target_height * d3d_down(*from);
		x = y = from_x = from_y = 0;

		if (address == from_address)
		{
			return from->target_pitch == pitch || (!linear && from_width == width);
		}

		// In a swizzled texture a part is not a rectangle's rows
		return linear && from->target_pitch == pitch &&
			(address > from_address
				? rsx_image_texel_at(address, from_address, pitch, texel, from_width, from_height, &from_x, &from_y)
				: rsx_image_texel_at(from_address, address, pitch, texel, width, height, &x, &y));
	};

	// A buffer to draw into, as large as it has been; of its own texels
	const auto aside = [&](u32 address, u32 width, u32 height, typename Backend::target_type* keep) -> typename Backend::target_type*
	{
		const auto* before = draw->target_colour_at(address);
		if (before && before->target_format != format.format_dxgi)
		{
			before = nullptr;
		}

		auto* made = draw->image_make(address, before ? std::max(width, before->target_width) : width,
			before ? std::max(height, before->target_height) : height, format.format_dxgi, keep, true);
		if (made)
		{
			made->target_stale = true;
			made->target_pitch = 0;
		}
		return made;
	};

	if constexpr (std::is_same_v<Texture, rsx::fragment_texture>)
	{
		// Of buffers that are drawn at a raised resolution a texture is
		// made at that as well: another than the one with the game's
		// memory, which is under them where they leave any of it
		const auto& made = texture->texture_key;
		const u32 percent = made.key_kind == RSX_D3D11_TEXTURE_2D || made.key_kind == RSX_D3D11_TEXTURE_CUBE
			? rsx_image_scale_of(made.key_width, made.key_height, draw->targets.targets_scale, draw->targets.targets_scale_over) : 100;

		bool raised_wanted = false;
		for (u32 i = 0; i < count && percent != 100; ++i)
		{
			raised_wanted |= pieces[i]->target_scale != 100;
		}

		if (raised_wanted)
		{
			if (texture->texture_drawn == mark)
			{
				// None of them has any of it
				return texture;
			}

			auto key = made;
			key.key_scale = percent;

			const u64 raised_mark = (xxh3_64(&texture->texture_tag, sizeof(texture->texture_tag), mark) << 2) | 3;
			auto* raised = draw->texture_find(key);

			if (raised && raised->texture_drawn == raised_mark)
			{
				*alpha = alpha_drawn;
				return raised;
			}

			auto& layouts = draw->layouts;
			rsx::get_subresources_layout(layouts, tex);

			const u32 raised_width = rsx_image_scaled_side(made.key_width, percent);
			const u32 raised_height = rsx_image_scaled_side(made.key_height, percent);
			u32 found = 0;
			bool failed = false;

			// First whether there is any, then each level
			for (u32 pass = 0; pass < 2 && !failed; ++pass)
			{
				if (pass)
				{
					if (!found)
					{
						texture->texture_drawn = mark;
						return texture;
					}

					if (!raised && !(raised = draw->texture_add(key, format)))
					{
						break;
					}
				}

				for (const auto& layout : layouts)
				{
					if (layout.border || layout.level >= made.key_levels)
					{
						failed |= !!layout.border;
						continue;
					}

					const u32 width = layout.width_in_texel;
					const u32 height = layout.height_in_texel;
					const u32 pitch = layout.pitch_in_block * texel;
					const u32 address = static_cast<u32>(reinterpret_cast<const u8*>(std::get<0>(layout.data.raw())) - vm::g_base_addr);
					const u32 to_width = std::max(raised_width >> layout.level, 1u);
					const u32 to_height = std::max(raised_height >> layout.level, 1u);

					// The last one that has all of the level, and how
					// many are drawn from there on
					u32 first = 0;
					u32 parts = 0;
					bool all = false;
					u32 x, y, from_x, from_y;

					for (u32 i = 0; i < count; ++i)
					{
						auto* from = pieces[i];
						if (!placed(from, address, pitch, width, height, x, y, from_x, from_y))
						{
							continue;
						}

						++found;
						++parts;
						if (!x && !y && from->target_width * d3d_across(*from) - from_x >= width && from->target_height * d3d_down(*from) - from_y >= height)
						{
							first = i;
							parts = 1;
							all = true;
						}
					}

					if (!pass)
					{
						continue;
					}

					if (all && parts == 1)
					{
						// As it is, where it is of the texture's kind and
						// its texels are the level's
						auto* from = pieces[first];
						placed(from, address, pitch, width, height, x, y, from_x, from_y);

						const u32 left = rsx_image_scaled(from_x, from->target_scale);
						const u32 top = rsx_image_scaled(from_y, from->target_scale);
						const bool same = d3d_across(*from) == 1 && d3d_down(*from) == 1 &&
							!(from_x * from->target_scale % 100) && !(from_y * from->target_scale % 100);

						if (same && reads_depth && !from_x && !from_y && from->target_scaled_width == to_width && from->target_scaled_height == to_height)
						{
							draw->texture_copy(raised, layout.level, layout.layer, 0, 0, 0, from, 0, 0, 0, 0);
							continue;
						}

						if (same && !reads_depth && from->target_format == format.format_dxgi &&
							std::min(rsx_image_scaled(from_x + width, from->target_scale), from->target_scaled_width) - left == to_width &&
							std::min(rsx_image_scaled(from_y + height, from->target_scale), from->target_scaled_height) - top == to_height)
						{
							draw->texture_copy(raised, layout.level, layout.layer, 0, 0, 0, from, left, top, to_width, to_height);
							continue;
						}
					}

					auto* to = reads_depth ? draw->image_make_depth(d3d_raised_address, to_width, to_height, pieces[first], true)
						: aside(d3d_raised_address + kind, to_width, to_height, pieces[first]);
					if (!to)
					{
						failed = true;
						break;
					}

					draw->textures_drew = true;
					to->target_stale = true;
					to->target_pitch = 0;
					to->target_used = draw->targets.targets_clock;

					if (!all && reads_depth)
					{
						// A game has no depth in memory
						draw->image_clear_depth(to, 0.f, 0);
					}
					else if (!all)
					{
						rsx_image_region region{};
						auto* under = aside(d3d_texture_address + kind, width, height, to);
						if (!under || !d3d_image_part(width, height, 0, 0, under->target_width, under->target_height, region))
						{
							failed = true;
							break;
						}

						draw->texture_copy_out(texture, layout.level, layout.layer, under);
						draw->image_draw(under, to, RECT{ 0, 0, static_cast<LONG>(to_width), static_cast<LONG>(to_height) }, region, false);
					}

					for (u32 i = first; i < count; ++i)
					{
						auto* from = pieces[i];
						if (!placed(from, address, pitch, width, height, x, y, from_x, from_y))
						{
							continue;
						}

						const u32 from_width = from->target_width * d3d_across(*from);
						const u32 from_height = from->target_height * d3d_down(*from);
						const u32 part_width = std::min(width - x, from_width - from_x);
						const u32 part_height = std::min(height - y, from_height - from_y);

						rsx_image_region region{};
						if (!d3d_image_part(part_width, part_height, from_x, from_y, from_width, from_height, region))
						{
							continue;
						}

						d3d_image_samples(*from, region);

						RECT rect{ static_cast<LONG>(x * to_width / width), static_cast<LONG>(y * to_height / height),
							static_cast<LONG>((x + part_width) * to_width / width), static_cast<LONG>((y + part_height) * to_height / height) };
						rect.right = std::max<LONG>(rect.right, rect.left + 1);
						rect.bottom = std::max<LONG>(rect.bottom, rect.top + 1);

						if (reads_depth)
						{
							draw->image_draw_depth(from, to, rect, region);
						}
						else
						{
							draw->image_draw(from, to, rect, region, false);
						}
					}

					draw->texture_copy(raised, layout.level, layout.layer, 0, 0, 0, to, 0, 0, reads_depth ? 0 : to_width, reads_depth ? 0 : to_height);
				}
			}

			if (raised && !failed)
			{
				raised->texture_drawn = raised_mark;
				*alpha = alpha_drawn;
				return raised;
			}
			// (else at the game's own resolution)
		}
	}

	if ((texture->texture_drawn & ~2ull) == mark)
	{
		// All of it is there already
		if (texture->texture_drawn & 2)
		{
			*alpha = alpha_drawn;
		}
		return texture;
	}

	auto& layouts = draw->layouts;
	rsx::get_subresources_layout(layouts, tex);

	bool copied = false;

	for (const auto& layout : layouts)
	{
		if (layout.border)
		{
			continue;
		}

		const u32 width = layout.width_in_texel;
		const u32 height = layout.height_in_texel;
		const u32 pitch = layout.pitch_in_block * texel;
		const u64 first = static_cast<u64>(reinterpret_cast<const u8*>(std::get<0>(layout.data.raw())) - vm::g_base_addr);

		for (u32 z = 0; z < layout.depth; ++z)
		{
			const u32 address = static_cast<u32>(first + u64{pitch} * height * z);
			typename Backend::target_type* whole = nullptr;

			for (u32 i = 0; i < count; ++i)
			{
				auto* from = pieces[i];
				u32 x = 0;
				u32 y = 0;
				u32 from_x = 0;
				u32 from_y = 0;

				const u32 from_width = from->target_width * d3d_across(*from);
				const u32 from_height = from->target_height * d3d_down(*from);

				if (!placed(from, address, pitch, width, height, x, y, from_x, from_y))
				{
					continue;
				}

				const u32 part_width = std::min(width - x, from_width - from_x);
				const u32 part_height = std::min(height - y, from_height - from_y);

				if (!reads_depth && from->target_format == format.format_dxgi && d3d_across(*from) == 1 && d3d_down(*from) == 1 && from->target_scale == 100)
				{
					draw->texture_copy(texture, layout.level, layout.layer, x, y, z, from, from_x, from_y, part_width, part_height);
					copied = true;
					continue;
				}

				// Of another format, of several samples a pixel or of
				// another scale than the texture, which has the game's: drawn
				// into a buffer of the texture's own format, and copied
				// from there. Direct3D copies depth as a whole alone, so
				// all of a level's parts are put together first; a game has
				// none in memory
				rsx_image_region region{};
				if (!d3d_image_part(part_width, part_height, from_x, from_y, from_width, from_height, region))
				{
					continue;
				}

				d3d_image_samples(*from, region);

				if (reads_depth)
				{
					if (part_width == width && part_height == height && from->target_width == width && from->target_height == height && from->target_scale == 100)
					{
						whole = from;
						continue;
					}

					auto* parts = draw->image_make_depth(d3d_texture_address, width, height, from, true);
					if (!parts)
					{
						continue;
					}

					draw->textures_drew = true;
					parts->target_stale = true;
					parts->target_pitch = 0;

					if (whole != parts)
					{
						rsx_image_region all{};
						if (whole && d3d_image_whole(width, height, width, height, all))
						{
							draw->image_copy(whole, parts, 0, 0, all);
						}
						else
						{
							draw->image_clear_depth(parts, 0.f, 0);
						}
						whole = parts;
					}

					draw->image_draw_depth(from, parts, x, y, region);
					continue;
				}

				auto* through = aside(d3d_texture_address + kind, part_width, part_height, from);
				if (!through)
				{
					continue;
				}

				draw->textures_drew = true;
				draw->image_draw(from, through, 0, 0, region, false);
				draw->texture_copy(texture, layout.level, layout.layer, x, y, z, through, 0, 0, part_width, part_height);
				copied = true;
			}

			if (whole)
			{
				draw->texture_copy(texture, layout.level, layout.layer, 0, 0, z, whole, 0, 0, 0, 0);
				copied = true;
			}
		}
	}

	if (copied)
	{
		*alpha = alpha_drawn;
		mark |= 2;
	}

	// (nothing of a buffer beside it, or of other rows: the memory is what
	// is read)
	texture->texture_drawn = mark;
	return texture;
}

namespace
{
	template <typename Target>
	struct d3d_drawn_texture
	{
		Target* target = nullptr;
		u32 x = 0; // where in it the texture is, in the console's texels
		u32 y = 0;
		bool depth_as_colour = false;
		bool part = false; // whether it has only a part of the texture
	};
}

template <typename Backend>
auto D3DGSRender::d3d_drawn_at(Backend& backend, const rsx::fragment_texture& tex)
{
	auto* draw = &backend;
	d3d_drawn_texture<typename Backend::target_type> drawn;

	const u32 gcm_format = tex.format() & ~(CELL_GCM_TEXTURE_LN | CELL_GCM_TEXTURE_UN);
	const bool reads_argb8 = gcm_format == CELL_GCM_TEXTURE_A8R8G8B8 || gcm_format == CELL_GCM_TEXTURE_D8R8G8B8;
	const bool reads_depth = rsx::classify_format(gcm_format) != rsx::RSX_FORMAT_CLASS_COLOR;
	rsx_d3d11_texture_format format;

	if (!tex.enabled() || tex.get_extended_texture_dimension() != rsx::texture_dimension_extended::texture_dimension_2d ||
		!rsx_d3d11_texture_format_of(gcm_format, &format) || (format.format_compressed && !reads_depth))
	{
		return drawn;
	}

	const u32 address = rsx::get_address(tex.offset(), tex.location());
	const u32 texel = rsx::get_format_block_size_in_bytes(gcm_format);
	const u32 width = tex.width();
	const u32 height = tex.height();

	// Whether half of the texture's second level or more was drawn as well,
	// in one buffer or in several
	const auto level_drawn = [&](u32 pitch) -> bool
	{
		const u32 next = address + pitch * height;
		const u32 next_width = std::max(width / 2, 1u);
		const u32 next_height = std::max(height / 2, 1u);
		u64 covered = 0;

		for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX * 2; ++i)
		{
			const bool is_depth = i >= RSX_D3D11_TARGETS_MAX;
			const auto& target = is_depth ? draw->targets.targets_depth[i - RSX_D3D11_TARGETS_MAX] : draw->targets.targets_colour[i];
			const u32 place = d3d_place(target);
			u32 x = 0;
			u32 y = 0;

			if (d3d_holds(target) && target.target_pitch == pitch && target.target_texel == texel && place >= next &&
				target.target_width * d3d_across(target) <= next_width && target.target_height * d3d_down(target) <= next_height &&
				d3d_texture_takes(backend, target, is_depth, format, gcm_format) &&
				rsx_image_texel_at(place, next, pitch, texel, next_width, next_height, &x, &y))
			{
				covered += u64{std::min(target.target_width * d3d_across(target), next_width - x)} * std::min(target.target_height * d3d_down(target), next_height - y);
			}
		}

		return covered * 2 >= u64{next_width} * next_height;
	};

	const auto look = [&](auto& target, bool is_depth)
	{
		const u32 place = d3d_place(target);

		if (!d3d_holds(target) || target.target_texel != texel || address < place || place <= d3d_read_address + RSX_D3D11_TARGETS_DRAWN ||
			(!is_depth && !d3d_surface_reads_as(static_cast<rsx::surface_color_format>(target.target_surface), gcm_format)))
		{
			return;
		}

		// One that has all of it before one that has a part, and of several
		// the one drawn to last
		const bool part = address == place && (tex.format() & CELL_GCM_TEXTURE_LN) && tex.pitch() == target.target_pitch &&
			(target.target_width * d3d_across(target) * 4 < width * 3 || target.target_height * d3d_down(target) * 4 < height * 3);

		if (drawn.target && part != drawn.part)
		{
			if (part)
			{
				return;
			}
		}
		else if (drawn.target && m_d3d_writes - target.target_writes > m_d3d_writes - drawn.target->target_writes)
		{
			return;
		}

		u32 x = 0;
		u32 y = 0;
		if (address == place)
		{
			// A texture much larger than the buffer is of several of them,
			// or of what is in memory as well; and one of several levels
			// may have had more than the first drawn (d3d_texture_drawn)
			if (part && d3d_texture_takes(backend, target, is_depth, format, gcm_format))
			{
				return;
			}

			if (tex.get_exact_mipmap_count() > 1 && target.target_width * d3d_across(target) <= width && target.target_height * d3d_down(target) <= height &&
				d3d_texture_takes(backend, target, is_depth, format, gcm_format) && level_drawn(target.target_pitch))
			{
				return;
			}
		}
		else
		{
			// Somewhere within the buffer, in rows as far apart, and most
			// of it there
			const u32 target_width = target.target_width * d3d_across(target);
			const u32 target_height = target.target_height * d3d_down(target);

			if (!(tex.format() & CELL_GCM_TEXTURE_LN) || tex.pitch() != target.target_pitch ||
				!rsx_image_texel_at(address, place, target.target_pitch, texel, target_width, target_height, &x, &y) ||
				std::min(width, target_width - x) * 4 < width * 3 || std::min(height, target_height - y) * 4 < height * 3)
			{
				return;
			}
		}

		drawn = { &target, x, y, is_depth && reads_argb8, part };
	};

	for (u32 i = 0; i < RSX_D3D11_TARGETS_MAX; ++i)
	{
		if (!reads_depth)
		{
			look(draw->targets.targets_colour[i], false);
		}

		if (reads_depth || reads_argb8)
		{
			look(draw->targets.targets_depth[i], true);
		}
	}

	return drawn;
}

template <typename Backend>
bool D3DGSRender::d3d_gather_target(Backend& backend, const rsx::fragment_texture& tex)
{
	auto* draw = &backend;
	const u32 gcm_format = tex.format() & ~(CELL_GCM_TEXTURE_LN | CELL_GCM_TEXTURE_UN);
	const bool reads_argb8 = gcm_format == CELL_GCM_TEXTURE_A8R8G8B8 || gcm_format == CELL_GCM_TEXTURE_D8R8G8B8;
	const bool reads_depth = rsx::classify_format(gcm_format) != rsx::RSX_FORMAT_CLASS_COLOR;
	rsx_d3d11_texture_format format;

	if (!tex.enabled() || !(tex.format() & CELL_GCM_TEXTURE_LN) || !draw->watch_textures || tex.get_exact_mipmap_count() > 1 ||
		tex.get_extended_texture_dimension() != rsx::texture_dimension_extended::texture_dimension_2d ||
		!rsx_d3d11_texture_format_of(gcm_format, &format) || (format.format_compressed && !reads_depth))
	{
		return false;
	}

	const u32 address = rsx::get_address(tex.offset(), tex.location());
	const u32 texel = rsx::get_format_block_size_in_bytes(gcm_format);
	const u32 width = tex.width();
	const u32 height = tex.height();
	const u32 pitch = tex.pitch();
	return d3d_gather(backend, address, pitch, texel, width, height, 0, [&](const auto& target, bool is_depth)
	{
		return is_depth ? reads_depth || reads_argb8 : !reads_depth && target.target_format == DXGI_FORMAT_B8G8R8A8_UNORM &&
			d3d_surface_reads_as(static_cast<rsx::surface_color_format>(target.target_surface), gcm_format);
	},
	[&](const auto& target, bool is_depth)
	{
		// (nor of one that is drawn at another scale than the game's: in a
		// texture it would be made the game's size)
		return is_depth || target.target_format != format.format_dxgi || d3d_across(target) > 1 || d3d_down(target) > 1 || target.target_scale != 100;
	});
}

// A draw can read a buffer it writes to, which Direct3D has no way to: soft
// particles hold the depth buffer they are tested against to their own
// depth, an effect takes the picture as it is so far. It reads a copy, made
// anew once the buffer was drawn to since: one for all the draws that only
// test against it.
template <typename Backend>
bool D3DGSRender::d3d_read_targets(Backend& backend)
{
	auto* draw = &backend;
	using target_type = typename Backend::target_type;
	target_type* colours[RSX_D3D11_TARGETS_DRAWN]{};
	target_type* const depth = draw->targets.targets_now_depth;
	const u32 count = draw->targets.targets_now_colours_count;
	u32 colours_read = 0;
	bool depth_read = false;
	bool copied = false;

	for (u32 i = 0; i < count; ++i)
	{
		colours[i] = draw->targets.targets_now_colours[i];
	}

	for (u32 textures_ref = current_fp_metadata.referenced_textures_mask, i = 0; textures_ref; textures_ref >>= 1, ++i)
	{
		if (!(textures_ref & 1))
		{
			continue;
		}

		const auto& tex = rsx::method_registers.fragment_textures[i];
		auto drawn = d3d_drawn_at(backend, tex);

		if ((!drawn.target || drawn.part) && d3d_gather_target(backend, tex))
		{
			copied = true;
			drawn = d3d_drawn_at(backend, tex);
		}

		if (const auto* target = drawn.target)
		{
			depth_read |= target == depth;
			for (u32 k = 0; k < count; ++k)
			{
				colours_read |= target == colours[k] ? 1u << k : 0u;
			}
		}
	}

	const auto make = [&](target_type* from, u32 address, bool is_depth)
	{
		if (const auto* copy = is_depth ? draw->target_depth_at(address) : draw->target_colour_at(address);
			copy && copy->target_writes == from->target_writes)
		{
			return;
		}

		auto* copy = is_depth
			? draw->image_make_depth(address, from->target_width, from->target_height, from)
			: draw->image_make(address, from->target_width, from->target_height, from->target_format, from);
		copied = true;

		rsx_image_region all{};
		if (copy && d3d_image_whole(from->target_width, from->target_height, from->target_width, from->target_height, all))
		{
			draw->image_copy(from, copy, 0, 0, all);
			copy->target_stale = true;
			copy->target_pitch = 0;
			copy->target_texel = from->target_texel;
			copy->target_surface = from->target_surface;
			copy->target_across = from->target_across;
			copy->target_down = from->target_down;
			copy->target_writes = from->target_writes;
		}
	};

	if (depth_read)
	{
		make(depth, d3d_read_address, true);
	}

	for (u32 k = 0; k < count; ++k)
	{
		if (colours_read & (1u << k))
		{
			make(colours[k], d3d_read_address + k, false);
		}
	}

	return copied;
}

template <typename Backend>
void D3DGSRender::d3d_load_textures(Backend& backend)
{
	auto* draw = &backend;

	// Making a texture can empty the table of them: the textures found
	// before it are then gone, and all are found again
	for (u32 pass = 0, emptied = draw->textures.textures_emptied; pass < 2; ++pass, emptied = draw->textures.textures_emptied)
	{
		for (u32 textures_ref = current_fp_metadata.referenced_textures_mask, i = 0; textures_ref; textures_ref >>= 1, ++i)
		{
			if (textures_ref & 1)
			{
				d3d_load_texture(backend, i, rsx::method_registers.fragment_textures[i],
					static_cast<typename Backend::sampled_type*>(fs_sampler_state[i].get()), false);
			}
		}

		for (u32 textures_ref = current_vp_metadata.referenced_textures_mask, i = 0; textures_ref; textures_ref >>= 1, ++i)
		{
			if ((textures_ref & 1) && i < vs_sampler_state.size())
			{
				d3d_load_texture(backend, i, rsx::method_registers.vertex_textures[i],
					static_cast<typename Backend::sampled_type*>(vs_sampler_state[i].get()), true);
			}
		}

		if (emptied == draw->textures.textures_emptied)
		{
			break;
		}
	}
}

// A draw that reads a picture something was left out of: what it draws lacks
// it too (d3d_frames_lack)
template <typename Backend>
void D3DGSRender::d3d_draw_lacks(Backend& backend)
{
	auto* draw = &backend;

	if (!rsx_frames_lack_recent(&draw->frames_lack))
	{
		return;
	}

	u32 since = 0;
	for (u32 textures_ref = current_fp_metadata.referenced_textures_mask, i = 0; textures_ref; textures_ref >>= 1, ++i)
	{
		if (textures_ref & 1)
		{
			if (const auto* surface = static_cast<const typename Backend::sampled_type*>(fs_sampler_state[i].get())->surface)
			{
				since = std::max(since, rsx_frames_lack_since(&draw->frames_lack, surface->target_address));
			}
		}
	}

	if (since)
	{
		draw->frames_lack.lacks(draw->targets, since);
	}
}

template <typename Backend, typename Texture, typename Sampled>
void D3DGSRender::d3d_load_texture(Backend& backend, u32 i, const Texture& tex, Sampled* sampled, bool vertex)
{
	auto* draw = &backend;

	{
		const auto had_class = sampled->format_class;
		const auto had_type = sampled->image_type;

		draw->sampled_clear(sampled);
		sampled->format_class = rsx::RSX_FORMAT_CLASS_UNDEFINED;

		u32 swizzle_bits = 0;
		rsx_d3d11_texture_format format;
		const u32 gcm_format = tex.format() & ~(CELL_GCM_TEXTURE_LN | CELL_GCM_TEXTURE_UN);

		rsx_d3d11_texture_key key;
		std::memset(&key, 0, sizeof(key));

		const auto dimension = tex.get_extended_texture_dimension();
		bool usable = tex.enabled() && rsx_d3d11_texture_format_of(gcm_format, &format);

		switch (dimension)
		{
		case rsx::texture_dimension_extended::texture_dimension_2d:
			key.key_kind = RSX_D3D11_TEXTURE_2D;
			break;
		case rsx::texture_dimension_extended::texture_dimension_cubemap:
			key.key_kind = RSX_D3D11_TEXTURE_CUBE;
			break;
		case rsx::texture_dimension_extended::texture_dimension_3d:
			key.key_kind = RSX_D3D11_TEXTURE_3D;
			break;
		case rsx::texture_dimension_extended::texture_dimension_1d:
			key.key_kind = RSX_D3D11_TEXTURE_1D;
			break;
		default:
			usable = false;
			break;
		}

		typename Backend::texture_type* texture = nullptr;
		typename Backend::target_type* surface = nullptr;
		bool depth_as_colour = false;
		u32 surface_x = 0;
		u32 surface_y = 0;
		u8 drawn_alpha = RSX_D3D11_SWIZZLE_A;

		if (usable)
		{
			// What the game drew where the texture is, read where it
			// stands - unless the game has written there since. A buffer
			// it is drawing to now is read from a copy (d3d_read_targets)
			// (a vertex program is told nothing of how large the buffer
			// is beside the texture: for it the game's memory is read)
			if constexpr (std::is_same_v<Texture, rsx::fragment_texture>)
			{
				if (const auto drawn = d3d_drawn_at(backend, tex); drawn.target)
				{
					surface = drawn.target;
					surface_x = drawn.x;
					surface_y = drawn.y;
					depth_as_colour = drawn.depth_as_colour;
					surface->target_used = draw->targets.targets_clock;

					bool drawn_to = surface == draw->targets.targets_now_depth;
					u32 slot = 0;
					for (u32 k = 0; k < draw->targets.targets_now_colours_count; ++k)
					{
						if (surface == draw->targets.targets_now_colours[k])
						{
							drawn_to = true;
							slot = k;
						}
					}

					if (drawn_to)
					{
						auto* copy = surface == draw->targets.targets_now_depth
							? draw->target_depth_at(d3d_read_address)
							: draw->target_colour_at(d3d_read_address + slot);

						surface = copy && copy->target_writes == surface->target_writes ? copy : nullptr;
						usable = !!surface;
					}
					else
					{
						d3d_target_current(backend, surface);
					}
				}
			}
		}

		if (usable && !surface)
		{
			key.key_address = rsx::get_address(tex.offset(), tex.location());
			key.key_gcm_format = tex.format();
			key.key_pitch = tex.pitch();
			key.key_width = tex.width();
			key.key_height = key.key_kind == RSX_D3D11_TEXTURE_1D ? u16{1} : tex.height();
			key.key_depth = key.key_kind == RSX_D3D11_TEXTURE_3D ? tex.depth() : u16{1};
			key.key_levels = static_cast<u8>(tex.get_exact_mipmap_count());

			if (resolution_scaling_config.scale_percent != 100)
			{
				draw->textures_room();
			}

			texture = draw->texture_find(key);

			const bool as_made = texture &&
				(draw->watch_textures ? texture->texture_watched : texture->texture_checked == draw->frame);

			if (!as_made)
			{
				// What the game has there now. From here on a write to it
				// is told of, so it is read again only after one; where
				// that cannot be, it is looked at once a frame, by
				// reading it all.
				auto& layouts = draw->layouts;
				rsx::get_subresources_layout(layouts, tex);

				if (!texture)
				{
					texture = draw->texture_add(key, format);
				}

				// Rows in tiled memory: what the RSX reads there is not in
				// the order it lies in. They are put in it first (below,
				// once the memory is watched), in memory of ours
				rsx_tiled_region tiled{};
				u32 tiled_offset = 0;
				const bool is_tiled = layouts.size() == 1 && key.key_kind == RSX_D3D11_TEXTURE_2D && (tex.format() & CELL_GCM_TEXTURE_LN) &&
					d3d_tiled_region(key.key_address, static_cast<u32>(layouts.front().data.raw().second), tiled, tiled_offset) && tiled.tiled_pitch == key.key_pitch;

				if (texture && draw->watch_textures && !layouts.empty())
				{
					// Watched before it is read: a write that comes while
					// it is read is then told of as well
					u64 first = umax;
					u64 last = 0;
					for (const auto& layout : layouts)
					{
						const auto [ptr, size] = layout.data.raw();
						const u64 at = static_cast<u64>(static_cast<const u8*>(ptr) - vm::g_base_addr);
						first = std::min<u64>(first, at);
						last = std::max<u64>(last, at + size - 1);
					}

					if (is_tiled)
					{
						// A row of tiles has its 64 rows all over it
						const u32 tiles = tiled.tiled_pitch * 64;
						first = tiled.tiled_address + tiled_offset / tiles * tiles;
						last = tiled.tiled_address + std::min<u64>(utils::align<u64>(last + 1 - tiled.tiled_address, tiles), tiled.tiled_size) - 1;
					}

					if (first <= last && last <= 0xFFFFFFFFull)
					{
						d3d11_memory_watch(&texture->texture_first, &texture->texture_last, &texture->texture_watched,
							static_cast<u32>(first), static_cast<u32>(last));
						d3d_memory_wanted(backend, static_cast<u32>(first), static_cast<u32>(last));
					}
				}

				if (is_tiled)
				{
					auto& layout = layouts.front();
					const u32 size = static_cast<u32>(layout.data.raw().second);
					const u32 pitch = tiled.tiled_pitch;
					const u32 rows = (size + pitch - 1) / pitch;

					if (m_d3d_rows.size() < usz{pitch} * rows)
					{
						m_d3d_rows.resize(usz{pitch} * rows);
					}

					// (of the last row, what is the texture's; of what is
					// between the rows, nothing)
					const u32 row_size = size - pitch * (rows - 1);
					rsx_tiled_rows_read(&tiled, tiled_offset, m_d3d_rows.data(), pitch, row_size, rows);
					layout.data = { reinterpret_cast<const std::byte*>(m_d3d_rows.data()), size };
				}

				u64 tag = 1;
				for (const auto& layout : layouts)
				{
					const auto [ptr, size] = layout.data.raw();
					tag = xxh3_64(ptr, size, tag);
				}

				if (texture && (texture->texture_tag != tag || texture->texture_drawn))
				{
					rsx::texture_uploader_capabilities caps{};
					caps.supports_dxt = true;

					const bool is_swizzled = !(tex.format() & CELL_GCM_TEXTURE_LN);
					const u32 block_size = rsx::get_format_block_size_in_bytes(gcm_format);

					for (const auto& layout : layouts)
					{
						u32 row_pitch = (layout.border ? layout.width_in_block : layout.pitch_in_block) * block_size;
						if (!format.format_compressed)
						{
							row_pitch = std::max<u32>(row_pitch, u32{format.format_texel_size} * layout.width_in_texel);
						}

						const u32 rows = format.format_compressed ? layout.height_in_block : layout.height_in_texel;
						const bool fixed = format.format_fix != RSX_D3D11_TEXEL_FIX_NONE;

						if constexpr (requires { draw->texture_level_lent(texture, 0u, 0u, nullptr, 0u, 0u); })
						{
							u32 lent_pitch = 0;
							if (const auto* lent = fixed ? nullptr : rsx::get_unconverted_subresource(layout, gcm_format, is_swizzled, caps, &lent_pitch))
							{
								draw->texture_level_lent(texture, layout.level, layout.layer, lent, lent_pitch, rows);
								continue;
							}
						}

						// Where the renderer has the level decoded to, and
						// how far apart it wants the rows
						void* texels = draw->texture_level_begin(texture, layout.level, layout.layer, row_pitch, rows, layout.depth, fixed, &row_pitch);
						if (!texels)
						{
							continue;
						}

						const usz level_size = usz{row_pitch} * rows * layout.depth;

						auto allocator = [&](usz) -> std::tuple<void*, usz>
						{
							return { texels, level_size };
						};

						caps.alignment = row_pitch;
						auto io_buf = rsx::io_buffer(allocator);
						rsx::upload_texture_subresource(io_buf, layout, gcm_format, is_swizzled, caps);

						draw->texture_level_end(texture, layout.level, layout.layer, texels, row_pitch, rows, layout.depth, format.format_fix);
					}

					draw->texture_done(texture);
					texture->texture_tag = tag;
					texture->texture_drawn = 0;
				}

				if (texture)
				{
					texture->texture_checked = draw->frame;
				}
			}

			if (texture && !format.format_compressed)
			{
				texture = d3d_texture_drawn(backend, tex, texture, format, gcm_format, &drawn_alpha);
			}
		}

		if (texture || surface)
		{
			// (read as colour, the program takes the bytes the console has
			// of the depth from it: those of a float, or of 24 bits)
			sampled->format_class = !depth_as_colour ? rsx::classify_format(gcm_format) :
				surface->target_surface == static_cast<u8>(rsx::surface_depth_format2::z24s8_float) ? rsx::RSX_FORMAT_CLASS_DEPTH24_FLOAT_X8_PACK32 :
				rsx::RSX_FORMAT_CLASS_DEPTH24_UNORM_X8_PACK32;
			sampled->image_type = dimension;
			d3d_texture_format_ex(sampled, tex);

			auto& xform = sampled->texcoord_xform;
			const auto had_xform = xform;
			xform.scale[0] = xform.scale[1] = xform.scale[2] = 1.f;
			xform.bias[0] = xform.bias[1] = xform.bias[2] = 0.f;
			xform.clamp = false;

			if (surface)
			{
				// The texture is a part of the buffer, or all of it
				const f32 width = static_cast<f32>(surface->target_width * d3d_across(*surface));
				const f32 height = static_cast<f32>(surface->target_height * d3d_down(*surface));
				// a texel of the buffer's in the console's
				const f32 across = width / static_cast<f32>(surface->target_scaled_width);
				const f32 down = height / static_cast<f32>(surface->target_scaled_height);

				xform.scale[0] = tex.width() / width;
				xform.scale[1] = tex.height() / height;
				xform.bias[0] = surface_x / width;
				xform.bias[1] = surface_y / height;

				if (surface_x || surface_y || tex.width() < width || tex.height() < height)
				{
					// and nothing of what is beside it is read
					xform.clamp = true;
					xform.clamp_min[0] = (surface_x + across * 0.49999f) / width;
					xform.clamp_min[1] = (surface_y + down * 0.49999f) / height;
					xform.clamp_max[0] = (surface_x + tex.width() - across * 0.50001f) / width;
					xform.clamp_max[1] = (surface_y + tex.height() - down * 0.50001f) / height;
				}
			}

			if (std::memcmp(xform.scale, had_xform.scale, sizeof(xform.scale) * 2) || xform.clamp != had_xform.clamp ||
				(xform.clamp && std::memcmp(xform.clamp_min, had_xform.clamp_min, sizeof(xform.clamp_min) * 2)))
			{
				// The program is told of it with the rest
				m_graphics_state |= vertex ? rsx::pipeline_state::vertex_program_state_dirty : rsx::pipeline_state::fragment_program_state_dirty;
			}

			// The format's channel order with the game's remap of it
			std::array<u8, 4> base = { format.format_swizzle[0], format.format_swizzle[1], format.format_swizzle[2], format.format_swizzle[3] };
			if (surface && surface->target_format == DXGI_FORMAT_B8G8R8A8_UNORM)
			{
				// Whatever the console has of it, it is drawn in these
				// channels; alpha is the buffer's, or none in the one format
				// or the other
				const u8 alpha = d3d_surface_alpha(static_cast<rsx::surface_color_format>(surface->target_surface));
				base = { base[0] == RSX_D3D11_SWIZZLE_ONE ? base[0] : alpha, u8{RSX_D3D11_SWIZZLE_R}, u8{RSX_D3D11_SWIZZLE_G}, u8{RSX_D3D11_SWIZZLE_B} };
			}

			else if (drawn_alpha != RSX_D3D11_SWIZZLE_A && base[0] == RSX_D3D11_SWIZZLE_A)
			{
				base[0] = drawn_alpha;
			}

			const auto remapped = tex.decoded_remap().remap(base, u8{RSX_D3D11_SWIZZLE_ZERO}, u8{RSX_D3D11_SWIZZLE_ONE});
			swizzle_bits = rsx_d3d11_swizzle_bits(remapped.data());

			rsx_d3d11_sampler_key sampler;
			std::memset(&sampler, 0, sizeof(sampler));
			sampler.sampler_wrap_s = static_cast<u8>(tex.wrap_s());
			sampler.sampler_wrap_t = static_cast<u8>(tex.wrap_t());
			sampler.sampler_wrap_r = static_cast<u8>(tex.wrap_r());
			sampler.sampler_min = static_cast<u8>(tex.min_filter());
			sampler.sampler_mag = static_cast<u8>(tex.mag_filter());
			sampler.sampler_lod_bias = tex.bias();

			if (depth_as_colour)
			{
				// Between the bytes of two depths there is nothing
				sampler.sampler_min = 1;  // CELL_GCM_TEXTURE_NEAREST
				sampler.sampler_mag = 1;
			}

			if (texture && key.key_levels > 1)
			{
				if constexpr (requires { draw->mip_bias; })
				{
					// with what a temporal upscaler in the frontend asks for
					sampler.sampler_lod_bias += draw->mip_bias;
				}

				sampler.sampler_min_lod = tex.min_lod();
				sampler.sampler_max_lod = tex.max_lod();
			}

			const auto zfunc = d3d_texture_zfunc(tex);

			if (sampled->format_class != rsx::RSX_FORMAT_CLASS_COLOR && !depth_as_colour && !d3d_texture_alpha_kill(tex) &&
				zfunc > rsx::comparison_function::never && zfunc < rsx::comparison_function::always)
			{
				// A shadow lookup: the texel is what the reference is held
				// to, where the console's function has the reference held
				// to the texel - the function turned about
				switch (zfunc)
				{
				case rsx::comparison_function::less: sampler.sampler_compare = static_cast<u16>(rsx::comparison_function::greater); break;
				case rsx::comparison_function::less_or_equal: sampler.sampler_compare = static_cast<u16>(rsx::comparison_function::greater_or_equal); break;
				case rsx::comparison_function::greater: sampler.sampler_compare = static_cast<u16>(rsx::comparison_function::less); break;
				case rsx::comparison_function::greater_or_equal: sampler.sampler_compare = static_cast<u16>(rsx::comparison_function::less_or_equal); break;
				default: sampler.sampler_compare = static_cast<u16>(zfunc); break;
				}
			}

			switch (d3d_texture_aniso(tex))
			{
			case rsx::texture_max_anisotropy::x2: sampler.sampler_anisotropy = 2; break;
			case rsx::texture_max_anisotropy::x4: sampler.sampler_anisotropy = 4; break;
			case rsx::texture_max_anisotropy::x6: sampler.sampler_anisotropy = 6; break;
			case rsx::texture_max_anisotropy::x8: sampler.sampler_anisotropy = 8; break;
			case rsx::texture_max_anisotropy::x10: sampler.sampler_anisotropy = 10; break;
			case rsx::texture_max_anisotropy::x12: sampler.sampler_anisotropy = 12; break;
			case rsx::texture_max_anisotropy::x16: sampler.sampler_anisotropy = 16; break;
			default: sampler.sampler_anisotropy = 1; break;
			}

			{
				// The border is read through the swizzle like any texel:
				// each of the texture's channels is given the border's
				// value of an output channel that reads it
				const u32 raw = tex.border_color();
				const u8 argb[4] = { static_cast<u8>(raw >> 24), static_cast<u8>(raw >> 16), static_cast<u8>(raw >> 8), static_cast<u8>(raw) };
				u8 rgba[4] = { 0, 0, 0, 0 };
				for (u32 out = 0; out < 4; ++out)
				{
					if (remapped[out] < 4)
					{
						rgba[remapped[out]] = argb[out];
					}
				}

				sampler.sampler_border = u32{rgba[0]} | (u32{rgba[1]} << 8) | (u32{rgba[2]} << 16) | (u32{rgba[3]} << 24);
			}

			draw->sampled_set(sampled, texture, surface, sampler);
		}

		sampled->swizzle_bits = swizzle_bits;

		if (vertex)
		{
			if (had_class != sampled->format_class || had_type != sampled->image_type)
			{
				m_graphics_state |= rsx::pipeline_state::vertex_program_state_dirty;
			}

			return;
		}

		if (draw->swizzles[i] != swizzle_bits)
		{
			draw->swizzles[i] = swizzle_bits;
			m_graphics_state |= rsx::pipeline_state::fragment_texture_state_dirty;
		}

		if (had_class != sampled->format_class || had_type != sampled->image_type)
		{
			// The program is told of its textures from what is here
			m_graphics_state |= rsx::pipeline_state::fragment_program_state_dirty;
		}
	}
}

void D3D11GSRender::d3d11_bind_textures()
{
	auto* draw = m_d3d11.get();

	// A texture is in the register of its own number, and its sampler too
	for (u32 textures_ref = current_fp_metadata.referenced_textures_mask, i = 0; textures_ref; textures_ref >>= 1, ++i)
	{
		if (textures_ref & 1)
		{
			const auto* sampled = static_cast<const d3d11_sampled_texture*>(fs_sampler_state[i].get());
			draw->context->PSSetShaderResources(i, 1, &sampled->view);
			draw->context->PSSetSamplers(i, 1, &sampled->sampler);

			if (const u32 at = draw->fragment_program->binding_table.ftex_stencil_location[i]; at < D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT)
			{
				draw->context->PSSetShaderResources(at, 1, &sampled->stencil);
			}
		}
	}

	// and what a logic operation is made with, in ones no texture has
	for (u32 i = 0; i < 4; ++i)
	{
		const u32 at = draw->fragment_program->binding_table.frag_src_location[i];
		if (draw->logic_from[i] && at < 16)
		{
			draw->context->PSSetShaderResources(at, 1, &draw->logic_from[i]->target_resource_view);
		}
	}

	// The vertex program's, each in the register the program has it at
	for (u32 textures_ref = current_vp_metadata.referenced_textures_mask, i = 0; textures_ref; textures_ref >>= 1, ++i)
	{
		if ((textures_ref & 1) && i < vs_sampler_state.size())
		{
			const u32 at = draw->vertex_program->binding_table.vtex_location[i];
			if (at < D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT)
			{
				const auto* sampled = static_cast<const d3d11_sampled_texture*>(vs_sampler_state[i].get());
				draw->context->VSSetShaderResources(at, 1, &sampled->view);
				draw->context->VSSetSamplers(at, 1, &sampled->sampler);
			}
		}
	}
}

template <typename Backend>
void D3DGSRender::d3d_load_kept(Backend& draw)
{
	if (!m_overlay_manager)
	{
		draw.kept_programs->load(nullptr);
		return;
	}

	rsx::shader_loading_dialog_native dialog(this);
	draw.kept_programs->load(&dialog);
}

template <typename Backend>
bool D3DGSRender::d3d_load_programs(Backend& backend)
{
	auto* draw = &backend;

	bool looked_up = true;

	if (m_graphics_state & rsx::pipeline_state::invalidate_pipeline_bits)
	{
		get_current_fragment_program(fs_sampler_state);
		ensure(current_fragment_program.valid);

		get_current_vertex_program(vs_sampler_state);

		m_graphics_state.clear(rsx::pipeline_state::invalidate_pipeline_bits);
	}
	else if (m_program_cache_hint.has_vertex_program() && m_program_cache_hint.has_fragment_program())
	{
		// (the hint is what says that neither program is another: that the
		// game wrote or chose one is told before, and forgotten by here)
		looked_up = false;
	}

	constexpr u32 wide_bits = RSX_SHADER_CONTROL_WIDE_POINTS | RSX_SHADER_CONTROL_WIDE_LINES;

	if ((current_vertex_program.ctrl & wide_bits) != draw->wide_mode)
	{
		// The vertex program that makes quads of wide points or lines is
		// another program than the one that does not
		current_vertex_program.ctrl = (current_vertex_program.ctrl & ~wide_bits) | draw->wide_mode;
		m_program_cache_hint.invalidate_vertex_program(current_vertex_program);
		looked_up = true;
	}

	const u32 logic = d3d_logic_operation();
	const u32 logic_bit = d3d_logic_in_program(logic) ? u32{RSX_SHADER_CONTROL_LOGIC_OP} : 0u;

	if ((current_fragment_program.ctrl & RSX_SHADER_CONTROL_LOGIC_OP) != logic_bit)
	{
		// As is the fragment program that makes a logic operation
		current_fragment_program.ctrl = (current_fragment_program.ctrl & ~u32{RSX_SHADER_CONTROL_LOGIC_OP}) | logic_bit;
		m_program_cache_hint.invalidate_fragment_program(current_fragment_program);
		looked_up = true;
	}

	if (logic_bit && (looked_up || draw->logic_now != logic))
	{
		// Which one, it is told
		draw->logic_now = logic;
		m_graphics_state |= rsx::pipeline_state::fragment_state_dirty;
	}

	if constexpr (requires { draw->motion_wanted; })
	{
		// The programs that also say where a vertex was the frame before,
		// for a temporal upscaler, are other programs than the ones that
		// do not
		const u32 motion_bit = draw->motion_wanted ? u32{RSX_SHADER_CONTROL_UPSCALER_MOTION} : 0u;

		if ((current_vertex_program.ctrl & RSX_SHADER_CONTROL_UPSCALER_MOTION) != motion_bit)
		{
			current_vertex_program.ctrl = (current_vertex_program.ctrl & ~u32{RSX_SHADER_CONTROL_UPSCALER_MOTION}) | motion_bit;
			m_program_cache_hint.invalidate_vertex_program(current_vertex_program);
			looked_up = true;
		}

		if ((current_fragment_program.ctrl & RSX_SHADER_CONTROL_UPSCALER_MOTION) != motion_bit)
		{
			current_fragment_program.ctrl = (current_fragment_program.ctrl & ~u32{RSX_SHADER_CONTROL_UPSCALER_MOTION}) | motion_bit;
			m_program_cache_hint.invalidate_fragment_program(current_fragment_program);
			looked_up = true;
		}
	}

	if (!looked_up && draw->vertex_program && draw->fragment_program)
	{
		return draw->vertex_program->usable() && draw->fragment_program->usable();
	}

	const auto* vertex_program = &draw->programs.vertex_program(&m_program_cache_hint, current_vertex_program);

	if constexpr (requires { draw->motion_wanted; })
	{
		draw->motion_now = draw->motion_wanted;

		if (draw->motion_wanted && !vertex_program->usable())
		{
			// Whether it can be run for the frame before is not known
			// until it is made. The other program meanwhile, and both are
			// looked at again with the next draw
			draw->programs.fragment_program(&m_program_cache_hint, current_fragment_program);
			draw->vertex_program = nullptr;
			return false;
		}

		if (draw->motion_wanted && vertex_program->binding_table.upscaler_before_location == umax)
		{
			// A vertex program that cannot be run for the frame before:
			// the draw is made as it always was
			current_vertex_program.ctrl &= ~u32{RSX_SHADER_CONTROL_UPSCALER_MOTION};
			current_fragment_program.ctrl &= ~u32{RSX_SHADER_CONTROL_UPSCALER_MOTION};
			m_program_cache_hint.invalidate_vertex_program(current_vertex_program);
			m_program_cache_hint.invalidate_fragment_program(current_fragment_program);
			vertex_program = &draw->programs.vertex_program(&m_program_cache_hint, current_vertex_program);
			draw->motion_now = false;
		}
	}

	const auto* fragment_program = &draw->programs.fragment_program(&m_program_cache_hint, current_fragment_program);

	if constexpr (requires { draw->programs.made_new; })
	{
		if (draw->programs.made_new)
		{
			// (Direct3D 12 keeps them with each pipeline)
			draw->programs.made_new = false;
			draw->kept_programs->store({}, current_vertex_program, current_fragment_program);
		}
	}

	if (vertex_program != draw->vertex_program)
	{
		// Another program reads other constants of the same registers
		draw->vertex_program = vertex_program;
		m_graphics_state |= rsx::pipeline_state::transform_constants_dirty;
	}

	if (fragment_program != draw->fragment_program)
	{
		draw->fragment_program = fragment_program;
		m_graphics_state |= rsx::pipeline_state::fragment_constants_dirty;
	}

	return vertex_program->usable() && fragment_program->usable();
}

template <typename Backend>
void D3DGSRender::d3d_load_program_env(Backend& backend)
{
	auto* draw = &backend;
	const auto& vertex_program = *draw->vertex_program;
	const auto& fragment_program = *draw->fragment_program;

	// (an instanced draw's are where d3d_load_instances put them)
	const bool instanced = rsx::method_registers.current_draw_clause.is_trivial_instanced_draw;
	const u32 vertex_constants_size = instanced ? 0u : vertex_program.has_indexed_constants ? 8192u : ::size32(vertex_program.constant_ids) * 16u;
	const u32 fragment_constants_size = current_fp_metadata.program_constants_buffer_length;

	// For a temporal upscaler: what the vertex program runs with - the
	// scale and offset, then its constants - is kept for the frame after,
	// and what the same draw of the frame before ran with is given to the
	// program beside it
	const u8* motion_block = nullptr;
	const u8* motion_before = nullptr;
	u64 motion_before_tag = 0;

	if constexpr (requires { draw->motion_now; })
	{
		if (draw->motion_now)
		{
			u8 scale_offset[64];
			m_draw_processor.fill_scale_offset_data(scale_offset, true);

			// Gathered where the history keeps it
			bool gather = false;
			u8* block = rsx_draw_history_block(&draw->history, scale_offset, 64, vertex_constants_size, draw->vertex_program,
				!!(m_graphics_state & rsx::pipeline_state::transform_constants_dirty), &gather, &draw->motion_tag);

			if (gather)
			{
				const auto constant_ids = (vertex_constants_size == 8192)
					? std::span<const u16>{}
					: std::span<const u16>(vertex_program.constant_ids);
				m_draw_processor.fill_vertex_program_constants_data(block + 64, constant_ids);
			}

			// The same draw of the frame before: the one of these programs
			// and this many vertices that came as many such draws into
			// its frame
			const auto& clause = rsx::method_registers.current_draw_clause;
			const u64 signature =
				(reinterpret_cast<uptr>(draw->vertex_program) * 0x9E3779B97F4A7C15ull) ^
				(reinterpret_cast<uptr>(draw->fragment_program) * 0xC2B2AE3D27D4EB4Full) ^
				(u64{clause.first_range_count()} << 8) ^ static_cast<u64>(clause.primitive);

			u32 before_size = 0;
			motion_block = block;
			motion_before = static_cast<const u8*>(rsx_draw_history_draw(&draw->history, signature,
				block, 64 + vertex_constants_size, draw->motion_tag, &before_size));

			if (!motion_before || before_size != 64 + vertex_constants_size)
			{
				// A draw the frame before did not have: nothing of it moved
				motion_before = block;
				motion_before_tag = draw->motion_tag;
			}
		}
		else if (m_graphics_state & rsx::pipeline_state::transform_constants_dirty)
		{
			rsx_draw_history_body_gone(&draw->history);
		}
	}

	// A block is written when what it holds changed, and again when it is
	// no longer where it was written; all of them again when writing one
	// took the others' place away
	do
	{
		draw->env_begin();

		if constexpr (requires { draw->motion_before; })
		{
			if (motion_before &&
				(draw->motion_before != motion_before || draw->motion_before_tag != motion_before_tag ||
				 draw->env_gone(d3d_env::vertex_before)))
			{
				const u32 size = 64 + vertex_constants_size;
				if (auto buf = draw->env_alloc(d3d_env::vertex_before, size))
				{
					std::memcpy(buf, motion_before, size);
					draw->motion_before = motion_before;
					draw->motion_before_tag = motion_before_tag;
				}
			}
		}

		if ((m_graphics_state & rsx::pipeline_state::vertex_state_dirty) || draw->env_gone(d3d_env::vertex_env))
		{
			if (auto buf = static_cast<char*>(draw->env_alloc(d3d_env::vertex_env, d3d_vertex_env_size)))
			{
				// Direct3D's clip space has y up where Vulkan's has it down:
				// turned over here, the picture stands in the target as it
				// does in Vulkan's, and a triangle winds the same way
				m_draw_processor.fill_scale_offset_data(buf, true);
				m_draw_processor.fill_user_clip_data(buf + 64);
				*(reinterpret_cast<u32*>(buf + 68)) = rsx::method_registers.transform_branch_bits();
				*(reinterpret_cast<f32*>(buf + 72)) = rsx::method_registers.point_size();
				*(reinterpret_cast<f32*>(buf + 76)) = rsx::method_registers.clip_min();
				*(reinterpret_cast<f32*>(buf + 80)) = rsx::method_registers.clip_max();
			}
		}

		if (vertex_constants_size &&
			((m_graphics_state & rsx::pipeline_state::transform_constants_dirty) ||
			 draw->vertex_constants_size != vertex_constants_size ||
			 draw->env_gone(d3d_env::vertex_constants)))
		{
			if (auto buf = draw->env_alloc(d3d_env::vertex_constants, vertex_constants_size))
			{
				if (motion_block)
				{
					// gathered above
					std::memcpy(buf, motion_block + 64, vertex_constants_size);
				}
				else
				{
					const auto constant_ids = (vertex_constants_size == 8192)
						? std::span<const u16>{}
						: std::span<const u16>(vertex_program.constant_ids);
					m_draw_processor.fill_vertex_program_constants_data(buf, constant_ids);
				}

				draw->vertex_constants_size = vertex_constants_size;
			}
		}

		if (fragment_constants_size &&
			((m_graphics_state & rsx::pipeline_state::fragment_constants_dirty) ||
			 draw->fragment_constants_size != fragment_constants_size ||
			 draw->env_gone(d3d_env::fragment_constants)))
		{
			if (auto buf = draw->env_alloc(d3d_env::fragment_constants, fragment_constants_size))
			{
				draw->programs.fill_fragment_constants_buffer({ reinterpret_cast<float*>(buf), fragment_constants_size },
					fragment_program, current_fragment_program, true);

				rsx_fp_patch_refresh(current_fragment_program.get_data(), current_fragment_program.ucode_length, &fragment_program.patch_actions);
				if (fragment_program.patch_actions.count)
				{
					rsx_fp_patch_apply(&fragment_program.patch_actions, current_fragment_program.get_data(), fragment_program.constant_offsets.data(),
						fragment_program.constant_offsets.size(), reinterpret_cast<float*>(buf), resolution_scaling_config.scale_percent);
				}

				draw->fragment_constants_size = fragment_constants_size;
			}
		}

		if ((m_graphics_state & rsx::pipeline_state::fragment_state_dirty) || draw->env_gone(d3d_env::fragment_env))
		{
			if (auto buf = draw->env_alloc(d3d_env::fragment_env, d3d_fragment_env_size))
			{
				m_draw_processor.fill_fragment_state_buffer(buf, current_fragment_program);
			}
		}

		if ((m_graphics_state & rsx::pipeline_state::fragment_texture_state_dirty) || draw->env_gone(d3d_env::texture_params))
		{
			if (auto buf = draw->env_alloc(d3d_env::texture_params, d3d_texture_params_size))
			{
				// The order each texture's channels are read in, above the
				// remap word's own bits: put there before the block is
				// written, whose memory is never read - it can be the
				// GPU's own, over the bus
				for (u32 i = 0; i < 16; ++i)
				{
					if (current_fp_metadata.referenced_textures_mask & (1u << i))
					{
						u32& remap = current_fragment_program.texture_params[i].remap;
						remap = (remap & 0x000FFFFFu) | draw->swizzles[i];
					}
				}

				current_fragment_program.texture_params.write_to(buf, current_fp_metadata.referenced_textures_mask);
			}
		}
	}
	while (draw->env_again());

	if (rsx::method_registers.polygon_stipple_enabled() &&
		((m_graphics_state & rsx::pipeline_state::polygon_stipple_pattern_dirty) || draw->stipple_gone()))
	{
		if (auto buf = draw->stipple_alloc())
		{
			std::memcpy(buf, rsx::method_registers.polygon_stipple_pattern(), 128);
			m_graphics_state.clear(rsx::pipeline_state::polygon_stipple_pattern_dirty);
		}
	}

	draw->env_bind(vertex_constants_size, fragment_constants_size);

	m_graphics_state.clear(
		rsx::pipeline_state::fragment_state_dirty |
		rsx::pipeline_state::vertex_state_dirty |
		rsx::pipeline_state::fragment_constants_dirty |
		rsx::pipeline_state::fragment_texture_state_dirty);

	if (!instanced)
	{
		// An instanced draw leaves what is on the constants' own heap as
		// it was
		m_graphics_state.clear(rsx::pipeline_state::transform_constants_dirty);
	}
}

void D3DGSRender::d3d_sync_scale(u32 width, u32 height)
{
	// The core option can change while a game runs: from the next draw on
	// the buffers are of the new scale, and take over what those of the one
	// before have (d3d_target_current). While the frontend's temporal
	// upscaler takes the frames, it says how large they are: width and
	// height, the picture's own, are given for that.
	const rsx::surface_scaling_config_t wanted
	{
		.scale_percent = static_cast<u16>(lr_upscaler_scale(width, height, g_cfg.video.resolution_scale_percent)),
		.min_scalable_dimension = static_cast<u16>(g_cfg.video.min_scalable_dimension),
	};

	if (!(wanted == resolution_scaling_config))
	{
		resolution_scaling_config = wanted;
		m_graphics_state |= rsx::pipeline_state::vertex_state_dirty | rsx::pipeline_state::fragment_state_dirty | rsx::pipeline_state::fragment_constants_dirty;
	}
}

u32 D3DGSRender::d3d_wide_mode() const
{
	// Direct3D draws a point as one pixel and a line one pixel wide: any
	// other are drawn as quads, by a vertex program made for that - which
	// is every one at a raised resolution
	switch (rsx::method_registers.current_draw_clause.primitive)
	{
	case rsx::primitive_type::points:
		if (rsx::method_registers.point_sprite_enabled() || rsx::method_registers.point_size() * resolution_scaling_config.scale_factor() != 1.f ||
			(rsx::method_registers.vertex_attrib_output_mask() & CELL_GCM_ATTRIB_OUTPUT_MASK_POINTSIZE))
		{
			return RSX_SHADER_CONTROL_WIDE_POINTS;
		}
		break;
	case rsx::primitive_type::lines:
	case rsx::primitive_type::line_loop:
	case rsx::primitive_type::line_strip:
		if (rsx::method_registers.line_width() * resolution_scaling_config.scale_factor() > 1.f)
		{
			return RSX_SHADER_CONTROL_WIDE_LINES;
		}
		break;
	default:
		break;
	}

	return 0;
}

void D3DGSRender::d3d_state_keys(u32 wide_mode, u32 colours, rsx_d3d11_blend_key& blend, rsx_d3d11_depth_key& depth,
	rsx_d3d11_raster_key& raster, u32& stencil_ref, f32* blend_factor) const
{
	const auto& regs = rsx::method_registers;

	// Blending and the channels written
	std::memset(&blend, 0, sizeof(blend));
	blend.blend_targets = static_cast<u8>(std::min<u32>(colours, 4));

	const auto host_write_mask = rsx::get_write_output_mask(regs.surface_color());

	for (u32 index = 0; index < blend.blend_targets; ++index)
	{
		bool color_mask_b = regs.color_mask_b(index);
		bool color_mask_g = regs.color_mask_g(index);
		bool color_mask_r = regs.color_mask_r(index);
		bool color_mask_a = regs.color_mask_a(index);

		switch (regs.surface_color())
		{
		case rsx::surface_color_format::b8:
			rsx::get_b8_colormask(color_mask_r, color_mask_g, color_mask_b, color_mask_a);
			break;
		case rsx::surface_color_format::g8b8:
			rsx::get_g8b8_r8g8_colormask(color_mask_r, color_mask_g, color_mask_b, color_mask_a);
			break;
		default:
			break;
		}

		blend.blend_write[index] = static_cast<u8>(
			((color_mask_r && host_write_mask[0]) ? 1 : 0) |
			((color_mask_g && host_write_mask[1]) ? 2 : 0) |
			((color_mask_b && host_write_mask[2]) ? 4 : 0) |
			((color_mask_a && host_write_mask[3]) ? 8 : 0));
	}

	// A logic operation takes the place of blending. The fragment program
	// makes it (d3d_logic_targets), but for the ones that need no look at
	// what is there: none of the colour, and nothing.
	if (const u32 logic = d3d_logic_operation(); logic == 5)
	{
		std::memset(blend.blend_write, 0, sizeof(blend.blend_write));
	}
	else if (logic == 0)
	{
		blend.blend_enabled = static_cast<u8>((1u << blend.blend_targets) - 1u);
		blend.blend_equation_rgb = blend.blend_equation_a = CELL_GCM_FUNC_ADD;
		blend.blend_sfactor_rgb = blend.blend_sfactor_a = CELL_GCM_ZERO;
		blend.blend_dfactor_rgb = blend.blend_dfactor_a = CELL_GCM_ZERO;
	}

	// Each colour buffer blends or does not, all that do in the one way.
	if (const u32 blending = regs.blend_enabled_mask() & ((1u << blend.blend_targets) - 1u); !regs.logic_op_enabled() && blending)
	{
		blend.blend_enabled = static_cast<u8>(blending);
		blend.blend_sfactor_rgb = static_cast<u16>(regs.blend_func_sfactor_rgb());
		blend.blend_sfactor_a = static_cast<u16>(regs.blend_func_sfactor_a());
		blend.blend_dfactor_rgb = static_cast<u16>(regs.blend_func_dfactor_rgb());
		blend.blend_dfactor_a = static_cast<u16>(regs.blend_func_dfactor_a());
		blend.blend_equation_rgb = static_cast<u16>(regs.blend_equation_rgb());
		blend.blend_equation_a = static_cast<u16>(regs.blend_equation_a());
	}

	const auto blend_colors = rsx::get_constant_blend_colors();
	rsx_d3d11_state_blend_constant(&blend, blend_colors.data(), blend_factor);

	// Depth and stencil
	std::memset(&depth, 0, sizeof(depth));

	if (regs.depth_test_enabled())
	{
		// Depth write is meaningless without the test, as on the console
		depth.depth_test = 1;
		depth.depth_write = regs.depth_write_enabled() ? 1 : 0;
		depth.depth_func = static_cast<u16>(regs.depth_func());
	}

	stencil_ref = 0;
	if (regs.stencil_test_enabled())
	{
		depth.depth_stencil_test = 1;
		depth.depth_stencil_read = static_cast<u8>(regs.stencil_func_mask());
		depth.depth_stencil_write = static_cast<u8>(regs.stencil_mask());
		depth.depth_front.stencil_func = static_cast<u16>(regs.stencil_func());
		depth.depth_front.stencil_fail = static_cast<u16>(regs.stencil_op_fail());
		depth.depth_front.stencil_zfail = static_cast<u16>(regs.stencil_op_zfail());
		depth.depth_front.stencil_zpass = static_cast<u16>(regs.stencil_op_zpass());
		depth.depth_back = depth.depth_front;

		if (regs.two_sided_stencil_test_enabled())
		{
			depth.depth_back.stencil_func = static_cast<u16>(regs.back_stencil_func());
			depth.depth_back.stencil_fail = static_cast<u16>(regs.back_stencil_op_fail());
			depth.depth_back.stencil_zfail = static_cast<u16>(regs.back_stencil_op_zfail());
			depth.depth_back.stencil_zpass = static_cast<u16>(regs.back_stencil_op_zpass());
		}

		stencil_ref = regs.stencil_func_ref();
	}

	// The rasterizer
	std::memset(&raster, 0, sizeof(raster));
	raster.raster_front_ccw = regs.front_face_mode() == rsx::front_face::ccw ? 1 : 0;
	raster.raster_cull = regs.cull_face_enabled() ? static_cast<u16>(regs.cull_face_mode()) : u16{0};

	if (wide_mode)
	{
		// The quads of wide points and lines wind counter-clockwise, and
		// are no more culled than the points and lines they stand for
		raster.raster_front_ccw = 1;
		raster.raster_cull = 0;
	}
	raster.raster_depth_clip = (regs.depth_clamp_enabled() || !regs.depth_clip_enabled()) ? 0 : 1;

	if (regs.poly_offset_fill_enabled())
	{
		// Whole steps of the depth buffer, where the console's is a number
		// with a fraction: the next one away from none, as a part of a step
		// cut off is no offset at all
		const f32 bias = regs.poly_offset_bias();
		raster.raster_depth_bias = static_cast<s32>(std::clamp(bias < 0.f ? std::floor(bias) : std::ceil(bias), -16777216.f, 16777216.f));
		raster.raster_slope_bias = regs.poly_offset_scale();
	}
}

void D3D11GSRender::d3d11_set_state()
{
	auto* draw = m_d3d11.get();
	auto* context = draw->context;
	const auto& regs = rsx::method_registers;

	// What is drawn to, and the part of it that is
	rsx_d3d11_targets_bind(&draw->targets, context);

	D3D11_RECT scissor;
	scissor.left = regs.scissor_origin_x();
	scissor.top = regs.scissor_origin_y();
	scissor.right = std::min<LONG>(scissor.left + regs.scissor_width(), draw->targets.targets_now_width);
	scissor.bottom = std::min<LONG>(scissor.top + regs.scissor_height(), draw->targets.targets_now_height);
	d3d_rect_scaled(scissor, draw->targets.targets_now_scale);
	context->RSSetScissorRects(1, &scissor);

	rsx_d3d11_blend_key blend;
	rsx_d3d11_depth_key depth;
	rsx_d3d11_raster_key raster;
	u32 stencil_ref = 0;
	f32 blend_factor[4];
	d3d_state_keys(draw->wide_mode, std::max<u32>(draw->targets.targets_now_colours_count, 1), blend, depth, raster, stencil_ref, blend_factor);

	context->OMSetBlendState(rsx_d3d11_state_blend(&draw->states, &blend), blend_factor, 0xFFFFFFFFu);
	context->OMSetDepthStencilState(rsx_d3d11_state_depth(&draw->states, &depth), stencil_ref);
	context->RSSetState(rsx_d3d11_state_raster(&draw->states, &raster));
}

// A draw whose ranges are the same vertices with other constants can be one
// draw of as many instances: whether it is, before its programs are asked
// for, as the vertex program for that is another. can: nothing else about
// the draw stands against it.
template <typename Backend>
void D3DGSRender::d3d_choose_instances(Backend& backend, bool can)
{
	auto& draw_call = rsx::method_registers.current_draw_clause;

	if (draw_call.is_trivial_instanced_draw)
	{
		// As many as have room for certain, each with every constant there
		// is changed: a draw of more is drawn range by range
		const u64 passes = draw_call.pass_count();
		draw_call.is_trivial_instanced_draw = can && !backend.wide_mode &&
			passes * 512 * 4 <= backend.instance_lookup.heap_size &&
			(passes + 1) * 544 * 16 <= backend.instance_constants.heap_size;
	}

	if (draw_call.is_trivial_instanced_draw != is_current_vertex_program_instanced())
	{
		m_graphics_state |= rsx::pipeline_state::xform_instancing_state_dirty;
	}
}

// The constants of such a draw's instances, and for each instance where
// each of its constants is among them. False when there is no room: the
// draw is then not made.
template <typename Backend>
bool D3DGSRender::d3d_load_instances(Backend& backend)
{
	auto* draw = &backend;
	auto& draw_call = rsx::method_registers.current_draw_clause;

	draw->instance_lookup_offset = 0;
	draw->instance_constants_offset = 0;

	if (draw->vertex_program->binding_table.instanced_cbuf_location == umax)
	{
		// The program reads no constant: they are but set, for the draws after
		draw_call.begin();
		while (draw_call.next())
		{
			draw_call.execute_pipeline_dependencies(m_ctx);
		}

		return true;
	}

	bool there = true;
	const auto place = [&](void* at, usz size) -> std::pair<void*, usz>
	{
		if (!at)
		{
			// Written all the same: the console's registers are brought to
			// where the draw leaves them on the way
			there = false;
			draw->wide_stream.resize(std::max<usz>(draw->wide_stream.size(), size / 4u + 1u));
			at = draw->wide_stream.data();
		}

		return { at, size };
	};

	auto lookup_alloc = [&](usz size) { return place(draw->instance_lookup_alloc(static_cast<u32>(size)), size); };
	auto constants_alloc = [&](usz size) { return place(draw->instance_constants_alloc(static_cast<u32>(size)), size); };

	rsx::io_buffer lookup(lookup_alloc);
	rsx::io_buffer constants(constants_alloc);
	m_draw_processor.fill_constants_instancing_buffer(lookup, constants, draw->vertex_program);

	// The registers are the last instance's now, which no other draw's
	// constants were gathered from
	m_graphics_state |= rsx::pipeline_state::transform_constants_dirty;
	return there;
}

template <typename Backend>
void D3DGSRender::d3d_emit_geometry(Backend& backend, u32 sub_index)
{
	auto* draw = &backend;
	auto& draw_call = rsx::method_registers.current_draw_clause;
	auto& layout = draw->vertex_layout;

	const rsx::flags32_t vertex_state_mask = rsx::vertex_base_changed | rsx::vertex_arrays_changed;
	const rsx::flags32_t state_flags = (sub_index == 0) ? rsx::vertex_arrays_changed : draw_call.execute_pipeline_dependencies(m_ctx);

	if (state_flags & rsx::vertex_arrays_changed)
	{
		// (one the game switched off keeps no place from a draw before)
		layout.attribute_placement.fill(rsx::attribute_buffer_placement::none);
		m_draw_processor.analyse_inputs_interleaved(layout, current_vp_metadata);
	}
	else if (state_flags & rsx::vertex_base_changed)
	{
		for (auto& info : layout.interleaved_blocks)
		{
			info->vertex_range.second = 0;
			const auto vertex_base_offset = rsx::method_registers.vertex_data_base_offset();
			info->real_offset_address = rsx::get_address(rsx::get_vertex_offset_from_base(vertex_base_offset, info->base_offset), info->memory_location);
		}
	}
	else
	{
		for (auto& info : layout.interleaved_blocks)
		{
			info->vertex_range.second = 0;
		}
	}

	if ((state_flags & vertex_state_mask) && !layout.validate())
	{
		// No vertex inputs: what else the draw's ranges bring is done, and
		// nothing is drawn
		do
		{
			draw_call.execute_pipeline_dependencies(m_ctx);
		}
		while (draw_call.next());

		draw_call.end();
		return;
	}

	if (sub_index && (m_graphics_state & (rsx::pipeline_state::transform_constants_dirty | rsx::pipeline_state::vertex_state_dirty)))
	{
		// What came between the ranges changed what the programs read
		d3d_load_program_env(backend);
	}

	// The indices: the game's, or those that make triangles or a closed
	// line of a primitive Direct3D has none of
	const auto primitive = draw_call.primitive;
	const bool emulated = !is_primitive_native(primitive);

	bool indexed = false;
	bool index_rebase = false;
	bool index_short = false;
	u32 index_offset = 0;
	u32 index_count = 0;
	u32 min_index = 0;
	u32 max_index = 0;
	u32 vertex_index_offset = 0;

	// A wide draw's indices are not drawn with: they are read here, for
	// the list of vertices its quads stand for
	const u32 wide = draw->wide_mode;
	const void* wide_indices = nullptr;

	const auto indices_alloc = [&](u32 bytes) -> void*
	{
		if (!wide)
		{
			return draw->indices_alloc(bytes, &index_offset);
		}

		if (draw->wide_stream.size() * 4u < bytes)
		{
			draw->wide_stream.resize((bytes + 3u) / 4u);
		}

		wide_indices = draw->wide_stream.data();
		return draw->wide_stream.data();
	};

	const auto emulate_indices = [&](u32 vertex_count)
	{
		index_count = get_index_count(primitive, vertex_count);
		if (void* buf = indices_alloc(index_count * 4u))
		{
			g_fxo->get<rsx::dma_manager>().emulate_as_indexed(buf, primitive, vertex_count);
			indexed = true;
		}
		else
		{
			index_count = 0;
		}
	};

	const auto& command = m_draw_processor.get_draw_command(rsx::method_registers);

	if (std::holds_alternative<rsx::draw_array_command>(command))
	{
		const u32 vertex_count = draw_call.get_elements_count();
		min_index = draw_call.min_index();
		max_index = (min_index + vertex_count) - 1;
		index_count = vertex_count;

		if (emulated)
		{
			emulate_indices(vertex_count);
		}
		else if (!draw_call.is_single_draw() && !wide)
		{
			// Several ranges of one run of vertices: drawn through indices
			// that count them, so that each range's first vertex is the
			// number the vertex program is given whatever Direct3D counts
			// a range without indices from
			if (auto buf = static_cast<u32*>(draw->indices_alloc(vertex_count * 4u, &index_offset)))
			{
				for (u32 i = 0; i < vertex_count; ++i)
				{
					buf[i] = i;
				}

				indexed = true;
			}
			else
			{
				index_count = 0;
			}
		}
	}
	else if (const auto* indexed_command = std::get_if<rsx::draw_indexed_array_command>(&command))
	{
		const rsx::index_array_type index_type = draw_call.is_immediate_draw
			? rsx::index_array_type::u32
			: rsx::method_registers.index_type();

		const u32 type_size = get_index_type_size(index_type);
		index_count = draw_call.get_elements_count();
		if (emulated)
		{
			index_count = get_index_room(primitive, index_count, rsx::method_registers.restart_index_enabled());
		}

		const u32 upload_size = index_count * type_size;
		if (auto buf = static_cast<std::byte*>(indices_alloc(upload_size)))
		{
			// The restart index is written as all ones, which is the one
			// Direct3D restarts a strip at
			std::tie(min_index, max_index, index_count) = write_index_array_data_to_buffer(
				std::span<std::byte>(buf, upload_size),
				indexed_command->raw_index_buffer, index_type, primitive,
				rsx::method_registers.restart_index_enabled(),
				rsx::method_registers.restart_index(),
				emulated);

			if (min_index > max_index ||
				(min_index == max_index && primitive != rsx::primitive_type::points))
			{
				// Nothing to draw
				index_count = 0;
			}

			indexed = true;
			index_rebase = true;
			index_short = index_type == rsx::index_array_type::u16;
			vertex_index_offset = rsx::method_registers.vertex_data_base_index();
		}
		else
		{
			index_count = 0;
		}
	}
	else
	{
		const auto stream_length = draw_call.inline_vertex_array.size();
		const u32 vertex_count = u32(stream_length * sizeof(u32)) / layout.interleaved_blocks[0]->attribute_stride;
		min_index = 0;
		max_index = vertex_count - 1;
		index_count = vertex_count;

		if (emulated)
		{
			emulate_indices(vertex_count);
		}
	}

	if (!index_count)
	{
		return;
	}

	// A wide draw's list: for each point its vertex, for each line its two
	// - into the heap, after the vertex data has its place there
	u32 wide_primitives = 0;
	u32 wide_list_offset = 0;

	const auto write_wide_list = [&]() -> bool
	{
		const bool is_points = primitive == rsx::primitive_type::points;
		const bool is_strip = primitive == rsx::primitive_type::line_strip || primitive == rsx::primitive_type::line_loop;
		const bool is_short = wide_indices && index_short;
		const u32 list_most = is_points ? index_count : index_count * 2u;

		// Written where the vertex program reads it: room for the most it
		// can be, as how many the restart index leaves is known after
		u32* list = static_cast<u32*>(draw->attributes_alloc(list_most * 4u, &wide_list_offset));
		u32 list_count = 0;

		if (!list)
		{
			return false;
		}

		// The index at a place of the draw, the restart index as all ones
		const auto index_at = [&](u32 at) -> u32
		{
			if (!wide_indices)
			{
				return at;
			}

			if (is_short)
			{
				const u16 index = static_cast<const u16*>(wide_indices)[at];
				return index == 0xFFFFu ? 0xFFFFFFFFu : index;
			}

			return static_cast<const u32*>(wide_indices)[at];
		};

		const auto add_range = [&](u32 first, u32 count)
		{
			if (is_points)
			{
				for (u32 i = 0; i < count; ++i)
				{
					if (const u32 index = index_at(first + i); index != 0xFFFFFFFFu)
					{
						list[list_count++] = index;
					}
				}

				return;
			}

			for (u32 i = 0; i + 1 < count; i += is_strip ? 1u : 2u)
			{
				const u32 from = index_at(first + i);
				const u32 to = index_at(first + i + 1);

				if (from != 0xFFFFFFFFu && to != 0xFFFFFFFFu)
				{
					list[list_count++] = from;
					list[list_count++] = to;
				}
			}
		};

		if (draw_call.is_single_draw())
		{
			add_range(0, index_count);
		}
		else
		{
			u32 first = 0;
			for (const auto& range : draw_call.get_subranges())
			{
				const u32 count = get_index_count(primitive, range.count);
				add_range(first, std::min(count, index_count - std::min(first, index_count)));
				first += count;
			}
		}

		wide_primitives = list_count / (is_points ? 1u : 2u);
		return true;
	};

	const u32 vertex_count = (max_index - min_index) + 1;
	u32 vertex_base = min_index;
	u32 index_base = 0;

	if (index_rebase)
	{
		vertex_base = rsx::get_index_from_base(vertex_base, rsx::method_registers.vertex_data_base_index());
		index_base = min_index;
	}

	// The vertex data, onto the heap the vertex program reads it from
	const auto required = calculate_memory_requirements(layout, vertex_base, vertex_count);
	u32 persistent_offset = 0;
	u32 volatile_offset = 0;
	void* persistent_mapping = nullptr;
	void* volatile_mapping = nullptr;

	// One block of the game's own memory: a draw of the same vertices this
	// frame may have put it there already
	u32 range_address = 0;
	const void* range_data = nullptr;

	if (required.first && layout.interleaved_blocks.size() == 1 && draw_call.command != rsx::draw_command::inlined_array)
	{
		const auto& block = *layout.interleaved_blocks[0];
		range_address = block.real_offset_address + vertex_base * block.attribute_stride;
		range_data = vm::get_super_ptr<const char>(range_address);
	}

	for (int attempt = 0; attempt < 2; ++attempt)
	{
		persistent_mapping = nullptr;

		if (required.first && !(range_data &&
			rsx_vertex_ranges_find(&draw->vertex_ranges, range_address, required.first, range_data, draw->attributes_epoch(), &persistent_offset)))
		{
			persistent_mapping = draw->attributes_alloc(required.first, &persistent_offset);

			if (!persistent_mapping)
			{
				return;
			}
		}

		const u32 epoch = draw->attributes_epoch();

		volatile_mapping = required.second
			? draw->attributes_alloc(required.second, &volatile_offset)
			: nullptr;

		if ((required.second && !volatile_mapping) || (wide && !write_wide_list()))
		{
			return;
		}

		if (epoch == draw->attributes_epoch())
		{
			break;
		}

		// The heap was started over for a later block, and the first went
		// with it: all again, on the new one
	}

	if (wide)
	{
		if (!wide_primitives)
		{
			return;
		}

		indexed = false;
	}

	if (persistent_mapping && range_data)
	{
		rsx_vertex_ranges_keep(&draw->vertex_ranges, range_address, required.first, range_data, draw->attributes_epoch(), persistent_offset);
	}

	m_draw_processor.write_vertex_data_to_memory(layout, vertex_base, vertex_count, persistent_mapping, volatile_mapping);

	// The draw's parameters
	auto* dst = draw->parameters_alloc();
	if (!dst)
	{
		return;
	}

	{
		dst->vertex_base_index = index_base;
		dst->vertex_index_offset = vertex_index_offset;
		dst->draw_id = sub_index;

		// Each block starts what its register reads
		dst->xform_constants_offset = 0;
		dst->vs_context_offset = 0;
		dst->fs_constants_offset = 0;
		dst->fs_context_offset = 0;
		dst->fs_texture_base_index = 0;
		dst->fs_stipple_pattern_offset = draw->stipple_block.offset / 16u;
		dst->reserved = 0;

		m_draw_processor.fill_vertex_layout_state(
			layout,
			current_vp_metadata,
			vertex_base,
			vertex_count,
			dst->attrib_data,
			persistent_offset,
			volatile_offset);
	}

	if (auto buf = draw->draw_index_alloc())
	{
		buf[0] = draw->parameters_offset / 168u;
		buf[1] = buf[2] = buf[3] = 0;

		if (draw_call.is_trivial_instanced_draw)
		{
			buf[1] = draw->instance_lookup_offset / 4u;
			buf[2] = draw->instance_constants_offset / 16u;
		}

		if (wide)
		{
			// Where the list is, and a pixel of a point's size (which the
			// program has) or the line's width in clip space, whose width
			// and height of two are the target's
			const f32 extent = wide == RSX_SHADER_CONTROL_WIDE_POINTS ? 1.f : rsx::method_registers.line_width();
			const f32 extents[2] =
			{
				extent / static_cast<f32>(std::max<u32>(draw->targets.targets_now_width, 1u)),
				extent / static_cast<f32>(std::max<u32>(draw->targets.targets_now_height, 1u))
			};

			buf[1] = wide_list_offset;
			std::memcpy(&buf[2], extents, 8);
		}
	}
	else
	{
		return;
	}

	d3d_geometry geometry{};
	geometry.primitive = primitive;
	geometry.wide = wide;
	geometry.wide_primitives = wide_primitives;
	geometry.indexed = indexed;
	geometry.index_short = index_short;
	geometry.game_indices = index_rebase;
	geometry.index_offset = index_offset;
	geometry.index_count = index_count;
	geometry.instances = draw_call.is_trivial_instanced_draw ? draw_call.pass_count() : 1u;
	draw->submit(geometry, draw_call);
}

void D3D11GSRender::end()
{
	auto* draw = m_d3d11.get();
	auto& draw_call = rsx::method_registers.current_draw_clause;

	if (skip_current_frame || !draw || !draw->ready || cond_render_ctrl.disable_rendering() || m_query_unseen)
	{
		execute_nop_draw();
		rsx::thread::end();
		return;
	}

	analyse_current_rsx_pipeline();

	// The targets before the textures: a texture can be a buffer the game
	// drew to, and not the one this draw goes to
	if (draw->watch_textures)
	{
		// What the game wrote to since the last draw, first
		d3d_sync_texture_writes(*draw);
	}

	bool have_targets = d3d11_set_targets();
	if (have_targets)
	{
		d3d_draw_current(*draw);
	}

	if (have_targets && d3d_logic_targets(*draw))
	{
		have_targets = d3d11_set_targets();
	}

	if (have_targets && d3d_read_targets(*draw))
	{
		have_targets = d3d11_set_targets();
	}

	draw->textures_drew = false;
	d3d_load_textures(*draw);

	if (have_targets && draw->textures_drew)
	{
		have_targets = d3d11_set_targets();
	}

	draw->wide_mode = d3d_wide_mode();
	d3d_choose_instances(*draw, have_targets);

	const bool programs = d3d_load_programs(*draw);

	if (!programs && have_targets && rsx_call_workers_busy(&draw->workers))
	{
		draw->frames_lack.skipped(draw->targets);
	}

	if (!programs || !have_targets)
	{
		// A program that is not made yet or that Direct3D did not take, or
		// no target: not drawn
		rsx_query_slots_lost(&draw->queries.queries_slots);
		execute_nop_draw();
		rsx::thread::end();
		return;
	}

	d3d_draw_writes(*draw);
	d3d_draw_lacks(*draw);

	draw->context->VSSetShader(draw->vertex_program->d3d_handle, nullptr, 0);
	draw->context->PSSetShader(draw->fragment_program->d3d_handle, nullptr, 0);

	if (draw_call.is_trivial_instanced_draw && !d3d_load_instances(*draw))
	{
		rsx::thread::end();
		return;
	}

	d3d_load_program_env(*draw);
	d3d11_set_state();
	d3d11_bind_textures();

	u32 sub_index = 0;
	draw_call.begin();
	do
	{
		d3d_emit_geometry(*draw, sub_index++);

		if (draw_call.is_trivial_instanced_draw)
		{
			// All of its ranges
			draw_call.end();
		}
	}
	while (draw_call.next());

	d3d_targets_behind(*draw, d3d_draw_writes_colour(), d3d_draw_writes_depth());
	rsx_d3d11_pace_draw(&draw->pace, draw->context);
	rsx::thread::end();
}

void D3D11GSRender::on_frame_end(u32 buffer, bool forced)
{
	if (m_d3d11 && is_current_thread() && buffer < 32)
	{
		rsx_frames_lack_ended(&m_d3d11->frames_lack, buffer);
	}

	rsx::thread::on_frame_end(buffer, forced);
}

void D3D11GSRender::flip(const rsx::display_flip_info_t& info)
{
	if (m_d3d11)
	{
		rsx_vertex_ranges_next(&m_d3d11->vertex_ranges);
	}

	if (!info.skip_frame)
	{
		// The size the game shows at
		const auto& avconfig = g_fxo->get<rsx::avconf>();
		u32 width = info.buffer < display_buffers_count ? u32{display_buffers[info.buffer].width} : 0u;
		u32 height = info.buffer < display_buffers_count ? u32{display_buffers[info.buffer].height} : 0u;
		if (!width || !height)
		{
			width = avconfig.resolution_x;
			height = avconfig.resolution_y;
		}

		auto* context = lr_d3d11_device_context();
		auto* draw = m_d3d11.get();

		const u32 address = draw && info.buffer < display_buffers_count
			? rsx::get_address(display_buffers[info.buffer].offset, CELL_GCM_LOCATION_LOCAL)
			: 0u;
		const u32 pitch = address && display_buffers[info.buffer].pitch ? u32{display_buffers[info.buffer].pitch} : width * 4;
		const bool in_memory = address && avconfig.format != CELL_VIDEO_OUT_BUFFER_COLOR_FORMAT_R16G16B16X16_FLOAT &&
			d3d_frame_in_memory(*draw, address, pitch, width, height);

		// As large as it is drawn; one the game wrote is of its own size
		const u32 percent = in_memory ? 100u : rsx_image_scale_of(width, height, resolution_scaling_config.scale_percent, resolution_scaling_config.min_scalable_dimension);
		const u32 frame_width = rsx_image_scaled_side(width, percent);
		const u32 frame_height = rsx_image_scaled_side(height, percent);

		// The frame: into a texture the frontend's device has open too,
		// which is all the frontend is given; or, where the two devices
		// share none, into one that is read back into memory
		const bool shared = lr_d3d11_device_shared();
		const int slot = shared ? lr_d3d11_frames_draw_slot(static_cast<int>(frame_width), static_cast<int>(frame_height)) : -1;

		ID3D11RenderTargetView* target = shared
			? lr_d3d11_device_slot_target(slot)
			: lr_d3d11_device_readback_target(static_cast<int>(frame_width), static_cast<int>(frame_height));

		if (target)
		{
			// The buffer the game shows: as it was drawn here, with the
			// colour of the game's last clear around it; or as the game
			// wrote it into memory itself (a video, a loading screen)
			ID3D11Resource* shown = nullptr;
			bool written = false;

			if (address)
			{
				target->GetResource(&shown);
				u32 row_pitch = 0;

				if (in_memory)
				{
					if (void* to = rsx_d3d11_frame_begin(&draw->frame_upload, draw->device, context, width, height, &row_pitch))
					{
						d3d_write_frame(to, row_pitch, address, pitch, width, height, avconfig.format);
						rsx_d3d11_frame_end(&draw->frame_upload, context, static_cast<ID3D11Texture2D*>(shown));
						written = true;
					}
				}
			}

			if (!written)
			{
				context->ClearRenderTargetView(target, m_clear_color);

				auto* drawn = address ? draw->target_colour_at(address) : nullptr;
				const bool samples = drawn && (d3d_across(*drawn) > 1 || d3d_down(*drawn) > 1 || drawn->target_scale != percent);

				if (shown && (samples || !rsx_d3d11_targets_copy_out(&draw->targets, context, address,
						static_cast<ID3D11Texture2D*>(shown), frame_width, frame_height)))
				{
					// None there, or one of a format that is not the
					// frame's, or drawn at another scale, or with samples
					// and shown with each of them a pixel
					rsx_image_region region{};
					if (drawn && draw->image_ready() && d3d_image_shown(*drawn, width, height, region))
					{
						draw->image_pass(drawn, target, nullptr, d3d_image_rect<D3D11_RECT>(0, 0, region, percent), region, false);
					}
				}
			}

			if (shown) shown->Release();

			if (draw && draw->ready && m_overlay_manager)
			{
				draw->overlay_target = target;
				d3d_draw_overlays(*draw, m_overlay_manager, frame_width, frame_height);
				draw->overlay_target = nullptr;
			}

			if (draw && !draw->frames_lack.shown(info))
			{
				// (it lacks something: the one before it stays)
			}
			else if (shared)
			{
				lr_d3d11_frames_publish();
			}
			else
			{
				lr_d3d11_device_readback_publish();
			}
		}

		if (draw)
		{
			draw->frame++;
			rsx_d3d11_textures_frame(&draw->textures);
			rsx_d3d11_pace_frame(&draw->pace, context);
		}
	}

	GSRender::flip(info);
	rsx::thread::flip(info);
	d3d_sync_scale();
}

// ---- Direct3D 12 ----------------------------------------------------------

namespace
{
	// The game's programs as Direct3D 12 runs them: the same text the
	// Direct3D 11 renderer compiles, compiled to DXIL, which is kept - a
	// pipeline is made of it and of a draw's state, and there are as many
	// of those as states the program is drawn in.
	// The bytecode is lent from the file an earlier run left it in, or -
	// compiled in this run - kept here.
	// The renderer's pipelines when their workers run: a program that is new
	// is then made by one of them - from the game's code to its text and
	// from that to the bytecode - and nothing is drawn with it, or read of
	// it, until it is.
	rsx_d3d12_pipelines* s_d3d12_worker = nullptr;

	struct d3d12_bytecode
	{
		const u8* dxil = nullptr;
		usz dxil_size = 0;
		// The hash of the text it was compiled from: what names the
		// program in a pipeline's key, in this run and the next. The game
		// can have several of one text
		u64 dxil_hash = 0;
		std::vector<u8> dxil_own;

		// The game's program: the cache's own copy, which stays
		const void* dxil_game = nullptr;

		// Set last: until it is, all of the program is the worker's. 1 when
		// there is one, 2 when it could not be made
		mutable retro_atomic_int_t dxil_ready;

		d3d12_bytecode()
		{
			retro_atomic_store_release_int(&dxil_ready, 0);
		}

		bool usable() const
		{
			return retro_atomic_load_acquire_int(&dxil_ready) == 1;
		}

		// What names it in a pipeline's key while it is being made: it
		// stays where it is
		u64 early_name() const
		{
			return reinterpret_cast<uptr>(this);
		}
	};

	struct d3d12_vertex_program : VKVertexProgram, d3d12_bytecode
	{
		using game_type = RSXVertexProgram;
		static constexpr char dxil_kind = 'V';
		static constexpr auto dxil_domain = ::glsl::glsl_vertex_program;
	};

	struct d3d12_fragment_program : VKFragmentProgram, d3d12_bytecode
	{
		using game_type = RSXFragmentProgram;
		static constexpr char dxil_kind = 'F';
		static constexpr auto dxil_domain = ::glsl::glsl_fragment_program;
	};

	// Any thread, once for a program
	template <typename Program>
	void d3d12_program_make(void* arg)
	{
		auto& program = *static_cast<Program*>(arg);
		const u8* bytes = nullptr;
		usz size = 0;
		bool lent = false;

		program.Decompile(*static_cast<const typename Program::game_type*>(program.dxil_game));

		if (!d3d_bytecode(Program::dxil_kind, program.shader.get_source(), Program::dxil_domain, ::glsl::glsl_bytecode_dxil, bytes, size, program.dxil_hash, lent) || !size)
		{
			rsx_log.error("Direct3D 12: %s program %u could not be made", Program::dxil_kind == 'V' ? "vertex" : "fragment", program.id);
			retro_atomic_store_release_int(&program.dxil_ready, 2);
			return;
		}

		if (!lent)
		{
			program.dxil_own.assign(bytes, bytes + size);
			bytes = program.dxil_own.data();
		}

		program.dxil = bytes;
		program.dxil_size = size;
		retro_atomic_store_release_int(&program.dxil_ready, 1);
	}

	// For a pipeline that was asked for before its programs were made
	// (rsx_d3d12_pipeline_early)
	int d3d12_pipeline_programs(void* vertex, void* fragment, rsx_d3d12_pipeline_job* job)
	{
		const auto* vertex_program = static_cast<const d3d12_vertex_program*>(vertex);
		const auto* fragment_program = static_cast<const d3d12_fragment_program*>(fragment);
		const int vertex_ready = retro_atomic_load_acquire_int(&vertex_program->dxil_ready);
		const int fragment_ready = retro_atomic_load_acquire_int(&fragment_program->dxil_ready);

		if (vertex_ready == 2 || fragment_ready == 2)
		{
			return -1;
		}

		if (!vertex_ready || !fragment_ready)
		{
			return 0;
		}

		job->job_vertex = vertex_program->dxil;
		job->job_vertex_size = vertex_program->dxil_size;
		job->job_fragment = fragment_program->dxil;
		job->job_fragment_size = fragment_program->dxil_size;
		job->job_names[0] = vertex_program->dxil_hash;
		job->job_names[1] = fragment_program->dxil_hash;
		return 1;
	}

	struct d3d12_traits
	{
		using vertex_program_type = d3d12_vertex_program;
		using fragment_program_type = d3d12_fragment_program;
		using pipeline_type = d3d11_no_pipeline;
		using pipeline_storage_type = std::unique_ptr<d3d11_no_pipeline>;
		using pipeline_properties = d3d11_no_properties;

		template <typename Program>
		static void make(const typename Program::game_type& game, Program& program, usz ID)
		{
			program.id = static_cast<u32>(ID);
			program.dxil_game = &game;

			if (!s_d3d12_worker || !rsx_d3d12_pipelines_call(s_d3d12_worker, &d3d12_program_make<Program>, &program))
			{
				// No worker, or they have all they can hold
				d3d12_program_make<Program>(&program);
			}
		}

		static void recompile_fragment_program(const RSXFragmentProgram& RSXFP, fragment_program_type& program, usz ID)
		{
			make(RSXFP, program, ID);
		}

		static void recompile_vertex_program(const RSXVertexProgram& RSXVP, vertex_program_type& program, usz ID)
		{
			make(RSXVP, program, ID);
		}

		static void validate_pipeline_properties(const vertex_program_type&, const fragment_program_type&, pipeline_properties&)
		{
		}
	};

	struct d3d12_program_cache : public program_state_cache<d3d12_traits>
	{
		const d3d12_vertex_program& vertex_program(rsx::program_cache_hint_t* hint, const RSXVertexProgram& vp)
		{
			return std::get<0>(search_vertex_program(hint, vp));
		}

		const d3d12_fragment_program& fragment_program(rsx::program_cache_hint_t* hint, const RSXFragmentProgram& fp)
		{
			return std::get<0>(search_fragment_program(hint, fp));
		}

		// What the game's programs are kept by between runs (rsx_cache.h)
		u64 get_hash(const RSXVertexProgram& vp) { return program_hash_util::vertex_program_utils::get_vertex_program_ucode_hash(vp); }
		u64 get_hash(const RSXFragmentProgram& fp) { return program_hash_util::fragment_program_utils::get_fragment_program_ucode_hash(fp); }

		void preload_programs(rsx::program_cache_hint_t* hint, const RSXVertexProgram& vp, const RSXFragmentProgram& fp)
		{
			search_vertex_program(hint, vp);
			search_fragment_program(hint, fp);
		}

		// (of a key that names no programs)
		u64 get_hash(const rsx_d3d12_pipeline_key& key) { return xxh3_64(&key, sizeof(key), 0); }

		// The pipelines of earlier runs, for the renderer's thread to have made
		struct kept_pipeline
		{
			rsx_d3d12_pipeline_key key;
			const d3d12_vertex_program* vertex;
			const d3d12_fragment_program* fragment;
		};
		lf_fifo<kept_pipeline, 1000> kept;

		// Any of the threads that load them
		void add_pipeline_entry(const RSXVertexProgram& vp, const RSXFragmentProgram& fp, const rsx_d3d12_pipeline_key& state)
		{
			kept_pipeline pipeline{ state, &vertex_program(nullptr, vp), &fragment_program(nullptr, fp) };

			if (pipeline.vertex->usable() && pipeline.fragment->usable())
			{
				pipeline.key.pipeline_vertex = pipeline.vertex->dxil_hash;
				pipeline.key.pipeline_fragment = pipeline.fragment->dxil_hash;
				kept[kept.push_begin()] = pipeline;
			}
		}
	};

	// A texture as a draw has it: of no format when there is none this
	// renderer can give the program, which is what makes the program's
	// lookups of it not counted
	struct d3d12_sampled_texture : rsx::sampled_image_descriptor_base
	{
		// Its descriptor and its sampler's, to copy into the draw's table
		D3D12_CPU_DESCRIPTOR_HANDLE view{};
		D3D12_CPU_DESCRIPTOR_HANDLE sampler{};
		// What the descriptor is of: a texture, or a buffer the game drew
		// to, and which of all those made
		rsx_d3d12_texture* texture = nullptr;
		rsx_d3d12_target* surface = nullptr;
		u32 serial = 0;
		// The order its channels are read in, as the program is told it
		u32 swizzle_bits = 0;

		u32 encoded_component_map() const override { return swizzle_bits; }
	};

	void d3d12_target_release(void*, rsx_d3d12_target* target)
	{
		d3d_memory_open(target, false);
		d3d11_memory_unwatch(target->target_first, target->target_last, &target->target_watched, false);
	}

	void d3d12_texture_release(void*, rsx_d3d12_texture* texture)
	{
		d3d11_texture_unwatch(texture, false);
	}

	D3D_PRIMITIVE_TOPOLOGY d3d12_topology(rsx::primitive_type mode)
	{
		switch (mode)
		{
		case rsx::primitive_type::points:
			return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
		case rsx::primitive_type::lines:
			return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
		case rsx::primitive_type::line_loop:
		case rsx::primitive_type::line_strip:
			return D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
		case rsx::primitive_type::triangle_strip:
		case rsx::primitive_type::quad_strip:
			return D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
		default:
			return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
		}
	}

	// A list is run when this many draws are in it, and when the game
	// flips: the GPU is not left idle through a frame of many draws. Not
	// sooner for one that has nothing left to do: a fast GPU never has, and
	// was given a list every few draws, each of which the system takes its
	// time over and after which all state is told anew. (What a game reads
	// back is run at once as it is: back_kick.)
	constexpr u32 d3d12_list_draws = 256;

	// The frames the GPU can be behind by. Where it is what holds a game up,
	// those drawn ahead of it are only shown later
	constexpr u32 d3d12_frames_behind = 3;
}

struct D3D12GSRender::draw_state
{
	ID3D12Device* device = nullptr;
	rsx_d3d12_commands commands{};
	rsx_d3d12_bind bind{};
	rsx_d3d12_pipelines pipelines{};
	rsx_d3d12_targets targets{};
	rsx_d3d12_textures textures{};
	// What is kept between runs. It lends the programs their bytecode, and
	// is here before them: it goes after they do.
	d3d_pack pack;
	bool ready = false;

	u32 wide_mode = 0;
	std::vector<u32> wide_stream;
	// The levels of the texture being made
	std::vector<rsx::subresource_layout> layouts;
	// The vertex data of this frame that is on the heap already
	rsx_vertex_ranges vertex_ranges{};
	// Writes to a texture's memory are told of (the host's pages are the
	// size the page table is kept by); else its contents are looked at
	// once between two flips, of which this is the count
	bool watch_textures = false;
	u32 frame = 1;
	// The swizzles the texture parameters were last written with
	u32 swizzles[16]{};
	// A level whose texels are turned about after they are decoded: done
	// here, in memory that is quick to read, and then copied to where the
	// GPU copies from. Grown to the largest such level seen and kept.
	std::vector<u8> texels;
	void* level_mapping = nullptr;

	// A draw's vertex data, read by the vertex program as texels; its
	// parameters, read as words; its indices; the blocks its programs read
	// as constant buffers; and the polygon stipple pattern, read as words.
	// Each a heap of pages (RSX/D3D12/d3d12_heap.h).
	rsx_d3d12_heap attributes{};
	rsx_d3d12_heap parameters{};
	rsx_d3d12_heap indices{};
	rsx_d3d12_heap constants{};
	rsx_d3d12_heap stipple{};
	// The instanced draws': where each constant of each instance is, and
	// the constants
	rsx_d3d12_heap instance_lookup{};
	rsx_d3d12_heap instance_constants{};
	u32 instance_lookup_offset = 0;
	u32 instance_constants_offset = 0;

	d3d_block env_blocks[static_cast<u32>(d3d_env::count)];
	d3d_block stipple_block;
	u32 env_epoch = 0;
	u32 vertex_constants_size = 0;
	u32 fragment_constants_size = 0;

	// ---- for the frontend's temporal upscaler ----

	rsx_d3d12_upscaler upscaler{};
	rsx_draw_history history{};
	bool upscaler_ready = false;
	// One takes the frame being drawn; and no frame before this one is
	// anything to it
	bool upscaler_on = false;
	bool upscaler_reset = true;
	u32 upscaler_frame = 0;
	// What the frames that have ended and are not shown yet bring, and the
	// size of the picture shown last
	lr_upscaler_held upscaler_held[LR_UPSCALER_HELD]{};
	u32 upscaler_shown_width = 0;
	u32 upscaler_shown_height = 0;
	// How far the frame is moved, in pixels (right, down), and as the
	// vertex programs add it to a place
	f32 jitter_pixels[2]{};
	// Whether the draw being made is one of the scene, whose viewport is
	// moved by it, and whether any of the frame's was
	bool shifted = false;
	bool shifted_drawn = false;
	// A draw of the scene was made that says nothing of its motion
	bool unseen = false;
	// Added to the level of detail a mipmapped texture is read at, so that
	// textures keep the detail of the size the picture is enlarged to: 0
	// with no upscaler
	f32 mip_bias = 0.f;
	// Whether this draw is to say where its vertices were, and does
	bool motion_wanted = false;
	bool motion_now = false;
	// The depth buffer the frame's such draws went with, and how many
	// they were
	u32 motion_depth = 0;
	u32 motion_draws = 0;
	// The draws of the scene that were of another size than the motion
	// buffer, by size
	struct scene_size_t
	{
		u32 width = 0;
		u32 height = 0;
		u32 draws = 0;
	}
	scene_sizes[4];
	// The program that draws a slot's copies where the scene is not of
	// the picture's size
	ID3D12PipelineState* upscaler_scale_pipeline = nullptr;
	// What names the contents of what the vertex program runs with - scale
	// and offset, constants - as the history keeps it
	u64 motion_tag = 0;
	// What the block of the frame before was last written from
	const u8* motion_before = nullptr;
	u64 motion_before_tag = 0;

	d3d12_program_cache programs;
	std::unique_ptr<rsx::shaders_cache<rsx_d3d12_pipeline_key, d3d12_program_cache>> kept_programs;
	const RSXVertexProgram* game_vertex_program = nullptr;     // the renderer's current ones
	const RSXFragmentProgram* game_fragment_program = nullptr;

	d3d_frames_lack frames_lack{};

	bool being_made() const
	{
		return !pipelines_wait && rsx_d3d12_pipelines_busy(&pipelines);
	}
	const d3d12_vertex_program* vertex_program = nullptr;
	const d3d12_fragment_program* fragment_program = nullptr;

	rsx::vertex_input_layout vertex_layout{};
	u32 parameters_offset = 0;
	u32 draw_words[RSX_D3D12_BIND_DRAW_WORDS]{};

	// ---- what a draw is to be made with ----

	// The fragment program's textures by register: each one's descriptor
	// and its sampler's (of nothing, where it has none), and what it is of
	D3D12_CPU_DESCRIPTOR_HANDLE want_views[16]{};
	D3D12_CPU_DESCRIPTOR_HANDLE want_samplers[16]{};
	u32 want_serials[16]{};
	rsx_d3d12_texture* want_textures[16]{};
	rsx_d3d12_target* want_surfaces[16]{};
	// The vertex program's, by the register the program has each at
	D3D12_CPU_DESCRIPTOR_HANDLE want_vertex_views[RSX_D3D12_BIND_VS_VIEWS]{};
	D3D12_CPU_DESCRIPTOR_HANDLE want_vertex_samplers[RSX_D3D12_BIND_VS_SAMPLERS]{};
	u32 want_vertex_serials[RSX_D3D12_BIND_VS_VIEWS]{};
	rsx_d3d12_texture* want_vertex_textures[RSX_D3D12_BIND_VS_VIEWS]{};

	// Constant buffers by the register the program reads them at: where
	// each is for the GPU, 0 for none
	D3D12_GPU_VIRTUAL_ADDRESS want_vs_constants[RSX_D3D12_BIND_VS_CONSTANTS]{};
	D3D12_GPU_VIRTUAL_ADDRESS want_ps_constants[RSX_D3D12_BIND_PS_CONSTANTS]{};
	// Its state: the pipeline's key (the kind of primitive and where a
	// strip starts over are the geometry's), and what a list is told apart
	// from the pipeline
	rsx_d3d12_pipeline_key want_key{};
	D3D12_RECT want_scissor{};
	f32 want_blend_factor[4]{};
	u32 want_stencil_ref = 0;

	// ---- what the open list has been told ----

	// Nothing: it is a list just opened
	bool fresh = true;
	// No pipeline, or another than the one a draw is to be made with
	bool fresh_pipeline = true;
	u32 list_draws = 0;
	UINT64 frames_run[d3d12_frames_behind]{};   // the lists the last frames ended with
	u32 frames_run_at = 0;
	UINT64 frames_run_oldest = 0;
	D3D12_GPU_VIRTUAL_ADDRESS set_vs_constants[RSX_D3D12_BIND_VS_CONSTANTS]{};
	D3D12_GPU_VIRTUAL_ADDRESS set_ps_constants[RSX_D3D12_BIND_PS_CONSTANTS]{};
	rsx_d3d12_pipeline_key set_key{};
	// Whether a draw waits for a pipeline that is not there (Shader Mode)
	bool pipelines_wait = true;
	ID3D12PipelineState* set_pipeline = nullptr;
	u32 told_refused = 0;       // pipelines_refused as last told
	bool set_pipeline_valid = false;
	D3D12_RECT set_scissor{};
	f32 set_blend_factor[4]{};
	u32 set_stencil_ref = 0;
	D3D_PRIMITIVE_TOPOLOGY set_topology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
	bool set_state_valid = false;
	// The buffers it draws to, by the numbers they were made with
	u32 set_colours[4]{};
	u32 set_depth = 0;
	SIZE_T set_extra = 0;
	bool set_shifted = false;
	bool set_targets_valid = false;
	bool set_tables = false;
	D3D12_GPU_DESCRIPTOR_HANDLE set_tables_at[4]{};

	// ---- the tables: what the programs read through descriptors ----

	D3D12_GPU_DESCRIPTOR_HANDLE vs_views{};
	D3D12_GPU_DESCRIPTOR_HANDLE ps_views{};
	D3D12_GPU_DESCRIPTOR_HANDLE vs_samplers{};
	D3D12_GPU_DESCRIPTOR_HANDLE ps_samplers{};
	// What they were written for: the heaps' pages, and the registers
	ID3D12Resource* tables_attributes = nullptr;
	ID3D12Resource* tables_parameters = nullptr;
	ID3D12Resource* tables_stipple = nullptr;
	u32 tables_streams = umax;
	ID3D12Resource* tables_instance_lookup = nullptr;
	ID3D12Resource* tables_instance_constants = nullptr;
	u32 tables_instances_at = umax;
	u32 tables_stipple_at = umax;
	u32 tables_epoch = umax;
	bool tables_valid = false;
	// and the textures
	D3D12_CPU_DESCRIPTOR_HANDLE tables_views[16]{};
	D3D12_CPU_DESCRIPTOR_HANDLE tables_samplers[16]{};
	u32 tables_serials[16]{};
	u32 tables_samplers_epoch = umax;
	D3D12_CPU_DESCRIPTOR_HANDLE tables_vertex_views[RSX_D3D12_BIND_VS_VIEWS]{};
	D3D12_CPU_DESCRIPTOR_HANDLE tables_vertex_samplers[RSX_D3D12_BIND_VS_SAMPLERS]{};
	u32 tables_vertex_serials[RSX_D3D12_BIND_VS_VIEWS]{};

	// A rectangle over all of the viewport drawn with a program of the
	// renderer's own, that reads count textures (none, or at most two)
	// through one sampler: what is drawn to is the open list's already.
	// other: not that rectangle but what the program makes of its constants
	struct own_geometry
	{
		D3D12_GPU_VIRTUAL_ADDRESS vertex_block;     // register 0 of the vertex stage
		D3D12_GPU_VIRTUAL_ADDRESS vertex_corners;   // and 2
		D3D12_GPU_VIRTUAL_ADDRESS fragment_block;   // register 2 of the pixel stage
		u32 vertices;
		bool lines;
	};

	bool own_draw(ID3D12PipelineState* pipeline, u32 count, const D3D12_CPU_DESCRIPTOR_HANDLE* from, const rsx_d3d11_sampler_key& sampler_key, const f32* words, const own_geometry* other = nullptr)
	{
		auto* list = commands.commands_list;

		if (fresh)
		{
			rsx_d3d12_bind_begin(&bind, list);
			std::memset(set_vs_constants, 0, sizeof(set_vs_constants));
			std::memset(set_ps_constants, 0, sizeof(set_ps_constants));
			fresh = false;
		}

		D3D12_CPU_DESCRIPTOR_HANDLE views{};
		D3D12_GPU_DESCRIPTOR_HANDLE views_table{};
		D3D12_GPU_DESCRIPTOR_HANDLE samplers_table{};
		bool drawn = !count;

		for (u32 tries = 0; tries < 2 && !drawn; ++tries)
		{
			// A table that goes on in another page takes the list to
			// other heaps: both are then made again
			const u32 epoch = bind.bind_epoch;

			const D3D12_CPU_DESCRIPTOR_HANDLE sampler = rsx_d3d12_sampler(&textures, &sampler_key);
			const D3D12_CPU_DESCRIPTOR_HANDLE sampler_sources[2] = { sampler, sampler };

			if (!rsx_d3d12_bind_views(&bind, &commands, count, &views, &views_table) ||
				!rsx_d3d12_bind_sampler_set(&bind, &commands, sampler_sources, count, textures.textures_samplers_epoch, &samplers_table))
			{
				break;
			}

			drawn = epoch == bind.bind_epoch || tries;
		}

		if (drawn && count)
		{
			const UINT ones[2] = { 1, 1 };
			const UINT all = count;
			device->CopyDescriptors(1, &views, &all, count, from, ones, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

			list->SetGraphicsRootDescriptorTable(RSX_D3D12_ROOT_PS_VIEWS, views_table);
			list->SetGraphicsRootDescriptorTable(RSX_D3D12_ROOT_PS_SAMPLERS, samplers_table);
		}

		if (drawn)
		{
			if (words)
			{
				list->SetGraphicsRoot32BitConstants(RSX_D3D12_ROOT_VS_DRAW, 4, words, 0);
			}

			if (other)
			{
				list->SetGraphicsRootConstantBufferView(RSX_D3D12_ROOT_VS_CONSTANTS + 0, other->vertex_block);
				list->SetGraphicsRootConstantBufferView(RSX_D3D12_ROOT_VS_CONSTANTS + 2, other->vertex_corners);
				list->SetGraphicsRootConstantBufferView(RSX_D3D12_ROOT_PS_CONSTANTS + 2, other->fragment_block);
				set_vs_constants[0] = other->vertex_block;
				set_vs_constants[2] = other->vertex_corners;
				set_ps_constants[2] = other->fragment_block;
			}

			list->SetPipelineState(pipeline);
			list->IASetPrimitiveTopology(other && other->lines ? D3D_PRIMITIVE_TOPOLOGY_LINELIST : D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			rsx_d3d12_queries_pause(&queries, &commands);
			list->DrawInstanced(other ? other->vertices : 3, 1, 0, 0);
		}

		// What the list was told for the game's draws no longer holds
		set_targets_valid = false;
		set_state_valid = false;
		set_tables = false;
		fresh_pipeline = true;
		return drawn;
	}

	// ---- copies of pictures (D3DGSRender::d3d_copy_image) ----

	ID3D12PipelineState* image_pipeline = nullptr;
	// Into depth, from depth and from colour: the depth last, and before it
	// each bit of the stencil
	ID3D12PipelineState* image_depth_pipelines[2][9]{};
	ID3D12PipelineState* image_colour_pipeline = nullptr;   // from depth

	bool image_ready() const { return !!image_pipeline; }
	bool image_depth_ready() const { return image_depth_pipelines[0][0] && image_depth_pipelines[0][8]; }
	bool image_kinds_ready() const { return image_colour_pipeline && image_depth_pipelines[1][0] && image_depth_pipelines[1][8]; }

	// The formats a buffer is drawn into beside the common one, on its way
	// into a texture or into a buffer of another scale
	static constexpr DXGI_FORMAT image_formats[8] = { DXGI_FORMAT_B5G6R5_UNORM, DXGI_FORMAT_B5G5R5A1_UNORM, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT,
		DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_R8_UNORM };
	ID3D12PipelineState* image_format_pipelines[8]{};

	ID3D12PipelineState* image_into(DXGI_FORMAT format) const
	{
		for (u32 i = 0; i < 8; ++i)
		{
			if (format == image_formats[i])
			{
				return image_format_pipelines[i];
			}
		}

		return format == RSX_D3D12_TARGET_COLOUR_FORMAT ? image_pipeline : nullptr;
	}

	bool textures_drew = false; // whether a draw's textures needed any drawing

	void image_init()
	{
		rsx_d3d12_pipeline_key key;
		std::memset(&key, 0, sizeof(key));
		const u8* bytes = nullptr;
		usz size = 0;
		bool lent = false;
		std::vector<u8> vertex;

		if (d3d_bytecode('V', s_image_vertex_text, ::glsl::glsl_vertex_program, ::glsl::glsl_bytecode_dxil, bytes, size, key.pipeline_vertex, lent))
		{
			// the compiler's until it compiles again
			vertex.assign(bytes, bytes + size);
		}

		if (!vertex.empty() &&
			d3d_bytecode('F', s_image_fragment_text, ::glsl::glsl_fragment_program, ::glsl::glsl_bytecode_dxil, bytes, size, key.pipeline_fragment, lent))
		{
			key.pipeline_blend.blend_targets = 1;
			key.pipeline_blend.blend_write[0] = 15;
			key.pipeline_formats[0] = u32{RSX_D3D12_TARGET_COLOUR_FORMAT};
			key.pipeline_depth_format = u32{DXGI_FORMAT_UNKNOWN};
			key.pipeline_topology = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
			key.pipeline_samples = 1;
			image_pipeline = rsx_d3d12_pipeline(&pipelines, &key, vertex.data(), vertex.size(), bytes, size);

			for (u32 i = 0; i < 8; ++i)
			{
				key.pipeline_formats[0] = static_cast<u32>(image_formats[i]);
				image_format_pipelines[i] = rsx_d3d12_pipeline(&pipelines, &key, vertex.data(), vertex.size(), bytes, size);
			}
			key.pipeline_formats[0] = u32{RSX_D3D12_TARGET_COLOUR_FORMAT};

			if (d3d_bytecode('F', s_image_depth_colour_text, ::glsl::glsl_fragment_program, ::glsl::glsl_bytecode_dxil, bytes, size, key.pipeline_fragment, lent))
			{
				image_colour_pipeline = rsx_d3d12_pipeline(&pipelines, &key, vertex.data(), vertex.size(), bytes, size);
			}
		}

		std::memset(&key.pipeline_blend, 0, sizeof(key.pipeline_blend));
		key.pipeline_formats[0] = u32{DXGI_FORMAT_UNKNOWN};
		key.pipeline_depth_format = u32{RSX_D3D12_TARGET_DEPTH_FORMAT};
		key.pipeline_topology = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		key.pipeline_samples = 1;

		const char* const texts[2][2] =
		{
			{ s_image_stencil_text, s_image_depth_text },
			{ s_image_colour_stencil_text, s_image_colour_depth_text }
		};

		for (u32 i = 0; i < 4 && !vertex.empty(); ++i)
		{
			const bool is_stencil = !(i & 1);
			if (!d3d_bytecode('F', texts[i >> 1][i & 1], ::glsl::glsl_fragment_program, ::glsl::glsl_bytecode_dxil, bytes, size, key.pipeline_fragment, lent))
			{
				continue;
			}

			for (u32 bit = is_stencil ? 0 : 8; bit < (is_stencil ? 8u : 9u); ++bit)
			{
				key.pipeline_depth = d3d_image_depth_key(bit);
				image_depth_pipelines[i >> 1][bit] = rsx_d3d12_pipeline(&pipelines, &key, vertex.data(), vertex.size(), bytes, size);
			}
		}

		if (!image_ready() || !image_depth_ready() || !image_kinds_ready())
		{
			rsx_log.warning("Direct3D 12: the program for scaled copies could not be made; they are made in memory");
		}
	}

	// ---- logic operations (d3d_logic_targets) ----

	rsx_d3d12_target* logic_from[4]{};
	u32 logic_now = 3;

	// ---- clears Direct3D has not (clear_surface) ----

	// For the formats of more than one channel that can be cleared at all
	static constexpr DXGI_FORMAT fill_formats[2] = { RSX_D3D12_TARGET_COLOUR_FORMAT, DXGI_FORMAT_R8G8_UNORM };
	ID3D12PipelineState* fill_pipelines[2]{};

	void fill_init()
	{
		rsx_d3d12_pipeline_key key;
		std::memset(&key, 0, sizeof(key));
		const u8* bytes = nullptr;
		usz size = 0;
		bool lent = false;
		std::vector<u8> vertex;

		if (d3d_bytecode('V', s_fill_vertex_text, ::glsl::glsl_vertex_program, ::glsl::glsl_bytecode_dxil, bytes, size, key.pipeline_vertex, lent))
		{
			// the compiler's until it compiles again
			vertex.assign(bytes, bytes + size);
		}

		if (!vertex.empty() &&
			d3d_bytecode('F', s_fill_fragment_text, ::glsl::glsl_fragment_program, ::glsl::glsl_bytecode_dxil, bytes, size, key.pipeline_fragment, lent))
		{
			key.pipeline_blend = d3d_fill_blend();
			key.pipeline_depth_format = u32{DXGI_FORMAT_UNKNOWN};
			key.pipeline_topology = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
			key.pipeline_samples = 1;

			for (u32 i = 0; i < 2; ++i)
			{
				key.pipeline_formats[0] = static_cast<u32>(fill_formats[i]);
				fill_pipelines[i] = rsx_d3d12_pipeline(&pipelines, &key, vertex.data(), vertex.size(), bytes, size);
			}
		}

		if (!fill_pipelines[0] || !fill_pipelines[1])
		{
			rsx_log.warning("Direct3D 12: the program for clears of some channels could not be made; they are left out");
		}
	}

	// Clears some channels of the scissor's part of the colour buffers that
	// are drawn to, by drawing over it
	void fill(const d3d_clear& clear)
	{
		auto* list = commands.commands_list;
		D3D12_RECT rect{};

		if (!d3d_clear_rect(targets, rect))
		{
			return;
		}

		const D3D12_VIEWPORT viewport{ static_cast<f32>(rect.left), static_cast<f32>(rect.top),
			static_cast<f32>(rect.right - rect.left), static_cast<f32>(rect.bottom - rect.top), 0.f, 1.f };

		for (u32 i = 0; i < targets.targets_now_colours_count; ++i)
		{
			auto* target = targets.targets_now_colours[i];
			ID3D12PipelineState* pipeline = fill_pipelines[target->target_format == fill_formats[0] ? 0 : 1];
			if (!pipeline)
			{
				continue;
			}

			rsx_d3d12_target_state(&commands, target, D3D12_RESOURCE_STATE_RENDER_TARGET);
			list->OMSetRenderTargets(1, &target->target_view, FALSE, nullptr);
			list->RSSetViewports(1, &viewport);
			list->RSSetScissorRects(1, &rect);
			list->OMSetBlendFactor(clear.channels);
			own_draw(pipeline, 0, nullptr, {}, clear.colour);
		}
	}

	// unscaled: at the game's own size, whatever the resolution scale is
	rsx_d3d12_target* image_make(u32 address, u32 width, u32 height, DXGI_FORMAT format, rsx_d3d12_target* keep, bool unscaled = false)
	{
		set_targets_valid = false;
		targets.targets_unscaled = unscaled;
		auto* made = rsx_d3d12_targets_colour_make(&targets, &commands, address, width, height, format, keep);
		targets.targets_unscaled = false;
		return made;
	}

	// width by height texels into its top left, from what write puts at a
	// row's start and as far apart as it is told
	template <typename Write>
	bool image_fill(rsx_d3d12_target* to, u32 width, u32 height, Write write)
	{
		u32 row_pitch = 0;
		u32 offset = 0;
		void* rows = frame_begin((width * d3d_format_size(to->target_format) + 3) / 4, height, &row_pitch, &offset);
		if (!rows)
		{
			return false;
		}

		write(static_cast<u8*>(rows), row_pitch);
		rsx_d3d12_frame_end(&textures, &commands, width, height, row_pitch, offset, to->target_texture, to->target_state, to->target_format);
		return true;
	}

	void image_clear(rsx_d3d12_target* to, const f32* colour = s_d3d_nothing)
	{
		rsx_d3d12_target_state(&commands, to, D3D12_RESOURCE_STATE_RENDER_TARGET);
		commands.commands_list->ClearRenderTargetView(to->target_view, colour, 0, nullptr);
	}

	// Texel for texel; drawn where the two buffers are not of one scale
	void image_copy(rsx_d3d12_target* from, rsx_d3d12_target* to, u32 to_x, u32 to_y, const rsx_image_region& region)
	{
		rsx_image_region texels_region = region;
		u32 x = 0;
		u32 y = 0;

		if (d3d_image_copies(*from, *to, to_x, to_y, texels_region, x, y))
		{
			rsx_d3d12_targets_copy(&commands, from, texels_region.region_x, texels_region.region_y, to, x, y, texels_region.region_width, texels_region.region_height);
		}
		else if (d3d_is_depth(*to))
		{
			image_draw_depth(from, to, to_x, to_y, region);
		}
		else
		{
			image_draw(from, to, to_x, to_y, region, false);
		}
	}

	// What was seen of what the game draws
	rsx_d3d12_queries queries{};
	bool query_depends = false;   // draws are skipped by the GPU (rsx_d3d12_queries_skip)

	// A copy for the CPU to read (D3DGSRender::d3d_memory_back)
	rsx_d3d12_readback readback{};

	bool back_copy(u32 slot, rsx_d3d12_target* from) { return rsx_d3d12_readback_copy(&readback, &commands, slot, from); }
	void back_kick() { run(); }

	const void* back_begin(u32 slot, bool wait, u32* row_pitch, const u8** stencil, u32* stencil_pitch)
	{
		if (wait)
		{
			const UINT64 value = readback.readback_slots[slot].slot_value;
			if (value > commands.commands_value)
			{
				run();
			}

			if (value > commands.commands_value)
			{
				// The list was not taken
				return nullptr;
			}

			rsx_d3d12_commands_wait(&commands, value);
		}

		const void* texels = rsx_d3d12_readback_texels(&readback, &commands, slot, row_pitch);
		if (const auto& from = readback.readback_slots[slot]; texels && from.slot_stencil)
		{
			*stencil = static_cast<const u8*>(texels) + from.slot_stencil;
			*stencil_pitch = from.slot_stencil_pitch;
		}

		return texels;
	}

	void back_end(u32) {}

	bool back_done(u32 slot) { return rsx_d3d12_commands_done(&commands, readback.readback_slots[slot].slot_value); }

	bool back_later(u32 slot, rsx_guest_later_t& later)
	{
		UINT64 value = 0;
		if (later.later_fence && later.later_value >= readback.readback_slots[slot].slot_value)
		{
			return true;
		}

		ID3D12Fence* fence = rsx_d3d12_readback_fence(&readback, &commands, slot, &value);
		if (!fence)
		{
			return false;
		}

		back_later_drop(later);
		later = { &rsx_d3d12_readback_wait, fence, value };
		return true;
	}

	static void back_later_drop(rsx_guest_later_t& later)
	{
		if (later.later_fence)
		{
			static_cast<ID3D12Fence*>(later.later_fence)->Release();
		}
		later = {};
	}

	void image_draw(rsx_d3d12_target* from, rsx_d3d12_target* to, u32 to_x, u32 to_y, const rsx_image_region& region, bool interpolate)
	{
		image_draw(from, to, d3d_image_rect<D3D12_RECT>(to_x, to_y, region, to->target_scale), region, interpolate);
	}

	// Into that part of to's own texels
	void image_draw(rsx_d3d12_target* from, rsx_d3d12_target* to, const RECT& part, const rsx_image_region& region, bool interpolate)
	{
		const D3D12_RESOURCE_STATES to_was = to->target_state;
		rsx_d3d12_target_state(&commands, to, D3D12_RESOURCE_STATE_RENDER_TARGET);
		image_pass(from, to->target_view, part, region, interpolate, false, 8, to->target_format);
		rsx_d3d12_target_state(&commands, to, to_was);
	}

	rsx_d3d12_target* image_make_depth(u32 address, u32 width, u32 height, rsx_d3d12_target* keep, bool unscaled = false)
	{
		set_targets_valid = false;
		targets.targets_unscaled = unscaled;
		auto* made = rsx_d3d12_targets_depth_make(&targets, &commands, address, width, height, keep);
		targets.targets_unscaled = false;
		return made;
	}

	void image_clear_depth(rsx_d3d12_target* to, f32 depth = 1.f, u8 stencil = 255)
	{
		rsx_d3d12_target_state(&commands, to, D3D12_RESOURCE_STATE_DEPTH_WRITE);
		commands.commands_list->ClearDepthStencilView(to->target_view, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, depth, stencil, 0, nullptr);
	}

	// The nearest texel always: between two depths there is nothing. From
	// depth or from colour, and the stencil with it
	void image_draw_depth(rsx_d3d12_target* from, rsx_d3d12_target* to, u32 to_x, u32 to_y, const rsx_image_region& region)
	{
		image_draw_depth(from, to, d3d_image_rect<D3D12_RECT>(to_x, to_y, region, to->target_scale), region);
	}

	void image_draw_depth(rsx_d3d12_target* from, rsx_d3d12_target* to, const RECT& part, const rsx_image_region& region)
	{
		const D3D12_RESOURCE_STATES to_was = to->target_state;
		rsx_d3d12_target_state(&commands, to, D3D12_RESOURCE_STATE_DEPTH_WRITE);
		for (u32 bit = 9; bit--;)
		{
			image_pass(from, to->target_view, part, region, false, true, bit);
		}
		rsx_d3d12_target_state(&commands, to, to_was);
	}

	// A buffer of another format than the frame's, drawn into the frame: to
	// is in to_state and is left in it; it is of width by height at the scale
	// percent
	void image_show(u32 address, ID3D12Resource* to, D3D12_CPU_DESCRIPTOR_HANDLE target, D3D12_RESOURCE_STATES to_state, u32 width, u32 height, u32 percent)
	{
		rsx_image_region region{};
		auto* drawn = rsx_d3d12_targets_colour_at(&targets, address);

		if (drawn && image_ready() && d3d_image_shown(*drawn, width, height, region))
		{
			rsx_d3d12_commands_transition(&commands, to, to_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
			image_pass(drawn, target, d3d_image_rect<D3D12_RECT>(0, 0, region, percent), region, false);
			rsx_d3d12_commands_transition(&commands, to, D3D12_RESOURCE_STATE_RENDER_TARGET, to_state);
		}
	}

	// target: of to_format and a render target already,
	// or a depth buffer that is written to already. bit: of the stencil, or
	// 8 for the depth
	void image_pass(rsx_d3d12_target* from, D3D12_CPU_DESCRIPTOR_HANDLE target, const D3D12_RECT& scissor, const rsx_image_region& region, bool interpolate, bool into_depth = false, u32 bit = 8, DXGI_FORMAT to_format = RSX_D3D12_TARGET_COLOUR_FORMAT)
	{
		auto* list = commands.commands_list;
		const D3D12_RESOURCE_STATES from_was = from->target_state;
		const D3D12_VIEWPORT viewport{ static_cast<f32>(scissor.left), static_cast<f32>(scissor.top),
			static_cast<f32>(scissor.right - scissor.left), static_cast<f32>(scissor.bottom - scissor.top), bit < 8 ? bit / 8.f : 0.f, bit < 8 ? bit / 8.f : 1.f };
		f32 words[4];
		d3d_image_words(region, from->target_width, from->target_height, words);

		rsx_d3d12_target_state(&commands, from, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		list->OMSetRenderTargets(into_depth ? 0 : 1, into_depth ? nullptr : &target, FALSE, into_depth ? &target : nullptr);
		list->RSSetViewports(1, &viewport);
		list->RSSetScissorRects(1, &scissor);
		if (into_depth)
		{
			list->OMSetStencilRef(bit < 8 ? 0xFF : 0);
		}

		const bool from_depth = from->target_is_depth;
		const D3D12_CPU_DESCRIPTOR_HANDLE views[2] = { bit < 8 && from_depth ? from->target_stencil_view : from->target_read_view, from->target_stencil_view };
		// Depth of 16 bits is one channel of them as it is read
		const bool as_colour = from_depth && !into_depth && to_format != DXGI_FORMAT_R16_UNORM;
		own_draw(into_depth ? image_depth_pipelines[from_depth ? 0 : 1][bit] : as_colour ? image_colour_pipeline : image_into(to_format),
			as_colour ? 2 : 1, views, d3d_image_sampler(interpolate), words);
		rsx_d3d12_target_state(&commands, from, from_was);
	}

	// The copies of a frame whose scene is of another size than its
	// picture: drawn, each pixel of the picture from the scene's pixel it
	// is over
	bool upscaler_scaled(int slot, rsx_d3d12_target* depth, u32 width, u32 height, ID3D12Resource** motion_out, ID3D12Resource** depth_out)
	{
		auto* list = commands.commands_list;
		D3D12_CPU_DESCRIPTOR_HANDLE motion_read{};
		const D3D12_RESOURCE_STATES was = depth ? depth->target_state : D3D12_RESOURCE_STATE_COMMON;

		if (!upscaler_scale_pipeline || !list ||
			!rsx_d3d12_upscaler_scaled_begin(&upscaler, &commands, static_cast<unsigned>(slot), depth, width, height, &motion_read))
		{
			return false;
		}

		// Its two textures, and for each the sampler that takes the nearest
		// texel and none past the edge
		const D3D12_CPU_DESCRIPTOR_HANDLE views[2] = { motion_read, depth->target_read_view };
		const bool drawn = own_draw(upscaler_scale_pipeline, 2, views, d3d_image_sampler(false), nullptr);

		rsx_d3d12_upscaler_scaled_end(&upscaler, &commands, static_cast<unsigned>(slot), depth, was, motion_out, depth_out);
		return drawn;
	}

	// What the frontend is told of a frame's copies
	static void upscaler_inputs(retro_hw_upscaler_inputs& inputs, ID3D12Resource* motion, ID3D12Resource* depth, u32 depth_format, u32 width, u32 height)
	{
		inputs.motion_vectors.image = reinterpret_cast<uptr>(motion);
		inputs.motion_vectors.format = RSX_D3D12_UPSCALER_MOTION_FORMAT;
		inputs.motion_vectors.state = RSX_D3D12_UPSCALER_STATE;
		inputs.motion_vectors.width = width;
		inputs.motion_vectors.height = height;
		inputs.depth.image = reinterpret_cast<uptr>(depth);
		inputs.depth.format = depth_format;
		inputs.depth.state = RSX_D3D12_UPSCALER_STATE;
		inputs.depth.width = width;
		inputs.depth.height = height;
		// The programs write how far a place has moved as parts of the
		// picture, from -1 to 1 with y up
		inputs.mv_scale_x = 0.5f * static_cast<f32>(width);
		inputs.mv_scale_y = -0.5f * static_cast<f32>(height);
		inputs.pre_exposure = 1.f;
		inputs.exposure_scale = 1.f;
	}

	// The game's frame has ended, and a buffer is to be shown: what a
	// temporal upscaler takes beside the picture is taken here, before the
	// next frame draws to the same depth buffer, and the next frame is set
	// up for what the frontend asks.
	void upscaler_frame_end(u32 buffer)
	{
		static_assert(LR_UPSCALER_HELD == RSX_D3D12_UPSCALER_HELD);

		// (the picture is taken to be of the size of the one before: where
		// it is not, it is shown as it is)
		const u32 width = upscaler_shown_width;
		const u32 height = upscaler_shown_height;
		const u32 held = lr_upscaler_hold(upscaler_held, buffer);
		const bool moved = shifted_drawn;
		shifted_drawn = false;

		if (upscaler_on && upscaler.upscaler_motion && width && height)
		{
			ID3D12Resource* motion = nullptr;
			ID3D12Resource* depth = nullptr;
			const int set = static_cast<int>(RSX_D3D12_UPSCALER_SLOTS + held);
			const u32 scene_width = upscaler.upscaler_width;
			const u32 scene_height = upscaler.upscaler_height;
			const bool same_size = scene_width == width && scene_height == height;
			auto* depth_buffer = rsx_d3d12_targets_depth_at(&targets, motion_depth);

			const bool scene_drawn = upscaler.upscaler_drawn;
			const bool scene = same_size
				? rsx_d3d12_upscaler_frame(&upscaler, &commands, static_cast<unsigned>(set), depth_buffer, &motion, &depth)
				: upscaler_scaled(set, depth_buffer, width, height, &motion, &depth);

			// A frame without a scene - a menu, a title - is handed over too,
			// as one that is far away and has not moved: shown without
			// upscaling it would be of another sharpness than the frames
			// around it. Not one with a scene whose motion is not known.
			if (scene || (!scene_drawn && !unseen && rsx_d3d12_upscaler_still(&upscaler, &commands, static_cast<unsigned>(set), width, height, &motion, &depth)))
			{
				const bool copied = scene && same_size;
				auto& inputs = upscaler_held[held].held_inputs;
				upscaler_inputs(inputs, motion, depth, copied ? u32{RSX_D3D12_TARGET_DEPTH_READ} : u32{RSX_D3D12_UPSCALER_DEPTH_FORMAT}, width, height);
				// The frame was moved by a part of a pixel of the scene's:
				// as a part of a pixel of the picture's. One nothing was
				// moved in was not.
				inputs.jitter_x = moved ? jitter_pixels[0] * static_cast<f32>(width) / static_cast<f32>(scene_width) : 0.f;
				inputs.jitter_y = moved ? jitter_pixels[1] * static_cast<f32>(height) / static_cast<f32>(scene_height) : 0.f;
			}
		}

		retro_hw_upscaler_request request{};
		bool on = upscaler_ready && width && height && lr_upscaler_wanted(&request) && lr_upscaler_takes(&request, width, height);

		// The size the scene is drawn at: the one the motion buffer has
		// while most of the frame's draws of the scene were of it; another
		// when more of them were of that one - of the picture's
		// proportions more or less, which the buffers a game draws shadows
		// or reflections into are mostly not; the picture's own before any
		// draw has been seen
		u32 scene_width = upscaler.upscaler_motion ? upscaler.upscaler_width : width;
		u32 scene_height = upscaler.upscaler_motion ? upscaler.upscaler_height : height;
		u32 scene_draws = motion_draws;

		if (on)
		{
			for (const auto& size : scene_sizes)
			{
				if (size.draws > scene_draws && size.width && size.height)
				{
					const f32 proportion = (static_cast<f32>(size.width) * static_cast<f32>(height)) /
						(static_cast<f32>(size.height) * static_cast<f32>(width));

					if (proportion > 0.7f && proportion < 1.4f)
					{
						scene_width = size.width;
						scene_height = size.height;
						scene_draws = size.draws;
					}
				}
			}
		}

		for (auto& size : scene_sizes)
		{
			size = {};
		}

		motion_draws = 0;
		const bool was_unseen = unseen;
		unseen = false;
		on = on && rsx_d3d12_upscaler_size(&upscaler, &commands, scene_width, scene_height);

		if (on && !upscaler_on)
		{
			rsx_draw_history_reset(&history);
		}

		upscaler_on = on;
		motion_depth = 0;
		motion_before = nullptr;

		jitter_pixels[0] = jitter_pixels[1] = 0.f;

		if (on)
		{
			rsx_draw_history_next(&history);
		}

		// (a scene whose motion is not known is not handed over, and is not
		// moved)
		if (on && !was_unseen)
		{
			lr_upscaler_jitter(++upscaler_frame, width, request.output_width, &jitter_pixels[0], &jitter_pixels[1]);
		}

		// The level of detail the picture's enlargement calls for, as the
		// upscaler interface has it: log2(drawn / shown) - 1, in quarters
		// so that the samplers are few
		mip_bias = 0.f;

		if (on && request.output_width)
		{
			mip_bias = std::log2(static_cast<f32>(scene_width) / static_cast<f32>(request.output_width)) - 1.f;
			mip_bias = std::clamp(std::round(mip_bias * 4.f) / 4.f, -3.f, 0.f);
		}

		// The viewport is set again with it
		shifted = false;
		set_targets_valid = false;
	}

	// A frame's picture is in a slot: what was taken where it ended goes
	// with it.
	// drawn: the picture is one that was drawn here
	void upscaler_flip(int slot, u32 buffer, u32 width, u32 height, bool drawn)
	{
		const int held = lr_upscaler_take(upscaler_held, buffer);
		auto* inputs = held < 0 ? nullptr : &upscaler_held[held].held_inputs;

		if (drawn && inputs && inputs->motion_vectors.image &&
			inputs->motion_vectors.width == width && inputs->motion_vectors.height == height)
		{
			inputs->flags = upscaler_reset ? unsigned{RETRO_HW_UPSCALER_RESET} : 0u;
			rsx_d3d12_upscaler_shown(&upscaler, static_cast<unsigned>(slot), static_cast<unsigned>(held));
			lr_upscaler_slot_inputs(slot, inputs);
			upscaler_reset = false;
		}
		else if (ID3D12Resource *motion = nullptr, *depth = nullptr; drawn && held < 0 && upscaler_on && width == upscaler_shown_width && height == upscaler_shown_height &&
			rsx_d3d12_upscaler_still(&upscaler, &commands, static_cast<unsigned>(slot), width, height, &motion, &depth))
		{
			// The same picture again, for what the emulator shows over it:
			// nothing has moved
			retro_hw_upscaler_inputs again{};
			upscaler_inputs(again, motion, depth, RSX_D3D12_UPSCALER_DEPTH_FORMAT, width, height);
			again.flags = upscaler_reset ? unsigned{RETRO_HW_UPSCALER_RESET} : 0u;
			lr_upscaler_slot_inputs(slot, &again);
			upscaler_reset = false;
		}
		else
		{
			// Shown as it is; the upscaler's frames before it are then
			// nothing to the next it takes
			lr_upscaler_slot_inputs(slot, nullptr);
			upscaler_reset = true;
		}

		upscaler_shown_width = width;
		upscaler_shown_height = height;
	}

	// The open list to the queue, and the next one open with nothing told
	UINT64 run()
	{
		rsx_d3d12_queries_list_ends(&queries, &commands);
		const UINT64 value = rsx_d3d12_commands_run(&commands);
		fresh = true;
		list_draws = 0;
		return value;
	}

	// The list a frame ends with
	void run_frame()
	{
		frames_run_oldest = frames_run[frames_run_at];
		frames_run[frames_run_at] = run();
		frames_run_at = (frames_run_at + 1) % d3d12_frames_behind;
	}

	// The GPU further behind than it can be is waited for, which one that
	// keeps up never is. The frame is the frontend's before that: it can show
	// it once it is drawn, whatever this thread waits for.
	void run_frame_wait()
	{
		rsx_d3d12_commands_wait(&commands, frames_run_oldest);
	}

	// A block of a heap's. With every page still the GPU's to read, the
	// open list is run and the queue waited for - which no frame comes to
	// that the GPU keeps up with.
	void* alloc(rsx_d3d12_heap& heap, u32 size, u32 align, u32* offset)
	{
		void* mapping = rsx_d3d12_heap_alloc(&heap, &commands, size, align, offset);
		if (!mapping && size <= heap.heap_size && commands.commands_list)
		{
			rsx_d3d12_commands_wait(&commands, run());
			if (commands.commands_list)
			{
				mapping = rsx_d3d12_heap_alloc(&heap, &commands, size, align, offset);
			}
		}

		return mapping;
	}

	// ---- the overlays (d3d_draw_overlay) ----

	ID3D12PipelineState* overlay_pipelines[2]{};   // of triangles, of lines
	rsx_d3d12_picture overlay_none[2]{};           // read where a draw has no picture: one, and an array
	D3D12_CPU_DESCRIPTOR_HANDLE overlay_target{};
	u32 overlay_width = 0;
	u32 overlay_height = 0;
	d3d_overlay_pictures<rsx_d3d12_picture> overlay_pictures;
	std::vector<vertex> overlay_list;

	bool overlay_picture_make(rsx_d3d12_picture& picture, u32 width, u32 height, u32 layers, bool array, bool font, const void* texels)
	{
		return rsx_d3d12_picture_make(&picture, &commands, width, height, layers, array, font ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM, texels);
	}

	void overlay_picture_free(rsx_d3d12_picture& picture)
	{
		rsx_d3d12_picture_free(&picture, &commands);
	}

	void overlay_forget(u32 owner)
	{
		for (usz i = 0; i < overlay_pictures.entries.size();)
		{
			auto& entry = overlay_pictures.entries[i];
			if (entry.owner != owner)
			{
				i++;
				continue;
			}
			overlay_picture_free(entry.picture);
			entry = overlay_pictures.entries.back();
			overlay_pictures.entries.pop_back();
		}
	}

	void overlay_init()
	{
		rsx_d3d12_pipeline_key key;
		std::memset(&key, 0, sizeof(key));
		const u8* bytes = nullptr;
		usz size = 0;
		bool lent = false;
		std::vector<u8> vertex_bytes;

		if (d3d_bytecode('V', s_overlay_vertex_text, ::glsl::glsl_vertex_program, ::glsl::glsl_bytecode_dxil, bytes, size, key.pipeline_vertex, lent))
		{
			// the compiler's until it compiles again
			vertex_bytes.assign(bytes, bytes + size);
		}

		if (!vertex_bytes.empty() &&
			d3d_bytecode('F', d3d_overlay_fragment_text(), ::glsl::glsl_fragment_program, ::glsl::glsl_bytecode_dxil, bytes, size, key.pipeline_fragment, lent))
		{
			key.pipeline_blend = d3d_overlay_blend();
			key.pipeline_formats[0] = u32{RSX_D3D12_TARGET_COLOUR_FORMAT};
			key.pipeline_depth_format = u32{DXGI_FORMAT_UNKNOWN};
			key.pipeline_samples = 1;
			key.pipeline_topology = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
			overlay_pipelines[0] = rsx_d3d12_pipeline(&pipelines, &key, vertex_bytes.data(), vertex_bytes.size(), bytes, size);
			key.pipeline_topology = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
			overlay_pipelines[1] = rsx_d3d12_pipeline(&pipelines, &key, vertex_bytes.data(), vertex_bytes.size(), bytes, size);
		}

		if (!overlay_pipelines[0] || !overlay_pipelines[1] ||
			!overlay_picture_make(overlay_none[0], 1, 1, 1, false, false, nullptr) || !overlay_picture_make(overlay_none[1], 1, 1, 1, true, true, nullptr))
		{
			rsx_log.error("Direct3D 12: the program for the emulator's own messages could not be made; they are not shown");
			return;
		}

		d3d_overlays_init(*this);
	}

	// With the queue idle
	void overlay_free()
	{
		for (auto& entry : overlay_pictures.entries)
		{
			rsx_d3d12_picture_free(&entry.picture, nullptr);
		}
		overlay_pictures.entries.clear();
		rsx_d3d12_picture_free(&overlay_none[0], nullptr);
		rsx_d3d12_picture_free(&overlay_none[1], nullptr);
	}

	void overlay_set()
	{
		const D3D12_VIEWPORT viewport{ 0.f, 0.f, static_cast<f32>(overlay_width), static_cast<f32>(overlay_height), 0.f, 1.f };
		const D3D12_RECT all{ 0, 0, static_cast<LONG>(overlay_width), static_cast<LONG>(overlay_height) };
		auto* list = commands.commands_list;
		list->OMSetRenderTargets(1, &overlay_target, FALSE, nullptr);
		list->RSSetViewports(1, &viewport);
		list->RSSetScissorRects(1, &all);
	}

	bool overlay_begin(u32 width, u32 height)
	{
		if (!overlay_pipelines[0] || !overlay_pipelines[1] || !overlay_none[1].picture_texture || !commands.commands_list)
		{
			return false;
		}

		overlay_width = width;
		overlay_height = height;
		overlay_set();
		return true;
	}

	bool overlay_draw(const d3d_overlay_vertex_block& vertex_block, const d3d_overlay_fragment_block& fragment_block,
		const vertex* corners, u32 count, u32 vertices, bool lines, const rsx_d3d12_picture* flat, const rsx_d3d12_picture* deep)
	{
		static_assert(sizeof(vertex_block) <= RSX_D3D12_HEAP_CONSTANTS_ALIGN && sizeof(fragment_block) <= RSX_D3D12_HEAP_CONSTANTS_ALIGN);
		constexpr u32 step = RSX_D3D12_HEAP_CONSTANTS_ALIGN;
		u32 at = 0;
		u8* const to = static_cast<u8*>(alloc(constants, step * 2 + count * 16, step, &at));
		if (!to)
		{
			return false;
		}

		if (fresh)
		{
			// The list was run for the room
			overlay_set();
		}

		std::memcpy(to, &vertex_block, sizeof(vertex_block));
		std::memcpy(to + step, &fragment_block, sizeof(fragment_block));
		std::memcpy(to + step * 2, corners, usz{count} * 16);

		own_geometry geometry{};
		geometry.vertex_block = rsx_d3d12_heap_address(&constants, at);
		geometry.fragment_block = geometry.vertex_block + step;
		geometry.vertex_corners = geometry.vertex_block + step * 2;
		geometry.vertices = vertices;
		geometry.lines = lines;
		const D3D12_CPU_DESCRIPTOR_HANDLE views[2] = { (flat ? *flat : overlay_none[0]).picture_view, (deep ? *deep : overlay_none[1]).picture_view };
		return own_draw(overlay_pipelines[lines ? 1 : 0], 2, views, d3d_image_sampler(true), nullptr, &geometry);
	}

	void overlay_end()
	{
	}

	// ---- what D3DGSRender asks of a renderer's draw_state ----

	using texture_type = rsx_d3d12_texture;
	using target_type = rsx_d3d12_target;
	using sampled_type = d3d12_sampled_texture;

	target_type* target_colour_at(u32 address) { return rsx_d3d12_targets_colour_at(&targets, address); }
	target_type* target_depth_at(u32 address) { return rsx_d3d12_targets_depth_at(&targets, address); }

	texture_type* texture_find(const rsx_d3d11_texture_key& key)
	{
		return rsx_d3d12_textures_find(&textures, &key);
	}

	texture_type* texture_add(const rsx_d3d11_texture_key& key, const rsx_d3d11_texture_format& format)
	{
		return rsx_d3d12_textures_add(&textures, &commands, &key, format.format_dxgi, format.format_view_dxgi);
	}

	void texture_copy_out(texture_type* texture, u32 level, u32 layer, target_type* to)
	{
		const auto was = to->target_state;
		rsx_d3d12_target_state(&commands, to, D3D12_RESOURCE_STATE_COPY_DEST);
		rsx_d3d12_texture_copy_out(&commands, texture, level, layer, to->target_texture);
		rsx_d3d12_target_state(&commands, to, was);
	}

	// Room for two more textures: adding the second does not empty the
	// table the first is in
	void textures_room()
	{
		rsx_d3d12_textures_room(&textures, &commands, 2);
	}

	void texture_copy(texture_type* texture, u32 level, u32 layer, u32 x, u32 y, u32 z, target_type* from, u32 from_x, u32 from_y, u32 width, u32 height)
	{
		const auto was = from->target_state;
		rsx_d3d12_target_state(&commands, from, D3D12_RESOURCE_STATE_COPY_SOURCE);
		rsx_d3d12_texture_copy(&commands, texture, level, layer, x, y, z, from->target_texture, from_x, from_y, width, height);
		rsx_d3d12_target_state(&commands, from, was);
	}

	// Where a level's texels are decoded to, in rows *row_pitch apart: the
	// memory the GPU copies them from, so that they are copied by nobody
	// else. With every page of it still the GPU's, the open list is run
	// and the queue waited for.
	void* texture_level_begin(texture_type* texture, u32 level, u32 layer, u32, u32 natural_rows, u32 depth, bool fixed, u32* row_pitch)
	{
		bool retry = false;
		u32 rows = 0;
		level_mapping = rsx_d3d12_texture_level(&textures, &commands, texture, level, layer, row_pitch, &rows, &retry);
		if (!level_mapping && retry)
		{
			rsx_d3d12_commands_wait(&commands, run());
			level_mapping = rsx_d3d12_texture_level(&textures, &commands, texture, level, layer, row_pitch, &rows, &retry);
		}

		if (!level_mapping)
		{
			return nullptr;
		}

		if (rows < natural_rows)
		{
			// Direct3D has the level smaller than the console does
			rsx_d3d12_texture_level_cancel(&textures);
			level_mapping = nullptr;
			return nullptr;
		}

		if (fixed)
		{
			const usz level_size = usz{*row_pitch} * natural_rows * depth;
			if (texels.size() < level_size + 8)
			{
				texels.resize(level_size + 8);
			}

			return texels.data();
		}

		return level_mapping;
	}

	void texture_level_end(texture_type* texture, u32, u32, void* data, u32 row_pitch, u32 rows, u32 depth, u8 fix)
	{
		if (data != level_mapping)
		{
			// The one copy, with what the format has done to its texels
			rsx_d3d11_texel_copy(level_mapping, data, usz{row_pitch} * rows * depth, fix);
		}

		rsx_d3d12_texture_level_done(&textures, &commands, texture);
		level_mapping = nullptr;
	}

	// Where to write a frame the game made in memory itself (with
	// rsx_d3d12_frame_end after it); nullptr for no room
	void* frame_begin(u32 width, u32 height, u32* row_pitch, u32* offset)
	{
		bool retry = false;
		void* to = rsx_d3d12_frame_begin(&textures, &commands, width, height, row_pitch, offset, &retry);
		if (!to && retry)
		{
			rsx_d3d12_commands_wait(&commands, run());
			to = rsx_d3d12_frame_begin(&textures, &commands, width, height, row_pitch, offset, &retry);
		}

		return to;
	}

	void texture_done(texture_type* texture)
	{
		rsx_d3d12_texture_read(&commands, texture);
	}

	void sampled_clear(sampled_type* sampled)
	{
		sampled->view = {};
		sampled->sampler = {};
		sampled->texture = nullptr;
		sampled->surface = nullptr;
		sampled->serial = 0;
	}

	void sampled_set(sampled_type* sampled, texture_type* texture, target_type* surface, const rsx_d3d11_sampler_key& sampler)
	{
		sampled->view = surface ? surface->target_read_view : texture->texture_view;
		sampled->serial = surface ? surface->target_made : texture->texture_made;
		sampled->surface = surface;
		sampled->texture = surface ? nullptr : texture;
		sampled->sampler = rsx_d3d12_sampler(&textures, &sampler);
	}

	// The blocks are all on one heap, which goes on in another page when
	// one is full: the blocks written before are then in a page that is
	// given up, and all of them are written again
	void env_begin()
	{
		env_epoch = constants.heap_epoch;
	}

	bool env_again()
	{
		return env_epoch != constants.heap_epoch;
	}

	bool env_gone(d3d_env kind)
	{
		return env_blocks[static_cast<u32>(kind)].epoch != constants.heap_epoch;
	}

	void* env_alloc(d3d_env kind, u32 size)
	{
		auto& block = env_blocks[static_cast<u32>(kind)];
		void* mapping = alloc(constants, size, RSX_D3D12_HEAP_CONSTANTS_ALIGN, &block.offset);
		if (mapping)
		{
			block.epoch = constants.heap_epoch;
		}

		return mapping;
	}

	bool stipple_gone() const
	{
		return stipple_block.epoch != stipple.heap_epoch;
	}

	void* stipple_alloc()
	{
		// 128 bytes at a time and nothing else: its place is a whole number
		// of the pattern's rows
		void* mapping = alloc(stipple, 128, 16, &stipple_block.offset);
		if (mapping)
		{
			stipple_block.epoch = stipple.heap_epoch;
		}

		return mapping;
	}

	D3D12_GPU_VIRTUAL_ADDRESS env_address(d3d_env kind) const
	{
		const auto& block = env_blocks[static_cast<u32>(kind)];
		return block.epoch == constants.heap_epoch ? rsx_d3d12_heap_address(&constants, block.offset) : 0;
	}

	// The blocks written: each at the register its program names it by
	void env_bind(u32 vertex_constants_bytes, u32 fragment_constants_bytes)
	{
		const auto& vp = *vertex_program;
		const auto& fp = *fragment_program;

		std::memset(want_vs_constants, 0, sizeof(want_vs_constants));
		std::memset(want_ps_constants, 0, sizeof(want_ps_constants));

		const auto want = [](D3D12_GPU_VIRTUAL_ADDRESS* registers, u32 count, u32 at, D3D12_GPU_VIRTUAL_ADDRESS address)
		{
			if (at < count)
			{
				registers[at] = address;
			}
		};

		want(want_vs_constants, RSX_D3D12_BIND_VS_CONSTANTS, vp.binding_table.context_buffer_location, env_address(d3d_env::vertex_env));

		if (vp.binding_table.cbuf_location != umax && vertex_constants_bytes)
		{
			want(want_vs_constants, RSX_D3D12_BIND_VS_CONSTANTS, vp.binding_table.cbuf_location, env_address(d3d_env::vertex_constants));
		}

		if (motion_now)
		{
			want(want_vs_constants, RSX_D3D12_BIND_VS_CONSTANTS, vp.binding_table.upscaler_before_location, env_address(d3d_env::vertex_before));
		}

		want(want_ps_constants, RSX_D3D12_BIND_PS_CONSTANTS, fp.binding_table.context_buffer_location, env_address(d3d_env::fragment_env));

		if (fp.binding_table.cbuf_location != umax && fragment_constants_bytes)
		{
			want(want_ps_constants, RSX_D3D12_BIND_PS_CONSTANTS, fp.binding_table.cbuf_location, env_address(d3d_env::fragment_constants));
		}

		want(want_ps_constants, RSX_D3D12_BIND_PS_CONSTANTS, fp.binding_table.tex_param_location, env_address(d3d_env::texture_params));

		// the push block is not a buffer here
		want_vs_constants[RSX_D3D12_ROOT_VS_DRAW - RSX_D3D12_ROOT_VS_CONSTANTS] = 0;
	}

	void* indices_alloc(u32 bytes, u32* offset)
	{
		return alloc(indices, bytes, 256, offset);
	}

	void* attributes_alloc(u32 bytes, u32* offset)
	{
		return alloc(attributes, bytes, 256, offset);
	}

	u32 attributes_epoch() const
	{
		return attributes.heap_epoch;
	}

	// The draw's parameters: one block of the heap's, which holds nothing
	// else, so that its place in a page is a whole number of them
	d3d_draw_parameters* parameters_alloc()
	{
		return static_cast<d3d_draw_parameters*>(alloc(parameters, 168u, 8, &parameters_offset));
	}

	// What an instanced draw's program reads: see d3d_load_instances
	void* instance_lookup_alloc(u32 bytes)
	{
		return alloc(instance_lookup, bytes, 16, &instance_lookup_offset);
	}

	void* instance_constants_alloc(u32 bytes)
	{
		return alloc(instance_constants, bytes, 16, &instance_constants_offset);
	}

	// The words that say which parameters, and where a wide draw's list is:
	// they go in the list with the draw
	u32* draw_index_alloc()
	{
		return draw_words;
	}

	// The tables, written again when what they are of is another thing or
	// elsewhere. The vertex program's: its streams (the vertex data twice,
	// then the parameters), each a view of all of its heap's page - where
	// in it a draw's are, the program is told. The fragment program's: its
	// textures, each in the register of its number with its sampler in the
	// same, and the stipple pattern, a view of its page. Every other place
	// holds a descriptor of nothing or a sampler that does nothing: on
	// some hardware a table has none left unwritten.
	bool tables_write()
	{
		const u32 streams = vertex_program->binding_table.vertex_buffers_location;
		const u32 stipple_at = fragment_program->binding_table.polygon_stipple_params_location;
		ID3D12Resource* attributes_page = rsx_d3d12_heap_page(&attributes);
		ID3D12Resource* parameters_page = rsx_d3d12_heap_page(&parameters);
		ID3D12Resource* stipple_page = rsx_d3d12_heap_page(&stipple);

		if (streams + 3 > RSX_D3D12_BIND_VS_VIEWS)
		{
			return false;
		}

		// An instanced draw's two buffers, for a program that reads them
		const u32 lookup_at = vertex_program->binding_table.instanced_lut_buffer_location;
		const u32 constants_at = vertex_program->binding_table.instanced_cbuf_location;
		ID3D12Resource* lookup_page = constants_at != umax ? rsx_d3d12_heap_page(&instance_lookup) : nullptr;
		ID3D12Resource* constants_page = constants_at != umax ? rsx_d3d12_heap_page(&instance_constants) : nullptr;

		const bool moved = !tables_valid || tables_epoch != bind.bind_epoch;

		bool vertex_changed = moved ||
			tables_attributes != attributes_page || tables_parameters != parameters_page || tables_streams != streams ||
			tables_instance_lookup != lookup_page || tables_instance_constants != constants_page || tables_instances_at != constants_at ||
			std::memcmp(tables_vertex_views, want_vertex_views, sizeof(tables_vertex_views)) ||
			std::memcmp(tables_vertex_serials, want_vertex_serials, sizeof(tables_vertex_serials));

		bool fragment_changed = moved ||
			tables_stipple != stipple_page || tables_stipple_at != stipple_at ||
			std::memcmp(tables_views, want_views, sizeof(tables_views)) ||
			std::memcmp(tables_serials, want_serials, sizeof(tables_serials));

		// The samplers are tables of their own: a draw that changes its
		// textures has mostly those of the draw before
		const bool samplers_moved = moved || tables_samplers_epoch != textures.textures_samplers_epoch;
		bool vertex_samplers_changed = samplers_moved || std::memcmp(tables_vertex_samplers, want_vertex_samplers, sizeof(tables_vertex_samplers));
		bool fragment_samplers_changed = samplers_moved || std::memcmp(tables_samplers, want_samplers, sizeof(tables_samplers));

		if (!vertex_changed && !fragment_changed && !vertex_samplers_changed && !fragment_samplers_changed)
		{
			return true;
		}

		D3D12_SHADER_RESOURCE_VIEW_DESC texels_view{};
		texels_view.Format = DXGI_FORMAT_R8_UINT;
		texels_view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
		texels_view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		texels_view.Buffer.NumElements = attributes.heap_size;

		D3D12_SHADER_RESOURCE_VIEW_DESC words{};
		words.Format = DXGI_FORMAT_R32_TYPELESS;
		words.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
		words.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		words.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;

		const SIZE_T view_step = bind.bind_views.ring_step;

		// A table's descriptors, each copied from where it is kept
		D3D12_CPU_DESCRIPTOR_HANDLE from[RSX_D3D12_BIND_PS_VIEWS];
		for (;;)
		{
			// Tables that go on in another page can take the list to
			// another heap, and those in the page before are only there
			// until the GPU is past this list: all are written again
			const u32 epoch = bind.bind_epoch;
			D3D12_CPU_DESCRIPTOR_HANDLE cpu;

			if (vertex_changed)
			{
				if (!rsx_d3d12_bind_views(&bind, &commands, RSX_D3D12_BIND_VS_VIEWS, &cpu, &vs_views))
				{
					return false;
				}

				for (u32 i = 0; i < RSX_D3D12_BIND_VS_VIEWS; ++i)
				{
					const D3D12_CPU_DESCRIPTOR_HANDLE at{cpu.ptr + view_step * i};

					if (i == streams || i == streams + 1)
					{
						device->CreateShaderResourceView(attributes_page, &texels_view, at);
					}
					else if (i == streams + 2)
					{
						words.Buffer.NumElements = parameters.heap_size / 4u;
						device->CreateShaderResourceView(parameters_page, &words, at);
					}
					else if (constants_page && i == lookup_at)
					{
						words.Buffer.NumElements = instance_lookup.heap_size / 4u;
						device->CreateShaderResourceView(lookup_page, &words, at);
					}
					else if (constants_page && i == constants_at)
					{
						words.Buffer.NumElements = instance_constants.heap_size / 4u;
						device->CreateShaderResourceView(constants_page, &words, at);
					}
					else
					{
						device->CopyDescriptorsSimple(1, at, want_vertex_views[i].ptr ? want_vertex_views[i] : textures.textures_no_view,
							D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
					}
				}

			}

			if (vertex_samplers_changed)
			{
				for (u32 i = 0; i < RSX_D3D12_BIND_VS_SAMPLERS; ++i)
				{
					from[i] = want_vertex_samplers[i].ptr ? want_vertex_samplers[i] : textures.textures_no_sampler;
				}

				if (!rsx_d3d12_bind_sampler_set(&bind, &commands, from, RSX_D3D12_BIND_VS_SAMPLERS, textures.textures_samplers_epoch, &vs_samplers))
				{
					return false;
				}
			}

			if (fragment_changed)
			{
				if (!rsx_d3d12_bind_views(&bind, &commands, RSX_D3D12_BIND_PS_VIEWS, &cpu, &ps_views))
				{
					return false;
				}

				for (u32 i = 0; i < RSX_D3D12_BIND_PS_VIEWS; ++i)
				{
					from[i] = (i < 16 && want_views[i].ptr) ? want_views[i] : textures.textures_no_view;
				}

				const UINT count = RSX_D3D12_BIND_PS_VIEWS;
				device->CopyDescriptors(1, &cpu, &count, count, from, nullptr, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

				if (stipple_at < RSX_D3D12_BIND_PS_VIEWS)
				{
					words.Buffer.NumElements = stipple.heap_size / 4u;
					device->CreateShaderResourceView(stipple_page, &words, D3D12_CPU_DESCRIPTOR_HANDLE{cpu.ptr + view_step * stipple_at});
				}

			}

			if (fragment_samplers_changed)
			{
				for (u32 i = 0; i < RSX_D3D12_BIND_PS_SAMPLERS; ++i)
				{
					from[i] = (i < 16 && want_samplers[i].ptr) ? want_samplers[i] : textures.textures_no_sampler;
				}

				if (!rsx_d3d12_bind_sampler_set(&bind, &commands, from, RSX_D3D12_BIND_PS_SAMPLERS, textures.textures_samplers_epoch, &ps_samplers))
				{
					return false;
				}
			}

			if (epoch == bind.bind_epoch)
			{
				break;
			}

			vertex_changed = vertex_samplers_changed = true;
			fragment_changed = fragment_samplers_changed = true;
		}

		tables_attributes = attributes_page;
		tables_parameters = parameters_page;
		tables_stipple = stipple_page;
		tables_streams = streams;
		tables_instance_lookup = lookup_page;
		tables_instance_constants = constants_page;
		tables_instances_at = constants_at;
		tables_stipple_at = stipple_at;
		// (a list in another heap has none of its tables)
		set_tables = set_tables && tables_epoch == bind.bind_epoch;
		tables_epoch = bind.bind_epoch;
		tables_samplers_epoch = textures.textures_samplers_epoch;
		std::memcpy(tables_views, want_views, sizeof(tables_views));
		std::memcpy(tables_serials, want_serials, sizeof(tables_serials));
		std::memcpy(tables_samplers, want_samplers, sizeof(tables_samplers));
		std::memcpy(tables_vertex_views, want_vertex_views, sizeof(tables_vertex_views));
		std::memcpy(tables_vertex_serials, want_vertex_serials, sizeof(tables_vertex_serials));
		std::memcpy(tables_vertex_samplers, want_vertex_samplers, sizeof(tables_vertex_samplers));
		tables_valid = true;
		return true;
	}

	// The key of a draw's pipeline: the state it is made in (want_key), and
	// how its vertices are drawn
	rsx_d3d12_pipeline_key pipeline_key(rsx::primitive_type primitive, bool wide, bool game_indices, bool index_short,
		D3D_PRIMITIVE_TOPOLOGY& topology) const
	{
		rsx_d3d12_pipeline_key key = want_key;
		topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
		key.pipeline_topology = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;

		if (!wide)
		{
			topology = d3d12_topology(primitive);

			switch (topology)
			{
			case D3D_PRIMITIVE_TOPOLOGY_POINTLIST:
				key.pipeline_topology = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
				break;
			case D3D_PRIMITIVE_TOPOLOGY_LINELIST:
			case D3D_PRIMITIVE_TOPOLOGY_LINESTRIP:
				key.pipeline_topology = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
				break;
			default:
				break;
			}

			// A strip of the game's own indices starts over at the index
			// of all ones, which is what the restart index was written as
			if (game_indices && (topology == D3D_PRIMITIVE_TOPOLOGY_LINESTRIP || topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP))
			{
				key.pipeline_strip_cut = index_short
					? D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFF
					: D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFFFFFF;
			}
		}

		return key;
	}

	// One this run did not have, made or being made: the next makes it
	// before the game draws
	void pipeline_keep(const rsx_d3d12_pipeline_key& key)
	{
		rsx_d3d12_pipeline_key state = key;
		state.pipeline_vertex = 0;
		state.pipeline_fragment = 0;
		kept_programs->store(state, *game_vertex_program, *game_fragment_program);
	}

	// The open list told all a draw is made with that it has not been told
	// yet. False when Direct3D makes no pipeline of the programs and the
	// state, or there is nothing to record in: not drawn.
	bool apply(const d3d_geometry& geometry)
	{
		auto* list = commands.commands_list;
		if (!list)
		{
			return false;
		}

		// The pipeline first: with none, nothing else is of use
		D3D_PRIMITIVE_TOPOLOGY topology;
		const rsx_d3d12_pipeline_key key = pipeline_key(geometry.primitive, geometry.wide != 0,
			geometry.indexed && geometry.game_indices, geometry.index_short, topology);

		if (!set_pipeline_valid || !set_pipeline || std::memcmp(&key, &set_key, sizeof(key)))
		{
			// One that is not there yet is made by the worker while the
			// game goes on, and what would be drawn with it is not drawn
			// until it is - as the Vulkan renderer does with Shader Mode
			// at one of its asynchronous settings. With the others the
			// draw waits for it here.
			// (or it was asked for before its programs were there, and is
			// being made by the names they had then)
			const bool early = pipelines.pipelines_early && [&]
			{
				rsx_d3d12_pipeline_key named = key;
				named.pipeline_vertex = vertex_program->early_name();
				named.pipeline_fragment = fragment_program->early_name();
				return rsx_d3d12_pipeline_early_pending(&pipelines, &named) && !rsx_d3d12_pipeline_there(&pipelines, &key);
			}();
			const u32 made = pipelines.pipelines_used;
			set_pipeline = early ? nullptr : pipelines_wait
				? rsx_d3d12_pipeline(&pipelines, &key,
					vertex_program->dxil, vertex_program->dxil_size,
					fragment_program->dxil, fragment_program->dxil_size)
				: rsx_d3d12_pipeline_async(&pipelines, &key,
					vertex_program->dxil, vertex_program->dxil_size,
					fragment_program->dxil, fragment_program->dxil_size);

			if (!early && pipelines.pipelines_used != made)
			{
				pipeline_keep(key);
			}
			set_key = key;
			set_pipeline_valid = true;
			fresh_pipeline = true;
		}

		if (!set_pipeline)
		{
			if (being_made())
			{
				frames_lack.skipped(targets);
			}

			if (pipelines.pipelines_refused != told_refused)
			{
				told_refused = pipelines.pipelines_refused;
				rsx_log.error("Direct3D 12: %u pipelines were refused by Direct3D; what is drawn with them is missing", told_refused);
			}
			return false;
		}

		// What the fragment program reads, as it is read: a buffer the
		// game drew to is one until here. A texture that went since the
		// draw's were found (the table of them emptied) is none.
		for (u32 i = 0; i < 16; ++i)
		{
			if (auto* surface = want_surfaces[i])
			{
				rsx_d3d12_target_state(&commands, surface, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
			}
			else if (auto* texture = want_textures[i])
			{
				if (texture->texture_resource && texture->texture_made == want_serials[i])
				{
					rsx_d3d12_texture_read(&commands, texture);
				}
				else
				{
					want_textures[i] = nullptr;
					want_views[i] = {};
					want_serials[i] = 0;
				}
			}
		}

		for (u32 i = 0; i < RSX_D3D12_BIND_VS_VIEWS; ++i)
		{
			if (auto* texture = want_vertex_textures[i])
			{
				if (texture->texture_resource && texture->texture_made == want_vertex_serials[i])
				{
					rsx_d3d12_texture_read(&commands, texture);
				}
				else
				{
					want_vertex_textures[i] = nullptr;
					want_vertex_views[i] = {};
					want_vertex_serials[i] = 0;
				}
			}
		}

		if (!tables_write())
		{
			return false;
		}

		// Writing the tables can have taken the list to other heaps, but
		// not to another list
		if (fresh)
		{
			rsx_d3d12_bind_begin(&bind, list);
			std::memset(set_vs_constants, 0, sizeof(set_vs_constants));
			std::memset(set_ps_constants, 0, sizeof(set_ps_constants));
			set_targets_valid = false;
			set_state_valid = false;
			set_tables = false;
			fresh_pipeline = true;
			fresh = false;
		}

		if (fresh_pipeline)
		{
			list->SetPipelineState(set_pipeline);
			fresh_pipeline = false;
		}

		u32 colours[4]{};
		for (u32 i = 0; i < targets.targets_now_colours_count; ++i)
		{
			colours[i] = targets.targets_now_colours[i]->target_made;
		}

		const u32 depth = targets.targets_now_depth ? targets.targets_now_depth->target_made : 0u;

		if (!set_targets_valid || std::memcmp(set_colours, colours, sizeof(colours)) || set_depth != depth ||
			set_extra != targets.targets_extra_view.ptr || set_shifted != shifted)
		{
			targets.targets_shift_x = shifted ? jitter_pixels[0] : 0.f;
			targets.targets_shift_y = shifted ? jitter_pixels[1] : 0.f;
			rsx_d3d12_targets_bind(&targets, &commands);
			std::memcpy(set_colours, colours, sizeof(colours));
			set_depth = depth;
			set_extra = targets.targets_extra_view.ptr;
			set_shifted = shifted;
			set_targets_valid = true;
		}

		// Those that are not the ones it has
		{
			static_assert(RSX_D3D12_ROOT_PS_SAMPLERS == RSX_D3D12_ROOT_VS_VIEWS + 3);
			const D3D12_GPU_DESCRIPTOR_HANDLE tables[4] = { vs_views, ps_views, vs_samplers, ps_samplers };

			for (u32 i = 0; i < 4; ++i)
			{
				if (!set_tables || set_tables_at[i].ptr != tables[i].ptr)
				{
					list->SetGraphicsRootDescriptorTable(RSX_D3D12_ROOT_VS_VIEWS + i, tables[i]);
					set_tables_at[i] = tables[i];
				}
			}

			set_tables = true;
		}

		for (u32 i = 0; i < RSX_D3D12_BIND_VS_CONSTANTS; ++i)
		{
			if (want_vs_constants[i] && want_vs_constants[i] != set_vs_constants[i])
			{
				list->SetGraphicsRootConstantBufferView(RSX_D3D12_ROOT_VS_CONSTANTS + i, want_vs_constants[i]);
				set_vs_constants[i] = want_vs_constants[i];
			}
		}

		for (u32 i = 0; i < RSX_D3D12_BIND_PS_CONSTANTS; ++i)
		{
			if (want_ps_constants[i] && want_ps_constants[i] != set_ps_constants[i])
			{
				list->SetGraphicsRootConstantBufferView(RSX_D3D12_ROOT_PS_CONSTANTS + i, want_ps_constants[i]);
				set_ps_constants[i] = want_ps_constants[i];
			}
		}

		if (!set_state_valid || std::memcmp(&want_scissor, &set_scissor, sizeof(set_scissor)))
		{
			list->RSSetScissorRects(1, &want_scissor);
			set_scissor = want_scissor;
		}

		if (!set_state_valid || std::memcmp(want_blend_factor, set_blend_factor, sizeof(set_blend_factor)))
		{
			list->OMSetBlendFactor(want_blend_factor);
			std::memcpy(set_blend_factor, want_blend_factor, sizeof(set_blend_factor));
		}

		if (!set_state_valid || want_stencil_ref != set_stencil_ref)
		{
			list->OMSetStencilRef(want_stencil_ref);
			set_stencil_ref = want_stencil_ref;
		}

		if (!set_state_valid || topology != set_topology)
		{
			list->IASetPrimitiveTopology(topology);
			set_topology = topology;
		}

		set_state_valid = true;
		return true;
	}

	void submit(const d3d_geometry& geometry, rsx::draw_clause& draw_call)
	{
		if (!apply(geometry))
		{
			rsx_query_slots_lost(&queries.queries_slots);
			return;
		}

		auto* list = commands.commands_list;
		list->SetGraphicsRoot32BitConstants(RSX_D3D12_ROOT_VS_DRAW, RSX_D3D12_BIND_DRAW_WORDS, draw_words, 0);
		rsx_d3d12_queries_count(&queries, &commands);

		if (query_depends)
		{
			rsx_d3d12_queries_skip(&queries, &commands, true);
		}

		if (geometry.wide)
		{
			list->DrawInstanced(geometry.wide_primitives * 6u, 1, 0, 0);
		}
		else if (!geometry.indexed)
		{
			list->DrawInstanced(geometry.index_count, geometry.instances, 0, 0);
		}
		else
		{
			// The indices from where the draw's start to the end of the
			// page they are in
			D3D12_INDEX_BUFFER_VIEW view;
			view.BufferLocation = rsx_d3d12_heap_address(&indices, geometry.index_offset);
			view.SizeInBytes = indices.heap_size - geometry.index_offset;
			view.Format = geometry.index_short ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
			list->IASetIndexBuffer(&view);

			if (geometry.instances > 1 || draw_call.is_single_draw())
			{
				list->DrawIndexedInstanced(geometry.index_count, geometry.instances, 0, 0, 0);
			}
			else
			{
				u32 first_index = 0;
				for (const auto& range : draw_call.get_subranges())
				{
					const u32 count = get_index_count(geometry.primitive, range.count);
					list->DrawIndexedInstanced(count, 1, first_index, 0, 0);
					first_index += count;
				}
			}
		}

		if (query_depends)
		{
			rsx_d3d12_queries_skip(&queries, &commands, false);
		}

		if (++list_draws >= d3d12_list_draws)
		{
			run();
		}
	}
};

u64 D3D12GSRender::get_cycles()
{
	return thread_ctrl::get_cycles(static_cast<named_thread<D3D12GSRender>&>(*this));
}

D3D12GSRender::D3D12GSRender(utils::serial* ar) noexcept : D3DGSRender(ar)
{
	g_fxo->need<rsx::dma_manager>();

	// The programs are written for DXIL from here on
	::glsl::g_glsl_bytecode = ::glsl::glsl_bytecode_dxil;

	backend_config.supports_normalized_barycentrics = true;
	backend_config.supports_hw_a2c = true;

	for (auto& descriptor : fs_sampler_state)
	{
		descriptor = std::make_unique<d3d12_sampled_texture>();
	}

	for (auto& descriptor : vs_sampler_state)
	{
		descriptor = std::make_unique<d3d12_sampled_texture>();
	}
}

D3D12GSRender::~D3D12GSRender()
{
	::glsl::g_glsl_bytecode = ::glsl::glsl_bytecode_spirv;
}

void D3D12GSRender::on_init_thread()
{
	GSRender::on_init_thread();
	zcull_ctrl.reset(static_cast<::rsx::reports::ZCULL_control*>(this));

	auto draw = std::make_unique<draw_state>();
	draw->device = lr_d3d12_device();
	draw->textures.textures_release = &d3d12_texture_release;
	draw->targets.targets_release = &d3d12_target_release;
	draw->watch_textures = utils::get_page_size() == 4096;

	// Threads that read what is drawn ask this one for it from here on
	rsx_guest_faults_open();

	// What every draw reads anew. Its vertices and indices are not: most of
	// them are read once, and written faster where they are (as for Vulkan)
	const D3D12_HEAP_TYPE every_draw = rsx_d3d12_heap_type(draw->device, g_cfg.video.vk.use_rebar_upload_heap.get());

	draw->ready =
		rsx_d3d12_commands_make(&draw->commands, draw->device, lr_d3d12_device_queue()) &&
		rsx_d3d12_bind_make(&draw->bind, draw->device) &&
		rsx_d3d12_pipelines_make(&draw->pipelines, draw->device, draw->bind.bind_root) &&
		rsx_d3d12_targets_make(&draw->targets, draw->device) &&
		rsx_d3d12_textures_make(&draw->textures, draw->device) &&
		rsx_d3d12_heap_make(&draw->attributes, draw->device, D3D12_HEAP_TYPE_UPLOAD, 0x1000000u, 4) &&
		rsx_d3d12_heap_make(&draw->parameters, draw->device, every_draw, 168u * 0x2000u, 2) &&
		rsx_d3d12_heap_make(&draw->indices, draw->device, D3D12_HEAP_TYPE_UPLOAD, 0x800000u, 2) &&
		rsx_d3d12_heap_make(&draw->constants, draw->device, every_draw, 0x100000u, 8) &&
		rsx_d3d12_heap_make(&draw->stipple, draw->device, every_draw, 0x10000u, 1) &&
		rsx_d3d12_heap_make(&draw->instance_lookup, draw->device, D3D12_HEAP_TYPE_UPLOAD, 0x200000u, 1) &&
		rsx_d3d12_heap_make(&draw->instance_constants, draw->device, D3D12_HEAP_TYPE_UPLOAD, 0x800000u, 1);

	if (draw->ready && g_libretro_record_thread && !rsx_d3d12_commands_record_apart(&draw->commands))
	{
		rsx_log.warning("Direct3D 12: no thread for the recording of command lists; the renderer's own does it");
	}

	if (!draw->ready)
	{
		rsx_log.error("Direct3D 12: what the renderer draws with could not be made; nothing will be drawn");
	}

	// What a temporal upscaler in the frontend is given; without it the
	// frames are drawn as they always were
	draw->upscaler_ready = draw->ready &&
		rsx_d3d12_upscaler_make(&draw->upscaler, draw->device) &&
		rsx_draw_history_make(&draw->history);

	draw->pack.open("d3d12");
	s_d3d_pack = &draw->pack;

	if (draw->ready && !rsx_d3d12_queries_make(&draw->queries, draw->device))
	{
		rsx_log.warning("Direct3D 12: no visibility queries; all that is drawn is taken as seen");
	}

	if (draw->ready)
	{
		draw->image_init();
		draw->fill_init();
		if (m_overlay_manager) draw->overlay_init();
	}

	if (!g_cfg.video.disable_vertex_cache)
	{
		rsx_vertex_ranges_make(&draw->vertex_ranges);
	}

	if (draw->upscaler_ready)
	{
		// The program that draws the motion and the depth a temporal
		// upscaler is given where the game draws its scene at another
		// size than its picture: over the whole target, each pixel the
		// texel of each texture that is nearest (its sampler's doing).
		// Made now, so that no frame waits for it.
		std::string vertex_text =
			"#version 450\n"
			"layout(location=0) out vec2 upscaler_at;\n"
			"void main()\n"
			"{\n"
			"	upscaler_at = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));\n"
			"	gl_Position = vec4(upscaler_at.x * 2. - 1., 1. - upscaler_at.y * 2., 0., 1.);\n"
			"}\n";
		std::string fragment_text =
			"#version 450\n"
			"layout(set=1, binding=0) uniform sampler2D upscaler_motion_from;\n"
			"layout(set=1, binding=1) uniform sampler2D upscaler_depth_from;\n"
			"layout(location=0) in vec2 upscaler_at;\n"
			"layout(location=0) out vec4 upscaler_motion_to;\n"
			"layout(location=1) out vec4 upscaler_depth_to;\n"
			"void main()\n"
			"{\n"
			"	upscaler_motion_to = textureLod(upscaler_motion_from, upscaler_at, 0.);\n"
			"	upscaler_depth_to = textureLod(upscaler_depth_from, upscaler_at, 0.);\n"
			"}\n";

		rsx_d3d12_pipeline_key key{};
		const u8* bytes = nullptr;
		usz size = 0;
		bool lent = false;
		std::vector<u8> vertex;

		if (d3d_bytecode('V', vertex_text, ::glsl::glsl_vertex_program, ::glsl::glsl_bytecode_dxil, bytes, size, key.pipeline_vertex, lent))
		{
			// the compiler's until it compiles again
			vertex.assign(bytes, bytes + size);
		}

		if (!vertex.empty() &&
			d3d_bytecode('F', fragment_text, ::glsl::glsl_fragment_program, ::glsl::glsl_bytecode_dxil, bytes, size, key.pipeline_fragment, lent))
		{
			key.pipeline_blend.blend_targets = 2;
			key.pipeline_blend.blend_write[0] = 3;
			key.pipeline_blend.blend_write[1] = 1;
			key.pipeline_formats[0] = u32{RSX_D3D12_UPSCALER_MOTION_FORMAT};
			key.pipeline_formats[1] = u32{RSX_D3D12_UPSCALER_DEPTH_FORMAT};
			key.pipeline_depth_format = u32{DXGI_FORMAT_UNKNOWN};
			key.pipeline_topology = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
			key.pipeline_samples = 1;
			draw->upscaler_scale_pipeline = rsx_d3d12_pipeline(&draw->pipelines, &key, vertex.data(), vertex.size(), bytes, size);
		}

		if (!draw->upscaler_scale_pipeline)
		{
			rsx_log.warning("Direct3D 12: the program for a temporal upscaler's motion and depth at another size could not be made; a scene of another size than its picture is shown without upscaling");
		}
	}

	draw->game_vertex_program = &current_vertex_program;
	draw->game_fragment_program = &current_fragment_program;
	draw->kept_programs = std::make_unique<rsx::shaders_cache<rsx_d3d12_pipeline_key, d3d12_program_cache>>(draw->programs, "direct3d12", "v1");
	m_d3d12 = std::move(draw);

	if (auto* made = m_d3d12.get(); made->ready)
	{
		// The programs earlier runs of the game had, from the game's own on
		// whatever this build does not have the bytecode of, and then the
		// pipelines they made: a draw that needs one of them finds it, where
		// it would have had it compiled in the middle of the game. By the
		// workers and this thread together, and all there when it goes on.
		d3d_load_kept(*made);

		const bool workers = rsx_d3d12_pipelines_worker_start(&made->pipelines,
			static_cast<unsigned>(vk::decay_num_worker_threads(g_cfg.video.shader_compiler_threads_count)));

		auto& kept = made->programs.kept;
		for (u32 i = 0, count = kept.size(); i < count; ++i)
		{
			// Made here with no worker, or with as many given as they hold
			const auto& pipeline = kept[i];
			rsx_d3d12_pipeline_async(&made->pipelines, &pipeline.key, pipeline.vertex->dxil, pipeline.vertex->dxil_size,
				pipeline.fragment->dxil, pipeline.fragment->dxil_size);
		}

		rsx_d3d12_pipelines_finish(&made->pipelines);
		rsx_log.notice("Direct3D 12: %u pipelines of earlier runs", kept.size());

		// From here on a pipeline no earlier run made is made by a worker,
		// with Shader Mode at an asynchronous setting
		const auto mode = g_cfg.video.shadermode.get();
		made->pipelines_wait = !workers || !(mode == shader_mode::async_recompiler || mode == shader_mode::async_with_interpreter);

		if (made->pipelines_wait)
		{
			// There is nothing more for them
			rsx_d3d12_pipelines_worker_stop(&made->pipelines);
		}

		// The programs themselves are compiled by it as well
		s_d3d12_worker = made->pipelines_wait ? nullptr : &made->pipelines;
	}
}

void D3D12GSRender::on_exit()
{
	if (auto* draw = m_d3d12.get(); draw && draw->commands.commands_fence)
	{
		// The queue past everything this thread gave it, before what it
		// drew with is let go of
		rsx_d3d12_commands_wait(&draw->commands, draw->commands.commands_value);
		rsx_d3d12_commands_drain(&draw->commands);
		draw->overlay_free();
		rsx_d3d12_upscaler_free(&draw->upscaler, nullptr);
		rsx_draw_history_free(&draw->history);
		rsx_vertex_ranges_free(&draw->vertex_ranges);
		draw->upscaler_ready = false;
		rsx_d3d12_targets_free(&draw->targets, nullptr);
		rsx_d3d12_readback_free(&draw->readback, nullptr);
		rsx_d3d12_queries_free(&draw->queries);
		rsx_d3d12_textures_free(&draw->textures, nullptr);
		// The worker goes with them: no program is with it past here
		rsx_d3d12_pipelines_free(&draw->pipelines);
		s_d3d12_worker = nullptr;
		rsx_d3d12_bind_free(&draw->bind);
		rsx_d3d12_heap_free(&draw->attributes);
		rsx_d3d12_heap_free(&draw->parameters);
		rsx_d3d12_heap_free(&draw->indices);
		rsx_d3d12_heap_free(&draw->constants);
		rsx_d3d12_heap_free(&draw->stipple);
		rsx_d3d12_heap_free(&draw->instance_lookup);
		rsx_d3d12_heap_free(&draw->instance_constants);
		rsx_d3d12_commands_free(&draw->commands);
		draw->ready = false;
	}

	s_d3d_pack = nullptr;
	s_d3d12_worker = nullptr;
	m_d3d12.reset();
	GSRender::on_exit();
	zcull_ctrl.release();
}

bool D3D12GSRender::d3d12_set_targets()
{
	auto* draw = m_d3d12.get();

	u32 colour_addresses[4]{};
	const u32 colours = d3d_colour_addresses(colour_addresses);

	draw->targets.targets_scale = resolution_scaling_config.scale_percent;
	draw->targets.targets_scale_over = resolution_scaling_config.min_scalable_dimension;

	d3d_targets_left(*draw, colour_addresses, colours, get_zeta_surface_address());

	if (!rsx_d3d12_targets_set_many(&draw->targets, &draw->commands,
			colour_addresses, colours, d3d_surface_format_of(rsx::method_registers.surface_color()).format, get_zeta_surface_address(),
			rsx::method_registers.surface_clip_width(), rsx::method_registers.surface_clip_height()))
	{
		return false;
	}

	d3d_watch_targets(*draw);
	return true;
}

bool D3D12GSRender::memory_back(u32 address, bool is_writing)
{
	return m_d3d12 && m_d3d12->ready && ((!m_serving_guest_fault && d3d_page_ajar(*m_d3d12, address, is_writing)) || d3d_memory_back(*m_d3d12, address));
}

void D3D12GSRender::on_invalidate_memory_range(const utils::address_range32& range, rsx::invalidation_cause cause)
{
	auto* draw = m_d3d12.get();
	if (!draw || !draw->textures.textures_slots || cause != rsx::invalidation_cause::unmap)
	{
		return;
	}

	d3d_invalidate_range(*draw, range);
}

void D3D12GSRender::d3d12_bind_textures()
{
	auto* draw = m_d3d12.get();

	// A texture is in the register of its own number, and its sampler too
	for (u32 i = 0; i < 16; ++i)
	{
		const auto* sampled = (current_fp_metadata.referenced_textures_mask & (1u << i))
			? static_cast<const d3d12_sampled_texture*>(fs_sampler_state[i].get())
			: nullptr;

		const bool there = sampled && sampled->view.ptr;
		draw->want_views[i] = there ? sampled->view : D3D12_CPU_DESCRIPTOR_HANDLE{};
		draw->want_samplers[i] = there ? sampled->sampler : D3D12_CPU_DESCRIPTOR_HANDLE{};
		draw->want_serials[i] = there ? sampled->serial : 0u;
		draw->want_textures[i] = there ? sampled->texture : nullptr;
		draw->want_surfaces[i] = there ? sampled->surface : nullptr;
	}

	// a depth buffer's stencil, for a program that reads it as colour, in
	// one no texture has
	for (u32 i = 0; i < 16; ++i)
	{
		const u32 at = draw->fragment_program->binding_table.ftex_stencil_location[i];
		if (auto* from = draw->want_surfaces[i]; from && at < 16 && from->target_is_depth)
		{
			draw->want_views[at] = from->target_stencil_view;
			draw->want_serials[at] = from->target_made;
			draw->want_surfaces[at] = from;
		}
	}

	// and what a logic operation is made with, in ones no texture has
	for (u32 i = 0; i < 4; ++i)
	{
		const u32 at = draw->fragment_program->binding_table.frag_src_location[i];
		if (auto* from = draw->logic_from[i]; from && at < 16)
		{
			draw->want_views[at] = from->target_read_view;
			draw->want_serials[at] = from->target_made;
			draw->want_surfaces[at] = from;
		}
	}

	// The vertex program's, each in the register the program has it at
	std::memset(draw->want_vertex_views, 0, sizeof(draw->want_vertex_views));
	std::memset(draw->want_vertex_samplers, 0, sizeof(draw->want_vertex_samplers));
	std::memset(draw->want_vertex_serials, 0, sizeof(draw->want_vertex_serials));
	std::memset(draw->want_vertex_textures, 0, sizeof(draw->want_vertex_textures));

	for (u32 textures_ref = current_vp_metadata.referenced_textures_mask, i = 0; textures_ref; textures_ref >>= 1, ++i)
	{
		if ((textures_ref & 1) && i < vs_sampler_state.size())
		{
			const u32 at = draw->vertex_program->binding_table.vtex_location[i];
			const auto* sampled = static_cast<const d3d12_sampled_texture*>(vs_sampler_state[i].get());

			if (at < RSX_D3D12_BIND_VS_VIEWS && sampled->view.ptr)
			{
				draw->want_vertex_views[at] = sampled->view;
				draw->want_vertex_samplers[at] = sampled->sampler;
				draw->want_vertex_serials[at] = sampled->serial;
				draw->want_vertex_textures[at] = sampled->texture;
			}
		}
	}
}

void D3D12GSRender::query_begin(u32 query) { if (m_d3d12) rsx_d3d12_queries_begin(&m_d3d12->queries, query); }
void D3D12GSRender::query_end() { if (m_d3d12) rsx_d3d12_queries_end(&m_d3d12->queries, &m_d3d12->commands); }
void D3D12GSRender::query_drop(u32 query) { if (m_d3d12) rsx_query_slots_drop(&m_d3d12->queries.queries_slots, query); }

bool D3D12GSRender::query_done(u32 query)
{
	const UINT64 value = m_d3d12 ? rsx_d3d12_queries_value(&m_d3d12->queries, query) : 0;
	return !value || (value <= m_d3d12->commands.commands_value && rsx_d3d12_commands_done(&m_d3d12->commands, value));
}

void D3D12GSRender::query_send(u32 query)
{
	if (m_d3d12 && rsx_d3d12_queries_value(&m_d3d12->queries, query) > m_d3d12->commands.commands_value)
	{
		m_d3d12->run();
	}
}

u32 D3D12GSRender::query_result(u32 query)
{
	if (!m_d3d12)
	{
		return 1;
	}

	query_send(query);
	if (const UINT64 value = rsx_d3d12_queries_value(&m_d3d12->queries, query); value && value <= m_d3d12->commands.commands_value)
	{
		rsx_d3d12_commands_wait(&m_d3d12->commands, value);
	}

	return rsx_d3d12_queries_result(&m_d3d12->queries, query);
}

int D3D12GSRender::query_depend(const u16* queries, u32 count)
{
	if (!m_d3d12 || !rsx_d3d12_queries_depend(&m_d3d12->queries, &m_d3d12->commands, queries, count))
	{
		return -1;
	}

	m_d3d12->query_depends = true;
	return 1;
}

void D3D12GSRender::query_depend_end()
{
	if (m_d3d12)
	{
		m_d3d12->query_depends = false;
	}
}

void D3D12GSRender::clear_surface(u32 arg)
{
	if (arg & RSX_GCM_CLEAR_COLOR_RGBA_MASK)
	{
		m_clear_color[0] = rsx::method_registers.clear_color_r() / 255.f;
		m_clear_color[1] = rsx::method_registers.clear_color_g() / 255.f;
		m_clear_color[2] = rsx::method_registers.clear_color_b() / 255.f;
		m_clear_color[3] = rsx::method_registers.clear_color_a() / 255.f;
	}

	auto* draw = m_d3d12.get();
	if (!draw || !draw->ready || !draw->commands.commands_list || skip_current_frame)
	{
		return;
	}

	if (draw->watch_textures)
	{
		d3d_sync_texture_writes(*draw);
	}

	if (!d3d12_set_targets())
	{
		return;
	}

	const d3d_clear clear = d3d_clear_of(arg);
	const bool clear_depth = !!(arg & RSX_GCM_CLEAR_DEPTH_BIT);
	const bool clear_stencil = (arg & RSX_GCM_CLEAR_STENCIL_BIT) && rsx::method_registers.stencil_mask();
	const bool clear_part = !d3d_clear_everywhere(draw->targets);
	d3d_targets_current(*draw, clear.any && (clear_part || !clear.whole), clear_part && (clear_depth || clear_stencil));
	d3d_targets_written(*draw, clear.any, clear_depth || clear_stencil);
	if (clear.whole && !clear_part)
	{
		d3d_targets_cleared(draw->targets, clear.colour);
	}

	const u32 max_depth = rsx::method_registers.surface_depth_fmt() == rsx::surface_depth_format2::z16_uint ||
		rsx::method_registers.surface_depth_fmt() == rsx::surface_depth_format2::z16_float ? 0xFFFFu : 0xFFFFFFu;

	rsx_d3d12_targets_clear(&draw->targets, &draw->commands,
		rsx::method_registers.scissor_origin_x(), rsx::method_registers.scissor_origin_y(),
		rsx::method_registers.scissor_width(), rsx::method_registers.scissor_height(),
		clear.whole ? clear.colour : nullptr,
		clear_depth, static_cast<f32>(rsx::method_registers.z_clear_value(max_depth == 0xFFFFFFu)) / static_cast<f32>(max_depth),
		clear_stencil, rsx::method_registers.stencil_clear_value());

	if (clear.any && !clear.whole)
	{
		draw->fill(clear);
	}

	d3d_targets_behind(*draw, clear.any, clear_depth || clear_stencil);
}

// What the pipeline of a draw is made of, but for its programs and how its
// vertices are drawn:
// what Direct3D 11 has as three objects, with the programs and the formats of
// what is drawn to
void D3D12GSRender::d3d12_state_key()
{
	auto* draw = m_d3d12.get();
	auto& key = draw->want_key;
	std::memset(&key, 0, sizeof(key));
	d3d_state_keys(draw->wide_mode, draw->targets.targets_now_colours_count, key.pipeline_blend, key.pipeline_depth, key.pipeline_raster,
		draw->want_stencil_ref, draw->want_blend_factor);

	for (u32 i = 0; i < draw->targets.targets_now_colours_count; ++i)
	{
		key.pipeline_formats[i] = static_cast<u32>(draw->targets.targets_now_colours[i]->target_format);
	}

	key.pipeline_depth_format = draw->targets.targets_now_depth ? u32{RSX_D3D12_TARGET_DEPTH_FORMAT} : u32{DXGI_FORMAT_UNKNOWN};
	key.pipeline_samples = 1;

	if (draw->motion_now)
	{
		// The motion buffer after the game's colours: written plainly,
		// its two channels
		const u32 at = draw->targets.targets_now_colours_count;
		key.pipeline_blend.blend_targets = static_cast<u8>(at + 1);
		key.pipeline_blend.blend_enabled &= static_cast<u8>(~(1u << at));
		key.pipeline_blend.blend_write[at] = 3;
		key.pipeline_formats[at] = u32{RSX_D3D12_UPSCALER_MOTION_FORMAT};
	}
}

// A draw whose programs are still being made: its pipeline is asked for all
// the same, and is made as soon as they are. Asked for when they are there, it
// would be begun a frame of the game later than it can be
void D3D12GSRender::d3d12_pipeline_early()
{
	auto* draw = m_d3d12.get();
	const auto& draw_call = rsx::method_registers.current_draw_clause;

	if (draw->pipelines_wait || !draw->vertex_program || !draw->fragment_program)
	{
		return;
	}

	d3d12_state_key();
	draw->want_key.pipeline_vertex = draw->vertex_program->early_name();
	draw->want_key.pipeline_fragment = draw->fragment_program->early_name();

	const bool indexed = draw_call.command == rsx::draw_command::indexed;
	D3D_PRIMITIVE_TOPOLOGY topology;
	const auto key = draw->pipeline_key(draw_call.primitive, draw->wide_mode != 0, indexed,
		indexed && !draw_call.is_immediate_draw && rsx::method_registers.index_type() == rsx::index_array_type::u16, topology);

	if (rsx_d3d12_pipeline_early(&draw->pipelines, &key, &d3d12_pipeline_programs,
		const_cast<d3d12_vertex_program*>(draw->vertex_program), const_cast<d3d12_fragment_program*>(draw->fragment_program)))
	{
		draw->pipeline_keep(key);
	}
}

void D3D12GSRender::d3d12_set_state()
{
	auto* draw = m_d3d12.get();
	const auto& regs = rsx::method_registers;

	// The part of the target that is drawn to
	draw->want_scissor.left = regs.scissor_origin_x();
	draw->want_scissor.top = regs.scissor_origin_y();
	draw->want_scissor.right = std::min<LONG>(draw->want_scissor.left + regs.scissor_width(), draw->targets.targets_now_width);
	draw->want_scissor.bottom = std::min<LONG>(draw->want_scissor.top + regs.scissor_height(), draw->targets.targets_now_height);
	d3d_rect_scaled(draw->want_scissor, draw->targets.targets_now_scale);

	d3d12_state_key();
	draw->want_key.pipeline_vertex = draw->vertex_program->dxil_hash;
	draw->want_key.pipeline_fragment = draw->fragment_program->dxil_hash;
	draw->targets.targets_extra_view.ptr = 0;

	if (draw->motion_now)
	{
		rsx_d3d12_upscaler_draw(&draw->upscaler, &draw->commands);
		draw->targets.targets_extra_view = draw->upscaler.upscaler_motion_view;
		draw->motion_depth = draw->targets.targets_now_depth->target_address;
		draw->motion_draws++;
	}
}

void D3D12GSRender::end()
{
	auto* draw = m_d3d12.get();
	auto& draw_call = rsx::method_registers.current_draw_clause;

	if (skip_current_frame || !draw || !draw->ready || !draw->commands.commands_list || cond_render_ctrl.disable_rendering() || m_query_unseen)
	{
		execute_nop_draw();
		rsx::thread::end();
		return;
	}

	analyse_current_rsx_pipeline();

	// The targets before the textures: a texture can be a buffer the game
	// drew to, and not the one this draw goes to
	if (draw->watch_textures)
	{
		// What the game wrote to since the last draw, first
		d3d_sync_texture_writes(*draw);
	}

	bool have_targets = d3d12_set_targets();
	if (have_targets)
	{
		d3d_draw_current(*draw);
	}

	if (have_targets && d3d_logic_targets(*draw))
	{
		have_targets = d3d12_set_targets();
	}

	if (have_targets && d3d_read_targets(*draw))
	{
		have_targets = d3d12_set_targets();
	}

	draw->textures_drew = false;
	d3d_load_textures(*draw);

	if (have_targets && draw->textures_drew)
	{
		have_targets = d3d12_set_targets();
	}

	draw->wide_mode = d3d_wide_mode();

	// For a temporal upscaler, the draws of the scene also say where their
	// vertices were the frame before: the ones tested against a depth
	// buffer, at the size the game shows at, with room for one more
	// buffer after their colours
	draw->motion_wanted = false;

	// Every draw tested against a depth buffer of the scene's size is moved
	// by the frame's jitter, whatever it writes: a pass that draws the depth
	// alone and one that then draws only what is at that very depth have to
	// be moved alike. Not one that any depth passes and that writes none -
	// what is drawn over the scene.
	draw->shifted = draw->upscaler_on && have_targets && draw->upscaler.upscaler_motion &&
		draw->targets.targets_now_depth && rsx::method_registers.depth_test_enabled() &&
		draw->targets.targets_now_scaled_width == draw->upscaler.upscaler_width &&
		draw->targets.targets_now_scaled_height == draw->upscaler.upscaler_height &&
		(rsx::method_registers.depth_func() != rsx::comparison_function::always || rsx::method_registers.depth_write_enabled());
	draw->shifted_drawn |= draw->shifted;

	if (draw->upscaler_on && have_targets && !draw->wide_mode && draw->upscaler.upscaler_motion &&
		draw->targets.targets_now_depth && rsx::method_registers.depth_test_enabled())
	{
		u8 surfaces[4]{};
		const u32 colours = draw->targets.targets_now_colours_count;
		const u32 width = draw->targets.targets_now_scaled_width;
		const u32 height = draw->targets.targets_now_scaled_height;
		draw->motion_wanted = colours >= 1 && colours < RSX_D3D12_TARGETS_DRAWN && colours == d3d_colour_surfaces(surfaces);
		draw->unseen |= draw->shifted && colours && !draw->motion_wanted;

		if (draw->motion_wanted && (width != draw->upscaler.upscaler_width || height != draw->upscaler.upscaler_height))
		{
			// A draw of the kind, at another size than the motion
			// buffer's: counted, for the size the next frame's buffer is
			// made at
			draw->motion_wanted = false;

			for (auto& size : draw->scene_sizes)
			{
				if (!size.draws)
				{
					size.width = width;
					size.height = height;
				}

				if (size.width == width && size.height == height)
				{
					size.draws++;
					break;
				}
			}
		}
	}

	// Where an instance was the frame before is not known: what an upscaler
	// is told of is drawn range by range
	d3d_choose_instances(*draw, have_targets && !draw->motion_wanted);

	draw->pipelines.pipelines_first = draw_goes_first();

	const bool programs = d3d_load_programs(*draw);

	if (!programs && have_targets)
	{
		if (draw->being_made())
		{
			draw->frames_lack.skipped(draw->targets);
		}

		d3d12_pipeline_early();
	}

	if (!programs || !have_targets)
	{
		// A program that could not be compiled, or no target: not drawn
		rsx_query_slots_lost(&draw->queries.queries_slots);
		execute_nop_draw();
		rsx::thread::end();
		return;
	}

	if (draw_call.is_trivial_instanced_draw && !d3d_load_instances(*draw))
	{
		rsx::thread::end();
		return;
	}

	d3d_draw_writes(*draw);
	d3d_draw_lacks(*draw);

	// The draw's first range from here on: what it is drawn with can go
	// by how many vertices it has
	draw_call.begin();

	d3d_load_program_env(*draw);
	d3d12_set_state();
	d3d12_bind_textures();

	u32 sub_index = 0;
	do
	{
		d3d_emit_geometry(*draw, sub_index++);

		if (draw_call.is_trivial_instanced_draw)
		{
			// All of its ranges
			draw_call.end();
		}
	}
	while (draw_call.next());

	d3d_targets_behind(*draw, d3d_draw_writes_colour(), d3d_draw_writes_depth());
	rsx::thread::end();
}

bool D3D12GSRender::scaled_image_from_memory(const rsx::blit_src_info& src, const rsx::blit_dst_info& dst, bool interpolate)
{
	if (!(m_d3d12 && m_d3d12->ready && m_d3d12->commands.commands_list))
	{
		return false;
	}

	if (d3d_scaled_image(*m_d3d12, src, dst, interpolate))
	{
		return true;
	}

	// (some of a swizzled surface is all over it)
	if (!(dst.swizzled && dst.swizzled_width && (dst.offset_x || dst.offset_y)))
	{
		d3d_memory_to_write(*m_d3d12, dst.rsx_address + dst.offset_y * dst.pitch + dst.offset_x * u32{dst.bpp}, dst.pitch, u32{dst.clip_width} * dst.bpp, dst.clip_height);
	}

	return false;
}

bool D3D12GSRender::buffer_from_memory(u32 src_address, u32 src_pitch, u32 dst_address, u32 dst_pitch, u32 line_length, u32 line_count)
{
	if (!(m_d3d12 && m_d3d12->ready && m_d3d12->commands.commands_list))
	{
		return false;
	}

	if (d3d_buffer(*m_d3d12, src_address, src_pitch, dst_address, dst_pitch, line_length, line_count))
	{
		return true;
	}

	d3d_memory_to_write(*m_d3d12, dst_address, dst_pitch, line_length, line_count);
	return false;
}

void D3D12GSRender::on_frame_end(u32 buffer, bool forced)
{
	auto* draw = m_d3d12.get();

	// (forced for a flip that was put off to the next vertical blank as
	// well: its frame has ended before, and the next is being drawn)
	if (draw && draw->ready && draw->commands.commands_list && is_current_thread() &&
		!(forced && lr_upscaler_holds(draw->upscaler_held, buffer)))
	{
		draw->upscaler_frame_end(buffer);
	}

	if (draw && is_current_thread() && buffer < 32)
	{
		rsx_frames_lack_ended(&draw->frames_lack, buffer);
	}

	rsx::thread::on_frame_end(buffer, forced);
}

void D3D12GSRender::flip(const rsx::display_flip_info_t& info)
{
	auto* draw = m_d3d12.get();
	u32 width = 0;
	u32 height = 0;

	if (draw)
	{
		// (another one, when the frontend made its driver anew)
		if (lr_d3d12_device_queue_moved())
		{
			rsx_d3d12_commands_drain(&draw->commands);
		}

		draw->commands.commands_queue = lr_d3d12_device_queue();
		rsx_vertex_ranges_next(&draw->vertex_ranges);
	}

	if (!info.skip_frame && draw && draw->ready && draw->commands.commands_list)
	{
		// The size the game shows at
		const auto& avconfig = g_fxo->get<rsx::avconf>();
		width = info.buffer < display_buffers_count ? u32{display_buffers[info.buffer].width} : 0u;
		height = info.buffer < display_buffers_count ? u32{display_buffers[info.buffer].height} : 0u;
		if (!width || !height)
		{
			width = avconfig.resolution_x;
			height = avconfig.resolution_y;
		}

		const u32 shown = info.buffer < display_buffers_count
			? rsx::get_address(display_buffers[info.buffer].offset, CELL_GCM_LOCATION_LOCAL)
			: 0u;

		// The buffer the game shows, when it was drawn here, into the
		// frame; the colour of the game's last clear where it does not
		// cover the frame, and alone when it was not drawn here
		u32 shown_width = 0;
		u32 shown_height = 0;
		const u32 pitch = shown && display_buffers[info.buffer].pitch ? u32{display_buffers[info.buffer].pitch} : width * 4;
		const auto* drawn = draw->target_colour_at(shown);
		const bool in_memory = avconfig.format != CELL_VIDEO_OUT_BUFFER_COLOR_FORMAT_R16G16B16X16_FLOAT &&
			d3d_frame_in_memory(*draw, shown, pitch, width, height);

		// As large as it is drawn; one the game wrote is of its own size
		const u32 percent = in_memory ? 100u : rsx_image_scale_of(width, height, resolution_scaling_config.scale_percent, resolution_scaling_config.min_scalable_dimension);
		const u32 frame_width = rsx_image_scaled_side(width, percent);
		const u32 frame_height = rsx_image_scaled_side(height, percent);

		const bool samples = drawn && (d3d_across(*drawn) > 1 || d3d_down(*drawn) > 1 || drawn->target_scale != percent);
		const bool covered = !samples && rsx_d3d12_targets_size_at(&draw->targets, shown, &shown_width, &shown_height) &&
			shown_width >= width && shown_height >= height;

		// Or a frame the game wrote into memory itself (a video, a loading
		// screen), which then is the whole of the picture
		u32 row_pitch = 0;
		u32 written_offset = 0;
		void* written = nullptr;

		if (in_memory)
		{
			if ((written = draw->frame_begin(width, height, &row_pitch, &written_offset)))
			{
				d3d_write_frame(written, row_pitch, shown, pitch, width, height, avconfig.format);
			}
		}

		const bool show = draw->frames_lack.shown(info);

		if (lr_d3d12_device_shared() && !lr_d3d11_frames_draw_free())
		{
			// The GPU is to wait for the frontend before this frame goes
			// into the texture: not with all that was drawn for it, too
			draw->run();
			rsx_d3d12_commands_drain(&draw->commands);
		}

		auto* list = draw->commands.commands_list;
		D3D12_CPU_DESCRIPTOR_HANDLE target{};

		if (!list)
		{
			// (Direct3D refused it)
		}
		else if (lr_d3d12_device_shared())
		{
			// A texture of the frontend's device, which is the frontend's
			// to read once the queue is past this list
			const int slot = lr_d3d11_frames_draw_slot(static_cast<int>(frame_width), static_cast<int>(frame_height));
			if (ID3D12Resource* texture = lr_d3d12_device_slot_texture(slot))
			{
				const auto state = lr_d3d12_device_frame_state();

				if (!covered && !written)
				{
					lr_d3d12_device_slot_target(slot, &target);
					rsx_d3d12_commands_transition(&draw->commands, texture, state, D3D12_RESOURCE_STATE_RENDER_TARGET);
					list->ClearRenderTargetView(target, m_clear_color, 0, nullptr);
					rsx_d3d12_commands_transition(&draw->commands, texture, D3D12_RESOURCE_STATE_RENDER_TARGET, state);
				}

				if (written)
				{
					rsx_d3d12_frame_end(&draw->textures, &draw->commands, width, height, row_pitch, written_offset, texture, state, DXGI_FORMAT_B8G8R8A8_UNORM);
				}
				else if (samples || !rsx_d3d12_targets_copy_out(&draw->targets, &draw->commands, shown, texture, state, frame_width, frame_height))
				{
					// None there, or one of a format that is not the frame's
					lr_d3d12_device_slot_target(slot, &target);
					draw->image_show(shown, texture, target, state, width, height, percent);
				}

				if (m_overlay_manager)
				{
					lr_d3d12_device_slot_target(slot, &draw->overlay_target);
					rsx_d3d12_commands_transition(&draw->commands, texture, state, D3D12_RESOURCE_STATE_RENDER_TARGET);
					d3d_draw_overlays(*draw, m_overlay_manager, frame_width, frame_height);
					rsx_d3d12_commands_transition(&draw->commands, texture, D3D12_RESOURCE_STATE_RENDER_TARGET, state);
				}

				draw->upscaler_flip(slot, info.buffer, frame_width, frame_height, !written);

				// What the frontend does with it, on the same queue, is to
				// come after
				draw->run_frame();
				rsx_d3d12_commands_drain(&draw->commands);
				if (show)
				{
					lr_d3d11_frames_publish();
				}
				draw->frame++;
				draw->run_frame_wait();
				rsx_d3d12_textures_frame(&draw->textures, &draw->commands);
			}
		}
		else if (ID3D12Resource* texture = lr_d3d12_device_readback_target(static_cast<int>(frame_width), static_cast<int>(frame_height), &target))
		{
			// No frontend to hand a texture to: read back into memory
			if (!covered && !written)
			{
				list->ClearRenderTargetView(target, m_clear_color, 0, nullptr);
			}

			if (written)
			{
				rsx_d3d12_frame_end(&draw->textures, &draw->commands, width, height, row_pitch, written_offset, texture, D3D12_RESOURCE_STATE_RENDER_TARGET, DXGI_FORMAT_B8G8R8A8_UNORM);
			}
			else if (samples || !rsx_d3d12_targets_copy_out(&draw->targets, &draw->commands, shown, texture, D3D12_RESOURCE_STATE_RENDER_TARGET, frame_width, frame_height))
			{
				draw->image_show(shown, texture, target, D3D12_RESOURCE_STATE_RENDER_TARGET, width, height, percent);
			}

			if (m_overlay_manager)
			{
				draw->overlay_target = target;
				d3d_draw_overlays(*draw, m_overlay_manager, frame_width, frame_height);
			}

			draw->run_frame();
			rsx_d3d12_commands_drain(&draw->commands);
			if (show)
			{
				lr_d3d12_device_readback_publish();
			}
			draw->frame++;
			draw->run_frame_wait();
			rsx_d3d12_textures_frame(&draw->textures, &draw->commands);
		}
	}

	GSRender::flip(info);
	rsx::thread::flip(info);

	if (width)
	{
		// (a flip that shows nothing says no size)
		d3d_sync_scale(width, height);
	}
}

#endif
