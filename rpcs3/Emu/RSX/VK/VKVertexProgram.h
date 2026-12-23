#pragma once
#include "../Program/VertexProgramDecompiler.h"
#include "VKProgramPipeline.h"
#include "vkutils/pipeline_binding_table.h"

namespace vk
{
	class shader_interpreter;
}

struct VKVertexDecompilerThread : public VertexProgramDecompiler
{
	friend class vk::shader_interpreter;

	std::string &m_shader;
	std::vector<vk::glsl::program_input> inputs;
	class VKVertexProgram *vk_prog;

	struct
	{
		bool emulate_conditional_rendering{false};
	}
	m_device_props;

protected:
	std::string getFloatTypeName(usz elementCount) override;
	std::string getIntTypeName(usz elementCount) override;
	std::string getFunction(FUNCTION f) override;
	std::string compareFunction(COMPARE f, std::string_view Op0, std::string_view Op1, bool scalar) override;

	void insertHeader(fmt::text_writer& OS) override;
	void insertInputs(fmt::text_writer& OS, const std::vector<ParamType>& inputs) override;
	void insertConstants(fmt::text_writer& OS, const std::vector<ParamType>& constants) override;
	void insertOutputs(fmt::text_writer& OS, const std::vector<ParamType>& outputs) override;
	void insertMainStart(fmt::text_writer& OS) override;
	void insertMainEnd(fmt::text_writer& OS) override;

	void prepareBindingTable();

	const RSXVertexProgram &rsx_vertex_program;
public:
	VKVertexDecompilerThread(const RSXVertexProgram& prog, std::string& shader, ParamArray&, class VKVertexProgram& dst)
		: VertexProgramDecompiler(prog)
		, m_shader(shader)
		, vk_prog(&dst)
		, rsx_vertex_program(prog)
	{
	}

	void Task();
	const std::vector<vk::glsl::program_input>& get_inputs() { return inputs; }

	void insertFSExport(fmt::text_writer& OS);
	u32 wide_primitives() const;
	bool upscaler_motion();
	bool instanced_direct3d() const;
};

class VKVertexProgram : public rsx::VertexProgramBase
{
public:
	VKVertexProgram();
	~VKVertexProgram();

	ParamArray parr;
	VkShaderModule handle = nullptr;
	vk::glsl::shader shader;
	std::vector<vk::glsl::program_input> uniforms;

	// Quick attribute indices
	struct
	{
		u32 context_buffer_location = umax;        // Vertex program context
		u32 cr_pred_buffer_location = umax;        // Conditional rendering predicate
		u32 vertex_buffers_location = umax;        // Vertex input streams (3)
		u32 cbuf_location = umax;                  // Vertex program constants register file
		u32 instanced_lut_buffer_location = umax;  // Instancing redirection table
		u32 instanced_cbuf_location = umax;        // Instancing constants register file
		u32 vtex_location[4];                      // Vertex textures (inf)
		u32 upscaler_before_location = umax;       // The frame before's scale and offset, then its constants (RSX_SHADER_CONTROL_UPSCALER_MOTION)

	} binding_table;

	void Decompile(const RSXVertexProgram& prog);
	void Compile();
	void SetInputs(std::vector<vk::glsl::program_input>& inputs);

	u32 Flags() const { return m_ctrl; }

private:
	void Delete();

	u32 m_ctrl = 0u;
};
