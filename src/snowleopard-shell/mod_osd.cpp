// Snow Leopard Modernized — Native C++17 macOS-style Volume OSD Flyout
// Hosted inside snowleopard-shell (0 extra processes, click-through overlay, multi-monitor aware).

#include "shell.hpp"

#include <cairo.h>
#include <gtk4-layer-shell.h>

namespace {

using namespace sl;

enum class OsdMode { Volume, Brightness };

struct OsdState {
    GtkApplication* app       = nullptr;
    GtkWindow*      win       = nullptr;
    GtkWidget*      card      = nullptr;
    GtkWidget*      iconArea  = nullptr;
    GtkWidget*      barArea   = nullptr;
    GtkLabel*       titleLbl  = nullptr;
    GtkLabel*       pctLbl    = nullptr;
    GtkCssProvider* cssProv   = nullptr;

    bool        dark     = false;
    AccentPal   pal      = buildAccentPal("#2080eb");
    std::string langCode = "pt_BR";
    OsdMode     mode     = OsdMode::Volume;
    int         pct      = 0;
    bool        muted    = false;

    double      opacity   = 0.0;
    bool        fadingOut = false;
    guint       hideTimer = 0;
    guint       animTimer = 0;
};

static OsdState* g_osd = nullptr;

static void makeClickThrough(GtkWidget* win) {
    if (!win) return;
    if (GtkNative* nat = GTK_NATIVE(win)) {
        if (GdkSurface* surf = gtk_native_get_surface(nat)) {
            cairo_region_t* empty = cairo_region_create();
            gdk_surface_set_input_region(surf, empty);
            cairo_region_destroy(empty);
        }
    }
}

static GdkMonitor* monitorUnderCursor() {
    GdkDisplay* disp = gdk_display_get_default();
    if (!disp) return nullptr;
    GListModel* mons = gdk_display_get_monitors(disp);
    if (!mons || g_list_model_get_n_items(mons) == 0) return nullptr;

    json cp = wfIpcCall("window-rules/get_cursor_position");
    json outs = wfIpcCall("window-rules/list-outputs");
    if (cp.is_object() && cp.contains("pos") && cp["pos"].is_object() && outs.is_array()) {
        double cx = cp["pos"].value("x", -1.0);
        double cy = cp["pos"].value("y", -1.0);
        for (const auto& o : outs) {
            if (!o.is_object() || !o.contains("geometry")) continue;
            const auto& g = o["geometry"];
            double ox = g.value("x", 0.0), oy = g.value("y", 0.0);
            double ow = g.value("width", 0.0), oh = g.value("height", 0.0);
            if (cx >= ox && cx < ox + ow && cy >= oy && cy < oy + oh) {
                std::string name = o.value("name", "");
                guint n = g_list_model_get_n_items(mons);
                for (guint i = 0; i < n; ++i) {
                    GdkMonitor* m = GDK_MONITOR(g_list_model_get_item(mons, i));
                    if (!m) continue;
                    const char* conn = gdk_monitor_get_connector(m);
                    bool match = (conn && name == conn);
                    if (match) return m; // caller unrefs
                    g_object_unref(m);
                }
            }
        }
    }
    return GDK_MONITOR(g_list_model_get_item(mons, 0));
}

static void applyOsdCss(OsdState* st) {
    if (!st) return;
    json cfg = loadSettingsJson();
    st->dark = cfg.value("dark_mode", false);
    st->pal = buildAccentPal(cfg.value("accent_color", "#2080eb"));
    st->langCode = getLocaleCode(cfg);

    std::string css;
    if (st->dark) {
        css = R"CSS(
window.sl-osd-win {
    background: transparent;
    font-family: "Inter", "SF Pro Text", sans-serif;
}
.sl-osd-card {
    margin: 22px 28px 34px 28px;
    padding: 13px 18px 14px 16px;
    border-radius: 18px;
    background: linear-gradient(to bottom, rgba(42, 42, 42, 0.92) 0%, rgba(26, 26, 26, 0.90) 100%);
    border: 1px solid rgba(255, 255, 255, 0.16);
    box-shadow: 0 8px 20px rgba(0, 0, 0, 0.42), inset 0 1px 0 rgba(255, 255, 255, 0.12);
}
.sl-osd-title {
    font-size: 12.5px;
    font-weight: 700;
    color: rgba(244, 244, 244, 0.94);
}
.sl-osd-pct {
    font-size: 12px;
    font-weight: 600;
    color: rgba(190, 190, 190, 0.92);
}
)CSS";
    } else {
        css = R"CSS(
window.sl-osd-win {
    background: transparent;
    font-family: "Inter", "SF Pro Text", sans-serif;
}
.sl-osd-card {
    margin: 22px 28px 34px 28px;
    padding: 13px 18px 14px 16px;
    border-radius: 18px;
    background: linear-gradient(to bottom, rgba(250, 252, 255, 0.92) 0%, rgba(235, 240, 248, 0.90) 100%);
    border: 1px solid rgba(255, 255, 255, 0.82);
    box-shadow: 0 8px 18px rgba(15, 24, 42, 0.20), 0 0 0 1px rgba(25, 38, 62, 0.10), inset 0 1px 0 rgba(255, 255, 255, 0.90);
}
.sl-osd-title {
    font-size: 12.5px;
    font-weight: 700;
    color: rgba(20, 25, 36, 0.94);
}
.sl-osd-pct {
    font-size: 12px;
    font-weight: 600;
    color: rgba(74, 86, 108, 0.92);
}
)CSS";
    }

    if (!st->cssProv) {
        st->cssProv = gtk_css_provider_new();
        if (GdkDisplay* d = gdk_display_get_default()) {
            gtk_style_context_add_provider_for_display(
                d, GTK_STYLE_PROVIDER(st->cssProv), GTK_STYLE_PROVIDER_PRIORITY_USER);
        }
    }
    gtk_css_provider_load_from_string(st->cssProv, css.c_str());
}

static void drawRRect(cairo_t* cr, double x, double y, double w, double h, double r) {
    r = std::min(r, std::min(w * 0.5, h * 0.5));
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI * 0.5, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, M_PI * 0.5);
    cairo_arc(cr, x + r, y + h - r, r, M_PI * 0.5, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, M_PI * 1.5);
    cairo_close_path(cr);
}

static void drawSpeakerIcon(GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer data) {
    auto* st = static_cast<OsdState*>(data);
    if (!st) return;

    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
    double cx = w * 0.5;
    double cy = h * 0.5;

    double fgR = st->dark ? 0.94 : 0.14;
    double fgG = st->dark ? 0.96 : 0.17;
    double fgB = st->dark ? 0.99 : 0.24;
    double fgA = st->muted ? 0.55 : 0.94;

    // Speaker cone body (shifted left slightly to make room for waves / X)
    double sx = cx - 12.0;
    cairo_set_source_rgba(cr, fgR, fgG, fgB, fgA);
    cairo_new_path(cr);
    cairo_move_to(cr, sx, cy - 4.2);
    cairo_line_to(cr, sx + 4.8, cy - 4.2);
    cairo_line_to(cr, sx + 10.6, cy - 9.2);
    cairo_line_to(cr, sx + 10.6, cy + 9.2);
    cairo_line_to(cr, sx + 4.8, cy + 4.2);
    cairo_line_to(cr, sx, cy + 4.2);
    cairo_close_path(cr);
    cairo_fill(cr);

    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    if (st->muted) {
        // Crisp red/coral mute cross
        cairo_set_source_rgba(cr, 0.94, 0.32, 0.30, 0.95);
        cairo_set_line_width(cr, 2.2);
        double x0 = sx + 14.5, x1 = sx + 22.5;
        double y0 = cy - 4.0,  y1 = cy + 4.0;
        cairo_move_to(cr, x0, y0);
        cairo_line_to(cr, x1, y1);
        cairo_move_to(cr, x1, y0);
        cairo_line_to(cr, x0, y1);
        cairo_stroke(cr);
    } else if (st->pct > 0) {
        // Sound waves: 0 waves ONLY at 0%, 1 wave (1-35%), 2 waves (36-70%), 3 waves (71-100%+)
        int waves = (st->pct >= 71) ? 3 : (st->pct >= 36 ? 2 : 1);
        double ox = sx + 11.2;
        cairo_set_line_width(cr, 2.0);
        for (int i = 1; i <= waves; ++i) {
            double rad = 3.2 + i * 3.4;
            cairo_set_source_rgba(cr, fgR, fgG, fgB, 0.90);
            cairo_new_path(cr);
            cairo_arc(cr, ox, cy, rad, -0.58, 0.58);
            cairo_stroke(cr);
        }
    }
}

static void drawSunIcon(cairo_t* cr, int w, int h, const OsdState* st) {
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
    double cx = w * 0.5;
    double cy = h * 0.5;

    double fgR = st->dark ? 0.94 : 0.14;
    double fgG = st->dark ? 0.96 : 0.17;
    double fgB = st->dark ? 0.99 : 0.24;

    double t = std::clamp(st->pct, 0, 100) / 100.0;
    double coreR = 4.6 + 0.8 * t;

    // Núcleo do sol
    cairo_set_source_rgba(cr, fgR, fgG, fgB, 0.94);
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, coreR, 0.0, 2.0 * M_PI);
    cairo_fill(cr);

    // 8 raios radiais (crescem suavemente com o nível de brilho)
    double rIn  = coreR + 2.6;
    double rOut = rIn + 2.2 + 2.4 * t;
    cairo_set_line_width(cr, 2.1);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_source_rgba(cr, fgR, fgG, fgB, 0.88);
    for (int i = 0; i < 8; ++i) {
        double ang = i * (M_PI * 0.25);
        double cs = std::cos(ang), sn = std::sin(ang);
        cairo_move_to(cr, cx + cs * rIn,  cy + sn * rIn);
        cairo_line_to(cr, cx + cs * rOut, cy + sn * rOut);
        cairo_stroke(cr);
    }
}

static void drawOsdIcon(GtkDrawingArea* area, cairo_t* cr, int w, int h, gpointer data) {
    auto* st = static_cast<OsdState*>(data);
    if (!st) return;
    if (st->mode == OsdMode::Brightness) {
        drawSunIcon(cr, w, h, st);
    } else {
        drawSpeakerIcon(area, cr, w, h, data);
    }
}

static void drawVolumeBar(GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer data) {
    auto* st = static_cast<OsdState*>(data);
    if (!st || w <= 4 || h <= 2) return;

    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    constexpr int kSegs = 16;
    double gap = 3.0;
    double segW = (static_cast<double>(w) - gap * (kSegs - 1)) / kSegs;
    double segH = std::min(static_cast<double>(h), 9.0);
    double y = (h - segH) * 0.5;
    double rad = 2.6;

    double fillSegs = st->muted ? 0.0 : (std::clamp(st->pct, 0, 100) / 100.0) * kSegs;
    double rA = st->pal.r / 255.0;
    double gA = st->pal.g / 255.0;
    double bA = st->pal.b / 255.0;

    for (int i = 0; i < kSegs; ++i) {
        double x = i * (segW + gap);
        double frac = std::clamp(fillSegs - i, 0.0, 1.0);

        // Track slot
        drawRRect(cr, x, y, segW, segH, rad);
        if (st->dark) cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.14);
        else          cairo_set_source_rgba(cr, 0.10, 0.14, 0.22, 0.13);
        cairo_fill(cr);

        if (frac > 0.01) {
            cairo_save(cr);
            drawRRect(cr, x, y, segW, segH, rad);
            cairo_clip(cr);

            cairo_pattern_t* grad = cairo_pattern_create_linear(0, y, 0, y + segH);
            double lr = std::min(1.0, rA + (1.0 - rA) * 0.28);
            double lg = std::min(1.0, gA + (1.0 - gA) * 0.28);
            double lb = std::min(1.0, bA + (1.0 - bA) * 0.28);
            cairo_pattern_add_color_stop_rgba(grad, 0.0, lr, lg, lb, 0.98);
            cairo_pattern_add_color_stop_rgba(grad, 1.0, rA, gA, bA, 0.98);
            cairo_set_source(cr, grad);
            cairo_rectangle(cr, x, y, segW * frac, segH);
            cairo_fill(cr);
            cairo_pattern_destroy(grad);
            cairo_restore(cr);
        }
    }
}

static gboolean onAnimTick(gpointer data) {
    auto* st = static_cast<OsdState*>(data);
    if (!st || !st->win) return G_SOURCE_REMOVE;

    if (st->fadingOut) {
        st->opacity -= 0.085;
        if (st->opacity <= 0.01) {
            st->opacity = 0.0;
            gtk_widget_set_opacity(GTK_WIDGET(st->win), 0.0);
            gtk_widget_set_visible(GTK_WIDGET(st->win), FALSE);
            st->animTimer = 0;
            return G_SOURCE_REMOVE;
        }
    } else {
        st->opacity += 0.18;
        if (st->opacity >= 1.0) {
            st->opacity = 1.0;
            gtk_widget_set_opacity(GTK_WIDGET(st->win), 1.0);
            st->animTimer = 0;
            return G_SOURCE_REMOVE;
        }
    }
    gtk_widget_set_opacity(GTK_WIDGET(st->win), st->opacity);
    return G_SOURCE_CONTINUE;
}

static gboolean onAutoHideTimeout(gpointer data) {
    auto* st = static_cast<OsdState*>(data);
    if (!st) return G_SOURCE_REMOVE;
    st->hideTimer = 0;
    st->fadingOut = true;
    if (!st->animTimer) {
        st->animTimer = g_timeout_add(16, onAnimTick, st);
    }
    return G_SOURCE_REMOVE;
}

static void presentOsdWindow(OsdState* st) {
    gtk_widget_queue_draw(st->iconArea);
    gtk_widget_queue_draw(st->barArea);

    if (GdkMonitor* m = monitorUnderCursor()) {
        gtk_layer_set_monitor(st->win, m);
        g_object_unref(m);
    }

    bool wasVisible = gtk_widget_get_visible(GTK_WIDGET(st->win));
    if (!wasVisible) {
        st->opacity = 0.0;
        gtk_widget_set_opacity(GTK_WIDGET(st->win), 0.0);
        gtk_window_present(st->win);
        makeClickThrough(GTK_WIDGET(st->win));
    }

    st->fadingOut = false;
    if (st->opacity < 1.0 && !st->animTimer) {
        st->animTimer = g_timeout_add(16, onAnimTick, st);
    } else if (st->opacity >= 1.0) {
        gtk_widget_set_opacity(GTK_WIDGET(st->win), 1.0);
    }

    if (st->hideTimer) g_source_remove(st->hideTimer);
    st->hideTimer = g_timeout_add(1350, onAutoHideTimeout, st);
}

static void showVolumeOnMainThread(OsdState* st, int pct, bool muted) {
    if (!st || !st->win) return;
    st->mode = OsdMode::Volume;
    st->pct = std::clamp(pct, 0, 150);
    st->muted = muted;

    bool isPt = (st->langCode.rfind("pt", 0) == 0);
    gtk_label_set_text(st->titleLbl, "Volume");
    if (st->muted) {
        gtk_label_set_text(st->pctLbl, isPt ? "Mudo" : "Muted");
    } else {
        gtk_label_set_text(st->pctLbl, (std::to_string(st->pct) + "%").c_str());
    }

    presentOsdWindow(st);
}

static void showBrightnessOnMainThread(OsdState* st, int pct) {
    if (!st || !st->win) return;
    st->mode = OsdMode::Brightness;
    st->pct = std::clamp(pct, 0, 100);
    st->muted = false;

    bool isPt = (st->langCode.rfind("pt", 0) == 0);
    gtk_label_set_text(st->titleLbl, isPt ? "Brilho" : "Brightness");
    gtk_label_set_text(st->pctLbl, (std::to_string(st->pct) + "%").c_str());

    presentOsdWindow(st);
}

} // namespace

extern "C" void sl_osd_init(GtkApplication* app) {
    if (g_osd) return;
    g_osd = new OsdState();
    g_osd->app = app;
    applyOsdCss(g_osd);

    GtkWidget* w = gtk_application_window_new(app);
    g_osd->win = GTK_WINDOW(w);
    gtk_window_set_decorated(g_osd->win, FALSE);
    gtk_window_set_resizable(g_osd->win, FALSE);
    gtk_widget_add_css_class(w, "sl-osd-win");

    gtk_layer_init_for_window(g_osd->win);
    gtk_layer_set_namespace(g_osd->win, "snowleopard-osd");
    gtk_layer_set_layer(g_osd->win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_anchor(g_osd->win, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_margin(g_osd->win, GTK_LAYER_SHELL_EDGE_BOTTOM, 86);
    gtk_layer_set_exclusive_zone(g_osd->win, -1);
    gtk_layer_set_keyboard_mode(g_osd->win, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);

    g_signal_connect(w, "map", G_CALLBACK(+[](GtkWidget* self, gpointer) {
        makeClickThrough(self);
    }), nullptr);

    GtkWidget* card = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_widget_add_css_class(card, "sl-osd-card");
    gtk_widget_set_size_request(card, 256, -1);
    g_osd->card = card;

    GtkWidget* ico = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(ico), 32);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(ico), 32);
    gtk_widget_set_valign(ico, GTK_ALIGN_CENTER);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(ico), drawOsdIcon, g_osd, nullptr);
    g_osd->iconArea = ico;
    gtk_box_append(GTK_BOX(card), ico);

    GtkWidget* right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7);
    gtk_widget_set_hexpand(right, TRUE);
    gtk_widget_set_valign(right, GTK_ALIGN_CENTER);

    GtkWidget* topRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* tLbl = gtk_label_new("Volume");
    gtk_widget_add_css_class(tLbl, "sl-osd-title");
    gtk_widget_set_halign(tLbl, GTK_ALIGN_START);
    gtk_widget_set_hexpand(tLbl, TRUE);
    g_osd->titleLbl = GTK_LABEL(tLbl);

    GtkWidget* pLbl = gtk_label_new("0%");
    gtk_widget_add_css_class(pLbl, "sl-osd-pct");
    gtk_widget_set_halign(pLbl, GTK_ALIGN_END);
    g_osd->pctLbl = GTK_LABEL(pLbl);

    gtk_box_append(GTK_BOX(topRow), tLbl);
    gtk_box_append(GTK_BOX(topRow), pLbl);
    gtk_box_append(GTK_BOX(right), topRow);

    GtkWidget* bar = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(bar), 178);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(bar), 10);
    gtk_widget_set_hexpand(bar, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(bar), drawVolumeBar, g_osd, nullptr);
    g_osd->barArea = bar;
    gtk_box_append(GTK_BOX(right), bar);

    gtk_box_append(GTK_BOX(card), right);
    gtk_window_set_child(g_osd->win, card);
}

extern "C" void sl_osd_show_volume(int pct, bool muted) {
    struct Payload { int pct; bool muted; };
    auto* p = new Payload{pct, muted};
    g_idle_add(+[](gpointer d) -> gboolean {
        auto* pl = static_cast<Payload*>(d);
        if (g_osd) showVolumeOnMainThread(g_osd, pl->pct, pl->muted);
        delete pl;
        return G_SOURCE_REMOVE;
    }, p);
}

extern "C" void sl_osd_show_brightness(int pct) {
    auto* p = new int(pct);
    g_idle_add(+[](gpointer d) -> gboolean {
        auto* val = static_cast<int*>(d);
        if (g_osd) showBrightnessOnMainThread(g_osd, *val);
        delete val;
        return G_SOURCE_REMOVE;
    }, p);
}

extern "C" void sl_osd_reload() {
    if (!g_osd) return;
    applyOsdCss(g_osd);
    if (g_osd->iconArea) gtk_widget_queue_draw(g_osd->iconArea);
    if (g_osd->barArea) gtk_widget_queue_draw(g_osd->barArea);
}

extern "C" void sl_osd_shutdown() {
    if (!g_osd) return;
    if (g_osd->hideTimer) g_source_remove(g_osd->hideTimer);
    if (g_osd->animTimer) g_source_remove(g_osd->animTimer);
    if (g_osd->cssProv) g_object_unref(g_osd->cssProv);
    delete g_osd;
    g_osd = nullptr;
}
