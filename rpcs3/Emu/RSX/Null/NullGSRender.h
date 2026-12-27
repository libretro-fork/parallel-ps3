#pragma once
#include "Emu/RSX/GSRender.h"
#include "Emu/RSX/Common/drawn_memory.h"
#include "Emu/RSX/Common/guest_page_locks.h"
#include "Emu/RSX/Common/tiled_rows.h"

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
struct rsx_d3d11_blend_key;
struct rsx_d3d11_depth_key;
struct rsx_d3d11_raster_key;
struct rsx_d3d11_texture_format;
struct rsx_image_copy;

// What the two Direct3D renderers do alike, each with its own draw_state as
// Backend (NullGSRender.cpp): the game's programs looked up, the blocks they
// read written, a draw's state as the keys Direct3D's objects are made from,
// and its vertices, indices and parameters put where the vertex program
// reads them. What differs - where a block goes and how Direct3D is told of
// it - is the Backend's.
class D3DGSRender : public GSRender, public ::rsx::reports::ZCULL_control
{
protected:
	D3DGSRender(utils::serial* ar) noexcept;

	// The game's queries of how much of what it drew was seen
	// (RSX/Common/query_slots.h): the console's unit for them asks here.
	// A list is run when a count is wanted that it has, and only a count
	// the game has to have now is waited for
	void begin_occlusion_query(rsx::reports::occlusion_query_info* query) override;
	void end_occlusion_query(rsx::reports::occlusion_query_info* query) override;
	void discard_occlusion_query(rsx::reports::occlusion_query_info* query) override;
	bool check_occlusion_query_status(rsx::reports::occlusion_query_info* query) override;
	void get_occlusion_query_result(rsx::reports::occlusion_query_info* query) override;
	void sync_hint(rsx::FIFO::interrupt_hint hint, rsx::reports::sync_hint_payload_t payload) override;
	// Draws that are only made when something was seen: the GPU looks
	void begin_conditional_rendering(const std::vector<rsx::reports::occlusion_query_info*>& sources) override;
	void end_conditional_rendering() override;

	virtual void query_begin(u32 query) = 0;
	virtual void query_end() = 0;
	virtual void query_drop(u32 query) = 0;
	virtual bool query_done(u32 query) = 0;
	virtual u32 query_result(u32 query) = 0;     // waits for it
	virtual void query_send(u32 query) = 0;      // it is wanted soon: to the GPU with it
	// 1: the draws from here on are skipped by the GPU when none of them
	// saw anything; 0: none did; -1: they are to be made
	virtual int query_depend(const u16* queries, u32 count) = 0;
	virtual void query_depend_end() = 0;

	rsx::reports::occlusion_query_info* m_query_now = nullptr;
	std::array<u16, ::rsx::reports::occlusion_query_count> m_query_sources{};
	bool m_query_unseen = false;   // what the draws depend on was not seen

	// Which of the vertex program's two ways to draw quads this draw wants
	// (its RSX_SHADER_CONTROL_WIDE bits), or none
	u32 d3d_wide_mode() const;
	void d3d_sync_scale(u32 width = 0, u32 height = 0);

	// A write to memory a texture or a draw target was made from: noted
	// for the renderer by the thread that writes (any thread)
	bool on_access_violation(u32 address, bool is_writing) override;

	// Shows the frame again, with a message over it that the game does not
	// flip for: it waits for the answer
	void do_local_task(rsx::FIFO::state state) override;

	// Waiting for a semaphore of the game's: the flip that was put off to the
	// next vertical blank is made here. The semaphore may be the flip's own,
	// which nothing else would release before the wait is given up
	void on_semaphore_acquire_wait() override;

	// The vertex program's constants changed between two ranges of a draw:
	// the range after is to be drawn with the new ones
	void patch_transform_constants(rsx::context* /*ctx*/, u32 /*index*/, u32 /*count*/) override
	{
		m_graphics_state |= rsx::pipeline_state::transform_constants_dirty;
	}

	// The memory the buffers now drawn to stand for, watched for writes
	template <typename Backend> void d3d_watch_targets(Backend& draw);
	template <typename Backend> bool d3d_logic_targets(Backend& draw);
	// What is drawn to now is what is there from here on
	template <typename Backend> void d3d_targets_written(Backend& draw, bool colour, bool depth);
	template <typename Backend> void d3d_draw_writes(Backend& draw);
	// Several buffers can be over the same memory, of other sizes or from
	// other places on: what was drawn to the others since is put into this
	// one, before it is read or a part of it is drawn to
	template <typename Backend> void d3d_target_current(Backend& draw, typename Backend::target_type* target);
	// The same for the buffers now drawn to
	template <typename Backend> void d3d_targets_current(Backend& draw, bool colour, bool depth);
	template <typename Backend> void d3d_draw_current(Backend& draw);   // by what the draw does to them
	// The buffer that holds what the game would find where a texture is
	template <typename Backend> auto d3d_drawn_at(Backend& draw, const rsx::fragment_texture& tex);
	// One buffer for a texture that is of several, of a kind that is not
	// copied into textures (d3d_texture_drawn). True when it was made: what
	// is drawn to is then to be set again
	template <typename Backend> bool d3d_gather_target(Backend& draw, const rsx::fragment_texture& tex);
	template <typename Backend, typename Takes, typename Wants>
	bool d3d_gather(Backend& draw, u32 address, u32 pitch, u32 texel, u32 width, u32 height, u64 already, Takes takes, Wants wants);
	template <typename Backend>
	typename Backend::target_type* d3d_memory_picture(Backend& draw, u32 src_address, u32 src_pitch,
		u32 dst_address, u32 dst_pitch, rsx_image_copy& copy, u32& unit, u32& to_unit);
	template <typename Backend>
	bool d3d_memory_swizzled(Backend& draw, u32 address, u32 texel, typename Backend::target_type* to, typename Backend::target_type* keep);
	std::vector<u8> m_d3d_rows; // the last such surface's, before they are the GPU's
	// Copies of the buffers a draw both reads and writes. True when there
	// are any new ones: what is drawn to is then to be set again
	template <typename Backend> bool d3d_read_targets(Backend& draw);
	template <typename Backend> void d3d_choose_instances(Backend& draw, bool can);
	template <typename Backend> bool d3d_load_instances(Backend& draw);
	// What guest threads wrote to since the last draw, taken note of
	template <typename Backend> void d3d_sync_texture_writes(Backend& draw);
	// Memory that is unmapped: what was made from it is watched no more
	template <typename Backend> void d3d_invalidate_range(Backend& draw, const utils::address_range32& range);
	// Whether the frame to show is one the game wrote into memory itself:
	// nothing was drawn at its place here, or the game has written there
	// since. address, pitch and size: the buffer flipped to
	template <typename Backend> bool d3d_frame_in_memory(Backend& draw, u32 address, u32 pitch, u32 width, u32 height);
	// That frame, into memory the GPU copies from
	static void d3d_write_frame(void* to, u32 row_pitch, u32 address, u32 pitch, u32 width, u32 height, u8 format);
	// A copy made by the console's 2D units, of a picture that was drawn
	// here: made on the GPU, into a buffer of the destination's place in
	// memory. False when it is not such a one: it is made in memory.
	// swizzled: where it goes is a part of that swizzled surface
	template <typename Backend> bool d3d_copy_image(Backend& draw, u32 src_address, u32 src_pitch,
		u32 dst_address, u32 dst_pitch, rsx_image_copy& copy, u32 unit, u32 to_unit, bool interpolate, const rsx::blit_dst_info* swizzled = nullptr);
	template <typename Backend> bool d3d_scaled_image(Backend& draw, const rsx::blit_src_info& src, const rsx::blit_dst_info& dst, bool interpolate);
	template <typename Backend> void d3d_memory_to_write(Backend& draw, u32 address, u32 pitch, u32 width, u32 height);
	template <typename Backend> void d3d_written_beside(Backend& draw, u32 address, u32 pitch, u32 width, u32 height);
	template <typename Backend> bool d3d_buffer(Backend& draw, u32 src_address, u32 src_pitch, u32 dst_address, u32 dst_pitch, u32 line_length, u32 line_count);
	// The programs' textures: found or made from what the game has in
	// memory, or (the fragment program's) a buffer the game drew to
	template <typename Backend> void d3d_load_textures(Backend& draw);
	template <typename Backend> void d3d_draw_lacks(Backend& draw);
	// One of them: the fragment program's of a number, or the vertex
	// program's
	template <typename Backend, typename Texture, typename Sampled>
	void d3d_load_texture(Backend& draw, u32 index, const Texture& tex, Sampled* sampled, bool vertex);
	// What the game drew to a part of such a texture - a face of a cube, a
	// level, one of several pictures in it - copied in.
	// The texture to read is returned: that one, or one of a raised
	// resolution
	template <typename Backend, typename Texture>
	typename Backend::texture_type* d3d_texture_drawn(Backend& draw, const Texture& tex, typename Backend::texture_type* texture,
		const rsx_d3d11_texture_format& format, u32 gcm_format, u8* alpha);
	template <typename Backend> bool d3d_load_programs(Backend& draw);
	// The programs earlier runs of the game had, with a message meanwhile
	template <typename Backend> void d3d_load_kept(Backend& draw);
	template <typename Backend> void d3d_load_program_env(Backend& draw);
	template <typename Backend> void d3d_emit_geometry(Backend& draw, u32 sub_index);

	// What was drawn, for a game that reads it with its processor (its
	// "write color buffers" and "write depth buffers"). The memory of a buffer that is drawn to is
	// closed to the game. When the game reads there, or writes beside it,
	// what was drawn is copied back first; and of a buffer it is known to
	// read a copy is made as soon as it is drawn, and put there when it has
	// arrived, so that nobody waits.
	virtual bool memory_back(u32 address, bool is_writing) = 0;
	// What the game draws to, set again after something else was drawn to
	virtual bool set_targets() = 0;
	// For the renderer itself, that reads or writes beside such a picture -
	// a program of the game's in the same page: nothing is copied, that one
	// page is open until the next draw
	template <typename Backend> bool d3d_page_ajar(Backend& draw, u32 address, bool is_writing);
	template <typename Backend> void d3d_memory_wanted(Backend& draw, u32 first, u32 last);
	void d3d_pages_shut();
	u32 m_d3d_ajar[4]{};
	u32 m_d3d_ajar_count = 0;
	template <typename Backend> bool d3d_memory_back(Backend& draw, u32 page);
	template <typename Backend, typename Covered> bool d3d_memory_later(Backend& draw, typename Backend::target_type** back, u32 count, const Covered& is_covered);
	template <typename Backend> bool d3d_back_copy(Backend& draw, typename Backend::target_type* target, u32 slot, bool ahead);
	template <typename Backend> bool d3d_back_begin(Backend& draw, typename Backend::target_type* target);
	// The tiled memory that size bytes from address on are in ("handle RSX
	// memory tiling"), and how far into it; false: it is not
	bool d3d_tiled_region(u32 address, u32 size, rsx_tiled_region& region, u32& offset) const;
	void d3d_target_tiled(u32 address, u32 pitch, u32 rows, u32& size, u32& lead) const;
	// What the game has in memory where these buffers are, into those that
	// nothing was drawn to since it was written ("read color buffers", "read depth
	// buffers")
	template <typename Backend> void d3d_targets_from_memory(Backend& draw, bool colour, bool depth);
	template <typename Backend> bool d3d_target_from_memory(Backend& draw, typename Backend::target_type* target);
	template <typename Backend> bool d3d_back_write(Backend& draw, typename Backend::target_type* target, bool wait);
	template <typename Backend> void d3d_backs_arrived(Backend& draw);
	template <typename Backend> void d3d_targets_left(Backend& draw, const u32* addresses, u32 count, u32 depth_address);
	template <typename Backend> void d3d_target_behind(Backend& draw, typename Backend::target_type* target);
	template <typename Backend> void d3d_targets_behind(Backend& draw, bool colour, bool depth);
	rsx_drawn_reads m_d3d_reads{};
	rsx_page_run m_d3d_written[RSX_PAGE_NOTES]; // d3d_sync_texture_writes' alone
	bool m_d3d_backs = false;   // whether copies are on their way

	// How many times anything was drawn to a buffer: of two over the same
	// memory, the one with the later number is what is there
	u32 m_d3d_writes = 0;
	// When the buffers now drawn to last had all that was drawn to others
	// (d3d_targets_current): the number then, the set of buffers, and which
	// kinds
	u32 m_d3d_current_writes = 0;
	u32 m_d3d_current_clock = 0;
	u32 m_d3d_current_kinds = 0;
	// Whether there are buffers whose memory is to be watched again: it was
	// not while the same was written there that was put into the buffers
	bool m_d3d_watch_again = false;

	// The places of the colour buffers the game draws to, in the order of
	// the fragment program's outputs: how many, at most four
	u32 d3d_colour_addresses(u32* addresses);

	// colours: how many colour buffers the draw writes
	void d3d_state_keys(u32 wide_mode, u32 colours, rsx_d3d11_blend_key& blend, rsx_d3d11_depth_key& depth,
		rsx_d3d11_raster_key& raster, u32& stencil_ref, f32* blend_factor) const;
};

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
class D3D11GSRender : public D3DGSRender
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
	bool memory_back(u32 address, bool is_writing) override;
	void on_invalidate_memory_range(const utils::address_range32& range, rsx::invalidation_cause cause) override;
	void end() override;
	void on_frame_end(u32 buffer, bool forced) override;
	void flip(const rsx::display_flip_info_t& info) override;
	bool scaled_image_from_memory(const rsx::blit_src_info& src, const rsx::blit_dst_info& dst, bool interpolate) override;
	bool buffer_from_memory(u32 src_address, u32 src_pitch, u32 dst_address, u32 dst_pitch, u32 line_length, u32 line_count) override;

	void query_begin(u32 query) override;
	void query_end() override;
	void query_drop(u32 query) override;
	bool query_done(u32 query) override;
	u32 query_result(u32 query) override;
	void query_send(u32 query) override;
	int query_depend(const u16* queries, u32 count) override;
	void query_depend_end() override;

	bool d3d11_set_targets();
	bool set_targets() override { return d3d11_set_targets(); }
	void d3d11_bind_textures();
	void d3d11_set_state();

	std::unique_ptr<draw_state> m_d3d11;

	// The colour of the game's last clear of a colour buffer
	f32 m_clear_color[4]{0.f, 0.f, 0.f, 1.f};
};

// The Direct3D 12 renderer, as far as it goes: it has a queue of its own on
// the frontend's device (libretro/libretro_d3d12_device.c) and command lists
// (RSX/D3D12/d3d12_commands.c), runs the game's vertex and fragment programs
// as DXIL (glsl_bytecode_dxil) in pipelines made of them and a draw's state
// (RSX/D3D12/d3d12_pipeline.c), keeps textures of what the game has in
// memory (RSX/D3D12/d3d12_texture.c), and draws its geometry into a colour
// and a depth buffer for each place the game draws to
// (RSX/D3D12/d3d12_target.c). The buffer the game flips to is copied into a
// texture the frontend is handed.
class D3D12GSRender : public D3DGSRender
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
	void on_frame_end(u32 buffer, bool forced) override;
	void flip(const rsx::display_flip_info_t& info) override;
	bool scaled_image_from_memory(const rsx::blit_src_info& src, const rsx::blit_dst_info& dst, bool interpolate) override;
	bool buffer_from_memory(u32 src_address, u32 src_pitch, u32 dst_address, u32 dst_pitch, u32 line_length, u32 line_count) override;

	bool memory_back(u32 address, bool is_writing) override;
	void on_invalidate_memory_range(const utils::address_range32& range, rsx::invalidation_cause cause) override;

	void query_begin(u32 query) override;
	void query_end() override;
	void query_drop(u32 query) override;
	bool query_done(u32 query) override;
	u32 query_result(u32 query) override;
	void query_send(u32 query) override;
	int query_depend(const u16* queries, u32 count) override;
	void query_depend_end() override;

	bool d3d12_set_targets();
	bool set_targets() override { return d3d12_set_targets(); }
	void d3d12_bind_textures();
	void d3d12_state_key();
	void d3d12_pipeline_early();
	void d3d12_set_state();

	std::unique_ptr<draw_state> m_d3d12;

	// The colour of the game's last clear of a colour buffer
	f32 m_clear_color[4]{0.f, 0.f, 0.f, 1.f};
};
#endif
