#pragma once
#include "../Program/GLSLTypes.h"

namespace vk
{
	using namespace ::glsl;

	int get_varying_register_location(std::string_view varying_register_name);

	// Written for Direct3D bytecode, a fragment program reads its place
	// within a point sprite from this input: one past the last varying
	constexpr int point_coord_location_direct3d = 16;
	// A vertex's place now and the frame before, for the motion a temporal
	// upscaler is given (RSX_SHADER_CONTROL_UPSCALER_MOTION)
	constexpr int upscaler_now_location = 17;
	constexpr int upscaler_before_location = 18;

	// Written for Direct3D bytecode, a fragment program's textures are
	// declared in this set, at bindings that are their registers (t and s 0
	// to 15, the stencil mirrors t16 to t31), and what it reads from buffers
	// from this binding on (t32, ...)
	constexpr u32 fragment_texture_set_direct3d = 2;
	constexpr u32 fragment_buffer_binding_direct3d = 32;

	int get_texture_index(std::string_view name);
}
