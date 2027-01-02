// Snow Leopard Modernized — Native C++17 High Sierra Curved Downloads Fan (GTK4 + LayerShell + Cairo 2x SSAA)
// Resident daemon with < 0.3ms raw POSIX DGRAM --toggle response!

#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {
namespace fs = std::filesystem;

static std::string getRuntimeDir() {
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    if (rt && *rt) return rt;
    return "/run/user/" + std::to_string(getuid());
}

static std::string getSockPath() {
    return getRuntimeDir() + "/snowleopard-downloads-fan.sock";
}

// Fast-path client: executes in < 0.3ms BEFORE GTK/GLib is ever touched!
static bool sendDgramToDaemon(const std::string& msg) {
    std::string sp = getSockPath();
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0) return false;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
    ssize_t sent = sendto(fd, msg.data(), msg.size(), MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    close(fd);
    return sent == static_cast<ssize_t>(msg.size());
}

struct FanSettings {
    bool        darkMode  = false;
    std::string accentHex = "#2080eb";
    std::string iconTheme = "WhiteSur";
    bool        isPt      = true;
    double      accR = 0.125, accG = 0.502, accB = 0.922;
};

static std::string extractJsonStr(const std::string& txt, const std::string& key, const std::string& defVal) {
    auto pos = txt.find("\"" + key + "\"");
    if (pos == std::string::npos) return defVal;
    auto colon = txt.find(':', pos);
    if (colon == std::string::npos) return defVal;
    auto q1 = txt.find('"', colon + 1);
    if (q1 == std::string::npos) return defVal;
    auto q2 = txt.find('"', q1 + 1);
    if (q2 == std::string::npos) return defVal;
    return txt.substr(q1 + 1, q2 - q1 - 1);
}

static bool extractJsonBool(const std::string& txt, const std::string& key, bool defVal) {
    auto pos = txt.find("\"" + key + "\"");
    if (pos == std::string::npos) return defVal;
    auto colon = txt.find(':', pos);
    if (colon == std::string::npos) return defVal;
    auto tpos = txt.find("true", colon);
    auto fpos = txt.find("false", colon);
    if (tpos == std::string::npos && fpos == std::string::npos) return defVal;
    return tpos != std::string::npos && (fpos == std::string::npos || tpos < fpos);
}

static FanSettings loadSettings() {
    FanSettings s;
    const char* home = std::getenv("HOME");
    if (!home) return s;
    std::ifstream in(std::string(home) + "/.config/snowleopard/settings.json");
    if (!in) return s;
    std::string txt((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    s.darkMode  = extractJsonBool(txt, "dark_mode", false);
    s.accentHex = extractJsonStr(txt, "accent_color", "#2080eb");
    s.iconTheme = extractJsonStr(txt, "icon_theme", "WhiteSur");
    std::string lang = extractJsonStr(txt, "language", "auto");
    if (lang == "en_US") s.isPt = false;
    else if (lang == "pt_BR") s.isPt = true;
    else {
        const char* el = std::getenv("LANG");
        s.isPt = el && std::string(el).rfind("pt", 0) == 0;
    }
    int r = 32, g = 128, b = 235;
    if (s.accentHex.size() == 7 && s.accentHex[0] == '#') {
        sscanf(s.accentHex.c_str() + 1, "%02x%02x%02x", &r, &g, &b);
    }
    s.accR = r / 255.0;
    s.accG = g / 255.0;
    s.accB = b / 255.0;
    return s;
}

static void spawnDetached(const std::string& cmd) {
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            execl("/bin/sh", "sh", "-c", cmd.c_str(), nullptr);
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        waitpid(pid, nullptr, 0);
    }
}

struct FanItem {
    std::string      name;
    std::string      fullPath;
    bool             isDir = false;
    cairo_surface_t* previewSurf = nullptr; // 2x SSAA card image (128x128)
    double           cx = 0, cy = 0, angle = 0;
    double           hitX0 = 0, hitY0 = 0, hitX1 = 0, hitY1 = 0;
};

struct FanState {
    GtkWindow*      window   = nullptr;
    GtkDrawingArea* canvas   = nullptr;
    GtkIconTheme*   theme    = nullptr;
    FanSettings     cfg;
    std::vector<FanItem> items;
    bool            isOpen   = false;
    bool            closing  = false;
    double          animT    = 0.0;
    gint64          animStartUs = 0;
    double          animFrom = 0.0;
    double          animTo   = 1.0;
    double          animDurUs = 190000.0;
    guint           tickId   = 0;
    int             anchorX  = 1120;
    int             hoverIdx = -1; // 0..N-1 = file item, 99 = "Open Downloads" top button
    double          openBtnX0 = 0, openBtnY0 = 0, openBtnX1 = 0, openBtnY1 = 0;
    bool            dragActive = false;
    int             sockFd   = -1;
};

static void freeItems(FanState* st) {
    for (auto& it : st->items) {
        if (it.previewSurf) {
            cairo_surface_destroy(it.previewSurf);
            it.previewSurf = nullptr;
        }
    }
    st->items.clear();
}

static cairo_surface_t* pixbufToCairoSurface(GdkPixbuf* pb, int targetSize) {
    if (!pb) return nullptr;
    int w = gdk_pixbuf_get_width(pb);
    int h = gdk_pixbuf_get_height(pb);
    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, targetSize, targetSize);
    cairo_t* cr = cairo_create(surf);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    double scale = std::min(double(targetSize) / std::max(1, w), double(targetSize) / std::max(1, h));
    double dw = w * scale;
    double dh = h * scale;
    double ox = (targetSize - dw) * 0.5;
    double oy = (targetSize - dh) * 0.5;

    // Convert pixbuf directly into an intermediate cairo surface with premultiplied alpha
    GdkPixbuf* rgba = gdk_pixbuf_get_has_alpha(pb) ? static_cast<GdkPixbuf*>(g_object_ref(pb)) : gdk_pixbuf_add_alpha(pb, FALSE, 0, 0, 0);
    int pw = gdk_pixbuf_get_width(rgba);
    int ph = gdk_pixbuf_get_height(rgba);
    int rs = gdk_pixbuf_get_rowstride(rgba);
    const guchar* px = gdk_pixbuf_get_pixels(rgba);

    cairo_surface_t* src = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
    unsigned char* dst = cairo_image_surface_get_data(src);
    int dstStride = cairo_image_surface_get_stride(src);
    for (int y = 0; y < ph; ++y) {
        const guchar* srow = px + y * rs;
        uint32_t* drow = reinterpret_cast<uint32_t*>(dst + y * dstStride);
        for (int x = 0; x < pw; ++x) {
            uint32_t r = srow[x * 4 + 0];
            uint32_t g = srow[x * 4 + 1];
            uint32_t b = srow[x * 4 + 2];
            uint32_t a = srow[x * 4 + 3];
            r = (r * a + 127) / 255;
            g = (g * a + 127) / 255;
            b = (b * a + 127) / 255;
            drow[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    cairo_surface_mark_dirty(src);
    g_object_unref(rgba);

    cairo_translate(cr, ox, oy);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, src, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
    cairo_paint(cr);
    cairo_surface_destroy(src);
    cairo_destroy(cr);
    return surf;
}

static bool isImageExt(const std::string& ext) {
    std::string e = ext;
    for (auto& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".webp" || e == ".bmp" || e == ".gif";
}

static cairo_surface_t* renderFilePreview(FanState* st, const fs::path& p, bool isDir) {
    const int hi = 128; // 2x SSAA for 64px card
    if (!isDir && isImageExt(p.extension().string())) {
        GError* err = nullptr;
        GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(p.c_str(), hi, hi, TRUE, &err);
        if (err) g_error_free(err);
        if (pb) {
            cairo_surface_t* s = pixbufToCairoSurface(pb, hi);
            g_object_unref(pb);
            return s;
        }
    }

    // Resolve MIME icon via GIO + GtkIconTheme
    std::vector<std::string> candidates;
    if (isDir) {
        candidates.push_back("folder");
    } else {
        gboolean uncertain = FALSE;
        char* ctype = g_content_type_guess(p.c_str(), nullptr, 0, &uncertain);
        if (ctype) {
            GIcon* gicon = g_content_type_get_icon(ctype);
            if (G_IS_THEMED_ICON(gicon)) {
                const char* const* names = g_themed_icon_get_names(G_THEMED_ICON(gicon));
                if (names) {
                    for (int i = 0; names[i]; ++i) candidates.emplace_back(names[i]);
                }
            }
            if (gicon) g_object_unref(gicon);
            g_free(ctype);
        }
        candidates.push_back("text-x-generic");
        candidates.push_back("application-octet-stream");
    }

    for (const auto& cname : candidates) {
        if (st->theme && gtk_icon_theme_has_icon(st->theme, cname.c_str())) {
            GtkIconPaintable* paint = gtk_icon_theme_lookup_icon(
                st->theme, cname.c_str(), nullptr, hi, 1, GTK_TEXT_DIR_NONE, static_cast<GtkIconLookupFlags>(0));
            if (paint) {
                GFile* gf = gtk_icon_paintable_get_file(paint);
                if (gf) {
                    char* fpath = g_file_get_path(gf);
                    if (fpath) {
                        GError* err = nullptr;
                        GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(fpath, hi, hi, TRUE, &err);
                        if (err) g_error_free(err);
                        g_free(fpath);
                        g_object_unref(gf);
                        g_object_unref(paint);
                        if (pb) {
                            cairo_surface_t* s = pixbufToCairoSurface(pb, hi);
                            g_object_unref(pb);
                            return s;
                        }
                    } else {
                        g_object_unref(gf);
                        g_object_unref(paint);
                    }
                } else {
                    g_object_unref(paint);
                }
            }
        }
    }
    return nullptr;
}

static void refreshTheme(FanState* st) {
    st->cfg = loadSettings();
    std::string themeName = st->cfg.iconTheme;
    if (themeName == "WhiteSur" && st->cfg.darkMode) themeName = "WhiteSur-dark";
    if (!st->theme) {
        st->theme = gtk_icon_theme_new();
        const char* home = std::getenv("HOME");
        if (home) {
            gtk_icon_theme_add_search_path(st->theme, (std::string(home) + "/.local/share/icons").c_str());
        }
        gtk_icon_theme_add_search_path(st->theme, "/usr/share/icons");
    }
    gtk_icon_theme_set_theme_name(st->theme, themeName.c_str());
}

static fs::path resolveDownloadsDir() {
    const char* homeEnv = std::getenv("HOME");
    std::string home = homeEnv ? std::string(homeEnv) : "/tmp";
    std::error_code ec;
    const char* xdg = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);
    if (xdg && xdg[0] != '\0' && std::string(xdg) != home) {
        fs::path p(xdg);
        if (fs::is_directory(p, ec)) return p;
        fs::create_directories(p, ec);
        if (fs::is_directory(p, ec)) return p;
    }
    for (const char* name : {"Downloads", "Transferências", "Descargas"}) {
        fs::path cand = fs::path(home) / name;
        if (fs::is_directory(cand, ec)) return cand;
    }
    fs::path fallback = fs::path(home) / "Downloads";
    fs::create_directories(fallback, ec);
    return fallback;
}

static void loadRecentDownloads(FanState* st) {
    freeItems(st);
    fs::path dlDir = resolveDownloadsDir();
    std::error_code ec;
    if (!fs::is_directory(dlDir, ec)) return;

    struct EntryRec {
        fs::path path;
        bool isDir;
        fs::file_time_type mtime;
    };
    std::vector<EntryRec> recs;
    for (const auto& ent : fs::directory_iterator(dlDir, ec)) {
        auto fn = ent.path().filename().string();
        if (fn.empty() || fn[0] == '.') continue;
        std::error_code tec;
        auto mt = ent.last_write_time(tec);
        if (tec) continue;
        recs.push_back({ent.path(), ent.is_directory(tec), mt});
    }
    std::sort(recs.begin(), recs.end(), [](const EntryRec& a, const EntryRec& b) {
        return a.mtime > b.mtime;
    });
    if (recs.size() > 5) recs.resize(5);

    for (const auto& r : recs) {
        FanItem it;
        it.name = r.path.filename().string();
        it.fullPath = r.path.string();
        it.isDir = r.isDir;
        it.previewSurf = renderFilePreview(st, r.path, r.isDir);
        st->items.push_back(it);
    }
}

static void drawRoundedRect(cairo_t* cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI * 0.5, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, M_PI * 0.5);
    cairo_arc(cr, x + r, y + h - r, r, M_PI * 0.5, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, M_PI * 1.5);
    cairo_close_path(cr);
}

static std::string ellipsize(const std::string& s, size_t maxChars) {
    if (s.size() <= maxChars) return s;
    return s.substr(0, maxChars - 1) + "…";
}

static void drawFan(GtkDrawingArea*, cairo_t* cr, int width, int height, gpointer userData) {
    auto* st = static_cast<FanState*>(userData);
    double t = std::clamp(st->animT, 0.0, 1.0);
    if (t <= 0.001) return;

    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    bool dark = st->cfg.darkMode;
    double ease = 1.0 - std::pow(1.0 - t, 3.0);
    double alpha = std::min(1.0, t * 1.45);

    double baseX = 76.0;
    double baseY = height - 22.0;

    int n = static_cast<int>(st->items.size());

    // Draw top "Open Downloads" button above the arc
    {
        double topIdx = std::max(1.0, double(n)) + 0.15;
        double bx = baseX + std::pow(topIdx, 1.42) * 8.2 * ease;
        double by = baseY - (topIdx * 76.0 + 36.0) * ease;
        double bw = 186.0;
        double bh = 34.0;
        double rx = bx - 20.0;
        double ry = by - bh * 0.5;
        st->openBtnX0 = rx;
        st->openBtnY0 = ry;
        st->openBtnX1 = rx + bw;
        st->openBtnY1 = ry + bh;

        bool hov = (st->hoverIdx == 99);
        cairo_save(cr);
        drawRoundedRect(cr, rx, ry + 3.0, bw, bh, 17.0);
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.28 * alpha);
        cairo_fill(cr);

        drawRoundedRect(cr, rx, ry, bw, bh, 17.0);
        if (hov) {
            cairo_set_source_rgba(cr, st->cfg.accR, st->cfg.accG, st->cfg.accB, 0.94 * alpha);
        } else if (dark) {
            cairo_set_source_rgba(cr, 0.17, 0.17, 0.17, 0.88 * alpha);
        } else {
            cairo_set_source_rgba(cr, 0.96, 0.98, 1.0, 0.92 * alpha);
        }
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 1.1);
        if (hov) cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.65 * alpha);
        else cairo_set_source_rgba(cr, dark ? 1.0 : 0.12, dark ? 1.0 : 0.16, dark ? 1.0 : 0.24, (dark ? 0.22 : 0.16) * alpha);
        cairo_stroke(cr);

        cairo_select_font_face(cr, "Inter", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 12.5);
        std::string label = st->cfg.isPt ? "Abrir Downloads  ↗" : "Open Downloads  ↗";
        cairo_text_extents_t ext{};
        cairo_text_extents(cr, label.c_str(), &ext);
        if (hov || dark) cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.96 * alpha);
        else cairo_set_source_rgba(cr, 0.09, 0.12, 0.17, 0.94 * alpha);
        cairo_move_to(cr, rx + (bw - ext.width) * 0.5, ry + (bh + ext.height) * 0.5 - 1.0);
        cairo_show_text(cr, label.c_str());
        cairo_restore(cr);
    }

    if (n == 0) {
        cairo_select_font_face(cr, "Inter", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 13.0);
        std::string emptyTxt = st->cfg.isPt ? "Pasta Downloads vazia" : "Downloads folder is empty";
        double px = 38.0, py = baseY - 64.0 * ease;
        drawRoundedRect(cr, px, py - 24, 210, 36, 10);
        cairo_set_source_rgba(cr, dark ? 0.16 : 0.96, dark ? 0.16 : 0.98, dark ? 0.16 : 1.0, 0.88 * alpha);
        cairo_fill(cr);
        cairo_set_source_rgba(cr, dark ? 0.92 : 0.15, dark ? 0.94 : 0.18, dark ? 0.98 : 0.24, alpha);
        cairo_move_to(cr, px + 18, py - 1);
        cairo_show_text(cr, emptyTxt.c_str());
        return;
    }

    // Draw items from top-most down so lower cards subtly layer like High Sierra
    for (int i = n - 1; i >= 0; --i) {
        auto& it = st->items[i];
        double fi = double(i);
        double itemT = std::clamp((t - fi * 0.04) / 0.82, 0.0, 1.0);
        double itemEase = 1.0 - std::pow(1.0 - itemT, 3.0);

        double cx = baseX + std::pow(fi, 1.48) * 8.0 * itemEase;
        double cy = baseY - (52.0 + fi * 74.0) * itemEase;
        double ang = (0.04 + fi * 0.055) * itemEase; // graceful tilt curving right
        bool hov = (st->hoverIdx == i);
        double cardSize = hov ? 64.0 : 58.0;

        it.cx = cx;
        it.cy = cy;
        it.angle = ang;
        it.hitX0 = cx - 40.0;
        it.hitY0 = cy - 36.0;
        it.hitX1 = cx + 290.0;
        it.hitY1 = cy + 36.0;

        // 1. Draw silky 2x SSAA tilted card
        cairo_save(cr);
        cairo_translate(cr, cx, cy);
        cairo_rotate(cr, ang);
        double half = cardSize * 0.5;

        // Soft drop shadow
        drawRoundedRect(cr, -half, -half + 3.5, cardSize, cardSize, 11.0);
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, (hov ? 0.38 : 0.26) * alpha);
        cairo_fill(cr);

        // Card plate (subtle glass backing + crisp anti-aliased edge)
        drawRoundedRect(cr, -half, -half, cardSize, cardSize, 11.0);
        if (dark) cairo_set_source_rgba(cr, 0.18, 0.18, 0.18, 0.90 * alpha);
        else cairo_set_source_rgba(cr, 0.98, 0.99, 1.0, 0.94 * alpha);
        cairo_fill(cr);

        if (it.previewSurf) {
            cairo_save(cr);
            drawRoundedRect(cr, -half + 3.0, -half + 3.0, cardSize - 6.0, cardSize - 6.0, 8.5);
            cairo_clip(cr);
            double s = (cardSize - 6.0) / 128.0;
            cairo_translate(cr, -half + 3.0, -half + 3.0);
            cairo_scale(cr, s, s);
            cairo_set_source_surface(cr, it.previewSurf, 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
            cairo_paint_with_alpha(cr, alpha);
            cairo_restore(cr);
        }

        // Crisp 1.3px anti-aliased border (accent glow on hover)
        drawRoundedRect(cr, -half + 0.6, -half + 0.6, cardSize - 1.2, cardSize - 1.2, 10.5);
        cairo_set_line_width(cr, hov ? 2.2 : 1.1);
        if (hov) {
            cairo_set_source_rgba(cr, st->cfg.accR, st->cfg.accG, st->cfg.accB, 0.96 * alpha);
        } else {
            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, (dark ? 0.26 : 0.85) * alpha);
        }
        cairo_stroke(cr);
        cairo_restore(cr);

        // 2. Draw crisp horizontal filename pill to the right of the card
        std::string label = ellipsize(it.name, 26);
        cairo_select_font_face(cr, "Inter", CAIRO_FONT_SLANT_NORMAL, hov ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 12.5);
        cairo_text_extents_t ext{};
        cairo_text_extents(cr, label.c_str(), &ext);

        double pillW = std::min(230.0, ext.width + 24.0);
        double pillH = 28.0;
        double px = cx + half + 14.0;
        double py = cy - pillH * 0.5;

        cairo_save(cr);
        drawRoundedRect(cr, px, py + 2.0, pillW, pillH, 14.0);
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.24 * alpha);
        cairo_fill(cr);

        drawRoundedRect(cr, px, py, pillW, pillH, 14.0);
        if (hov) {
            cairo_set_source_rgba(cr, st->cfg.accR, st->cfg.accG, st->cfg.accB, 0.94 * alpha);
        } else if (dark) {
            cairo_set_source_rgba(cr, 0.14, 0.14, 0.14, 0.88 * alpha);
        } else {
            cairo_set_source_rgba(cr, 0.97, 0.98, 1.0, 0.90 * alpha);
        }
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 1.0);
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, (hov ? 0.55 : (dark ? 0.18 : 0.72)) * alpha);
        cairo_stroke(cr);

        if (hov || dark) cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.96 * alpha);
        else cairo_set_source_rgba(cr, 0.09, 0.12, 0.17, 0.95 * alpha);
        cairo_move_to(cr, px + 12.0, py + (pillH + ext.height) * 0.5 - 1.5);
        cairo_show_text(cr, label.c_str());
        cairo_restore(cr);
    }
}

static gboolean onAnimTick(GtkWidget* widget, GdkFrameClock*, gpointer userData) {
    auto* st = static_cast<FanState*>(userData);
    gint64 now = g_get_monotonic_time();
    double u = std::clamp(double(now - st->animStartUs) / std::max(1.0, st->animDurUs), 0.0, 1.0);
    st->animT = st->animFrom + (st->animTo - st->animFrom) * u;
    gtk_widget_queue_draw(GTK_WIDGET(st->canvas));
    if (u >= 1.0) {
        st->tickId = 0;
        if (st->closing) {
            st->isOpen = false;
            st->closing = false;
            gtk_layer_set_keyboard_mode(st->window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
            gtk_widget_set_visible(GTK_WIDGET(st->window), FALSE);
        }
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void startAnim(FanState* st, double toVal, double durMs, bool closing) {
    if (st->tickId) {
        gtk_widget_remove_tick_callback(GTK_WIDGET(st->canvas), st->tickId);
        st->tickId = 0;
    }
    st->closing = closing;
    st->animFrom = st->animT;
    st->animTo = toVal;
    st->animDurUs = durMs * 1000.0;
    st->animStartUs = g_get_monotonic_time();
    st->tickId = gtk_widget_add_tick_callback(GTK_WIDGET(st->canvas), onAnimTick, st, nullptr);
}

static void setFanInputPassthrough(FanState* st, bool passthrough) {
    if (!st || !st->window) return;
    GdkSurface* surf = gtk_native_get_surface(GTK_NATIVE(st->window));
    if (!surf) return;
    if (passthrough) {
        cairo_region_t* empty = cairo_region_create();
        gdk_surface_set_input_region(surf, empty);
        cairo_region_destroy(empty);
    } else {
        gdk_surface_set_input_region(surf, nullptr);
    }
}

static void closeFan(FanState* st) {
    if (!st->isOpen || st->closing) return;
    unlink((getRuntimeDir() + "/snowleopard-overlay-open").c_str());
    setFanInputPassthrough(st, false);
    startAnim(st, 0.0, 120.0, true);
}

static void openFan(FanState* st) {
    refreshTheme(st);
    loadRecentDownloads(st);
    st->hoverIdx = -1;
    st->dragActive = false;
    { std::ofstream f(getRuntimeDir() + "/snowleopard-overlay-open"); f << "fan\n"; }
    int leftMargin = std::clamp(st->anchorX - 58, 20, 1460);
    gtk_widget_set_margin_start(GTK_WIDGET(st->canvas), leftMargin);
    st->isOpen = true;
    st->closing = false;
    st->animT = 0.0;
    gtk_layer_set_keyboard_mode(st->window, GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    gtk_widget_set_visible(GTK_WIDGET(st->window), TRUE);
    setFanInputPassthrough(st, false);
    gtk_window_present(st->window);
    startAnim(st, 1.0, 190.0, false);
}

static int hitTest(FanState* st, double x, double y) {
    if (x >= st->openBtnX0 && x <= st->openBtnX1 && y >= st->openBtnY0 && y <= st->openBtnY1)
        return 99;
    for (size_t i = 0; i < st->items.size(); ++i) {
        const auto& it = st->items[i];
        if (x >= it.hitX0 && x <= it.hitX1 && y >= it.hitY0 && y <= it.hitY1)
            return static_cast<int>(i);
    }
    return -1;
}

static void onCanvasMotion(GtkEventControllerMotion*, double x, double y, gpointer userData) {
    auto* st = static_cast<FanState*>(userData);
    int h = hitTest(st, x, y);
    if (h != st->hoverIdx) {
        st->hoverIdx = h;
        gtk_widget_queue_draw(GTK_WIDGET(st->canvas));
    }
}

static void onCanvasLeave(GtkEventControllerMotion*, gpointer userData) {
    auto* st = static_cast<FanState*>(userData);
    if (st->hoverIdx != -1) {
        st->hoverIdx = -1;
        gtk_widget_queue_draw(GTK_WIDGET(st->canvas));
    }
}

static void onCanvasClick(GtkGestureClick*, int, double x, double y, gpointer userData) {
    auto* st = static_cast<FanState*>(userData);
    if (st->dragActive) return;
    int h = hitTest(st, x, y);
    if (h == 99) {
        closeFan(st);
        std::string dlPath = resolveDownloadsDir().string();
        std::string esc;
        for (char c : dlPath) {
            if (c == '\'') esc += "'\\''";
            else esc += c;
        }
        spawnDetached("nemo '" + esc + "'");
        return;
    }
    if (h >= 0 && h < static_cast<int>(st->items.size())) {
        std::string p = st->items[h].fullPath;
        closeFan(st);
        // Shell-safe single-quote escaping
        std::string escaped;
        for (char c : p) {
            if (c == '\'') escaped += "'\\''";
            else escaped += c;
        }
        spawnDetached("xdg-open '" + escaped + "'");
        return;
    }
    closeFan(st);
}

static GdkTexture* textureFromCairoSurface(cairo_surface_t* surf) {
    if (!surf) return nullptr;
    cairo_surface_flush(surf);
    int w = cairo_image_surface_get_width(surf);
    int h = cairo_image_surface_get_height(surf);
    int stride = cairo_image_surface_get_stride(surf);
    const unsigned char* data = cairo_image_surface_get_data(surf);
    if (!data || w <= 0 || h <= 0 || stride <= 0) return nullptr;
    GBytes* bytes = g_bytes_new(data, static_cast<gsize>(stride) * static_cast<gsize>(h));
    GdkTexture* tex = gdk_memory_texture_new(
        w, h,
        (G_BYTE_ORDER == G_LITTLE_ENDIAN) ? GDK_MEMORY_B8G8R8A8_PREMULTIPLIED : GDK_MEMORY_A8R8G8B8_PREMULTIPLIED,
        bytes, static_cast<gsize>(stride));
    g_bytes_unref(bytes);
    return tex;
}

static GdkContentProvider* onFanDragPrepare(GtkDragSource* src, double x, double y, gpointer userData) {
    auto* st = static_cast<FanState*>(userData);
    int h = hitTest(st, x, y);
    if (h < 0 || h >= static_cast<int>(st->items.size())) return nullptr;
    const auto& it = st->items[h];
    std::error_code ec;
    if (!fs::exists(it.fullPath, ec)) return nullptr;

    GFile* gf = g_file_new_for_path(it.fullPath.c_str());
    GFile* arr[1] = {gf};
    GdkFileList* fl = gdk_file_list_new_from_array(arr, 1);
    GdkContentProvider* cpFile = gdk_content_provider_new_typed(GDK_TYPE_FILE_LIST, fl);
    g_boxed_free(GDK_TYPE_FILE_LIST, fl);

    // Expõe text/uri-list explícito antes do file-list para compatibilidade com apps XWayland/Electron (ex.: Discord)
    GdkContentProvider* cp = cpFile;
    if (gchar* uri = g_file_get_uri(gf)) {
        std::string uriList = std::string(uri) + "\r\n";
        g_free(uri);
        GBytes* uriBytes = g_bytes_new(uriList.data(), uriList.size());
        GdkContentProvider* cpUri = gdk_content_provider_new_for_bytes("text/uri-list", uriBytes);
        g_bytes_unref(uriBytes);
        GdkContentProvider* providers[2] = {cpUri, cpFile};
        // gdk_content_provider_new_union assume posse (transfer full) de cpUri e cpFile — não dar unref!
        cp = gdk_content_provider_new_union(providers, 2);
    }
    g_object_unref(gf);

    if (it.previewSurf) {
        if (GdkTexture* tex = textureFromCairoSurface(it.previewSurf)) {
            gtk_drag_source_set_icon(src, GDK_PAINTABLE(tex), 32, 32);
            g_object_unref(tex);
        }
    }
    return cp;
}

static void onFanDragBegin(GtkDragSource*, GdkDrag*, gpointer userData) {
    auto* st = static_cast<FanState*>(userData);
    st->dragActive = true;
    // Libera a input_region da janela overlay fullscreen para que o cursor/drop atinja janelas abaixo (ex.: Discord)
    gtk_layer_set_keyboard_mode(st->window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    setFanInputPassthrough(st, true);
}

static void onFanDragEnd(GtkDragSource*, GdkDrag*, gboolean, gpointer userData) {
    auto* st = static_cast<FanState*>(userData);
    st->dragActive = false;
    // Aguarda um breve instante antes de ocultar a superfície para o destino (XWayland/Electron/Flatpak) concluir a leitura
    g_timeout_add(250, +[](gpointer d) -> gboolean {
        auto* s = static_cast<FanState*>(d);
        if (!s->dragActive) closeFan(s);
        return G_SOURCE_REMOVE;
    }, st);
}

static void onBackdropClick(GtkGestureClick*, int, double x, double y, gpointer userData) {
    auto* st = static_cast<FanState*>(userData);
    if (st->dragActive) return;
    GtkWidget* picked = gtk_widget_pick(GTK_WIDGET(st->window), x, y, GTK_PICK_DEFAULT);
    if (picked != GTK_WIDGET(st->canvas)) {
        closeFan(st);
    }
}

static gboolean onKeyPress(GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer userData) {
    auto* st = static_cast<FanState*>(userData);
    if (keyval == GDK_KEY_Escape) {
        closeFan(st);
        return TRUE;
    }
    return FALSE;
}

static gboolean onSocketReadable(GIOChannel*, GIOCondition, gpointer userData) {
    auto* st = static_cast<FanState*>(userData);
    char buf[256];
    ssize_t n = recv(st->sockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg(buf);
    if (msg.rfind("toggle", 0) == 0) {
        if (msg.size() > 7) {
            int x = std::atoi(msg.c_str() + 7);
            if (x > 20 && x < 1850) st->anchorX = x;
        }
        if (st->isOpen && !st->closing) closeFan(st);
        else openFan(st);
    } else if (msg.rfind("close", 0) == 0) {
        closeFan(st);
    } else if (msg.rfind("reload", 0) == 0) {
        refreshTheme(st);
        if (st->isOpen) gtk_widget_queue_draw(GTK_WIDGET(st->canvas));
    }
    return G_SOURCE_CONTINUE;
}

static void onActivate(GtkApplication* app, gpointer userData) {
    auto* st = static_cast<FanState*>(userData);
    if (st->window) return;

    GdkDisplay* display = gdk_display_get_default();
    GtkCssProvider* prov = gtk_css_provider_new();
    gtk_css_provider_load_from_string(prov, "window.dl-fan-win { background: transparent; }\n");
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(prov), GTK_STYLE_PROVIDER_PRIORITY_USER);
    g_object_unref(prov);

    refreshTheme(st);

    GtkWidget* win = gtk_application_window_new(app);
    st->window = GTK_WINDOW(win);
    gtk_window_set_title(st->window, "Downloads Fan");
    gtk_window_set_decorated(st->window, FALSE);
    gtk_widget_add_css_class(win, "dl-fan-win");

    gtk_layer_init_for_window(st->window);
    gtk_layer_set_namespace(st->window, "snowleopard-downloads-fan");
    gtk_layer_set_layer(st->window, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_margin(st->window, GTK_LAYER_SHELL_EDGE_TOP, 30);
    gtk_layer_set_margin(st->window, GTK_LAYER_SHELL_EDGE_BOTTOM, 66);
    gtk_layer_set_exclusive_zone(st->window, -1);
    gtk_layer_set_keyboard_mode(st->window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);

    GtkEventController* keyCtrl = gtk_event_controller_key_new();
    g_signal_connect(keyCtrl, "key-pressed", G_CALLBACK(onKeyPress), st);
    gtk_widget_add_controller(win, keyCtrl);

    GtkGesture* bgClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(bgClick), 0);
    g_signal_connect(bgClick, "pressed", G_CALLBACK(onBackdropClick), st);
    gtk_widget_add_controller(win, GTK_EVENT_CONTROLLER(bgClick));

    GtkWidget* backdrop = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(backdrop, TRUE);
    gtk_widget_set_vexpand(backdrop, TRUE);
    gtk_window_set_child(st->window, backdrop);

    GtkWidget* da = gtk_drawing_area_new();
    st->canvas = GTK_DRAWING_AREA(da);
    gtk_widget_set_size_request(da, 440, 480);
    gtk_widget_set_halign(da, GTK_ALIGN_START);
    gtk_widget_set_valign(da, GTK_ALIGN_END);
    gtk_widget_set_vexpand(da, TRUE);
    gtk_drawing_area_set_draw_func(st->canvas, drawFan, st, nullptr);

    GtkEventController* mot = gtk_event_controller_motion_new();
    g_signal_connect(mot, "motion", G_CALLBACK(onCanvasMotion), st);
    g_signal_connect(mot, "leave", G_CALLBACK(onCanvasLeave), st);
    gtk_widget_add_controller(da, mot);

    GtkDragSource* dragSrc = gtk_drag_source_new();
    gtk_drag_source_set_actions(dragSrc, GDK_ACTION_COPY);
    g_signal_connect(dragSrc, "prepare", G_CALLBACK(onFanDragPrepare), st);
    g_signal_connect(dragSrc, "drag-begin", G_CALLBACK(onFanDragBegin), st);
    g_signal_connect(dragSrc, "drag-end", G_CALLBACK(onFanDragEnd), st);
    gtk_widget_add_controller(da, GTK_EVENT_CONTROLLER(dragSrc));

    GtkGesture* click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 1);
    g_signal_connect(click, "released", G_CALLBACK(onCanvasClick), st);
    gtk_widget_add_controller(da, GTK_EVENT_CONTROLLER(click));

    gtk_box_append(GTK_BOX(backdrop), da);
    gtk_widget_set_visible(win, FALSE);

    // Bind Unix DGRAM control socket
    std::string sp = getSockPath();
    unlink(sp.c_str());
    st->sockFd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
    if (bind(st->sockFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
        GIOChannel* ch = g_io_channel_unix_new(st->sockFd);
        g_io_add_watch(ch, G_IO_IN, onSocketReadable, st);
        g_io_channel_unref(ch);
    }

    // Pre-warm Downloads items once at startup
    loadRecentDownloads(st);
}

static FanState* g_fanState = nullptr;

} // namespace

#ifdef SNOWLEOPARD_SHELL_MODULE
extern "C" void sl_downloads_fan_init(GtkApplication* app) {
    g_fanState = new FanState();
    onActivate(app, g_fanState);
}
extern "C" void sl_downloads_fan_shutdown() {
    if (!g_fanState) return;
    freeItems(g_fanState);
    if (g_fanState->sockFd >= 0) close(g_fanState->sockFd);
    unlink(getSockPath().c_str());
    delete g_fanState;
    g_fanState = nullptr;
}
#else
int main(int argc, char** argv) {
    // Sub-millisecond fast client path BEFORE touching GTK!
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--toggle") == 0) {
            std::string msg = "toggle";
            if (i + 1 < argc) {
                msg += " ";
                msg += argv[i + 1];
            }
            if (sendDgramToDaemon(msg)) return 0;
            // Daemon not running? Fall through and spawn? Better: exit quietly or start daemon
            break;
        }
        if (std::strcmp(argv[i], "--close") == 0) {
            sendDgramToDaemon("close");
            return 0;
        }
    }

    FanState st;
    GtkApplication* app = gtk_application_new("com.snowleopard.downloadsfan", G_APPLICATION_DEFAULT_FLAGS);
    g_application_hold(G_APPLICATION(app));
    g_signal_connect(app, "activate", G_CALLBACK(onActivate), &st);
    int status = g_application_run(G_APPLICATION(app), 0, nullptr);
    freeItems(&st);
    if (st.sockFd >= 0) close(st.sockFd);
    unlink(getSockPath().c_str());
    g_object_unref(app);
    return status;
}
#endif
