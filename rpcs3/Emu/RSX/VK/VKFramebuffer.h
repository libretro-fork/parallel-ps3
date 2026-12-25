#pragma once

#include "vkutils/framebuffer_object.hpp"

namespace vk
{
	struct framebuffer_holder : public vk::framebuffer, public rsx::ref_counted
	{
		using framebuffer::framebuffer;

		// Frames it may go unused before it is removed. More for one of a
		// game's own surfaces only, which take theirs with them as they go:
		// a game with three buffers to show comes back to each every third
		// frame, and all its framebuffers were made again each time
		static constexpr u8 surface_idle_frames = 120;
		u8 idle_frames = 2;
	};

	vk::framebuffer_holder* get_framebuffer(VkDevice dev, u16 width, u16 height, VkBool32 has_input_attachments, VkRenderPass renderpass, const std::vector<vk::image*>& image_list);
	vk::framebuffer_holder* get_framebuffer(VkDevice dev, u16 width, u16 height, VkBool32 has_input_attachments, VkRenderPass renderpass, VkFormat format, VkImage attachment);

	void remove_unused_framebuffers();
	void clear_framebuffer_cache();

	void remove_framebuffers_with_image(const vk::image* image);
	void remove_framebuffers_with_image(VkImage handle);
}
