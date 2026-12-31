#include "stdafx.h"
#include "VKFragmentProgram.h"
#include "VKCommonDecompiler.h"
#include "VKHelpers.h"
#include "vkutils/device.h"
#include "Emu/system_config.h"
#include "../Program/GLSLCommon.h"

std::string VKFragmentDecompilerThread::getFloatTypeName(usz elementCount)
{
	return glsl::getFloatTypeNameImpl(elementCount);
}

std::string VKFragmentDecompilerThread::getHalfTypeName(usz elementCount)
{
	return glsl::getHalfTypeNameImpl(elementCount);
}

std::string VKFragmentDecompilerThread::getFunction(FUNCTION f)
{
	return glsl::getFunctionImpl(f);
}

std::string VKFragmentDecompilerThread::compareFunction(COMPARE f, std::string_view Op0, std::string_view Op1)
{
	return glsl::compareFunctionImpl(f, Op0, Op1);
}

void VKFragmentDecompilerThread::prepareBindingTable()
{
	// First check if we have constants and textures as those need extra work
	bool has_textures = false;
	for (const ParamType& PT : m_parr.params[PF_PARAM_UNIFORM])
	{
		if (PT.type.starts_with("sampler"))
		{
			has_textures = true;
			break;
		}
	}

	if (glsl::g_glsl_bytecode != glsl::glsl_bytecode_spirv)
	{
		// Direct3D has a register space per kind of resource and few of some:
		// 14 constant buffers, 16 samplers, 128 textures and buffers to read.
		// A binding is its register in its kind's space: the uniform blocks
		// first (b0..b2), a texture at its own index (t and s 0..15), the
		// one buffer after them all. The textures are in a set of their own
		// (fragment_texture_set_direct3d), so that no two declarations share
		// a set and a binding.
		vk_prog->binding_table.context_buffer_location = 0;
		if (!properties.constant_offsets.empty())
		{
			vk_prog->binding_table.cbuf_location = 1;
		}
		vk_prog->binding_table.tex_param_location = 2;
		vk_prog->binding_table.polygon_stipple_params_location = vk::fragment_buffer_binding_direct3d;

		std::memset(vk_prog->binding_table.ftex_location, 0xff, sizeof(vk_prog->binding_table.ftex_location));
		std::memset(vk_prog->binding_table.ftex_stencil_location, 0xff, sizeof(vk_prog->binding_table.ftex_stencil_location));
		std::memset(vk_prog->binding_table.frag_src_location, 0xff, sizeof(vk_prog->binding_table.frag_src_location));

		for (const ParamType& PT : m_parr.params[PF_PARAM_UNIFORM])
		{
			if (!PT.type.starts_with("sampler"))
			{
				continue;
			}

			for (const ParamItem& PI : PT.items)
			{
				const auto texture_id = vk::get_texture_index(PI.name);
				vk_prog->binding_table.ftex_location[texture_id] = texture_id;
			}
		}

		// What else is sampled takes the index of a texture the program does
		// not have, from 15 down. With none left it is past the samplers
		// Direct3D has, and the renderer does not take such a program.
		u32 free_index = 16;
		const auto take_free_index = [&](u32 otherwise) -> u32
		{
			while (free_index && vk_prog->binding_table.ftex_location[free_index - 1] != umax)
			{
				free_index--;
			}

			return free_index ? --free_index : otherwise;
		};

		for (u32 texture_id = 0; texture_id < 16; texture_id++)
		{
			if (vk_prog->binding_table.ftex_location[texture_id] != umax &&
				(properties.redirected_sampler_mask & (1u << texture_id)))
			{
				vk_prog->binding_table.ftex_stencil_location[texture_id] = take_free_index(16 + texture_id);
			}
		}

		if (m_prog.ctrl & RSX_SHADER_CONTROL_EMULATE_DEPTH_COMPARE)
		{
			vk_prog->binding_table.frag_depth_input_location = take_free_index(vk::fragment_buffer_binding_direct3d + 1);
		}

		if (m_prog.ctrl & RSX_SHADER_CONTROL_LOGIC_OP)
		{
			for (u32 i = 0; i < m_prog.mrt_buffers_count; ++i)
			{
				vk_prog->binding_table.frag_src_location[i] = take_free_index(vk::fragment_buffer_binding_direct3d + 2 + i);
			}
		}
		return;
	}

	unsigned location = 0; // All bindings must be set from this var
	vk_prog->binding_table.context_buffer_location = location++;
	if (!properties.constant_offsets.empty())
	{
		vk_prog->binding_table.cbuf_location = location++;
	}

	vk_prog->binding_table.tex_param_location = location++;
	vk_prog->binding_table.polygon_stipple_params_location = location++;

	std::memset(vk_prog->binding_table.ftex_location, 0xff, sizeof(vk_prog->binding_table.ftex_location));
	std::memset(vk_prog->binding_table.ftex_stencil_location, 0xff, sizeof(vk_prog->binding_table.ftex_stencil_location));

	if (has_textures) [[ likely ]]
	{
		for (const ParamType& PT : m_parr.params[PF_PARAM_UNIFORM])
		{
			if (!PT.type.starts_with("sampler"))
			{
				continue;
			}

			for (const ParamItem& PI : PT.items)
			{
				const auto texture_id = vk::get_texture_index(PI.name);
				const auto mask = 1u << texture_id;

				// Allocate real binding
				vk_prog->binding_table.ftex_location[texture_id] = location++;

				// Tag the stencil mirror if required
				if (properties.redirected_sampler_mask & mask) [[ unlikely ]]
				{
					vk_prog->binding_table.ftex_stencil_location[texture_id] = 0;
				}
			}

			// Normalize stencil offsets
			if (properties.redirected_sampler_mask != 0) [[ unlikely ]]
			{
				for (auto& stencil_location : vk_prog->binding_table.ftex_stencil_location)
				{
					if (stencil_location != 0)
					{
						continue;
					}

					stencil_location = location++;
				}
			}
		}
	}

	if (m_prog.ctrl & RSX_SHADER_CONTROL_EMULATE_DEPTH_COMPARE)
	{
		vk_prog->binding_table.frag_depth_input_location = location++;
	}

	std::memset(vk_prog->binding_table.frag_src_location, 0xff, sizeof(vk_prog->binding_table.frag_src_location));
	if (m_prog.ctrl & RSX_SHADER_CONTROL_PROGRAMMABLE_BLENDING)
	{
		for (u32 i = 0; i < m_prog.mrt_buffers_count; ++i)
		{
			vk_prog->binding_table.frag_src_location[i] = location++;
		}
	}
}

void VKFragmentDecompilerThread::insertHeader(fmt::text_writer & OS)
{
	prepareBindingTable();

	std::vector<const char*> required_extensions =
	{
		"GL_EXT_scalar_block_layout",
		"GL_EXT_uniform_buffer_unsized_array"
	};

	if (device_props.has_native_half_support)
	{
		required_extensions.emplace_back("GL_EXT_shader_explicit_arithmetic_types_float16");
	}

	if (properties.multisampled_sampler_mask)
	{
		required_extensions.emplace_back("GL_ARB_shader_texture_image_samples");
	}

	if (m_prog.ctrl & RSX_SHADER_CONTROL_ATTRIBUTE_INTERPOLATION)
	{
		required_extensions.emplace_back("GL_EXT_fragment_shader_barycentric");
	}

	OS << "#version 450\n";
	for (const auto ext : required_extensions)
	{
		OS << "#extension " << ext << ": require\n";
	}

	OS << "#extension GL_ARB_separate_shader_objects: enable\n\n";

	glsl::insert_subheader_block(OS);
}

void VKFragmentDecompilerThread::insertInputs(fmt::text_writer & OS)
{
	glsl::insert_fragment_shader_inputs_block(
		OS,
		glsl::extension_flavour::EXT,
		m_prog,
		m_parr.params[PF_PARAM_IN],
		{
			.two_sided_color = !!(properties.in_register_mask & in_diff_color),
			.two_sided_specular = !!(properties.in_register_mask & in_spec_color)
		},
		vk::get_varying_register_location
	);

	if (glsl::g_glsl_bytecode != glsl::glsl_bytecode_spirv && (m_prog.texcoord_control_mask >> 16))
	{
		// Direct3D rasterizes a point as a point and gives its fragments no
		// coordinate within it: the renderer's geometry stage makes the
		// sprite's quad and puts the coordinate out here, after the last
		// varying
		OS << "layout(location=" << vk::point_coord_location_direct3d << ") in vec2 " << point_coord_name << ";\n";
	}
}

void VKFragmentDecompilerThread::insertOutputs(fmt::text_writer & OS)
{
	const std::pair<std::string, std::string> table[] =
	{
		{ "ocol0", m_prog.ctrl & CELL_GCM_SHADER_CONTROL_32_BITS_EXPORTS ? "r0" : "h0" },
		{ "ocol1", m_prog.ctrl & CELL_GCM_SHADER_CONTROL_32_BITS_EXPORTS ? "r2" : "h4" },
		{ "ocol2", m_prog.ctrl & CELL_GCM_SHADER_CONTROL_32_BITS_EXPORTS ? "r3" : "h6" },
		{ "ocol3", m_prog.ctrl & CELL_GCM_SHADER_CONTROL_32_BITS_EXPORTS ? "r4" : "h8" },
	};

	// NOTE: We do not skip outputs, the only possible combinations are a(0), b(0), ab(0,1), abc(0,1,2), abcd(0,1,2,3)
	u8 output_index = 0;
	const bool float_type = (m_prog.ctrl & CELL_GCM_SHADER_CONTROL_32_BITS_EXPORTS) || !device_props.has_native_half_support;
	const auto reg_type = float_type ? "vec4" : getHalfTypeName(4);
	for (uint i = 0; i < std::size(table); ++i)
	{
		if (!m_parr.HasParam(PF_PARAM_NONE, reg_type, table[i].second))
		{
			continue;
		}

		if (i >= m_prog.mrt_buffers_count)
		{
			// Dead writes. Declare as temp variables for DCE to clean up.
			OS << "vec4 " << table[i].first << "; // Unused\n";
			vk_prog->output_color_masks[i] = 0;
			continue;
		}

		OS << "layout(location=" << std::to_string(output_index++) << ") " << "out vec4 " << table[i].first << ";\n";
		vk_prog->output_color_masks[i] = -1;
	}

	if (m_prog.ctrl & RSX_SHADER_CONTROL_UPSCALER_MOTION)
	{
		// For a temporal upscaler: how far what is seen at the fragment
		// has moved since the frame before, after the game's colours
		OS << "layout(location=" << m_prog.mrt_buffers_count << ") out vec4 upscaler_motion;\n";

		if (m_prog.mrt_buffers_count < vk_prog->output_color_masks.size())
		{
			// its two channels are written
			vk_prog->output_color_masks[m_prog.mrt_buffers_count] = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT;
		}
		OS << "layout(location=" << vk::upscaler_now_location << ") in vec4 upscaler_now;\n";
		OS << "layout(location=" << vk::upscaler_before_location << ") in vec4 upscaler_before;\n";
	}
}

void VKFragmentDecompilerThread::insertConstants(fmt::text_writer & OS)
{
	// Written for Direct3D the textures are in a set of their own: see
	// prepareBindingTable
	const u32 texture_set = glsl::g_glsl_bytecode != glsl::glsl_bytecode_spirv
		? u32{vk::fragment_texture_set_direct3d}
		: u32{vk::glsl::binding_set_index_fragment};

	// Fixed inputs from shader decompilation process
	for (const ParamType& PT : m_parr.params[PF_PARAM_UNIFORM])
	{
		if (!PT.type.starts_with("sampler"))
		{
			continue;
		}

		for (const ParamItem& PI : PT.items)
		{
			std::string samplerType = PT.type;

			const int index = vk::get_texture_index(PI.name);
			const auto mask = (1 << index);

			if (properties.multisampled_sampler_mask & mask)
			{
				if (samplerType != "sampler1D" && samplerType != "sampler2D")
				{
					rsx_log.error("Unexpected multisampled image type '%s'", samplerType);
				}

				samplerType = "sampler2DMS";
			}
			else if (properties.shadow_sampler_mask & mask)
			{
				if (properties.common_access_sampler_mask & mask)
				{
					rsx_log.error("Texture unit %d is sampled as both a shadow texture and a depth texture", index);
				}
				else
				{
					samplerType += "Shadow";
				}
			}

			const int id = vk::get_texture_index(PI.name);
			auto in = vk::glsl::program_input::make(
				glsl::glsl_fragment_program,
				PI.name,
				vk::glsl::input_type_texture,
				texture_set,
				vk_prog->binding_table.ftex_location[id]
			);
			inputs.push_back(in);

			OS << "layout(set=" << texture_set << ", binding=" << in.location << ") uniform " << samplerType << " " << PI.name << ";\n";

			if (properties.redirected_sampler_mask & mask)
			{
				// Insert stencil mirror declaration
				in.name += "_stencil";
				in.location = vk_prog->binding_table.ftex_stencil_location[id];
				inputs.push_back(in);

				OS << "layout(set=" << texture_set << ", binding=" << in.location << ") uniform u" << samplerType << " " << in.name << ";\n";
			}
		}
	}

	if (m_prog.ctrl & RSX_SHADER_CONTROL_EMULATE_DEPTH_COMPARE)
	{
		const auto frag_depth_type = (m_prog.ctrl & RSX_SHADER_CONTROL_ROP_MULTISAMPLED)
			? "sampler2DMS"
			: "sampler2D";

		OS << "layout(set=" << texture_set << ", binding=" << vk_prog->binding_table.frag_depth_input_location << ") uniform " << frag_depth_type << " frag_depth;\n";

		inputs.push_back(vk::glsl::program_input::make(
			glsl::glsl_fragment_program,
			"frag_depth",
			vk::glsl::input_type_texture,
			texture_set,
			vk_prog->binding_table.frag_depth_input_location
		));
	}

	if (m_prog.ctrl & RSX_SHADER_CONTROL_LOGIC_OP)
	{
		// Direct3D: what was in each colour buffer before the draw
		for (u32 i = 0; i < m_prog.mrt_buffers_count; ++i)
		{
			OS << "layout(set=" << texture_set << ", binding=" << vk_prog->binding_table.frag_src_location[i] << ") uniform sampler2D logic_from_" << i << ";\n";

			inputs.push_back(vk::glsl::program_input::make(
				glsl::glsl_fragment_program,
				fmt::format("logic_from_%u", i),
				vk::glsl::input_type_texture,
				texture_set,
				vk_prog->binding_table.frag_src_location[i]
			));
		}
	}

	if (m_prog.ctrl & RSX_SHADER_CONTROL_PROGRAMMABLE_BLENDING)
	{
		const std::string_view att_type = (m_prog.ctrl & RSX_SHADER_CONTROL_ROP_MULTISAMPLED)
			? "subpassInputMS"sv
			: "subpassInput"sv;

		for (u32 i = 0; i < m_prog.mrt_buffers_count; ++i)
		{
			OS << "layout(input_attachment_index= " << i << ", set=" << vk::glsl::binding_set_index_fragment << ", binding=" << vk_prog->binding_table.frag_src_location[i] << ") uniform " << att_type << " frag_src_" << i << ";\n";

			inputs.push_back(vk::glsl::program_input::make(
				glsl::glsl_fragment_program,
				fmt::format("frag_src_%u", i),
				vk::glsl::input_type_attachment,
				vk::glsl::binding_set_index_fragment,
				vk_prog->binding_table.frag_src_location[i]
			));
		}
	}

	// Draw params are always provided by vertex program. Instead of pointer chasing, they're provided as varyings.
	if (!(m_prog.ctrl & RSX_SHADER_CONTROL_INTERPRETER_MODEL))
	{
		OS <<
			"layout(location=" << vk::get_varying_register_location("usr") << ") in flat uvec4 draw_params_payload;\n\n";
	}

	OS <<
		"#define _fs_constants_offset draw_params_payload.x\n"
		"#define _fs_context_offset draw_params_payload.y\n"
		"#define _fs_texture_base_index draw_params_payload.z\n"
		"#define _fs_stipple_pattern_array_offset draw_params_payload.w\n\n";

	if (!properties.constant_offsets.empty())
	{
		OS << "layout(std430, set=1, binding=" << vk_prog->binding_table.cbuf_location << ") uniform FragmentConstantsBuffer\n";
		OS << "{\n";
		OS << "	vec4 fc[];\n";
		OS << "};\n";
		OS << "#define _fetch_constant(x) fc[x + _fs_constants_offset]\n\n";
	}

	OS <<
		"layout(std430, set=1, binding=" << vk_prog->binding_table.context_buffer_location << ") uniform FragmentStateBuffer\n"
		"{\n"
		"	fragment_context_t fs_contexts[];\n"
		"};\n\n";

	OS << "layout(std430, set=1, binding=" << vk_prog->binding_table.tex_param_location << ") uniform TextureParametersBuffer\n";
	OS << "{\n";
	OS << "	sampler_info texture_parameters[];\n";
	OS << "};\n\n";

	OS << "layout(std430, set=1, binding=" << vk_prog->binding_table.polygon_stipple_params_location << ") readonly buffer RasterizerHeap\n";
	OS << "{\n";
	OS << "	uvec4 stipple_pattern[];\n";
	OS << "};\n\n";

	if (m_prog.ctrl & RSX_SHADER_CONTROL_PROGRAMMABLE_BLENDING)
	{
		OS <<
			"layout(push_constant) uniform push_constants_block\n"
			"{\n"
			"	layout(offset = 4) uint blend_eqn;\n"
			"	uint blend_sfactors;\n"
			"	uint blend_dfactors;\n"
			"	vec4 blend_constants;\n"
			"};\n\n";

		vk::glsl::program_input push_constants
		{
			.domain = glsl::glsl_fragment_program,
			.type = vk::glsl::input_type_push_constant,
			.bound_data = vk::glsl::push_constant_ref{ .offset = 4, .size = 28 },
			.set = vk::glsl::binding_set_index_fragment,
			.location = umax,
			.name = "push_constants_block"
		};
		inputs.push_back(std::move(push_constants));
	}

	vk::glsl::program_input in
	{
		.domain = glsl::glsl_fragment_program,
		.set = vk::glsl::binding_set_index_fragment
	};

	if (!properties.constant_offsets.empty())
	{
		in.location = vk_prog->binding_table.cbuf_location;
		in.name = "FragmentConstantsBuffer";
		in.type = vk::glsl::input_type_uniform_buffer,
		inputs.push_back(in);
	}

	in.location = vk_prog->binding_table.context_buffer_location;
	in.name = "FragmentStateBuffer";
	in.type = vk::glsl::input_type_uniform_buffer;
	inputs.push_back(in);

	in.location = vk_prog->binding_table.tex_param_location;
	in.name = "TextureParametersBuffer";
	in.type = vk::glsl::input_type_uniform_buffer;
	inputs.push_back(in);

	in.location = vk_prog->binding_table.polygon_stipple_params_location;
	in.type = vk::glsl::input_type_storage_buffer;
	in.name = "RasterizerHeap";
	inputs.push_back(in);
}

void VKFragmentDecompilerThread::insertGlobalFunctions(fmt::text_writer &OS)
{
	m_shader_props.domain = glsl::glsl_fragment_program;
	m_shader_props.require_lit_emulation = properties.has_lit_op;
	m_shader_props.fp32_outputs = !!(m_prog.ctrl & CELL_GCM_SHADER_CONTROL_32_BITS_EXPORTS);
	m_shader_props.require_depth_conversion = properties.redirected_sampler_mask != 0;
	m_shader_props.require_wpos = !!(properties.in_register_mask & in_wpos);
	m_shader_props.require_texture_ops = properties.has_tex_op;
	m_shader_props.require_tex_shadow_ops = properties.shadow_sampler_mask != 0;
	m_shader_props.require_msaa_ops = m_prog.texture_state.multisampled_textures != 0;
	m_shader_props.require_texture_expand = properties.has_exp_tex_op;
	m_shader_props.require_srgb_to_linear = properties.has_upg;
	m_shader_props.require_linear_to_srgb = properties.has_pkg;
	m_shader_props.require_fog_read = properties.in_register_mask & in_fogc;
	m_shader_props.emulate_shadow_compare = device_props.emulate_depth_compare;

	m_shader_props.low_precision_tests = device_props.has_low_precision_rounding && !(m_prog.ctrl & RSX_SHADER_CONTROL_ATTRIBUTE_INTERPOLATION);
	m_shader_props.disable_early_discard = glsl::g_glsl_bytecode != glsl::glsl_bytecode_spirv || !vk::is_NVIDIA(vk::get_driver_vendor());
	m_shader_props.supports_native_fp16 = device_props.has_native_half_support;

	m_shader_props.ROP_output_rounding = (g_cfg.video.shader_precision != gpu_preset_level::low) && !!(m_prog.ctrl & RSX_SHADER_CONTROL_8BIT_FRAMEBUFFER);
	m_shader_props.ROP_sRGB_packing = !!(m_prog.ctrl & RSX_SHADER_CONTROL_SRGB_FRAMEBUFFER);
	m_shader_props.ROP_alpha_test = !!(m_prog.ctrl & RSX_SHADER_CONTROL_ALPHA_TEST);
	m_shader_props.ROP_alpha_to_coverage_test = !!(m_prog.ctrl & RSX_SHADER_CONTROL_ALPHA_TO_COVERAGE);
	m_shader_props.ROP_polygon_stipple_test = !!(m_prog.ctrl & RSX_SHADER_CONTROL_POLYGON_STIPPLE);
	m_shader_props.ROP_discard = !!(m_prog.ctrl & RSX_SHADER_CONTROL_USES_KIL);
	m_shader_props.ROP_channel_remap = !!(m_prog.ctrl & RSX_SHADER_CONTROL_ROP_OUTPUT_REMAP);
	m_shader_props.ROP_programmable_blend = !!(m_prog.ctrl & RSX_SHADER_CONTROL_PROGRAMMABLE_BLENDING);

	m_shader_props.require_tex1D_ops = properties.has_tex1D;
	m_shader_props.require_tex2D_ops = properties.has_tex2D;
	m_shader_props.require_tex3D_ops = properties.has_tex3D;
	m_shader_props.require_shadowProj_ops = properties.shadow_sampler_mask != 0 && properties.has_texShadowProj;
	m_shader_props.require_alpha_kill = !!(m_prog.ctrl & RSX_SHADER_CONTROL_TEXTURE_ALPHA_KILL);
	m_shader_props.require_color_format_convert = !!(m_prog.ctrl & RSX_SHADER_CONTROL_TEXTURE_FORMAT_CONVERT);
	m_shader_props.emulate_depth_compare = !!(m_prog.ctrl & RSX_SHADER_CONTROL_EMULATE_DEPTH_COMPARE);
	m_shader_props.ROP_output_multisampled = !!(m_prog.ctrl & RSX_SHADER_CONTROL_ROP_MULTISAMPLED);

	// Declare global constants
	if (m_shader_props.require_fog_read)
	{
		OS <<
			"#define fog_param0 fs_contexts[_fs_context_offset].fog_param0\n"
			"#define fog_param1 fs_contexts[_fs_context_offset].fog_param1\n"
			"#define fog_mode fs_contexts[_fs_context_offset].fog_mode\n\n";
	}

	if (m_shader_props.require_wpos)
	{
		OS <<
			"#define wpos_scale fs_contexts[_fs_context_offset].wpos_scale\n"
			"#define wpos_bias fs_contexts[_fs_context_offset].wpos_bias\n\n";
	}

	OS <<
		"#define texture_base_index _fs_texture_base_index\n"
		"#define TEX_PARAM(index) texture_parameters_##index\n\n";

	glsl::insert_glsl_legacy_function(OS, m_shader_props);

	if (m_shader_props.require_depth_conversion && glsl::g_glsl_bytecode != glsl::glsl_bytecode_spirv)
	{
		// Direct3D samples no integers, which the stencil is: it is read by
		// texel. Its view has it in green
		OS <<
			"int _zs_texel(const in float coord, const in int size) { return int(clamp(coord, 0., 0.999999) * float(size)); }\n"
			"ivec2 _zs_texel(const in vec2 coord, const in ivec2 size) { return ivec2(clamp(coord, vec2(0.), vec2(0.999999)) * vec2(size)); }\n"
			"ivec3 _zs_texel(const in vec3 coord, const in ivec3 size) { return ivec3(clamp(coord, vec3(0.), vec3(0.999999)) * vec3(size)); }\n"
			"#undef ZS_READ\n"
			"#define ZS_READ(index, coord) vec2(texture(TEX_NAME(index), coord).r, _zs_stencil_##index(coord))\n";

		for (const ParamType& PT : m_parr.params[PF_PARAM_UNIFORM])
		{
			if (!PT.type.starts_with("sampler"))
			{
				continue;
			}

			for (const ParamItem& PI : PT.items)
			{
				// (a cube's faces have no texels by number: it is without)
				const int index = vk::get_texture_index(PI.name);
				OS << "#define _zs_stencil_" << index << "(coord) ";

				if (PT.type == "samplerCube")
				{
					OS << "0.\n";
				}
				else
				{
					OS << "float(texelFetch(TEX_NAME_STENCIL(" << index << "), _zs_texel(coord, textureSize(TEX_NAME_STENCIL(" << index << "), 0)), 0).y)\n";
				}
			}
		}

		OS << "\n";
	}
}

void VKFragmentDecompilerThread::insertMainStart(fmt::text_writer & OS)
{
	std::set<std::string> output_registers;
	if (m_prog.ctrl & CELL_GCM_SHADER_CONTROL_32_BITS_EXPORTS)
	{
		output_registers = { "r0", "r2", "r3", "r4" };
	}
	else
	{
		output_registers = { "h0", "h4", "h6", "h8" };
	}

	if (m_prog.ctrl & CELL_GCM_SHADER_CONTROL_DEPTH_EXPORT)
	{
		output_registers.insert("r1");
	}

	std::string registers;
	std::string reg_type;
	const auto half4 = getHalfTypeName(4);
	for (auto &reg_name : output_registers)
	{
		const auto type = (reg_name[0] == 'r' || !device_props.has_native_half_support)? "vec4" : half4;
		if (reg_type == type) [[likely]]
		{
			registers += ", " + reg_name + " = " + type + "(0.)";
		}
		else
		{
			if (!registers.empty())
				registers += ";\n";

			registers += type + " " + reg_name + " = " + type + "(0.)";
		}

		reg_type = type;
	}

	if (!registers.empty())
	{
		OS << registers << ";\n";
	}

	OS << "void fs_main()\n";
	OS << "{\n";

	for (const ParamType& PT : m_parr.params[PF_PARAM_NONE])
	{
		for (const ParamItem& PI : PT.items)
		{
			if (output_registers.find(PI.name) != output_registers.end())
				continue;

			OS << "	" << PT.type << " " << PI.name;
			if (!PI.value.empty())
				OS << " = " << PI.value;

			OS << ";\n";
		}
	}

	if (properties.has_w_access)
		OS << "	float in_w = (1. / gl_FragCoord.w);\n";

	if (properties.in_register_mask & in_ssa)
		OS << "	vec4 ssa = gl_FrontFacing ? vec4(1.) : vec4(-1.);\n";

	if (properties.in_register_mask & in_wpos)
		OS << "	vec4 wpos = get_wpos();\n";

	if (properties.in_register_mask & in_fogc)
		OS << "	vec4 fogc = fetch_fog_value(fog_mode);\n";

	if (m_prog.two_sided_lighting)
	{
		if (properties.in_register_mask & in_diff_color)
			OS << "	vec4 diff_color = gl_FrontFacing ? diff_color0 : diff_color1;\n";

		if (properties.in_register_mask & in_spec_color)
			OS << "	vec4 spec_color = gl_FrontFacing ? spec_color0 : spec_color1;\n";
	}

	for (u16 i = 0, mask = (properties.common_access_sampler_mask | properties.shadow_sampler_mask); mask != 0; ++i, mask >>= 1)
	{
		if (!(mask & 1))
		{
			continue;
		}

		OS << "	const sampler_info texture_parameters_" << i << " = texture_parameters[texture_base_index + " << i << "];\n";
	}
}

void VKFragmentDecompilerThread::insertMainEnd(fmt::text_writer & OS)
{
	OS << "}\n\n";

	if (m_prog.ctrl & RSX_SHADER_CONTROL_LOGIC_OP)
	{
		// The colour in eight bits a channel and what it is drawn over, by
		// the operation's table of truth: from its lowest bit on, what
		// comes of both set, of the colour's alone, of the other's alone,
		// and of none
		OS <<
			"vec4 logic_combine(const in vec4 color, const in vec4 over, const in uint table)\n"
			"{\n"
			"	const uvec4 s = uvec4(floor(clamp(color, vec4(0.), vec4(1.)) * 255. + 0.5));\n"
			"	const uvec4 d = uvec4(floor(over * 255. + 0.5));\n"
			"	uvec4 bits = uvec4(0u);\n"
			"	if ((table & 1u) != 0u) bits |= s & d;\n"
			"	if ((table & 2u) != 0u) bits |= s & ~d;\n"
			"	if ((table & 4u) != 0u) bits |= ~s & d;\n"
			"	if ((table & 8u) != 0u) bits |= ~s & ~d;\n"
			"	return vec4(bits & uvec4(255u)) / 255.;\n"
			"}\n\n";
	}

	OS << "void main()\n";
	OS << "{\n";

	constexpr u32 ROP_control_access_options =
		RSX_SHADER_CONTROL_ALPHA_TEST |
		RSX_SHADER_CONTROL_EMULATE_DEPTH_COMPARE |
		RSX_SHADER_CONTROL_ROP_OUTPUT_REMAP |
		RSX_SHADER_CONTROL_LOGIC_OP |
		RSX_SHADER_CONTROL_PROGRAMMABLE_BLENDING;

	if (m_prog.ctrl & ROP_control_access_options)
	{
		OS << "	const uint rop_control = fs_contexts[_fs_context_offset].rop_control;\n";

		if (m_prog.ctrl & RSX_SHADER_CONTROL_ALPHA_TEST)
		{
			OS << "	const float alpha_ref = fs_contexts[_fs_context_offset].alpha_ref;\n";
		}

		OS << "\n";
	}

	::glsl::insert_rop_init(OS, m_prog.mrt_buffers_count);

	OS << "\n" << "	fs_main();\n\n";

	if (m_prog.ctrl & RSX_SHADER_CONTROL_DISABLE_EARLY_Z)
	{
		// This is effectively unreachable code, but good enough to trick the GPU to skip early Z
		// For vulkan, depth export has stronger semantics than discard.
		OS <<
			"	// Insert pseudo-barrier sequence to disable early-Z\n"
			"	gl_FragDepth = gl_FragCoord.z;\n\n";
	}

	glsl::insert_rop(OS, m_shader_props);

	if (m_prog.ctrl & RSX_SHADER_CONTROL_LOGIC_OP)
	{
		for (u32 i = 0; i < m_prog.mrt_buffers_count; ++i)
		{
			OS << "	ocol" << i << " = logic_combine(ocol" << i << ", texelFetch(logic_from_" << i <<
				", ivec2(gl_FragCoord.xy), 0), _get_bits(rop_control, MRT_BLEND_TARGETS_OFFSET, MRT_BLEND_TARGETS_LENGTH));\n";
		}

		OS << "\n";
	}

	if (m_prog.ctrl & RSX_SHADER_CONTROL_UPSCALER_MOTION)
	{
		// From where the fragment is to where it was, each a place in the
		// picture from -1 to 1 (the renderer says what that is in pixels);
		// what was behind the eye the frame before has not moved
		OS <<
			"	upscaler_motion = (upscaler_before.w > 0. && upscaler_now.w > 0.)\n"
			"		? vec4(upscaler_before.xy / upscaler_before.w - upscaler_now.xy / upscaler_now.w, 0., 1.)\n"
			"		: vec4(0., 0., 0., 1.);\n\n";
	}

	if (m_prog.ctrl & CELL_GCM_SHADER_CONTROL_DEPTH_EXPORT)
	{
		if (m_parr.HasParam(PF_PARAM_NONE, "vec4", "r1"))
		{
			// NOTE: Depth writes are always from a fp32 register. See issues section on nvidia's NV_fragment_program spec
			// https://www.khronos.org/registry/OpenGL/extensions/NV/NV_fragment_program.txt

			// NOTE: Depth writes in OpenGL (and by extension RSX) are clamped to 0,1 range.
			// Indeed, hardware tests on realhw prove that even in depth float mode, values outside this range are clamped.
			OS << "	gl_FragDepth = _saturate(r1.z);\n";
		}
		else
		{
			//Input not declared. Leave commented to assist in debugging the shader
			OS << "	//gl_FragDepth = r1.z;\n";
		}
	}

	OS << "}\n";
}

void VKFragmentDecompilerThread::Task()
{
	m_shader = Decompile();
	vk_prog->SetInputs(inputs);
}

VKFragmentProgram::VKFragmentProgram() = default;

VKFragmentProgram::~VKFragmentProgram()
{
	Delete();
}

void VKFragmentProgram::Decompile(const RSXFragmentProgram& prog)
{
	rsx_fp_patch_actions(prog.get_data(), prog.ucode_length, &patch_actions);

	u32 size;
	std::string source;
	VKFragmentDecompilerThread decompiler(source, parr, prog, size, *this);

	// Half registers are kept in floats and clamped, as on a GPU without
	// 16-bit floats, whatever the GPU has: libretro-common's shader compiler
	// has no 16-bit float type yet. Only the low precision setting ever used
	// the native ones.
	decompiler.device_props.has_native_half_support = false;

	if (glsl::g_glsl_bytecode == glsl::glsl_bytecode_spirv)
	{
		decompiler.device_props.emulate_depth_compare = !vk::get_current_renderer()->get_formats_support().d24_unorm_s8;
		decompiler.device_props.has_low_precision_rounding = vk::is_NVIDIA(vk::get_driver_vendor());
	}
	else
	{
		// Direct3D: every GPU has the 24-bit depth format with stencil, and
		// there is no Vulkan device here to ask
		decompiler.device_props.emulate_depth_compare = false;
		decompiler.device_props.has_low_precision_rounding = false;
		decompiler.point_coord_name = "point_coord_in";
	}
	decompiler.Task();

	constant_offsets = std::move(decompiler.properties.constant_offsets);
	shader.create(::glsl::program_domain::glsl_fragment_program, std::move(source));
}

void VKFragmentProgram::Compile()
{
	if (g_cfg.video.log_programs)
		fs::write_file(fs::get_cache_dir() + "shaderlog/FragmentProgram" + std::to_string(id) + ".spirv", fs::rewrite, shader.get_source());
	handle = shader.compile();
}

void VKFragmentProgram::Delete()
{
	shader.destroy();
}

void VKFragmentProgram::SetInputs(std::vector<vk::glsl::program_input>& inputs)
{
	for (auto &it : inputs)
	{
		uniforms.push_back(it);
	}
}
