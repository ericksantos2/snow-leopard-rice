#include "wayfire/geometry.hpp"
#include "wayfire/scene-input.hpp"
#include "wayfire/scene-operations.hpp"
#include "wayfire/scene-render.hpp"
#include "wayfire/scene.hpp"
#include "wayfire/signal-provider.hpp"
#include "wayfire/toplevel.hpp"
#include <memory>
#define GLM_FORCE_RADIANS
#include <glm/gtc/matrix_transform.hpp>

#include <linux/input-event-codes.h>

#include <wayfire/nonstd/wlroots.hpp>
#include <wayfire/output.hpp>
#include <wayfire/opengl.hpp>
#include <wayfire/core.hpp>
#include <wayfire/view-transform.hpp>
#include <wayfire/signal-definitions.hpp>
#include <wayfire/toplevel-view.hpp>
#include "deco-subsurface.hpp"
#include "deco-layout.hpp"
#include "deco-theme.hpp"
#include <wayfire/window-manager.hpp>

#include <wayfire/plugins/common/cairo-util.hpp>

#include <cairo.h>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

static void get_ontop_border_style(float& out_width, float& out_r, float& out_g, float& out_b)
{
    static float s_w = 2.0f, s_r = 0.125f, s_g = 0.502f, s_b = 0.922f;
    static time_t s_mtime = 0;
    static auto s_last_check = std::chrono::steady_clock::now() - std::chrono::seconds(5);
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - s_last_check).count() >= 450)
    {
        s_last_check = now;
        const char* home = std::getenv("HOME");
        if (home && *home)
        {
            std::string path = std::string(home) + "/.config/snowleopard/settings.json";
            struct stat st{};
            if (stat(path.c_str(), &st) == 0 && st.st_mtime != s_mtime)
            {
                s_mtime = st.st_mtime;
                std::ifstream in(path);
                if (in)
                {
                    std::ostringstream ss;
                    ss << in.rdbuf();
                    std::string txt = ss.str();
                    auto parse_num = [&](const char* key, float def) -> float {
                        size_t p = txt.find(key);
                        if (p == std::string::npos) return def;
                        p = txt.find(':', p);
                        if (p == std::string::npos) return def;
                        try { return std::stof(txt.substr(p + 1)); } catch (...) { return def; }
                    };
                    s_w = std::clamp(parse_num("\"always_on_top_border_size\"", 2.0f), 0.0f, 12.0f);
                    size_t hp = txt.find("\"accent_color\"");
                    if (hp != std::string::npos)
                    {
                        size_t q = txt.find('#', hp);
                        if (q != std::string::npos && q + 7 <= txt.size())
                        {
                            try {
                                int rv = std::stoi(txt.substr(q + 1, 2), nullptr, 16);
                                int gv = std::stoi(txt.substr(q + 3, 2), nullptr, 16);
                                int bv = std::stoi(txt.substr(q + 5, 2), nullptr, 16);
                                s_r = rv / 255.0f;
                                s_g = gv / 255.0f;
                                s_b = bv / 255.0f;
                            } catch (...) {}
                        }
                    }
                }
            }
        }
    }
    out_width = s_w;
    out_r = s_r;
    out_g = s_g;
    out_b = s_b;
}

static const char *sl_rounded_vert_source =
    R"(
#version 100

attribute highp vec2 position;
attribute highp vec2 uv_in;

uniform mat4 matrix;

varying highp vec2 uv;

void main() {
    uv = uv_in;
    gl_Position = matrix * vec4(position, 0.0, 1.0);
}
)";

static const char *sl_rounded_frag_source =
    R"(
#version 100
@builtin_ext@
@builtin@

precision highp float;

varying highp vec2 uv;
uniform highp vec2 size;
uniform highp vec4 win_rect;
uniform highp float radius;
uniform highp float active_border;
uniform highp float border_top;
uniform highp float draw_border;
uniform highp float ontop_width;
uniform highp vec3 ontop_color;

void main()
{
    highp vec4 col = get_pixel(uv);
    if (radius <= 0.5)
    {
        gl_FragColor = col;
        return;
    }

    highp vec2 p = vec2(uv.x * size.x, (1.0 - uv.y) * size.y);
    highp vec2 local_p = p - win_rect.xy;
    highp vec2 win_sz = win_rect.zw;

    // Single unified SDF rounded-rectangle clip across the ENTIRE surface
    // (including any client-side shadow margin outside win_rect so zero grey/blue
    // square corner triangles can ever bleed outside the rounded curve!).
    highp float r = min(radius, min(win_sz.x, win_sz.y) * 0.5);
    highp vec2 half_sz = win_sz * 0.5;
    highp vec2 q = abs(local_p - half_sz) - (half_sz - vec2(r));
    highp float dist = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;

    // Smooth subpixel anti-aliased outer mask (Wayfire expects premultiplied RGBA!)
    highp float outer_alpha = 1.0 - smoothstep(-0.75, 0.55, dist);
    if (outer_alpha <= 0.001)
    {
        gl_FragColor = vec4(0.0);
        return;
    }

    if (draw_border > 0.5 && local_p.y >= border_top)
    {
        highp float border_band = smoothstep(-1.45, -0.45, dist);
        highp vec4 bcol = (active_border > 0.5)
            ? vec4(0.42, 0.43, 0.47, 0.85)
            : vec4(0.55, 0.56, 0.60, 0.65);
        bcol.rgb *= bcol.a;
        col = mix(col, bcol, border_band);
    }

    // Subtle crisp hairline rim on CSD windows so dark windows pop cleanly over dark walls
    if (draw_border <= 0.5 && ontop_width <= 0.1)
    {
        highp float rim = smoothstep(-1.35, -0.35, dist) * (1.0 - smoothstep(0.0, 0.55, dist));
        highp vec4 rcol = (active_border > 0.5)
            ? vec4(1.0, 1.0, 1.0, 0.14)
            : vec4(1.0, 1.0, 1.0, 0.07);
        rcol.rgb *= rcol.a;
        col = mix(col, col * (1.0 - rcol.a) + rcol, rim);
    }

    // Highlight border for windows pinned always-on-top (Super+Shift+T / PiP)
    if (ontop_width > 0.1)
    {
        highp float ontop_band = smoothstep(-(ontop_width + 0.65), -(ontop_width - 0.35), dist);
        highp vec4 ocol = vec4(ontop_color, 0.96);
        ocol.rgb *= ocol.a;
        col = mix(col, ocol, ontop_band);
    }

    gl_FragColor = col * outer_alpha;
}
)";

namespace wf
{
inline namespace sl_v4
{
class rounded_corners_transformer_t : public wf::scene::view_2d_transformer_t
{
  public:
    std::weak_ptr<wf::toplevel_view_interface_t> tview;
    OpenGL::program_t program;
    bool is_csd = false;

    class render_instance_t : public wf::scene::transformer_render_instance_t<rounded_corners_transformer_t>
    {
      public:
        using transformer_render_instance_t::transformer_render_instance_t;

        void schedule_instructions(
            std::vector<wf::scene::render_instruction_t>& instructions,
            const wf::render_target_t& target, wf::regionf_t& damage) override
        {
            auto our_damage = damage & self->get_bounding_box();
            if (!our_damage.empty())
            {
                instructions.push_back(wf::scene::render_instruction_t{
                    .instance = this,
                    .target   = target,
                    .damage   = std::move(our_damage),
                });
            }
        }

        void render(const wf::scene::render_instruction_t& data) override
        {
            auto src_box = self->get_children_bounding_box();
            if (src_box.width <= 2 || src_box.height <= 2)
            {
                return;
            }

            auto tex = this->get_texture(data.target.scale);
            if (!tex)
            {
                return;
            }

            const float x = std::round((float)src_box.x);
            const float y = std::round((float)src_box.y);
            const float w = std::round((float)src_box.width);
            const float h = std::round((float)src_box.height);

            const float vertex_data_pos[] = {
                x,     y + h,
                x + w, y + h,
                x + w, y,
                x,     y,
            };

            static const float vertex_data_uv[] = {
                0.0f, 0.0f,
                1.0f, 0.0f,
                1.0f, 1.0f,
                0.0f, 1.0f,
            };

            wf::geometry_t win_box = src_box;
            bool fullscreen = false;
            bool maximized  = false;
            bool active     = true;
            bool always_top = false;
            if (auto v = self->tview.lock())
            {
                auto& cur = v->toplevel()->current();
                fullscreen = cur.fullscreen;
                maximized  = (cur.tiled_edges == wf::TILED_EDGES_ALL) ||
                             (v->pending_tiled_edges() == wf::TILED_EDGES_ALL);
                active = v->activated;
                always_top = v->has_data("wm-actions-above");
                auto geo = v->get_geometry();
                if (geo.width > 2 && geo.height > 2)
                {
                    win_box = geo;
                }
            }

            float ot_w = 0.0f, ot_r = 0.125f, ot_g = 0.502f, ot_b = 0.922f;
            if (always_top)
            {
                get_ontop_border_style(ot_w, ot_r, ot_g, ot_b);
            }

            // Keep corners razor-sharp only when fullscreen or maximized!
            // All floating windows (SSD + CSD: Antigravity, Helium, Discord, Kitty, Thunar)
            // receive the unified SDF rounded-corner clip with zero shadow-triangle artifacts.
            if (fullscreen || maximized)
            {
                wf::geometry_t dst_box{x, y, w, h};
                data.pass->add_texture(tex, data.target, dst_box, data.damage);
                return;
            }

            const float rad = 11.0f;
            const glm::vec4 win_rect(
                std::round((float)(win_box.x - src_box.x)),
                std::round((float)(win_box.y - src_box.y)),
                std::round((float)win_box.width),
                std::round((float)win_box.height));

            auto src_tex = wf::gles_texture_t{tex};
            data.pass->custom_gles_subpass(data.target, [&]
            {
                GL_CALL(glEnable(GL_BLEND));
                GL_CALL(glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA));
                self->program.use(src_tex.type);
                self->program.uniformMatrix4f("matrix",
                    wf::gles::render_target_orthographic_projection(data.target));
                self->program.attrib_pointer("position", 2, 0, vertex_data_pos);
                self->program.attrib_pointer("uv_in", 2, 0, vertex_data_uv);
                self->program.uniform2f("size", w, h);
                self->program.uniform4f("win_rect", win_rect);
                self->program.uniform1f("radius", rad);
                self->program.uniform1f("active_border", active ? 1.0f : 0.0f);
                self->program.uniform1f("border_top", self->is_csd ? 0.0f : 28.0f);
                self->program.uniform1f("draw_border", self->is_csd ? 0.0f : 1.0f);
                self->program.uniform1f("ontop_width", ot_w);
                self->program.uniform3f("ontop_color", ot_r, ot_g, ot_b);
                self->program.set_active_texture(src_tex);
                wf::gles::for_each_scissor_rect(data.target, data.damage, [&]
                {
                    GL_CALL(glDrawArrays(GL_TRIANGLE_FAN, 0, 4));
                });
                self->program.deactivate();
            });
        }
    };

    rounded_corners_transformer_t(wayfire_toplevel_view view, bool csd = false)
        : wf::scene::view_2d_transformer_t(view), is_csd(csd)
    {
        this->tview = view->weak_from_this();
        wf::gles::run_in_context([&]
        {
            program.compile(sl_rounded_vert_source, sl_rounded_frag_source);
        });
    }

    ~rounded_corners_transformer_t() override
    {
        wf::gles::run_in_context_if_gles([&]
        {
            program.free_resources();
        });
    }

    void gen_render_instances(std::vector<wf::scene::render_instance_uptr>& instances,
        wf::scene::damage_callback push_damage, wf::output_t *shown_on) override
    {
        auto uptr = std::make_unique<render_instance_t>(this, push_damage, shown_on);
        if (uptr->has_instances())
        {
            instances.push_back(std::move(uptr));
        }
    }
};

class simple_decoration_node_t : public wf::scene::node_t, public wf::pointer_interaction_t,
    public wf::touch_interaction_t
{
    std::weak_ptr<wf::toplevel_view_interface_t> _view;
    wf::signal::connection_t<wf::view_title_changed_signal> title_set =
        [=] (wf::view_title_changed_signal *ev)
    {
        if (auto view = _view.lock())
        {
            view->damage();
        }
    };

    void update_title(int width, int height, double scale)
    {
        if (auto view = _view.lock())
        {
            wf::dimensions_t target_size = {
                static_cast<int32_t>(width * scale),
                static_cast<int32_t>(height * scale)
            };

            bool dark = theme.is_dark_mode();
            if ((title_texture.tex.get_size() != target_size) ||
                (title_texture.current_text != view->get_title()) ||
                (title_texture.is_dark != dark))
            {
                auto surface = theme.render_text(view->get_title(), target_size.width, target_size.height);
                title_texture.tex = wf::owned_texture_t{surface};
                cairo_surface_destroy(surface);
                title_texture.current_text = view->get_title();
                title_texture.is_dark = dark;
            }
        }
    }

    struct
    {
        wf::owned_texture_t tex;
        std::string current_text = "";
        bool is_dark = false;
    } title_texture;

  public:
    wf::decor::decoration_theme_t theme;
    wf::decor::decoration_layout_t layout;
    wf::regionf_t cached_region;

    wf::dimensions_t size;

    int current_thickness;
    int current_titlebar;

    simple_decoration_node_t(wayfire_toplevel_view view) :
        node_t(false),
        theme{},
        layout{theme, [=] (wf::geometry_t box)
        {
            wf::scene::damage_node(shared_from_this(), box + get_offset());
        }}
    {
        this->_view = view->weak_from_this();
        view->connect(&title_set);
        if (view->parent)
        {
            theme.set_buttons(wf::decor::button_type_t(wf::decor::BUTTON_TOGGLE_MAXIMIZE |
                wf::decor::BUTTON_CLOSE));
        } else
        {
            theme.set_buttons(wf::decor::button_type_t(wf::decor::BUTTON_MINIMIZE |
                wf::decor::BUTTON_TOGGLE_MAXIMIZE | wf::decor::BUTTON_CLOSE));
        }

        // make sure to hide frame if the view is fullscreen
        update_decoration_size();
    }

    wf::pointf_t get_offset()
    {
        return {(double)-current_thickness, (double)-current_titlebar};
    }

    void render(const wf::scene::render_instruction_t& data)
    {
        auto origin = get_offset();
        /* Clear background */
        wf::geometry_t geometry{origin.x, origin.y,
            (double)size.width, (double)size.height};

        bool activated = false;
        if (auto view = _view.lock())
        {
            activated = view->activated;
        }

        theme.render_background(data, geometry, activated);

        /* Draw title & buttons */
        auto renderables = layout.get_renderable_areas();
        for (auto item : renderables)
        {
            if (item->get_type() == wf::decor::DECORATION_AREA_TITLE)
            {
                wf::geometry_t title_geometry = item->get_geometry() + origin;
                update_title(title_geometry.width, title_geometry.height, data.target.scale);
                if (title_texture.tex.get_texture() != NULL)
                {
                    data.pass->add_texture(title_texture.tex.get_texture(), data.target,
                        title_geometry, data.damage);
                }
            } else // button
            {
                item->as_button().render(data, item->get_geometry() + origin);
            }
        }
    }

    std::optional<wf::scene::input_node_t> find_node_at(const wf::pointf_t& at) override
    {
        if (auto view = _view.lock())
        {
            wf::pointf_t local = at - get_offset();
            if (cached_region.contains_pointf(local) && view->is_mapped())
            {
                return wf::scene::input_node_t{
                    .node = this,
                    .local_coords = local,
                };
            }
        }

        return {};
    }

    pointer_interaction_t& pointer_interaction() override
    {
        return *this;
    }

    touch_interaction_t& touch_interaction() override
    {
        return *this;
    }

    class decoration_render_instance_t : public wf::scene::render_instance_t
    {
        std::shared_ptr<simple_decoration_node_t> self;
        wf::scene::damage_callback push_damage;

        wf::signal::connection_t<wf::scene::node_damage_signal> on_surface_damage =
            [=] (wf::scene::node_damage_signal *data)
        {
            push_damage(data->region);
        };

      public:
        decoration_render_instance_t(simple_decoration_node_t *self, wf::scene::damage_callback push_damage)
        {
            this->self = std::dynamic_pointer_cast<simple_decoration_node_t>(self->shared_from_this());
            this->push_damage = push_damage;
            self->connect(&on_surface_damage);
        }

        void schedule_instructions(std::vector<wf::scene::render_instruction_t>& instructions,
            const wf::render_target_t& target, wf::regionf_t& damage) override
        {
            auto our_region = self->get_bounding_box();
            wf::regionf_t our_damage = damage & our_region;
            if (!our_damage.empty())
            {
                instructions.push_back(wf::scene::render_instruction_t{
                    .instance = this,
                    .target   = target,
                    .damage   = std::move(our_damage),
                });
            }
        }

        void render(const wf::scene::render_instruction_t& data) override
        {
            self->render(data);
        }
    };

    void gen_render_instances(std::vector<wf::scene::render_instance_uptr>& instances,
        wf::scene::damage_callback push_damage, wf::output_t *output = nullptr) override
    {
        instances.push_back(std::make_unique<decoration_render_instance_t>(this, push_damage));
    }

    wf::geometry_t get_bounding_box() override
    {
        return wf::construct_box(get_offset(), size);
    }

    /* wf::compositor_surface_t implementation */
    void handle_pointer_enter(wf::pointf_t point) override
    {
        point -= get_offset();
        layout.handle_motion(point.x, point.y);
    }

    void handle_pointer_leave() override
    {
        layout.handle_focus_lost();
    }

    void handle_pointer_motion(wf::pointf_t to, uint32_t) override
    {
        to -= get_offset();
        handle_action(layout.handle_motion(to.x, to.y));
    }

    void handle_pointer_button(const wlr_pointer_button_event& ev) override
    {
        handle_action(layout.handle_press_event(ev.state == WL_POINTER_BUTTON_STATE_PRESSED, ev.button));
    }

    void toogle_maximize_all_edges(std::shared_ptr<wf::toplevel_view_interface_t> view,
        uint32_t edges_to_switch)
    {
        uint32_t current_edges = view->pending_tiled_edges();
        if ((current_edges & edges_to_switch) == edges_to_switch)
        {
            return wf::get_core().default_wm->tile_request(view, 0);
        } else
        {
            return wf::get_core().default_wm->tile_request(view, edges_to_switch);
        }
    }

    void toogle_maximize_edges(std::shared_ptr<wf::toplevel_view_interface_t> view, uint32_t edges_to_switch)
    {
        uint32_t current_edges = view->pending_tiled_edges();
        if (current_edges & edges_to_switch)
        {
            return wf::get_core().default_wm->tile_request(view, current_edges & ~edges_to_switch);
        } else
        {
            return wf::get_core().default_wm->tile_request(view, current_edges | edges_to_switch);
        }
    }

    void handle_action(wf::decor::decoration_layout_t::action_response_t action)
    {
        if (auto view = _view.lock())
        {
            switch (action.action)
            {
              case wf::decor::DECORATION_ACTION_MOVE:
                return wf::get_core().default_wm->move_request(view);

              case wf::decor::DECORATION_ACTION_RESIZE:
                return wf::get_core().default_wm->resize_request(view, action.edges);

              case wf::decor::DECORATION_ACTION_CLOSE:
                return view->close();

              case wf::decor::DECORATION_ACTION_TOGGLE_MAXIMIZE:
                return toogle_maximize_all_edges(view, wf::TILED_EDGES_ALL);

              case wf::decor::DECORATION_ACTION_TOGGLE_MAXIMIZE_VERTICAL:
                return toogle_maximize_edges(view, WLR_EDGE_TOP | WLR_EDGE_BOTTOM);

              case wf::decor::DECORATION_ACTION_TOGGLE_MAXIMIZE_HORIZONTAL:
                return toogle_maximize_edges(view, WLR_EDGE_LEFT | WLR_EDGE_RIGHT);

              case wf::decor::DECORATION_ACTION_MINIMIZE:
                return wf::get_core().default_wm->minimize_request(view, true);
                break;

              default:
                break;
            }
        }
    }

    void handle_touch_down(uint32_t time_ms, int finger_id, wf::pointf_t position) override
    {
        handle_touch_motion(time_ms, finger_id, position);
        handle_action(layout.handle_press_event());
    }

    void handle_touch_up(uint32_t time_ms, int finger_id, wf::pointf_t lift_off_position) override
    {
        handle_action(layout.handle_press_event(false));
        layout.handle_focus_lost();
    }

    void handle_touch_motion(uint32_t time_ms, int finger_id, wf::pointf_t position) override
    {
        position -= get_offset();
        handle_action(layout.handle_motion(position.x, position.y));
    }

    void resize(wf::dimensions_t dims)
    {
        if (auto view = _view.lock())
        {
            view->damage();
            size = dims;
            layout.resize(size.width, size.height);
            if (!view->toplevel()->current().fullscreen)
            {
                this->cached_region = layout.calculate_region();
            }

            view->damage();
        }
    }

    void update_decoration_size()
    {
        bool fullscreen = _view.lock()->toplevel()->current().fullscreen;
        if (fullscreen)
        {
            current_thickness = 0;
            current_titlebar  = 0;
            this->cached_region.clear();
        } else
        {
            current_thickness = theme.get_border_size();
            current_titlebar  =
                theme.get_title_height() + theme.get_border_size();
            this->cached_region = layout.calculate_region();
        }
    }
};

wf::simple_decorator_t::simple_decorator_t(wayfire_toplevel_view view)
{
    this->view = view;
    deco = std::make_shared<simple_decoration_node_t>(view);
    deco->resize(wf::dimensions(view->get_pending_geometry()));
    wf::scene::add_back(view->get_surface_root_node(), deco);

    if (wf::get_core().is_gles2() && view->get_transformed_node())
    {
        detach_csd_rounded_corners(view);
        if (auto existing = view->get_transformed_node()->get_transformer("snowleopard-rounded-corners"))
        {
            if (existing->parent())
            {
                view->get_transformed_node()->rem_transformer(existing);
            }
        }
        rounder = std::make_shared<rounded_corners_transformer_t>(view, false);
        view->get_transformed_node()->add_transformer(
            rounder, wf::TRANSFORMER_2D, "snowleopard-rounded-corners");
    }

    view->connect(&on_view_activated);
    view->connect(&on_view_geometry_changed);
    view->connect(&on_view_fullscreen);

    on_view_activated = [this] (auto)
    {
        wf::scene::damage_node(deco, deco->get_bounding_box());
    };

    on_view_geometry_changed = [this] (auto)
    {
        deco->resize(wf::dimensions(this->view->get_geometry()));
    };

    on_view_fullscreen = [this] (auto)
    {
        deco->update_decoration_size();
        if (!this->view->toplevel()->current().fullscreen)
        {
            deco->resize(wf::dimensions(this->view->get_geometry()));
        }
    };
}

wf::simple_decorator_t::~simple_decorator_t()
{
    if (rounder && rounder->parent() && view && view->get_transformed_node())
    {
        view->get_transformed_node()->rem_transformer(rounder);
    }
    if (deco && deco->parent())
    {
        wf::scene::remove_child(deco);
    }
}

wf::decoration_margins_t wf::simple_decorator_t::get_margins(const wf::toplevel_state_t& state)
{
    if (state.fullscreen)
    {
        return {0, 0, 0, 0};
    }

    const int thickness = deco->theme.get_border_size();
    const int titlebar  = deco->theme.get_title_height() + deco->theme.get_border_size();
    return wf::decoration_margins_t{
        .left   = (double)thickness,
        .right  = (double)thickness,
        .bottom = (double)thickness,
        .top    = (double)titlebar,
    };
}

void attach_csd_rounded_corners(wayfire_toplevel_view view)
{
    if (!view || !wf::get_core().is_gles2() || !view->get_transformed_node())
    {
        return;
    }
    if (view->get_transformed_node()->get_transformer("snowleopard-csd-rounded-corners"))
    {
        return;
    }
    auto rounder = std::make_shared<rounded_corners_transformer_t>(view, true);
    view->get_transformed_node()->add_transformer(
        rounder, wf::TRANSFORMER_2D, "snowleopard-csd-rounded-corners");
}

void detach_csd_rounded_corners(wayfire_toplevel_view view)
{
    if (view && view->get_transformed_node())
    {
        auto tr = view->get_transformed_node()->get_transformer("snowleopard-csd-rounded-corners");
        if (tr && tr->parent())
        {
            view->get_transformed_node()->rem_transformer(tr);
        }
    }
}
}
}
