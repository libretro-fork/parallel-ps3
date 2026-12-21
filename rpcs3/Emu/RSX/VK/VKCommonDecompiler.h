#pragma once
#include "../Program/GLSLTypes.h"

namespace vk
{
	using namespace ::glsl;

	int get_varying_register_location(std::string_view varying_register_name);

	// Written for Direct3D bytecode, a fragment program reads its place
	// within a point sprite from this input: one past the last varying
	constexpr int point_coord_location_direct3d = 16;

	int get_texture_index(std::string_view name);
}
