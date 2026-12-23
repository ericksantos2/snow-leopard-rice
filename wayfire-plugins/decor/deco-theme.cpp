#include "deco-theme.hpp"
#include <wayfire/core.hpp>
#include <wayfire/opengl.hpp>
#include <wayfire/config.h>
#include <algorithm>
#include <cmath>

namespace wf
{
namespace decor
{
inline namespace sl_v4
{
decoration_theme_t::decoration_theme_t()
{}

int decoration_theme_t::get_title_height() const
{
    return 28;
}

int decoration_theme_t::get_border_size() const
{
    return 1;
}

double decoration_theme_t::get_button_scale() const
{
    return 18.0 / 28.0;
}

int decoration_theme_t::get_button_padding() const
{
    return 3;
}

bool decoration_theme_t::is_dark_mode() const
{
    wf::color_t c = active_color;
    return c.r < 0.5;
}

void decoration_theme_t::set_buttons(button_type_t flags)
{
    button_flags = flags;
}

static cairo_surface_t* create_snowleopard_bar_surface(int bar_w, int bar_h, bool active, bool dark)
{
    bar_w = std::max(bar_w, 16);
    bar_h = std::max(bar_h, 8);
    const double r = 11.0;

    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, bar_w, bar_h);
    cairo_t* cr = cairo_create(surf);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    auto path_rounded_top = [&](double inset)
    {
        double rad = std::max(1.0, r - inset);
        double x0 = inset;
        double y0 = inset;
        double x1 = bar_w - inset;
        double y1 = bar_h;
        cairo_new_sub_path(cr);
        cairo_arc(cr, x0 + rad, y0 + rad, rad, M_PI, 1.5 * M_PI);
        cairo_arc(cr, x1 - rad, y0 + rad, rad, 1.5 * M_PI, 2.0 * M_PI);
        cairo_line_to(cr, x1, y1);
        cairo_line_to(cr, x0, y1);
        cairo_close_path(cr);
    };

    cairo_save(cr);
    path_rounded_top(0.0);
    cairo_clip(cr);

    cairo_pattern_t* pat = cairo_pattern_create_linear(0, 0, 0, bar_h);
    if (dark)
    {
        if (active)
        {
            cairo_pattern_add_color_stop_rgba(pat, 0.00, 0.245, 0.245, 0.245, 1.00);
            cairo_pattern_add_color_stop_rgba(pat, 0.50, 0.200, 0.200, 0.200, 1.00);
            cairo_pattern_add_color_stop_rgba(pat, 1.00, 0.165, 0.165, 0.165, 1.00);
        } else
        {
            cairo_pattern_add_color_stop_rgba(pat, 0.00, 0.190, 0.190, 0.190, 0.98);
            cairo_pattern_add_color_stop_rgba(pat, 1.00, 0.145, 0.145, 0.145, 0.98);
        }
    } else
    {
        if (active)
        {
            cairo_pattern_add_color_stop_rgba(pat, 0.00, 0.855, 0.855, 0.875, 1.00);
            cairo_pattern_add_color_stop_rgba(pat, 0.12, 0.820, 0.820, 0.835, 1.00);
            cairo_pattern_add_color_stop_rgba(pat, 0.52, 0.773, 0.773, 0.784, 1.00);
            cairo_pattern_add_color_stop_rgba(pat, 0.94, 0.702, 0.702, 0.714, 1.00);
            cairo_pattern_add_color_stop_rgba(pat, 1.00, 0.682, 0.682, 0.694, 1.00);
        } else
        {
            cairo_pattern_add_color_stop_rgba(pat, 0.00, 0.878, 0.878, 0.892, 0.98);
            cairo_pattern_add_color_stop_rgba(pat, 0.50, 0.808, 0.808, 0.820, 0.98);
            cairo_pattern_add_color_stop_rgba(pat, 1.00, 0.737, 0.737, 0.749, 0.98);
        }
    }

    cairo_set_source(cr, pat);
    cairo_rectangle(cr, 0, 0, bar_w, bar_h);
    cairo_fill(cr);
    cairo_pattern_destroy(pat);

    // Top 1px specular highlight following the curve
    path_rounded_top(1.0);
    if (dark)
    {
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, active ? 0.16 : 0.08);
    } else
    {
        cairo_set_source_rgba(cr, 0.935, 0.935, 0.955, active ? 0.88 : 0.65);
    }
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    // Bottom 1px aluminum separator hairline
    if (dark)
    {
        cairo_set_source_rgba(cr, 0.07, 0.07, 0.07, active ? 0.88 : 0.68);
    } else
    {
        cairo_set_source_rgba(cr, 0.46, 0.46, 0.49, active ? 0.78 : 0.48);
    }
    cairo_rectangle(cr, 0, bar_h - 1.0, bar_w, 1.0);
    cairo_fill(cr);

    // Crisp outer 1px metallic border along the rounded top and sides
    path_rounded_top(0.5);
    if (dark)
    {
        cairo_set_source_rgba(cr, 0.38, 0.38, 0.38, active ? 0.40 : 0.24);
    } else
    {
        cairo_set_source_rgba(cr, 0.42, 0.42, 0.46, active ? 0.72 : 0.45);
    }
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    cairo_restore(cr);
    cairo_destroy(cr);
    return surf;
}

void decoration_theme_t::render_background(const wf::scene::render_instruction_t& data,
    wf::geometry_t rectangle, bool active) const
{
    int b = get_border_size();
    int th = get_title_height();
    int top_h = b + th;
    int w = std::max(16, (int)rectangle.width);

    // 1. Draw 1px left, right, and bottom borders ONLY below top_h (so top corners stay rounded & transparent!)
    if (rectangle.height > top_h && b > 0)
    {
        bool dark_frame = is_dark_mode();
        wf::color_t frame_col = dark_frame
            ? (active ? wf::color_t{0.32, 0.32, 0.32, 0.72} : wf::color_t{0.24, 0.24, 0.24, 0.55})
            : (active ? wf::color_t{0.42, 0.47, 0.55, 0.72} : wf::color_t{0.62, 0.66, 0.72, 0.55});
        double body_y = rectangle.y + top_h;
        double body_h = rectangle.height - top_h;
        // Left border
        data.pass->add_rect(frame_col, data.target, wf::geometry_t{rectangle.x, body_y, (double)b, body_h}, data.damage);
        // Right border
        data.pass->add_rect(frame_col, data.target, wf::geometry_t{rectangle.x + rectangle.width - b, body_y, (double)b, body_h}, data.damage);
        // Bottom border
        data.pass->add_rect(frame_col, data.target, wf::geometry_t{rectangle.x, rectangle.y + rectangle.height - b, rectangle.width, (double)b}, data.damage);
    }

    // 2. Rounded-top brushed-aluminum vertical gradient across the titlebar strip
    if (th > 0)
    {
        bool dark = is_dark_mode();
        if (cached_bar_w != w || cached_bar_h != top_h || cached_dark != dark || !active_bar_tex.get_texture() || !inactive_bar_tex.get_texture())
        {
            auto s_act = create_snowleopard_bar_surface(w, top_h, true, dark);
            active_bar_tex = wf::owned_texture_t{s_act};
            cairo_surface_destroy(s_act);

            auto s_inact = create_snowleopard_bar_surface(w, top_h, false, dark);
            inactive_bar_tex = wf::owned_texture_t{s_inact};
            cairo_surface_destroy(s_inact);

            cached_bar_w = w;
            cached_bar_h = top_h;
            cached_dark  = dark;
        }

        auto tex = active ? active_bar_tex.get_texture() : inactive_bar_tex.get_texture();
        if (tex)
        {
            wf::geometry_t top_rect = {
                rectangle.x,
                rectangle.y,
                rectangle.width,
                (double)std::min(top_h, (int)rectangle.height)
            };
            data.pass->add_texture(tex, data.target, top_rect, data.damage);
        }
    }
}

cairo_surface_t* decoration_theme_t::render_text(std::string text,
    int width, int height) const
{
    const auto format = CAIRO_FORMAT_ARGB32;
    auto surface = cairo_image_surface_create(format, std::max(width, 1), std::max(height, 1));

    if (height <= 0 || width <= 0)
    {
        return surface;
    }

    auto cr = cairo_create(surface);

    // Explicit Snow Leopard Inter SemiBold 13px dark charcoal typography
    PangoFontDescription* font_desc = pango_font_description_from_string("Inter SemiBold");
    pango_font_description_set_weight(font_desc, PANGO_WEIGHT_SEMIBOLD);
    pango_font_description_set_absolute_size(font_desc, 13.0 * PANGO_SCALE);

    PangoLayout* layout = pango_cairo_create_layout(cr);
    pango_layout_set_font_description(layout, font_desc);
    pango_layout_set_width(layout, width * PANGO_SCALE);
    pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_text(layout, text.c_str(), text.size());

    int tw = 0, th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);
    double y_off = std::round(std::max(0.0, (height - th) / 2.0));

    bool dark = is_dark_mode();
    if (dark)
    {
        // Subtle dark engraved shadow + crisp neutral off-white title text (#ebebeb)
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.45);
        cairo_move_to(cr, 0, y_off - 1.0);
        pango_cairo_show_layout(cr, layout);

        cairo_set_source_rgba(cr, 0.920, 0.920, 0.920, 0.96);
        cairo_move_to(cr, 0, y_off);
        pango_cairo_show_layout(cr, layout);
    } else
    {
        // Crisp 1px white engraved text highlight underneath
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.62);
        cairo_move_to(cr, 0, y_off + 1.0);
        pango_cairo_show_layout(cr, layout);

        // Dark charcoal Snow Leopard title text (#181c24)
        cairo_set_source_rgba(cr, 0.094, 0.110, 0.141, 0.96);
        cairo_move_to(cr, 0, y_off);
        pango_cairo_show_layout(cr, layout);
    }

    pango_font_description_free(font_desc);
    g_object_unref(layout);
    cairo_destroy(cr);

    return surface;
}

cairo_surface_t* decoration_theme_t::get_button_surface(button_type_t button,
    const button_state_t& state) const
{
    const int out_w = std::max(1, (int)std::round(state.width));
    const int out_h = std::max(1, (int)std::round(state.height));
    const int ss = 4; // 4x4 supersampling (72x72 -> 18x18)
    const int hi_w = out_w * ss;
    const int hi_h = out_h * ss;

    cairo_surface_t* hi_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, hi_w, hi_h);
    auto cr = cairo_create(hi_surf);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    // Rich, darker 3D Snow Leopard Aqua jewel gradients
    double top_r = 0.561, top_g = 0.094, top_b = 0.133;
    double umid_r = 0.812, umid_g = 0.176, umid_b = 0.227;
    double lmid_r = 0.949, lmid_g = 0.286, lmid_b = 0.333;
    double bot_r = 1.000, bot_g = 0.522, bot_b = 0.553;
    double rim_r = 0.420, rim_g = 0.070, rim_b = 0.100;

    switch (button)
    {
      case BUTTON_CLOSE:
        top_r  = 0.770; top_g  = 0.215; top_b  = 0.265; // #c43744 (softer crimson top)
        umid_r = 0.895; umid_g = 0.265; umid_b = 0.315; // #e44450 (rich red)
        lmid_r = 0.965; lmid_g = 0.335; lmid_b = 0.380; // #f65561 (vibrant coral-red)
        bot_r  = 1.000; bot_g  = 0.540; bot_b  = 0.575; // #ff8a92 (bottom caustic glow)
        rim_r  = 0.550; rim_g  = 0.150; rim_b  = 0.190;
        break;
      case BUTTON_MINIMIZE:
        top_r  = 0.810; top_g  = 0.545; top_b  = 0.135; // #cf8b22 (softer golden-amber top)
        umid_r = 0.910; umid_g = 0.655; umid_b = 0.185; // #e8a72f (rich amber)
        lmid_r = 0.975; lmid_g = 0.755; lmid_b = 0.260; // #f9c042 (vibrant gold)
        bot_r  = 1.000; bot_g  = 0.885; bot_b  = 0.455; // #ffe274 (bottom caustic glow)
        rim_r  = 0.600; rim_g  = 0.400; rim_b  = 0.090;
        break;
      case BUTTON_TOGGLE_MAXIMIZE:
        top_r  = 0.165; top_g  = 0.610; top_b  = 0.235; // #2a9c3c (softer emerald top)
        umid_r = 0.200; umid_g = 0.735; umid_b = 0.285; // #33bc49 (rich emerald)
        lmid_r = 0.245; lmid_g = 0.840; lmid_b = 0.340; // #3ed657 (vibrant apple green)
        bot_r  = 0.480; bot_g  = 0.955; bot_b  = 0.555; // #7af48d (bottom caustic glow)
        rim_r  = 0.115; rim_g  = 0.455; rim_b  = 0.165;
        break;
      default:
        break;
    }

    const double cx = hi_w / 2.0;
    const double cy = hi_h / 2.0;
    const double r  = 7.25 * ss; // ~14.8px visual diameter inside 18x18 surface

    // 1. Subtle bottom socket bevel highlight in the aluminum bar
    cairo_arc(cr, cx, cy + 0.65 * ss, r + 0.15 * ss, 0, 2.0 * M_PI);
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.38);
    cairo_fill(cr);

    // 2. Rich 3D Aqua vertical body gradient (dark top -> rich middle -> glowing bottom)
    cairo_pattern_t* disc = cairo_pattern_create_linear(cx, cy - r, cx, cy + r);
    cairo_pattern_add_color_stop_rgba(disc, 0.00, top_r,  top_g,  top_b,  1.0);
    cairo_pattern_add_color_stop_rgba(disc, 0.38, umid_r, umid_g, umid_b, 1.0);
    cairo_pattern_add_color_stop_rgba(disc, 0.74, lmid_r, lmid_g, lmid_b, 1.0);
    cairo_pattern_add_color_stop_rgba(disc, 1.00, bot_r,  bot_g,  bot_b,  1.0);

    cairo_arc(cr, cx, cy, r, 0, 2.0 * M_PI);
    cairo_set_source(cr, disc);
    cairo_fill(cr);
    cairo_pattern_destroy(disc);

    // 3. Internal bottom Aqua caustic radial glow (inset so it never touches outer perimeter)
    cairo_pattern_t* glow = cairo_pattern_create_radial(
        cx, cy + r * 0.44, r * 0.04,
        cx, cy + r * 0.38, r * 0.64);
    cairo_pattern_add_color_stop_rgba(glow, 0.0, 1.0, 1.0, 1.0, 0.30);
    cairo_pattern_add_color_stop_rgba(glow, 1.0, 1.0, 1.0, 1.0, 0.0);
    cairo_arc(cr, cx, cy, r - 0.5 * ss, 0, 2.0 * M_PI);
    cairo_set_source(cr, glow);
    cairo_fill(cr);
    cairo_pattern_destroy(glow);

    // 4. Smooth 4x4 SSAA outer jewel rim
    cairo_arc(cr, cx, cy, r - 0.20 * ss, 0, 2.0 * M_PI);
    cairo_set_source_rgba(cr, rim_r, rim_g, rim_b, 0.50);
    cairo_set_line_width(cr, 0.75 * ss);
    cairo_stroke(cr);

    // 5. Symbol glyph on hover
    if (state.hover_progress > 0.05)
    {
        double alpha = std::clamp(state.hover_progress * 0.76, 0.0, 0.76);
        cairo_set_source_rgba(cr, 0.12, 0.09, 0.09, alpha);
        cairo_set_line_width(cr, 1.45 * ss);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        double d = r * 0.36;
        switch (button)
        {
          case BUTTON_CLOSE:
            cairo_move_to(cr, cx - d, cy - d);
            cairo_line_to(cr, cx + d, cy + d);
            cairo_move_to(cr, cx + d, cy - d);
            cairo_line_to(cr, cx - d, cy + d);
            cairo_stroke(cr);
            break;
          case BUTTON_MINIMIZE:
            cairo_move_to(cr, cx - d * 1.15, cy);
            cairo_line_to(cr, cx + d * 1.15, cy);
            cairo_stroke(cr);
            break;
          case BUTTON_TOGGLE_MAXIMIZE:
            cairo_move_to(cr, cx - d * 1.1, cy);
            cairo_line_to(cr, cx + d * 1.1, cy);
            cairo_move_to(cr, cx, cy - d * 1.1);
            cairo_line_to(cr, cx, cy + d * 1.1);
            cairo_stroke(cr);
            break;
          default:
            break;
        }
    }

    cairo_destroy(cr);
    cairo_surface_flush(hi_surf);

    // 6. High-precision 4x4 box-filter downsample from 72x72 -> 18x18 (16x SSAA at 1:1 display pixels)
    cairo_surface_t* out_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, out_w, out_h);
    const uint8_t* src_data = cairo_image_surface_get_data(hi_surf);
    uint8_t* dst_data       = cairo_image_surface_get_data(out_surf);
    const int src_stride    = cairo_image_surface_get_stride(hi_surf);
    const int dst_stride    = cairo_image_surface_get_stride(out_surf);

    for (int y = 0; y < out_h; ++y)
    {
        uint8_t* dst_row = dst_data + y * dst_stride;
        for (int x = 0; x < out_w; ++x)
        {
            uint32_t sum_b = 0, sum_g = 0, sum_r = 0, sum_a = 0;
            for (int sy = 0; sy < ss; ++sy)
            {
                const uint8_t* src_row = src_data + (y * ss + sy) * src_stride + (x * ss) * 4;
                for (int sx = 0; sx < ss; ++sx)
                {
                    sum_b += src_row[sx * 4 + 0];
                    sum_g += src_row[sx * 4 + 1];
                    sum_r += src_row[sx * 4 + 2];
                    sum_a += src_row[sx * 4 + 3];
                }
            }
            dst_row[x * 4 + 0] = (uint8_t)((sum_b + 8) >> 4);
            dst_row[x * 4 + 1] = (uint8_t)((sum_g + 8) >> 4);
            dst_row[x * 4 + 2] = (uint8_t)((sum_r + 8) >> 4);
            dst_row[x * 4 + 3] = (uint8_t)((sum_a + 8) >> 4);
        }
    }

    cairo_surface_mark_dirty(out_surf);
    cairo_surface_destroy(hi_surf);
    return out_surf;
}
}
}
}
