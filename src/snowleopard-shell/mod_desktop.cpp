// Snow Leopard Modernized — Native C++17 Interactive Desktop Icons, Drag/Grid, Marquee & Drives
// Features:
//   - Pixel-exact GtkFixed canvas with persistent positions (~/.config/snowleopard/desktop-positions.json)
//   - Drag-and-drop moving (single or multi-selection), free mode or Snap-to-Grid
//   - Right-click context menus (New Folder, Clean Up / Align to Grid, Snap toggle, Sort, Open, Rename, Trash)
//   - Rubber-band marquee multi-selection rectangle (Windows / macOS Finder style)
//   - Optional Trash icon (empty/full dynamic) and mounted Drives/Volumes (GVolumeMonitor)
//   - Configurable anchor corner for new icons (top-left, top-right, bottom-left, bottom-right)
//   - Instant reliable file add/delete/rename tracking via G_FILE_MONITOR_WATCH_MOVES + debounce

#include "shell.hpp"

#include <chrono>
#include <cmath>
#include <ctime>
#include <gio/gio.h>
#include <gtk4-layer-shell.h>
#include <pango/pango.h>
#include <set>
#include <unordered_map>

namespace {

using namespace sl;

static constexpr int CELL_W = 108;
static constexpr int CELL_H = 104;
static constexpr int PAD_X  = 20;
static constexpr int PAD_Y  = 18;
static constexpr int ICON_W = 94;
static constexpr int ICON_H = 92;

enum class DeskKind {
    File,
    Trash,
    Mount,
};

struct DeskMonitor {
    GdkMonitor* mon         = nullptr; // reffed
    gulong      geoNotifyId = 0;
    std::string connector;
    int         gx          = 0;
    int         gy          = 0;
    int         gw          = 1920;
    int         gh          = 1080;
    int         topMargin   = 32;
    int         botMargin   = 66;
    GtkWindow*  window      = nullptr;
    GtkWidget*  overlay     = nullptr;
    GtkWidget*  fixed       = nullptr;
    GtkWidget*  marqueeArea = nullptr;
};

struct SavedPos {
    int         x = 0;
    int         y = 0;
    std::string monitor;
};

struct DeskItem {
    std::string  key;
    DeskKind     kind        = DeskKind::File;
    std::string  label;
    fs::path     path;
    bool         isDir       = false;
    uint64_t     sizeBytes   = 0;
    int64_t      mtimeSec    = 0;
    std::string  extLower;
    GMount*      mount       = nullptr; // reffed if kind == Mount
    bool         trashFull   = false;

    int          x           = 0;       // local to owner->fixed
    int          y           = 0;       // local to owner->fixed
    std::string  monitorName;
    DeskMonitor* owner       = nullptr;
    bool         hasSavedPos = false;
    bool         selected    = false;

    GtkWidget*   widget      = nullptr;
};

struct DesktopState {
    GtkApplication* app          = nullptr;
    std::vector<DeskMonitor*> monitors;
    GtkIconTheme*   theme        = nullptr;
    GtkCssProvider* cssProv      = nullptr;
    GFileMonitor*   monitor      = nullptr;
    GFileMonitor*   trashMonitor = nullptr;
    GVolumeMonitor* volMonitor   = nullptr;
    gulong          monChangedId = 0;

    fs::path        desktopDir;
    fs::path        trashFilesDir;
    std::map<std::string, std::string> loc;
    AccentPal       pal          = buildAccentPal("#2080eb");

    // Settings
    std::string     anchor       = "top-right"; // top-left | top-right | bottom-left | bottom-right
    bool            snapToGrid   = true;
    bool            showTrash    = true;
    bool            showDrives   = true;
    std::string     sortBy       = "name";      // name | type | date | size
    bool            darkMode     = false;       // synced to system theme (dark_mode), NOT app_dark_mode
    bool            blurOff      = false;       // true when blur_mode == "off"
    std::string     primaryOutput;
    std::string     dockMonitor  = "primary";

    std::vector<DeskItem*> items;
    std::unordered_map<std::string, SavedPos> savedPos;

    // Interaction / Drag / Marquee state (global coordinates across all monitors!)
    bool            dragActive     = false;
    bool            dragMoved      = false;
    bool            isMarquee      = false;
    bool            dragCtrlHeld   = false;
    bool            extDragActive  = false;
    bool            extDropOnDesk  = false;
    DeskMonitor*    dragSrcMon     = nullptr;
    double          dragStartGX  = 0.0;
    double          dragStartGY  = 0.0;
    double          marqueeX0    = 0.0;
    double          marqueeY0    = 0.0;
    double          marqueeX1    = 0.0;
    double          marqueeY1    = 0.0;
    DeskItem*       dragHitItem  = nullptr;
    std::vector<std::tuple<DeskItem*, int, int>> dragOrigins; // item, origGlobalX, origGlobalY
    std::set<std::string> marqueeBaseSel;

    // Context menu guard
    GtkWidget*      activePopover = nullptr;

    // Grid align animation
    struct AnimMove {
        DeskItem* item;
        int sx, sy;
        int tx, ty;
    };
    guint                  animTimer   = 0;
    gint64                 animStartUs = 0;
    std::vector<AnimMove>  animMoves;

    // Debounce & socket
    guint           refreshTimer = 0;
    int             sockFd       = -1;
};

static DesktopState* g_desk = nullptr;

static std::string positionsPath() {
    return homeDir() + "/.config/snowleopard/desktop-positions.json";
}

static std::string toLowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static std::string tr(DesktopState* st, const std::string& key, const std::string& def) {
    auto it = st->loc.find(key);
    return (it != st->loc.end() && !it->second.empty()) ? it->second : def;
}

static void applyDesktopCss(DesktopState* st) {
    if (!st) return;
    // Match neutral charcoal dark theme from snowleopard-settings (no bluish tint!)
    // and clean Snow Leopard light theme; 100% opaque when blur_mode == "off".
    const std::string popBg = st->darkMode
        ? (st->blurOff
            ? "linear-gradient(to bottom, #2c2c2c 0%, #202020 100%)"
            : "linear-gradient(to bottom, rgba(44, 44, 44, 0.94) 0%, rgba(30, 30, 30, 0.94) 100%)")
        : (st->blurOff
            ? "linear-gradient(to bottom, #f7f7f9 0%, #eceef2 100%)"
            : "linear-gradient(to bottom, rgba(247, 247, 249, 0.94) 0%, rgba(235, 237, 241, 0.94) 100%)");
    const char* popBorder = st->darkMode ? "rgba(255, 255, 255, 0.14)" : "rgba(0, 0, 0, 0.14)";
    const char* popFg     = st->darkMode ? "#f0f0f0" : "#181818";
    const char* popShadow = st->darkMode
        ? "0 14px 36px rgba(0, 0, 0, 0.56), inset 0 1px 0 rgba(255, 255, 255, 0.08)"
        : "0 10px 28px rgba(0, 0, 0, 0.22), inset 0 1px 0 rgba(255, 255, 255, 0.85)";
    const char* sepCol    = st->darkMode ? "rgba(255, 255, 255, 0.11)" : "rgba(0, 0, 0, 0.11)";
    const char* entBg     = st->darkMode ? "#181818" : "#ffffff";
    const char* entBorder = st->darkMode ? "rgba(255, 255, 255, 0.20)" : "rgba(0, 0, 0, 0.22)";

    std::ostringstream css;
    css << R"CSS(
window.desktop-win {
    background: transparent;
    font-family: "Inter", "SF Pro Text", sans-serif;
}
.desk-item {
    background: transparent;
    background-image: none;
    box-shadow: none;
    outline: none;
    border: 1px solid transparent;
    border-radius: 10px;
    padding: 6px 4px 5px 4px;
    min-width: 86px;
    transition: background 90ms ease, border-color 90ms ease;
}
.desk-item:hover {
    background: rgba(255, 255, 255, 0.14);
    border: 1px solid rgba(255, 255, 255, 0.24);
}
.desk-item.selected {
    background: rgba()CSS" << st->pal.r << ", " << st->pal.g << ", " << st->pal.b << R"CSS(, 0.36);
    border: 1px solid )CSS" << st->pal.light << R"CSS(;
}
.desk-item.dragging {
    opacity: 0.88;
}
.desk-label {
    color: #ffffff;
    font-size: 11.5px;
    font-weight: 600;
    text-shadow: 0 1px 4px rgba(0, 0, 0, 0.94), 0 0 2px rgba(0, 0, 0, 0.85);
}
popover.desk-popover > contents {
    background: )CSS" << popBg << R"CSS(;
    border: 1px solid )CSS" << popBorder << R"CSS(;
    border-radius: 11px;
    padding: 5px;
    color: )CSS" << popFg << R"CSS(;
    box-shadow: )CSS" << popShadow << R"CSS(;
}
button.desk-ctx-item {
    background: transparent;
    background-image: none;
    box-shadow: none;
    outline: none;
    border: none;
    border-radius: 6px;
    padding: 5px 12px;
    min-height: 24px;
    color: )CSS" << popFg << R"CSS(;
    font-size: 12.5px;
    font-weight: 500;
    transition: none;
}
popover.desk-popover button.desk-ctx-item,
popover.desk-popover button.desk-ctx-item:hover,
popover.desk-popover button.desk-ctx-item:focus,
popover.desk-popover button.desk-ctx-item:focus-visible,
popover.desk-popover button.desk-ctx-item:active,
popover.desk-popover button.desk-ctx-item:checked,
popover.desk-popover button.desk-ctx-item:backdrop {
    background: transparent;
    background-image: none;
    box-shadow: none;
    outline: none;
    color: )CSS" << popFg << R"CSS(;
}
popover.desk-popover button.desk-ctx-item.sl-hover,
popover.desk-popover button.desk-ctx-item.sl-hover:hover,
popover.desk-popover button.desk-ctx-item.sl-hover:focus,
popover.desk-popover button.desk-ctx-item.sl-hover:active {
    background: linear-gradient(to bottom, )CSS" << st->pal.light << ", " << st->pal.base << R"CSS();
    color: #ffffff;
}
popover.desk-popover button.desk-ctx-item.danger.sl-hover,
popover.desk-popover button.desk-ctx-item.danger.sl-hover:hover,
popover.desk-popover button.desk-ctx-item.danger.sl-hover:focus,
popover.desk-popover button.desk-ctx-item.danger.sl-hover:active {
    background: linear-gradient(to bottom, #ff7b72, #e03e36);
    color: #ffffff;
}
separator.desk-sep {
    background: )CSS" << sepCol << R"CSS(;
    min-height: 1px;
    margin: 4px 6px;
}
.desk-prompt-box {
    padding: 10px 12px;
    min-width: 248px;
    color: )CSS" << popFg << R"CSS(;
}
entry.desk-entry {
    background: )CSS" << entBg << R"CSS(;
    border: 1px solid )CSS" << entBorder << R"CSS(;
    border-radius: 7px;
    color: )CSS" << popFg << R"CSS(;
    padding: 5px 10px;
}
entry.desk-entry:focus {
    border-color: )CSS" << st->pal.base << R"CSS(;
}
)CSS";
    if (!st->cssProv) {
        st->cssProv = gtk_css_provider_new();
        if (GdkDisplay* d = gdk_display_get_default()) {
            gtk_style_context_add_provider_for_display(
                d, GTK_STYLE_PROVIDER(st->cssProv), GTK_STYLE_PROVIDER_PRIORITY_USER);
        }
    }
    gtk_css_provider_load_from_string(st->cssProv, css.str().c_str());
}

static fs::path resolveDesktopDir() {
    std::string home = homeDir();
    std::error_code ec;
    const char* xdg = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP);
    if (xdg && xdg[0] != '\0' && std::string(xdg) != home && fs::is_directory(xdg, ec)) {
        return fs::path(xdg);
    }
    fs::path pt = fs::path(home) / "Área de Trabalho";
    if (fs::is_directory(pt, ec)) return pt;
    fs::path en = fs::path(home) / "Desktop";
    if (fs::is_directory(en, ec)) return en;
    fs::create_directories(en, ec);
    return en;
}

static void saveSettingField(const std::string& key, const json& value) {
    std::string p = homeDir() + "/.config/snowleopard/settings.json";
    json cfg = loadSettingsJson();
    cfg[key] = value;
    std::error_code ec;
    fs::create_directories(fs::path(p).parent_path(), ec);
    std::ofstream out(p);
    out << cfg.dump(2) << "\n";
}

static DeskMonitor* getPrimaryDeskMonitor(DesktopState* st) {
    if (!st || st->monitors.empty()) return nullptr;
    if (!st->primaryOutput.empty()) {
        for (auto* dm : st->monitors) {
            if (dm->connector == st->primaryOutput) return dm;
        }
    }
    for (auto* dm : st->monitors) {
        if (dm->gx == 0 && dm->gy == 0) return dm;
    }
    return st->monitors[0];
}

static DeskMonitor* findMonitorByName(DesktopState* st, const std::string& name) {
    if (!st || name.empty()) return nullptr;
    for (auto* dm : st->monitors) {
        if (dm->connector == name) return dm;
    }
    return nullptr;
}

static DeskMonitor* findMonitorAtGlobal(DesktopState* st, double gx, double gy) {
    if (!st || st->monitors.empty()) return nullptr;
    for (auto* dm : st->monitors) {
        if (gx >= dm->gx && gx < dm->gx + dm->gw && gy >= dm->gy && gy < dm->gy + dm->gh) {
            return dm;
        }
    }
    // Nearest monitor fallback
    DeskMonitor* best = st->monitors[0];
    double bestDist = 1e18;
    for (auto* dm : st->monitors) {
        double cx = std::clamp(gx, double(dm->gx), double(dm->gx + dm->gw));
        double cy = std::clamp(gy, double(dm->gy), double(dm->gy + dm->gh));
        double d = (gx - cx) * (gx - cx) + (gy - cy) * (gy - cy);
        if (d < bestDist) {
            bestDist = d;
            best = dm;
        }
    }
    return best;
}

static void getMonitorCanvasSize(DeskMonitor* dm, int& cw, int& ch) {
    if (!dm) { cw = 1920; ch = 982; return; }
    cw = dm->overlay ? gtk_widget_get_width(dm->overlay) : 0;
    ch = dm->overlay ? gtk_widget_get_height(dm->overlay) : 0;
    if (cw < 200 || ch < 200) {
        cw = std::max(640, dm->gw);
        ch = std::max(400, dm->gh - dm->topMargin - dm->botMargin);
    }
}

static void queueDrawAllMarquees(DesktopState* st) {
    if (!st) return;
    for (auto* dm : st->monitors) {
        if (dm->marqueeArea) gtk_widget_queue_draw(dm->marqueeArea);
    }
}

static void loadPositions(DesktopState* st) {
    st->savedPos.clear();
    std::ifstream in(positionsPath());
    if (!in) return;
    try {
        json j;
        in >> j;
        if (j.is_object()) {
            for (auto& [k, v] : j.items()) {
                if (v.is_object() && v.contains("x") && v.contains("y")) {
                    st->savedPos[k] = SavedPos{
                        v.value("x", 0),
                        v.value("y", 0),
                        v.value("monitor", std::string(""))
                    };
                }
            }
        }
    } catch (...) {}
}

static void savePositions(DesktopState* st) {
    json j = json::object();
    for (const auto* it : st->items) {
        std::string mname = it->owner ? it->owner->connector : it->monitorName;
        j[it->key] = {{"x", it->x}, {"y", it->y}, {"monitor", mname}};
        st->savedPos[it->key] = SavedPos{it->x, it->y, mname};
    }
    std::string p = positionsPath();
    std::error_code ec;
    fs::create_directories(fs::path(p).parent_path(), ec);
    std::ofstream out(p);
    out << j.dump(2) << "\n";
}

static void getGridDimsForMonitor(DeskMonitor* dm, int& cols, int& rows, int& cw, int& ch) {
    getMonitorCanvasSize(dm, cw, ch);
    cols = std::max(1, (cw - PAD_X * 2) / CELL_W);
    rows = std::max(1, (ch - PAD_Y * 2) / CELL_H);
}

static void reparentItemToMonitor(DeskItem* it, DeskMonitor* dst, int lx, int ly) {
    if (!it || !dst || !dst->fixed) return;
    it->x = lx;
    it->y = ly;
    it->monitorName = dst->connector;
    if (!it->widget) {
        it->owner = dst;
        return;
    }
    if (it->owner == dst) {
        gtk_fixed_move(GTK_FIXED(dst->fixed), it->widget, lx, ly);
        return;
    }
    g_object_ref(it->widget);
    if (it->owner && it->owner->fixed) {
        gtk_fixed_remove(GTK_FIXED(it->owner->fixed), it->widget);
    }
    it->owner = dst;
    gtk_fixed_put(GTK_FIXED(dst->fixed), it->widget, lx, ly);
    g_object_unref(it->widget);
}

static void cellToPixel(DesktopState* st, int col, int row, int cw, int ch, int& outX, int& outY) {
    bool right  = (st->anchor == "top-right" || st->anchor == "bottom-right");
    bool bottom = (st->anchor == "bottom-left" || st->anchor == "bottom-right");
    outX = right  ? (cw - PAD_X - ICON_W - col * CELL_W) : (PAD_X + col * CELL_W);
    outY = bottom ? (ch - PAD_Y - ICON_H - row * CELL_H) : (PAD_Y + row * CELL_H);
}

static void nearestGridCell(DesktopState* st, int x, int y, int cols, int rows, int cw, int ch, int& outCol, int& outRow) {
    bool right  = (st->anchor == "top-right" || st->anchor == "bottom-right");
    bool bottom = (st->anchor == "bottom-left" || st->anchor == "bottom-right");
    double fc = right
        ? static_cast<double>(cw - PAD_X - ICON_W - x) / CELL_W
        : static_cast<double>(x - PAD_X) / CELL_W;
    double fr = bottom
        ? static_cast<double>(ch - PAD_Y - ICON_H - y) / CELL_H
        : static_cast<double>(y - PAD_Y) / CELL_H;
    outCol = std::clamp(static_cast<int>(std::lround(fc)), 0, cols - 1);
    outRow = std::clamp(static_cast<int>(std::lround(fr)), 0, rows - 1);
}

static bool cellOccupied(const std::set<std::pair<int, int>>& used, int col, int row) {
    return used.count({col, row}) > 0;
}

static std::pair<int, int> findNearestFreeCell(int startCol, int startRow, int cols, int rows,
                                               const std::set<std::pair<int, int>>& used) {
    if (!cellOccupied(used, startCol, startRow)) return {startCol, startRow};
    int bestC = startCol, bestR = startRow;
    int bestD = 1'000'000;
    for (int c = 0; c < cols; ++c) {
        for (int r = 0; r < rows; ++r) {
            if (cellOccupied(used, c, r)) continue;
            int dc = c - startCol;
            int dr = r - startRow;
            int d = dc * dc + dr * dr;
            if (d < bestD) {
                bestD = d;
                bestC = c;
                bestR = r;
            }
        }
    }
    return {bestC, bestR};
}

static std::pair<int, int> firstFreeCell(int cols, int rows, const std::set<std::pair<int, int>>& used) {
    // Column-major order (fills vertically first like macOS Finder)
    for (int c = 0; c < cols; ++c) {
        for (int r = 0; r < rows; ++r) {
            if (!cellOccupied(used, c, r)) return {c, r};
        }
    }
    return {0, 0};
}

static bool isTrashNonEmpty(DesktopState* st) {
    std::error_code ec;
    if (!fs::is_directory(st->trashFilesDir, ec)) return false;
    auto it = fs::directory_iterator(st->trashFilesDir, ec);
    return it != fs::directory_iterator();
}

static bool isMountVisible(GMount* mount) {
    if (!mount || g_mount_is_shadowed(mount)) return false;
    GFile* root = g_mount_get_root(mount);
    if (!root) return false;
    char* cpath = g_file_get_path(root);
    g_object_unref(root);
    if (!cpath) return false;
    std::string p(cpath);
    g_free(cpath);

    if (p.empty() || p == "/" || p == "/home" || p == "/boot" || p == "/boot/efi" ||
        p == "/tmp" || p == "/var" || p == "/run" || p == homeDir()) {
        return false;
    }
    if (p.rfind("/run/media/", 0) == 0 || p.rfind("/media/", 0) == 0 || p.rfind("/mnt/", 0) == 0) {
        return true;
    }
    return g_mount_can_unmount(mount) || g_mount_can_eject(mount);
}

static void cancelGridAnim(DesktopState* st) {
    if (!st) return;
    if (st->animTimer) {
        g_source_remove(st->animTimer);
        st->animTimer = 0;
    }
    st->animMoves.clear();
}

static void startGridAnim(DesktopState* st, std::vector<DesktopState::AnimMove> moves) {
    if (!st || st->monitors.empty()) return;
    cancelGridAnim(st);

    // Filter out items that barely moved
    std::vector<DesktopState::AnimMove> active;
    for (const auto& m : moves) {
        if (m.sx != m.tx || m.sy != m.ty) active.push_back(m);
    }
    if (active.empty()) return;

    st->animMoves = std::move(active);
    st->animStartUs = g_get_monotonic_time();
    st->animTimer = g_timeout_add(16, +[](gpointer d) -> gboolean {
        auto* s = static_cast<DesktopState*>(d);
        if (!s || s->monitors.empty()) return G_SOURCE_REMOVE;
        constexpr double kDurUs = 190000.0; // crisp 190ms cubic ease-out
        double t = std::clamp(static_cast<double>(g_get_monotonic_time() - s->animStartUs) / kDurUs, 0.0, 1.0);
        double ease = 1.0 - std::pow(1.0 - t, 3.0);

        for (const auto& m : s->animMoves) {
            int cx = static_cast<int>(std::lround(m.sx + (m.tx - m.sx) * ease));
            int cy = static_cast<int>(std::lround(m.sy + (m.ty - m.sy) * ease));
            if (m.item && m.item->widget && m.item->owner && m.item->owner->fixed) {
                gtk_fixed_move(GTK_FIXED(m.item->owner->fixed), m.item->widget, cx, cy);
            }
        }
        if (t >= 1.0) {
            s->animTimer = 0;
            s->animMoves.clear();
            return G_SOURCE_REMOVE;
        }
        return G_SOURCE_CONTINUE;
    }, st);
}

static void freeItems(DesktopState* st) {
    if (!st) return;
    cancelGridAnim(st);
    st->dragHitItem = nullptr;
    st->dragOrigins.clear();
    for (auto* dm : st->monitors) {
        if (dm && dm->fixed) {
            while (GtkWidget* ch = gtk_widget_get_first_child(dm->fixed)) {
                gtk_fixed_remove(GTK_FIXED(dm->fixed), ch);
            }
        }
    }
    for (auto* it : st->items) {
        if (it->mount) g_object_unref(it->mount);
        delete it;
    }
    st->items.clear();
}

static void refreshItems(DesktopState* st);
static void scheduleRefresh(DesktopState* st, guint delayMs = 80);

static void setItemSelected(DeskItem* it, bool sel) {
    if (!it || it->selected == sel) return;
    it->selected = sel;
    if (it->widget) {
        if (sel) gtk_widget_add_css_class(it->widget, "selected");
        else     gtk_widget_remove_css_class(it->widget, "selected");
    }
}

static void clearSelection(DesktopState* st) {
    for (auto* it : st->items) setItemSelected(it, false);
}

static std::vector<DeskItem*> selectedItems(DesktopState* st) {
    std::vector<DeskItem*> out;
    for (auto* it : st->items) {
        if (it->selected) out.push_back(it);
    }
    return out;
}

static DeskItem* findItemAt(DesktopState* st, DeskMonitor* dm, double x, double y) {
    DeskMonitor* prim = getPrimaryDeskMonitor(st);
    // Search in reverse order so top-most widget wins
    for (int i = static_cast<int>(st->items.size()) - 1; i >= 0; --i) {
        DeskItem* it = st->items[i];
        DeskMonitor* owner = it->owner ? it->owner : prim;
        if (dm && owner != dm) continue;
        int w = it->widget ? std::max(ICON_W, gtk_widget_get_width(it->widget)) : ICON_W;
        int h = it->widget ? std::max(ICON_H, gtk_widget_get_height(it->widget)) : ICON_H;
        if (x >= it->x && x <= it->x + w && y >= it->y && y <= it->y + h) {
            return it;
        }
    }
    return nullptr;
}

static void openItem(DeskItem* it) {
    if (!it) return;
    if (it->kind == DeskKind::Trash) {
        spawnArgv({"nemo", "trash:///"});
        return;
    }
    if (it->kind == DeskKind::Mount || it->isDir) {
        spawnArgv({"nemo", it->path.string()});
        return;
    }
    spawnArgv({"xdg-open", it->path.string()});
}

static void compareAndSortItems(DesktopState* st, std::vector<DeskItem*>& list) {
    std::string mode = st->sortBy;
    std::sort(list.begin(), list.end(), [&](const DeskItem* a, const DeskItem* b) {
        // Keep special items grouped at the end when sorting files (or Trash first/last)
        if (a->kind != b->kind) {
            auto rank = [](DeskKind k) {
                if (k == DeskKind::Mount) return 0;
                if (k == DeskKind::File)  return 1;
                return 2; // Trash
            };
            return rank(a->kind) < rank(b->kind);
        }
        if (mode == "date") {
            if (a->mtimeSec != b->mtimeSec) return a->mtimeSec > b->mtimeSec;
        } else if (mode == "size") {
            if (a->isDir != b->isDir) return a->isDir > b->isDir;
            if (a->sizeBytes != b->sizeBytes) return a->sizeBytes > b->sizeBytes;
        } else if (mode == "type") {
            if (a->isDir != b->isDir) return a->isDir > b->isDir;
            if (a->extLower != b->extLower) return a->extLower < b->extLower;
        } else {
            // name
            if (a->isDir != b->isDir) return a->isDir > b->isDir;
        }
        return toLowerAscii(a->label) < toLowerAscii(b->label);
    });
}

static void applyGridCleanUp(DesktopState* st) {
    DeskMonitor* prim = getPrimaryDeskMonitor(st);
    if (!prim) return;

    // Group items by their owning monitor so icons on monitor 2 stay on monitor 2
    std::unordered_map<DeskMonitor*, std::vector<DeskItem*>> groups;
    for (auto* it : st->items) {
        DeskMonitor* dm = it->owner ? it->owner : prim;
        groups[dm].push_back(it);
    }

    bool right  = (st->anchor == "top-right" || st->anchor == "bottom-right");
    bool bottom = (st->anchor == "bottom-left" || st->anchor == "bottom-right");

    std::vector<DesktopState::AnimMove> moves;
    for (auto& [dm, sorted] : groups) {
        int cols = 1, rows = 1, cw = 1920, ch = 982;
        getGridDimsForMonitor(dm, cols, rows, cw, ch);
        std::set<std::pair<int, int>> used;

        // Sort by current distance to anchor so Clean Up keeps approximate placement
        std::sort(sorted.begin(), sorted.end(), [&](const DeskItem* a, const DeskItem* b) {
            int ax = right ? (cw - a->x) : a->x;
            int bx = right ? (cw - b->x) : b->x;
            int ac = ax / CELL_W, bc = bx / CELL_W;
            if (ac != bc) return ac < bc;
            int ay = bottom ? (ch - a->y) : a->y;
            int by = bottom ? (ch - b->y) : b->y;
            return ay < by;
        });

        for (auto* it : sorted) {
            int sx = it->x, sy = it->y;
            if (it->owner != dm) reparentItemToMonitor(it, dm, sx, sy);
            int c = 0, r = 0;
            nearestGridCell(st, it->x, it->y, cols, rows, cw, ch, c, r);
            auto [fc, fr] = findNearestFreeCell(c, r, cols, rows, used);
            used.insert({fc, fr});
            cellToPixel(st, fc, fr, cw, ch, it->x, it->y);
            it->monitorName = dm->connector;
            it->hasSavedPos = true;
            moves.push_back({it, sx, sy, it->x, it->y});
        }
    }
    savePositions(st);
    startGridAnim(st, std::move(moves));
}

static void applySortFromAnchor(DesktopState* st, const std::string& mode) {
    st->sortBy = mode;
    saveSettingField("desktop_sort_by", mode);

    DeskMonitor* prim = getPrimaryDeskMonitor(st);
    if (!prim) return;
    int cols = 1, rows = 1, cw = 1920, ch = 982;
    getGridDimsForMonitor(prim, cols, rows, cw, ch);

    std::vector<DeskItem*> sorted = st->items;
    compareAndSortItems(st, sorted);

    std::set<std::pair<int, int>> used;
    std::vector<DesktopState::AnimMove> moves;
    for (auto* it : sorted) {
        int sx = it->x, sy = it->y;
        bool wasOnPrim = (it->owner == prim);
        auto [fc, fr] = firstFreeCell(cols, rows, used);
        used.insert({fc, fr});
        int tx = 0, ty = 0;
        cellToPixel(st, fc, fr, cw, ch, tx, ty);
        it->hasSavedPos = true;
        if (!wasOnPrim) {
            reparentItemToMonitor(it, prim, tx, ty);
        } else {
            it->x = tx;
            it->y = ty;
            it->monitorName = prim->connector;
            moves.push_back({it, sx, sy, tx, ty});
        }
    }
    savePositions(st);
    startGridAnim(st, std::move(moves));
}

static void createFolder(DesktopState* st, const std::string& name,
                         DeskMonitor* dm = nullptr, int lx = -1, int ly = -1) {
    std::error_code ec;
    fs::path target = st->desktopDir / name;
    int idx = 2;
    while (fs::exists(target, ec)) {
        target = st->desktopDir / (name + " (" + std::to_string(idx++) + ")");
    }
    fs::create_directories(target, ec);
    if (dm && lx >= 0 && ly >= 0) {
        int cw = 1920, ch = 982;
        getMonitorCanvasSize(dm, cw, ch);
        int px = std::clamp(lx, 0, std::max(0, cw - ICON_W));
        int py = std::clamp(ly, 0, std::max(0, ch - ICON_H));
        if (st->snapToGrid) {
            int cols = 1, rows = 1;
            getGridDimsForMonitor(dm, cols, rows, cw, ch);
            std::set<std::pair<int, int>> used;
            for (auto* it : st->items) {
                if (it->owner != dm) continue;
                int c = 0, r = 0;
                nearestGridCell(st, it->x, it->y, cols, rows, cw, ch, c, r);
                used.insert({c, r});
            }
            int c = 0, r = 0;
            nearestGridCell(st, px, py, cols, rows, cw, ch, c, r);
            auto [fc, fr] = findNearestFreeCell(c, r, cols, rows, used);
            cellToPixel(st, fc, fr, cw, ch, px, py);
        }
        st->savedPos["file:" + target.filename().string()] = SavedPos{px, py, dm->connector};
    }
    refreshItems(st);
}

static void renameItem(DesktopState* st, const fs::path& p, const std::string& newName) {
    std::error_code ec;
    fs::path dst = p.parent_path() / newName;
    if (dst != p && !fs::exists(dst, ec)) {
        std::string oldKey = "file:" + p.filename().string();
        std::string newKey = "file:" + newName;
        if (auto it = st->savedPos.find(oldKey); it != st->savedPos.end()) {
            st->savedPos[newKey] = it->second;
            st->savedPos.erase(it);
        }
        fs::rename(p, dst, ec);
        refreshItems(st);
    }
}

static void trashItems(DesktopState* st, const std::vector<fs::path>& paths) {
    if (paths.empty()) return;
    std::vector<std::string> argv = {"gio", "trash"};
    for (const auto& p : paths) argv.push_back(p.string());
    spawnArgv(argv);
    scheduleRefresh(st, 160);
    g_timeout_add(480, +[](gpointer d) -> gboolean {
        if (g_desk && g_desk == d) refreshItems(g_desk);
        return G_SOURCE_REMOVE;
    }, st);
}

static void emptyTrash(DesktopState* st) {
    spawnArgv({"gio", "trash", "--empty"});
    scheduleRefresh(st, 220);
}

static void closeActivePopover(DesktopState* st) {
    if (st && st->activePopover) {
        gtk_popover_popdown(GTK_POPOVER(st->activePopover));
        st->activePopover = nullptr;
    }
}

static void showPromptName(DesktopState* st, DeskMonitor* dm,
                           const std::string& title, const std::string& initial,
                           std::function<void(const std::string&)> onOk,
                           double x, double y) {
    closeActivePopover(st);
    if (!dm) dm = getPrimaryDeskMonitor(st);
    if (!dm || !dm->overlay) return;
    GtkWidget* pop = gtk_popover_new();
    gtk_widget_add_css_class(pop, "desk-popover");
    gtk_popover_set_has_arrow(GTK_POPOVER(pop), FALSE);
    gtk_popover_set_autohide(GTK_POPOVER(pop), TRUE);
    gtk_widget_set_parent(pop, dm->overlay);
    int cw = 1920, ch = 982;
    getMonitorCanvasSize(dm, cw, ch);
    GdkRectangle rect{
        std::clamp(static_cast<int>(x), 8, std::max(8, cw - 20)),
        std::clamp(static_cast<int>(y), 8, std::max(8, ch - 20)),
        1, 1
    };
    gtk_popover_set_pointing_to(GTK_POPOVER(pop), &rect);
    st->activePopover = pop;

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(box, "desk-prompt-box");
    GtkWidget* lbl = gtk_label_new(title.c_str());
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_box_append(GTK_BOX(box), lbl);

    GtkWidget* ent = gtk_entry_new();
    gtk_widget_add_css_class(ent, "desk-entry");
    gtk_editable_set_text(GTK_EDITABLE(ent), initial.c_str());
    gtk_box_append(GTK_BOX(box), ent);

    GtkWidget* okBtn = gtk_button_new_with_label("OK");
    gtk_widget_add_css_class(okBtn, "desk-ctx-item");
    gtk_box_append(GTK_BOX(box), okBtn);

    struct PromptCtx {
        DesktopState* st;
        GtkWidget* pop;
        GtkWidget* ent;
        std::function<void(const std::string&)> fn;
    };
    auto* ctx = new PromptCtx{st, pop, ent, std::move(onOk)};

    auto submitCb = +[](GtkWidget*, gpointer d) {
        auto* c = static_cast<PromptCtx*>(d);
        const char* raw = gtk_editable_get_text(GTK_EDITABLE(c->ent));
        std::string val = raw ? raw : "";
        while (!val.empty() && std::isspace(static_cast<unsigned char>(val.front()))) val.erase(val.begin());
        while (!val.empty() && std::isspace(static_cast<unsigned char>(val.back()))) val.pop_back();
        gtk_popover_popdown(GTK_POPOVER(c->pop));
        if (!val.empty() && c->fn) c->fn(val);
    };

    g_signal_connect(ent, "activate", G_CALLBACK(submitCb), ctx);
    g_signal_connect(okBtn, "clicked", G_CALLBACK(submitCb), ctx);
    g_signal_connect_data(
        pop, "closed",
        G_CALLBACK(+[](GtkPopover* p, gpointer d) {
            auto* c = static_cast<PromptCtx*>(d);
            if (c->st->activePopover == GTK_WIDGET(p)) c->st->activePopover = nullptr;
            gtk_widget_unparent(GTK_WIDGET(p));
        }),
        ctx,
        +[](gpointer d, GClosure*) { delete static_cast<PromptCtx*>(d); },
        static_cast<GConnectFlags>(0));

    gtk_popover_set_child(GTK_POPOVER(pop), box);
    gtk_popover_popup(GTK_POPOVER(pop));
    gtk_widget_grab_focus(ent);
    gtk_editable_select_region(GTK_EDITABLE(ent), 0, -1);
}

static void addCtxAction(GtkWidget* box, GtkWidget* pop, const std::string& lbl,
                         std::function<void()> cb, bool danger = false) {
    GtkWidget* b = gtk_button_new_with_label(lbl.c_str());
    gtk_widget_add_css_class(b, "desk-ctx-item");
    gtk_widget_set_focusable(b, FALSE);
    gtk_widget_set_focus_on_click(b, FALSE);
    if (danger) gtk_widget_add_css_class(b, "danger");
    if (GtkWidget* ch = gtk_button_get_child(GTK_BUTTON(b)); ch && GTK_IS_LABEL(ch)) {
        gtk_widget_set_halign(ch, GTK_ALIGN_START);
    }
    struct ActCtx { GtkWidget* pop; std::function<void()> fn; };
    auto* ac = new ActCtx{pop, std::move(cb)};
    auto onClick = +[](GtkButton*, gpointer d) {
        auto* c = static_cast<ActCtx*>(d);
        auto fnCopy = c->fn;
        gtk_popover_popdown(GTK_POPOVER(c->pop));
        if (fnCopy) fnCopy();
    };
    g_signal_connect_data(
        b, "clicked",
        G_CALLBACK(onClick),
        ac,
        +[](gpointer d, GClosure*) { delete static_cast<ActCtx*>(d); },
        static_cast<GConnectFlags>(0));
    gtk_box_append(GTK_BOX(box), b);
}

static void addCtxSep(GtkWidget* box) {
    GtkWidget* sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep, "desk-sep");
    gtk_box_append(GTK_BOX(box), sep);
}

static GtkWidget* createBasePopover(DesktopState* st, DeskMonitor* dm, double x, double y, GtkWidget** outBox) {
    closeActivePopover(st);
    if (!dm) dm = getPrimaryDeskMonitor(st);
    if (!dm || !dm->overlay) return nullptr;
    GtkWidget* pop = gtk_popover_new();
    gtk_widget_add_css_class(pop, "desk-popover");
    gtk_popover_set_has_arrow(GTK_POPOVER(pop), FALSE);
    gtk_popover_set_autohide(GTK_POPOVER(pop), TRUE);
    gtk_widget_set_parent(pop, dm->overlay);

    int cw = 1920, ch = 982;
    getMonitorCanvasSize(dm, cw, ch);
    GdkRectangle rect{
        std::clamp(static_cast<int>(x), 4, std::max(4, cw - 8)),
        std::clamp(static_cast<int>(y), 4, std::max(4, ch - 8)),
        1, 1
    };
    gtk_popover_set_pointing_to(GTK_POPOVER(pop), &rect);
    gtk_popover_set_offset(GTK_POPOVER(pop), 6, 4);
    gtk_widget_set_halign(pop, GTK_ALIGN_START);
    gtk_widget_set_valign(pop, GTK_ALIGN_START);
    st->activePopover = pop;

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_popover_set_child(GTK_POPOVER(pop), box);
    g_signal_connect(pop, "closed", G_CALLBACK(+[](GtkPopover* p, gpointer d) {
        auto* s = static_cast<DesktopState*>(d);
        if (s->activePopover == GTK_WIDGET(p)) s->activePopover = nullptr;
        gtk_widget_unparent(GTK_WIDGET(p));
    }), st);

    // Drive hover ONLY from genuine pointer motion inside the menu box,
    // ignoring the initial synthetic enter/motion GTK4 fires when mapping the popup.
    struct PopHoverCtx {
        GtkWidget* box = nullptr;
        GtkWidget* hovered = nullptr;
        bool hasFirst = false;
        double lastX = -1.0;
        double lastY = -1.0;
    };
    auto* hctx = new PopHoverCtx{box, nullptr, false, -1.0, -1.0};
    GtkEventController* mctrl = gtk_event_controller_motion_new();
    auto onMotion = +[](GtkEventControllerMotion*, double mx, double my, gpointer d) {
        auto* c = static_cast<PopHoverCtx*>(d);
        if (!c || !c->box) return;
        if (!c->hasFirst) {
            c->hasFirst = true;
            c->lastX = mx;
            c->lastY = my;
            return;
        }
        if (std::hypot(mx - c->lastX, my - c->lastY) < 1.5) return;
        c->lastX = mx;
        c->lastY = my;
        GtkWidget* picked = gtk_widget_pick(c->box, mx, my, GTK_PICK_DEFAULT);
        GtkWidget* btn = nullptr;
        for (GtkWidget* w = picked; w && w != c->box; w = gtk_widget_get_parent(w)) {
            if (gtk_widget_has_css_class(w, "desk-ctx-item")) {
                btn = w;
                break;
            }
        }
        if (btn != c->hovered) {
            if (c->hovered) gtk_widget_remove_css_class(c->hovered, "sl-hover");
            c->hovered = btn;
            if (c->hovered) gtk_widget_add_css_class(c->hovered, "sl-hover");
        }
    };
    auto onLeave = +[](GtkEventControllerMotion*, gpointer d) {
        auto* c = static_cast<PopHoverCtx*>(d);
        if (c && c->hovered) {
            gtk_widget_remove_css_class(c->hovered, "sl-hover");
            c->hovered = nullptr;
        }
    };
    g_signal_connect(mctrl, "motion", G_CALLBACK(onMotion), hctx);
    g_signal_connect(mctrl, "leave", G_CALLBACK(onLeave), hctx);
    g_object_set_data_full(G_OBJECT(box), "sl-hover-ctx", hctx, +[](gpointer d) {
        delete static_cast<PopHoverCtx*>(d);
    });
    gtk_widget_add_controller(box, mctrl);

    *outBox = box;
    return pop;
}

static void openDesktopMenu(DesktopState* st, DeskMonitor* dm, double x, double y) {
    GtkWidget* box = nullptr;
    GtkWidget* pop = createBasePopover(st, dm, x, y, &box);
    if (!pop) return;
    std::string conn = dm ? dm->connector : "";

    addCtxAction(box, pop, tr(st, "desktop.new_folder", "Nova Pasta"), [st, conn, x, y]() {
        g_idle_add(+[](gpointer d) -> gboolean {
            auto* p = static_cast<std::tuple<DesktopState*, std::string, double, double>*>(d);
            auto [s, c, px, py] = *p;
            delete p;
            DeskMonitor* targetDm = findMonitorByName(s, c);
            if (!targetDm) targetDm = getPrimaryDeskMonitor(s);
            showPromptName(s, targetDm,
                           tr(s, "desktop.folder_prompt", "Nome da Nova Pasta"),
                           tr(s, "desktop.default_folder", "Nova Pasta"),
                           [s, c, px, py](const std::string& nm) {
                               DeskMonitor* tdm = findMonitorByName(s, c);
                               if (!tdm) tdm = getPrimaryDeskMonitor(s);
                               createFolder(s, nm, tdm, static_cast<int>(std::lround(px)), static_cast<int>(std::lround(py)));
                           },
                           px, py);
            return G_SOURCE_REMOVE;
        }, new std::tuple<DesktopState*, std::string, double, double>(st, conn, x, y));
    });

    addCtxSep(box);

    addCtxAction(box, pop, tr(st, "desktop.cleanup", "Alinhar à Grade"), [st]() {
        applyGridCleanUp(st);
    });
    std::string snapLbl = (st->snapToGrid ? "✓  " : "     ") +
                          tr(st, "desktop.snap_to_grid", "Manter Alinhado à Grade");
    addCtxAction(box, pop, snapLbl, [st]() {
        st->snapToGrid = !st->snapToGrid;
        saveSettingField("desktop_snap_to_grid", st->snapToGrid);
        if (st->snapToGrid) applyGridCleanUp(st);
    });

    addCtxSep(box);

    addCtxAction(box, pop, tr(st, "desktop.sort_name", "Ordenar por Nome"), [st]() { applySortFromAnchor(st, "name"); });
    addCtxAction(box, pop, tr(st, "desktop.sort_type", "Ordenar por Tipo"), [st]() { applySortFromAnchor(st, "type"); });
    addCtxAction(box, pop, tr(st, "desktop.sort_date", "Ordenar por Data"), [st]() { applySortFromAnchor(st, "date"); });
    addCtxAction(box, pop, tr(st, "desktop.sort_size", "Ordenar por Tamanho"), [st]() { applySortFromAnchor(st, "size"); });

    addCtxSep(box);

    addCtxAction(box, pop, tr(st, "desktop.open_files", "Abrir nos Arquivos"), [st]() {
        spawnArgv({"nemo", st->desktopDir.string()});
    });
    addCtxAction(box, pop, tr(st, "desktop.open_terminal", "Abrir Terminal Aqui"), [st]() {
        spawnArgv({"kitty", "--directory", st->desktopDir.string()});
    });
    {
        json cfg = loadSettingsJson();
        std::string eng = cfg.value("wallpaper_engine", "retina");
        bool legacyOn = cfg.value("wallpaper_slideshow_enabled", false);
        std::string mode = cfg.value("wallpaper_slideshow_mode", "");
        if (mode != "off" && mode != "images" && mode != "folder") {
            mode = legacyOn ? "images" : "off";
        }
        bool canNext = false;
        if (eng == "retina") {
            if (mode == "folder") {
                std::string f = cfg.value("wallpaper_slideshow_folder", "");
                canNext = !f.empty() && fs::is_directory(f);
            } else if (mode == "images") {
                if (cfg.contains("wallpaper_slideshow_list") && cfg["wallpaper_slideshow_list"].is_array()) {
                    canNext = cfg["wallpaper_slideshow_list"].size() >= 2;
                }
            }
        }
        if (canNext) {
            addCtxAction(box, pop, tr(st, "desktop.next_wp", "Próximo Wallpaper"), []() {
                sl_wallpaper_next();
            });
        }
    }
    addCtxAction(box, pop, tr(st, "desktop.change_wp", "Alterar Plano de Fundo..."), []() {
        spawnArgv({homeDir() + "/.local/bin/snowleopard-settings", "--tab", "wallpaper"});
    });
    addCtxAction(box, pop, tr(st, "desktop.configure", "Ajustes da Área de Trabalho..."), []() {
        spawnArgv({homeDir() + "/.local/bin/snowleopard-settings", "--tab", "desktop"});
    });

    gtk_popover_popup(GTK_POPOVER(pop));
}

static void openItemMenu(DesktopState* st, DeskMonitor* dm, DeskItem* hit, double x, double y) {
    GtkWidget* box = nullptr;
    GtkWidget* pop = createBasePopover(st, dm, x, y, &box);
    if (!pop) return;
    std::string conn = dm ? dm->connector : "";

    if (hit->kind == DeskKind::Trash) {
        addCtxAction(box, pop, tr(st, "desktop.open_trash", "Abrir Lixeira"), [hit]() { openItem(hit); });
        if (hit->trashFull) {
            addCtxSep(box);
            addCtxAction(box, pop, tr(st, "desktop.empty_trash", "Esvaziar Lixeira"), [st]() {
                emptyTrash(st);
            }, true);
        }
        gtk_popover_popup(GTK_POPOVER(pop));
        return;
    }

    if (hit->kind == DeskKind::Mount && hit->mount) {
        GMount* mRef = G_MOUNT(g_object_ref(hit->mount));
        addCtxAction(box, pop, tr(st, "desktop.open", "Abrir"), [hit]() { openItem(hit); });
        addCtxSep(box);
        addCtxAction(box, pop, tr(st, "desktop.eject", "Ejetar / Desmontar"), [st, mRef]() {
            if (g_mount_can_eject(mRef)) {
                g_mount_eject_with_operation(mRef, G_MOUNT_UNMOUNT_NONE, nullptr, nullptr,
                    +[](GObject* src, GAsyncResult* res, gpointer d) {
                        g_mount_eject_with_operation_finish(G_MOUNT(src), res, nullptr);
                        g_object_unref(src);
                        if (g_desk && g_desk == d) scheduleRefresh(g_desk, 150);
                    }, st);
            } else {
                g_mount_unmount_with_operation(mRef, G_MOUNT_UNMOUNT_NONE, nullptr, nullptr,
                    +[](GObject* src, GAsyncResult* res, gpointer d) {
                        g_mount_unmount_with_operation_finish(G_MOUNT(src), res, nullptr);
                        g_object_unref(src);
                        if (g_desk && g_desk == d) scheduleRefresh(g_desk, 150);
                    }, st);
            }
        });
        gtk_popover_popup(GTK_POPOVER(pop));
        return;
    }

    // File / Folder (single or multi-selection)
    auto sel = selectedItems(st);
    std::vector<fs::path> filePaths;
    for (auto* s : sel) {
        if (s->kind == DeskKind::File) filePaths.push_back(s->path);
    }
    if (filePaths.empty()) filePaths.push_back(hit->path);

    if (sel.size() <= 1) {
        fs::path p = hit->path;
        addCtxAction(box, pop, tr(st, "desktop.open", "Abrir"), [hit]() { openItem(hit); });
        addCtxAction(box, pop, tr(st, "desktop.rename", "Renomear"), [st, conn, p, x, y]() {
            g_idle_add(+[](gpointer d) -> gboolean {
                auto* t = static_cast<std::tuple<DesktopState*, std::string, fs::path, double, double>*>(d);
                auto [s, c, path, px, py] = *t;
                delete t;
                DeskMonitor* targetDm = findMonitorByName(s, c);
                if (!targetDm) targetDm = getPrimaryDeskMonitor(s);
                showPromptName(s, targetDm,
                               tr(s, "desktop.rename", "Renomear"),
                               path.filename().string(),
                               [s, path](const std::string& nm) { renameItem(s, path, nm); },
                               px, py);
                return G_SOURCE_REMOVE;
            }, new std::tuple<DesktopState*, std::string, fs::path, double, double>(st, conn, p, x, y));
        });
    } else {
        std::string openLbl = tr(st, "desktop.open", "Abrir") + " (" + std::to_string(sel.size()) + ")";
        addCtxAction(box, pop, openLbl, [sel]() {
            for (auto* s : sel) openItem(s);
        });
    }

    addCtxSep(box);
    std::string trashLbl = (filePaths.size() > 1)
        ? tr(st, "desktop.trash", "Mover para a Lixeira") + " (" + std::to_string(filePaths.size()) + ")"
        : tr(st, "desktop.trash", "Mover para a Lixeira");
    addCtxAction(box, pop, trashLbl, [st, filePaths]() {
        trashItems(st, filePaths);
    }, true);

    gtk_popover_popup(GTK_POPOVER(pop));
}

static GtkWidget* resolveGIconWidget(DesktopState* st, GIcon* gicon, const char* fallbackName) {
    if (st->theme && gicon) {
        if (GtkIconPaintable* paint = gtk_icon_theme_lookup_by_gicon(
                st->theme, gicon, 64, 2, GTK_TEXT_DIR_NONE, static_cast<GtkIconLookupFlags>(0))) {
            GtkWidget* img = gtk_image_new_from_paintable(GDK_PAINTABLE(paint));
            gtk_image_set_pixel_size(GTK_IMAGE(img), 52);
            g_object_unref(paint);
            return img;
        }
    }
    GtkWidget* img = gtk_image_new_from_icon_name(fallbackName);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 52);
    return img;
}

static GtkWidget* resolveItemIcon(DesktopState* st, const DeskItem* it) {
    if (it->kind == DeskKind::Trash) {
        const char* ic = it->trashFull ? "user-trash-full" : "user-trash";
        GIcon* gi = g_themed_icon_new_with_default_fallbacks(ic);
        GtkWidget* img = resolveGIconWidget(st, gi, ic);
        g_object_unref(gi);
        return img;
    }
    if (it->kind == DeskKind::Mount && it->mount) {
        GIcon* gi = g_mount_get_icon(it->mount);
        GtkWidget* img = resolveGIconWidget(st, gi, "drive-harddisk");
        if (gi) g_object_unref(gi);
        return img;
    }

    std::vector<std::string> cands;
    if (it->isDir) {
        cands.push_back("folder");
    } else {
        gboolean uncertain = FALSE;
        gchar* ctype = g_content_type_guess(it->path.filename().string().c_str(), nullptr, 0, &uncertain);
        if (ctype) {
            GIcon* gicon = g_content_type_get_icon(ctype);
            if (gicon && G_IS_THEMED_ICON(gicon)) {
                const gchar* const* names = g_themed_icon_get_names(G_THEMED_ICON(gicon));
                if (names) {
                    for (int i = 0; names[i]; ++i) cands.push_back(names[i]);
                }
            }
            if (gicon) g_object_unref(gicon);
            g_free(ctype);
        }
        cands.push_back("text-x-generic");
        cands.push_back("application-octet-stream");
    }

    if (st->theme) {
        for (const auto& ic : cands) {
            if (gtk_icon_theme_has_icon(st->theme, ic.c_str())) {
                if (GtkIconPaintable* paint = gtk_icon_theme_lookup_icon(
                        st->theme, ic.c_str(), nullptr, 64, 2, GTK_TEXT_DIR_NONE, static_cast<GtkIconLookupFlags>(0))) {
                    GtkWidget* img = gtk_image_new_from_paintable(GDK_PAINTABLE(paint));
                    gtk_image_set_pixel_size(GTK_IMAGE(img), 52);
                    g_object_unref(paint);
                    return img;
                }
            }
        }
    }
    GtkWidget* img = gtk_image_new_from_icon_name(it->isDir ? "folder" : "text-x-generic");
    gtk_image_set_pixel_size(GTK_IMAGE(img), 52);
    return img;
}

static void refreshItems(DesktopState* st) {
    if (!st || st->monitors.empty()) return;
    DeskMonitor* prim = getPrimaryDeskMonitor(st);
    if (!prim || !prim->fixed) return;

    // Remember previously selected keys
    std::set<std::string> prevSel;
    for (auto* it : st->items) {
        if (it->selected) prevSel.insert(it->key);
    }

    freeItems(st);

    std::error_code ec;
    // 1. Files & folders in desktopDir
    if (fs::is_directory(st->desktopDir, ec)) {
        for (const auto& ent : fs::directory_iterator(st->desktopDir, ec)) {
            std::string nm = ent.path().filename().string();
            if (nm.empty() || nm[0] == '.') continue;
            // Re-verify existence to avoid dangling entries
            std::error_code stEc;
            if (!fs::exists(ent.path(), stEc)) continue;

            auto* it = new DeskItem();
            it->key = "file:" + nm;
            it->kind = DeskKind::File;
            it->label = nm;
            it->path = ent.path();
            it->isDir = fs::is_directory(ent.path(), stEc);
            it->extLower = it->isDir ? "" : toLowerAscii(ent.path().extension().string());
            if (!it->isDir) {
                it->sizeBytes = static_cast<uint64_t>(fs::file_size(ent.path(), stEc));
            }
            struct stat sbuf{};
            if (stat(ent.path().c_str(), &sbuf) == 0) {
                it->mtimeSec = static_cast<int64_t>(sbuf.st_mtime);
            }
            st->items.push_back(it);
        }
    }

    // 2. Mounted drives / volumes
    if (st->showDrives && st->volMonitor) {
        GList* mounts = g_volume_monitor_get_mounts(st->volMonitor);
        for (GList* l = mounts; l; l = l->next) {
            GMount* m = G_MOUNT(l->data);
            if (!isMountVisible(m)) continue;
            GFile* root = g_mount_get_root(m);
            char* cpath = root ? g_file_get_path(root) : nullptr;
            char* cname = g_mount_get_name(m);
            if (root) g_object_unref(root);
            if (!cpath) {
                if (cname) g_free(cname);
                continue;
            }
            auto* it = new DeskItem();
            std::string mname = cname ? cname : fs::path(cpath).filename().string();
            it->key = "mount:" + mname;
            it->kind = DeskKind::Mount;
            it->label = mname;
            it->path = fs::path(cpath);
            it->isDir = true;
            it->mount = G_MOUNT(g_object_ref(m));
            st->items.push_back(it);
            g_free(cpath);
            if (cname) g_free(cname);
        }
        g_list_free_full(mounts, g_object_unref);
    }

    // 3. Trash icon
    if (st->showTrash) {
        auto* it = new DeskItem();
        it->key = "special:trash";
        it->kind = DeskKind::Trash;
        it->label = tr(st, "desktop.trash_name", "Lixeira");
        it->isDir = true;
        it->trashFull = isTrashNonEmpty(st);
        st->items.push_back(it);
    }

    // Compute positions per monitor: honor saved monitor & coords first, then place new items on primary monitor
    std::unordered_map<DeskMonitor*, std::set<std::pair<int, int>>> usedByMon;
    std::vector<DeskItem*> unplaced;

    for (auto* it : st->items) {
        auto found = st->savedPos.find(it->key);
        if (found != st->savedPos.end()) {
            DeskMonitor* targetMon = findMonitorByName(st, found->second.monitor);
            if (!targetMon) targetMon = prim;
            int cols = 1, rows = 1, cw = 1920, ch = 982;
            getGridDimsForMonitor(targetMon, cols, rows, cw, ch);
            it->owner = targetMon;
            it->monitorName = targetMon->connector;
            it->x = std::clamp(found->second.x, 0, std::max(0, cw - ICON_W));
            it->y = std::clamp(found->second.y, 0, std::max(0, ch - ICON_H));
            it->hasSavedPos = true;
            int c = 0, r = 0;
            nearestGridCell(st, it->x, it->y, cols, rows, cw, ch, c, r);
            usedByMon[targetMon].insert({c, r});
        } else {
            unplaced.push_back(it);
        }
    }

    if (!unplaced.empty()) {
        int cols = 1, rows = 1, cw = 1920, ch = 982;
        getGridDimsForMonitor(prim, cols, rows, cw, ch);
        auto& used = usedByMon[prim];
        compareAndSortItems(st, unplaced);
        for (auto* it : unplaced) {
            it->owner = prim;
            it->monitorName = prim->connector;
            auto [fc, fr] = firstFreeCell(cols, rows, used);
            used.insert({fc, fr});
            cellToPixel(st, fc, fr, cw, ch, it->x, it->y);
        }
    }

    // Build widgets cleanly (plain GtkBox -> zero Adwaita button border/hover box!)
    for (auto* it : st->items) {
        DeskMonitor* owner = it->owner ? it->owner : prim;
        it->owner = owner;
        it->monitorName = owner->connector;

        GtkWidget* col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_widget_add_css_class(col, "desk-item");
        gtk_widget_set_size_request(col, ICON_W, -1);
        gtk_widget_set_halign(col, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(col, GTK_ALIGN_START);

        GtkWidget* ico = resolveItemIcon(st, it);
        gtk_widget_set_halign(ico, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(col), ico);

        GtkWidget* lbl = gtk_label_new(it->label.c_str());
        gtk_widget_add_css_class(lbl, "desk-label");
        gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(lbl), 13);
        gtk_label_set_lines(GTK_LABEL(lbl), 2);
        gtk_label_set_wrap(GTK_LABEL(lbl), TRUE);
        gtk_label_set_justify(GTK_LABEL(lbl), GTK_JUSTIFY_CENTER);
        gtk_box_append(GTK_BOX(col), lbl);

        it->widget = col;
        if (prevSel.count(it->key)) setItemSelected(it, true);

        gtk_fixed_put(GTK_FIXED(owner->fixed), col, it->x, it->y);
    }

    // Keep savedPos pruned to currently existing keys only when items change
    savePositions(st);
}

static void scheduleRefresh(DesktopState* st, guint delayMs) {
    if (!st) return;
    if (st->refreshTimer) g_source_remove(st->refreshTimer);
    st->refreshTimer = g_timeout_add(delayMs, +[](gpointer d) -> gboolean {
        auto* s = static_cast<DesktopState*>(d);
        s->refreshTimer = 0;
        refreshItems(s);
        return G_SOURCE_REMOVE;
    }, st);
}

static void drawMarquee(GtkDrawingArea*, cairo_t* cr, int areaW, int areaH, gpointer d) {
    auto* dm = static_cast<DeskMonitor*>(d);
    auto* st = g_desk;
    if (!st || !dm || !st->isMarquee) return;
    double gx0 = std::min(st->marqueeX0, st->marqueeX1);
    double gy0 = std::min(st->marqueeY0, st->marqueeY1);
    double gx1 = std::max(st->marqueeX0, st->marqueeX1);
    double gy1 = std::max(st->marqueeY0, st->marqueeY1);
    if (gx1 - gx0 < 2.0 && gy1 - gy0 < 2.0) return;

    double lx0 = gx0 - dm->gx;
    double ly0 = gy0 - (dm->gy + dm->topMargin);
    double lx1 = gx1 - dm->gx;
    double ly1 = gy1 - (dm->gy + dm->topMargin);
    if (lx1 < 0.0 || ly1 < 0.0 || lx0 > areaW || ly0 > areaH) return;

    double r = st->pal.r / 255.0;
    double g = st->pal.g / 255.0;
    double b = st->pal.b / 255.0;
    cairo_set_source_rgba(cr, r, g, b, 0.22);
    cairo_rectangle(cr, lx0, ly0, lx1 - lx0, ly1 - ly0);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, r, g, b, 0.85);
    cairo_set_line_width(cr, 1.3);
    cairo_stroke(cr);
}

static void loadSettingsAndApply(DesktopState* st) {
    json cfg = loadSettingsJson();
    st->loc = loadLocaleMap(getLocaleCode(cfg));
    st->pal = buildAccentPal(cfg.value("accent_color", "#2080eb"));
    st->desktopDir = resolveDesktopDir();
    st->trashFilesDir = fs::path(homeDir()) / ".local/share/Trash/files";

    std::string anc = cfg.value("desktop_anchor", "top-right");
    if (anc != "top-left" && anc != "top-right" && anc != "bottom-left" && anc != "bottom-right") {
        anc = "top-right";
    }
    st->anchor        = anc;
    st->snapToGrid    = cfg.value("desktop_snap_to_grid", true);
    st->showTrash     = cfg.value("desktop_show_trash", true);
    st->showDrives    = cfg.value("desktop_show_drives", true);
    st->sortBy        = cfg.value("desktop_sort_by", "name");
    st->primaryOutput = cfg.value("primary_output", "");
    st->dockMonitor   = cfg.value("dock_monitor", "primary");

    std::string themeName = cfg.value("icon_theme", "WhiteSur");
    bool dark = cfg.value("dark_mode", false);
    st->darkMode = dark;
    st->blurOff  = (cfg.value("blur_mode", "static") == "off");
    if (themeName == "WhiteSur") themeName = dark ? "WhiteSur-dark" : "WhiteSur-light";
    if (!st->theme) {
        st->theme = gtk_icon_theme_new();
        gtk_icon_theme_add_search_path(st->theme, (homeDir() + "/.local/share/icons").c_str());
        gtk_icon_theme_add_search_path(st->theme, "/usr/share/icons");
    }
    gtk_icon_theme_set_theme_name(st->theme, themeName.c_str());
    applyDesktopCss(st);
}

static void syncDesktopMonitors(DesktopState* st);

static void reloadDesktop(DesktopState* st) {
    if (!st) return;
    loadSettingsAndApply(st);
    syncDesktopMonitors(st);
    loadPositions(st);
    refreshItems(st);
}

static gboolean onDeskSocket(GIOChannel*, GIOCondition, gpointer d) {
    auto* st = static_cast<DesktopState*>(d);
    char buf[128];
    ssize_t n = recv(st->sockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg(buf);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == ' ')) msg.pop_back();

    if (msg == "reload") {
        reloadDesktop(st);
    } else if (msg == "refresh") {
        refreshItems(st);
    } else if (msg == "cleanup") {
        loadSettingsAndApply(st);
        applyGridCleanUp(st);
    } else if (msg.rfind("sort:", 0) == 0) {
        std::string mode = msg.substr(5);
        loadSettingsAndApply(st);
        applySortFromAnchor(st, mode);
    }
    return G_SOURCE_CONTINUE;
}

static bool isDockMonitor(DesktopState* st, DeskMonitor* dm) {
    if (!st || !dm) return false;
    if (!st->dockMonitor.empty() && st->dockMonitor != "primary" && st->dockMonitor != "cursor") {
        return dm->connector == st->dockMonitor;
    }
    DeskMonitor* prim = getPrimaryDeskMonitor(st);
    return dm == prim;
}

static void updateDeskMonitorMargins(DesktopState* st, DeskMonitor* dm) {
    if (!st || !dm || !dm->window) return;
    dm->topMargin = 32;
    dm->botMargin = isDockMonitor(st, dm) ? 66 : 16;
    if (gtk_layer_is_supported()) {
        gtk_layer_set_margin(dm->window, GTK_LAYER_SHELL_EDGE_TOP, dm->topMargin);
        gtk_layer_set_margin(dm->window, GTK_LAYER_SHELL_EDGE_BOTTOM, dm->botMargin);
    }
}

static void updateDeskMonitorGeometry(DeskMonitor* dm, int fallbackIdx) {
    if (!dm || !dm->mon) return;
    const char* conn = gdk_monitor_get_connector(dm->mon);
    dm->connector = (conn && conn[0] != '\0') ? std::string(conn) : ("mon-" + std::to_string(fallbackIdx));
    GdkRectangle geo{};
    gdk_monitor_get_geometry(dm->mon, &geo);
    dm->gx = geo.x;
    dm->gy = geo.y;
    dm->gw = std::max(1, geo.width);
    dm->gh = std::max(1, geo.height);
}

static void destroyDeskMonitor(DesktopState* st, DeskMonitor* dm) {
    if (!dm) return;
    if (st && st->activePopover && dm->overlay &&
        gtk_widget_get_parent(st->activePopover) == dm->overlay) {
        closeActivePopover(st);
    }
    if (st) {
        if (st->dragSrcMon == dm) {
            st->dragActive = false;
            st->isMarquee = false;
            st->dragSrcMon = nullptr;
            st->dragHitItem = nullptr;
            st->dragOrigins.clear();
        }
        for (auto* it : st->items) {
            if (it->owner == dm) {
                it->owner = nullptr;
                it->widget = nullptr;
            }
        }
    }
    if (dm->mon) {
        if (dm->geoNotifyId) {
            g_signal_handler_disconnect(dm->mon, dm->geoNotifyId);
            dm->geoNotifyId = 0;
        }
        g_object_unref(dm->mon);
        dm->mon = nullptr;
    }
    if (dm->window) {
        gtk_window_destroy(dm->window);
        dm->window = nullptr;
    }
    dm->overlay = nullptr;
    dm->fixed = nullptr;
    dm->marqueeArea = nullptr;
    delete dm;
}

static void moveDragOriginsTo(DesktopState* s, double dx, double dy) {
    if (!s || s->monitors.empty()) return;
    for (auto& [it, ogx, ogy] : s->dragOrigins) {
        if (!it) continue;
        int ngx = ogx + static_cast<int>(std::lround(dx));
        int ngy = ogy + static_cast<int>(std::lround(dy));
        DeskMonitor* dst = findMonitorAtGlobal(s, ngx + ICON_W * 0.5, ngy + ICON_H * 0.5);
        if (!dst) continue;
        int cw = 1920, ch = 982;
        getMonitorCanvasSize(dst, cw, ch);
        int lx = std::clamp(ngx - dst->gx, 0, std::max(0, cw - ICON_W));
        int ly = std::clamp(ngy - (dst->gy + dst->topMargin), 0, std::max(0, ch - ICON_H));
        reparentItemToMonitor(it, dst, lx, ly);
    }
}

static void finishItemMoveAndSave(DesktopState* s) {
    if (!s) return;
    for (auto& [it, ogx, ogy] : s->dragOrigins) {
        if (it && it->widget) gtk_widget_remove_css_class(it->widget, "dragging");
    }
    if (s->snapToGrid) {
        DeskMonitor* prim = getPrimaryDeskMonitor(s);
        std::set<DeskItem*> movedSet;
        std::unordered_map<DeskMonitor*, std::vector<DeskItem*>> movedByMon;
        for (auto& [it, ogx, ogy] : s->dragOrigins) {
            if (!it) continue;
            movedSet.insert(it);
            DeskMonitor* owner = it->owner ? it->owner : prim;
            if (owner) movedByMon[owner].push_back(it);
        }
        std::vector<DesktopState::AnimMove> moves;
        for (auto& [dst, movedList] : movedByMon) {
            int cols = 1, rows = 1, cw = 1920, ch = 982;
            getGridDimsForMonitor(dst, cols, rows, cw, ch);
            std::set<std::pair<int, int>> used;
            // Reserve cells of non-moved items on this monitor
            for (auto* it : s->items) {
                if (movedSet.count(it)) continue;
                DeskMonitor* owner = it->owner ? it->owner : prim;
                if (owner != dst) continue;
                int c = 0, r = 0;
                nearestGridCell(s, it->x, it->y, cols, rows, cw, ch, c, r);
                used.insert({c, r});
            }
            for (auto* it : movedList) {
                int sx = it->x, sy = it->y;
                int c = 0, r = 0;
                nearestGridCell(s, it->x, it->y, cols, rows, cw, ch, c, r);
                auto [fc, fr] = findNearestFreeCell(c, r, cols, rows, used);
                used.insert({fc, fr});
                cellToPixel(s, fc, fr, cw, ch, it->x, it->y);
                it->monitorName = dst->connector;
                it->hasSavedPos = true;
                moves.push_back({it, sx, sy, it->x, it->y});
            }
        }
        startGridAnim(s, std::move(moves));
    }
    savePositions(s);
}

static DeskMonitor* createDeskMonitorWindow(DesktopState* st, GdkMonitor* mon, int idx) {
    auto* dm = new DeskMonitor();
    dm->mon = GDK_MONITOR(g_object_ref(mon));
    updateDeskMonitorGeometry(dm, idx);

    GtkWidget* win = gtk_application_window_new(st->app);
    dm->window = GTK_WINDOW(win);
    gtk_window_set_title(dm->window, ("Desktop " + dm->connector).c_str());
    gtk_widget_add_css_class(win, "desktop-win");
    gtk_window_set_decorated(dm->window, FALSE);
    gtk_window_set_resizable(dm->window, TRUE);

    if (gtk_layer_is_supported()) {
        gtk_layer_init_for_window(dm->window);
        gtk_layer_set_monitor(dm->window, mon);
        gtk_layer_set_namespace(dm->window, "snowleopard-desktop");
        gtk_layer_set_layer(dm->window, GTK_LAYER_SHELL_LAYER_BACKGROUND);
        gtk_layer_set_anchor(dm->window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
        gtk_layer_set_anchor(dm->window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
        gtk_layer_set_anchor(dm->window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
        gtk_layer_set_anchor(dm->window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_layer_set_exclusive_zone(dm->window, -1);
        gtk_layer_set_keyboard_mode(dm->window, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
    }

    dm->overlay = gtk_overlay_new();
    gtk_widget_set_hexpand(dm->overlay, TRUE);
    gtk_widget_set_vexpand(dm->overlay, TRUE);
    gtk_window_set_child(dm->window, dm->overlay);

    dm->fixed = gtk_fixed_new();
    gtk_widget_set_hexpand(dm->fixed, TRUE);
    gtk_widget_set_vexpand(dm->fixed, TRUE);
    gtk_overlay_set_child(GTK_OVERLAY(dm->overlay), dm->fixed);

    dm->marqueeArea = gtk_drawing_area_new();
    gtk_widget_set_hexpand(dm->marqueeArea, TRUE);
    gtk_widget_set_vexpand(dm->marqueeArea, TRUE);
    gtk_widget_set_can_target(dm->marqueeArea, FALSE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(dm->marqueeArea), drawMarquee, dm, nullptr);
    gtk_overlay_add_overlay(GTK_OVERLAY(dm->overlay), dm->marqueeArea);

    // 1. Left-click gesture (double-click open, Ctrl toggle, single select)
    GtkGesture* gClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gClick), 1);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gClick), GTK_PHASE_CAPTURE);
    g_signal_connect(gClick, "pressed", G_CALLBACK(+[](GtkGestureClick* g, int nPress, double x, double y, gpointer d) {
        auto* s = g_desk;
        auto* m = static_cast<DeskMonitor*>(d);
        if (!s || !m) return;
        if (s->activePopover) {
            if (gtk_widget_get_parent(s->activePopover) != m->overlay) {
                closeActivePopover(s);
            }
            return; // let popover handle click-outside
        }
        closeOtherPopovers("desktop");

        GdkModifierType mods = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(g));
        bool ctrl = (mods & GDK_CONTROL_MASK) != 0;

        DeskItem* hit = findItemAt(s, m, x, y);
        if (hit && nPress >= 2) {
            if (!hit->selected) {
                clearSelection(s);
                setItemSelected(hit, true);
            }
            openItem(hit);
            return;
        }
        if (hit && ctrl) {
            setItemSelected(hit, !hit->selected);
        } else if (hit && !hit->selected) {
            clearSelection(s);
            setItemSelected(hit, true);
        } else if (!hit && !ctrl) {
            clearSelection(s);
        }
    }), dm);
    gtk_widget_add_controller(dm->overlay, GTK_EVENT_CONTROLLER(gClick));

    // 2. Left-button drag gesture (continuous global coords across ALL monitors!)
    GtkGesture* gDrag = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gDrag), 1);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gDrag), GTK_PHASE_CAPTURE);

    g_signal_connect(gDrag, "drag-begin", G_CALLBACK(+[](GtkGestureDrag* g, double sx, double sy, gpointer d) {
        auto* s = g_desk;
        auto* m = static_cast<DeskMonitor*>(d);
        if (!s || !m) return;
        if (s->activePopover) {
            s->dragActive = false;
            return;
        }
        GdkModifierType mods = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(g));
        s->dragCtrlHeld = (mods & GDK_CONTROL_MASK) != 0;
        s->dragActive = true;
        s->dragMoved = false;
        s->dragSrcMon = m;
        s->dragStartGX = m->gx + sx;
        s->dragStartGY = m->gy + m->topMargin + sy;
        s->dragOrigins.clear();
        s->marqueeBaseSel.clear();

        DeskItem* hit = findItemAt(s, m, sx, sy);
        // Arquivos usam GtkDragSource (arraste nativo Wayland p/ apps externos + drop interno no desktop)
        if (hit && hit->kind == DeskKind::File) {
            s->dragActive = false;
            return;
        }
        s->dragHitItem = hit;
        if (hit) {
            cancelGridAnim(s);
            s->isMarquee = false;
            if (!hit->selected) {
                if (!s->dragCtrlHeld) clearSelection(s);
                setItemSelected(hit, true);
            }
            DeskMonitor* prim = getPrimaryDeskMonitor(s);
            for (auto* it : s->items) {
                if (!it->selected) continue;
                DeskMonitor* owner = it->owner ? it->owner : prim;
                if (!owner) continue;
                s->dragOrigins.emplace_back(it, owner->gx + it->x, owner->gy + owner->topMargin + it->y);
            }
        } else {
            s->isMarquee = true;
            s->marqueeX0 = s->marqueeX1 = s->dragStartGX;
            s->marqueeY0 = s->marqueeY1 = s->dragStartGY;
            if (s->dragCtrlHeld) {
                for (auto* it : s->items) {
                    if (it->selected) s->marqueeBaseSel.insert(it->key);
                }
            }
        }
    }), dm);

    auto onDragUpdate = +[](GtkGestureDrag*, double dx, double dy, gpointer d) {
        auto* s = g_desk;
        auto* m = static_cast<DeskMonitor*>(d);
        if (!s || !m || !s->dragActive || s->monitors.empty()) return;
        if (!s->dragMoved && (std::fabs(dx) > 4.0 || std::fabs(dy) > 4.0)) {
            s->dragMoved = true;
            if (!s->isMarquee) {
                for (auto& [it, ogx, ogy] : s->dragOrigins) {
                    if (it->widget) gtk_widget_add_css_class(it->widget, "dragging");
                }
            }
        }
        if (!s->dragMoved) return;

        if (s->isMarquee) {
            s->marqueeX1 = s->dragStartGX + dx;
            s->marqueeY1 = s->dragStartGY + dy;
            double x0 = std::min(s->marqueeX0, s->marqueeX1);
            double y0 = std::min(s->marqueeY0, s->marqueeY1);
            double x1 = std::max(s->marqueeX0, s->marqueeX1);
            double y1 = std::max(s->marqueeY0, s->marqueeY1);
            DeskMonitor* prim = getPrimaryDeskMonitor(s);
            for (auto* it : s->items) {
                DeskMonitor* owner = it->owner ? it->owner : prim;
                if (!owner) continue;
                double igx = owner->gx + it->x;
                double igy = owner->gy + owner->topMargin + it->y;
                bool hit = !(igx + ICON_W < x0 || igx > x1 || igy + ICON_H < y0 || igy > y1);
                bool want = hit || (s->dragCtrlHeld && s->marqueeBaseSel.count(it->key) > 0);
                setItemSelected(it, want);
            }
            queueDrawAllMarquees(s);
        } else {
            moveDragOriginsTo(s, dx, dy);
        }
    };
    g_signal_connect(gDrag, "drag-update", G_CALLBACK(onDragUpdate), dm);

    auto onDragEnd = +[](GtkGestureDrag*, double, double, gpointer d) {
        auto* s = g_desk;
        if (!s || !s->dragActive) return;
        s->dragActive = false;

        if (s->isMarquee) {
            s->isMarquee = false;
            queueDrawAllMarquees(s);
            return;
        }

        if (s->dragMoved) {
            finishItemMoveAndSave(s);
        }
        s->dragOrigins.clear();
        s->dragHitItem = nullptr;
        s->dragSrcMon = nullptr;
        (void)d;
    };
    g_signal_connect(gDrag, "drag-end", G_CALLBACK(onDragEnd), dm);
    gtk_widget_add_controller(dm->overlay, GTK_EVENT_CONTROLLER(gDrag));

    // 2b. External DnD drag source for real desktop files (works with Nemo, Discord, Ardia/Chromium Wayland, etc. + internal reposition)
    GtkDragSource* dragSrc = gtk_drag_source_new();
    // GDK_ACTION_COPY + fase bubble + soltar keyboard_mode durante o drag garante compatibilidade com Chromium Ozone Wayland (ex.: Ardia/WhatsApp Web)
    gtk_drag_source_set_actions(dragSrc, GDK_ACTION_COPY);

    auto onExtDragPrepare = +[](GtkDragSource* src, double x, double y, gpointer d) -> GdkContentProvider* {
        auto* s = g_desk;
        auto* m = static_cast<DeskMonitor*>(d);
        if (!s || !m || s->activePopover) return nullptr;

        DeskItem* hit = findItemAt(s, m, x, y);
        if (!hit || hit->kind != DeskKind::File) return nullptr;

        if (!hit->selected) {
            clearSelection(s);
            setItemSelected(hit, true);
        }

        std::vector<GFile*> gfiles;
        std::string uriList;
        std::error_code ec;
        for (auto* it : s->items) {
            if (!it->selected || it->kind != DeskKind::File) continue;
            if (!fs::exists(it->path, ec)) continue;
            GFile* gf = g_file_new_for_path(it->path.c_str());
            if (!gf) continue;
            gfiles.push_back(gf);
            if (gchar* uri = g_file_get_uri(gf)) {
                uriList += uri;
                uriList += "\r\n";
                g_free(uri);
            }
        }
        if (gfiles.empty()) return nullptr;

        GdkFileList* fl = gdk_file_list_new_from_array(gfiles.data(), gfiles.size());
        GdkContentProvider* cpFile = gdk_content_provider_new_typed(GDK_TYPE_FILE_LIST, fl);
        g_boxed_free(GDK_TYPE_FILE_LIST, fl);
        for (GFile* gf : gfiles) g_object_unref(gf);

        GdkContentProvider* cp = cpFile;
        if (!uriList.empty()) {
            GBytes* uriBytes = g_bytes_new(uriList.data(), uriList.size());
            GdkContentProvider* cpUri = gdk_content_provider_new_for_bytes("text/uri-list", uriBytes);
            g_bytes_unref(uriBytes);
            // text/uri-list antes de GdkFileList para compatibilidade com apps XWayland/Electron (ex.: Discord).
            // gdk_content_provider_new_union assume posse (transfer full) dos providers — não dar unref!
            GdkContentProvider* providers[2] = {cpUri, cpFile};
            cp = gdk_content_provider_new_union(providers, 2);
        }

        cancelGridAnim(s);
        s->dragSrcMon = m;
        s->dragHitItem = hit;
        s->dragStartGX = m->gx + x;
        s->dragStartGY = m->gy + m->topMargin + y;
        s->extDropOnDesk = false;
        s->dragOrigins.clear();
        DeskMonitor* prim = getPrimaryDeskMonitor(s);
        for (auto* it : s->items) {
            if (!it->selected) continue;
            DeskMonitor* owner = it->owner ? it->owner : prim;
            if (!owner) continue;
            s->dragOrigins.emplace_back(it, owner->gx + it->x, owner->gy + owner->topMargin + it->y);
        }

        if (hit->widget) {
            if (GdkPaintable* paint = gtk_widget_paintable_new(hit->widget)) {
                int hx = std::clamp(static_cast<int>(std::lround(x - hit->x)), 0, ICON_W);
                int hy = std::clamp(static_cast<int>(std::lround(y - hit->y)), 0, ICON_H);
                gtk_drag_source_set_icon(src, paint, hx, hy);
                g_object_unref(paint);
            }
        }
        return cp;
    };
    g_signal_connect(dragSrc, "prepare", G_CALLBACK(onExtDragPrepare), dm);

    auto onExtDragBegin = +[](GtkDragSource*, GdkDrag*, gpointer d) {
        auto* s = g_desk;
        auto* m = static_cast<DeskMonitor*>(d);
        if (!s) return;
        s->extDragActive = true;
        s->extDropOnDesk = false;
        if (m && m->window && gtk_layer_is_supported()) {
            gtk_layer_set_keyboard_mode(m->window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
        }
        for (auto& [it, ogx, ogy] : s->dragOrigins) {
            if (it && it->widget) gtk_widget_add_css_class(it->widget, "dragging");
        }
    };
    g_signal_connect(dragSrc, "drag-begin", G_CALLBACK(onExtDragBegin), dm);

    auto onExtDragEnd = +[](GtkDragSource*, GdkDrag*, gboolean, gpointer d) {
        auto* s = g_desk;
        auto* m = static_cast<DeskMonitor*>(d);
        if (!s) return;
        if (m && m->window && gtk_layer_is_supported()) {
            gtk_layer_set_keyboard_mode(m->window, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
        }
        for (auto& [it, ogx, ogy] : s->dragOrigins) {
            if (it && it->widget) gtk_widget_remove_css_class(it->widget, "dragging");
        }
        if (s->extDragActive && !s->extDropOnDesk) {
            // Garante que o ícone permaneça na posição original caso o drop tenha sido externo ou cancelado
            moveDragOriginsTo(s, 0.0, 0.0);
        }
        s->extDragActive = false;
        s->extDropOnDesk = false;
        s->dragOrigins.clear();
        s->dragHitItem = nullptr;
        s->dragSrcMon = nullptr;
    };
    g_signal_connect(dragSrc, "drag-end", G_CALLBACK(onExtDragEnd), dm);
    gtk_widget_add_controller(dm->overlay, GTK_EVENT_CONTROLLER(dragSrc));

    // 2c. Internal drop target so dragging a file over empty desktop repositions/snaps it cleanly
    // Não move o widget real durante motion para não duplicar visualmente com o ícone flutuante do drag;
    // os originais ficam esmaecidos (.dragging) e são reposicionados somente ao soltar no desktop.
    GtkDropTarget* dropTgt = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
    g_signal_connect(dropTgt, "accept", G_CALLBACK(+[](GtkDropTarget*, GdkDrop*, gpointer) -> gboolean {
        return (g_desk && g_desk->extDragActive) ? TRUE : FALSE;
    }), dm);
    g_signal_connect(dropTgt, "motion", G_CALLBACK(+[](GtkDropTarget*, double, double, gpointer) -> GdkDragAction {
        return (g_desk && g_desk->extDragActive) ? GDK_ACTION_COPY : static_cast<GdkDragAction>(0);
    }), dm);
    g_signal_connect(dropTgt, "drop", G_CALLBACK(+[](GtkDropTarget*, const GValue*, double x, double y, gpointer d) -> gboolean {
        auto* s = g_desk;
        auto* m = static_cast<DeskMonitor*>(d);
        if (!s || !m || !s->extDragActive) return FALSE;
        double dx = (m->gx + x) - s->dragStartGX;
        double dy = (m->gy + m->topMargin + y) - s->dragStartGY;
        moveDragOriginsTo(s, dx, dy);
        s->extDropOnDesk = true;
        finishItemMoveAndSave(s);
        return TRUE;
    }), dm);
    gtk_widget_add_controller(dm->overlay, GTK_EVENT_CONTROLLER(dropTgt));

    // 3. Right-click gesture (context menu on ANY monitor's desktop or item)
    GtkGesture* gRight = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gRight), 3);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gRight), GTK_PHASE_CAPTURE);
    g_signal_connect(gRight, "pressed", G_CALLBACK(+[](GtkGestureClick*, int, double x, double y, gpointer d) {
        auto* s = g_desk;
        auto* m = static_cast<DeskMonitor*>(d);
        if (!s || !m) return;
        closeOtherPopovers("desktop");
        DeskItem* hit = findItemAt(s, m, x, y);
        if (hit) {
            if (!hit->selected) {
                clearSelection(s);
                setItemSelected(hit, true);
            }
            openItemMenu(s, m, hit, x, y);
        } else {
            openDesktopMenu(s, m, x, y);
        }
    }), dm);
    gtk_widget_add_controller(dm->overlay, GTK_EVENT_CONTROLLER(gRight));

    // 4. Keyboard shortcuts (Ctrl+A, Delete, Enter, Escape)
    GtkEventController* kCtrl = gtk_event_controller_key_new();
    g_signal_connect(kCtrl, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType state, gpointer d) -> gboolean {
        auto* s = static_cast<DesktopState*>(d);
        if (!s || s->activePopover) return FALSE;
        bool ctrl = (state & GDK_CONTROL_MASK) != 0;
        if (ctrl && (keyval == GDK_KEY_a || keyval == GDK_KEY_A)) {
            for (auto* it : s->items) setItemSelected(it, true);
            return TRUE;
        }
        if (keyval == GDK_KEY_Escape) {
            clearSelection(s);
            return TRUE;
        }
        if (keyval == GDK_KEY_Delete || keyval == GDK_KEY_KP_Delete) {
            std::vector<fs::path> toTrash;
            for (auto* it : selectedItems(s)) {
                if (it->kind == DeskKind::File) toTrash.push_back(it->path);
            }
            if (!toTrash.empty()) {
                trashItems(s, toTrash);
                return TRUE;
            }
        }
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
            auto sel = selectedItems(s);
            if (!sel.empty()) {
                for (auto* it : sel) openItem(it);
                return TRUE;
            }
        }
        return FALSE;
    }), st);
    gtk_widget_add_controller(win, kCtrl);

    dm->geoNotifyId = g_signal_connect(mon, "notify::geometry", G_CALLBACK(+[](GObject*, GParamSpec*, gpointer d) {
        auto* s = g_desk;
        auto* m = static_cast<DeskMonitor*>(d);
        if (!s || !m) return;
        updateDeskMonitorGeometry(m, 0);
        for (auto* other : s->monitors) updateDeskMonitorMargins(s, other);
        scheduleRefresh(s, 120);
    }), dm);

    gtk_window_present(dm->window);
    return dm;
}

static void syncDesktopMonitors(DesktopState* st) {
    if (!st || !st->app) return;
    GdkDisplay* display = gdk_display_get_default();
    if (!display) return;
    GListModel* list = gdk_display_get_monitors(display);
    if (!list) return;

    guint n = g_list_model_get_n_items(list);
    std::vector<GdkMonitor*> live;
    live.reserve(n);
    for (guint i = 0; i < n; ++i) {
        if (auto* mon = GDK_MONITOR(g_list_model_get_item(list, i))) {
            live.push_back(mon);
        }
    }

    // Remove monitors that are no longer connected
    for (auto it = st->monitors.begin(); it != st->monitors.end(); ) {
        bool found = (std::find(live.begin(), live.end(), (*it)->mon) != live.end());
        if (!found) {
            destroyDeskMonitor(st, *it);
            it = st->monitors.erase(it);
        } else {
            ++it;
        }
    }

    // Update existing or create newly connected monitors
    for (guint i = 0; i < live.size(); ++i) {
        GdkMonitor* mon = live[i];
        DeskMonitor* existing = nullptr;
        for (auto* dm : st->monitors) {
            if (dm->mon == mon) { existing = dm; break; }
        }
        if (existing) {
            updateDeskMonitorGeometry(existing, static_cast<int>(i));
        } else {
            st->monitors.push_back(createDeskMonitorWindow(st, mon, static_cast<int>(i)));
        }
        g_object_unref(mon);
    }

    // Apply top/bottom margins once primary/dock monitor is known
    for (auto* dm : st->monitors) {
        updateDeskMonitorMargins(st, dm);
    }
}

} // namespace

extern "C" void sl_desktop_init(GtkApplication* app) {
    g_desk = new DesktopState();
    auto* st = g_desk;
    st->app = app;

    loadSettingsAndApply(st);
    loadPositions(st);
    syncDesktopMonitors(st);

    if (GdkDisplay* display = gdk_display_get_default()) {
        if (GListModel* list = gdk_display_get_monitors(display)) {
            st->monChangedId = g_signal_connect(list, "items-changed", G_CALLBACK(+[](GListModel*, guint, guint, guint, gpointer d) {
                auto* s = static_cast<DesktopState*>(d);
                syncDesktopMonitors(s);
                scheduleRefresh(s, 150);
            }), st);
        }
    }

    // 5. Monitors: desktop directory (with WATCH_MOVES!), Trash directory, and mounted volumes
    GFile* gdir = g_file_new_for_path(st->desktopDir.c_str());
    st->monitor = g_file_monitor_directory(gdir, G_FILE_MONITOR_WATCH_MOVES, nullptr, nullptr);
    g_object_unref(gdir);
    if (st->monitor) {
        g_signal_connect(st->monitor, "changed", G_CALLBACK(+[](GFileMonitor*, GFile*, GFile*, GFileMonitorEvent, gpointer d) {
            scheduleRefresh(static_cast<DesktopState*>(d), 70);
        }), st);
    }

    std::error_code ec;
    fs::create_directories(st->trashFilesDir, ec);
    GFile* tdir = g_file_new_for_path(st->trashFilesDir.c_str());
    st->trashMonitor = g_file_monitor_directory(tdir, G_FILE_MONITOR_WATCH_MOVES, nullptr, nullptr);
    g_object_unref(tdir);
    if (st->trashMonitor) {
        g_signal_connect(st->trashMonitor, "changed", G_CALLBACK(+[](GFileMonitor*, GFile*, GFile*, GFileMonitorEvent, gpointer d) {
            scheduleRefresh(static_cast<DesktopState*>(d), 140);
        }), st);
    }

    st->volMonitor = g_volume_monitor_get();
    if (st->volMonitor) {
        auto onVolChange = +[](GVolumeMonitor*, GMount*, gpointer d) {
            scheduleRefresh(static_cast<DesktopState*>(d), 150);
        };
        g_signal_connect(st->volMonitor, "mount-added",   G_CALLBACK(onVolChange), st);
        g_signal_connect(st->volMonitor, "mount-removed", G_CALLBACK(onVolChange), st);
        g_signal_connect(st->volMonitor, "mount-changed", G_CALLBACK(onVolChange), st);
    }

    // 6. Control socket
    std::string sp = runtimeDir() + "/snowleopard-desktop.sock";
    unlink(sp.c_str());
    st->sockFd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (st->sockFd >= 0) {
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
        if (bind(st->sockFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            GIOChannel* ch = g_io_channel_unix_new(st->sockFd);
            g_io_add_watch(ch, G_IO_IN, onDeskSocket, st);
            g_io_channel_unref(ch);
        }
    }

    // Defer initial item layout slightly so GtkOverlay reports real screen dimensions!
    scheduleRefresh(st, 60);
}

extern "C" void sl_desktop_reload() {
    reloadDesktop(g_desk);
}

extern "C" void sl_desktop_shutdown() {
    if (!g_desk) return;
    cancelGridAnim(g_desk);
    if (g_desk->refreshTimer) g_source_remove(g_desk->refreshTimer);
    if (g_desk->monChangedId) {
        if (GdkDisplay* display = gdk_display_get_default()) {
            if (GListModel* list = gdk_display_get_monitors(display)) {
                g_signal_handler_disconnect(list, g_desk->monChangedId);
            }
        }
        g_desk->monChangedId = 0;
    }
    freeItems(g_desk);
    for (auto* dm : g_desk->monitors) {
        destroyDeskMonitor(g_desk, dm);
    }
    g_desk->monitors.clear();
    if (g_desk->monitor) g_object_unref(g_desk->monitor);
    if (g_desk->trashMonitor) g_object_unref(g_desk->trashMonitor);
    if (g_desk->volMonitor) g_object_unref(g_desk->volMonitor);
    if (g_desk->theme) g_object_unref(g_desk->theme);
    if (g_desk->cssProv) g_object_unref(g_desk->cssProv);
    if (g_desk->sockFd >= 0) close(g_desk->sockFd);
    unlink((runtimeDir() + "/snowleopard-desktop.sock").c_str());
    delete g_desk;
    g_desk = nullptr;
}
