#include "stdafx.h"
#include "overlay_manager.h"
#include "overlay_perf_metrics.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/system_config.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "util/cpu_stats.hpp"

// PPUModule.cpp: where in the game's executable SPU code is, and in which SPU program
extern u32 ppu_find_spu_code(const u8* code, u32 size, const char** name, u32* offset);
#include "util/sysinfo.hpp"

// Where the SPU threads are, looked at many times a frame: the renderer looks each time it starts its timer (several
// times a draw, rsx::profiling_timer) while the performance overlay shows its per-thread figures, so the looks are
// spread over the part of the frame in which things are drawn - not one look as the frame ends. All of it is the RSX
// thread's own: it looks, and it makes the overlay's text from the looks. An SPU thread's pc is where it last made a
// call out of its compiled code, returned or branched through a register, which is as fine as this gets
namespace
{
	struct spu_look_slot
	{
		u32 pc;
		u32 count; // 0: free
		u8 code[16]; // what was there the first time
	};

	struct spu_look_thread
	{
		decltype(idm::get_unlocked<named_thread<spu_thread>>(0)) ref;
		u32 looks;
		u32 waiting;
		u32 others_running_waiting; // the other threads seen running, added up over the looks it was waiting
		u32 others_running_running; // and over the looks it was running
		spu_look_slot slots[64];
		spu_look_slot waiting_slots[16]; // where it waited: the channel read at the pc
		usz atomics_before[7]; // its stat_putllc, _lost, stat_full_lock, stat_getllar_sleep, stat_lr_sleeps, _timeouts, _notified as the looks began
	};

	spu_look_thread s_spu_look[8];
	u32 s_spu_look_count = 0;

	// The PPU thread that used the most time: in how many looks it was in a system call or library function, and in
	// which (the names are the core's own static strings)
	struct ppu_look_thread
	{
		decltype(idm::get_unlocked<named_thread<ppu_thread>>(0)) ref;
		u32 looks;
		u32 in_function;
		struct { const char* name; u32 cia; u32 lr; u32 count; u32 woken_by; } slots[16]; // the call, where in the game it was made, the
		// code it returns to (who called the game's function that made it), and the thread that last woke this one (lv2.cpp)
		struct { u32 at; u32 count; } code[64]; // where it ran when in no call: 256-byte pieces of code, named as the text is made
	};

	ppu_look_thread s_ppu_look;
}

// Names pieces of code by the firmware export each is in or after, empty for none (PPUModule.cpp)
void ppu_name_code_addresses(const u32* addrs, usz count, std::string* out);

// The thread that last woke each PPU thread, by its ID's low byte (lv2.cpp)
extern retro_atomic_int_t g_lv2_woken_by[256];

// The threads are let go: as the overlay goes, and as the RSX thread ends (the game's SPU threads are not to outlive
// its memory)
void rsx_forget_spu_threads()
{
	const u32 count = std::exchange(s_spu_look_count, 0);

	for (u32 i = 0; i < count; i++)
	{
		s_spu_look[i].ref.reset();
	}

	s_ppu_look.ref.reset();
}

void rsx_look_at_spu_threads()
{
	if (s_ppu_look.ref)
	{
		ppu_look_thread& t = s_ppu_look;
		t.looks++;

		if (!t.ref->current_function)
		{
			const u32 at = t.ref->cia & ~0xffu;

			for (u32 i = ((at >> 8) * 0x9e3779b1u) % std::size(t.code), tries = 0; tries < 8; tries++, i = (i + 1) % std::size(t.code))
			{
				if (!t.code[i].count)
				{
					t.code[i] = {at, 1};
					break;
				}

				if (t.code[i].at == at)
				{
					t.code[i].count++;
					break;
				}
			}
		}

		if (const char* name = t.ref->current_function)
		{
			t.in_function++;
			const u32 cia = t.ref->cia;
			const u32 lr = static_cast<u32>(t.ref->lr);
			const u32 woken_by = static_cast<u32>(retro_atomic_load_acquire_int(&g_lv2_woken_by[t.ref->id % std::size(g_lv2_woken_by)]));

			for (u32 at = static_cast<u32>((reinterpret_cast<uptr>(name) >> 3) ^ ((cia ^ lr) >> 2) * 0x9e3779b1u) % std::size(t.slots), tries = 0; tries < 6; tries++, at = (at + 1) % std::size(t.slots))
			{
				if (!t.slots[at].count)
				{
					t.slots[at] = {name, cia, lr, 1, woken_by};
					break;
				}

				if (t.slots[at].name == name && t.slots[at].cia == cia && t.slots[at].lr == lr)
				{
					t.slots[at].count++;
					t.slots[at].woken_by = woken_by;
					break;
				}
			}
		}
	}

	// Who waits at this look, taken once for all, so that each thread can be put beside the others
	bool waits[std::size(s_spu_look)];
	u32 running = 0;

	for (u32 i = 0; i < s_spu_look_count; i++)
	{
		waits[i] = !!(s_spu_look[i].ref->state & cpu_flag::wait);
		running += !waits[i];
	}

	for (u32 i = 0; i < s_spu_look_count; i++)
	{
		spu_look_thread& t = s_spu_look[i];
		const spu_thread& spu = *t.ref;

		t.looks++;

		const u32 pc = spu.pc & 0x3fff0 ? spu.pc & 0x3fffc : 0;
		const bool waiting = waits[i];

		if (waiting)
		{
			t.waiting++;
			t.others_running_waiting += running;
		}
		else
		{
			t.others_running_running += running - 1;
		}

		if (!spu.ls || pc > SPU_LS_SIZE - sizeof(spu_look_slot::code))
		{
			continue;
		}

		const u8* const code = spu.ls + pc;

		if (waiting)
		{
			for (u32 at = (pc >> 2) * 0x9e3779b1u >> 28, tries = 0; tries < 4; tries++, at = (at + 1) % std::size(t.waiting_slots))
			{
				spu_look_slot& slot = t.waiting_slots[at];

				if (!slot.count)
				{
					slot.pc = pc;
					slot.count = 1;
					std::memcpy(slot.code, code, sizeof(slot.code));
					break;
				}

				if (slot.pc == pc && !std::memcmp(slot.code, code, 4))
				{
					slot.count++;
					break;
				}
			}

			continue;
		}

		// The same place with other code at it is another program's
		for (u32 at = (pc >> 2) * 0x9e3779b1u >> 26, tries = 0; tries < 8; tries++, at = (at + 1) % std::size(t.slots))
		{
			spu_look_slot& slot = t.slots[at];

			if (!slot.count)
			{
				slot.pc = pc;
				slot.count = 1;
				std::memcpy(slot.code, code, sizeof(slot.code));
				break;
			}

			if (slot.pc == pc && !std::memcmp(slot.code, code, 4))
			{
				slot.count++;
				break;
			}
		}
	}
}

namespace rsx
{
	namespace overlays
	{
		inline color4f convert_color_code(std::string hex_color, f32 opacity = 1.0f)
		{
			if (hex_color.length() > 0 && hex_color[0] == '#')
			{
				hex_color.erase(0, 1);
			}

			unsigned hexval = 0;
			const auto len = hex_color.length();

			if (len != 6 && len != 8)
			{
				rsx_log.error("Incompatible color code: '%s' has wrong length: %d", hex_color, len);
				return color4f(0.0f, 0.0f, 0.0f, 0.0f);
			}
			else
			{
				// auto&& [ptr, ec] = std::from_chars(hex_color.c_str(), hex_color.c_str() + len, &hexval, 16);

				// if (ptr != hex_color.c_str() + len || ec)
				// {
				// 	rsx_log.error("Overlays: tried to convert incompatible color code: '%s'", hex_color);
				// 	return color4f(0.0f, 0.0f, 0.0f, 0.0f);
				// }
				for (u32 i = 0; i < len; i++)
				{
					hexval <<= 4;

					switch (char c = hex_color[i])
					{
					case '0':
					case '1':
					case '2':
					case '3':
					case '4':
					case '5':
					case '6':
					case '7':
					case '8':
					case '9':
						hexval |= (c - '0');
						break;
					case 'a':
					case 'b':
					case 'c':
					case 'd':
					case 'e':
					case 'f':
						hexval |= (c - 'a' + 10);
						break;
					case 'A':
					case 'B':
					case 'C':
					case 'D':
					case 'E':
					case 'F':
						hexval |= (c - 'A' + 10);
						break;
					default:
					{
						rsx_log.error("Overlays: invalid characters in color code: '%s'", hex_color);
						return color4f(0.0f, 0.0f, 0.0f, 0.0f);
					}
					}
				}
			}

			const int r = (len == 8 ? (hexval >> 24) : (hexval >> 16)) & 0xff;
			const int g = (len == 8 ? (hexval >> 16) : (hexval >> 8)) & 0xff;
			const int b = (len == 8 ? (hexval >> 8) : (hexval >> 0)) & 0xff;
			const int a = len == 8 ? ((hexval >> 0) & 0xff) : 255;

			return color4f(r / 255.f, g / 255.f, b / 255.f, a / 255.f * opacity);
		}

		void perf_metrics_overlay::reset_transform(label& elm) const
		{
			// left, top, right, bottom
			const areau padding { m_padding, m_padding - std::min<u32>(4, m_padding), m_padding, m_padding };
			positionu pos;

			u16 graph_width = 0;
			u16 graph_height = 0;

			if (m_framerate_graph_enabled)
			{
				graph_width = std::max(graph_width, m_fps_graph.w);
				graph_height += m_fps_graph.get_height();
			}

			if (m_frametime_graph_enabled)
			{
				graph_width = std::max(graph_width, m_frametime_graph.w);
				graph_height += m_frametime_graph.get_height();
			}

			if (graph_height > 0 && m_body.h > 0)
			{
				graph_height += m_padding;
			}

			const u16 overlay_width = std::max(m_body.w, graph_width);
			const u16 overlay_height = static_cast<u16>(m_body.h + graph_height);
			const auto percent_to_margin_px = [](f32 margin_percent, u16 virtual_size, u16 overlay_size) -> u32
			{
				if (overlay_size >= virtual_size)
				{
					return 0;
				}

				const u32 max_margin = virtual_size - overlay_size;
				const u32 margin_px = static_cast<u32>(std::lround((std::clamp(margin_percent, 0.0f, 100.0f) / 100.0f) * max_margin));
				return std::min(margin_px, max_margin);
			};

			const positionu margin
			{
				percent_to_margin_px(m_margin_x, m_virtual_width, overlay_width),
				percent_to_margin_px(m_margin_y, m_virtual_height, overlay_height)
			};

			switch (m_quadrant)
			{
			case screen_quadrant::top_left:
				pos.x = margin.x;
				pos.y = margin.y;
				break;
			case screen_quadrant::top_right:
				pos.x = m_virtual_width - overlay_width - margin.x;
				pos.y = margin.y;
				break;
			case screen_quadrant::bottom_left:
				pos.x = margin.x;
				pos.y = m_virtual_height - overlay_height - margin.y;
				break;
			case screen_quadrant::bottom_right:
				pos.x = m_virtual_width - overlay_width - margin.x;
				pos.y = m_virtual_height - overlay_height - margin.y;
				break;
			}

			if (m_center_x)
			{
				pos.x = overlay_width >= m_virtual_width ? 0 : (m_virtual_width - overlay_width) / 2;
			}

			if (m_center_y)
			{
				pos.y = overlay_height >= m_virtual_height ? 0 : (m_virtual_height - overlay_height) / 2;
			}

			elm.set_pos(pos.x, pos.y);
			elm.set_padding(padding.x1, padding.x2, padding.y1, padding.y2);
		}

		void perf_metrics_overlay::reset_transforms()
		{
			const u16 fps_graph_h = 60;
			const u16 frametime_graph_h = 45;

			if (m_framerate_graph_enabled)
			{
				m_fps_graph.set_size(m_fps_graph.w, fps_graph_h);
			}

			if (m_frametime_graph_enabled)
			{
				m_frametime_graph.set_size(m_frametime_graph.w, frametime_graph_h);
			}

			// Set body/titles transform
			if (m_force_repaint)
			{
				reset_body();
				reset_titles();
			}
			else
			{
				reset_transform(m_body);
				reset_transform(m_titles);
			}

			if (m_framerate_graph_enabled || m_frametime_graph_enabled)
			{
				// Position the graphs within the body
				const u16 graphs_width = m_body.w;
				const u16 body_left = m_body.x;
				s16 y_offset = m_body.y;

				if (m_body.h > 0)
				{
					y_offset += static_cast<s16>(m_body.h + m_padding);
				}

				if (m_framerate_graph_enabled)
				{
					if (m_force_repaint)
					{
						m_fps_graph.set_font_size(static_cast<u16>(m_font_size * 0.8));
					}
					m_fps_graph.update();
					m_fps_graph.set_pos(body_left, y_offset);
					m_fps_graph.set_size(graphs_width, fps_graph_h);

					y_offset += m_fps_graph.get_height();
				}

				if (m_frametime_graph_enabled)
				{
					if (m_force_repaint)
					{
						m_frametime_graph.set_font_size(static_cast<u16>(m_font_size * 0.8));
					}
					m_frametime_graph.update();
					m_frametime_graph.set_pos(body_left, y_offset);
					m_frametime_graph.set_size(graphs_width, frametime_graph_h);
				}
			}

			m_force_repaint = false;
		}

		void perf_metrics_overlay::reset_body()
		{
			m_body.set_font(m_font_size, m_font);
			m_body.fore_color = convert_color_code(m_color_body, m_opacity);
			m_body.back_color = convert_color_code(m_background_body, m_opacity);
			reset_transform(m_body);
		}

		void perf_metrics_overlay::reset_titles()
		{
			m_titles.set_font(m_font_size, m_font);
			m_titles.fore_color = convert_color_code(m_color_title, m_opacity);
			m_titles.back_color = convert_color_code(m_background_title, m_opacity);
			reset_transform(m_titles);

			switch (m_detail)
			{
			case detail_level::none: [[fallthrough]];
			case detail_level::minimal: [[fallthrough]];
			case detail_level::low: m_titles.set_text(""); break;
			case detail_level::medium: m_titles.set_text(fmt::format("\n\n%s", title1_medium)); break;
			case detail_level::high: m_titles.set_text(fmt::format("\n\n%s\n\n\n\n\n\n%s", title1_high, title2)); break;
			}
			m_titles.auto_resize();
			m_titles.refresh();
		}

		void perf_metrics_overlay::init()
		{
			m_padding = m_font_size / 2;
			m_fps_graph.set_one_percent_sort_high(false);
			m_frametime_graph.set_one_percent_sort_high(true);

			reset_transforms();
			force_next_update();

			if (!m_is_initialised)
			{
				m_update_timer.Start();
				m_frametime_timer.Start();
			}

			update(get_system_time());

			// The text might have changed during the update. Recalculate positions.
			reset_transforms();

			m_is_initialised = true;
			retro_atomic_store_release_int(&visible, 1);
		}

		void perf_metrics_overlay::set_framerate_graph_enabled(bool enabled)
		{
			if (m_framerate_graph_enabled == enabled)
				return;

			m_framerate_graph_enabled = enabled;

			if (enabled)
			{
				m_fps_graph.set_title("Framerate: 00.0");
				m_fps_graph.set_font_size(static_cast<u16>(m_font_size * 0.8));
				m_fps_graph.set_color(convert_color_code(m_color_body, m_opacity));
				m_fps_graph.set_guide_interval(10);
			}

			m_force_repaint = true;
		}

		void perf_metrics_overlay::set_frametime_graph_enabled(bool enabled)
		{
			if (m_frametime_graph_enabled == enabled)
				return;

			m_frametime_graph_enabled = enabled;

			if (enabled)
			{
				m_frametime_graph.set_title("Frametime: 0.0");
				m_frametime_graph.set_font_size(static_cast<u16>(m_font_size * 0.8));
				m_frametime_graph.set_color(convert_color_code(m_color_body, m_opacity));
				m_frametime_graph.set_guide_interval(8);
			}

			m_force_repaint = true;
		}

		void perf_metrics_overlay::set_framerate_datapoint_count(u32 datapoint_count)
		{
			if (m_fps_graph.get_datapoint_count() == datapoint_count)
				return;

			m_fps_graph.set_count(datapoint_count);
			m_force_repaint = true;
		}

		void perf_metrics_overlay::set_frametime_datapoint_count(u32 datapoint_count)
		{
			if (m_frametime_graph.get_datapoint_count() == datapoint_count)
				return;

			m_frametime_graph.set_count(datapoint_count);
			m_force_repaint = true;
		}

		void perf_metrics_overlay::set_graph_detail_levels(perf_graph_detail_level framerate_level, perf_graph_detail_level frametime_level)
		{
			m_fps_graph.set_labels_visible(
				framerate_level == perf_graph_detail_level::show_all || framerate_level == perf_graph_detail_level::show_min_max,
				framerate_level == perf_graph_detail_level::show_all || framerate_level == perf_graph_detail_level::show_one_percent_avg);
			m_frametime_graph.set_labels_visible(
				frametime_level == perf_graph_detail_level::show_all || frametime_level == perf_graph_detail_level::show_min_max,
				frametime_level == perf_graph_detail_level::show_all || frametime_level == perf_graph_detail_level::show_one_percent_avg);

			m_force_repaint = true;
		}

		void perf_metrics_overlay::set_detail_level(detail_level level)
		{
			if (m_detail == level)
				return;

			m_detail = level;

			m_force_repaint = true;
		}

		void perf_metrics_overlay::set_position(screen_quadrant quadrant)
		{
			if (m_quadrant == quadrant)
				return;

			m_quadrant = quadrant;

			m_force_repaint = true;
		}

		// In ms
		void perf_metrics_overlay::set_update_interval(u32 update_interval)
		{
			m_update_interval = update_interval;
		}

		void perf_metrics_overlay::set_font(std::string font)
		{
			if (m_font == font)
				return;

			m_font = std::move(font);

			m_force_repaint = true;
		}

		void perf_metrics_overlay::set_font_size(u16 font_size)
		{
			if (m_font_size == font_size)
				return;

			m_font_size = font_size;
			m_padding = m_font_size / 2;

			m_force_repaint = true;
		}

		void perf_metrics_overlay::set_margins(f32 margin_x, f32 margin_y, bool center_x, bool center_y)
		{
			if (m_margin_x == margin_x && m_margin_y == margin_y && m_center_x == center_x && m_center_y == center_y)
				return;

			m_margin_x = margin_x;
			m_margin_y = margin_y;
			m_center_x = center_x;
			m_center_y = center_y;

			m_force_repaint = true;
		}

		void perf_metrics_overlay::set_opacity(f32 opacity)
		{
			if (m_opacity == opacity)
				return;

			m_opacity = opacity;

			m_force_repaint = true;
		}

		void perf_metrics_overlay::set_body_colors(std::string color, std::string background)
		{
			if (m_color_body == color && m_background_body == background)
				return;

			m_color_body = std::move(color);
			m_background_body = std::move(background);

			m_force_repaint = true;
		}

		void perf_metrics_overlay::set_title_colors(std::string color, std::string background)
		{
			if (m_color_title == color && m_background_title == background)
				return;

			m_color_title = std::move(color);
			m_background_title = std::move(background);

			m_force_repaint = true;
		}

		void perf_metrics_overlay::force_next_update()
		{
			m_force_update = true;
		}

		void perf_metrics_overlay::set_render_viewport(u16 width, u16 height)
		{
			u16 new_virtual_width = virtual_width;
			u16 new_virtual_height = virtual_height;

			if (use_window_space && width > 0 && height > 0)
			{
				const double scale_x = static_cast<double>(width) / virtual_width;
				const double scale_y = static_cast<double>(height) / virtual_height;
				const double scale = std::min(scale_x, scale_y);

				new_virtual_width = static_cast<u16>(std::min<u32>(
					static_cast<u32>(std::lround(width / scale)),
					std::numeric_limits<u16>::max()));

				new_virtual_height = static_cast<u16>(std::min<u32>(
					static_cast<u32>(std::lround(height / scale)),
					std::numeric_limits<u16>::max()));
			}

			if (m_virtual_width == new_virtual_width && m_virtual_height == new_virtual_height)
				return;

			m_virtual_width = new_virtual_width;
			m_virtual_height = new_virtual_height;

			if (m_is_initialised)
			{
				reset_transforms();
			}
		}

		perf_metrics_overlay::~perf_metrics_overlay()
		{
			rsx_forget_spu_threads();
		}

		void perf_metrics_overlay::update(u64 /*timestamp_us*/)
		{
			const auto elapsed_update = m_update_timer.GetElapsedTimeInMilliSec();
			const bool do_update = m_force_update || elapsed_update >= m_update_interval;

			if (m_is_initialised)
			{
				if (m_frametime_graph_enabled && !m_force_update)
				{
					const float elapsed_frame = static_cast<float>(m_frametime_timer.GetElapsedTimeInMilliSec());
					m_frametime_timer.Start();
					m_frametime_graph.record_datapoint(elapsed_frame, do_update);
					m_frametime_graph.set_title(fmt::format("Frametime: %4.1f", elapsed_frame).c_str());
				}

				if (m_force_repaint)
				{
					reset_transforms();
				}
			}

			if (!m_force_update)
			{
				++m_frames;
			}

			if (do_update)
			{
				// 1. Fetch/calculate metrics we'll need
				if (!m_is_initialised || !m_force_update)
				{
					m_update_timer.Start();

					auto& rsx_thread = g_fxo->get<rsx::thread>();

					switch (m_detail)
					{
					case detail_level::high:
					{
						m_frametime = std::max(0.f, static_cast<float>(elapsed_update / m_frames));

						m_rsx_load = rsx_thread.get_load();

						m_total_threads = utils::cpu_stats::get_current_thread_count();

						[[fallthrough]];
					}
					case detail_level::medium:
					{
						// Thread time of this interval only (get_cycles gives what a thread used since it was last
						// asked), and the thread of each kind that used the most. Summed without end, as before,
						// the three shares were the average since the overlay came up, loading included, and said
						// nothing of the scene on screen
						u64 ppu_peak = 0, spu_peak = 0;
						u32 ppu_peak_id = 0;

						struct spu_look { u64 cycles; u32 pc; bool waiting; u32 id; u32 idm_id; };
						spu_look spu_each[8]{};
						usz spu_count = 0;

						m_ppu_cycles = 0;
						m_spu_cycles = 0;

						m_ppus = idm::select<named_thread<ppu_thread>>([&](u32 idm_id, named_thread<ppu_thread>& ppu)
						{
							const u64 cycles = thread_ctrl::get_cycles(ppu);
							m_ppu_cycles += cycles;

							if (cycles > ppu_peak)
							{
								ppu_peak = cycles;
								ppu_peak_id = idm_id;
								m_ppu_peak_name = ppu.get_name();
							}
						});

						m_spus = idm::select<named_thread<spu_thread>>([&](u32 idm_id, named_thread<spu_thread>& spu)
						{
							const u64 cycles = thread_ctrl::get_cycles(spu);
							m_spu_cycles += cycles;

							if (spu_count < std::size(spu_each))
							{
								// Where the thread is as this is read (one look, not an average): a thread that
								// spins is found at the same place every time
								spu_each[spu_count++] = {cycles, spu.pc, !!(spu.state & cpu_flag::wait), spu.lv2_id, idm_id};
							}

							if (cycles > spu_peak)
							{
								spu_peak = cycles;
								m_spu_peak_name = spu.get_name();
							}
						});

						m_rsx_cycles = rsx_thread.get_cycles();

						// Of one host core: thread time over the time that passed. Thread time is in cycles of the
						// time stamp counter on Windows and in nanoseconds elsewhere
#ifdef _WIN32
						const f64 per_second = static_cast<f64>(utils::get_tsc_freq());
#else
						const f64 per_second = 1e9;
#endif
						const f64 core = per_second * elapsed_update / 1000.;

						m_peaks_known = core > 0.;

						if (m_peaks_known)
						{
							m_ppu_peak = static_cast<f32>(100. * ppu_peak / core);
							m_spu_peak = static_cast<f32>(100. * spu_peak / core);
							m_rsx_peak = static_cast<f32>(100. * m_rsx_cycles / core);
							m_spu_cores = static_cast<f32>(m_spu_cycles / core);
							m_ppu_cores = static_cast<f32>(m_ppu_cycles / core);

							m_spu_lines.clear();

							// For each SPU thread: its share of a core, in how many of the looks since the text was last
							// made it was waiting, and the three places it was seen at most - by the game's SPU program
							// and how far into its image, the code looked for in the SPU programs of the game's
							// executable (a millisecond's search, here where the text is made; the last found are kept),
							// or by where it is in the executable for code in no named program (a SPURS job's)
							struct code_found { u8 code[16]; const char* name; u32 addr; u32 offset; };
							static code_found s_found[64]{};
							static u32 s_found_next = 0;

							for (usz i = 0; i < spu_count; i++)
							{
								spu_look_thread* seen = nullptr;

								for (u32 k = 0; k < s_spu_look_count; k++)
								{
									if (s_spu_look[k].ref->lv2_id == spu_each[i].id)
									{
										seen = &s_spu_look[k];
										break;
									}
								}

								if (!seen || !seen->looks)
								{
									fmt::append(m_spu_lines, "\n  SPU %x: %3.0f %% at 0x%05x %s", spu_each[i].id >> 24 & 0xf, 100. * spu_each[i].cycles / core, spu_each[i].pc, spu_each[i].waiting ? "waiting" : "running");
									continue;
								}

								fmt::append(m_spu_lines, "\n  SPU %x: %3.0f %%, waiting %.0f %%", spu_each[i].id >> 24 & 0xf, 100. * spu_each[i].cycles / core, 100. * seen->waiting / seen->looks);

								// Where it waited, the two places most, on the same line: the channel it read or wrote there
								{
									const spu_look_slot* waits[2]{};

									for (const spu_look_slot& slot : seen->waiting_slots)
									{
										const spu_look_slot* in = slot.count ? &slot : nullptr;

										for (const spu_look_slot*& place : waits)
										{
											if (in && (!place || in->count > place->count))
											{
												std::swap(in, place);
											}
										}
									}

									for (const spu_look_slot* slot : waits)
									{
										if (!slot)
										{
											break;
										}

										const u32 op = read_from_ptr<be_t<u32>>(slot->code);
										const char* name = nullptr;
										u32 offset = 0;
										const u32 addr = ppu_find_spu_code(slot->code, sizeof(slot->code), &name, &offset);
										const std::string where = name ? fmt::format("%s+0x%x", std::string_view(name).substr(0, std::min<usz>(std::string_view(name).find('_'), 16)), offset)
											: addr ? fmt::format("exe 0x%x", addr) : fmt::format("0x%05x", slot->pc);

										// rdch and wrch: 11-bit opcodes 0x00d and 0x10d, the channel in bits 7 to 13
										fmt::append(m_spu_lines, "%s %.0f %% %s %s %u", slot == waits[0] ? ":" : ",", 100. * slot->count / seen->looks, where,
											(op >> 21) == 0x00d ? "rdch" : (op >> 21) == 0x10d ? "wrch" : "op", (op >> 21) == 0x00d || (op >> 21) == 0x10d ? (op >> 7) & 0x7f : op);
									}
								}

								// The five places it ran most; a place in the same program as the one before it by its offset alone
								const spu_look_slot* top[5]{};
								std::string_view last_name;

								for (const spu_look_slot& slot : seen->slots)
								{
									const spu_look_slot* in = slot.count ? &slot : nullptr;

									for (const spu_look_slot*& place : top)
									{
										if (in && (!place || in->count > place->count))
										{
											std::swap(in, place);
										}
									}
								}

								for (const spu_look_slot* slot : top)
								{
									if (!slot)
									{
										break;
									}

									const code_found* found = nullptr;

									for (const code_found& f : s_found)
									{
										if (f.addr && !std::memcmp(f.code, slot->code, sizeof(f.code)))
										{
											found = &f;
											break;
										}
									}

									if (!found)
									{
										const char* name = nullptr;
										u32 offset = 0;

										if (const u32 addr = ppu_find_spu_code(slot->code, sizeof(slot->code), &name, &offset))
										{
											code_found& f = s_found[s_found_next++ % std::size(s_found)];
											std::memcpy(f.code, slot->code, sizeof(f.code));
											f.name = name;
											f.addr = addr;
											f.offset = offset;
											found = &f;
										}
									}

									const f64 share = 100. * slot->count / seen->looks;

									if (found && found->name)
									{
										const std::string_view full = found->name;
										const std::string_view name = full.substr(0, std::min<usz>(full.find('_'), 20));
										fmt::append(m_spu_lines, "%s%.0f %% %s+0x%x", slot == top[0] ? "\n     " : ", ", share, name == last_name ? std::string_view{} : name, found->offset);
										last_name = name;
									}
									else if (found)
									{
										fmt::append(m_spu_lines, "%s%.0f %% exe 0x%x", slot == top[0] ? "\n     " : ", ", share, found->addr);
									}
									else
									{
										fmt::append(m_spu_lines, "%s%.0f %% at 0x%05x", slot == top[0] ? "\n     " : ", ", share, slot->pc);
									}
								}

								// Its atomic commands since the looks began: conditional writes (failed, under the full lock),
								// reservation reads that slept
								{
									const spu_thread& spu = *seen->ref;
									fmt::append(m_spu_lines, "\n     %u putllc (%u lost, %u under the full lock), %u getllar sleeps",
										static_cast<u32>(retro_atomic_load_relaxed_size(&spu.stat_putllc) - seen->atomics_before[0]),
										static_cast<u32>(retro_atomic_load_relaxed_size(&spu.stat_putllc_lost) - seen->atomics_before[1]),
										static_cast<u32>(retro_atomic_load_relaxed_size(&spu.stat_full_lock) - seen->atomics_before[2]),
										static_cast<u32>(retro_atomic_load_relaxed_size(&spu.stat_getllar_sleep) - seen->atomics_before[3]));

									// How many of the other threads ran beside it: while it waited, while it ran
									if (seen->waiting)
									{
										fmt::append(m_spu_lines, "; others ran %.1f as it waited", 1. * seen->others_running_waiting / seen->waiting);
									}

									if (seen->looks != seen->waiting)
									{
										fmt::append(m_spu_lines, "%s %.1f as it ran", seen->waiting ? "," : "; others ran", 1. * seen->others_running_running / (seen->looks - seen->waiting));
									}

									// Its waits for a lost reservation that slept: woken by the writer's notice, or by a sleep
									// running out (100 us, the line then looked at again)
									if (const usz sleeps = retro_atomic_load_relaxed_size(&spu.stat_lr_sleeps) - seen->atomics_before[4])
									{
										fmt::append(m_spu_lines, "\n     %u reservation waits slept: %u woken by a notice, %u sleeps ran out", static_cast<u32>(sleeps),
											static_cast<u32>(retro_atomic_load_relaxed_size(&spu.stat_lr_notified) - seen->atomics_before[6]),
											static_cast<u32>(retro_atomic_load_relaxed_size(&spu.stat_lr_timeouts) - seen->atomics_before[5]));
									}
								}

							}
						}

						// What the RSX thread waited for since the text was last made, of the time between: no commands
						// (the PPU), a jump to itself (a place the PPU or an SPU has yet to patch), a NOP, a semaphore (work
						// on the SPUs or the PPU still to be done), the frame limit
						{
							static s64 s_waited_before[5]{};
							static u64 s_waited_at = 0;
							const u64 now_us = get_system_time();
							const s64 waited[5] =
							{
								retro_atomic_load_acquire_64(&rsx_thread.performance_counters.waited_empty),
								retro_atomic_load_acquire_64(&rsx_thread.performance_counters.waited_spinning),
								retro_atomic_load_acquire_64(&rsx_thread.performance_counters.waited_nop),
								retro_atomic_load_acquire_64(&rsx_thread.performance_counters.waited_semaphore),
								retro_atomic_load_acquire_64(&rsx_thread.performance_counters.waited_limit),
							};

							if (s_waited_at && now_us > s_waited_at)
							{
								const f64 span = static_cast<f64>(now_us - s_waited_at) / 100.;
								fmt::append(m_spu_lines, "\n  RSX waited: %.0f %% for commands, %.0f %% at jumps to itself, %.0f %% on NOPs, %.0f %% on semaphores, %.0f %% for the frame limit",
									(waited[0] - s_waited_before[0]) / span, (waited[1] - s_waited_before[1]) / span, (waited[2] - s_waited_before[2]) / span,
									(waited[3] - s_waited_before[3]) / span, (waited[4] - s_waited_before[4]) / span);
							}

							// Where its busy time went (the renderer's own timing, on at "High"): the rest is reading
							// the commands and the work between draws
							{
								static s64 s_time_before[6]{};
								const s64 times[6] =
								{
									retro_atomic_load_acquire_64(&rsx_thread.performance_counters.time_setup),
									retro_atomic_load_acquire_64(&rsx_thread.performance_counters.time_vertex),
									retro_atomic_load_acquire_64(&rsx_thread.performance_counters.time_textures),
									retro_atomic_load_acquire_64(&rsx_thread.performance_counters.time_draw),
									retro_atomic_load_acquire_64(&rsx_thread.performance_counters.time_flip),
									retro_atomic_load_acquire_64(&rsx_thread.performance_counters.draw_calls),
								};

								if (s_waited_at && now_us > s_waited_at && times[5] > s_time_before[5])
								{
									const f64 span = static_cast<f64>(now_us - s_waited_at) / 100.;
									const f64 secs = static_cast<f64>(now_us - s_waited_at) / 1000000.;
									const s64 draws = times[5] - s_time_before[5];
									s64 timed = 0;
									for (int i = 0; i < 5; i++)
										timed += times[i] - s_time_before[i];
									fmt::append(m_spu_lines, "\n  RSX time: %.0f %% set-up, %.0f %% vertices, %.0f %% textures, %.0f %% draws, %.0f %% present; %.0f draws a second, %.2f us a draw",
										(times[0] - s_time_before[0]) / span, (times[1] - s_time_before[1]) / span, (times[2] - s_time_before[2]) / span,
										(times[3] - s_time_before[3]) / span, (times[4] - s_time_before[4]) / span,
										static_cast<f64>(draws) / secs, static_cast<f64>(timed) / static_cast<f64>(draws));
								}

								std::memcpy(s_time_before, times, sizeof(times));
							}

							std::memcpy(s_waited_before, waited, sizeof(waited));
							s_waited_at = now_us;
						}

						// The busiest PPU thread since the text was last made: how often it was in a system call or library
						// function, and the three it was in most (waits there are what the threads it feeds wait on)
						if (s_ppu_look.ref && s_ppu_look.looks)
						{
							ppu_look_thread& t = s_ppu_look;
							decltype(&t.slots[0]) top[3]{};

							for (auto& slot : t.slots)
							{
								auto* in = slot.count ? &slot : nullptr;

								for (auto*& place : top)
								{
									if (in && (!place || in->count > place->count))
									{
										std::swap(in, place);
									}
								}
							}

							fmt::append(m_spu_lines, "\n  %s: in calls %.0f %%", t.ref->get_name().substr(0, 24), 100. * t.in_function / t.looks);

							for (auto* slot : top)
							{
								if (slot)
								{
									fmt::append(m_spu_lines, "%s %.0f %% %s at 0x%x", slot == top[0] ? ":" : ",", 100. * slot->count / t.looks, slot->name, slot->cia);
								}
							}

							// Where the game called from (the return address, less the call), and who woke it there last
							fmt::append(m_spu_lines, "\n  called from");

							for (auto* slot : top)
							{
								if (slot)
								{
									std::string waker = "-";

									if (const u32 id = slot->woken_by)
									{
										if (const auto ppu = idm::get_unlocked<named_thread<ppu_thread>>(id))
										{
											waker = ppu->get_name().substr(0, 24);
										}
										else if (const auto spu = idm::get_unlocked<named_thread<spu_thread>>(id))
										{
											waker = spu->get_name().substr(0, 24);
										}
										else
										{
											waker = fmt::format("0x%x", id);
										}
									}

									fmt::append(m_spu_lines, "%s 0x%x (woken by %s)", slot == top[0] ? ":" : ",", slot->lr - 4, waker);
								}
							}

							// Where it ran outside calls: the firmware's functions (the libraries the core loads and runs, which
							// could be the core's own instead) by the export each piece of code is in or after, the rest the game's
							{
								u32 ats[std::size(t.code)];
								u32 counts[std::size(t.code)];
								std::string names[std::size(t.code)];
								usz n = 0;

								for (const auto& c : t.code)
								{
									if (c.count)
									{
										ats[n] = c.at;
										counts[n++] = c.count;
									}
								}

								ppu_name_code_addresses(ats, n, names);

								std::vector<std::pair<std::string, u32>> by_name;
								u32 game = 0;

								for (usz i = 0; i < n; i++)
								{
									if (names[i].empty())
									{
										game += counts[i];
										continue;
									}

									// The function, less where in it
									const std::string fn = names[i].substr(0, names[i].rfind('+'));
									auto found = std::find_if(by_name.begin(), by_name.end(), [&](const auto& e) { return e.first == fn; });

									if (found == by_name.end())
									{
										by_name.emplace_back(fn, counts[i]);
									}
									else
									{
										found->second += counts[i];
									}
								}

								std::sort(by_name.begin(), by_name.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
								fmt::append(m_spu_lines, "\n  ran: %.0f %% game code", 100. * game / t.looks);

								for (usz i = 0; i < by_name.size() && i < 4; i++)
								{
									fmt::append(m_spu_lines, ", %.0f %% %s", 100. * by_name[i].second / t.looks, by_name[i].first);
								}
							}
						}

						s_ppu_look.ref.reset();
						s_ppu_look.looks = 0;
						s_ppu_look.in_function = 0;
						std::memset(s_ppu_look.slots, 0, sizeof(s_ppu_look.slots));
						std::memset(s_ppu_look.code, 0, sizeof(s_ppu_look.code));

						if (ppu_peak_id)
						{
							s_ppu_look.ref = idm::get_unlocked<named_thread<ppu_thread>>(ppu_peak_id);
						}

						// The EDGE geometry jobs since the text was last made: done by the core, or left to the game and why
						{
							static usz s_geometry_before[32]{};
							static const char* const s_geometry_why[] = {"done", "inputs", "tables", "vertexes", "indexes", "hole", "layout", "matrices", "skinning", "stream", "range", "descriptor", "room", "no FMA",
								"went to the shared buffer", "waited for the RSX", "reads of the RSX while waiting"};
							usz now[32]{};
							const usz kinds = spu_edge_geom_counts(now, std::size(now));
							usz total = 0;

							for (usz i = 0; i < kinds; i++)
							{
								total += now[i] - s_geometry_before[i];
							}

							if (total)
							{
								fmt::append(m_spu_lines, "\n  Geometry jobs: %u native", static_cast<u32>(now[0] - s_geometry_before[0]));

								for (usz i = 1; i < kinds && i < std::size(s_geometry_why); i++)
								{
									if (now[i] != s_geometry_before[i])
									{
										fmt::append(m_spu_lines, ", %u %s", static_cast<u32>(now[i] - s_geometry_before[i]), s_geometry_why[i]);
									}
								}
							}

							std::memcpy(s_geometry_before, now, sizeof(now));
						}

						// The threads to look at until the text is next made, their looks begun again
						{
							u32 count = 0;

							for (usz i = 0; i < spu_count && count < std::size(s_spu_look); i++)
							{
								if (auto ref = idm::get_unlocked<named_thread<spu_thread>>(spu_each[i].idm_id))
								{
									spu_look_thread& t = s_spu_look[count++];
									t.ref = std::move(ref);
									t.looks = 0;
									t.waiting = 0;
									t.others_running_waiting = 0;
									t.others_running_running = 0;
									std::memset(t.slots, 0, sizeof(t.slots));
									std::memset(t.waiting_slots, 0, sizeof(t.waiting_slots));
									t.atomics_before[0] = retro_atomic_load_relaxed_size(&t.ref->stat_putllc);
									t.atomics_before[1] = retro_atomic_load_relaxed_size(&t.ref->stat_putllc_lost);
									t.atomics_before[2] = retro_atomic_load_relaxed_size(&t.ref->stat_full_lock);
									t.atomics_before[3] = retro_atomic_load_relaxed_size(&t.ref->stat_getllar_sleep);
									t.atomics_before[4] = retro_atomic_load_relaxed_size(&t.ref->stat_lr_sleeps);
									t.atomics_before[5] = retro_atomic_load_relaxed_size(&t.ref->stat_lr_timeouts);
									t.atomics_before[6] = retro_atomic_load_relaxed_size(&t.ref->stat_lr_notified);
								}
							}

							for (u32 i = count; i < s_spu_look_count; i++)
							{
								s_spu_look[i].ref.reset();
							}

							s_spu_look_count = count;
						}

						m_total_cycles = std::max<u64>(1, m_ppu_cycles + m_spu_cycles + m_rsx_cycles);
						m_cpu_usage    = static_cast<f32>(m_cpu_stats.get_usage());

						m_ppu_usage = std::clamp(m_cpu_usage * m_ppu_cycles / m_total_cycles, 0.f, 100.f);
						m_spu_usage = std::clamp(m_cpu_usage * m_spu_cycles / m_total_cycles, 0.f, 100.f);
						m_rsx_usage = std::clamp(m_cpu_usage * m_rsx_cycles / m_total_cycles, 0.f, 100.f);

						[[fallthrough]];
					}
					case detail_level::low:
					{
						if (m_detail == detail_level::low) // otherwise already acquired in medium
							m_cpu_usage = static_cast<f32>(m_cpu_stats.get_usage());

						[[fallthrough]];
					}
					case detail_level::minimal:
					{
						[[fallthrough]];
					}
					case detail_level::none:
					{
						m_fps = std::max(0.f, static_cast<f32>(m_frames / (elapsed_update / 1000)));
						if (m_is_initialised && m_framerate_graph_enabled)
						{
							m_fps_graph.record_datapoint(m_fps, true);
							m_fps_graph.set_title(fmt::format("Framerate: %04.1f", m_fps).c_str());
						}
						break;
					}
					}
				}

				// 2. Format output string
				std::string perf_text;

				switch (m_detail)
				{
				case detail_level::none:
				{
					break;
				}
				case detail_level::minimal:
				{
					fmt::append(perf_text, "FPS : %05.2f", m_fps);
					break;
				}
				case detail_level::low:
				{
					fmt::append(perf_text, "FPS : %05.2f\n"
					                         "CPU : %04.1f %%",
					    m_fps, m_cpu_usage);
					break;
				}
				case detail_level::medium:
				{
					fmt::append(perf_text, "FPS : %05.2f\n\n"
					                         "%s\n"
					                         " PPU   : %04.1f %%\n"
					                         " SPU   : %04.1f %%\n"
					                         " RSX   : %04.1f %%\n"
					                         " Total : %04.1f %%",
					    m_fps, std::string(title1_medium.size(), ' '), m_ppu_usage, m_spu_usage, m_rsx_usage, m_cpu_usage, std::string(title2.size(), ' '));
					break;
				}
				case detail_level::high:
				{
					fmt::append(perf_text, "FPS : %05.2f (%03.1fms)\n\n"
					                         "%s\n"
					                         " PPU   : %04.1f %% (%2u)\n"
					                         " SPU   : %04.1f %% (%2u)\n"
					                         " RSX   : %04.1f %% ( 1)\n"
					                         " Total : %04.1f %% (%2u)\n\n"
					                         "%s\n"
					                         " RSX   : %02u %%",
					    m_fps, m_frametime, std::string(title1_high.size(), ' '), m_ppu_usage, m_ppus, m_spu_usage, m_spus, m_rsx_usage, m_cpu_usage, m_total_threads, std::string(title2.size(), ' '), m_rsx_load);

					if (m_peaks_known)
					{
						// Which thread is the limit cannot be told from shares of the whole machine: a frame waits
						// for the one thread that has no time left, however idle the rest is
						fmt::append(perf_text, "\n\nOf one core:\n"
						                         " PPU all %4.2f, most %3.0f %% %s\n"
						                         " SPU all %4.2f, most %3.0f %% %s\n"
						                         " RSX %3.0f %%",
						    m_ppu_cores, m_ppu_peak, m_ppu_peak_name.substr(0, 40), m_spu_cores, m_spu_peak, m_spu_peak_name.substr(0, 40), m_rsx_peak);
						perf_text += m_spu_lines;
					}
					break;
				}
				}

				m_body.set_text(perf_text);

				if (perf_text.empty())
				{
					if (m_body.w > 0 || m_body.h > 0)
					{
						m_body.set_size(0, 0);
						reset_transforms();
					}
				}
				else if (m_body.auto_resize())
				{
					reset_transforms();
				}

				m_body.refresh();

				if (!m_force_update)
				{
					m_frames = 0;
				}
				else
				{
					// Only force once
					m_force_update = false;
				}

				if (m_framerate_graph_enabled)
				{
					m_fps_graph.update();
				}

				if (m_frametime_graph_enabled)
				{
					m_frametime_graph.update();
				}
			}
		}

		const compiled_resource* perf_metrics_overlay::get_compiled_kept()
		{
			if (!retro_atomic_load_acquire_int(&visible))
			{
				return &m_kept_nothing;
			}

			if (m_framerate_graph_enabled || m_frametime_graph_enabled)
			{
				// The graphs change with every frame
				return nullptr;
			}

			if (!m_kept_made || !m_body.is_compiled() || !m_titles.is_compiled())
			{
				m_kept = m_body.get_compiled();
				m_kept.add(m_titles.get_compiled());
				m_kept_made = true;
			}

			return &m_kept;
		}

		compiled_resource perf_metrics_overlay::get_compiled()
		{
			if (!retro_atomic_load_acquire_int(&visible))
			{
				return {};
			}

			compiled_resource compiled_resources = m_body.get_compiled();

			compiled_resources.add(m_titles.get_compiled());

			if (m_framerate_graph_enabled)
			{
				compiled_resources.add(m_fps_graph.get_compiled());
			}

			if (m_frametime_graph_enabled)
			{
				compiled_resources.add(m_frametime_graph.get_compiled());
			}

			return compiled_resources;
		}

		graph::graph()
		{
			m_label.set_font(8, "e046323ms.ttf");
			m_label.alignment = text_align::center;
			m_label.fore_color = { 1.f, 1.f, 1.f, 1.f };
			m_label.back_color = { 0.f, 0.f, 0.f, .7f };

			back_color = { 0.f, 0.f, 0.f, 0.5f };
		}

		void graph::set_pos(s16 _x, s16 _y)
		{
			m_label.set_pos(_x, _y);
			overlay_element::set_pos(_x, _y + m_label.h);
		}

		void graph::set_size(u16 _w, u16 _h)
		{
			m_label.set_size(_w, m_label.h);
			overlay_element::set_size(_w, _h);
		}

		void graph::set_title(std::string&& title)
		{
			m_title = std::move(title);
		}

		void graph::set_font(u16 font_size, std::string_view font_name)
		{
			m_label.set_font(font_size, font_name);
		}

		void graph::set_font_size(u16 font_size)
		{
			const auto font_name = m_label.get_font()->get_name().data();
			m_label.set_font(font_size, font_name);
		}

		void graph::set_count(u32 datapoint_count)
		{
			m_datapoint_count = datapoint_count;

			if (m_datapoints.empty())
			{
				m_datapoints.resize(m_datapoint_count, -1.0f);
			}
			else if (m_datapoints.empty() || m_datapoint_count < m_datapoints.size())
			{
				std::copy(m_datapoints.begin() + m_datapoints.size() - m_datapoint_count, m_datapoints.end(), m_datapoints.begin());
				m_datapoints.resize(m_datapoint_count);
			}
			else
			{
				m_datapoints.insert(m_datapoints.begin(), m_datapoint_count - m_datapoints.size(), -1.0f);
			}
		}

		void graph::set_color(color4f color)
		{
			m_color = color;
		}

		void graph::set_guide_interval(f32 guide_interval)
		{
			m_guide_interval = guide_interval;
		}

		void graph::set_labels_visible(bool show_min_max, bool show_1p_avg)
		{
			m_show_min_max = show_min_max;
			m_show_1p_avg = show_1p_avg;
		}

		void graph::set_one_percent_sort_high(bool sort_1p_high)
		{
			m_1p_sort_high = sort_1p_high;
		}

		u16 graph::get_height() const
		{
			return h + m_label.h + m_label.padding_top + m_label.padding_bottom;
		}

		u32 graph::get_datapoint_count() const
		{
			return m_datapoint_count;
		}

		void graph::record_datapoint(f32 datapoint, bool update_metrics)
		{
			ensure(datapoint >= 0.0f);

			// std::dequeue is only faster for large sizes, so just use a std::vector and resize once in while

			// Record datapoint
			m_datapoints.push_back(datapoint);

			// Cull vector when it gets large
			if (m_datapoints.size() > m_datapoint_count * 16ull)
			{
				std::copy(m_datapoints.begin() + m_datapoints.size() - m_datapoint_count, m_datapoints.end(), m_datapoints.begin());
				m_datapoints.resize(m_datapoint_count);
			}

			if (!update_metrics)
			{
				return;
			}

			m_min = max_v<f32>;
			m_max = 0.0f;
			m_avg = 0.0f;
			m_1p = 0.0f;

			std::vector<f32> valid_datapoints;

			// Make sure min/max reflects the data being displayed, not the entire datapoints vector
			for (usz i = m_datapoints.size() - m_datapoint_count; i < m_datapoints.size(); i++)
			{
				const f32 dp = m_datapoints[i];

				if (dp < 0) continue; // Skip initial negative values. They don't count.

				m_min = std::min(m_min, dp);
				m_max = std::max(m_max, dp);
				m_avg += dp;

				if (m_show_1p_avg)
				{
					valid_datapoints.push_back(dp);
				}
			}

			// Sanitize min value
			m_min = std::min(m_min, m_max);

			if (m_show_1p_avg && !valid_datapoints.empty())
			{
				// Sort datapoints (we are only interested in the lowest/highest 1%)
				const usz i_1p = valid_datapoints.size() / 100;
				const usz n_1p = i_1p + 1;

				if (m_1p_sort_high)
					std::nth_element(valid_datapoints.begin(), valid_datapoints.begin() + i_1p, valid_datapoints.end(), std::greater<f32>());
				else
					std::nth_element(valid_datapoints.begin(), valid_datapoints.begin() + i_1p, valid_datapoints.end());

				// Calculate statistics
				m_avg /= valid_datapoints.size();
				m_1p = std::accumulate(valid_datapoints.begin(), valid_datapoints.begin() + n_1p, 0.0f) / static_cast<float>(n_1p);
			}
		}

		void graph::update()
		{
			std::string fps_info = m_title;

			if (m_show_1p_avg)
			{
				fmt::append(fps_info, "\n1%%:%4.1f av:%4.1f", m_1p, m_avg);
			}

			if (m_show_min_max)
			{
				fmt::append(fps_info, "\nmn:%4.1f mx:%4.1f", m_min, m_max);
			}

			m_label.set_text(fps_info);
			m_label.set_padding(4, 4, 0, 4);

			m_label.auto_resize();
			m_label.refresh();

			// If label horizontal end is larger, widen graph width to match it
			set_size(std::max(m_label.w, w), h);
		}

		compiled_resource& graph::get_compiled()
		{
			if (is_compiled())
			{
				return compiled_resources;
			}

			overlay_element::get_compiled();

			const f32 normalize_factor = f32(h) / (m_max != 0.0f ? m_max : 1.0f);

			// Don't show guide lines if they'd be more dense than 1 guide line every 3 pixels
			const bool guides_too_dense = (m_max / m_guide_interval) > (h / 3.0f);

			if (m_guide_interval > 0 && !guides_too_dense)
			{
				auto& cmd_guides = compiled_resources.append({});
				auto& config_guides = cmd_guides.config;

				config_guides.color = { 1.f, 1.f, 1.f, .2f };
				config_guides.primitives = primitive_type::line_list;

				auto& verts_guides = compiled_resources.draw_commands.back().verts;

				for (auto y_off = m_guide_interval; y_off < m_max; y_off += m_guide_interval)
				{
					const f32 guide_y = y + h - y_off * normalize_factor;
					verts_guides.emplace_back(x, guide_y);
					verts_guides.emplace_back(static_cast<float>(x + w), guide_y);
				}
			}

			auto& cmd_graph = compiled_resources.append({});
			auto& config_graph = cmd_graph.config;

			config_graph.color = m_color;
			config_graph.primitives = primitive_type::line_strip;

			auto& verts_graph = compiled_resources.draw_commands.back().verts;

			f32 x_stride = w;
			if (m_datapoint_count > 2)
			{
				x_stride /= (m_datapoint_count - 1);
			}

			const usz tail_index_offset = m_datapoints.size() - m_datapoint_count;

			for (u32 i = 0; i < m_datapoint_count; ++i)
			{
				const f32 x_line = x + i * x_stride;
				const f32 y_line = y + h - (std::max(0.0f, m_datapoints[i + tail_index_offset]) * normalize_factor);
				verts_graph.emplace_back(x_line, y_line);
			}

			compiled_resources.add(m_label.get_compiled());

			return compiled_resources;
		}

		extern void reset_performance_overlay()
		{
			if (!g_cfg.misc.use_native_interface)
				return;

			if (auto manager = g_fxo->try_get<rsx::overlays::display_manager>())
			{
				auto& perf_settings = g_cfg.video.perf_overlay;
				auto perf_overlay = manager->get<rsx::overlays::perf_metrics_overlay>();

				if (perf_settings.enabled)
				{
					if (!perf_overlay)
					{
						perf_overlay = manager->create<rsx::overlays::perf_metrics_overlay>();
					}

					// On the RSX thread, which draws it: no lock
					perf_overlay->set_detail_level(perf_settings.level);
					perf_overlay->set_position(perf_settings.position);
					perf_overlay->set_update_interval(perf_settings.update_interval);
					perf_overlay->set_font(perf_settings.font);
					perf_overlay->set_font_size(perf_settings.font_size);
					perf_overlay->set_margins(static_cast<f32>(perf_settings.margin_x.get()), static_cast<f32>(perf_settings.margin_y.get()), perf_settings.center_x.get(), perf_settings.center_y.get());
					perf_overlay->use_window_space = perf_settings.use_window_space.get();
					perf_overlay->set_opacity(perf_settings.opacity / 100.f);
					perf_overlay->set_body_colors(perf_settings.color_body, perf_settings.background_body);
					perf_overlay->set_title_colors(perf_settings.color_title, perf_settings.background_title);
					perf_overlay->set_framerate_datapoint_count(perf_settings.framerate_datapoint_count);
					perf_overlay->set_frametime_datapoint_count(perf_settings.frametime_datapoint_count);
					perf_overlay->set_framerate_graph_enabled(perf_settings.framerate_graph_enabled.get());
					perf_overlay->set_frametime_graph_enabled(perf_settings.frametime_graph_enabled.get());
					perf_overlay->set_graph_detail_levels(perf_settings.framerate_graph_detail_level.get(), perf_settings.frametime_graph_detail_level.get());
					perf_overlay->init();
				}
				else if (perf_overlay)
				{
					manager->remove<rsx::overlays::perf_metrics_overlay>();
				}
			}
		}
	} // namespace overlays
} // namespace rsx
