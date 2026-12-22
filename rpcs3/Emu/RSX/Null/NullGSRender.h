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
// (libretro/libretro_d3d11_device.c), runs the game's vertex and fragment
// programs as Direct3D bytecode and draws its geometry, with the textures the
// game has in memory (RSX/D3D11/d3d11_texture.c),
// into a colour and a depth buffer for each place the game draws to
// (RSX/D3D11/d3d11_target.c), and shows the one the game flips to.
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
	~D3D11GSRender() override;

	// What the renderer draws with (NullGSRender.cpp): its heaps, state
	// objects, target and programs
	struct draw_state;

private:
	void on_init_thread() override;
	void on_exit() override;
	void clear_surface(u32 arg) override;
	bool on_access_violation(u32 address, bool is_writing) override;
	void on_invalidate_memory_range(const utils::address_range32& range, rsx::invalidation_cause cause) override;
	void end() override;
	void flip(const rsx::display_flip_info_t& info) override;

	bool d3d11_set_targets();
	void d3d11_sync_texture_writes();
	void d3d11_load_textures();
	void d3d11_bind_textures();
	bool d3d11_load_programs();
	void d3d11_load_program_env();
	void d3d11_set_state();
	void d3d11_emit_geometry(u32 sub_index);

	std::unique_ptr<draw_state> m_d3d11;

	// The colour of the game's last clear of a colour buffer
	f32 m_clear_color[4]{0.f, 0.f, 0.f, 1.f};
};

// The Direct3D 12 renderer, as far as it goes: it has a queue of its own on
// the frontend's device (libretro/libretro_d3d12_device.c) and command lists
// (RSX/D3D12/d3d12_commands.c), draws nothing of the game's yet, and shows
// the colour of the game's last clear, as a texture the frontend is handed.
// Its programs are to be DXIL (glsl_bytecode_dxil).
class D3D12GSRender : public GSRender
{
public:
	u64 get_cycles() final;

	D3D12GSRender(utils::serial* ar) noexcept;
	D3D12GSRender() noexcept : D3D12GSRender(nullptr) {}
	~D3D12GSRender() override;

	// What the renderer draws with (NullGSRender.cpp)
	struct draw_state;

private:
	void on_init_thread() override;
	void on_exit() override;
	void clear_surface(u32 arg) override;
	void end() override;
	void flip(const rsx::display_flip_info_t& info) override;

	std::unique_ptr<draw_state> m_d3d12;

	// The colour of the game's last clear of a colour buffer
	f32 m_clear_color[4]{0.f, 0.f, 0.f, 1.f};
};
#endif
