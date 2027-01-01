// Snow Leopard Modernized — Native C++17 macOS Launchpad (GTK4 + LayerShell + Cairo 2x SSAA)
// Resident daemon with < 0.3ms raw POSIX DGRAM --toggle response, zero scroll overshoot, App Groups & Drag-to-Dock!

#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gio.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#ifdef SNOWLEOPARD_SHELL_MODULE
extern "C" void sl_dock_reload();
#endif

namespace {
namespace fs = std::filesystem;

static std::string getRuntimeDir() {
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    if (rt && *rt) return rt;
    return "/run/user/" + std::to_string(getuid());
}

static std::string getSockPath() {
    return getRuntimeDir() + "/snowleopard-launchpad.sock";
}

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

static std::string toLower(const std::string& s) {
    std::string o = s;
    for (auto& c : o) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return o;
}

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

static std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else out += c;
    }
    return out;
}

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

static int extractJsonInt(const std::string& txt, const std::string& key, int defVal) {
    auto pos = txt.find("\"" + key + "\"");
    if (pos == std::string::npos) return defVal;
    auto colon = txt.find(':', pos);
    if (colon == std::string::npos) return defVal;
    size_t p = colon + 1;
    while (p < txt.size() && (txt[p] == ' ' || txt[p] == '\t' || txt[p] == '\n')) ++p;
    try {
        return std::stoi(txt.substr(p));
    } catch (...) {
        return defVal;
    }
}

struct LpSettings {
    bool        darkMode     = false;
    bool        macosIcons   = true;
    std::string iconTheme    = "WhiteSur";
    std::string accentHex    = "#2080eb";
    bool        isPt         = true;
    int         animFpsLimit = 0;
};

static LpSettings loadSettings() {
    LpSettings s;
    const char* home = std::getenv("HOME");
    if (!home) return s;
    std::ifstream in(std::string(home) + "/.config/snowleopard/settings.json");
    if (!in) return s;
    std::string txt((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    s.darkMode     = extractJsonBool(txt, "dark_mode", false);
    s.macosIcons   = extractJsonBool(txt, "macos_icons", true);
    s.iconTheme    = extractJsonStr(txt, "icon_theme", "WhiteSur");
    s.accentHex    = extractJsonStr(txt, "accent_color", "#2080eb");
    s.animFpsLimit = extractJsonInt(txt, "anim_fps_limit", 0);
    std::string lang = extractJsonStr(txt, "language", "auto");
    if (lang == "en_US") s.isPt = false;
    else if (lang == "pt_BR") s.isPt = true;
    else {
        const char* el = std::getenv("LANG");
        s.isPt = el && std::string(el).rfind("pt", 0) == 0;
    }
    return s;
}

static std::string stripFieldCodes(const std::string& execStr) {
    std::string out;
    out.reserve(execStr.size());
    for (size_t i = 0; i < execStr.size(); ++i) {
        if (execStr[i] == '%' && i + 1 < execStr.size()) {
            if (execStr[i + 1] == '%') out.push_back('%');
            ++i;
            continue;
        }
        out.push_back(execStr[i]);
    }
    return trim(out);
}

struct DesktopApp {
    std::string stem;
    std::string name;
    std::string icon;
    std::string exec;
    std::string wmclass;
    bool        terminal = false;
    GdkTexture* texture  = nullptr;
};

struct AppGroup {
    std::string              name;
    std::vector<std::string> apps; // stems
};

static std::string getGroupsPath() {
    const char* home = std::getenv("HOME");
    return std::string(home ? home : "") + "/.config/snowleopard/launchpad-groups.json";
}

static std::vector<AppGroup> loadGroups() {
    std::vector<AppGroup> groups;
    std::ifstream in(getGroupsPath());
    if (!in) return groups;
    std::string txt((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    size_t pos = 0;
    while (true) {
        auto objStart = txt.find('{', pos);
        if (objStart == std::string::npos) break;
        auto objEnd = txt.find('}', objStart);
        if (objEnd == std::string::npos) break;
        std::string obj = txt.substr(objStart, objEnd - objStart + 1);
        AppGroup g;
        g.name = extractJsonStr(obj, "name", "Pasta");
        auto arrStart = obj.find('[');
        auto arrEnd   = obj.find(']');
        if (arrStart != std::string::npos && arrEnd != std::string::npos && arrEnd > arrStart) {
            size_t p = arrStart + 1;
            while (p < arrEnd) {
                auto q1 = obj.find('"', p);
                if (q1 == std::string::npos || q1 >= arrEnd) break;
                auto q2 = obj.find('"', q1 + 1);
                if (q2 == std::string::npos || q2 >= arrEnd) break;
                g.apps.push_back(obj.substr(q1 + 1, q2 - q1 - 1));
                p = q2 + 1;
            }
        }
        if (!g.apps.empty()) groups.push_back(g);
        pos = objEnd + 1;
    }
    return groups;
}

static void saveGroups(const std::vector<AppGroup>& groups) {
    std::string path = getGroupsPath();
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream out(path);
    out << "[\n";
    for (size_t i = 0; i < groups.size(); ++i) {
        out << "  {\n";
        out << "    \"name\": \"" << jsonEscape(groups[i].name) << "\",\n";
        out << "    \"apps\": [";
        for (size_t j = 0; j < groups[i].apps.size(); ++j) {
            if (j) out << ", ";
            out << "\"" << jsonEscape(groups[i].apps[j]) << "\"";
        }
        out << "]\n";
        out << "  }" << (i + 1 < groups.size() ? "," : "") << "\n";
    }
    out << "]\n";
}

static std::vector<DesktopApp> scanDesktopApps(bool isPt) {
    const char* homeEnv = std::getenv("HOME");
    std::string home = homeEnv ? homeEnv : "";
    std::vector<std::string> dirs = {
        home + "/.local/share/applications",
        "/usr/local/share/applications",
        "/usr/share/applications",
        "/var/lib/flatpak/exports/share/applications",
        home + "/.local/share/flatpak/exports/share/applications",
    };

    std::set<std::string> seenStems;
    std::set<std::string> seenNames;
    std::set<std::string> seenExecs;
    std::vector<DesktopApp> apps;

    for (const auto& dir : dirs) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec) && !entry.is_symlink(ec)) continue;
            auto path = entry.path();
            if (path.extension() != ".desktop") continue;
            std::string stem = toLower(path.stem().string());
            if (stem.find("thunar-bulk-rename") != std::string::npos ||
                stem.find("thunar-settings") != std::string::npos ||
                stem.find("thunar-volman") != std::string::npos) {
                continue;
            }
            if (!seenStems.insert(stem).second) continue;

            std::ifstream in(path);
            if (!in) continue;
            bool inMain = false;
            std::string type, noDisplay, hidden, terminal;
            std::string name, namePtBr, namePt, icon, exec, wmclass;
            std::string line;
            while (std::getline(in, line)) {
                line = trim(line);
                if (line.empty() || line[0] == '#') continue;
                if (line[0] == '[') { inMain = (line == "[Desktop Entry]"); continue; }
                if (!inMain) continue;
                auto eq = line.find('=');
                if (eq == std::string::npos) continue;
                std::string k = line.substr(0, eq);
                std::string v = line.substr(eq + 1);
                if (k == "Type" && type.empty()) type = v;
                else if (k == "NoDisplay" && noDisplay.empty()) noDisplay = v;
                else if (k == "Hidden" && hidden.empty()) hidden = v;
                else if (k == "Terminal" && terminal.empty()) terminal = v;
                else if (k == "Name" && name.empty()) name = v;
                else if (k == "Name[pt_BR]" && namePtBr.empty()) namePtBr = v;
                else if (k == "Name[pt]" && namePt.empty()) namePt = v;
                else if (k == "Icon" && icon.empty()) icon = v;
                else if (k == "Exec" && exec.empty()) exec = v;
                else if (k == "StartupWMClass" && wmclass.empty()) wmclass = v;
            }
            if (type != "Application") continue;
            if (toLower(noDisplay) == "true" || toLower(hidden) == "true") continue;
            std::string finalName = isPt
                ? (!namePtBr.empty() ? namePtBr : (!namePt.empty() ? namePt : name))
                : (!name.empty() ? name : namePtBr);
            if (finalName.empty() || exec.empty()) continue;
            std::string cleanExec = stripFieldCodes(exec);
            if (cleanExec.empty()) continue;
            if (!seenNames.insert(toLower(finalName)).second) continue;
            if (!seenExecs.insert(toLower(cleanExec)).second) continue;

            apps.push_back(DesktopApp{
                .stem     = stem,
                .name     = finalName,
                .icon     = icon.empty() ? "application-x-executable" : icon,
                .exec     = cleanExec,
                .wmclass  = wmclass.empty() ? stem : wmclass,
                .terminal = (toLower(terminal) == "true"),
                .texture  = nullptr,
            });
        }
    }

    std::sort(apps.begin(), apps.end(), [](const DesktopApp& a, const DesktopApp& b) {
        return toLower(a.name) < toLower(b.name);
    });
    return apps;
}

static void launchApp(const DesktopApp& app) {
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            if (app.terminal) {
                execlp("kitty", "kitty", "-e", "sh", "-c", app.exec.c_str(), nullptr);
            } else {
                execl("/bin/sh", "sh", "-c", app.exec.c_str(), nullptr);
            }
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        waitpid(pid, nullptr, 0);
    }
}

static void drawSquircle(cairo_t* cr, double x, double y, double s, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + s - r, y + r, r, -M_PI * 0.5, 0.0);
    cairo_arc(cr, x + s - r, y + s - r, r, 0.0, M_PI * 0.5);
    cairo_arc(cr, x + r, y + s - r, r, M_PI * 0.5, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, M_PI * 1.5);
    cairo_close_path(cr);
}

static std::string resolveIconFile(GtkIconTheme* theme, const std::string& iconName) {
    const char* home = std::getenv("HOME");
    std::string h = home ? home : "";
    for (const std::string& cand : {iconName, std::string("application-x-executable")}) {
        if (cand.empty()) continue;
        std::error_code ec;
        if (fs::is_regular_file(cand, ec)) return cand;
        std::string customSvg = h + "/.local/share/icons/" + cand + ".svg";
        if (fs::is_regular_file(customSvg, ec)) return customSvg;
        if (theme && gtk_icon_theme_has_icon(theme, cand.c_str())) {
            GtkIconPaintable* p = gtk_icon_theme_lookup_icon(
                theme, cand.c_str(), nullptr, 128, 1, GTK_TEXT_DIR_NONE, static_cast<GtkIconLookupFlags>(0));
            if (p) {
                GFile* gf = gtk_icon_paintable_get_file(p);
                std::string res;
                if (gf) {
                    char* fp = g_file_get_path(gf);
                    if (fp) { res = fp; g_free(fp); }
                    g_object_unref(gf);
                }
                g_object_unref(p);
                if (!res.empty()) return res;
            }
        }
    }
    return "";
}

static cairo_surface_t* pixbufToCairo(GdkPixbuf* pb) {
    GdkPixbuf* rgba = gdk_pixbuf_get_has_alpha(pb) ? static_cast<GdkPixbuf*>(g_object_ref(pb)) : gdk_pixbuf_add_alpha(pb, FALSE, 0, 0, 0);
    int w = gdk_pixbuf_get_width(rgba);
    int h = gdk_pixbuf_get_height(rgba);
    int rs = gdk_pixbuf_get_rowstride(rgba);
    const guchar* px = gdk_pixbuf_get_pixels(rgba);
    cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    unsigned char* dst = cairo_image_surface_get_data(surf);
    int ds = cairo_image_surface_get_stride(surf);
    for (int y = 0; y < h; ++y) {
        const guchar* srow = px + y * rs;
        uint32_t* drow = reinterpret_cast<uint32_t*>(dst + y * ds);
        for (int x = 0; x < w; ++x) {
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
    cairo_surface_mark_dirty(surf);
    g_object_unref(rgba);
    return surf;
}

static GdkTexture* cairoSurfaceToTexture(cairo_surface_t* surf) {
    int w = cairo_image_surface_get_width(surf);
    int h = cairo_image_surface_get_height(surf);
    int stride = cairo_image_surface_get_stride(surf);
    cairo_surface_flush(surf);
    const unsigned char* data = cairo_image_surface_get_data(surf);
    GBytes* bytes = g_bytes_new(data, static_cast<gsize>(stride) * h);
    GdkTexture* tex = gdk_memory_texture_new(w, h, GDK_MEMORY_B8G8R8A8_PREMULTIPLIED, bytes, stride);
    g_bytes_unref(bytes);
    return tex;
}

static std::string resolveHicolorIcon(const std::string& iconName) {
    if (iconName.empty() || iconName.find("kitty") != std::string::npos) return "";
    GtkIconTheme* hi = gtk_icon_theme_new();
    gtk_icon_theme_add_search_path(hi, "/usr/share/icons");
    gtk_icon_theme_set_theme_name(hi, "hicolor");
    std::string res;
    if (gtk_icon_theme_has_icon(hi, iconName.c_str())) {
        GtkIconPaintable* p = gtk_icon_theme_lookup_icon(
            hi, iconName.c_str(), nullptr, 128, 1, GTK_TEXT_DIR_NONE, static_cast<GtkIconLookupFlags>(0));
        if (p) {
            GFile* gf = gtk_icon_paintable_get_file(p);
            if (gf) {
                char* fp = g_file_get_path(gf);
                if (fp) { res = fp; g_free(fp); }
                g_object_unref(gf);
            }
            g_object_unref(p);
        }
    }
    g_object_unref(hi);
    return res;
}

static bool hasDarkWhiteSurPlate(const guchar* px, int rs, int minX, int maxX, int minY, int maxY, int pw, int ph) {
    int bw = maxX - minX + 1;
    int bh = maxY - minY + 1;
    int sx = std::clamp(minX + int(bw * 0.16), 0, pw - 1);
    int sy = std::clamp(minY + int(bh * 0.16), 0, ph - 1);
    const guchar* c = px + sy * rs + sx * 4;
    if (c[3] < 200) return false;
    int r = c[0], g = c[1], b = c[2];
    // WhiteSur dark plates (#292929 -> #4d4d4d) have low neutral charcoal RGB values at inner corner
    return r < 95 && g < 95 && b < 95 && std::abs(r - b) < 18;
}

// Fast native C++ macOS squircle icon builder (with rounded-square detection & circular badge fill)
static GdkTexture* buildSquircleIcon(const std::string& path, int outSize, bool macosStyle, bool darkMode, const std::string& iconName = "") {
    if (path.empty()) return nullptr;
    GError* err = nullptr;
    const int renderSz = outSize * 2;
    GdkPixbuf* pb = gdk_pixbuf_new_from_file_at_scale(path.c_str(), renderSz, renderSz, TRUE, &err);
    if (err) g_error_free(err);
    if (!pb) return nullptr;

    // Inspect bounding box & corner coverage
    GdkPixbuf* rgba = gdk_pixbuf_get_has_alpha(pb) ? static_cast<GdkPixbuf*>(g_object_ref(pb)) : gdk_pixbuf_add_alpha(pb, FALSE, 0, 0, 0);
    int pw = gdk_pixbuf_get_width(rgba);
    int ph = gdk_pixbuf_get_height(rgba);
    int rs = gdk_pixbuf_get_rowstride(rgba);
    const guchar* px = gdk_pixbuf_get_pixels(rgba);

    int minX = pw, maxX = -1, minY = ph, maxY = -1;
    int opaqueCount = 0;
    for (int y = 0; y < ph; ++y) {
        const guchar* row = px + y * rs;
        for (int x = 0; x < pw; ++x) {
            if (row[x * 4 + 3] > 28) {
                if (x < minX) minX = x;
                if (x > maxX) maxX = x;
                if (y < minY) minY = y;
                if (y > maxY) maxY = y;
                ++opaqueCount;
            }
        }
    }

    int bw = (maxX >= minX) ? (maxX - minX + 1) : pw;
    int bh = (maxY >= minY) ? (maxY - minY + 1) : ph;
    double fillRatio = double(opaqueCount) / std::max(1, bw * bh);
    auto alphaAt = [&](int x, int y) -> int {
        x = std::clamp(x, 0, pw - 1);
        y = std::clamp(y, 0, ph - 1);
        return px[y * rs + x * 4 + 3];
    };
    int cornerHits = 0;
    int dx1 = int(bw * 0.14), dy1 = int(bh * 0.14);
    int corners[4][2] = {
        {minX + dx1, minY + dy1},
        {maxX - dx1, minY + dy1},
        {minX + dx1, maxY - dy1},
        {maxX - dx1, maxY - dy1},
    };
    for (auto& c : corners) if (alphaAt(c[0], c[1]) > 140) ++cornerHits;
    bool alreadySquircle = (cornerHits >= 3 && fillRatio > 0.72) ||
                           path.find("WhiteSur") != std::string::npos ||
                           path.find("MacOS-3D") != std::string::npos ||
                           path.find("snowleopard-") != std::string::npos;

    // In Light Mode, if WhiteSur only provides a dark charcoal plate for an app
    // (e.g. HandBrake, CMake, OBS), prefer its colorful hicolor artwork on a light squircle plate.
    if (!darkMode && macosStyle && path.find("WhiteSur") != std::string::npos &&
        hasDarkWhiteSurPlate(px, rs, minX, maxX, minY, maxY, pw, ph) &&
        iconName.find("kitty") == std::string::npos &&
        iconName.find("zen") == std::string::npos &&
        iconName.find("code") == std::string::npos) {
        std::string hiPath = resolveHicolorIcon(iconName);
        if (!hiPath.empty() && hiPath != path) {
            GError* hiErr = nullptr;
            GdkPixbuf* hiPb = gdk_pixbuf_new_from_file_at_scale(hiPath.c_str(), renderSz, renderSz, TRUE, &hiErr);
            if (hiErr) g_error_free(hiErr);
            if (hiPb) {
                GdkPixbuf* hiRgba = gdk_pixbuf_get_has_alpha(hiPb)
                    ? static_cast<GdkPixbuf*>(g_object_ref(hiPb))
                    : gdk_pixbuf_add_alpha(hiPb, FALSE, 0, 0, 0);
                int hpw = gdk_pixbuf_get_width(hiRgba);
                int hph = gdk_pixbuf_get_height(hiRgba);
                int hrs = gdk_pixbuf_get_rowstride(hiRgba);
                const guchar* hpx = gdk_pixbuf_get_pixels(hiRgba);
                int hMinX = hpw, hMaxX = -1, hMinY = hph, hMaxY = -1, hOpaque = 0;
                for (int y = 0; y < hph; ++y) {
                    const guchar* row = hpx + y * hrs;
                    for (int x = 0; x < hpw; ++x) {
                        if (row[x * 4 + 3] > 28) {
                            if (x < hMinX) hMinX = x;
                            if (x > hMaxX) hMaxX = x;
                            if (y < hMinY) hMinY = y;
                            if (y > hMaxY) hMaxY = y;
                            ++hOpaque;
                        }
                    }
                }
                if (hMaxX >= hMinX && hMaxY >= hMinY &&
                    !hasDarkWhiteSurPlate(hpx, hrs, hMinX, hMaxX, hMinY, hMaxY, hpw, hph)) {
                    g_object_unref(rgba);
                    g_object_unref(pb);
                    pb = hiPb;
                    rgba = hiRgba;
                    pw = hpw; ph = hph; rs = hrs; px = hpx;
                    minX = hMinX; maxX = hMaxX; minY = hMinY; maxY = hMaxY;
                    bw = maxX - minX + 1;
                    bh = maxY - minY + 1;
                    fillRatio = double(hOpaque) / std::max(1, bw * bh);
                    alreadySquircle = false;
                } else {
                    g_object_unref(hiRgba);
                    g_object_unref(hiPb);
                }
            }
        }
    }

    bool isCircleBadge = (!alreadySquircle && fillRatio > 0.68 && std::abs(bw - bh) <= std::max(4, int(std::max(bw, bh) * 0.12)));

    cairo_surface_t* srcSurf = pixbufToCairo(rgba);
    g_object_unref(rgba);
    g_object_unref(pb);

    cairo_surface_t* outSurf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, outSize, outSize);
    cairo_t* cr = cairo_create(outSurf);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

    if (!macosStyle) {
        double sc = (outSize * 0.92) / std::max(1, std::max(bw, bh));
        double dw = bw * sc, dh = bh * sc;
        cairo_translate(cr, (outSize - dw) * 0.5 - minX * sc, (outSize - dh) * 0.5 - minY * sc);
        cairo_scale(cr, sc, sc);
        cairo_set_source_surface(cr, srcSurf, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
        cairo_paint(cr);
    } else {
        double pad = outSize * 0.05;
        double sz  = outSize - pad * 2.0;
        double rad = sz * 0.225;

        // Shadow
        drawSquircle(cr, pad, pad + 1.5, sz, rad);
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.28);
        cairo_fill(cr);

        cairo_save(cr);
        drawSquircle(cr, pad, pad, sz, rad);
        cairo_clip(cr);

        if (!alreadySquircle && !isCircleBadge) {
            cairo_pattern_t* bg = cairo_pattern_create_linear(0, pad, 0, pad + sz);
            if (darkMode) {
                cairo_pattern_add_color_stop_rgba(bg, 0.0, 0.30, 0.30, 0.30, 1.0);
                cairo_pattern_add_color_stop_rgba(bg, 1.0, 0.16, 0.16, 0.16, 1.0);
            } else {
                cairo_pattern_add_color_stop_rgba(bg, 0.0, 1.0, 1.0, 1.0, 1.0);
                cairo_pattern_add_color_stop_rgba(bg, 1.0, 0.90, 0.93, 0.97, 1.0);
            }
            cairo_set_source(cr, bg);
            cairo_paint(cr);
            cairo_pattern_destroy(bg);
        }

        double targetFrac = alreadySquircle ? 1.02 : (isCircleBadge ? 1.18 : 0.72);
        double sc = (sz * targetFrac) / std::max(1, std::max(bw, bh));
        double dw = bw * sc, dh = bh * sc;
        cairo_save(cr);
        cairo_translate(cr, pad + (sz - dw) * 0.5 - minX * sc, pad + (sz - dh) * 0.5 - minY * sc);
        cairo_scale(cr, sc, sc);
        cairo_set_source_surface(cr, srcSurf, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
        cairo_paint(cr);
        cairo_restore(cr);

        // Subtle inner top rim highlight
        drawSquircle(cr, pad + 0.5, pad + 0.5, sz - 1.0, rad - 0.5);
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, darkMode ? 0.16 : 0.42);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);
        cairo_restore(cr);
    }

    cairo_destroy(cr);
    cairo_surface_destroy(srcSurf);
    GdkTexture* tex = cairoSurfaceToTexture(outSurf);
    cairo_surface_destroy(outSurf);
    return tex;
}

static std::string buildLaunchpadCss(const LpSettings& cfg) {
    int r = 32, g = 128, b = 235;
    if (cfg.accentHex.size() == 7 && cfg.accentHex[0] == '#') {
        sscanf(cfg.accentHex.c_str() + 1, "%02x%02x%02x", &r, &g, &b);
    }
    auto mix = [](int c, int t, double f) { return std::clamp(int(c + (t - c) * f), 0, 255); };
    char light[16], base[16], dark[16];
    snprintf(light, sizeof(light), "#%02x%02x%02x", mix(r, 255, 0.30), mix(g, 255, 0.30), mix(b, 255, 0.30));
    snprintf(base, sizeof(base), "#%02x%02x%02x", r, g, b);
    snprintf(dark, sizeof(dark), "#%02x%02x%02x", mix(r, 0, 0.18), mix(g, 0, 0.18), mix(b, 0, 0.18));

    std::ostringstream os;
    os << R"CSS(
window.lp-win {
    background: transparent;
    font-family: "Inter", "SF Pro Display", sans-serif;
}
overlay.lp-root {
    background: )CSS"
       << (cfg.darkMode ? "rgba(12, 12, 12, 0.74)" : "rgba(18, 24, 38, 0.54)") << R"CSS(;
}
.lp-backdrop {
    background: transparent;
    padding: 36px 56px 92px 56px;
    transform: scale(1.0);
    opacity: 1.0;
    transition: transform 260ms cubic-bezier(0.16, 1, 0.3, 1), opacity 220ms cubic-bezier(0.22, 1, 0.36, 1);
}
.lp-backdrop.lp-backdrop-dimmed {
    transform: scale(0.955);
    opacity: 0.42;
}
.lp-search-wrap {
    background: rgba(255, 255, 255, 0.16);
    border: 1px solid rgba(255, 255, 255, 0.34);
    border-radius: 12px;
    padding: 4px 14px;
    min-width: 340px;
    margin-bottom: 18px;
}
.lp-search-wrap:focus-within {
    border-color: )CSS" << base << R"CSS(;
    box-shadow: 0 0 0 2px rgba()CSS" << r << "," << g << "," << b << R"CSS(, 0.42);
}
entry.lp-search,
entry.lp-search:focus,
entry.lp-search text {
    background: transparent;
    border: none;
    box-shadow: none;
    outline: none;
    outline-width: 0;
    color: #ffffff;
    font-size: 15px;
    font-weight: 500;
    min-height: 28px;
}
entry.lp-search text placeholder {
    color: rgba(255, 255, 255, 0.65);
}
scrolledwindow.lp-scroll,
scrolledwindow.lp-scroll viewport {
    background: transparent;
    border: none;
    box-shadow: none;
}
/* Completely eliminate GTK4 top & bottom scroll overshoot edge glow */
scrolledwindow.lp-scroll overshoot.top,
scrolledwindow.lp-scroll overshoot.bottom,
scrolledwindow.lp-scroll overshoot.left,
scrolledwindow.lp-scroll overshoot.right,
scrolledwindow.lp-scroll undershoot.top,
scrolledwindow.lp-scroll undershoot.bottom {
    background: none;
    background-image: none;
    box-shadow: none;
    border: none;
}
flowbox.lp-grid {
    padding: 12px 12px 24px 12px;
}
flowbox.lp-grid > flowboxchild {
    padding: 2px 3px;
    background: transparent;
    border: none;
    outline: none;
}
button.lp-app-btn {
    background: transparent;
    border: 1px solid transparent;
    border-radius: 14px;
    padding: 8px 6px 6px 6px;
    min-width: 96px;
    min-height: 98px;
    transition: all 130ms cubic-bezier(0.22, 1, 0.36, 1);
}
window.lp-win:not(.lp-menu-open) button.lp-app-btn:hover {
    background: rgba(255, 255, 255, 0.16);
    border-color: rgba(255, 255, 255, 0.32);
    transform: translateY(-4px) scale(1.05);
}
window.lp-win:not(.lp-menu-open) button.lp-app-btn:active {
    transform: scale(0.96);
}
button.lp-app-btn.lp-drop-before {
    background: rgba(255, 255, 255, 0.10);
    box-shadow: inset 4px 0 0 )CSS" << base << R"CSS(;
}
button.lp-app-btn.lp-drop-after {
    background: rgba(255, 255, 255, 0.10);
    box-shadow: inset -4px 0 0 )CSS" << base << R"CSS(;
}
button.lp-app-btn.lp-drop-merge {
    background: rgba()CSS" << r << "," << g << "," << b << R"CSS(, 0.30);
    border: 1px solid )CSS" << base << R"CSS(;
    box-shadow: inset 0 0 0 1px )CSS" << base << R"CSS(, 0 0 0 3px rgba()CSS" << r << "," << g << "," << b << R"CSS(, 0.22);
}
label.lp-app-lbl {
    color: #ffffff;
    font-size: 12.5px;
    font-weight: 500;
    margin-top: 6px;
    text-shadow: 0 1px 4px rgba(0, 0, 0, 0.72);
}
box.lp-group-plate {
    background: )CSS" << (cfg.darkMode ? "rgba(54, 54, 54, 0.78)" : "rgba(255, 255, 255, 0.74)") << R"CSS(;
    border: 1px solid rgba(255, 255, 255, )CSS" << (cfg.darkMode ? "0.24" : "0.85") << R"CSS();
    border-radius: 14px;
    padding: 4px;
    margin: 3px 0 4px 0;
    min-width: 50px;
    min-height: 50px;
    box-shadow: 0 4px 12px rgba(0, 0, 0, 0.24);
}
box.lp-modal-bg {
    background: )CSS" << (cfg.darkMode ? "rgba(10, 10, 10, 0.48)" : "rgba(8, 11, 18, 0.46)") << R"CSS(;
}
box.lp-group-modal {
    background: )CSS" << (cfg.darkMode ? "rgba(34, 34, 34, 0.92)" : "rgba(242, 246, 252, 0.88)") << R"CSS(;
    border: 1px solid rgba(255, 255, 255, )CSS" << (cfg.darkMode ? "0.22" : "0.70") << R"CSS();
    border-radius: 24px;
    padding: 24px 28px;
    min-width: 560px;
    min-height: 360px;
    box-shadow: 0 10px 26px rgba(0, 0, 0, 0.36);
}
entry.lp-group-title {
    background: transparent;
    border: 1px solid transparent;
    border-radius: 9px;
    color: )CSS" << (cfg.darkMode ? "#ffffff" : "#141923") << R"CSS(;
    font-size: 20px;
    font-weight: 700;
    padding: 4px 10px;
}
entry.lp-group-title:focus {
    background: rgba(255, 255, 255, 0.16);
    border-color: )CSS" << base << R"CSS(;
}
box.lp-group-modal label.lp-app-lbl {
    color: )CSS" << (cfg.darkMode ? "#ffffff" : "#141923") << R"CSS(;
    text-shadow: none;
}
popover.lp-popover > contents {
    background: )CSS" << (cfg.darkMode ? "#262626" : "#eef2f9") << R"CSS(;
    border: 1px solid )CSS" << (cfg.darkMode ? "rgba(255, 255, 255, 0.16)" : "#d0dae8") << R"CSS(;
    border-radius: 10px;
    padding: 4px;
}
popover.lp-popover > arrow {
    background-color: )CSS" << (cfg.darkMode ? "#262626" : "#eef2f9") << R"CSS(;
    background-image: none;
    border: 1px solid )CSS" << (cfg.darkMode ? "rgba(255, 255, 255, 0.16)" : "#d0dae8") << R"CSS(;
}
button.lp-ctx-btn {
    background: transparent;
    border: none;
    border-radius: 6px;
    padding: 5px 12px;
    color: )CSS" << (cfg.darkMode ? "#f0f0f0" : "#181d26") << R"CSS(;
    font-size: 12.5px;
    font-weight: 500;
}
button.lp-ctx-btn:hover {
    background: linear-gradient(to bottom, )CSS" << light << " 0%, " << base << " 52%, " << dark << R"CSS( 100%);
    color: #ffffff;
}
label.lp-hint {
    color: rgba(255, 255, 255, 0.72);
    font-size: 11.5px;
    font-weight: 500;
    margin-top: 4px;
}
)CSS";
    return os.str();
}

struct LaunchpadState {
    GtkWindow*      window       = nullptr;
    GtkWidget*      rootOverlay  = nullptr;
    GtkWidget*      backdrop     = nullptr;
    GtkEntry*       searchEntry  = nullptr;
    GtkFlowBox*     grid         = nullptr;
    GtkLabel*       hintLabel    = nullptr;
    GtkWidget*      modalBg      = nullptr;
    GtkWidget*      modalCard    = nullptr;
    GtkCssProvider* cssProvider  = nullptr;
    GtkCssProvider* modalAnimCss = nullptr;
    GtkIconTheme*   iconTheme    = nullptr;
    LpSettings      cfg;
    std::vector<DesktopApp> apps;
    std::map<std::string, size_t> stemToIdx;
    std::vector<AppGroup>   groups;
    std::vector<std::string> gridOrder; // "group:<name>" ou "app:<stem>"
    int             draggingKind = 0;   // 0=none, 1=app, 2=group
    int             draggingFromGroup = -1;
    std::string     draggingKey;
    int             openGroupIdx = -1;
    bool            modalClosing = false;
    guint           modalAnimTickId = 0;
    double          modalAnimT      = 0.0;
    double          modalAnimFrom   = 0.0;
    double          modalAnimTo     = 1.0;
    double          modalAnimDurUs  = 160000.0;
    gint64          modalAnimStartUs = 0;
    gint64          modalAnimLastUs  = 0;
    bool            isOpen       = false;
    bool            closing      = false;
    double          animT        = 0.0;
    double          animFrom     = 0.0;
    double          animTo       = 1.0;
    double          animDurUs    = 140000.0;
    gint64          animStartUs  = 0;
    gint64          animLastUs   = 0;
    guint           tickId       = 0;
    int             sockFd       = -1;
    std::string     appsStamp;
};

static std::string computeDesktopDirsStamp() {
    std::vector<std::string> dirs = {
        "/usr/share/applications",
        "/usr/local/share/applications",
        "/var/lib/flatpak/exports/share/applications",
    };
    if (const char* home = std::getenv("HOME")) {
        dirs.push_back(std::string(home) + "/.local/share/applications");
        dirs.push_back(std::string(home) + "/.local/share/flatpak/exports/share/applications");
    }
    std::ostringstream oss;
    for (const auto& d : dirs) {
        struct stat st{};
        if (stat(d.c_str(), &st) == 0) {
            oss << d << ':' << st.st_mtim.tv_sec << '.' << st.st_mtim.tv_nsec << ';';
        } else {
            oss << d << ":0;";
        }
    }
    return oss.str();
}

static void rebuildGrid(LaunchpadState* st, const std::string& query);
static void openGroupModal(LaunchpadState* st, int groupIdx, GtkWidget* originWidget = nullptr, bool animate = true);
static void closeGroupModal(LaunchpadState* st, bool animate = false);

static void freeAppTextures(LaunchpadState* st) {
    for (auto& a : st->apps) {
        if (a.texture) {
            g_object_unref(a.texture);
            a.texture = nullptr;
        }
    }
}

static void reloadIconsAndApps(LaunchpadState* st) {
    freeAppTextures(st);
    st->cfg = loadSettings();
    std::string themeName = st->cfg.iconTheme;
    if (themeName == "WhiteSur") themeName = st->cfg.darkMode ? "WhiteSur-dark" : "WhiteSur-light";
    if (!st->iconTheme) {
        st->iconTheme = gtk_icon_theme_new();
        const char* home = std::getenv("HOME");
        if (home) gtk_icon_theme_add_search_path(st->iconTheme, (std::string(home) + "/.local/share/icons").c_str());
        gtk_icon_theme_add_search_path(st->iconTheme, "/usr/share/icons");
    }
    gtk_icon_theme_set_theme_name(st->iconTheme, themeName.c_str());

    const char* homeEnv = std::getenv("HOME");
    std::string orderPath = std::string(homeEnv ? homeEnv : "") + "/.config/snowleopard/launchpad-order.json";
    st->apps = scanDesktopApps(st->cfg.isPt);
    {
        std::vector<std::string> order;
        std::ifstream inOrder(orderPath);
        if (inOrder) {
            std::string content((std::istreambuf_iterator<char>(inOrder)), std::istreambuf_iterator<char>());
            size_t pos = 0;
            while ((pos = content.find('"', pos)) != std::string::npos) {
                size_t end = content.find('"', pos + 1);
                if (end == std::string::npos) break;
                std::string item = content.substr(pos + 1, end - pos - 1);
                if (!item.empty()) order.push_back(item);
                pos = end + 1;
            }
        }
        if (!order.empty()) {
            st->gridOrder.clear();
            std::map<std::string, size_t> rank;
            for (size_t i = 0; i < order.size(); ++i) {
                const std::string& tok = order[i];
                if (tok.rfind("group:", 0) == 0 || tok.rfind("app:", 0) == 0) {
                    st->gridOrder.push_back(tok);
                    if (tok.rfind("app:", 0) == 0) {
                        std::string stem = tok.substr(4);
                        if (!rank.count(stem)) rank[stem] = i;
                    }
                } else {
                    st->gridOrder.push_back("app:" + tok);
                    if (!rank.count(tok)) rank[tok] = i;
                }
            }
            std::stable_sort(st->apps.begin(), st->apps.end(), [&](const DesktopApp& a, const DesktopApp& b) {
                auto ia = rank.find(a.stem);
                auto ib = rank.find(b.stem);
                bool ha = (ia != rank.end());
                bool hb = (ib != rank.end());
                if (ha && hb) return ia->second < ib->second;
                if (ha != hb) return ha;
                return toLower(a.name) < toLower(b.name);
            });
        }
    }
    st->stemToIdx.clear();
    for (size_t i = 0; i < st->apps.size(); ++i) {
        st->stemToIdx[st->apps[i].stem] = i;
        std::string fpath = resolveIconFile(st->iconTheme, st->apps[i].icon);
        st->apps[i].texture = buildSquircleIcon(fpath, 68, st->cfg.macosIcons, st->cfg.darkMode, st->apps[i].icon);
    }
    st->groups = loadGroups();
    st->appsStamp = computeDesktopDirsStamp();
}

static void applyCss(LaunchpadState* st) {
    GdkDisplay* display = gdk_display_get_default();
    if (!st->cssProvider) {
        st->cssProvider = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(st->cssProvider), GTK_STYLE_PROVIDER_PRIORITY_USER);
    }
    std::string css = buildLaunchpadCss(st->cfg);
    gtk_css_provider_load_from_string(st->cssProvider, css.c_str());
}

static gboolean onAnimTick(GtkWidget*, GdkFrameClock*, gpointer userData) {
    auto* st = static_cast<LaunchpadState*>(userData);
    gint64 now = g_get_monotonic_time();
    double u = std::clamp(double(now - st->animStartUs) / std::max(1.0, st->animDurUs), 0.0, 1.0);
    if (u < 1.0 && st->cfg.animFpsLimit > 0 && st->animLastUs > 0) {
        gint64 minStepUs = 1000000LL / std::max(15, st->cfg.animFpsLimit);
        if ((now - st->animLastUs) < (minStepUs - 1200)) {
            return G_SOURCE_CONTINUE;
        }
    }
    st->animLastUs = now;
    double ease = 1.0 - std::pow(1.0 - u, 3.0);
    st->animT = st->animFrom + (st->animTo - st->animFrom) * ease;
    gtk_widget_set_opacity(st->rootOverlay, st->animT);
    if (u >= 1.0) {
        st->tickId = 0;
        if (st->closing) {
            st->isOpen = false;
            st->closing = false;
            closeGroupModal(st);
            gtk_layer_set_keyboard_mode(st->window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
            gtk_widget_set_visible(GTK_WIDGET(st->window), FALSE);
        }
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void startAnim(LaunchpadState* st, double toVal, double durMs, bool closing) {
    if (st->tickId) {
        gtk_widget_remove_tick_callback(st->rootOverlay, st->tickId);
        st->tickId = 0;
    }
    st->closing = closing;
    st->animFrom = st->animT;
    st->animTo = toVal;
    st->animDurUs = durMs * 1000.0;
    st->animStartUs = g_get_monotonic_time();
    st->animLastUs = 0;
    st->tickId = gtk_widget_add_tick_callback(st->rootOverlay, onAnimTick, st, nullptr);
}

static void closeLaunchpad(LaunchpadState* st) {
    if (!st->isOpen || st->closing) return;
    unlink((getRuntimeDir() + "/snowleopard-overlay-open").c_str());
    startAnim(st, 0.0, 110.0, true);
}

static void sendCloseToOtherOverlays() {
    std::string rt = getRuntimeDir();
    for (const char* sock : {"snowleopard-downloads-fan.sock", "snowleopard-mc.sock", "snowleopard-desktop.sock", "snowleopard-barmenu.sock"}) {
        std::string sp = rt + "/" + sock;
        int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
        if (fd < 0) continue;
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
        const char* msg = "close";
        sendto(fd, msg, 5, MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        close(fd);
    }
    for (const char* pidf : {"snowleopard-arch-menu.pid", "snowleopard-app-menu.pid",
                             "snowleopard-volume-popover.pid", "snowleopard-calendar-popover.pid"}) {
        std::ifstream in(rt + "/" + pidf);
        int pid = 0;
        if (in >> pid && pid > 1) kill(pid, SIGTERM);
    }
}

static void openLaunchpad(LaunchpadState* st) {
    sendCloseToOtherOverlays();
    std::string curStamp = computeDesktopDirsStamp();
    if (curStamp != st->appsStamp) {
        reloadIconsAndApps(st);
        rebuildGrid(st, "");
    }
    st->isOpen = true;
    st->closing = false;
    closeGroupModal(st);
    { std::ofstream f(getRuntimeDir() + "/snowleopard-overlay-open"); f << "launchpad\n"; }
    gtk_editable_set_text(GTK_EDITABLE(st->searchEntry), "");
    st->animT = 0.0;
    gtk_widget_set_opacity(st->rootOverlay, 0.0);
    gtk_layer_set_keyboard_mode(st->window, GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    gtk_widget_set_visible(GTK_WIDGET(st->window), TRUE);
    gtk_window_present(st->window);
    gtk_widget_grab_focus(GTK_WIDGET(st->searchEntry));
    startAnim(st, 1.0, 145.0, false);
}

static void pinAppToDock(const DesktopApp& app) {
    const char* home = std::getenv("HOME");
    if (!home) return;
    std::string cfgPath = std::string(home) + "/.config/hypr/dock.json";
    std::ifstream in(cfgPath);
    if (!in) return;
    std::string txt((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    if (txt.find("\"" + app.exec + "\"") != std::string::npos) return;
    auto arrEnd = txt.rfind(']');
    if (arrEnd == std::string::npos) return;
    std::ostringstream entry;
    entry << ",\n        {\n"
          << "            \"name\": \"" << jsonEscape(app.name) << "\",\n"
          << "            \"class\": \"" << jsonEscape(app.wmclass) << "\",\n"
          << "            \"icon\": \"" << jsonEscape(app.icon) << "\",\n"
          << "            \"exec\": \"" << jsonEscape(app.exec) << "\"\n"
          << "        }\n    ";
    txt.insert(arrEnd, entry.str());
    std::ofstream out(cfgPath);
    out << txt;
    out.close();
    // Notify Dock (avoid SIGUSR2 in unified shell mode so only Dock reloads)
#ifdef SNOWLEOPARD_SHELL_MODULE
    sl_dock_reload();
#else
    std::ifstream pidIn(getRuntimeDir() + "/snowleopard-dock.pid");
    pid_t dpid = 0;
    if (pidIn >> dpid && dpid > 0) kill(dpid, SIGUSR2);
#endif
}

static void removeAppFromAllGroups(LaunchpadState* st, const std::string& stem) {
    for (auto it = st->groups.begin(); it != st->groups.end(); ) {
        auto& v = it->apps;
        v.erase(std::remove(v.begin(), v.end(), stem), v.end());
        if (v.empty()) it = st->groups.erase(it);
        else ++it;
    }
}

static void addAppToGroup(LaunchpadState* st, const std::string& stem, int groupIdx) {
    if (groupIdx < 0 || groupIdx >= static_cast<int>(st->groups.size())) return;
    std::string gname = st->groups[groupIdx].name;
    removeAppFromAllGroups(st, stem);
    for (auto& g : st->groups) {
        if (g.name == gname) {
            g.apps.push_back(stem);
            break;
        }
    }
    saveGroups(st->groups);
    rebuildGrid(st, gtk_editable_get_text(GTK_EDITABLE(st->searchEntry)));
}

static std::string launchpadOrderPath() {
    const char* home = std::getenv("HOME");
    return std::string(home ? home : "") + "/.config/snowleopard/launchpad-order.json";
}

static void saveGridOrder(const std::vector<std::string>& order) {
    std::error_code ec;
    fs::create_directories(fs::path(launchpadOrderPath()).parent_path(), ec);
    std::ofstream out(launchpadOrderPath());
    if (!out) return;
    out << "[\n";
    for (size_t i = 0; i < order.size(); ++i) {
        out << "  \"" << jsonEscape(order[i]) << "\"" << (i + 1 < order.size() ? "," : "") << "\n";
    }
    out << "]\n";
}

static void syncGridOrder(LaunchpadState* st) {
    std::set<std::string> groupedStems;
    std::vector<std::string> validGroups;
    std::set<std::string> validGroupSet;
    for (const auto& g : st->groups) {
        bool hasAny = false;
        for (const auto& s : g.apps) {
            if (st->stemToIdx.count(s)) {
                groupedStems.insert(s);
                hasAny = true;
            }
        }
        if (hasAny) {
            std::string gk = "group:" + g.name;
            if (validGroupSet.insert(gk).second) validGroups.push_back(gk);
        }
    }

    std::vector<std::string> validApps;
    std::set<std::string> validAppSet;
    for (const auto& a : st->apps) {
        if (groupedStems.count(a.stem)) continue;
        std::string ak = "app:" + a.stem;
        if (validAppSet.insert(ak).second) validApps.push_back(ak);
    }

    bool hadAnyGroupInOrder = false;
    for (const auto& k : st->gridOrder) {
        if (k.rfind("group:", 0) == 0) { hadAnyGroupInOrder = true; break; }
    }

    std::vector<std::string> next;
    std::set<std::string> seen;

    if (!hadAnyGroupInOrder) {
        for (const auto& gk : validGroups) {
            if (seen.insert(gk).second) next.push_back(gk);
        }
    }
    for (const auto& k : st->gridOrder) {
        if ((validGroupSet.count(k) || validAppSet.count(k)) && seen.insert(k).second) {
            next.push_back(k);
        }
    }
    for (const auto& gk : validGroups) {
        if (seen.insert(gk).second) next.push_back(gk);
    }
    for (const auto& ak : validApps) {
        if (seen.insert(ak).second) next.push_back(ak);
    }
    st->gridOrder = std::move(next);
}

static void reorderGridEntry(LaunchpadState* st, const std::string& srcKey, const std::string& dstKey, bool after) {
    if (srcKey.empty() || dstKey.empty() || srcKey == dstKey) return;
    syncGridOrder(st);
    auto itSrc = std::find(st->gridOrder.begin(), st->gridOrder.end(), srcKey);
    auto itDst = std::find(st->gridOrder.begin(), st->gridOrder.end(), dstKey);
    if (itSrc == st->gridOrder.end() || itDst == st->gridOrder.end()) return;
    size_t srcIdx = static_cast<size_t>(std::distance(st->gridOrder.begin(), itSrc));
    size_t dstIdx = static_cast<size_t>(std::distance(st->gridOrder.begin(), itDst));
    if (srcIdx == dstIdx) return;

    std::string moved = std::move(st->gridOrder[srcIdx]);
    st->gridOrder.erase(st->gridOrder.begin() + static_cast<long>(srcIdx));
    if (srcIdx < dstIdx) dstIdx -= 1;
    size_t insertPos = after ? std::min(st->gridOrder.size(), dstIdx + 1) : dstIdx;
    st->gridOrder.insert(st->gridOrder.begin() + static_cast<long>(insertPos), std::move(moved));

    saveGridOrder(st->gridOrder);
    rebuildGrid(st, gtk_editable_get_text(GTK_EDITABLE(st->searchEntry)));
}

static void createGroupWith(LaunchpadState* st, const std::string& stemA, const std::string& stemB) {
    syncGridOrder(st);
    std::string targetKey = "app:" + stemA;
    auto itPos = std::find(st->gridOrder.begin(), st->gridOrder.end(), targetKey);
    size_t insertAt = (itPos != st->gridOrder.end())
        ? static_cast<size_t>(std::distance(st->gridOrder.begin(), itPos))
        : st->gridOrder.size();

    removeAppFromAllGroups(st, stemA);
    if (!stemB.empty() && stemB != stemA) removeAppFromAllGroups(st, stemB);
    AppGroup g;
    std::string baseName = st->cfg.isPt ? "Nova Pasta" : "New Folder";
    std::string cand = baseName;
    int suffix = 2;
    auto nameExists = [&](const std::string& nm) {
        for (const auto& ex : st->groups) if (ex.name == nm) return true;
        return false;
    };
    while (nameExists(cand)) cand = baseName + " " + std::to_string(suffix++);
    g.name = cand;
    g.apps.push_back(stemA);
    if (!stemB.empty() && stemB != stemA) g.apps.push_back(stemB);
    st->groups.push_back(g);

    std::string gk = "group:" + g.name;
    st->gridOrder.insert(st->gridOrder.begin() + static_cast<long>(std::min(insertAt, st->gridOrder.size())), gk);
    syncGridOrder(st);
    saveGroups(st->groups);
    saveGridOrder(st->gridOrder);
    rebuildGrid(st, gtk_editable_get_text(GTK_EDITABLE(st->searchEntry)));
}

static void reorderAppInLaunchpad(LaunchpadState* st, const std::string& srcStem, const std::string& dstStem, bool after) {
    reorderGridEntry(st, "app:" + srcStem, "app:" + dstStem, after);
}

static void sortLaunchpadAlphabetically(LaunchpadState* st) {
    std::error_code ec;
    fs::remove(launchpadOrderPath(), ec);
    st->gridOrder.clear();
    std::sort(st->apps.begin(), st->apps.end(), [](const DesktopApp& a, const DesktopApp& b) {
        return toLower(a.name) < toLower(b.name);
    });
    st->stemToIdx.clear();
    for (size_t i = 0; i < st->apps.size(); ++i) {
        st->stemToIdx[st->apps[i].stem] = i;
    }
    rebuildGrid(st, gtk_editable_get_text(GTK_EDITABLE(st->searchEntry)));
}

static void showAppContextMenu(LaunchpadState* st, GtkWidget* anchor, size_t appIdx, int inGroupIdx) {
    const DesktopApp& app = st->apps[appIdx];
    GtkWidget* pop = gtk_popover_new();
    gtk_widget_add_css_class(pop, "lp-popover");
    gtk_widget_set_parent(pop, anchor);
    gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_TOP);
    gtk_popover_set_offset(GTK_POPOVER(pop), 0, -6);

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    auto addBtn = [&](const std::string& lbl, std::function<void()> cb) {
        GtkWidget* b = gtk_button_new_with_label(lbl.c_str());
        gtk_widget_add_css_class(b, "lp-ctx-btn");
        gtk_widget_set_can_focus(b, FALSE);
        struct CbWrap { std::function<void()> fn; GtkWidget* pop; };
        auto* cw = new CbWrap{std::move(cb), pop};
        g_signal_connect_data(
            b, "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                auto* w = static_cast<CbWrap*>(d);
                gtk_popover_popdown(GTK_POPOVER(w->pop));
                w->fn();
            }),
            cw,
            +[](gpointer d, GClosure*) { delete static_cast<CbWrap*>(d); },
            static_cast<GConnectFlags>(0));
        gtk_box_append(GTK_BOX(box), b);
    };

    addBtn(st->cfg.isPt ? "Abrir" : "Open", [st, app]() {
        closeLaunchpad(st);
        launchApp(app);
    });
    addBtn(st->cfg.isPt ? "Fixar na Dock" : "Pin to Dock", [app]() {
        pinAppToDock(app);
    });
    if (inGroupIdx >= 0) {
        addBtn(st->cfg.isPt ? "Remover do Grupo" : "Remove from Group", [st, stem = app.stem, inGroupIdx]() {
            removeAppFromAllGroups(st, stem);
            saveGroups(st->groups);
            if (inGroupIdx < static_cast<int>(st->groups.size())) openGroupModal(st, inGroupIdx, nullptr, false);
            else closeGroupModal(st, true);
            rebuildGrid(st, gtk_editable_get_text(GTK_EDITABLE(st->searchEntry)));
        });
    } else {
        addBtn(st->cfg.isPt ? "Criar Novo Grupo" : "Create New Group", [st, stem = app.stem]() {
            createGroupWith(st, stem, "");
        });
        for (size_t gi = 0; gi < st->groups.size(); ++gi) {
            std::string lbl = (st->cfg.isPt ? "Mover para \"" : "Move to \"") + st->groups[gi].name + "\"";
            addBtn(lbl, [st, stem = app.stem, gi]() {
                addAppToGroup(st, stem, static_cast<int>(gi));
            });
        }
        addBtn(st->cfg.isPt ? "Mover para a Esquerda" : "Move Left", [st, stem = app.stem]() {
            auto it = st->stemToIdx.find(stem);
            if (it != st->stemToIdx.end() && it->second > 0) {
                reorderAppInLaunchpad(st, stem, st->apps[it->second - 1].stem, false);
            }
        });
        addBtn(st->cfg.isPt ? "Mover para a Direita" : "Move Right", [st, stem = app.stem]() {
            auto it = st->stemToIdx.find(stem);
            if (it != st->stemToIdx.end() && it->second + 1 < st->apps.size()) {
                reorderAppInLaunchpad(st, stem, st->apps[it->second + 1].stem, true);
            }
        });
        addBtn(st->cfg.isPt ? "Reorganizar em Ordem Alfabética" : "Sort Alphabetically", [st]() {
            sortLaunchpadAlphabetically(st);
        });
    }

    gtk_popover_set_child(GTK_POPOVER(pop), box);
    if (st->window) gtk_widget_add_css_class(GTK_WIDGET(st->window), "lp-menu-open");
    g_signal_connect(pop, "closed", G_CALLBACK(+[](GtkPopover* p, gpointer d) {
        auto* s = static_cast<LaunchpadState*>(d);
        if (s && s->window) gtk_widget_remove_css_class(GTK_WIDGET(s->window), "lp-menu-open");
        gtk_widget_unparent(GTK_WIDGET(p));
    }), st);
    gtk_popover_popup(GTK_POPOVER(pop));
}

static GtkWidget* makeAppTile(LaunchpadState* st, size_t appIdx, int inGroupIdx) {
    const DesktopApp& app = st->apps[appIdx];
    GtkWidget* btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "lp-app-btn");
    gtk_widget_set_can_focus(btn, FALSE);

    GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_halign(vbox, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(vbox, GTK_ALIGN_CENTER);

    GtkWidget* img = app.texture
        ? gtk_image_new_from_paintable(GDK_PAINTABLE(app.texture))
        : gtk_image_new_from_icon_name(app.icon.c_str());
    gtk_image_set_pixel_size(GTK_IMAGE(img), 68);
    gtk_box_append(GTK_BOX(vbox), img);

    GtkWidget* lbl = gtk_label_new(app.name.c_str());
    gtk_widget_add_css_class(lbl, "lp-app-lbl");
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl), 14);
    gtk_box_append(GTK_BOX(vbox), lbl);
    gtk_button_set_child(GTK_BUTTON(btn), vbox);

    struct ClickCtx { LaunchpadState* st; size_t idx; int grp; };
    auto* cc = new ClickCtx{st, appIdx, inGroupIdx};
    g_signal_connect_data(
        btn, "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer d) {
            auto* c = static_cast<ClickCtx*>(d);
            DesktopApp chosen = c->st->apps[c->idx];
            closeLaunchpad(c->st);
            launchApp(chosen);
        }),
        cc,
        +[](gpointer d, GClosure*) { delete static_cast<ClickCtx*>(d); },
        static_cast<GConnectFlags>(0));

    // Right-click menu
    GtkGesture* rc = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rc), 3);
    auto* rcCtx = new ClickCtx{st, appIdx, inGroupIdx};
    g_signal_connect_data(
        rc, "pressed",
        G_CALLBACK(+[](GtkGestureClick* g, int, double, double, gpointer d) {
            auto* c = static_cast<ClickCtx*>(d);
            GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
            showAppContextMenu(c->st, w, c->idx, c->grp);
        }),
        rcCtx,
        +[](gpointer d, GClosure*) { delete static_cast<ClickCtx*>(d); },
        static_cast<GConnectFlags>(0));
    gtk_widget_add_controller(btn, GTK_EVENT_CONTROLLER(rc));

    // DragSource (Drag-to-Dock via SL_APP_PIN:{...} AND Drag-onto-App/Group to reorder or create Group!)
    GtkDragSource* ds = gtk_drag_source_new();
    gtk_drag_source_set_actions(ds, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE));
    auto* dCtx = new ClickCtx{st, appIdx, inGroupIdx};
    g_signal_connect_data(
        ds, "prepare",
        G_CALLBACK(+[](GtkDragSource*, double, double, gpointer d) -> GdkContentProvider* {
            auto* c = static_cast<ClickCtx*>(d);
            const auto& a = c->st->apps[c->idx];
            std::ostringstream payload;
            payload << "SL_APP_PIN:{\"stem\":\"" << jsonEscape(a.stem)
                    << "\",\"name\":\"" << jsonEscape(a.name)
                    << "\",\"class\":\"" << jsonEscape(a.wmclass)
                    << "\",\"icon\":\"" << jsonEscape(a.icon)
                    << "\",\"exec\":\"" << jsonEscape(a.exec) << "\"}";
            std::string s = payload.str();
            GValue val = G_VALUE_INIT;
            g_value_init(&val, G_TYPE_STRING);
            g_value_set_string(&val, s.c_str());
            GdkContentProvider* cp = gdk_content_provider_new_for_value(&val);
            g_value_unset(&val);
            return cp;
        }),
        dCtx,
        +[](gpointer d, GClosure*) { delete static_cast<ClickCtx*>(d); },
        static_cast<GConnectFlags>(0));
    auto* dbCtx = new ClickCtx{st, appIdx, inGroupIdx};
    g_signal_connect_data(
        ds, "drag-begin",
        G_CALLBACK(+[](GtkDragSource* s, GdkDrag*, gpointer d) {
            auto* c = static_cast<ClickCtx*>(d);
            const auto& a = c->st->apps[c->idx];
            c->st->draggingKind = 1;
            c->st->draggingFromGroup = c->grp;
            c->st->draggingKey = "app:" + a.stem;
            if (a.texture) gtk_drag_source_set_icon(s, GDK_PAINTABLE(a.texture), 34, 34);
        }),
        dbCtx,
        +[](gpointer d, GClosure*) { delete static_cast<ClickCtx*>(d); },
        static_cast<GConnectFlags>(0));
    g_signal_connect(ds, "drag-end", G_CALLBACK(+[](GtkDragSource*, GdkDrag*, gboolean, gpointer d) {
        auto* s = static_cast<LaunchpadState*>(d);
        s->draggingKind = 0;
        s->draggingFromGroup = -1;
        s->draggingKey.clear();
    }), st);
    gtk_widget_add_controller(btn, GTK_EVENT_CONTROLLER(ds));

    auto clearDropPreview = [](GtkWidget* w) {
        if (!w) return;
        gtk_widget_remove_css_class(w, "lp-drop-before");
        gtk_widget_remove_css_class(w, "lp-drop-after");
        gtk_widget_remove_css_class(w, "lp-drop-merge");
    };

    // DropTarget on main-grid app tiles -> preview reorder (left/right) vs merge into group (center)
    if (inGroupIdx < 0) {
        GtkDropTarget* dt = gtk_drop_target_new(G_TYPE_STRING, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE));
        auto* dtCtx = new ClickCtx{st, appIdx, inGroupIdx};
        auto* motCtx = new ClickCtx{st, appIdx, inGroupIdx};
        g_signal_connect_data(
            dt, "motion",
            G_CALLBACK(+[](GtkDropTarget* self, double x, double, gpointer d) -> GdkDragAction {
                auto* c = static_cast<ClickCtx*>(d);
                GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(self));
                if (!w) return static_cast<GdkDragAction>(0);
                std::string myKey = "app:" + c->st->apps[c->idx].stem;
                gtk_widget_remove_css_class(w, "lp-drop-before");
                gtk_widget_remove_css_class(w, "lp-drop-after");
                gtk_widget_remove_css_class(w, "lp-drop-merge");
                if (c->st->draggingKey == myKey) return static_cast<GdkDragAction>(0);
                int width = gtk_widget_get_width(w);
                if (c->st->draggingKind == 2) {
                    gtk_widget_add_css_class(w, (x <= width * 0.5) ? "lp-drop-before" : "lp-drop-after");
                } else if (width > 0 && x < width * 0.28) {
                    gtk_widget_add_css_class(w, "lp-drop-before");
                } else if (width > 0 && x > width * 0.72) {
                    gtk_widget_add_css_class(w, "lp-drop-after");
                } else {
                    gtk_widget_add_css_class(w, "lp-drop-merge");
                }
                return GDK_ACTION_MOVE;
            }),
            motCtx,
            +[](gpointer d, GClosure*) { delete static_cast<ClickCtx*>(d); },
            static_cast<GConnectFlags>(0));
        g_signal_connect(dt, "leave", G_CALLBACK(+[](GtkDropTarget* self, gpointer) {
            GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(self));
            if (!w) return;
            gtk_widget_remove_css_class(w, "lp-drop-before");
            gtk_widget_remove_css_class(w, "lp-drop-after");
            gtk_widget_remove_css_class(w, "lp-drop-merge");
        }), nullptr);
        g_signal_connect_data(
            dt, "drop",
            G_CALLBACK(+[](GtkDropTarget* self, const GValue* v, double x, double, gpointer d) -> gboolean {
                auto* c = static_cast<ClickCtx*>(d);
                GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(self));
                if (w) {
                    gtk_widget_remove_css_class(w, "lp-drop-before");
                    gtk_widget_remove_css_class(w, "lp-drop-after");
                    gtk_widget_remove_css_class(w, "lp-drop-merge");
                }
                if (!G_VALUE_HOLDS_STRING(v)) return FALSE;
                std::string s = g_value_get_string(v);
                std::string targetStem = c->st->apps[c->idx].stem;
                int width = w ? gtk_widget_get_width(w) : 100;

                if (s.rfind("SL_GROUP_IDX:", 0) == 0) {
                    int fromIdx = -1;
                    try { fromIdx = std::stoi(s.substr(13)); } catch (...) { return FALSE; }
                    if (fromIdx < 0 || fromIdx >= static_cast<int>(c->st->groups.size())) return FALSE;
                    std::string srcKey = "group:" + c->st->groups[fromIdx].name;
                    reorderGridEntry(c->st, srcKey, "app:" + targetStem, x > width * 0.5);
                    return TRUE;
                }

                std::string stem;
                bool forceReorder = false;
                if (s.rfind("SL_LP_REORDER:", 0) == 0) {
                    stem = s.substr(14);
                    forceReorder = true;
                } else if (s.rfind("SL_APP_PIN:", 0) == 0) {
                    stem = extractJsonStr(s, "stem", "");
                } else {
                    return FALSE;
                }
                if (stem.empty() || stem == targetStem) return FALSE;
                if (forceReorder || (width > 0 && (x < width * 0.28 || x > width * 0.72))) {
                    reorderGridEntry(c->st, "app:" + stem, "app:" + targetStem, x > width * 0.5);
                } else {
                    createGroupWith(c->st, targetStem, stem);
                }
                return TRUE;
            }),
            dtCtx,
            +[](gpointer d, GClosure*) { delete static_cast<ClickCtx*>(d); },
            static_cast<GConnectFlags>(0));
        gtk_widget_add_controller(btn, GTK_EVENT_CONTROLLER(dt));
    }
    (void)clearDropPreview;

    return btn;
}

static GtkWidget* makeGroupTile(LaunchpadState* st, int groupIdx) {
    const auto& g = st->groups[groupIdx];
    GtkWidget* btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "lp-app-btn");
    gtk_widget_set_can_focus(btn, FALSE);

    GtkWidget* vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_halign(vbox, GTK_ALIGN_CENTER);

    GtkWidget* plate = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    gtk_widget_add_css_class(plate, "lp-group-plate");
    gtk_widget_set_halign(plate, GTK_ALIGN_CENTER);

    GtkWidget* miniGrid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(miniGrid), 3);
    gtk_grid_set_column_spacing(GTK_GRID(miniGrid), 3);
    gtk_widget_set_halign(miniGrid, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(miniGrid, GTK_ALIGN_CENTER);

    int shown = 0;
    for (const auto& stem : g.apps) {
        auto it = st->stemToIdx.find(stem);
        if (it == st->stemToIdx.end()) continue;
        const auto& a = st->apps[it->second];
        GtkWidget* mi = a.texture
            ? gtk_image_new_from_paintable(GDK_PAINTABLE(a.texture))
            : gtk_image_new_from_icon_name(a.icon.c_str());
        gtk_image_set_pixel_size(GTK_IMAGE(mi), 20);
        gtk_grid_attach(GTK_GRID(miniGrid), mi, shown % 2, shown / 2, 1, 1);
        if (++shown >= 4) break;
    }
    gtk_box_append(GTK_BOX(plate), miniGrid);
    gtk_box_append(GTK_BOX(vbox), plate);

    GtkWidget* lbl = gtk_label_new(g.name.c_str());
    gtk_widget_add_css_class(lbl, "lp-app-lbl");
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl), 14);
    gtk_box_append(GTK_BOX(vbox), lbl);
    gtk_button_set_child(GTK_BUTTON(btn), vbox);

    struct GrpClickCtx { LaunchpadState* st; int idx; GtkWidget* plate; };
    auto* gclick = new GrpClickCtx{st, groupIdx, plate};
    g_signal_connect_data(
        btn, "clicked",
        G_CALLBACK(+[](GtkButton*, gpointer d) {
            auto* c = static_cast<GrpClickCtx*>(d);
            openGroupModal(c->st, c->idx, c->plate, true);
        }),
        gclick,
        +[](gpointer d, GClosure*) { delete static_cast<GrpClickCtx*>(d); },
        static_cast<GConnectFlags>(0));

    struct GrpCtx { LaunchpadState* st; int idx; GtkWidget* plate; };

    // DragSource to reorder groups with live thumbnail of the group plate
    GtkDragSource* ds = gtk_drag_source_new();
    gtk_drag_source_set_actions(ds, static_cast<GdkDragAction>(GDK_ACTION_MOVE | GDK_ACTION_COPY));
    auto* dsc = new GrpCtx{st, groupIdx, plate};
    g_signal_connect_data(
        ds, "prepare",
        G_CALLBACK(+[](GtkDragSource*, double, double, gpointer d) -> GdkContentProvider* {
            auto* c = static_cast<GrpCtx*>(d);
            std::string s = "SL_GROUP_IDX:" + std::to_string(c->idx);
            GValue val = G_VALUE_INIT;
            g_value_init(&val, G_TYPE_STRING);
            g_value_set_string(&val, s.c_str());
            GdkContentProvider* cp = gdk_content_provider_new_for_value(&val);
            g_value_unset(&val);
            return cp;
        }),
        dsc,
        +[](gpointer d, GClosure*) { delete static_cast<GrpCtx*>(d); },
        static_cast<GConnectFlags>(0));
    auto* dbGrp = new GrpCtx{st, groupIdx, plate};
    g_signal_connect_data(
        ds, "drag-begin",
        G_CALLBACK(+[](GtkDragSource* s, GdkDrag*, gpointer d) {
            auto* c = static_cast<GrpCtx*>(d);
            c->st->draggingKind = 2;
            if (c->idx >= 0 && c->idx < static_cast<int>(c->st->groups.size())) {
                c->st->draggingKey = "group:" + c->st->groups[c->idx].name;
            }
            if (c->plate) {
                GdkPaintable* paint = gtk_widget_paintable_new(c->plate);
                if (paint) {
                    gtk_drag_source_set_icon(s, paint, 29, 29);
                    g_object_unref(paint);
                }
            }
        }),
        dbGrp,
        +[](gpointer d, GClosure*) { delete static_cast<GrpCtx*>(d); },
        static_cast<GConnectFlags>(0));
    g_signal_connect(ds, "drag-end", G_CALLBACK(+[](GtkDragSource*, GdkDrag*, gboolean, gpointer d) {
        auto* s = static_cast<LaunchpadState*>(d);
        s->draggingKind = 0;
        s->draggingKey.clear();
    }), st);
    gtk_widget_add_controller(btn, GTK_EVENT_CONTROLLER(ds));

    GtkDropTarget* dt = gtk_drop_target_new(G_TYPE_STRING, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE));
    auto* motGrp = new GrpCtx{st, groupIdx, plate};
    g_signal_connect_data(
        dt, "motion",
        G_CALLBACK(+[](GtkDropTarget* self, double x, double, gpointer d) -> GdkDragAction {
            auto* c = static_cast<GrpCtx*>(d);
            GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(self));
            if (!w || c->idx < 0 || c->idx >= static_cast<int>(c->st->groups.size())) return static_cast<GdkDragAction>(0);
            std::string myKey = "group:" + c->st->groups[c->idx].name;
            gtk_widget_remove_css_class(w, "lp-drop-before");
            gtk_widget_remove_css_class(w, "lp-drop-after");
            gtk_widget_remove_css_class(w, "lp-drop-merge");
            if (c->st->draggingKey == myKey) return static_cast<GdkDragAction>(0);
            int width = gtk_widget_get_width(w);
            if (c->st->draggingKind == 2) {
                gtk_widget_add_css_class(w, (x <= width * 0.5) ? "lp-drop-before" : "lp-drop-after");
            } else if (width > 0 && x < width * 0.28) {
                gtk_widget_add_css_class(w, "lp-drop-before");
            } else if (width > 0 && x > width * 0.72) {
                gtk_widget_add_css_class(w, "lp-drop-after");
            } else {
                gtk_widget_add_css_class(w, "lp-drop-merge");
            }
            return GDK_ACTION_MOVE;
        }),
        motGrp,
        +[](gpointer d, GClosure*) { delete static_cast<GrpCtx*>(d); },
        static_cast<GConnectFlags>(0));
    g_signal_connect(dt, "leave", G_CALLBACK(+[](GtkDropTarget* self, gpointer) {
        GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(self));
        if (!w) return;
        gtk_widget_remove_css_class(w, "lp-drop-before");
        gtk_widget_remove_css_class(w, "lp-drop-after");
        gtk_widget_remove_css_class(w, "lp-drop-merge");
    }), nullptr);
    auto* dtc = new GrpCtx{st, groupIdx, plate};
    g_signal_connect_data(
        dt, "drop",
        G_CALLBACK(+[](GtkDropTarget* self, const GValue* v, double x, double, gpointer d) -> gboolean {
            auto* c = static_cast<GrpCtx*>(d);
            GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(self));
            if (w) {
                gtk_widget_remove_css_class(w, "lp-drop-before");
                gtk_widget_remove_css_class(w, "lp-drop-after");
                gtk_widget_remove_css_class(w, "lp-drop-merge");
            }
            if (!G_VALUE_HOLDS_STRING(v) || c->idx < 0 || c->idx >= static_cast<int>(c->st->groups.size())) return FALSE;
            std::string s = g_value_get_string(v);
            std::string targetKey = "group:" + c->st->groups[c->idx].name;
            int width = w ? gtk_widget_get_width(w) : 100;

            if (s.rfind("SL_GROUP_IDX:", 0) == 0) {
                int fromIdx = -1;
                try { fromIdx = std::stoi(s.substr(13)); } catch (...) { return FALSE; }
                int n = static_cast<int>(c->st->groups.size());
                if (fromIdx < 0 || fromIdx >= n || fromIdx == c->idx) return FALSE;
                std::string srcKey = "group:" + c->st->groups[fromIdx].name;
                reorderGridEntry(c->st, srcKey, targetKey, x > width * 0.5);
                return TRUE;
            }
            if (s.rfind("SL_APP_PIN:", 0) != 0) return FALSE;
            std::string stem = extractJsonStr(s, "stem", "");
            if (stem.empty()) return FALSE;
            if (width > 0 && (x < width * 0.28 || x > width * 0.72)) {
                reorderGridEntry(c->st, "app:" + stem, targetKey, x > width * 0.5);
            } else {
                addAppToGroup(c->st, stem, c->idx);
            }
            return TRUE;
        }),
        dtc,
        +[](gpointer d, GClosure*) { delete static_cast<GrpCtx*>(d); },
        static_cast<GConnectFlags>(0));
    gtk_widget_add_controller(btn, GTK_EVENT_CONTROLLER(dt));

    return btn;
}

static void destroyGroupModalImmediate(LaunchpadState* st) {
    if (st->modalAnimTickId && st->modalBg) {
        gtk_widget_remove_tick_callback(st->modalBg, st->modalAnimTickId);
    }
    st->modalAnimTickId = 0;
    st->modalAnimT = 0.0;
    st->modalAnimLastUs = 0;
    st->modalClosing = false;
    st->openGroupIdx = -1;
    if (st->backdrop) {
        gtk_widget_remove_css_class(st->backdrop, "lp-backdrop-dimmed");
    }
    if (st->modalBg) {
        gtk_overlay_remove_overlay(GTK_OVERLAY(st->rootOverlay), st->modalBg);
        st->modalBg = nullptr;
        st->modalCard = nullptr;
    }
}

static gboolean onModalAnimTick(GtkWidget*, GdkFrameClock*, gpointer d) {
    auto* st = static_cast<LaunchpadState*>(d);
    if (!st->modalBg || !st->modalCard) {
        st->modalAnimTickId = 0;
        return G_SOURCE_REMOVE;
    }
    gint64 now = g_get_monotonic_time();
    double u = std::clamp(double(now - st->modalAnimStartUs) / std::max(1.0, st->modalAnimDurUs), 0.0, 1.0);
    if (u < 1.0 && st->cfg.animFpsLimit > 0 && st->modalAnimLastUs > 0) {
        gint64 minStepUs = 1000000LL / std::max(15, st->cfg.animFpsLimit);
        if ((now - st->modalAnimLastUs) < (minStepUs - 1200)) {
            return G_SOURCE_CONTINUE;
        }
    }
    st->modalAnimLastUs = now;
    double ease = 1.0 - std::pow(1.0 - u, 3.0);
    st->modalAnimT = st->modalAnimFrom + (st->modalAnimTo - st->modalAnimFrom) * ease;
    gtk_widget_set_opacity(st->modalBg, std::clamp(st->modalAnimT, 0.0, 1.0));
    int yOff = static_cast<int>(std::round((1.0 - st->modalAnimT) * 18.0));
    gtk_widget_set_margin_top(st->modalCard, yOff);

    if (u >= 1.0) {
        st->modalAnimTickId = 0;
        if (st->modalClosing) {
            destroyGroupModalImmediate(st);
        }
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void startModalAnim(LaunchpadState* st, double toVal, double durMs) {
    if (!st->modalBg || !st->modalCard) return;
    if (st->modalAnimTickId) {
        gtk_widget_remove_tick_callback(st->modalBg, st->modalAnimTickId);
        st->modalAnimTickId = 0;
    }
    st->modalAnimFrom = st->modalAnimT;
    st->modalAnimTo = toVal;
    st->modalAnimDurUs = std::max(1.0, durMs * 1000.0);
    st->modalAnimStartUs = g_get_monotonic_time();
    st->modalAnimLastUs = 0;
    st->modalAnimTickId = gtk_widget_add_tick_callback(st->modalBg, onModalAnimTick, st, nullptr);
}

static void closeGroupModal(LaunchpadState* st, bool animate) {
    if (!st->modalBg) {
        st->openGroupIdx = -1;
        st->modalClosing = false;
        if (st->backdrop) gtk_widget_remove_css_class(st->backdrop, "lp-backdrop-dimmed");
        return;
    }
    if (!animate) {
        destroyGroupModalImmediate(st);
        return;
    }
    if (st->modalClosing) return;
    st->modalClosing = true;
    st->openGroupIdx = -1;
    gtk_widget_set_can_target(st->modalBg, FALSE);

    if (st->backdrop) {
        gtk_widget_remove_css_class(st->backdrop, "lp-backdrop-dimmed");
    }
    startModalAnim(st, 0.0, 130.0);
}

static void openGroupModal(LaunchpadState* st, int groupIdx, GtkWidget* /*originWidget*/, bool animate) {
    destroyGroupModalImmediate(st);
    if (groupIdx < 0 || groupIdx >= static_cast<int>(st->groups.size())) return;
    st->openGroupIdx = groupIdx;

    GtkWidget* mbg = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(mbg, "lp-modal-bg");
    gtk_widget_set_hexpand(mbg, TRUE);
    gtk_widget_set_vexpand(mbg, TRUE);
    gtk_widget_set_halign(mbg, GTK_ALIGN_FILL);
    gtk_widget_set_valign(mbg, GTK_ALIGN_FILL);

    GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
    gtk_widget_add_css_class(card, "lp-group-modal");
    gtk_widget_set_halign(card, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(card, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand(card, TRUE);

    GtkWidget* titleEntry = gtk_entry_new();
    gtk_widget_add_css_class(titleEntry, "lp-group-title");
    gtk_editable_set_text(GTK_EDITABLE(titleEntry), st->groups[groupIdx].name.c_str());
    gtk_entry_set_alignment(GTK_ENTRY(titleEntry), 0.5f);
    struct RenameCtx { LaunchpadState* st; int idx; };
    auto* rc = new RenameCtx{st, groupIdx};
    g_signal_connect_data(
        titleEntry, "changed",
        G_CALLBACK(+[](GtkEditable* ed, gpointer d) {
            auto* c = static_cast<RenameCtx*>(d);
            const char* t = gtk_editable_get_text(ed);
            if (t && *t && c->idx >= 0 && c->idx < static_cast<int>(c->st->groups.size())) {
                std::string oldKey = "group:" + c->st->groups[c->idx].name;
                std::string newKey = std::string("group:") + t;
                c->st->groups[c->idx].name = t;
                for (auto& k : c->st->gridOrder) {
                    if (k == oldKey) { k = newKey; break; }
                }
                saveGroups(c->st->groups);
                saveGridOrder(c->st->gridOrder);
                rebuildGrid(c->st, gtk_editable_get_text(GTK_EDITABLE(c->st->searchEntry)));
            }
        }),
        rc,
        +[](gpointer d, GClosure*) { delete static_cast<RenameCtx*>(d); },
        static_cast<GConnectFlags>(0));
    gtk_box_append(GTK_BOX(card), titleEntry);

    GtkWidget* fb = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(fb), GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(fb), 4);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(fb), TRUE);
    for (const auto& stem : st->groups[groupIdx].apps) {
        auto it = st->stemToIdx.find(stem);
        if (it == st->stemToIdx.end()) continue;
        gtk_flow_box_append(GTK_FLOW_BOX(fb), makeAppTile(st, it->second, groupIdx));
    }
    gtk_box_append(GTK_BOX(card), fb);
    gtk_box_append(GTK_BOX(mbg), card);

    struct ModalClick { LaunchpadState* st; GtkWidget* card; };
    GtkGesture* mc = gtk_gesture_click_new();
    auto* mctx = new ModalClick{st, card};
    g_signal_connect_data(
        mc, "pressed",
        G_CALLBACK(+[](GtkGestureClick* g, int, double x, double y, gpointer d) {
            auto* c = static_cast<ModalClick*>(d);
            if (c->st->modalClosing) return;
            GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
            GtkWidget* picked = gtk_widget_pick(w, x, y, GTK_PICK_DEFAULT);
            bool inside = (picked == c->card) || (picked && gtk_widget_is_ancestor(picked, c->card));
            if (!inside) {
                gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
                closeGroupModal(c->st, true);
            }
        }),
        mctx,
        +[](gpointer d, GClosure*) { delete static_cast<ModalClick*>(d); },
        static_cast<GConnectFlags>(0));
    gtk_widget_add_controller(mbg, GTK_EVENT_CONTROLLER(mc));

    // Arrastar um app de dentro do grupo para fora do card remove o app do grupo
    GtkDropTarget* mdt = gtk_drop_target_new(G_TYPE_STRING, static_cast<GdkDragAction>(GDK_ACTION_MOVE | GDK_ACTION_COPY));
    auto* mMotCtx = new ModalClick{st, card};
    g_signal_connect_data(
        mdt, "motion",
        G_CALLBACK(+[](GtkDropTarget* self, double x, double y, gpointer d) -> GdkDragAction {
            auto* c = static_cast<ModalClick*>(d);
            if (c->st->draggingFromGroup < 0) return static_cast<GdkDragAction>(0);
            GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(self));
            graphene_rect_t bounds{};
            if (w && c->card && gtk_widget_compute_bounds(c->card, w, &bounds)) {
                bool inside = (x >= bounds.origin.x && x <= bounds.origin.x + bounds.size.width &&
                               y >= bounds.origin.y && y <= bounds.origin.y + bounds.size.height);
                if (inside) return static_cast<GdkDragAction>(0);
            }
            return GDK_ACTION_MOVE;
        }),
        mMotCtx,
        +[](gpointer d, GClosure*) { delete static_cast<ModalClick*>(d); },
        static_cast<GConnectFlags>(0));
    auto* mDropCtx = new ModalClick{st, card};
    g_signal_connect_data(
        mdt, "drop",
        G_CALLBACK(+[](GtkDropTarget* self, const GValue* v, double x, double y, gpointer d) -> gboolean {
            auto* c = static_cast<ModalClick*>(d);
            if (!G_VALUE_HOLDS_STRING(v) || c->st->openGroupIdx < 0) return FALSE;
            GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(self));
            graphene_rect_t bounds{};
            if (w && c->card && gtk_widget_compute_bounds(c->card, w, &bounds)) {
                bool inside = (x >= bounds.origin.x && x <= bounds.origin.x + bounds.size.width &&
                               y >= bounds.origin.y && y <= bounds.origin.y + bounds.size.height);
                if (inside) return FALSE;
            }
            std::string s = g_value_get_string(v);
            if (s.rfind("SL_APP_PIN:", 0) != 0) return FALSE;
            std::string stem = extractJsonStr(s, "stem", "");
            if (stem.empty()) return FALSE;
            int gIdx = c->st->openGroupIdx;
            std::string groupKey = (gIdx >= 0 && gIdx < static_cast<int>(c->st->groups.size()))
                ? ("group:" + c->st->groups[gIdx].name) : "";
            removeAppFromAllGroups(c->st, stem);
            saveGroups(c->st->groups);
            // Coloca o app solto logo após o grupo na grade principal
            syncGridOrder(c->st);
            if (!groupKey.empty()) {
                auto itG = std::find(c->st->gridOrder.begin(), c->st->gridOrder.end(), groupKey);
                auto itA = std::find(c->st->gridOrder.begin(), c->st->gridOrder.end(), "app:" + stem);
                if (itG != c->st->gridOrder.end() && itA != c->st->gridOrder.end()) {
                    reorderGridEntry(c->st, "app:" + stem, groupKey, true);
                } else {
                    saveGridOrder(c->st->gridOrder);
                }
            } else {
                saveGridOrder(c->st->gridOrder);
            }
            c->st->draggingKind = 0;
            c->st->draggingFromGroup = -1;
            c->st->draggingKey.clear();
            if (gIdx < static_cast<int>(c->st->groups.size())) {
                openGroupModal(c->st, gIdx, nullptr, false);
            } else {
                closeGroupModal(c->st, true);
            }
            rebuildGrid(c->st, gtk_editable_get_text(GTK_EDITABLE(c->st->searchEntry)));
            return TRUE;
        }),
        mDropCtx,
        +[](gpointer d, GClosure*) { delete static_cast<ModalClick*>(d); },
        static_cast<GConnectFlags>(0));
    gtk_widget_add_controller(mbg, GTK_EVENT_CONTROLLER(mdt));

    st->modalBg = mbg;
    st->modalCard = card;

    if (animate) {
        st->modalAnimT = 0.0;
        gtk_widget_set_opacity(mbg, 0.0);
        gtk_widget_set_margin_top(card, 18);
        if (st->backdrop) gtk_widget_add_css_class(st->backdrop, "lp-backdrop-dimmed");
        gtk_overlay_add_overlay(GTK_OVERLAY(st->rootOverlay), mbg);
        startModalAnim(st, 1.0, 160.0);
    } else {
        st->modalAnimT = 1.0;
        gtk_widget_set_opacity(mbg, 1.0);
        gtk_widget_set_margin_top(card, 0);
        if (st->backdrop) gtk_widget_add_css_class(st->backdrop, "lp-backdrop-dimmed");
        gtk_overlay_add_overlay(GTK_OVERLAY(st->rootOverlay), mbg);
    }
}

static void rebuildGrid(LaunchpadState* st, const std::string& rawQuery) {
    while (GtkWidget* ch = gtk_widget_get_first_child(GTK_WIDGET(st->grid))) {
        gtk_flow_box_remove(st->grid, ch);
    }
    std::string q = toLower(trim(rawQuery));

    if (!q.empty()) {
        for (size_t i = 0; i < st->apps.size(); ++i) {
            if (toLower(st->apps[i].name).find(q) != std::string::npos ||
                toLower(st->apps[i].stem).find(q) != std::string::npos) {
                gtk_flow_box_append(st->grid, makeAppTile(st, i, -1));
            }
        }
        return;
    }

    syncGridOrder(st);
    std::map<std::string, int> groupNameToIdx;
    for (size_t gi = 0; gi < st->groups.size(); ++gi) {
        groupNameToIdx[st->groups[gi].name] = static_cast<int>(gi);
    }
    for (const auto& k : st->gridOrder) {
        if (k.rfind("group:", 0) == 0) {
            auto it = groupNameToIdx.find(k.substr(6));
            if (it != groupNameToIdx.end()) {
                gtk_flow_box_append(st->grid, makeGroupTile(st, it->second));
            }
        } else if (k.rfind("app:", 0) == 0) {
            auto it = st->stemToIdx.find(k.substr(4));
            if (it != st->stemToIdx.end()) {
                gtk_flow_box_append(st->grid, makeAppTile(st, it->second, -1));
            }
        }
    }
}

static void updateLocaleTexts(LaunchpadState* st) {
    gtk_entry_set_placeholder_text(
        st->searchEntry,
        st->cfg.isPt ? "Buscar aplicativos..." : "Search applications...");
    gtk_label_set_text(
        st->hintLabel,
        st->cfg.isPt
            ? "Arraste um app sobre outro para criar um Grupo  •  Arraste para a Dock para fixar  •  Botão direito para opções"
            : "Drag an app onto another to create a Group  •  Drag to Dock to pin  •  Right-click for options");
}

static gboolean onKeyPress(GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer userData) {
    auto* st = static_cast<LaunchpadState*>(userData);
    if (keyval == GDK_KEY_Escape) {
        if (st->modalBg) {
            if (!st->modalClosing) closeGroupModal(st, true);
        } else {
            closeLaunchpad(st);
        }
        return TRUE;
    }
    return FALSE;
}

static gboolean onSocketReadable(GIOChannel*, GIOCondition, gpointer userData) {
    auto* st = static_cast<LaunchpadState*>(userData);
    char buf[128];
    ssize_t n = recv(st->sockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg(buf);
    if (msg.rfind("toggle", 0) == 0) {
        if (st->isOpen && !st->closing) closeLaunchpad(st);
        else openLaunchpad(st);
    } else if (msg.rfind("close", 0) == 0) {
        closeLaunchpad(st);
    } else if (msg.rfind("reload", 0) == 0) {
        reloadIconsAndApps(st);
        applyCss(st);
        updateLocaleTexts(st);
        rebuildGrid(st, gtk_editable_get_text(GTK_EDITABLE(st->searchEntry)));
    }
    return G_SOURCE_CONTINUE;
}

static void onActivate(GtkApplication* app, gpointer userData) {
    auto* st = static_cast<LaunchpadState*>(userData);
    if (st->window) return;

    reloadIconsAndApps(st);
    applyCss(st);

    GtkWidget* win = gtk_application_window_new(app);
    st->window = GTK_WINDOW(win);
    gtk_window_set_title(st->window, "Launchpad");
    gtk_window_set_decorated(st->window, FALSE);
    gtk_widget_add_css_class(win, "lp-win");

    gtk_layer_init_for_window(st->window);
    gtk_layer_set_namespace(st->window, "snowleopard-launchpad");
    gtk_layer_set_layer(st->window, GTK_LAYER_SHELL_LAYER_TOP);
    gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(st->window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_margin(st->window, GTK_LAYER_SHELL_EDGE_TOP, 0);
    gtk_layer_set_margin(st->window, GTK_LAYER_SHELL_EDGE_BOTTOM, 0);
    gtk_layer_set_exclusive_zone(st->window, -1);
    gtk_layer_set_keyboard_mode(st->window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);

    GtkEventController* keyCtrl = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keyCtrl, GTK_PHASE_CAPTURE);
    g_signal_connect(keyCtrl, "key-pressed", G_CALLBACK(onKeyPress), st);
    gtk_widget_add_controller(win, keyCtrl);

    st->rootOverlay = gtk_overlay_new();
    gtk_widget_add_css_class(st->rootOverlay, "lp-root");
    gtk_window_set_child(st->window, st->rootOverlay);

    st->backdrop = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(st->backdrop, "lp-backdrop");
    gtk_widget_set_hexpand(st->backdrop, TRUE);
    gtk_widget_set_vexpand(st->backdrop, TRUE);
    gtk_overlay_set_child(GTK_OVERLAY(st->rootOverlay), st->backdrop);

    // Search bar
    GtkWidget* searchWrap = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(searchWrap, "lp-search-wrap");
    gtk_widget_set_halign(searchWrap, GTK_ALIGN_CENTER);

    GtkWidget* searchIco = gtk_label_new("󰍉");
    gtk_box_append(GTK_BOX(searchWrap), searchIco);

    GtkWidget* entry = gtk_entry_new();
    st->searchEntry = GTK_ENTRY(entry);
    gtk_widget_add_css_class(entry, "lp-search");
    gtk_widget_set_hexpand(entry, TRUE);
    g_signal_connect(entry, "changed", G_CALLBACK(+[](GtkEditable* ed, gpointer d) {
        auto* s = static_cast<LaunchpadState*>(d);
        rebuildGrid(s, gtk_editable_get_text(ed));
    }), st);
    gtk_box_append(GTK_BOX(searchWrap), entry);
    gtk_box_append(GTK_BOX(st->backdrop), searchWrap);

    // Scrolled app grid — kinetic scrolling OFF + CSS overshoot none = ZERO top/bottom edge arc!
    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_widget_add_css_class(scroll, "lp-scroll");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_kinetic_scrolling(GTK_SCROLLED_WINDOW(scroll), FALSE);
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_widget_set_hexpand(scroll, TRUE);

    GtkWidget* fb = gtk_flow_box_new();
    st->grid = GTK_FLOW_BOX(fb);
    gtk_widget_add_css_class(fb, "lp-grid");
    gtk_flow_box_set_selection_mode(st->grid, GTK_SELECTION_NONE);
    gtk_flow_box_set_homogeneous(st->grid, TRUE);
    gtk_flow_box_set_min_children_per_line(st->grid, 7);
    gtk_flow_box_set_max_children_per_line(st->grid, 9);
    gtk_flow_box_set_column_spacing(st->grid, 4);
    gtk_flow_box_set_row_spacing(st->grid, 4);
    gtk_widget_set_valign(fb, GTK_ALIGN_START);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), fb);
    gtk_box_append(GTK_BOX(st->backdrop), scroll);

    // Subtle bottom hint
    GtkWidget* hint = gtk_label_new("");
    st->hintLabel = GTK_LABEL(hint);
    gtk_widget_add_css_class(hint, "lp-hint");
    gtk_widget_set_halign(hint, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(st->backdrop), hint);

    // Click on empty background dismisses Launchpad (attached to unscaled rootOverlay!)
    GtkGesture* bgClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(bgClick), 1);
    g_signal_connect(bgClick, "released", G_CALLBACK(+[](GtkGestureClick* g, int, double x, double y, gpointer d) {
        auto* s = static_cast<LaunchpadState*>(d);
        if (s->modalBg && !s->modalClosing) return;
        GtkWidget* w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
        GtkWidget* picked = gtk_widget_pick(w, x, y, GTK_PICK_DEFAULT);
        if (!picked) { closeLaunchpad(s); return; }
        // If clicked on empty backdrop / viewport / flowbox (not a button or entry), close
        GtkWidget* cur = picked;
        while (cur) {
            if (GTK_IS_BUTTON(cur) || GTK_IS_ENTRY(cur) || GTK_IS_POPOVER(cur)) return;
            cur = gtk_widget_get_parent(cur);
        }
        closeLaunchpad(s);
    }), st);
    gtk_widget_add_controller(st->rootOverlay, GTK_EVENT_CONTROLLER(bgClick));

    updateLocaleTexts(st);
    rebuildGrid(st, "");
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
}

static LaunchpadState* g_lpState = nullptr;

} // namespace

#ifdef SNOWLEOPARD_SHELL_MODULE
extern "C" void sl_launchpad_init(GtkApplication* app) {
    g_lpState = new LaunchpadState();
    onActivate(app, g_lpState);
}
extern "C" void sl_launchpad_reload() {
    if (!g_lpState) return;
    reloadIconsAndApps(g_lpState);
    applyCss(g_lpState);
    updateLocaleTexts(g_lpState);
    rebuildGrid(g_lpState, gtk_editable_get_text(GTK_EDITABLE(g_lpState->searchEntry)));
}
extern "C" void sl_launchpad_shutdown() {
    if (!g_lpState) return;
    freeAppTextures(g_lpState);
    if (g_lpState->sockFd >= 0) close(g_lpState->sockFd);
    unlink(getSockPath().c_str());
    delete g_lpState;
    g_lpState = nullptr;
}
#else
int main(int argc, char** argv) {
    // Sub-millisecond fast client path BEFORE touching GTK!
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--toggle") == 0) {
            if (sendDgramToDaemon("toggle")) return 0;
            break;
        }
        if (std::strcmp(argv[i], "--close") == 0) {
            sendDgramToDaemon("close");
            return 0;
        }
    }

    LaunchpadState st;
    GtkApplication* app = gtk_application_new("com.snowleopard.launchpad", G_APPLICATION_DEFAULT_FLAGS);
    g_application_hold(G_APPLICATION(app));
    g_signal_connect(app, "activate", G_CALLBACK(onActivate), &st);
    int status = g_application_run(G_APPLICATION(app), 0, nullptr);
    freeAppTextures(&st);
    if (st.sockFd >= 0) close(st.sockFd);
    unlink(getSockPath().c_str());
    g_object_unref(app);
    return status;
}
#endif
