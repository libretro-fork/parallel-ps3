#include "stdafx.h"
#include "NullGSRender.h"

u64 NullGSRender::get_cycles()
{
	return thread_ctrl::get_cycles(static_cast<named_thread<NullGSRender>&>(*this));
}

NullGSRender::NullGSRender(utils::serial* ar) noexcept : GSRender(ar)
{
}

void NullGSRender::end()
{
	execute_nop_draw();
	rsx::thread::end();
}

#ifdef _WIN32

#include "Emu/RSX/rsx_methods.h"
#include "libretro/libretro_d3d11_device.h"

u64 D3D11GSRender::get_cycles()
{
	return thread_ctrl::get_cycles(static_cast<named_thread<D3D11GSRender>&>(*this));
}

D3D11GSRender::D3D11GSRender(utils::serial* ar) noexcept : GSRender(ar)
{
}

void D3D11GSRender::clear_surface(u32 arg)
{
	if (arg & RSX_GCM_CLEAR_COLOR_RGBA_MASK)
	{
		m_clear_color[0] = rsx::method_registers.clear_color_r() / 255.f;
		m_clear_color[1] = rsx::method_registers.clear_color_g() / 255.f;
		m_clear_color[2] = rsx::method_registers.clear_color_b() / 255.f;
		m_clear_color[3] = rsx::method_registers.clear_color_a() / 255.f;
	}
}

void D3D11GSRender::end()
{
	execute_nop_draw();
	rsx::thread::end();
}

void D3D11GSRender::flip(const rsx::display_flip_info_t& info)
{
	if (!info.skip_frame)
	{
		// The size the game shows at
		const auto& avconfig = g_fxo->get<rsx::avconf>();
		u32 width = info.buffer < display_buffers_count ? u32{display_buffers[info.buffer].width} : 0u;
		u32 height = info.buffer < display_buffers_count ? u32{display_buffers[info.buffer].height} : 0u;
		if (!width || !height)
		{
			width = avconfig.resolution_x;
			height = avconfig.resolution_y;
		}

		if (ID3D11RenderTargetView* target = lr_d3d11_device_readback_target(static_cast<int>(width), static_cast<int>(height)))
		{
			lr_d3d11_device_context()->ClearRenderTargetView(target, m_clear_color);
			lr_d3d11_device_readback_publish();
		}
	}

	GSRender::flip(info);
	rsx::thread::flip(info);
}

#endif
