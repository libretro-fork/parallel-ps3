#include "stdafx.h"

#include "VKVertexProgram.h"
#include "VKCommonDecompiler.h"
#include "VKHelpers.h"
#include "vkutils/device.h"
#include "../Program/GLSLCommon.h"
#include "Emu/system_config.h"

std::string VKVertexDecompilerThread::getFloatTypeName(usz elementCount)
{
	return glsl::getFloatTypeNameImpl(elementCount);
}

std::string VKVertexDecompilerThread::getIntTypeName(usz /*elementCount*/)
{
	return "ivec4";
}

std::string VKVertexDecompilerThread::getFunction(FUNCTION f)
{
	return glsl::getFunctionImpl(f);
}

std::string VKVertexDecompilerThread::compareFunction(COMPARE f, std::string_view Op0, std::string_view Op1, bool scalar)
{
	return glsl::compareFunctionImpl(f, Op0, Op1, scalar);
}

void VKVertexDecompilerThread::prepareBindingTable()
{
	u32 location = 0;
	vk_prog->binding_table.vertex_buffers_location = location;
	location += 3; // Persistent verts, volatile and layout data

	vk_prog->binding_table.context_buffer_location = location++;
	if (m_device_props.emulate_conditional_rendering)
	{
		vk_prog->binding_table.cr_pred_buffer_location = location++;
	}

	std::memset(vk_prog->binding_table.vtex_location, 0xff, sizeof(vk_prog->binding_table.vtex_location));

	for (const ParamType& PT : m_parr.params[PF_PARAM_UNIFORM])
	{
		const bool is_texture_type = PT.type.starts_with("sampler");

		for (const ParamItem& PI : PT.items)
		{
			if (is_texture_type)
			{
				const int id = vk::get_texture_index(PI.name);
				vk_prog->binding_table.vtex_location[id] = location++;
				continue;
			}

			if (PI.name.starts_with("vc["))
			{
				if (!(m_prog.ctrl & RSX_SHADER_CONTROL_INSTANCED_CONSTANTS))
				{
					vk_prog->binding_table.cbuf_location = location++;
					continue;
				}

				vk_prog->binding_table.instanced_lut_buffer_location = location++;
				vk_prog->binding_table.instanced_cbuf_location = location++;
				continue;
			}
		}
	}

	if (upscaler_motion())
	{
		vk_prog->binding_table.upscaler_before_location = location++;
	}
}

bool VKVertexDecompilerThread::instanced_direct3d() const
{
	// Direct3D 11 has no view of a buffer from a place that is another at
	// every draw: it is given all of the buffer, and the program the place
	return glsl::g_glsl_bytecode != glsl::glsl_bytecode_spirv &&
		(m_prog.ctrl & RSX_SHADER_CONTROL_INSTANCED_CONSTANTS);
}

bool VKVertexDecompilerThread::upscaler_motion()
{
	// Where a vertex was the frame before is the program run with that
	// frame's constants: for a program that puts a position out, and has
	// its constants of its own
	return (m_prog.ctrl & RSX_SHADER_CONTROL_UPSCALER_MOTION) &&
		!(m_prog.ctrl & (RSX_SHADER_CONTROL_INSTANCED_CONSTANTS | RSX_SHADER_CONTROL_INTERPRETER_MODEL)) &&
		m_parr.HasParam(PF_PARAM_OUT, "vec4", "dst_reg0");
}

void VKVertexDecompilerThread::insertHeader(fmt::text_writer& OS)
{
	prepareBindingTable();

	OS <<
		"#version 450\n\n"
		"#extension GL_EXT_scalar_block_layout : require\n"
		"#extension GL_EXT_uniform_buffer_unsized_array : require\n"
		"#extension GL_ARB_separate_shader_objects : enable\n\n";

	glsl::insert_subheader_block(OS);

	OS <<
		// Variable redirection
		"#define get_draw_params() draw_parameters[draw_parameters_offset]\n"
		"#define vs_context_offset get_draw_params().vs_context_offset\n\n"
		// Helpers
		"#define get_vertex_context() vertex_contexts[vs_context_offset]\n"
		"#define get_user_clip_config() get_vertex_context().user_clip_configuration_bits\n\n";

	OS <<
		"layout(std430, set=0, binding=" << vk_prog->binding_table.context_buffer_location << ") uniform VertexContextBuffer\n"
		"{\n"
		"	vertex_context_t vertex_contexts[];\n"
		"};\n\n";

	vk::glsl::program_input context_input
	{
		.domain = glsl::glsl_vertex_program,
		.type = vk::glsl::input_type_uniform_buffer,
		.set = vk::glsl::binding_set_index_vertex,
		.location = vk_prog->binding_table.context_buffer_location,
		.name = "VertexContextBuffer"
	};
	inputs.push_back(std::move(context_input));

	if (m_device_props.emulate_conditional_rendering)
	{
		OS <<
			"layout(std430, set=0, binding=" << vk_prog->binding_table.cr_pred_buffer_location << ") readonly restrict buffer EXT_Conditional_Rendering\n"
			"{\n"
			"	uint cr_predicate_value;\n"
			"};\n\n";

		vk::glsl::program_input predicate_input
		{
			.domain = glsl::glsl_vertex_program,
			.type = vk::glsl::input_type_storage_buffer,
			.set = vk::glsl::binding_set_index_vertex,
			.location = vk_prog->binding_table.cr_pred_buffer_location,
			.name = "EXT_Conditional_Rendering"
		};
		inputs.push_back(std::move(predicate_input));
	}

	OS <<
		"layout(std430, set=0, binding=" << vk_prog->binding_table.vertex_buffers_location + 2 << ") readonly restrict buffer DrawParametersBuffer\n"
		"{\n"
		"	draw_parameters_t draw_parameters[];\n"
		"};\n\n";

	vk::glsl::program_input layouts_input
	{
		.domain = glsl::glsl_vertex_program,
		.type = vk::glsl::input_type_storage_buffer,
		.set = vk::glsl::binding_set_index_vertex,
		.location = vk_prog->binding_table.vertex_buffers_location + 2,
		.name = "DrawParametersBuffer"
	};
	inputs.push_back(std::move(layouts_input));

	OS <<
		"layout(push_constant) uniform push_constants_block\n"
		"{\n"
		"	uint draw_parameters_offset;\n";

	if (wide_primitives())
	{
		// Where the draw's list of vertices is in the persistent stream,
		// and what a pixel of a point's size or the line's width is in
		// clip space
		OS <<
			"	uint wide_list_offset;\n"
			"	float wide_extent_x;\n"
			"	float wide_extent_y;\n";
	}
	else if (instanced_direct3d())
	{
		// Where the draw's are in the two buffers of all such draws
		OS <<
			"	uint instance_lookup_offset;\n"
			"	uint instance_constants_offset;\n";
	}

	OS <<
		"};\n\n";

	vk::glsl::program_input push_constants
	{
		.domain = glsl::glsl_vertex_program,
		.type = vk::glsl::input_type_push_constant,
		.bound_data = vk::glsl::push_constant_ref{ .offset = 0, .size = 4 },
		.set = vk::glsl::binding_set_index_vertex,
		.location = umax,
		.name = "push_constants_block"
	};
	inputs.push_back(std::move(push_constants));
}

void VKVertexDecompilerThread::insertInputs(fmt::text_writer& OS, const std::vector<ParamType>& /*inputs*/)
{
	static const char* input_streams[] =
	{
		"persistent_input_stream",    // Data stream with persistent vertex data (cacheable)
		"volatile_input_stream"      // Data stream with per-draw data (registers and immediate draw data)
	};

	u32 location = vk_prog->binding_table.vertex_buffers_location;
	for (const auto& stream : input_streams)
	{
		OS << "layout(set=0, binding=" << location << ") uniform usamplerBuffer " << stream << ";\n";

		this->inputs.push_back(vk::glsl::program_input
		{
			.domain = glsl::glsl_vertex_program,
			.type = vk::glsl::input_type_texel_buffer,
			.set = vk::glsl::binding_set_index_vertex,
			.location = location++,
			.name = stream
		});
	}
}

void VKVertexDecompilerThread::insertConstants(fmt::text_writer& OS, const std::vector<ParamType>& constants)
{
	vk::glsl::program_input in
	{
		.domain = ::glsl::glsl_vertex_program,
		.set = vk::glsl::binding_set_index_vertex
	};

	for (const ParamType &PT : constants)
	{
		for (const ParamItem &PI : PT.items)
		{
			if (PI.name.starts_with("vc["))
			{
				if (!(m_prog.ctrl & RSX_SHADER_CONTROL_INSTANCED_CONSTANTS))
				{
					OS << "layout(std430, set=0, binding=" << vk_prog->binding_table.cbuf_location << ") uniform VertexConstantsBuffer\n";
					OS << "{\n";
					OS << "	vec4 vc[];\n";
					OS << "};\n\n";

					in.location = vk_prog->binding_table.cbuf_location;
					in.name = "VertexConstantsBuffer";
					in.type = vk::glsl::input_type_uniform_buffer;

					inputs.push_back(in);
					continue;
				}
				else
				{
					// 1. Bind indirection lookup buffer
					OS << "layout(std430, set=0, binding=" << vk_prog->binding_table.instanced_lut_buffer_location << ") readonly restrict buffer InstancingData\n";
					OS << "{\n";
					OS << "	int constants_addressing_lookup[];\n";
					OS << "};\n\n";

					in.location = vk_prog->binding_table.instanced_lut_buffer_location;
					in.name = "InstancingData";
					in.type = vk::glsl::input_type_storage_buffer;
					inputs.push_back(in);

					// 2. Bind actual constants buffer
					OS << "layout(std430, set=0, binding=" << vk_prog->binding_table.instanced_cbuf_location << ") readonly restrict buffer VertexConstantsBuffer\n";
					OS << "{\n";
					OS << "	vec4 instanced_constants_array[];\n";
					OS << "};\n\n";

					OS << "#define CONSTANTS_ARRAY_LENGTH " << (properties.has_indexed_constants ? 468 : ::size32(m_constant_ids)) << "\n\n";

					in.location = vk_prog->binding_table.instanced_cbuf_location;
					in.name = "VertexConstantsBuffer";
					in.type = vk::glsl::input_type_storage_buffer;
					inputs.push_back(in);
					continue;
				}
			}

			if (PT.type.starts_with("sampler"))
			{
				const int id = vk::get_texture_index(PI.name);
				in.location = vk_prog->binding_table.vtex_location[id];
				in.name = PI.name;
				in.type = vk::glsl::input_type_texture;

				inputs.push_back(in);

				auto samplerType = PT.type;

				if (m_prog.texture_state.multisampled_textures) [[ unlikely ]]
				{
					// "vtex" and the unit's number
					const int index = vk::get_texture_index(PI.name);

					if (m_prog.texture_state.multisampled_textures & (1 << index))
					{
						if (samplerType != "sampler1D" && samplerType != "sampler2D")
						{
							rsx_log.error("Unexpected multisampled sampler type '%s'", samplerType);
						}

						samplerType = "sampler2DMS";
					}
				}

				OS << "layout(set=0, binding=" << in.location << ") uniform " << samplerType << " " << PI.name << ";\n";
			}
		}
	}
}

static const vertex_reg_info reg_table[] =
{
	{ "gl_Position", false, "dst_reg0", "", false },
	//Technically these two are for both back and front
	{ "diff_color", true, "dst_reg1", "", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_FRONTDIFFUSE | CELL_GCM_ATTRIB_OUTPUT_MASK_BACKDIFFUSE },
	{ "spec_color", true, "dst_reg2", "", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_FRONTSPECULAR | CELL_GCM_ATTRIB_OUTPUT_MASK_BACKSPECULAR },
	{ "diff_color1", true, "dst_reg3", "", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_FRONTDIFFUSE | CELL_GCM_ATTRIB_OUTPUT_MASK_BACKDIFFUSE },
	{ "spec_color1", true, "dst_reg4", "", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_FRONTSPECULAR | CELL_GCM_ATTRIB_OUTPUT_MASK_BACKSPECULAR },
	{ "fog_c", true, "dst_reg5", ".xxxx", true, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_FOG },
	//Warning: With spir-v if you declare clip distance var, you must assign a value even when its disabled! Runtime does not assign a default value
	{ "gl_ClipDistance[0]", false, "dst_reg5", ".y * user_clip_factor(0)", false, "is_user_clip_enabled(0)", "0.5", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_UC0 },
	{ "gl_ClipDistance[1]", false, "dst_reg5", ".z * user_clip_factor(1)", false, "is_user_clip_enabled(1)", "0.5", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_UC1 },
	{ "gl_ClipDistance[2]", false, "dst_reg5", ".w * user_clip_factor(2)", false, "is_user_clip_enabled(2)", "0.5", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_UC2 },
	{ "gl_PointSize", false, "dst_reg6", ".x", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_POINTSIZE },
	{ "gl_ClipDistance[3]", false, "dst_reg6", ".y * user_clip_factor(3)", false, "is_user_clip_enabled(3)", "0.5", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_UC3 },
	{ "gl_ClipDistance[4]", false, "dst_reg6", ".z * user_clip_factor(4)", false, "is_user_clip_enabled(4)", "0.5", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_UC4 },
	{ "gl_ClipDistance[5]", false, "dst_reg6", ".w * user_clip_factor(5)", false, "is_user_clip_enabled(5)", "0.5", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_UC5 },
	{ "tc0", true, "dst_reg7", "", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_TEX0 },
	{ "tc1", true, "dst_reg8", "", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_TEX1 },
	{ "tc2", true, "dst_reg9", "", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_TEX2 },
	{ "tc3", true, "dst_reg10", "", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_TEX3 },
	{ "tc4", true, "dst_reg11", "", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_TEX4 },
	{ "tc5", true, "dst_reg12", "", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_TEX5 },
	{ "tc6", true, "dst_reg13", "", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_TEX6 },
	{ "tc7", true, "dst_reg14", "", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_TEX7 },
	{ "tc8", true, "dst_reg15", "", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_TEX8 },
	{ "tc9", true, "dst_reg6", "", false, "", "", "", true, CELL_GCM_ATTRIB_OUTPUT_MASK_TEX9 }  // In this line, dst_reg6 is correct since dst_reg goes from 0 to 15.
};

void VKVertexDecompilerThread::insertOutputs(fmt::text_writer& OS, const std::vector<ParamType>& /*outputs*/)
{
	if (glsl::g_glsl_bytecode != glsl::glsl_bytecode_spirv)
	{
		// A game lays its depth down with one program and shades where the
		// depth is equal with another. Direct3D lets a driver work a sum out
		// one way in the one and another way in the other, unless told that
		// the position has to come out the same
		OS << "invariant gl_Position;\n";
	}

	for (auto &i : reg_table)
	{
		if (i.need_declare)
		{
			// All outputs must be declared always to allow setting default values.
			// NV4097_SET_SHADE_MODE applies to the front/back diffuse and specular colors.
			const bool flat_color = (m_prog.ctrl & RSX_SHADER_CONTROL_FLAT_SHADING) &&
				(i.name.starts_with("diff_color"sv) || i.name.starts_with("spec_color"sv));
			OS << "layout(location=" << vk::get_varying_register_location(i.name) << ") out "
				<< (flat_color ? "flat " : "") << "vec4 " << i.name << ";\n";
		}
	}

	if (!(m_prog.ctrl & RSX_SHADER_CONTROL_INTERPRETER_MODEL))
	{
		OS << "layout(location=" << vk::get_varying_register_location("usr") << ") out flat uvec4 draw_params_payload;\n";
	}

	if (wide_primitives() & RSX_SHADER_CONTROL_WIDE_POINTS)
	{
		// Where in the point a fragment is, which Direct3D does not say
		OS << "layout(location=" << vk::point_coord_location_direct3d << ") out vec2 point_coord_out;\n";
	}

	if (upscaler_motion())
	{
		// Where the vertex is and where it was the frame before, as it is
		// put out and before the frame's jitter
		OS << "layout(location=" << vk::upscaler_now_location << ") out vec4 upscaler_now;\n";
		OS << "layout(location=" << vk::upscaler_before_location << ") out vec4 upscaler_before;\n";
	}
}

u32 VKVertexDecompilerThread::wide_primitives() const
{
	// Direct3D rasterizes a point as one pixel and a line one pixel wide.
	// A point of a size and a line of a width are drawn as quads, six
	// vertices each, by a program made for it: it looks up which of the
	// game's vertices a corner stands for, runs for that vertex, and moves
	// the result out to the corner.
	return glsl::g_glsl_bytecode == glsl::glsl_bytecode_spirv
		? 0u
		: (m_prog.ctrl & (RSX_SHADER_CONTROL_WIDE_POINTS | RSX_SHADER_CONTROL_WIDE_LINES));
}

void VKVertexDecompilerThread::insertFSExport(fmt::text_writer& OS)
{
	OS <<
		"void write_fs_payload()\n"
		"{\n"
		"	draw_params_payload.x = get_draw_params().fs_constants_offset;\n"
		"	draw_params_payload.y = get_draw_params().fs_context_offset;\n"
		"	draw_params_payload.z = get_draw_params().fs_texture_base_index;\n"
		"	draw_params_payload.w = get_draw_params().fs_stipple_pattern_offset;\n"
		"}\n\n";
}

void VKVertexDecompilerThread::insertMainStart(fmt::text_writer& OS)
{
	glsl::shader_properties properties2{};
	properties2.domain = glsl::glsl_vertex_program;
	properties2.require_lit_emulation = properties.has_lit_op;
	properties2.require_clip_plane_functions = true;
	properties2.emulate_zclip_transform = true;
	if (glsl::g_glsl_bytecode == glsl::glsl_bytecode_spirv)
	{
		properties2.emulate_depth_clip_only = vk::g_render_device->get_shader_types_support().allow_float64;
		properties2.low_precision_tests = vk::is_NVIDIA(vk::get_driver_vendor());
		properties2.require_explicit_invariance = (vk::is_NVIDIA(vk::get_driver_vendor()) && g_cfg.video.shader_precision != gpu_preset_level::low);
	}
	// Direct3D bytecode: the depth range worked out in floats (it has no
	// doubles in shader model 5.0 without an optional feature), and none of
	// what one Vulkan driver wants
	properties2.require_instanced_render = !!(m_prog.ctrl & RSX_SHADER_CONTROL_INSTANCED_CONSTANTS) && !instanced_direct3d();

	if (upscaler_motion())
	{
		OS <<
			"#define _UPSCALER_MOTION\n"
			"bool _upscaler_before = false;\n"
			"uint _upscaler_before_at = 0;\n"
			"layout(std430, set=0, binding=" << vk_prog->binding_table.upscaler_before_location << ") uniform VertexConstantsBefore\n"
			"{\n"
			"	vec4 vc_before[];\n"
			"};\n\n";

		inputs.push_back(vk::glsl::program_input
		{
			.domain = ::glsl::glsl_vertex_program,
			.type = vk::glsl::input_type_uniform_buffer,
			.set = vk::glsl::binding_set_index_vertex,
			.location = vk_prog->binding_table.upscaler_before_location,
			.name = "VertexConstantsBefore"
		});
	}

	glsl::insert_glsl_legacy_function(OS, properties2);

	if (instanced_direct3d() && vk_prog->binding_table.instanced_cbuf_location != umax)
	{
		// As the prologue has it for Vulkan, from the draw's places on
		OS <<
			"#undef _fetch_constant\n"
			"vec4 _fetch_constant(const in int base_offset)\n"
			"{\n"
			"	const int at = constants_addressing_lookup[int(instance_lookup_offset) + (gl_InstanceIndex * CONSTANTS_ARRAY_LENGTH) + base_offset];\n"
			"	return instanced_constants_array[int(instance_constants_offset) + at];\n"
			"}\n\n"
			"vec4 _fetch_constant(const in uint base_offset)\n"
			"{\n"
			"	return _fetch_constant(int(base_offset));\n"
			"}\n\n";
	}

	if (wide_primitives())
	{
		OS <<
			"#define _DIRECT3D_WIDE_PRIMITIVES\n"
			"int _wide_vertex_id;\n"
			"float _wide_point_size;\n\n";
	}

	glsl::insert_vertex_input_fetch(OS, glsl::glsl_rules_vulkan);

	if (wide_primitives())
	{
		OS <<
			"uint _wide_word(const in int at)\n"
			"{\n"
			"	return texelFetch(persistent_input_stream, at).x |\n"
			"		(texelFetch(persistent_input_stream, at + 1).x << 8) |\n"
			"		(texelFetch(persistent_input_stream, at + 2).x << 16) |\n"
			"		(texelFetch(persistent_input_stream, at + 3).x << 24);\n"
			"}\n\n";
	}

	insertFSExport(OS);

	// Declare global registers with optional initialization
	std::string registers;
	if (ParamType *vec4Types = m_parr.SearchParam(PF_PARAM_OUT, "vec4"))
	{
		for (auto &PI : vec4Types->items)
		{
			if (registers.length())
				registers += ", ";
			else
				registers = "vec4 ";

			registers += PI.name;

			if (!PI.value.empty())
			{
				// Simplify default initialization
				if (PI.value == "vec4(0.0, 0.0, 0.0, 0.0)")
					registers += " = vec4(0.)";
				else
					registers += " = " + PI.value;
			}
		}
	}

	if (!registers.empty())
	{
		OS << registers << ";\n";
	}

	if ((wide_primitives() & RSX_SHADER_CONTROL_WIDE_LINES) || upscaler_motion())
	{
		// A line's program runs for both of its ends, and a program that
		// says where its vertex was runs for both frames: the registers as
		// they start out, for the second run
		OS << "\nvoid _wide_reset_registers()\n{\n";

		if (ParamType *vec4Types = m_parr.SearchParam(PF_PARAM_OUT, "vec4"))
		{
			for (auto &PI : vec4Types->items)
			{
				if (!PI.value.empty())
				{
					OS << "	" << PI.name << " = " << PI.value << ";\n";
				}
			}
		}

		OS << "}\n\n";
	}

	// Expand indexed uniform structs here. We don't need to commit registers - these are very rarely consumed anyway.
	OS <<
		"#define scale_offset_mat get_vertex_context().scale_offset_mat\n"
		"#define transform_branch_bits get_vertex_context().transform_branch_bits\n"
		"#define point_size get_vertex_context().point_size\n"
		"#define z_near get_vertex_context().z_near\n"
		"#define z_far get_vertex_context().z_far\n\n";

	OS << "void vs_main()\n";
	OS << "{\n";

	//Declare temporary registers, ignoring those mapped to outputs
	for (const ParamType& PT : m_parr.params[PF_PARAM_NONE])
	{
		for (const ParamItem& PI : PT.items)
		{
			if (PI.name.starts_with("dst_reg"))
				continue;

			OS << "	" << PT.type << " " << PI.name;
			if (!PI.value.empty())
				OS << " = " << PI.value;

			OS << ";\n";
		}
	}

	for (const ParamType& PT : m_parr.params[PF_PARAM_IN])
	{
		for (const ParamItem& PI : PT.items)
		{
			OS << "	vec4 " << PI.name << "= read_location(" << std::to_string(PI.location) << ");\n";
		}
	}

	OS << "\nuint xform_constants_offset = get_draw_params().xform_constants_offset;\n\n";
}

void VKVertexDecompilerThread::insertMainEnd(fmt::text_writer& OS)
{
	OS << "}\n\n";

	OS << "void main ()\n";
	OS << "{\n\n";

	if (m_device_props.emulate_conditional_rendering)
	{
		OS << "	if (cr_predicate_value == 0)\n";
		OS << "	{\n";
		OS << "		gl_Position = vec4(0., 0., 0., -1.);\n";
		OS << "		return;\n";
		OS << "}\n\n";
	}

	const u32 wide = wide_primitives();
	const bool wide_lines = (wide & RSX_SHADER_CONTROL_WIDE_LINES) && m_parr.HasParam(PF_PARAM_OUT, "vec4", "dst_reg0");

	if (wide)
	{
		// Six vertices a quad, as two triangles: corners 0 1 2, 2 1 3
		OS <<
			"	int wide_corner = gl_VertexIndex % 6;\n"
			"	int wide_primitive = gl_VertexIndex / 6;\n"
			"	if (wide_corner > 2) wide_corner = (wide_corner == 5) ? 3 : (5 - wide_corner);\n";

		if (wide & RSX_SHADER_CONTROL_WIDE_POINTS)
		{
			OS <<
				"	_wide_point_size = point_size;\n"
				"	_wide_vertex_id = int(_wide_word(int(wide_list_offset) + wide_primitive * 4));\n";
		}
		else
		{
			OS <<
				"	int wide_end = wide_corner >> 1;\n"
				"	int wide_list = int(wide_list_offset) + wide_primitive * 8;\n";

			if (wide_lines)
			{
				// The other end first: where it lands is all that is
				// wanted of it
				OS <<
					"	_wide_vertex_id = int(_wide_word(wide_list + (1 - wide_end) * 4));\n"
					"	vs_main();\n"
					"	vec4 wide_other = dst_reg0 * scale_offset_mat;\n"
					"	_wide_reset_registers();\n";
			}

			OS << "	_wide_vertex_id = int(_wide_word(wide_list + wide_end * 4));\n";
		}
	}

	const bool motion = upscaler_motion();

	if (motion)
	{
		// Where the vertex was: the program run with the frame before's
		// constants, and its place put through that frame's scale and
		// offset
		OS <<
			"	_upscaler_before_at = get_draw_params().reserved;\n"
			"	_upscaler_before = true;\n"
			"	vs_main();\n"
			"	upscaler_before = dst_reg0 * mat4(vc_before[_upscaler_before_at], vc_before[_upscaler_before_at + 1],\n"
			"		vc_before[_upscaler_before_at + 2], vc_before[_upscaler_before_at + 3]);\n"
			"	_upscaler_before = false;\n"
			"	_wide_reset_registers();\n";
	}

	OS << "	vs_main();\n\n";

	// FS payload
	OS << "write_fs_payload();\n\n";

	for (auto &i : reg_table)
	{
		if (!i.check_mask || i.test(rsx_vertex_program.output_mask))
		{
			if (m_parr.HasParam(PF_PARAM_OUT, "vec4", i.src_reg))
			{
				std::string condition = (!i.cond.empty()) ? "(" + i.cond + ") " : "";

				if (condition.empty() || i.default_val.empty())
				{
					if (!condition.empty()) condition = "if " + condition;
					OS << "	" << condition << ((wide && i.check_mask_value == CELL_GCM_ATTRIB_OUTPUT_MASK_POINTSIZE) ? "_wide_point_size"sv : std::string_view(i.name))
						<< " = " << i.src_reg << i.src_reg_mask << ";\n";
				}
				else
				{
					//Insert if-else condition
					OS << "	" << i.name << " = " << condition << "? " << i.src_reg << i.src_reg_mask << ": " << i.default_val << ";\n";
				}

				// Register was marked for output and a properly initialized source register exists
				// Nothing more to do
				continue;
			}
		}

		if (i.need_declare)
		{
			OS << "	" << i.name << " = vec4(0., 0., 0., 1.);\n";
		}
		else if (i.check_mask_value == CELL_GCM_ATTRIB_OUTPUT_MASK_POINTSIZE)
		{
			// Default point size if none was generated by the program
			OS << (wide ? "	_wide_point_size = point_size;\n" : "	gl_PointSize = point_size;\n");
		}
	}

	OS << "	gl_Position = gl_Position * scale_offset_mat;\n";

	if (motion)
	{
		// Then the frame's jitter: a part of a pixel, the same for every
		// vertex of the frame, in the renderer's two spare words
		OS <<
			"	upscaler_now = gl_Position;\n"
			"	gl_Position.xy += vec2(get_vertex_context().reserved[0], get_vertex_context().reserved[1]) * gl_Position.w;\n";
	}

	OS << "	gl_Position = apply_zclip_xform(gl_Position, z_near, z_far);\n";

	if (wide & RSX_SHADER_CONTROL_WIDE_POINTS)
	{
		OS <<
			"	vec2 wide_at = vec2(float(wide_corner & 1), float(wide_corner >> 1));\n"
			"	gl_Position.xy += (wide_at * 2. - 1.) * _wide_point_size * vec2(wide_extent_x, wide_extent_y) * gl_Position.w;\n"
			"	point_coord_out = vec2(wide_at.x, 1. - wide_at.y);\n";
	}
	else if (wide_lines)
	{
		// Across the line as it lies on the screen, half the width to
		// each side. Seen from the second end the line runs the other way,
		// and so would its sides.
		OS <<
			"	vec2 wide_along = (wide_other.xy * gl_Position.w - gl_Position.xy * wide_other.w) / vec2(wide_extent_x, wide_extent_y);\n"
			"	float wide_length = length(wide_along);\n"
			"	if (wide_length > 0.)\n"
			"	{\n"
			"		vec2 wide_across = vec2(-wide_along.y, wide_along.x) / wide_length;\n"
			"		float wide_side = (1. - 2. * float(wide_corner & 1)) * (1. - 2. * float(wide_end));\n"
			"		gl_Position.xy += wide_across * wide_side * vec2(wide_extent_x, wide_extent_y) * gl_Position.w;\n"
			"	}\n";
	}

	OS << "}\n";
}


void VKVertexDecompilerThread::Task()
{
	// Direct3D predicates a draw on a query by itself
	m_device_props.emulate_conditional_rendering = glsl::g_glsl_bytecode == glsl::glsl_bytecode_spirv && vk::emulate_conditional_rendering();
	m_shader = Decompile();
	vk_prog->SetInputs(inputs);
}

VKVertexProgram::VKVertexProgram() = default;

VKVertexProgram::~VKVertexProgram()
{
	Delete();
}

void VKVertexProgram::Decompile(const RSXVertexProgram& prog)
{
	m_ctrl = prog.ctrl;

	std::string source;
	VKVertexDecompilerThread decompiler(prog, source, parr, *this);
	decompiler.Task();

	has_indexed_constants = decompiler.properties.has_indexed_constants;
	constant_ids = std::vector<u16>(decompiler.m_constant_ids.begin(), decompiler.m_constant_ids.end());

	shader.create(::glsl::program_domain::glsl_vertex_program, std::move(source));
}

void VKVertexProgram::Compile()
{
	if (g_cfg.video.log_programs)
		fs::write_file(fs::get_cache_dir() + "shaderlog/VertexProgram" + std::to_string(id) + ".spirv", fs::rewrite, shader.get_source());
	handle = shader.compile();
}

void VKVertexProgram::Delete()
{
	shader.destroy();
}

void VKVertexProgram::SetInputs(std::vector<vk::glsl::program_input>& inputs)
{
	for (auto &it : inputs)
	{
		uniforms.push_back(it);
	}
}
