#pragma once

#include "vk_interpreter_uploads.h"
#include "vk_readback_wait.h"
#include "upscalers/upscaling.h"

#include "vkutils/descriptors.h"
#include "vkutils/data_heap.h"
#include "vkutils/ex.h"
#include "vkutils/instance.h"
#include "vkutils/sync.h"
#include "vkutils/swapchain.h"

#include "VKGSRenderTypes.hpp"
#include "VKTextureCache.h"
#include "VKRenderTargets.h"
#include "VKFormats.h"
#include "VKOverlays.h"
#include "VKProgramBuffer.h"
#include "VKFramebuffer.h"
#include "VKShaderInterpreter.h"
#include "VKQueryPool.h"

#include "Emu/RSX/GSRender.h"
#include "Emu/RSX/Host/RSXDMAWriter.h"
#include "Emu/RSX/Common/draw_history.h"
#include "vkutils/libretro_images.h"
#include "libretro/libretro_upscaler.h"
#include <functional>
#include <initializer_list>

using namespace vk::vmm_allocation_pool_; // clang workaround.
using namespace vk::upscaling_flags_;     // ditto

using vs_binding_table_t = decltype(VKVertexProgram::binding_table);
using fs_binding_table_t = decltype(VKFragmentProgram::binding_table);

namespace vk
{
	struct frame_context_t;
	RETRO_DEQUE_DEFINE(queued_frames, frame_context_t*);
}

namespace vk
{
	using host_data_t = rsx::host_gpu_context_t;
}

class VKGSRender : public GSRender, public ::rsx::reports::ZCULL_control
{
private:
	enum frame_context_state : u32
	{
		dirty = 1
	};

	enum flush_queue_state : u32
	{
		ok = 0,
		flushing = 1,
		deadlock = 2
	};

private:
	const VKFragmentProgram *m_fragment_prog = nullptr;
	const VKVertexProgram *m_vertex_prog = nullptr;
	vk::glsl::program *m_program = nullptr;
	vk::glsl::program *m_prev_program = nullptr;
	vk::pipeline_props m_pipeline_properties;

	const vs_binding_table_t* m_vs_binding_table = nullptr;
	const fs_binding_table_t* m_fs_binding_table = nullptr;

	vk::texture_cache m_texture_cache;
	vk_readback_wait_t m_readback_wait{}; // where threads of the game wait for what it copies for them
	vk::surface_cache m_rtts;
	rsx_frames_lack m_frames_lack{}; // for a program that is still being made
	bool m_flip_held = false;        // this flip's picture is one, and is not shown

	std::unique_ptr<vk::buffer> null_buffer;
	std::unique_ptr<vk::buffer_view> null_buffer_view;

	std::unique_ptr<vk::upscaler> m_upscaler;
	output_scaling_mode m_output_scaling{output_scaling_mode::bilinear};

	std::unique_ptr<vk::buffer> m_cond_render_buffer;
	u64 m_cond_render_sync_tag = 0;

	retro_atomic_int_t m_samplers_dirty{1}; // 0 or 1

	// Set by any thread that wants every sampler looked at again - a guest
	// thread that wrote over a texture (on_access_violation), an unmap or a
	// tile unbind - and taken by load_texture_env when it next loads them:
	// where a lock was taken against the load, so a reload asked for during
	// one was not lost, and the asking thread waited for the load to end
	retro_atomic_int_t m_guest_wrote_textures{};

	// Every sampler to be looked at again: at once on the renderer's own
	// thread (a draw retrying after running out of memory looks at
	// m_samplers_dirty), at its next texture load from any other
	void request_samplers_reload()
	{
		if (is_current_thread())
		{
			retro_atomic_store_release_int(&m_samplers_dirty, 1);
		}
		else
		{
			retro_atomic_store_release_int(&m_guest_wrote_textures, 1);
		}
	}
	std::unique_ptr<vk::sampler> m_stencil_mirror_sampler;
	std::array<vk::sampler*, rsx::limits::fragment_textures_count> fs_sampler_handles{};
	std::array<vk::sampler*, rsx::limits::vertex_textures_count> vs_sampler_handles{};

	std::unique_ptr<vk::buffer_view> m_persistent_attribute_storage;
	std::unique_ptr<vk::buffer_view> m_volatile_attribute_storage;

	VkDependencyInfoKHR m_async_compute_dependency_info {};
	VkMemoryBarrier2KHR m_async_compute_memory_barrier {};

	std::pair<const vs_binding_table_t*, const fs_binding_table_t*> get_binding_table() const;

public:
	//vk::fbo draw_fbo;
	std::unique_ptr<vk::vertex_cache> m_vertex_cache;
	VkBuffer m_vertex_cache_buffer = VK_NULL_HANDLE;         // The ring's buffer what it knows of is in
	std::unique_ptr<vk::shader_cache> m_shaders_cache;

private:
	std::unique_ptr<vk::program_cache> m_prog_buffer;

	std::unique_ptr<vk::swapchain_base> m_swapchain;
	vk::instance m_instance;
	vk::render_device *m_device;

	//Vulkan internals
	std::unique_ptr<vk::query_pool_manager> m_occlusion_query_manager;
	bool m_occlusion_query_active = false;
	rsx::reports::occlusion_query_info *m_active_query_info = nullptr;
	std::vector<vk::occlusion_data> m_occlusion_map;

	vk::command_pool m_secondary_command_buffer_pool;
	vk::command_buffer_chain<VK_MAX_ASYNC_CB_COUNT> m_secondary_cb_list;

	vk::command_pool m_command_buffer_pool;
	vk::command_buffer_chain<VK_MAX_ASYNC_CB_COUNT> m_primary_cb_list;
	vk::command_buffer_chunk* m_current_command_buffer = nullptr;

	std::unique_ptr<vk::buffer> m_host_object_data;
	vk::framebuffer_holder* m_draw_fbo = nullptr;

	sizeu m_swapchain_dims{};
	bool swapchain_unavailable = false;
	bool should_reinitialize_swapchain = false;

	u64 m_last_heap_sync_time = 0;
	u32 m_texbuffer_view_size = 0;

	vk::data_heap m_attrib_ring_info;                         // Vertex data
	vk::data_heap m_fragment_constants_ring_info;             // Fragment program constants
	vk::data_heap m_transform_constants_ring_info;            // Transform program constants
	vk::data_heap m_fragment_env_ring_info;                   // Fragment environment params
	vk::data_heap m_vertex_env_ring_info;                     // Vertex environment params
	vk::data_heap m_fragment_texture_params_ring_info;        // Fragment texture params
	vk::data_heap m_vertex_layout_ring_info;                  // Vertex layout structure
	vk::data_heap m_index_buffer_ring_info;                   // Index data
	vk::data_heap m_texture_upload_buffer_ring_info;          // Texture upload heap
	vk::data_heap m_raster_env_ring_info;                     // Raster control such as polygon and line stipple
	vk::data_heap m_instancing_buffer_ring_info;              // Instanced rendering data (constants indirection table + instanced constants)

	vk::data_heap m_fragment_instructions_buffer;             // Interpreter FP block
	vk::data_heap m_vertex_instructions_buffer;               // Interpreter VP block

	rsx::simple_array<vk::data_heap*> m_flushable_data_heaps; // List of heaps that can be 'dirty' and need manual flush

	VkDescriptorBufferInfoEx m_vertex_env_buffer_info {};
	VkDescriptorBufferInfoEx m_fragment_env_buffer_info {};
	VkDescriptorBufferInfoEx m_vertex_layout_stream_info {};
	VkDescriptorBufferInfoEx m_vertex_constants_buffer_info {};
	VkDescriptorBufferInfoEx m_fragment_constants_buffer_info {};
	VkDescriptorBufferInfoEx m_fragment_texture_params_buffer_info {};
	VkDescriptorBufferInfoEx m_raster_env_buffer_info {};
	VkDescriptorBufferInfoEx m_instancing_indirection_buffer_info {};
	VkDescriptorBufferInfoEx m_instancing_constants_array_buffer_info{};

	VkDescriptorBufferInfoEx m_vertex_instructions_buffer_info {};
	VkDescriptorBufferInfoEx m_fragment_instructions_buffer_info {};

	rsx::simple_array<u8> m_multidraw_parameters_buffer;
	u64 m_xform_constants_dynamic_offset = 0;          // We manage transform_constants dynamic offset manually to alleviate performance penalty of doing a hot-patch of constants.
	u64 m_vertex_env_dynamic_offset = 0;
	u64 m_vertex_layout_dynamic_offset = 0;
	u64 m_fragment_constants_dynamic_offset = 0;
	u64 m_fragment_env_dynamic_offset = 0;
	u64 m_texture_parameters_dynamic_offset = 0;
	u64 m_stipple_array_dynamic_offset = 0;

	std::unique_ptr<rsx::data_heap::bulk_allocator<256, 96>> m_vertex_env_allocator;
	std::unique_ptr<rsx::data_heap::bulk_allocator<256, 16>> m_transform_constants_allocator;
	std::unique_ptr<rsx::data_heap::bulk_allocator<256, 16>> m_fragment_constants_allocator;

	std::vector<vk::frame_context_t> m_frame_context_storage;
	u32 m_max_async_frames = 0u;
	// Temp frame context to use if the real frame queue is overburdened. Only used for storage
	vk::frame_context_t m_aux_frame_context;

	u32 m_current_queue_index = 0;
	vk::frame_context_t* m_current_frame = nullptr;
	vk::queued_frames_t m_queued_frames{};

	VkViewport m_viewport {};
	VkRect2D m_scissor {};

	std::vector<u8> m_draw_buffers;

	// The renderer's own: set while it flushes for a request or a sync, so a
	// local task met inside that flush does not flush again
	bool m_flush_queue_busy = false;
	vk::flush_request_task m_flush_requests;

	ullong m_last_cond_render_eval_hint = 0;

	// Offloader thread deadlock recovery
	rsx::atomic_bitmask_t<flush_queue_state> m_queue_status;
	u32 m_offloader_fault_address = 0;
	utils::address_range32 m_offloader_fault_range;
	rsx::invalidation_cause m_offloader_fault_cause;

	vk::draw_call_t m_current_draw {};
	u64 m_current_renderpass_key = 0;
	VkRenderPass m_cached_renderpass = VK_NULL_HANDLE;
	std::vector<vk::image*> m_fbo_images;

	std::unique_ptr<vk::image> m_overlay_recording_img;

	// What the frontend's temporal upscaler is given beside the picture
	// (libretro/libretro_upscaler.h): motion vectors, depth and jitter.
	// The draws of the scene - tested against a depth buffer, at the size
	// the game shows at, to one, two or three colour buffers of one sample
	// a pixel - are made with programs that also say where their vertices
	// were the frame before, to a framebuffer that has the motion buffer
	// after the game's colours. Every other draw is as it always was.
	struct temporal_t
	{
		rsx_draw_history history{};
		bool history_ready = false;
		// An upscaler takes the frame being drawn; and no frame before it
		// is anything to the upscaler
		bool on = false;
		bool reset = true;
		u32 frame = 0;
		// How far the frame's scene is moved, in pixels (right, down): the
		// viewport of the draws that are of it is. Whether the draw being
		// made is one, and whether any of the frame's was
		f32 jitter_pixels[2]{};
		bool shifted = false;
		bool shifted_drawn = false;
		// Added to the level of detail a mipmapped texture is read at, so
		// that textures keep the detail of the size the picture is
		// enlarged to: 0 with no upscaler
		f32 mip_bias = 0.f;

		// The motion buffer: cleared when a frame is done, drawn to since.
		// It is of the size the game draws its scene at, which is not
		// always the size it shows at: the size most of the frame
		// before's draws of the scene were made at
		std::unique_ptr<vk::image> motion;
		bool motion_drawn = false;
		// A draw of the scene was made that says nothing of its motion
		bool unseen = false;
		u32 motion_draws = 0;
		// The draws of the scene that were of another size, by size
		struct scene_size_t
		{
			u32 width = 0;
			u32 height = 0;
			u32 draws = 0;
		}
		scene_sizes[4];
		// The depth buffer the frame's draws of the scene went with
		u32 depth_address = 0;

		// A draw that takes part, from temporal_draw_begin to
		// temporal_draw_end: the framebuffer, its images and its pass are
		// the ones with the motion buffer, and the game's are kept here
		bool draw = false;
		std::vector<vk::image*> images;
		u64 kept_renderpass_key = 0;
		VkRenderPass kept_renderpass = VK_NULL_HANDLE;
		vk::framebuffer_holder* kept_fbo = nullptr;
		// Whether the pipeline's state has the motion buffer's attachment
		bool props_motion = false;

		// What the same draw ran with the frame before, on the ring
		const u8* before = nullptr;
		u64 before_tag = 0;
		u64 before_epoch = umax;
		VkDescriptorBufferInfoEx before_info{};
		u32 before_at = 0;

		// The copies that go with each of the images frames reach the
		// frontend in, and after them those of the frames that have ended
		// and are not shown yet
		struct slot_t
		{
			std::unique_ptr<vk::image> motion;
			std::unique_ptr<vk::image> depth;
			std::unique_ptr<vk::image_view> motion_view;
			std::unique_ptr<vk::image_view> depth_view;
		}
		slots[LR_MAX_IMAGES + LR_UPSCALER_HELD];
		lr_upscaler_held held[LR_UPSCALER_HELD]{};
		// The size of the picture shown last
		u32 shown_width = 0;
		u32 shown_height = 0;
	}
	m_temporal;

	void temporal_draw_begin();
	void temporal_draw_end();
	void temporal_apply_props(vk::pipeline_props& properties);
	void temporal_load_env(bool constants_dirty);
	void temporal_frame_end(u32 buffer);
	void temporal_copies(temporal_t::slot_t& slot, retro_hw_upscaler_inputs& inputs, vk::render_target* ds, u32 width, u32 height);
	void temporal_flip(u32 present_image, u32 buffer, u32 width, u32 height);
	void temporal_destroy();

	// The libretro core without a hardware context reads every finished frame
	// back. One buffer per frame context, kept rather than allocated per frame,
	// and with a deferred readback filled by one frame's commands and handed
	// over in frame_context_cleanup once they have run, instead of stalling the
	// flip until the GPU is idle.
	struct libretro_readback_t
	{
		std::unique_ptr<vk::buffer> buffer;
		u32 width = 0;
		u32 height = 0;
		bool is_bgra = false;
		bool pending = false;
	};
	std::vector<libretro_readback_t> m_libretro_readback;

	libretro_readback_t* libretro_readback_for(const vk::frame_context_t* ctx)
	{
		// The number of frame contexts is chosen at init, so follow it.
		const auto index = ctx - m_frame_context_storage.data();
		if (index < 0 || static_cast<usz>(index) >= m_frame_context_storage.size())
			return nullptr;
		if (m_libretro_readback.size() < m_frame_context_storage.size())
			m_libretro_readback.resize(m_frame_context_storage.size());
		return &m_libretro_readback[index];
	}

	void libretro_deliver_readback(libretro_readback_t* readback);

	//Vertex layout
	rsx::vertex_input_layout m_vertex_layout;

	vk::shader_interpreter m_shader_interpreter;
	u32 m_interpreter_state;

	// What the interpreter puts on the GPU again (vk_interpreter_uploads.h)
	vk_interp_uploads m_interp_uploads{};
	u64 m_heap_epoch = 0; // Frames whose ring space was given back
	VkDescriptorBufferInfoEx m_interpreter_xform_info{};
	u64 m_interpreter_xform_offset = 0;

public:
	u64 get_cycles() final;
	~VKGSRender() override;

	VKGSRender(utils::serial* ar) noexcept;
	VKGSRender() noexcept : VKGSRender(nullptr) {}

private:
	void prepare_rtts(rsx::framebuffer_creation_context context);

	void close_and_submit_command_buffer(
		vk::fence* fence = nullptr,
		VkSemaphore wait_semaphore = VK_NULL_HANDLE,
		VkSemaphore signal_semaphore = VK_NULL_HANDLE,
		VkPipelineStageFlags pipeline_stage_flags = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);

	void flush_command_queue(bool hard_sync = false, bool do_not_switch = false);
	void queue_swap_request();
	void frame_context_cleanup(vk::frame_context_t *ctx);
	void advance_queued_frames();
	void present(vk::frame_context_t *ctx);
	bool reinitialize_swapchain();

	vk::viewable_image* get_present_source(vk::present_surface_info* info, const rsx::avconf& avconfig);

	void begin_render_pass();
	void close_render_pass();
	VkRenderPass get_render_pass();
	void invalidate_render_pass();

	void update_draw_state();
	void check_present_status();

	vk::vertex_upload_info upload_vertex_data();
	rsx::simple_array<u8> m_scratch_mem;

	bool load_program();
	void load_program_env();
	void update_vertex_env(u32 id, const vk::vertex_upload_info& vertex_info);
	void upload_transform_constants(const rsx::io_buffer& buffer);

	void load_texture_env();
	bool bind_texture_env();
	bool bind_interpreter_texture_env();

public:
	void init_buffers(rsx::framebuffer_creation_context context, bool skip_reading = false);
	void set_viewport();
	void set_scissor(bool clip_viewport);
	void bind_viewport();

	// Sync
	void write_barrier(u32 address, u32 range) override;
	void sync_hint(rsx::FIFO::interrupt_hint hint, rsx::reports::sync_hint_payload_t payload) override;
	bool release_GCM_label(u32 type, u32 address, u32 data) override;

	void begin_occlusion_query(rsx::reports::occlusion_query_info* query) override;
	void end_occlusion_query(rsx::reports::occlusion_query_info* query) override;
	bool check_occlusion_query_status(rsx::reports::occlusion_query_info* query) override;
	void get_occlusion_query_result(rsx::reports::occlusion_query_info* query) override;
	void discard_occlusion_query(rsx::reports::occlusion_query_info* query) override;

	// External callback in case we need to suddenly submit a commandlist unexpectedly, e.g in a violation handler
	void emergency_query_cleanup(vk::command_buffer* commands);

	// External callback to handle out of video memory problems
	bool on_vram_exhausted(rsx::problem_severity severity);

	// Handle pool creation failure due to fragmentation
	void on_descriptor_pool_fragmentation(bool is_fatal);

	// Conditional rendering
	void begin_conditional_rendering(const std::vector<rsx::reports::occlusion_query_info*>& sources) override;
	void end_conditional_rendering() override;

	// Host sync object
	std::pair<volatile vk::host_data_t*, VkBuffer> map_host_object_data() const;
	void on_guest_texture_read(const vk::command_buffer& cmd);

	// GRAPH backend
	void patch_transform_constants(rsx::context* ctx, u32 index, u32 count) override;

	// Misc
	bool is_current_program_interpreted() const override;

protected:
	void clear_surface(u32 mask) override;
	void begin() override;
	void end() override;
	void emit_geometry(u32 sub_index) override;

	void on_init_thread() override;
	void on_exit() override;
	void on_frame_end(u32 buffer, bool forced) override;
	void flip(const rsx::display_flip_info_t& info) override;

	void renderctl(u32 request_code, void* args) override;

	void do_local_task(rsx::FIFO::state state) override;
	bool scaled_image_from_memory(const rsx::blit_src_info& src, const rsx::blit_dst_info& dst, bool interpolate) override;
	bool buffer_from_memory(u32 src_address, u32 src_pitch, u32 dst_address, u32 dst_pitch, u32 line_length, u32 line_count) override;
	void notify_tile_unbound(u32 tile) override;

	bool on_access_violation(u32 address, bool is_writing) override;
	void on_invalidate_memory_range(const utils::address_range32 &range, rsx::invalidation_cause cause) override;
	void on_semaphore_acquire_wait() override;
};
