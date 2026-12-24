#pragma once

#include <wayfire/output.hpp>
#include <wayfire/opengl.hpp>
#include <wayfire/core.hpp>
#include <wayfire/view-transform.hpp>
#include <wayfire/toplevel-view.hpp>
#include <wayfire/render-manager.hpp>
#include <wayfire/scene-render.hpp>
#include <wayfire/scene-operations.hpp>
#include <wayfire/util/duration.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "animate.hpp"

static const char *genie_vert_source =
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

static const char *genie_frag_source =
    R"(
#version 100
@builtin_ext@
@builtin@

precision highp float;

varying highp vec2 uv;
uniform highp float progress;
uniform highp vec4 src_box;
uniform highp vec4 target_box;

void main()
{
    float p = clamp(progress, 0.0, 1.0);
    // Screen-downward normalized Y: 0.0 = top of animation bbox, 1.0 = bottom (Dock)
    float py = 1.0 - uv.y;

    float p_pinch = smoothstep(0.0, 0.52, p);
    float p_slide = smoothstep(0.18, 1.0, p);

    float cur_top = mix(src_box.y, target_box.y, p_slide);
    float cur_bot = mix(src_box.w, target_box.w, pow(p_slide, 0.68));

    if (py < cur_top || py > cur_bot)
    {
        discard;
    }

    float t_funnel = clamp((py - src_box.y) / max(0.0001, target_box.w - src_box.y), 0.0, 1.0);
    // Iconic macOS Genie smooth S-bezier curve tapering into the Dock
    float s_curve = t_funnel * t_funnel * (3.0 - 2.0 * t_funnel);
    float bend = clamp(mix(s_curve * p_pinch, 1.0, p_slide * p_slide * 0.72), 0.0, 1.0);

    float cur_left  = mix(src_box.x, target_box.x, bend);
    float cur_right = mix(src_box.z, target_box.z, bend);

    if (uv.x < cur_left || uv.x > cur_right)
    {
        discard;
    }

    float src_u = (uv.x - cur_left) / max(0.0001, cur_right - cur_left);
    float src_v = 1.0 - (py - cur_top) / max(0.0001, cur_bot - cur_top);

    if (src_u < 0.0 || src_u > 1.0 || src_v < 0.0 || src_v > 1.0)
    {
        discard;
    }

    float fade = 1.0 - smoothstep(0.86, 1.0, p);
    gl_FragColor = get_pixel(vec2(src_u, src_v)) * fade;
}
)";

namespace wf
{
namespace genie
{
static std::string genie_transformer_name = "animation-genie";
using namespace wf::scene;
using namespace wf::animation;

class genie_animation_t : public duration_t
{
  public:
    using duration_t::duration_t;
    timed_transition_t progress_val{*this};
};

class genie_hide_transformer : public wf::scene::view_2d_transformer_t
{
  public:
    using wf::scene::view_2d_transformer_t::view_2d_transformer_t;

    std::optional<wf::scene::input_node_t> find_node_at(const wf::pointf_t&) override
    {
        // Let clicks pass straight through to the desktop / windows behind while Genie plays!
        // Prevents clicking the desktop during minimize from hitting the hidden view and reopening it.
        return {};
    }

    class hide_render_instance_t : public wf::scene::transformer_render_instance_t<genie_hide_transformer>
    {
      public:
        using wf::scene::transformer_render_instance_t<genie_hide_transformer>::transformer_render_instance_t;

        void schedule_instructions(
            std::vector<render_instruction_t>&,
            const wf::render_target_t&, wf::regionf_t&) override
        {
            // View is rendered by genie_overlay_node on the global OVERLAY layer above all windows.
        }
    };

    void gen_render_instances(std::vector<render_instance_uptr>& instances,
        damage_callback push_damage, wf::output_t *shown_on) override
    {
        instances.push_back(std::make_unique<hide_render_instance_t>(this, push_damage, shown_on));
    }
};

class genie_overlay_node : public wf::scene::node_t
{
  public:
    OpenGL::program_t program;
    wf::auxilliary_buffer_t snapshot;
    wf::geometry_t src_box;
    wf::geometry_t minimize_target;
    wf::geometry_t animation_geometry;
    genie_animation_t progression;

    class rinstance_t : public wf::scene::simple_render_instance_t<genie_overlay_node>
    {
      public:
        using simple_render_instance_t::simple_render_instance_t;

        void render(const render_instruction_t& data) override
        {
            auto tex_ptr = wf::texture_t::from_aux(self->snapshot);
            if (!tex_ptr)
            {
                return;
            }

            auto progress = self->progression.progress();
            static const float vertex_data_uv[] = {
                0.0f, 0.0f,
                1.0f, 0.0f,
                1.0f, 1.0f,
                0.0f, 1.0f,
            };

            const double x0 = self->animation_geometry.x;
            const double y0 = self->animation_geometry.y;
            const float gx  = (float)self->animation_geometry.x;
            const float gy  = (float)self->animation_geometry.y;
            const float gw  = (float)std::max(1.0, self->animation_geometry.width);
            const float gh  = (float)std::max(1.0, self->animation_geometry.height);

            const float vertex_data_pos[] = {
                gx, gy + gh,
                gx + gw, gy + gh,
                gx + gw, gy,
                gx, gy,
            };

            const glm::vec4 src_box_pos{
                float(self->src_box.x - x0) / gw,
                float(self->src_box.y - y0) / gh,
                float(self->src_box.x + self->src_box.width - x0) / gw,
                float(self->src_box.y + self->src_box.height - y0) / gh
            };

            const glm::vec4 target_box_pos{
                float(self->minimize_target.x - x0) / gw,
                float(self->minimize_target.y - y0) / gh,
                float(self->minimize_target.x + self->minimize_target.width - x0) / gw,
                float(self->minimize_target.y + self->minimize_target.height - y0) / gh
            };

            auto src_tex = wf::gles_texture_t{tex_ptr};
            data.pass->custom_gles_subpass(data.target, [&]
            {
                GL_CALL(glEnable(GL_BLEND));
                GL_CALL(glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA));
                self->program.use(src_tex.type);
                self->program.uniformMatrix4f("matrix",
                    wf::gles::render_target_orthographic_projection(data.target));
                self->program.attrib_pointer("position", 2, 0, vertex_data_pos);
                self->program.attrib_pointer("uv_in", 2, 0, vertex_data_uv);
                self->program.uniform1f("progress", progress);
                self->program.uniform4f("src_box", src_box_pos);
                self->program.uniform4f("target_box", target_box_pos);
                self->program.set_active_texture(src_tex);
                gles::for_each_scissor_rect(data.target, data.damage, [&]
                {
                    GL_CALL(glDrawArrays(GL_TRIANGLE_FAN, 0, 4));
                });
            });
        }
    };

    genie_overlay_node(wayfire_view view, wf::animation_description_t duration,
        wf::geometry_t target_global, wf::geometry_t src_global) : node_t(false)
    {
        this->progression     = genie_animation_t{wf::create_option<>(duration)};
        this->src_box         = src_global;
        this->minimize_target = target_global;

        view->take_snapshot(this->snapshot);

        double x0 = std::min(src_global.x, target_global.x);
        double y0 = std::min(src_global.y, target_global.y);
        double x1 = std::max(src_global.x + src_global.width, target_global.x + target_global.width);
        double y1 = std::max(src_global.y + src_global.height, target_global.y + target_global.height);
        this->animation_geometry = {
            x0, y0,
            std::max(1.0, x1 - x0), std::max(1.0, y1 - y0)
        };

        wf::gles::run_in_context_if_gles([&]
        {
            program.compile(genie_vert_source, genie_frag_source);
        });
    }

    wf::geometry_t get_bounding_box() override
    {
        return this->animation_geometry;
    }

    void gen_render_instances(std::vector<render_instance_uptr>& instances,
        damage_callback push_damage, wf::output_t *shown_on) override
    {
        instances.push_back(std::make_unique<rinstance_t>(this, push_damage, shown_on));
    }

    std::string stringify() const override
    {
        return "genie-overlay-node " + this->stringify_flags();
    }

    void init_animation(bool minimizing)
    {
        if (!minimizing)
        {
            this->progression.reverse();
        }
        this->progression.start();
    }

    virtual ~genie_overlay_node()
    {
        this->snapshot.free();
        wf::gles::run_in_context_if_gles([&]
        {
            program.free_resources();
        });
    }
};

class genie_animation : public animate::animation_base_t
{
    wayfire_view view;
    std::shared_ptr<genie_overlay_node> overlay_node;

  public:
    void init(wayfire_view view, wf::animation_description_t dur, animate::animation_type type) override
    {
        this->view = view;
        cleanup();
        if (!view || !view->get_output())
        {
            return;
        }

        auto bbox = view->get_surface_root_node()->get_bounding_box();
        if (bbox.width <= 0 || bbox.height <= 0)
        {
            bbox = view->get_transformed_node()->get_children_bounding_box();
        }
        if (bbox.width <= 0 || bbox.height <= 0)
        {
            return;
        }

        auto toplevel = wf::toplevel_cast(view);
        wf::dassert(toplevel != nullptr, "We cannot minimize non-toplevel views!");
        auto hint = wf::from_integer_box(toplevel->get_minimize_hint());
        if (auto tgt = view->get_property<std::string>("minimize-target"))
        {
            int tx = 0, ty = 0, tw = 0, th = 0;
            if (sscanf(tgt->c_str(), "%d,%d,%d,%d", &tx, &ty, &tw, &th) == 4 && tw > 0 && th > 0)
            {
                hint = {(double)tx, (double)ty, (double)tw, (double)th};
            }
        }

        auto out_geom = view->get_output()->get_layout_geometry();
        if ((hint.width <= 0) || (hint.height <= 0))
        {
            auto og = view->get_output()->get_relative_geometry();
            hint.x      = int(og.width * 0.60) - 34;
            hint.y      = og.height - 46;
            hint.width  = 68;
            hint.height = 46;
        }

        wf::geometry_t src_global{
            bbox.x + out_geom.x,
            bbox.y + out_geom.y,
            bbox.width,
            bbox.height
        };
        wf::geometry_t target_global{
            hint.x + out_geom.x,
            hint.y + out_geom.y,
            hint.width,
            hint.height
        };

        // Snapshot view first while visible, then hide real view and animate on global OVERLAY layer
        overlay_node = std::make_shared<genie_overlay_node>(view, dur, target_global, src_global);
        auto hide_tr = std::make_shared<genie_hide_transformer>(view);
        view->get_transformed_node()->add_transformer(hide_tr, wf::TRANSFORMER_HIGHLEVEL + 1, genie_transformer_name);

        auto& root = wf::get_core().scene();
        wf::scene::add_front(root->layers[(int)wf::scene::layer::OVERLAY], overlay_node);
        overlay_node->init_animation(type & WF_ANIMATE_HIDING_ANIMATION);
        wf::scene::damage_node(overlay_node, overlay_node->get_bounding_box());
    }

    void cleanup()
    {
        if (overlay_node)
        {
            wf::scene::damage_node(overlay_node, overlay_node->get_bounding_box());
            wf::scene::remove_child(overlay_node);
            overlay_node.reset();
        }
        if (this->view)
        {
            this->view->get_transformed_node()->rem_transformer(genie_transformer_name);
            this->view->damage();
        }
    }

    ~genie_animation()
    {
        cleanup();
    }

    bool step() override
    {
        if (overlay_node)
        {
            wf::scene::damage_node(overlay_node, overlay_node->get_bounding_box());
            return overlay_node->progression.running();
        }
        return false;
    }

    void reverse() override
    {
        if (overlay_node)
        {
            overlay_node->progression.reverse();
            wf::scene::damage_node(overlay_node, overlay_node->get_bounding_box());
        }
    }
};
}
}
