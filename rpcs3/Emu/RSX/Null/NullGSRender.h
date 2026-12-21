#pragma once
#include "Emu/RSX/GSRender.h"

class NullGSRender : public GSRender
{
public:
	u64 get_cycles() final;

	NullGSRender(utils::serial* ar) noexcept;
	NullGSRender() noexcept : NullGSRender(nullptr) {}

private:
	void end() override;
};

#ifdef _WIN32
// The Direct3D 11 renderer, as far as it goes: it has a device of its own
// (libretro/libretro_d3d11_device.c) and shows a frame at every flip, cleared
// to the colour the game last cleared to. It draws nothing yet.
//
// What is new of it is in C89 modules; this class is what joins them to the
// RSX thread, and it is here, beside the renderer that draws nothing, because
// that is what it grows from.
class D3D11GSRender : public GSRender
{
public:
	u64 get_cycles() final;

	D3D11GSRender(utils::serial* ar) noexcept;
	D3D11GSRender() noexcept : D3D11GSRender(nullptr) {}

private:
	void clear_surface(u32 arg) override;
	void end() override;
	void flip(const rsx::display_flip_info_t& info) override;

	// The colour of the game's last clear of a colour buffer
	f32 m_clear_color[4]{0.f, 0.f, 0.f, 1.f};
};
#endif
