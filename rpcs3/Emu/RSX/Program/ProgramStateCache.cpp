#include "stdafx.h"
#include "ProgramStateCache.h"
#include "Emu/system_config.h"
#include "Emu/RSX/Core/RSXDriverState.h"

#include "program_ucode.h"

using namespace program_hash_util;

usz vertex_program_utils::get_vertex_program_ucode_hash(const RSXVertexProgram &program)
{
	return rsx_vp_ucode_hash(program.data.data(), static_cast<u32>(program.data.size() / 4));
}

vertex_program_utils::vertex_program_metadata vertex_program_utils::analyse_vertex_program(const u32* data, u32 entry, RSXVertexProgram& dst_prog)
{
	if (g_cfg.video.debug_program_analyser)
	{
		fs::file dump(fs::get_cache_dir() + "shaderlog/vp_analyser.bin", fs::rewrite);
		dump.write(&entry, 4);
		dump.write(data, rsx::max_vertex_program_instructions * 16);
		dump.close();
	}

	static_assert(RSX_VP_UCODE_MAX == rsx::max_vertex_program_instructions && RSX_VP_UCODE_WORDS * 4 == sizeof(dst_prog.jump_table.words));

	rsx_vp_ucode vp;
	u32 ucode[RSX_VP_UCODE_MAX * 4];
	ensure(rsx_vp_ucode_look(data, entry, ucode, &vp));

	if (vp.vp_loops)
	{
		// This can be harmless if a dangling RET was encountered before.
		// This can also be legal in case of BRB...BRI loops since BRIs are conditional. Might just be a loop with exit cond.
		rsx_log.warning("vp_analyser: Possible infinite loop detected");
	}

	if (vp.vp_stray_return)
	{
		rsx_log.error("vp_analyser: RET found outside subroutine call");
	}

	if (vp.vp_unresolved)
	{
		rsx_log.error("vp_analyser: Failed, branch target 0x%x was not resolved", vp.vp_unresolved - 1);
	}

	const u32 instruction_count = vp.vp_last - vp.vp_first + 1;
	dst_prog.data.assign(ucode, ucode + instruction_count * 4);
	dst_prog.base_address = vp.vp_first;
	dst_prog.entry = entry;
	dst_prog.ucode_hash = vp.vp_hash;
	dst_prog.ucode_hashed = true;
	std::memcpy(dst_prog.jump_table.words.data(), vp.vp_jumps, sizeof(vp.vp_jumps));

	// (a bit set is its words, the lowest first)
	static_assert(sizeof(dst_prog.instruction_mask) >= sizeof(vp.vp_used) && std::endian::native == std::endian::little);
	dst_prog.instruction_mask.reset();
	std::memcpy(static_cast<void*>(&dst_prog.instruction_mask), vp.vp_used, sizeof(vp.vp_used));

	vertex_program_metadata result{};
	result.ucode_length = instruction_count * 16;
	result.referenced_textures_mask = vp.vp_textures;
	result.referenced_inputs_mask = static_cast<u16>(vp.vp_inputs);
	return result;
}

usz vertex_program_storage_hash::operator()(const RSXVertexProgram &program) const
{
	const usz ucode_hash = program.ucode_hashed ? program.ucode_hash : vertex_program_utils::get_vertex_program_ucode_hash(program);
	const u32 state_params[] =
	{
		program.ctrl,
		program.output_mask,
		program.texture_state.texture_dimensions,
		program.texture_state.multisampled_textures,
	};
	const usz metadata_hash = rpcs3::hash_array(state_params);
	return rpcs3::hash64(ucode_hash, metadata_hash);
}

bool vertex_program_compare::operator()(const RSXVertexProgram &binary1, const RSXVertexProgram &binary2) const
{
	// (an instruction that is not used is zero in both)
	return compare_properties(binary1, binary2) &&
		binary1.data.size() == binary2.data.size() &&
		binary1.jump_table == binary2.jump_table &&
		!std::memcmp(binary1.data.data(), binary2.data.data(), binary1.data.size() * sizeof(u32));
}

bool vertex_program_compare::compare_properties(const RSXVertexProgram& binary1, const RSXVertexProgram& binary2)
{
	return binary1.output_mask == binary2.output_mask &&
		binary1.ctrl == binary2.ctrl &&
		binary1.texture_state == binary2.texture_state;
}

fragment_program_utils::fragment_program_metadata fragment_program_utils::analyse_fragment_program(const void* ptr)
{
	rsx_fp_ucode fp;
	rsx_fp_ucode_look(ptr, &fp);

	fragment_program_metadata result{};
	result.ucode_hash = fp.fp_hash;
	result.program_start_offset = fp.fp_start;
	result.program_ucode_length = fp.fp_length;
	result.program_constants_buffer_length = fp.fp_constants_length;
	result.referenced_textures_mask = fp.fp_textures;
	result.bx2_texture_reads_mask = fp.fp_textures_bx2;
	result.has_pack_instructions = !!fp.fp_packs;
	// NOTE: Jump instructions are not yet proved to work outside of loops and if/else blocks
	// Otherwise we would need to follow the execution chain
	result.has_branch_instructions = !!fp.fp_branches;
	result.is_nop_shader = !!fp.fp_nothing;
	return result;
}

usz fragment_program_utils::get_fragment_program_ucode_hash(const RSXFragmentProgram& program)
{
	return rsx_fp_ucode_hash(program.get_data(), program.ucode_length);
}

usz fragment_program_storage_hash::operator()(const RSXFragmentProgram& program) const
{
	const usz ucode_hash = program.ucode_hashed ? program.ucode_hash : fragment_program_utils::get_fragment_program_ucode_hash(program);
	const u32 state_params[] =
	{
		program.ctrl,
		program.two_sided_lighting ? 1u : 0u,
		program.texture_state.texture_dimensions,
		program.texture_state.shadow_textures,
		program.texture_state.redirected_textures,
		program.texture_state.multisampled_textures,
		program.texcoord_control_mask,
		program.mrt_buffers_count,
		program.shadow_filter_key()
	};
	const usz metadata_hash = rpcs3::hash_array(state_params);
	return rpcs3::hash64(ucode_hash, metadata_hash);
}

bool fragment_program_compare::operator()(const RSXFragmentProgram& binary1, const RSXFragmentProgram& binary2) const
{
	return compare_properties(binary1, binary2) &&
		rsx_fp_ucode_same(binary1.get_data(), binary2.get_data(), binary1.ucode_length);
}

bool fragment_program_compare::compare_properties(const RSXFragmentProgram& binary1, const RSXFragmentProgram& binary2)
{
	return binary1.ucode_length == binary2.ucode_length &&
		binary1.ctrl == binary2.ctrl &&
		binary1.texture_state == binary2.texture_state &&
		binary1.texcoord_control_mask == binary2.texcoord_control_mask &&
		binary1.two_sided_lighting == binary2.two_sided_lighting &&
		binary1.mrt_buffers_count == binary2.mrt_buffers_count &&
		binary1.shadow_filter_key() == binary2.shadow_filter_key();
}

namespace rsx
{
	void write_fragment_constants_to_buffer(const std::span<f32>& buffer, const RSXFragmentProgram& rsx_prog, const std::vector<u32>& offsets_cache, bool sanitize)
	{
		rsx_fp_ucode_constants(buffer.data(), rsx_prog.get_data(), offsets_cache.data(), offsets_cache.size(), sanitize);
	}

	void program_cache_hint_t::invalidate(u32 flags)
	{
		if (flags & rsx::vertex_program_dirty)
		{
			m_cached_vertex_program = nullptr;
		}

		if (flags & rsx::fragment_program_dirty)
		{
			m_cached_fragment_program = nullptr;
		}
	}

	void program_cache_hint_t::invalidate_vertex_program(const RSXVertexProgram& p)
	{
		if (!m_cached_vertex_program)
		{
			return;
		}

		if (!vertex_program_compare::compare_properties(m_cached_vp_properties, p))
		{
			m_cached_vertex_program = nullptr;
		}
	}

	void program_cache_hint_t::invalidate_fragment_program(const RSXFragmentProgram& p)
	{
		if (!m_cached_fragment_program)
		{
			return;
		}

		if (!fragment_program_compare::compare_properties(m_cached_fp_properties, p))
		{
			m_cached_fragment_program = nullptr;
		}
	}

	void program_cache_hint_t::cache_vertex_program(program_cache_hint_t* cache, const RSXVertexProgram& ref, void* vertex_program)
	{
		if (!cache)
		{
			return;
		}

		cache->m_cached_vertex_program = vertex_program;
		cache->m_cached_vp_properties.output_mask = ref.output_mask;
		cache->m_cached_vp_properties.ctrl = ref.ctrl;
		cache->m_cached_vp_properties.texture_state = ref.texture_state;
	}

	void program_cache_hint_t::cache_fragment_program(program_cache_hint_t* cache, const RSXFragmentProgram& ref, void* fragment_program)
	{
		if (!cache)
		{
			return;
		}

		cache->m_cached_fragment_program = fragment_program;
		cache->m_cached_fp_properties.ucode_length = ref.ucode_length;
		cache->m_cached_fp_properties.ctrl = ref.ctrl;
		cache->m_cached_fp_properties.texture_state = ref.texture_state;
		cache->m_cached_fp_properties.texcoord_control_mask = ref.texcoord_control_mask;
		cache->m_cached_fp_properties.two_sided_lighting = ref.two_sided_lighting;
		cache->m_cached_fp_properties.mrt_buffers_count = ref.mrt_buffers_count;
		cache->m_cached_fp_properties.shadow_filter = ref.shadow_filter;
	}

}
