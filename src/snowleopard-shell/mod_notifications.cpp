// Snow Leopard Modernized — Native C++17 Notification Center, Banners & D-Bus Daemon
// Direct C++ port of snowleopard-notifications.py inside the unified snowleopard-shell daemon.
// Implements org.freedesktop.Notifications via GIO/GDBus + Today widgets + Calendar auto-reset.

#include "shell.hpp"

#include <ctime>
#include <gio/gio.h>
#include <gtk4-layer-shell.h>
#include <regex>
#include <sys/statvfs.h>
#ifdef SNOWLEOPARD_WITH_WIDGETS
#include <chrono>
#include <memory>
#include <set>
#include <thread>
#endif

namespace {

using namespace sl;

static std::string utf8Upper(const std::string& s) {
    gchar* up = g_utf8_strup(s.c_str(), static_cast<gssize>(s.size()));
    std::string out = up ? std::string(up) : s;
    g_free(up);
    return out;
}

static const char* NOTIF_IFACE_XML = R"XML(
<node>
  <interface name="org.freedesktop.Notifications">
    <method name="GetCapabilities">
      <arg direction="out" name="capabilities" type="as"/>
    </method>
    <method name="Notify">
      <arg direction="in"  name="app_name"        type="s"/>
      <arg direction="in"  name="replaces_id"     type="u"/>
      <arg direction="in"  name="app_icon"        type="s"/>
      <arg direction="in"  name="summary"         type="s"/>
      <arg direction="in"  name="body"            type="s"/>
      <arg direction="in"  name="actions"         type="as"/>
      <arg direction="in"  name="hints"           type="a{sv}"/>
      <arg direction="in"  name="expire_timeout"  type="i"/>
      <arg direction="out" name="id"              type="u"/>
    </method>
    <method name="CloseNotification">
      <arg direction="in"  name="id" type="u"/>
    </method>
    <method name="GetServerInformation">
      <arg direction="out" name="name"         type="s"/>
      <arg direction="out" name="vendor"       type="s"/>
      <arg direction="out" name="version"      type="s"/>
      <arg direction="out" name="spec_version" type="s"/>
    </method>
    <signal name="NotificationClosed">
      <arg name="id"     type="u"/>
      <arg name="reason" type="u"/>
    </signal>
    <signal name="ActionInvoked">
      <arg name="id"         type="u"/>
      <arg name="action_key" type="s"/>
    </signal>
  </interface>
</node>
)XML";

static const char* NC_BASE_CSS = R"CSS(
window.nc-window, window.banner-window {
    background-color: transparent;
    background-image: none;
    color: #161b22;
    font-family: "Inter", "JetBrainsMono Nerd Font", monospace;
}
window.nc-window box.nc-sidebar {
    background-image: linear-gradient(
        to bottom,
        rgba(246, 246, 248, 0.50) 0%,
        rgba(246, 246, 248, 0.50) 100%
    );
    background-color: transparent;
    border-left: 1px solid rgba(255, 255, 255, 0.68);
    box-shadow:
        inset 1px 0 0 rgba(255, 255, 255, 0.72),
        -4px 0 14px rgba(0, 0, 0, 0.22);
    padding: 14px 14px 16px 14px;
}
window.nc-window box.seg-wrap {
    background: rgba(180, 190, 204, 0.45);
    border: 1px solid rgba(110, 122, 140, 0.35);
    border-radius: 7px;
    padding: 2px;
    margin-bottom: 10px;
}
window.nc-window button.seg-btn {
    background: transparent;
    border: none;
    border-radius: 5px;
    padding: 4px 14px;
    color: #28303d;
    font-size: 12px;
    font-weight: 600;
    min-height: 22px;
}
window.nc-window button.seg-btn:hover {
    background: rgba(255, 255, 255, 0.35);
}
window.nc-window button.seg-btn.active {
    color: #ffffff;
    text-shadow: 0 -1px 0 rgba(0, 0, 0, 0.28);
    box-shadow: 0 1px 2px rgba(0, 0, 0, 0.20), inset 0 1px 0 rgba(255, 255, 255, 0.45);
}
window.nc-window box.date-card {
    background: transparent;
    border: none;
    padding: 2px 4px 6px 4px;
    margin-top: 2px;
    margin-bottom: 10px;
}
window.nc-window label.today-date {
    color: #161c26;
    font-size: 20px;
    font-weight: 700;
}
window.nc-window box.hs-card {
    background: rgba(246, 249, 254, 0.56);
    border: 1px solid rgba(255, 255, 255, 0.65);
    border-radius: 11px;
    box-shadow: 0 2px 6px rgba(0, 0, 0, 0.10), inset 0 1px 0 rgba(255, 255, 255, 0.72);
    margin-bottom: 10px;
}
window.nc-window box.hs-card-header {
    background: rgba(226, 232, 242, 0.48);
    border-bottom: 1px solid rgba(0, 0, 0, 0.08);
    border-top-left-radius: 10px;
    border-top-right-radius: 10px;
    padding: 6px 10px;
}
window.nc-window box.hs-card-body {
    padding: 10px 11px;
}
window.nc-window box.notif-bar-card {
    padding: 4px 2px 6px 2px;
}
window.nc-window label.hs-card-header-title,
window.banner-window label.hs-card-header-title {
    color: #465062;
    font-size: 11px;
    font-weight: 700;
    letter-spacing: 0.4px;
}
window.nc-window label.hs-card-time,
window.banner-window label.hs-card-time {
    color: #667084;
    font-size: 10.5px;
    font-weight: 500;
}
window.nc-window label.notif-summary,
window.banner-window label.notif-summary {
    color: #121720;
    font-size: 13px;
    font-weight: 700;
}
window.nc-window label.notif-body,
window.banner-window label.notif-body {
    color: #364152;
    font-size: 12px;
    font-weight: 400;
}
window.nc-window button.card-close-btn,
window.banner-window button.card-close-btn {
    background: transparent;
    border: none;
    border-radius: 99px;
    min-width: 20px;
    min-height: 20px;
    padding: 0 5px;
    color: #5b6678;
    font-size: 13px;
    font-weight: 700;
}
window.nc-window button.card-close-btn:hover,
window.banner-window button.card-close-btn:hover {
    background: rgba(0, 0, 0, 0.10);
    color: #161b22;
}
window.nc-window button.action-pill {
    background-image: linear-gradient(to bottom, rgba(255, 255, 255, 0.88), rgba(232, 238, 246, 0.88));
    border: 1px solid rgba(120, 134, 154, 0.42);
    border-radius: 7px;
    padding: 4px 10px;
    color: #1c2430;
    font-size: 11.5px;
    font-weight: 600;
}
window.nc-window button.action-pill.action-pill-icon {
    padding: 2px 10px;
    font-size: 16px;
}
window.nc-window button.action-pill:disabled {
    background-image: none;
    background-color: rgba(210, 216, 224, 0.42);
    border-color: rgba(120, 134, 154, 0.22);
    color: rgba(40, 48, 61, 0.42);
    opacity: 0.65;
}
window.nc-window dropdown > button,
window.nc-window dropdown button.toggle {
    background-image: linear-gradient(to bottom, rgba(255, 255, 255, 0.88), rgba(232, 238, 246, 0.88));
    border: 1px solid rgba(120, 134, 154, 0.42);
    border-radius: 7px;
    padding: 4px 10px;
    color: #1c2430;
    font-size: 11.5px;
    font-weight: 600;
    box-shadow: 0 1px 2px rgba(0, 0, 0, 0.08);
}
window.nc-window dropdown > button:hover,
window.nc-window dropdown button.toggle:hover {
    background-image: linear-gradient(to bottom, rgba(255, 255, 255, 0.96), rgba(238, 243, 250, 0.96));
    border-color: rgba(90, 110, 138, 0.55);
}
window.nc-window dropdown popover > contents,
window.nc-window dropdown popover listview {
    background-color: rgba(246, 248, 252, 0.96);
    color: #1c2430;
    border-radius: 8px;
}
window.nc-window dropdown popover > contents {
    border: 1px solid rgba(120, 134, 154, 0.38);
    box-shadow: 0 8px 22px rgba(0, 0, 0, 0.18);
    padding: 4px;
}
window.nc-window dropdown popover listview > row {
    border-radius: 6px;
    padding: 4px 8px;
    color: #1c2430;
}
window.nc-window dropdown popover listview > row:hover {
    background-color: rgba(0, 0, 0, 0.07);
}
window.nc-window box.hs-card.editing {
    border: 1px dashed rgba(90, 108, 134, 0.65);
}
window.nc-window box.hs-card.drop-hover {
    border: 2px solid #2080eb;
}
window.nc-window button.widget-hdr-btn {
    background: rgba(255, 255, 255, 0.65);
    border: 1px solid rgba(120, 134, 154, 0.35);
    border-radius: 6px;
    padding: 0 6px;
    min-width: 22px;
    min-height: 20px;
    color: #2c3646;
    font-size: 11px;
    font-weight: 700;
}
window.nc-window button.widget-hdr-btn:hover {
    background: rgba(255, 255, 255, 0.92);
    color: #161b22;
}
window.nc-window box.widget-config-box {
    border-top: 1px solid rgba(0, 0, 0, 0.10);
    padding-top: 8px;
    margin-top: 4px;
}
window.nc-window entry.widget-entry {
    background: rgba(255, 255, 255, 0.92);
    border: 1px solid rgba(120, 134, 154, 0.42);
    border-radius: 7px;
    padding: 4px 8px;
    min-height: 26px;
    color: #1c2430;
    font-size: 11.5px;
}
window.nc-window button.search-result-btn {
    background: rgba(255, 255, 255, 0.58);
    border: 1px solid rgba(120, 134, 154, 0.28);
    border-radius: 6px;
    padding: 4px 8px;
    color: #1c2430;
    font-size: 11.5px;
}
window.nc-window button.search-result-btn:hover {
    background: rgba(255, 255, 255, 0.90);
}
window.nc-window button.edit-widgets-btn {
    margin-top: 4px;
    margin-bottom: 6px;
}
window.nc-window scrollbar,
window.nc-window scrollbar trough {
    background: transparent;
    border: none;
    box-shadow: none;
}
window.nc-window scrollbar slider {
    background: rgba(40, 48, 61, 0.26);
    border-radius: 999px;
    min-width: 6px;
    min-height: 28px;
    margin: 2px;
}
window.nc-window scrollbar slider:hover {
    background: rgba(40, 48, 61, 0.46);
    min-width: 7px;
}
window.nc-window progressbar trough {
    background: rgba(160, 172, 190, 0.38);
    border-radius: 99px;
    min-height: 6px;
}
window.nc-window progressbar progress {
    border-radius: 99px;
    min-height: 6px;
}
window.nc-window label.metric-label { color: #2b3545; font-size: 11.5px; font-weight: 600; }
window.nc-window label.metric-val   { color: #4b586c; font-size: 11px;   font-weight: 600; }
window.nc-window label.empty-label  { color: #546072; font-size: 13px;   font-weight: 600; margin-top: 48px; }
window.nc-window calendar {
    background: transparent;
    border: none;
    color: #1a212c;
    font-size: 12px;
}
window.banner-window box.banner-card {
    background-image: linear-gradient(
        to bottom,
        rgba(250, 250, 252, 0.95) 0%,
        rgba(228, 235, 246, 0.93) 100%
    );
    background-color: transparent;
    border-radius: 14px;
    border: 1px solid rgba(255, 255, 255, 0.78);
    box-shadow: 0 4px 12px rgba(0, 0, 0, 0.20), inset 0 1px 0 rgba(255, 255, 255, 0.85);
    margin: 6px 12px 14px 12px;
    padding: 10px 12px;
}
)CSS";

static const char* NC_DARK_CSS = R"CSS(
window.nc-window, window.banner-window { color: #f0f0f0; }
window.nc-window box.nc-sidebar {
    background-image: linear-gradient(to bottom, rgba(34, 34, 34, 0.84) 0%, rgba(20, 20, 20, 0.82) 100%);
    border-left: 1px solid rgba(255, 255, 255, 0.14);
    box-shadow: inset 1px 0 0 rgba(255, 255, 255, 0.08), -4px 0 18px rgba(0, 0, 0, 0.50);
}
window.nc-window box.seg-wrap { background: rgba(18, 18, 18, 0.62); border-color: rgba(255, 255, 255, 0.13); }
window.nc-window button.seg-btn { color: #d0d0d0; }
window.nc-window button.seg-btn:hover { background: rgba(255, 255, 255, 0.10); }
window.nc-window label.today-date { color: #f2f2f2; }
window.nc-window box.hs-card {
    background: rgba(42, 42, 42, 0.78);
    border: 1px solid rgba(255, 255, 255, 0.12);
    box-shadow: 0 3px 10px rgba(0, 0, 0, 0.32), inset 0 1px 0 rgba(255, 255, 255, 0.07);
}
window.nc-window box.hs-card-header {
    background: rgba(54, 54, 54, 0.68);
    border-bottom: 1px solid rgba(255, 255, 255, 0.10);
}
window.nc-window label.hs-card-header-title,
window.banner-window label.hs-card-header-title { color: #c0c0c0; }
window.nc-window label.hs-card-time,
window.banner-window label.hs-card-time { color: #9a9a9a; }
window.nc-window label.notif-summary,
window.banner-window label.notif-summary { color: #f2f2f2; }
window.nc-window label.notif-body,
window.banner-window label.notif-body { color: #d0d0d0; }
window.nc-window button.card-close-btn,
window.banner-window button.card-close-btn { color: #a6a6a6; }
window.nc-window button.card-close-btn:hover,
window.banner-window button.card-close-btn:hover { background: rgba(255, 255, 255, 0.14); color: #ffffff; }
window.nc-window button.action-pill {
    background-image: linear-gradient(to bottom, rgba(66, 66, 66, 0.88), rgba(48, 48, 48, 0.88));
    border-color: rgba(255, 255, 255, 0.16);
    color: #f0f0f0;
}
window.nc-window button.action-pill:disabled {
    background-image: none;
    background-color: rgba(38, 38, 38, 0.45);
    border-color: rgba(255, 255, 255, 0.08);
    color: rgba(240, 240, 240, 0.35);
    opacity: 0.60;
}
window.nc-window dropdown > button,
window.nc-window dropdown button.toggle {
    background-image: linear-gradient(to bottom, rgba(66, 66, 66, 0.88), rgba(48, 48, 48, 0.88));
    border: 1px solid rgba(255, 255, 255, 0.16);
    color: #f0f0f0;
    box-shadow: none;
}
window.nc-window dropdown > button:hover,
window.nc-window dropdown button.toggle:hover {
    background-image: linear-gradient(to bottom, rgba(76, 76, 76, 0.92), rgba(56, 56, 56, 0.92));
    border-color: rgba(255, 255, 255, 0.24);
}
window.nc-window dropdown popover > contents,
window.nc-window dropdown popover listview {
    background-color: rgba(34, 34, 34, 0.96);
    color: #f0f0f0;
}
window.nc-window dropdown popover > contents {
    border: 1px solid rgba(255, 255, 255, 0.16);
    box-shadow: 0 10px 26px rgba(0, 0, 0, 0.48);
}
window.nc-window dropdown popover listview > row {
    color: #f0f0f0;
}
window.nc-window dropdown popover listview > row:hover {
    background-color: rgba(255, 255, 255, 0.10);
}
window.nc-window box.hs-card.editing {
    border: 1px dashed rgba(255, 255, 255, 0.30);
}
window.nc-window button.widget-hdr-btn {
    background: rgba(54, 54, 54, 0.78);
    border-color: rgba(255, 255, 255, 0.18);
    color: #e8e8e8;
}
window.nc-window button.widget-hdr-btn:hover {
    background: rgba(74, 74, 74, 0.92);
    color: #ffffff;
}
window.nc-window box.widget-config-box {
    border-top-color: rgba(255, 255, 255, 0.12);
}
window.nc-window entry.widget-entry {
    background: rgba(20, 20, 20, 0.88);
    border-color: rgba(255, 255, 255, 0.18);
    color: #f0f0f0;
}
window.nc-window button.search-result-btn {
    background: rgba(46, 46, 46, 0.78);
    border-color: rgba(255, 255, 255, 0.14);
    color: #f0f0f0;
}
window.nc-window button.search-result-btn:hover {
    background: rgba(66, 66, 66, 0.92);
}
window.nc-window scrollbar slider {
    background: rgba(255, 255, 255, 0.22);
}
window.nc-window scrollbar slider:hover {
    background: rgba(255, 255, 255, 0.38);
}
window.nc-window label.metric-label { color: #e4e4e4; }
window.nc-window label.metric-val,
window.nc-window label.empty-label { color: #a0a0a0; }
window.nc-window calendar { color: #f0f0f0; }
window.banner-window box.banner-card {
    background-image: linear-gradient(to bottom, rgba(40, 40, 40, 0.94) 0%, rgba(24, 24, 24, 0.92) 100%);
    border: 1px solid rgba(255, 255, 255, 0.20);
    box-shadow: 0 5px 14px rgba(0, 0, 0, 0.45), inset 0 1px 0 rgba(255, 255, 255, 0.12);
}
)CSS";

struct NotifItem {
    uint32_t    id = 0;
    std::string appName;
    std::string desktopEntry;
    std::string icon;
    std::string summary;
    std::string body;
    std::string timeStr;
};

#ifdef SNOWLEOPARD_WITH_WIDGETS
struct ExtWidgetUi;
#endif

struct NcState {
    static constexpr int SIDEBAR_W     = 356;
    static constexpr int HIDDEN_MARGIN = -344;

    GtkApplication* app         = nullptr;
    GtkCssProvider* cssProv     = nullptr;
    std::string     langCode    = "pt_BR";
    std::map<std::string, std::string> loc;
    bool            dnd         = false;
    uint32_t        nextId      = 1;
    std::vector<NotifItem> notifications;

    // Sidebar widgets
    GtkWindow*  ncWin         = nullptr;
    GtkWindow*  dismissWin    = nullptr;
    GtkWidget*  btnToday      = nullptr;
    GtkWidget*  btnNotifs     = nullptr;
    GtkStack*   stack         = nullptr;
    GtkLabel*   dateLbl       = nullptr;
    GtkLabel*   qcTitleLbl    = nullptr;
    GtkLabel*   dndLbl        = nullptr;
    GtkButton*  dndBtn        = nullptr;
    GtkLabel*   tileLbl       = nullptr;
    GtkButton*  tileBtn       = nullptr;
    GtkButton*  btnShot       = nullptr;
    GtkWidget*  todayBox      = nullptr;
    GtkWidget*  dateCard      = nullptr;
    GtkWidget*  qcCard        = nullptr;
    GtkWidget*  sysCard       = nullptr;
    GtkWidget*  calCard       = nullptr;
    GtkWidget*  editWidgetsWrap = nullptr;
    GtkButton*  editWidgetsBtn  = nullptr;
    bool        editMode      = false;
    std::vector<GtkWidget*> builtinEditBtns;
    GtkLabel*   sysTitleLbl   = nullptr;
    GtkLabel*   cpuNameLbl    = nullptr;
    GtkLabel*   cpuValLbl     = nullptr;
    GtkProgressBar* cpuBar    = nullptr;
    GtkLabel*   ramNameLbl    = nullptr;
    GtkLabel*   ramValLbl     = nullptr;
    GtkProgressBar* ramBar    = nullptr;
    GtkLabel*   diskNameLbl   = nullptr;
    GtkLabel*   diskValLbl    = nullptr;
    GtkProgressBar* diskBar   = nullptr;
    GtkLabel*   calTitleLbl   = nullptr;
    GtkButton*  calTodayBtn   = nullptr;
    GtkWidget*  calBody       = nullptr;
    GtkWidget*  calendar      = nullptr;
#ifdef SNOWLEOPARD_WITH_WIDGETS
    GtkWidget*  extWidgetsBox = nullptr;
    std::vector<std::pair<std::string, GtkWidget*>> extCards;
    std::vector<std::shared_ptr<ExtWidgetUi>> extUis;
    uint64_t    extWidgetsGen = 0;
#endif
    GtkLabel*   notifCountLbl = nullptr;
    GtkButton*  clearBtn      = nullptr;
    GtkWidget*  notifListBox  = nullptr;

    // Sidebar animation state
    guint   ncAnimId      = 0;
    double  ncCurMargin   = HIDDEN_MARGIN;
    double  ncAnimFrom    = HIDDEN_MARGIN;
    double  ncAnimTo      = 0.0;
    gint64  ncAnimStartUs = 0;
    double  ncAnimDurUs   = 210000.0;
    bool    ncIsOpen      = false;

    // Floating Banner widgets & animation state
    GtkWindow*  bannerWin      = nullptr;
    GtkImage*   bannerIcon     = nullptr;
    GtkLabel*   bannerAppLbl   = nullptr;
    GtkLabel*   bannerTimeLbl  = nullptr;
    GtkLabel*   bannerSumLbl   = nullptr;
    std::string banAppName;
    std::string banDesktopEntry;
    GtkLabel*   bannerBodyLbl  = nullptr;
    guint       banAnimId      = 0;
    guint       banHideTid     = 0;
    double      banCurMargin   = -360.0;
    double      banAnimFrom    = -360.0;
    double      banAnimTo      = 0.0;
    gint64      banAnimStartUs = 0;
    double      banAnimDurUs   = 210000.0;
    bool        banClosing     = false;

    // D-Bus & IPC socket
    guint           dbusOwnerId = 0;
    guint           dbusRegId   = 0;
    GDBusNodeInfo*  dbusIntro   = nullptr;
    int             sockFd      = -1;
};

static NcState* g_nc = nullptr;

static std::string tr(NcState* st, const std::string& k, const std::string& def) {
    auto it = st->loc.find(k);
    return (it != st->loc.end() && !it->second.empty()) ? it->second : def;
}

static std::string nowTimeHHMM() {
    std::time_t t = std::time(nullptr);
    std::tm lt{};
    localtime_r(&t, &lt);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", lt.tm_hour, lt.tm_min);
    return buf;
}

static std::string formatLocalizedDate(const std::string& langCode) {
    static const char* PT_WD[] = {"Domingo", "Segunda-feira", "Terça-feira", "Quarta-feira", "Quinta-feira", "Sexta-feira", "Sábado"};
    static const char* PT_MO[] = {"janeiro", "fevereiro", "março", "abril", "maio", "junho", "julho", "agosto", "setembro", "outubro", "novembro", "dezembro"};
    static const char* EN_WD[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char* EN_MO[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};

    std::time_t t = std::time(nullptr);
    std::tm lt{};
    localtime_r(&t, &lt);
    std::ostringstream os;
    if (langCode.rfind("pt", 0) == 0) {
        os << PT_WD[lt.tm_wday % 7] << ", " << lt.tm_mday << " de " << PT_MO[lt.tm_mon % 12];
    } else {
        os << EN_WD[lt.tm_wday % 7] << ", " << EN_MO[lt.tm_mon % 12] << " " << lt.tm_mday;
    }
    return os.str();
}

static std::string cacheFilePath() {
    return homeDir() + "/.cache/snowleopard-notifications.json";
}

static void saveCache(NcState* st) {
    json arr = json::array();
    size_t start = st->notifications.size() > 40 ? st->notifications.size() - 40 : 0;
    for (size_t i = start; i < st->notifications.size(); ++i) {
        const auto& n = st->notifications[i];
        arr.push_back({
            {"id", n.id}, {"app_name", n.appName}, {"desktop_entry", n.desktopEntry},
            {"icon", n.icon}, {"summary", n.summary}, {"body", n.body}, {"time_str", n.timeStr}
        });
    }
    std::error_code ec;
    fs::create_directories(fs::path(cacheFilePath()).parent_path(), ec);
    std::ofstream out(cacheFilePath());
    if (out) out << arr.dump(2) << "\n";
}

static void loadCache(NcState* st) {
    st->notifications.clear();
    std::ifstream in(cacheFilePath());
    if (in) {
        try {
            json arr;
            in >> arr;
            if (arr.is_array()) {
                for (const auto& j : arr) {
                    if (!j.is_object()) continue;
                    NotifItem it;
                    it.id      = j.value("id", 0u);
                    it.appName = j.value("app_name", "Sistema");
                    it.desktopEntry = j.value("desktop_entry", "");
                    it.icon    = j.value("icon", "preferences-system-notifications");
                    it.summary = j.value("summary", "");
                    it.body    = j.value("body", "");
                    it.timeStr = j.value("time_str", "");
                    st->notifications.push_back(std::move(it));
                    if (it.id >= st->nextId) st->nextId = it.id + 1;
                }
            }
        } catch (...) {}
    }
    if (st->notifications.empty()) {
        NotifItem welcome;
        welcome.id      = 1;
        welcome.appName = "Mac OS X Snow Leopard";
        welcome.icon    = "preferences-desktop-theme";
        welcome.summary = "Central de Notificações pronta";
        welcome.body    = "Clique no ícone no canto superior direito ou pressione Super+N.";
        welcome.timeStr = nowTimeHHMM();
        st->notifications.push_back(std::move(welcome));
        st->nextId = 2;
    }
}

static bool isTilingEnabled() {
    std::ifstream in(homeDir() + "/.config/wayfire.ini");
    std::string line;
    while (std::getline(in, line)) {
        size_t p = line.find_first_not_of(" \t");
        if (p == std::string::npos) continue;
        if (line.compare(p, 15, "tile_by_default") == 0) {
            auto eq = line.find('=', p);
            if (eq != std::string::npos) {
                std::string val = line.substr(eq + 1);
                val.erase(std::remove_if(val.begin(), val.end(), ::isspace), val.end());
                return val == "all";
            }
        }
    }
    return false;
}

static void migrateAllWindowsTiling(bool enable) {
    json wsets = wfIpcCall("window-rules/list-wsets");
    json views = wfIpcCall("window-rules/list-views");
    if (!wsets.is_array() || wsets.empty()) return;

    const auto& ws = wsets[0];
    int wsIdx = ws.value("index", 1);
    int curX = 0, gridW = 4;
    if (ws.contains("workspace") && ws["workspace"].is_object()) {
        curX  = ws["workspace"].value("x", 0);
        gridW = std::max(1, ws["workspace"].value("grid_width", 4));
    }

    if (!enable) {
        for (int wx = 0; wx < gridW; ++wx) {
            wfIpcCall("simple-tile/set-layout", {
                {"wset-index", wsIdx},
                {"workspace", {{"x", wx}, {"y", 0}}},
                {"layout", {{"vertical-split", json::array()}}}
            });
        }
        return;
    }

    std::map<int, std::vector<int>> byWs;
    if (views.is_array()) {
        for (const auto& v : views) {
            if (!v.is_object()) continue;
            if (!v.value("mapped", false) || v.value("type", "") != "toplevel" || v.value("minimized", false))
                continue;
            int vid = v.value("id", -1);
            if (vid < 0) continue;
            double cx = 0.0;
            if (v.contains("geometry") && v["geometry"].is_object()) {
                cx = v["geometry"].value("x", 0.0) + v["geometry"].value("width", 100.0) * 0.5;
            }
            int relX = static_cast<int>(std::floor(cx / 1920.0));
            int wx = std::clamp(curX + relX, 0, gridW - 1);
            byWs[wx].push_back(vid);
        }
    }
    for (const auto& [wx, vids] : byWs) {
        if (vids.empty()) continue;
        json layout;
        if (vids.size() == 1) {
            layout = {{"vertical-split", {{{"view-id", vids[0]}, {"weight", 1.0}}}}};
        } else if (vids.size() == 2) {
            layout = {{"vertical-split", {
                {{"view-id", vids[0]}, {"weight", 0.5}},
                {{"view-id", vids[1]}, {"weight", 0.5}}
            }}};
        } else {
            json rightCol = json::array();
            double w = 1.0 / static_cast<double>(vids.size() - 1);
            for (size_t i = 1; i < vids.size(); ++i) {
                rightCol.push_back({{"view-id", vids[i]}, {"weight", w}});
            }
            layout = {{"vertical-split", {
                {{"view-id", vids[0]}, {"weight", 0.52}},
                {{"horizontal-split", rightCol}, {"weight", 0.48}}
            }}};
        }
        wfIpcCall("simple-tile/set-layout", {
            {"wset-index", wsIdx},
            {"workspace", {{"x", wx}, {"y", 0}}},
            {"layout", layout}
        });
    }
}

static void resetCalendarToday(NcState* st) {
    if (!st || !st->calendar) return;
    if (GDateTime* now = g_date_time_new_now_local()) {
#if GTK_CHECK_VERSION(4, 20, 0)
        gtk_calendar_set_date(GTK_CALENDAR(st->calendar), now);
#else
        gtk_calendar_select_day(GTK_CALENDAR(st->calendar), now);
#endif
        g_date_time_unref(now);
    }
}

static void refreshTodayWidgets(NcState* st) {
    if (!st || !st->dateLbl) return;
    gtk_label_set_text(st->dateLbl, formatLocalizedDate(st->langCode).c_str());

    // CPU from /proc/loadavg
    double cpuFrac = 0.12;
    std::string cpuTxt = "12%";
    {
        long cores = std::max(1L, sysconf(_SC_NPROCESSORS_ONLN));
        std::ifstream in("/proc/loadavg");
        double l1 = 0.0;
        if (in >> l1) {
            cpuFrac = std::clamp(l1 / static_cast<double>(cores), 0.03, 1.0);
            cpuTxt = std::to_string(static_cast<int>(cpuFrac * 100.0)) + "%";
        }
    }

    // RAM from /proc/meminfo
    double ramFrac = 0.35;
    std::string ramTxt = "—";
    {
        std::ifstream in("/proc/meminfo");
        std::string line;
        long totalKb = 0, availKb = 0;
        while (std::getline(in, line)) {
            if (line.rfind("MemTotal:", 0) == 0) std::sscanf(line.c_str() + 9, "%ld", &totalKb);
            else if (line.rfind("MemAvailable:", 0) == 0) std::sscanf(line.c_str() + 13, "%ld", &availKb);
        }
        if (totalKb > 0) {
            long usedKb = std::max(0L, totalKb - availKb);
            ramFrac = std::clamp(double(usedKb) / double(totalKb), 0.0, 1.0);
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.1f / %.0f GB", usedKb / 1048576.0, totalKb / 1048576.0);
            ramTxt = buf;
        }
    }

    // Disk from statvfs("/")
    double diskFrac = 0.5;
    std::string freeWord = tr(st, "nc.free", "livres");
    std::string diskTxt = "—";
    {
        struct statvfs sv{};
        if (statvfs("/", &sv) == 0 && sv.f_blocks > 0) {
            double totalB = double(sv.f_blocks) * double(sv.f_frsize);
            double freeB  = double(sv.f_bavail) * double(sv.f_frsize);
            diskFrac = std::clamp((totalB - freeB) / std::max(1.0, totalB), 0.0, 1.0);
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.0f GB %s", freeB / (1024.0 * 1024.0 * 1024.0), freeWord.c_str());
            diskTxt = buf;
        }
    }

    gtk_label_set_text(st->cpuValLbl, cpuTxt.c_str());
    gtk_progress_bar_set_fraction(st->cpuBar, cpuFrac);
    gtk_label_set_text(st->ramValLbl, ramTxt.c_str());
    gtk_progress_bar_set_fraction(st->ramBar, ramFrac);
    gtk_label_set_text(st->diskValLbl, diskTxt.c_str());
    gtk_progress_bar_set_fraction(st->diskBar, diskFrac);

    if (isTilingEnabled()) {
        gtk_button_set_label(st->tileBtn, tr(st, "nc.on", "Ativado").c_str());
        gtk_widget_add_css_class(GTK_WIDGET(st->tileBtn), "active");
    } else {
        gtk_button_set_label(st->tileBtn, tr(st, "nc.off", "Desativado").c_str());
        gtk_widget_remove_css_class(GTK_WIDGET(st->tileBtn), "active");
    }
}

static void rebuildNotificationsList(NcState* st);

static void removeNotification(NcState* st, uint32_t nid) {
    auto& v = st->notifications;
    v.erase(std::remove_if(v.begin(), v.end(), [nid](const NotifItem& x) { return x.id == nid; }), v.end());
    saveCache(st);
    rebuildNotificationsList(st);
}

static std::string toLowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static bool focusNotificationApp(const std::string& appName, const std::string& desktopEntry) {
    std::vector<std::string> needles;
    auto pushNeedle = [&](const std::string& raw) {
        std::string n = toLowerAscii(raw);
        while (!n.empty() && std::isspace(static_cast<unsigned char>(n.front()))) n.erase(n.begin());
        while (!n.empty() && std::isspace(static_cast<unsigned char>(n.back()))) n.pop_back();
        if (n.empty() || n == "sistema" || n == "system" || n == "notify-send") return;
        if (std::find(needles.begin(), needles.end(), n) == needles.end()) needles.push_back(n);
    };
    pushNeedle(desktopEntry);
    pushNeedle(appName);
    if (needles.empty()) return false;

    json views = wfIpcCall("window-rules/list-views");
    if (!views.is_array()) return false;

    int bestId = -1;
    int bestScore = 0;
    bool bestMinimized = false;

    for (const auto& v : views) {
        if (!v.is_object()) continue;
        if (!v.value("mapped", false) || v.value("type", "") != "toplevel") continue;
        int vid = v.value("id", -1);
        if (vid < 0) continue;

        std::string appId = toLowerAscii(v.value("app-id", ""));
        std::string title = toLowerAscii(v.value("title", ""));
        bool minimized = v.value("minimized", false);

        int score = 0;
        for (const auto& nd : needles) {
            if (!appId.empty() && appId == nd) score = std::max(score, 100);
            else if (!appId.empty() && (appId.find(nd) != std::string::npos || nd.find(appId) != std::string::npos))
                score = std::max(score, 70);
            else if (!title.empty() && title.find(nd) != std::string::npos)
                score = std::max(score, 40);
        }
        if (score > bestScore) {
            bestScore = score;
            bestId = vid;
            bestMinimized = minimized;
        }
    }

    if (bestId < 0) return false;
    if (bestMinimized) {
        wfIpcCall("wm-actions/set-minimized", {{"view_id", bestId}, {"state", false}});
    }
    wfIpcCall("window-rules/focus-view", {{"id", bestId}});
    return true;
}

static void ncAnimateClose(NcState* st);
static void bannerAnimateHide(NcState* st);

static void rebuildNotificationsList(NcState* st) {
    if (!st || !st->notifListBox) return;
    while (GtkWidget* ch = gtk_widget_get_first_child(st->notifListBox)) {
        gtk_box_remove(GTK_BOX(st->notifListBox), ch);
    }

    std::string cntTitle = tr(st, "nc.notifs", "Notificações");
    if (gchar* up = g_utf8_strup(cntTitle.c_str(), -1)) {
        cntTitle = up;
        g_free(up);
    }
    cntTitle += " (" + std::to_string(st->notifications.size()) + ")";
    gtk_label_set_text(st->notifCountLbl, cntTitle.c_str());

    if (st->notifications.empty()) {
        GtkWidget* em = gtk_label_new(tr(st, "nc.empty", "Nenhuma notificação nova").c_str());
        gtk_widget_add_css_class(em, "empty-label");
        gtk_widget_set_halign(em, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(st->notifListBox), em);
        return;
    }

    std::error_code ec;
    for (auto it = st->notifications.rbegin(); it != st->notifications.rend(); ++it) {
        const auto& item = *it;
        GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(card, "hs-card");

        GtkWidget* hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_widget_add_css_class(hdr, "hs-card-header");

        std::string ico = item.icon.empty() ? "preferences-system-notifications" : item.icon;
        GtkWidget* img = fs::is_regular_file(ico, ec)
            ? gtk_image_new_from_file(ico.c_str())
            : gtk_image_new_from_icon_name(ico.c_str());
        gtk_image_set_pixel_size(GTK_IMAGE(img), 14);
        gtk_box_append(GTK_BOX(hdr), img);

        std::string appUp = utf8Upper(item.appName.empty() ? "SISTEMA" : item.appName);
        GtkWidget* appLbl = gtk_label_new(appUp.c_str());
        gtk_widget_add_css_class(appLbl, "hs-card-header-title");
        gtk_widget_set_halign(appLbl, GTK_ALIGN_START);
        gtk_widget_set_hexpand(appLbl, TRUE);
        gtk_box_append(GTK_BOX(hdr), appLbl);

        GtkWidget* tLbl = gtk_label_new(item.timeStr.empty() ? "agora" : item.timeStr.c_str());
        gtk_widget_add_css_class(tLbl, "hs-card-time");
        gtk_box_append(GTK_BOX(hdr), tLbl);

        GtkWidget* cBtn = gtk_button_new_with_label("×");
        gtk_widget_add_css_class(cBtn, "card-close-btn");
        struct DelCtx { NcState* st; uint32_t nid; };
        auto* dc = new DelCtx{st, item.id};
        g_signal_connect_data(
            cBtn, "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                auto* c = static_cast<DelCtx*>(d);
                removeNotification(c->st, c->nid);
            }),
            dc,
            +[](gpointer d, GClosure*) { delete static_cast<DelCtx*>(d); },
            static_cast<GConnectFlags>(0));
        gtk_box_append(GTK_BOX(hdr), cBtn);
        gtk_box_append(GTK_BOX(card), hdr);

        GtkWidget* bodyBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_widget_add_css_class(bodyBox, "hs-card-body");

        GtkWidget* sLbl = gtk_label_new(item.summary.c_str());
        gtk_widget_add_css_class(sLbl, "notif-summary");
        gtk_widget_set_halign(sLbl, GTK_ALIGN_START);
        gtk_label_set_wrap(GTK_LABEL(sLbl), TRUE);
        gtk_label_set_max_width_chars(GTK_LABEL(sLbl), 38);
        gtk_box_append(GTK_BOX(bodyBox), sLbl);

        if (!item.body.empty()) {
            GtkWidget* bLbl = gtk_label_new(item.body.c_str());
            gtk_widget_add_css_class(bLbl, "notif-body");
            gtk_widget_set_halign(bLbl, GTK_ALIGN_START);
            gtk_label_set_wrap(GTK_LABEL(bLbl), TRUE);
            gtk_label_set_max_width_chars(GTK_LABEL(bLbl), 40);
            gtk_box_append(GTK_BOX(bodyBox), bLbl);
        }
        gtk_box_append(GTK_BOX(card), bodyBox);

        struct FocusCtx { NcState* st; std::string appName; std::string desktopEntry; };
        auto* fc = new FocusCtx{st, item.appName, item.desktopEntry};
        GtkGesture* clickGest = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(clickGest), GDK_BUTTON_PRIMARY);
        g_signal_connect_data(
            clickGest, "pressed",
            G_CALLBACK(+[](GtkGestureClick*, gint, gdouble, gdouble, gpointer d) {
                auto* c = static_cast<FocusCtx*>(d);
                if (focusNotificationApp(c->appName, c->desktopEntry)) {
                    ncAnimateClose(c->st);
                }
            }),
            fc,
            +[](gpointer d, GClosure*) { delete static_cast<FocusCtx*>(d); },
            static_cast<GConnectFlags>(0));
        gtk_widget_add_controller(bodyBox, GTK_EVENT_CONTROLLER(clickGest));
        gtk_widget_set_cursor_from_name(bodyBox, "pointer");

        gtk_box_append(GTK_BOX(st->notifListBox), card);
    }
}

// ---- Banner slide animation ----
static void bannerStartSlide(NcState* st, double target, double durMs, bool closing) {
    if (st->banAnimId) {
        g_source_remove(st->banAnimId);
        st->banAnimId = 0;
    }
    st->banAnimFrom    = st->banCurMargin;
    st->banAnimTo      = target;
    st->banAnimStartUs = g_get_monotonic_time();
    st->banAnimDurUs   = std::max(1.0, durMs * 1000.0);
    st->banClosing     = closing;
    st->banAnimId = g_timeout_add(6, +[](gpointer d) -> gboolean {
        auto* s = static_cast<NcState*>(d);
        double t = std::clamp(double(g_get_monotonic_time() - s->banAnimStartUs) / s->banAnimDurUs, 0.0, 1.0);
        double ease = 1.0 - std::pow(1.0 - t, 3.0);
        s->banCurMargin = s->banAnimFrom + (s->banAnimTo - s->banAnimFrom) * ease;
        if (gtk_layer_is_supported()) {
            gtk_layer_set_margin(s->bannerWin, GTK_LAYER_SHELL_EDGE_RIGHT, static_cast<int>(std::round(s->banCurMargin)));
        }
        if (t >= 1.0) {
            s->banAnimId = 0;
            if (s->banClosing) gtk_widget_set_visible(GTK_WIDGET(s->bannerWin), FALSE);
            return G_SOURCE_REMOVE;
        }
        return G_SOURCE_CONTINUE;
    }, st);
}

static void bannerAnimateHide(NcState* st) {
    if (st->banHideTid) {
        g_source_remove(st->banHideTid);
        st->banHideTid = 0;
    }
    bannerStartSlide(st, -360.0, 190.0, true);
}

static void showBanner(NcState* st, const NotifItem& item) {
    if (!st || !st->bannerWin) return;
    if (st->banHideTid) {
        g_source_remove(st->banHideTid);
        st->banHideTid = 0;
    }
    std::string ico = item.icon.empty() ? "preferences-system-notifications" : item.icon;
    std::error_code ec;
    if (fs::is_regular_file(ico, ec)) {
        gtk_image_set_from_file(st->bannerIcon, ico.c_str());
    } else {
        gtk_image_set_from_icon_name(st->bannerIcon, ico.c_str());
    }
    std::string appUp = utf8Upper(item.appName.empty() ? "SISTEMA" : item.appName);
    st->banAppName = item.appName;
    st->banDesktopEntry = item.desktopEntry;
    gtk_label_set_text(st->bannerAppLbl, appUp.c_str());
    gtk_label_set_text(st->bannerTimeLbl, tr(st, "nc.now", "agora").c_str());
    gtk_label_set_text(st->bannerSumLbl, item.summary.c_str());
    gtk_label_set_text(st->bannerBodyLbl, item.body.c_str());
    gtk_widget_set_visible(GTK_WIDGET(st->bannerBodyLbl), !item.body.empty());

    if (!gtk_widget_get_visible(GTK_WIDGET(st->bannerWin))) {
        st->banCurMargin = -360.0;
        if (gtk_layer_is_supported()) {
            gtk_layer_set_margin(st->bannerWin, GTK_LAYER_SHELL_EDGE_RIGHT, -360);
        }
        gtk_widget_set_visible(GTK_WIDGET(st->bannerWin), TRUE);
    }
    gtk_window_present(st->bannerWin);
    bannerStartSlide(st, 0.0, 210.0, false);
    st->banHideTid = g_timeout_add(4500, +[](gpointer d) -> gboolean {
        auto* s = static_cast<NcState*>(d);
        s->banHideTid = 0;
        bannerAnimateHide(s);
        return G_SOURCE_REMOVE;
    }, st);
}

// ---- Sidebar slide animation ----
static void ncStartSlide(NcState* st, double target, double durMs, bool opening) {
    if (st->ncAnimId) {
        g_source_remove(st->ncAnimId);
        st->ncAnimId = 0;
    }
    st->ncIsOpen      = opening;
    st->ncAnimFrom    = st->ncCurMargin;
    st->ncAnimTo      = target;
    st->ncAnimStartUs = g_get_monotonic_time();
    st->ncAnimDurUs   = std::max(1.0, durMs * 1000.0);
    st->ncAnimId = g_timeout_add(6, +[](gpointer d) -> gboolean {
        auto* s = static_cast<NcState*>(d);
        double t = std::clamp(double(g_get_monotonic_time() - s->ncAnimStartUs) / s->ncAnimDurUs, 0.0, 1.0);
        double ease = 1.0 - std::pow(1.0 - t, 3.0);
        s->ncCurMargin = s->ncAnimFrom + (s->ncAnimTo - s->ncAnimFrom) * ease;
        if (gtk_layer_is_supported()) {
            gtk_layer_set_margin(s->ncWin, GTK_LAYER_SHELL_EDGE_RIGHT, static_cast<int>(std::round(s->ncCurMargin)));
        }
        if (t >= 1.0) {
            s->ncAnimId = 0;
            if (!s->ncIsOpen) gtk_widget_set_visible(GTK_WIDGET(s->ncWin), FALSE);
            return G_SOURCE_REMOVE;
        }
        return G_SOURCE_CONTINUE;
    }, st);
}

static void setEditMode(NcState* st, bool on);

static void ncAnimateClose(NcState* st) {
    if (!st || !st->ncWin) return;
    if (st->editMode) setEditMode(st, false);
    unlink((runtimeDir() + "/snowleopard-overlay-open").c_str());
    if (st->dismissWin) gtk_widget_set_visible(GTK_WIDGET(st->dismissWin), FALSE);
    if (!gtk_widget_get_visible(GTK_WIDGET(st->ncWin))) {
        st->ncIsOpen = false;
        return;
    }
    ncStartSlide(st, static_cast<double>(NcState::HIDDEN_MARGIN), 200.0, false);
}

#ifdef SNOWLEOPARD_WITH_WIDGETS
static std::tuple<GtkWidget*, GtkWidget*, GtkLabel*> makeWidgetCard(const std::string& title, const char* iconName);

struct ExtWidgetUi {
    NcState*    st = nullptr;
    uint64_t    gen = 0;
    std::string wid;
    std::string statusCmd;
    std::string selectExec;
    GtkWidget*  card = nullptr;
    GtkLabel*   statusLbl = nullptr;
    GtkWidget*  selectRow = nullptr;
    GtkDropDown* selectDd = nullptr;
    GtkWidget*  configBtn = nullptr;
    GtkWidget*  hideBtn = nullptr;
    GtkWidget*  configBox = nullptr;
    std::function<void()> loadConfigFn;
    std::vector<std::string> selectIds;
    bool        hideWhenDisconnected = false;
    bool        lastConnected = true;
    std::vector<std::pair<std::string, GtkWidget*>> actionBtns;
};

struct ExtWidgetStatusResult {
    std::shared_ptr<ExtWidgetUi> ui;
    bool hasData = false;
    bool connected = true;
    bool hasSelect = false;
    std::string subtitle;
    std::string selectedId;
    std::set<std::string> activeActions;
    std::set<std::string> disabledActions;
    std::vector<std::pair<std::string, std::string>> selectItems;
};

static std::string captureShellOutput(const std::string& cmd) {
    std::string out;
    FILE* fp = popen(cmd.c_str(), "r");
    if (!fp) return out;
    char buf[512];
    while (size_t n = std::fread(buf, 1, sizeof(buf), fp)) {
        out.append(buf, n);
        if (out.size() > 65536) break;
    }
    pclose(fp);
    return out;
}

static void runExtWidgetStatusAsync(std::shared_ptr<ExtWidgetUi> ui) {
    if (!ui || ui->statusCmd.empty()) return;
    std::thread([ui]() {
        std::string raw = captureShellOutput(ui->statusCmd);
        auto* res = new ExtWidgetStatusResult();
        res->ui = ui;
        if (!raw.empty()) {
            try {
                json sj = json::parse(raw);
                if (sj.is_object()) {
                    res->hasData = true;
                    if (sj.contains("connected") && sj["connected"].is_boolean()) {
                        res->connected = sj["connected"].get<bool>();
                    }
                    if (sj.contains("subtitle") && sj["subtitle"].is_string()) {
                        res->subtitle = sj["subtitle"].get<std::string>();
                    }
                    if (sj.contains("selected_id") && sj["selected_id"].is_string()) {
                        res->selectedId = sj["selected_id"].get<std::string>();
                    }
                    if (sj.contains("active_actions") && sj["active_actions"].is_array()) {
                        for (const auto& a : sj["active_actions"]) {
                            if (a.is_string()) res->activeActions.insert(a.get<std::string>());
                        }
                    }
                    if (sj.contains("disabled_actions") && sj["disabled_actions"].is_array()) {
                        for (const auto& a : sj["disabled_actions"]) {
                            if (a.is_string()) res->disabledActions.insert(a.get<std::string>());
                        }
                    }
                    if (sj.contains("select_items") && sj["select_items"].is_array()) {
                        res->hasSelect = true;
                        for (const auto& it : sj["select_items"]) {
                            if (!it.is_object()) continue;
                            std::string id = it.value("id", "");
                            std::string label = it.value("label", id);
                            if (!id.empty()) res->selectItems.emplace_back(id, label);
                        }
                    }
                }
            } catch (...) {}
        }
        g_idle_add(+[](gpointer d) -> gboolean {
            auto* r = static_cast<ExtWidgetStatusResult*>(d);
            if (r->ui && r->ui->st && r->ui->st->extWidgetsGen == r->ui->gen) {
                if (r->hasData) {
                    r->ui->lastConnected = r->connected;
                    if (r->ui->hideWhenDisconnected && r->ui->card) {
                        bool vis = r->connected || (r->ui->st && r->ui->st->editMode);
                        gtk_widget_set_visible(r->ui->card, vis);
                    }
                    if (r->ui->statusLbl) {
                        gtk_label_set_text(r->ui->statusLbl, r->subtitle.c_str());
                        gtk_widget_set_visible(GTK_WIDGET(r->ui->statusLbl), !r->subtitle.empty());
                    }
                    if (r->hasSelect && r->ui->selectRow && r->ui->selectDd) {
                        std::string keepId = r->selectedId;
                        if (keepId.empty() && !r->ui->selectIds.empty()) {
                            guint curIdx = gtk_drop_down_get_selected(r->ui->selectDd);
                            if (curIdx < r->ui->selectIds.size()) keepId = r->ui->selectIds[curIdx];
                        }
                        r->ui->selectIds.clear();
                        GtkStringList* sl = gtk_string_list_new(nullptr);
                        guint targetIdx = 0;
                        for (size_t i = 0; i < r->selectItems.size(); ++i) {
                            const auto& [id, label] = r->selectItems[i];
                            r->ui->selectIds.push_back(id);
                            gtk_string_list_append(sl, label.c_str());
                            if (!keepId.empty() && id == keepId) {
                                targetIdx = static_cast<guint>(i);
                            }
                        }
                        gtk_drop_down_set_model(r->ui->selectDd, G_LIST_MODEL(sl));
                        g_object_unref(sl);
                        if (!r->ui->selectIds.empty()) {
                            gtk_drop_down_set_selected(r->ui->selectDd, targetIdx);
                        }
                        gtk_widget_set_visible(r->ui->selectRow, !r->ui->selectIds.empty());
                    }
                    for (const auto& [id, btn] : r->ui->actionBtns) {
                        gtk_widget_set_sensitive(btn, !r->disabledActions.count(id));
                        if (r->activeActions.count(id)) {
                            gtk_widget_add_css_class(btn, "active");
                        } else {
                            gtk_widget_remove_css_class(btn, "active");
                        }
                    }
                }
            }
            delete r;
            return G_SOURCE_REMOVE;
        }, res);
    }).detach();
}

#endif

static void writeWidgetSettingsPatch(
    const std::vector<std::string>* newOrder,
    const std::string* addHidden)
{
    json cfg = loadSettingsJson();
    if (!cfg.is_object()) cfg = json::object();
    if (newOrder) {
        cfg["nc_widgets_order"] = *newOrder;
    }
    if (addHidden && !addHidden->empty()) {
        std::vector<std::string> hidden;
        if (cfg.contains("nc_widgets_hidden") && cfg["nc_widgets_hidden"].is_array()) {
            for (const auto& h : cfg["nc_widgets_hidden"]) {
                if (h.is_string()) hidden.push_back(h.get<std::string>());
            }
        }
        if (std::find(hidden.begin(), hidden.end(), *addHidden) == hidden.end()) {
            hidden.push_back(*addHidden);
        }
        cfg["nc_widgets_hidden"] = hidden;
    }
    fs::path p = fs::path(homeDir()) / ".config/snowleopard/settings.json";
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p);
    if (out) out << cfg.dump(2) << "\n";
}

static void persistCurrentCardOrder(NcState* st) {
    if (!st || !st->todayBox) return;
    std::vector<std::string> order;
    for (GtkWidget* ch = gtk_widget_get_first_child(st->todayBox); ch != nullptr; ch = gtk_widget_get_next_sibling(ch)) {
        auto* idPtr = static_cast<std::string*>(g_object_get_data(G_OBJECT(ch), "sl-widget-id"));
        if (idPtr && !idPtr->empty()) {
            order.push_back(*idPtr);
        }
    }
    if (!order.empty()) {
        writeWidgetSettingsPatch(&order, nullptr);
    }
}

static void setEditMode(NcState* st, bool on) {
    if (!st) return;
    st->editMode = on;
    if (st->editWidgetsBtn) {
        gtk_button_set_label(st->editWidgetsBtn, on ? "Concluir" : "Editar Widgets");
        if (on) gtk_widget_add_css_class(GTK_WIDGET(st->editWidgetsBtn), "active");
        else gtk_widget_remove_css_class(GTK_WIDGET(st->editWidgetsBtn), "active");
    }
    auto styleCard = [&](GtkWidget* card) {
        if (!card) return;
        if (on) gtk_widget_add_css_class(card, "editing");
        else {
            gtk_widget_remove_css_class(card, "editing");
            gtk_widget_remove_css_class(card, "drop-hover");
        }
        if (GtkWidget* hdr = gtk_widget_get_first_child(card)) {
            if (on) gtk_widget_set_cursor_from_name(hdr, "grab");
            else if (!g_object_get_data(G_OBJECT(hdr), "sl-clickable-hdr"))
                gtk_widget_set_cursor(hdr, nullptr);
            else
                gtk_widget_set_cursor_from_name(hdr, "pointer");
        }
    };
    styleCard(st->qcCard);
    styleCard(st->sysCard);
    styleCard(st->calCard);
    for (GtkWidget* b : st->builtinEditBtns) {
        if (b) gtk_widget_set_visible(b, on);
    }
#ifdef SNOWLEOPARD_WITH_WIDGETS
    for (const auto& ui : st->extUis) {
        if (!ui) continue;
        styleCard(ui->card);
        if (ui->configBtn) gtk_widget_set_visible(ui->configBtn, on);
        if (ui->hideBtn)   gtk_widget_set_visible(ui->hideBtn, on);
        if (ui->hideWhenDisconnected && ui->card) {
            gtk_widget_set_visible(ui->card, on || ui->lastConnected);
        }
        if (!on && ui->configBox) {
            gtk_widget_set_visible(ui->configBox, FALSE);
        }
    }
    if (!on) {
        for (const auto& ui : st->extUis) {
            if (ui && !ui->statusCmd.empty()) runExtWidgetStatusAsync(ui);
        }
    }
#endif
}

static GtkWidget* attachCardDnD(NcState* st, GtkWidget* card, const std::string& wid) {
    g_object_set_data_full(
        G_OBJECT(card), "sl-widget-id",
        new std::string(wid),
        +[](gpointer d) { delete static_cast<std::string*>(d); });

    struct DragCtx {
        NcState* st;
        GtkWidget* card;
        std::string wid;
    };

    // Drag source (só inicia arrasto no modo de edição)
    GtkDragSource* ds = gtk_drag_source_new();
    gtk_drag_source_set_actions(ds, GDK_ACTION_MOVE);
    auto* dctx = new DragCtx{st, card, wid};
    g_signal_connect_data(
        ds, "prepare",
        G_CALLBACK(+[](GtkDragSource*, gdouble, gdouble, gpointer d) -> GdkContentProvider* {
            auto* c = static_cast<DragCtx*>(d);
            if (!c->st || !c->st->editMode) return nullptr;
            return gdk_content_provider_new_typed(G_TYPE_STRING, c->wid.c_str());
        }),
        dctx,
        +[](gpointer d, GClosure*) { delete static_cast<DragCtx*>(d); },
        static_cast<GConnectFlags>(0));
    g_signal_connect(
        ds, "drag-begin",
        G_CALLBACK(+[](GtkDragSource* src, GdkDrag*, gpointer d) {
            GtkWidget* w = static_cast<GtkWidget*>(d);
            GdkPaintable* paint = gtk_widget_paintable_new(w);
            gtk_drag_source_set_icon(src, paint, 20, 20);
            g_object_unref(paint);
        }),
        card);
    gtk_widget_add_controller(card, GTK_EVENT_CONTROLLER(ds));

    // Drop target (reordena antes/depois do card alvo e persiste)
    GtkDropTarget* dt = gtk_drop_target_new(G_TYPE_STRING, GDK_ACTION_MOVE);
    auto* tctx = new DragCtx{st, card, wid};
    g_signal_connect(
        dt, "enter",
        G_CALLBACK(+[](GtkDropTarget*, gdouble, gdouble, gpointer d) -> GdkDragAction {
            gtk_widget_add_css_class(static_cast<GtkWidget*>(d), "drop-hover");
            return GDK_ACTION_MOVE;
        }),
        card);
    g_signal_connect(
        dt, "leave",
        G_CALLBACK(+[](GtkDropTarget*, gpointer d) {
            gtk_widget_remove_css_class(static_cast<GtkWidget*>(d), "drop-hover");
        }),
        card);
    g_signal_connect_data(
        dt, "drop",
        G_CALLBACK(+[](GtkDropTarget*, const GValue* val, gdouble, gdouble y, gpointer d) -> gboolean {
            auto* c = static_cast<DragCtx*>(d);
            gtk_widget_remove_css_class(c->card, "drop-hover");
            if (!c->st || !c->st->todayBox || !G_VALUE_HOLDS_STRING(val)) return FALSE;
            const char* srcIdStr = g_value_get_string(val);
            if (!srcIdStr || c->wid == srcIdStr) return FALSE;

            GtkWidget* srcCard = nullptr;
            for (GtkWidget* ch = gtk_widget_get_first_child(c->st->todayBox); ch != nullptr; ch = gtk_widget_get_next_sibling(ch)) {
                auto* idPtr = static_cast<std::string*>(g_object_get_data(G_OBJECT(ch), "sl-widget-id"));
                if (idPtr && *idPtr == srcIdStr) {
                    srcCard = ch;
                    break;
                }
            }
            if (!srcCard || srcCard == c->card) return FALSE;

            int h = gtk_widget_get_height(c->card);
            bool insertBefore = (h > 0 && y < h * 0.5);
            GtkWidget* afterWidget = insertBefore ? gtk_widget_get_prev_sibling(c->card) : c->card;
            if (afterWidget == srcCard) afterWidget = gtk_widget_get_prev_sibling(srcCard);
            gtk_box_reorder_child_after(GTK_BOX(c->st->todayBox), srcCard, afterWidget);
            if (c->st->editWidgetsWrap) {
                GtkWidget* last = gtk_widget_get_last_child(c->st->todayBox);
                if (last && last != c->st->editWidgetsWrap) {
                    gtk_box_reorder_child_after(GTK_BOX(c->st->todayBox), c->st->editWidgetsWrap, last);
                }
            }
            persistCurrentCardOrder(c->st);
            return TRUE;
        }),
        tctx,
        +[](gpointer d, GClosure*) { delete static_cast<DragCtx*>(d); },
        static_cast<GConnectFlags>(0));
    gtk_widget_add_controller(card, GTK_EVENT_CONTROLLER(dt));

    // Botão compacto de ocultar ("−") no cabeçalho do card (visível só no modo edição)
    GtkWidget* hideBtn = nullptr;
    if (GtkWidget* hdr = gtk_widget_get_first_child(card)) {
        hideBtn = gtk_button_new_with_label("−");
        gtk_widget_add_css_class(hideBtn, "widget-hdr-btn");
        gtk_widget_set_tooltip_text(hideBtn, "Ocultar widget");
        gtk_widget_set_visible(hideBtn, st && st->editMode);
        auto* hctx = new DragCtx{st, card, wid};
        g_signal_connect_data(
            hideBtn, "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                auto* c = static_cast<DragCtx*>(d);
                writeWidgetSettingsPatch(nullptr, &c->wid);
                gtk_widget_set_visible(c->card, FALSE);
            }),
            hctx,
            +[](gpointer d, GClosure*) { delete static_cast<DragCtx*>(d); },
            static_cast<GConnectFlags>(0));
        gtk_box_append(GTK_BOX(hdr), hideBtn);
    }
    return hideBtn;
}

static void applyWidgetLayout(NcState* st) {
    if (!st || !st->todayBox) return;
    json cfg = loadSettingsJson();

    std::vector<std::string> hidden;
    if (cfg.contains("nc_widgets_hidden") && cfg["nc_widgets_hidden"].is_array()) {
        for (const auto& h : cfg["nc_widgets_hidden"]) {
            if (h.is_string()) hidden.push_back(h.get<std::string>());
        }
    }
    auto isHidden = [&](const std::string& id) {
        return std::find(hidden.begin(), hidden.end(), id) != hidden.end();
    };

    if (st->qcCard)  gtk_widget_set_visible(st->qcCard,  !isHidden("quick_controls"));
    if (st->sysCard) gtk_widget_set_visible(st->sysCard, !isHidden("system_monitor"));
    if (st->calCard) gtk_widget_set_visible(st->calCard, !isHidden("calendar"));

    // Mapa de id -> card widget
    std::vector<std::pair<std::string, GtkWidget*>> allCards;
    if (st->qcCard)  allCards.emplace_back("quick_controls", st->qcCard);
    if (st->sysCard) allCards.emplace_back("system_monitor", st->sysCard);
    if (st->calCard) allCards.emplace_back("calendar",       st->calCard);
#ifdef SNOWLEOPARD_WITH_WIDGETS
    for (const auto& p : st->extCards) {
        allCards.push_back(p);
    }
#endif

    std::vector<std::string> order;
    if (cfg.contains("nc_widgets_order") && cfg["nc_widgets_order"].is_array()) {
        for (const auto& o : cfg["nc_widgets_order"]) {
            if (o.is_string()) order.push_back(o.get<std::string>());
        }
    }

    auto findCard = [&](const std::string& id) -> GtkWidget* {
        for (const auto& [cid, w] : allCards) {
            if (cid == id) return w;
        }
        return nullptr;
    };

    GtkWidget* prev = st->dateCard;
    std::vector<std::string> placed;
    for (const auto& id : order) {
        if (GtkWidget* w = findCard(id)) {
            if (gtk_widget_get_parent(w) == st->todayBox) {
                gtk_box_reorder_child_after(GTK_BOX(st->todayBox), w, prev);
                prev = w;
                placed.push_back(id);
            }
        }
    }
    for (const auto& [id, w] : allCards) {
        if (std::find(placed.begin(), placed.end(), id) != placed.end()) continue;
        if (gtk_widget_get_parent(w) == st->todayBox) {
            gtk_box_reorder_child_after(GTK_BOX(st->todayBox), w, prev);
            prev = w;
        }
    }
    if (st->editWidgetsWrap && gtk_widget_get_parent(st->editWidgetsWrap) == st->todayBox) {
        gtk_box_reorder_child_after(GTK_BOX(st->todayBox), st->editWidgetsWrap, prev);
    }
}

#ifdef SNOWLEOPARD_WITH_WIDGETS
static void refreshExternalWidgets(NcState* st) {
    if (!st || !st->todayBox) return;
    uint64_t myGen = ++st->extWidgetsGen;
    for (const auto& [_, oldCard] : st->extCards) {
        if (oldCard && gtk_widget_get_parent(oldCard) == st->todayBox) {
            gtk_box_remove(GTK_BOX(st->todayBox), oldCard);
        }
    }
    st->extCards.clear();
    st->extUis.clear();

    json cfg = loadSettingsJson();
    std::vector<std::string> hidden;
    if (cfg.contains("nc_widgets_hidden") && cfg["nc_widgets_hidden"].is_array()) {
        for (const auto& h : cfg["nc_widgets_hidden"]) {
            if (h.is_string()) hidden.push_back(h.get<std::string>());
        }
    }
    auto isHidden = [&](const std::string& id) {
        return std::find(hidden.begin(), hidden.end(), id) != hidden.end();
    };

    fs::path wdir = fs::path(homeDir()) / ".config/snowleopard/widgets";
    std::error_code ec;
    if (!fs::is_directory(wdir, ec)) {
        applyWidgetLayout(st);
        return;
    }

    std::vector<fs::path> entries;
    for (const auto& ent : fs::directory_iterator(wdir, ec)) {
        if (ent.is_directory(ec)) entries.push_back(ent.path());
    }
    std::sort(entries.begin(), entries.end());

    for (const auto& dir : entries) {
        std::string wid = "ext:" + dir.filename().string();
        if (isHidden(wid)) continue;
        fs::path mp = dir / "manifest.json";
        if (!fs::is_regular_file(mp, ec)) continue;
        std::ifstream in(mp);
        if (!in) continue;
        try {
            json mj;
            in >> mj;
            if (!mj.is_object()) continue;

            std::string name      = mj.value("name", dir.filename().string());
            std::string icon      = mj.value("icon", "preferences-desktop-apps-symbolic");
            std::string desc      = mj.value("description", "");
            std::string openExec  = mj.value("open_exec", "");
            std::string legacyExec = mj.value("exec", "");
            std::string statusCmd = mj.value("status_cmd", "");
            bool hasActions = mj.contains("actions") && mj["actions"].is_array() && !mj["actions"].empty();
            if (openExec.empty() && !hasActions) openExec = legacyExec;

            auto [card, body, titleLbl] = makeWidgetCard(name, icon.c_str());

            // Cabeçalho clicável quando open_exec (ou exec v1) estiver definido (ignorado no modo edição)
            if (!openExec.empty()) {
                GtkWidget* hdr = gtk_widget_get_first_child(card);
                if (hdr) {
                    g_object_set_data(G_OBJECT(hdr), "sl-clickable-hdr", GINT_TO_POINTER(1));
                    gtk_widget_set_cursor_from_name(hdr, st->editMode ? "grab" : "pointer");
                    gtk_widget_set_tooltip_text(hdr, ("Abrir " + name).c_str());
                    struct OpenHdrCtx { NcState* st; std::string cmd; };
                    auto* openCopy = new OpenHdrCtx{st, openExec};
                    GtkGesture* click = gtk_gesture_click_new();
                    g_signal_connect_data(
                        click, "released",
                        G_CALLBACK(+[](GtkGestureClick*, gint, gdouble, gdouble, gpointer d) {
                            auto* c = static_cast<OpenHdrCtx*>(d);
                            if (c->st && c->st->editMode) return;
                            spawnArgv({"/bin/sh", "-c", c->cmd});
                        }),
                        openCopy,
                        +[](gpointer d, GClosure*) { delete static_cast<OpenHdrCtx*>(d); },
                        static_cast<GConnectFlags>(0));
                    gtk_widget_add_controller(hdr, GTK_EVENT_CONTROLLER(click));
                }
            }
            (void)titleLbl;

            auto ui = std::make_shared<ExtWidgetUi>();
            ui->st = st;
            ui->gen = myGen;
            ui->wid = wid;
            ui->statusCmd = statusCmd;
            ui->card = card;
            ui->hideWhenDisconnected = mj.value("hide_when_disconnected", false);
            if (ui->hideWhenDisconnected && !st->editMode) {
                gtk_widget_set_visible(card, FALSE);
            }
            if (st->editMode) {
                gtk_widget_add_css_class(card, "editing");
            }
            ui->hideBtn = attachCardDnD(st, card, wid);

            GtkWidget* subLbl = gtk_label_new(desc.c_str());
            gtk_widget_add_css_class(subLbl, "notif-body");
            gtk_widget_set_halign(subLbl, GTK_ALIGN_START);
            gtk_label_set_wrap(GTK_LABEL(subLbl), TRUE);
            gtk_widget_set_visible(subLbl, !desc.empty());
            gtk_box_append(GTK_BOX(body), subLbl);
            ui->statusLbl = GTK_LABEL(subLbl);

            std::string selectExec = mj.value("select_exec", "");
            std::string selectLabel = mj.value("select_label", "Tocar");
            if (!selectExec.empty()) {
                ui->selectExec = selectExec;
                GtkWidget* selRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
                GtkWidget* dd = gtk_drop_down_new(nullptr, nullptr);
                gtk_widget_set_hexpand(dd, TRUE);
                gtk_box_append(GTK_BOX(selRow), dd);

                GtkWidget* goBtn = gtk_button_new_with_label(selectLabel.c_str());
                gtk_widget_add_css_class(goBtn, "action-pill");
                auto* uiHolder = new std::shared_ptr<ExtWidgetUi>(ui);
                g_signal_connect_data(
                    goBtn, "clicked",
                    G_CALLBACK(+[](GtkButton*, gpointer d) {
                        auto uiRef = *static_cast<std::shared_ptr<ExtWidgetUi>*>(d);
                        if (!uiRef || !uiRef->selectDd || uiRef->selectIds.empty()) return;
                        guint idx = gtk_drop_down_get_selected(uiRef->selectDd);
                        if (idx >= uiRef->selectIds.size()) return;
                        std::string val = shellQuote(uiRef->selectIds[idx]);
                        std::string cmd = uiRef->selectExec;
                        size_t pos = cmd.find("__VALUE__");
                        if (pos != std::string::npos) {
                            cmd.replace(pos, 9, val);
                        } else {
                            cmd += " " + val;
                        }
                        std::thread([cmd, uiRef]() {
                            captureShellOutput(cmd + " >/dev/null 2>&1");
                            std::this_thread::sleep_for(std::chrono::milliseconds(500));
                            runExtWidgetStatusAsync(uiRef);
                        }).detach();
                    }),
                    uiHolder,
                    +[](gpointer d, GClosure*) { delete static_cast<std::shared_ptr<ExtWidgetUi>*>(d); },
                    static_cast<GConnectFlags>(0));
                gtk_box_append(GTK_BOX(selRow), goBtn);
                gtk_widget_set_visible(selRow, FALSE);
                gtk_box_append(GTK_BOX(body), selRow);
                ui->selectRow = selRow;
                ui->selectDd = GTK_DROP_DOWN(dd);
            }

            if (hasActions) {
                GtkWidget* actRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
                gtk_box_set_homogeneous(GTK_BOX(actRow), TRUE);
                for (const auto& act : mj["actions"]) {
                    if (!act.is_object()) continue;
                    std::string actId    = act.value("id", "");
                    std::string actLabel = act.value("label", actId);
                    std::string actExec  = act.value("exec", "");
                    if (actLabel.empty()) continue;

                    int iconSize = 0;
                    if (act.contains("icon_size") && act["icon_size"].is_number_integer()) {
                        iconSize = act["icon_size"].get<int>();
                    }
                    GtkWidget* btn = gtk_button_new_with_label(actLabel.c_str());
                    gtk_widget_add_css_class(btn, "action-pill");
                    if (iconSize >= 8 && iconSize <= 36) {
                        gtk_widget_add_css_class(btn, "action-pill-icon");
                        GtkWidget* child = gtk_button_get_child(GTK_BUTTON(btn));
                        if (child && GTK_IS_LABEL(child)) {
                            PangoAttrList* attrs = pango_attr_list_new();
                            pango_attr_list_insert(
                                attrs, pango_attr_size_new_absolute(iconSize * PANGO_SCALE));
                            gtk_label_set_attributes(GTK_LABEL(child), attrs);
                            pango_attr_list_unref(attrs);
                        }
                    }
                    if (!actExec.empty()) {
                        struct ActionClickCtx {
                            std::shared_ptr<ExtWidgetUi> ui;
                            std::string cmd;
                        };
                        auto* ctx = new ActionClickCtx{ui, actExec};
                        g_signal_connect_data(
                            btn, "clicked",
                            G_CALLBACK(+[](GtkButton*, gpointer d) {
                                auto* c = static_cast<ActionClickCtx*>(d);
                                std::string cmdCopy = c->cmd;
                                auto uiRef = c->ui;
                                std::thread([cmdCopy, uiRef]() {
                                    captureShellOutput(cmdCopy + " >/dev/null 2>&1");
                                    std::this_thread::sleep_for(std::chrono::milliseconds(350));
                                    runExtWidgetStatusAsync(uiRef);
                                }).detach();
                            }),
                            ctx,
                            +[](gpointer d, GClosure*) { delete static_cast<ActionClickCtx*>(d); },
                            static_cast<GConnectFlags>(0));
                    }
                    gtk_box_append(GTK_BOX(actRow), btn);
                    ui->actionBtns.emplace_back(actId, btn);
                }
                gtk_box_append(GTK_BOX(body), actRow);
            } else if (!legacyExec.empty()) {
                GtkWidget* runB = gtk_button_new_with_label("Abrir");
                gtk_widget_add_css_class(runB, "action-pill");
                auto* cmdCopy = new std::string(legacyExec);
                g_signal_connect_data(
                    runB, "clicked",
                    G_CALLBACK(+[](GtkButton*, gpointer d) {
                        std::string* cmd = static_cast<std::string*>(d);
                        spawnArgv({"/bin/sh", "-c", *cmd});
                    }),
                    cmdCopy,
                    +[](gpointer d, GClosure*) { delete static_cast<std::string*>(d); },
                    static_cast<GConnectFlags>(0));
                gtk_box_append(GTK_BOX(body), runB);
            }

            // Editor inline configurável via manifest.json ("config_mode": "search_select" | "item_list")
            std::string cfgMode = mj.value("config_mode", "");
            if (cfgMode == "search_select" || cfgMode == "item_list") {
                GtkWidget* cfgBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
                gtk_widget_add_css_class(cfgBox, "widget-config-box");
                gtk_widget_set_visible(cfgBox, FALSE);
                ui->configBox = cfgBox;

                auto replaceToken = [](std::string s, const std::string& tok, const std::string& val) {
                    size_t p = 0;
                    while ((p = s.find(tok, p)) != std::string::npos) {
                        s.replace(p, tok.size(), val);
                        p += val.size();
                    }
                    return s;
                };

                if (cfgMode == "search_select") {
                    std::string searchCmd  = mj.value("search_cmd", "");
                    std::string saveCmd    = mj.value("save_cmd", "");
                    std::string clearCmd   = mj.value("clear_cmd", "");
                    std::string clearLabel = mj.value("clear_label", "Automático");
                    std::string ph         = mj.value("search_placeholder", "Pesquisar...");

                    GtkWidget* sRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
                    GtkWidget* entry = gtk_entry_new();
                    gtk_widget_add_css_class(entry, "widget-entry");
                    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), ph.c_str());
                    gtk_widget_set_hexpand(entry, TRUE);
                    GtkWidget* searchBtn = gtk_button_new_with_label("Buscar");
                    gtk_widget_add_css_class(searchBtn, "action-pill");
                    gtk_box_append(GTK_BOX(sRow), entry);
                    gtk_box_append(GTK_BOX(sRow), searchBtn);
                    gtk_box_append(GTK_BOX(cfgBox), sRow);

                    GtkWidget* resBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
                    gtk_box_append(GTK_BOX(cfgBox), resBox);

                    auto doSearch = std::make_shared<std::function<void()>>(
                        [ui, entry, resBox, searchCmd, saveCmd, replaceToken]() {
                            const char* q = gtk_editable_get_text(GTK_EDITABLE(entry));
                            std::string query = q ? std::string(q) : "";
                            if (query.empty() || searchCmd.empty()) return;
                            while (GtkWidget* ch = gtk_widget_get_first_child(resBox)) {
                                gtk_box_remove(GTK_BOX(resBox), ch);
                            }
                            GtkWidget* ld = gtk_label_new("Buscando...");
                            gtk_widget_add_css_class(ld, "notif-body");
                            gtk_widget_set_halign(ld, GTK_ALIGN_START);
                            gtk_box_append(GTK_BOX(resBox), ld);

                            std::string cmd = replaceToken(searchCmd, "__QUERY__", shellQuote(query));
                            struct SearchRes {
                                std::shared_ptr<ExtWidgetUi> ui;
                                GtkWidget* resBox;
                                std::string saveCmd;
                                std::vector<std::pair<std::string, std::string>> items;
                            };
                            std::thread([ui, resBox, cmd, saveCmd, replaceToken]() {
                                std::string raw = captureShellOutput(cmd);
                                auto* sr = new SearchRes{ui, resBox, saveCmd, {}};
                                try {
                                    json arr = json::parse(raw);
                                    if (arr.is_array()) {
                                        for (const auto& it : arr) {
                                            if (!it.is_object()) continue;
                                            std::string id = it.value("id", "");
                                            std::string lbl = it.value("label", id);
                                            if (!id.empty()) sr->items.emplace_back(id, lbl);
                                        }
                                    }
                                } catch (...) {}
                                g_idle_add(+[](gpointer d) -> gboolean {
                                    auto* srp = static_cast<SearchRes*>(d);
                                    if (srp->ui && srp->ui->st && srp->ui->st->extWidgetsGen == srp->ui->gen) {
                                        while (GtkWidget* ch = gtk_widget_get_first_child(srp->resBox)) {
                                            gtk_box_remove(GTK_BOX(srp->resBox), ch);
                                        }
                                        if (srp->items.empty()) {
                                            GtkWidget* em = gtk_label_new("Nenhum resultado encontrado.");
                                            gtk_widget_add_css_class(em, "notif-body");
                                            gtk_widget_set_halign(em, GTK_ALIGN_START);
                                            gtk_box_append(GTK_BOX(srp->resBox), em);
                                        } else {
                                            for (const auto& [id, lbl] : srp->items) {
                                                GtkWidget* rb = gtk_button_new_with_label(lbl.c_str());
                                                gtk_widget_add_css_class(rb, "search-result-btn");
                                                if (GtkWidget* childLbl = gtk_button_get_child(GTK_BUTTON(rb))) {
                                                    gtk_widget_set_halign(childLbl, GTK_ALIGN_START);
                                                }
                                                struct PickCtx {
                                                    std::shared_ptr<ExtWidgetUi> ui;
                                                    std::string cmd;
                                                };
                                                std::string fullCmd = srp->saveCmd;
                                                size_t p = fullCmd.find("__VALUE__");
                                                if (p != std::string::npos) fullCmd.replace(p, 9, shellQuote(id));
                                                else fullCmd += " " + shellQuote(id);
                                                auto* pctx = new PickCtx{srp->ui, fullCmd};
                                                g_signal_connect_data(
                                                    rb, "clicked",
                                                    G_CALLBACK(+[](GtkButton*, gpointer pd) {
                                                        auto* pc = static_cast<PickCtx*>(pd);
                                                        if (pc->ui && pc->ui->configBox) {
                                                            gtk_widget_set_visible(pc->ui->configBox, FALSE);
                                                        }
                                                        std::string c = pc->cmd;
                                                        auto u = pc->ui;
                                                        std::thread([c, u]() {
                                                            captureShellOutput(c + " >/dev/null 2>&1");
                                                            runExtWidgetStatusAsync(u);
                                                        }).detach();
                                                    }),
                                                    pctx,
                                                    +[](gpointer pd, GClosure*) { delete static_cast<PickCtx*>(pd); },
                                                    static_cast<GConnectFlags>(0));
                                                gtk_box_append(GTK_BOX(srp->resBox), rb);
                                            }
                                        }
                                    }
                                    delete srp;
                                    return G_SOURCE_REMOVE;
                                }, sr);
                            }).detach();
                        });

                    auto* sHolder1 = new std::shared_ptr<std::function<void()>>(doSearch);
                    g_signal_connect_data(
                        searchBtn, "clicked",
                        G_CALLBACK(+[](GtkButton*, gpointer d) { (**static_cast<std::shared_ptr<std::function<void()>>*>(d))(); }),
                        sHolder1,
                        +[](gpointer d, GClosure*) { delete static_cast<std::shared_ptr<std::function<void()>>*>(d); },
                        static_cast<GConnectFlags>(0));
                    auto* sHolder2 = new std::shared_ptr<std::function<void()>>(doSearch);
                    g_signal_connect_data(
                        entry, "activate",
                        G_CALLBACK(+[](GtkEntry*, gpointer d) { (**static_cast<std::shared_ptr<std::function<void()>>*>(d))(); }),
                        sHolder2,
                        +[](gpointer d, GClosure*) { delete static_cast<std::shared_ptr<std::function<void()>>*>(d); },
                        static_cast<GConnectFlags>(0));

                    if (!clearCmd.empty()) {
                        GtkWidget* clrB = gtk_button_new_with_label(clearLabel.c_str());
                        gtk_widget_add_css_class(clrB, "action-pill");
                        struct ClrCtx { std::shared_ptr<ExtWidgetUi> ui; std::string cmd; };
                        auto* cctx = new ClrCtx{ui, clearCmd};
                        g_signal_connect_data(
                            clrB, "clicked",
                            G_CALLBACK(+[](GtkButton*, gpointer d) {
                                auto* cc = static_cast<ClrCtx*>(d);
                                if (cc->ui && cc->ui->configBox) gtk_widget_set_visible(cc->ui->configBox, FALSE);
                                std::string c = cc->cmd;
                                auto u = cc->ui;
                                std::thread([c, u]() {
                                    captureShellOutput(c + " >/dev/null 2>&1");
                                    runExtWidgetStatusAsync(u);
                                }).detach();
                            }),
                            cctx,
                            +[](gpointer d, GClosure*) { delete static_cast<ClrCtx*>(d); },
                            static_cast<GConnectFlags>(0));
                        gtk_box_append(GTK_BOX(cfgBox), clrB);
                    }
                } else if (cfgMode == "item_list") {
                    std::string listCmd   = mj.value("list_cmd", "");
                    std::string addCmd    = mj.value("add_cmd", "");
                    std::string removeCmd = mj.value("remove_cmd", "");
                    std::string namePh    = mj.value("name_placeholder", "Nome");
                    std::string valPh     = mj.value("value_placeholder", "Link ou URI");

                    GtkWidget* listBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
                    gtk_box_append(GTK_BOX(cfgBox), listBox);

                    auto reloadList = std::make_shared<std::function<void()>>();
                    *reloadList = [ui, listBox, listCmd, removeCmd, reloadList, replaceToken]() {
                        if (listCmd.empty()) return;
                        struct ListRes {
                            std::shared_ptr<ExtWidgetUi> ui;
                            GtkWidget* listBox;
                            std::string removeCmd;
                            std::shared_ptr<std::function<void()>> reload;
                            std::vector<std::pair<std::string, std::string>> items;
                        };
                        std::thread([ui, listBox, listCmd, removeCmd, reloadList]() {
                            std::string raw = captureShellOutput(listCmd);
                            auto* lr = new ListRes{ui, listBox, removeCmd, reloadList, {}};
                            try {
                                json arr = json::parse(raw);
                                if (arr.is_array()) {
                                    for (const auto& it : arr) {
                                        if (!it.is_object()) continue;
                                        std::string id = it.value("id", "");
                                        std::string nm = it.value("name", id);
                                        if (!id.empty()) lr->items.emplace_back(id, nm);
                                    }
                                }
                            } catch (...) {}
                            g_idle_add(+[](gpointer d) -> gboolean {
                                auto* lrp = static_cast<ListRes*>(d);
                                if (lrp->ui && lrp->ui->st && lrp->ui->st->extWidgetsGen == lrp->ui->gen) {
                                    while (GtkWidget* ch = gtk_widget_get_first_child(lrp->listBox)) {
                                        gtk_box_remove(GTK_BOX(lrp->listBox), ch);
                                    }
                                    if (lrp->items.empty()) {
                                        GtkWidget* em = gtk_label_new("Nenhum item salvo.");
                                        gtk_widget_add_css_class(em, "notif-body");
                                        gtk_widget_set_halign(em, GTK_ALIGN_START);
                                        gtk_box_append(GTK_BOX(lrp->listBox), em);
                                    } else {
                                        for (const auto& [id, nm] : lrp->items) {
                                            GtkWidget* r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
                                            GtkWidget* nl = gtk_label_new(nm.c_str());
                                            gtk_widget_add_css_class(nl, "notif-summary");
                                            gtk_widget_set_halign(nl, GTK_ALIGN_START);
                                            gtk_widget_set_hexpand(nl, TRUE);
                                            gtk_label_set_ellipsize(GTK_LABEL(nl), PANGO_ELLIPSIZE_END);
                                            GtkWidget* delB = gtk_button_new_with_label("×");
                                            gtk_widget_add_css_class(delB, "card-close-btn");
                                            struct RmCtx {
                                                std::shared_ptr<ExtWidgetUi> ui;
                                                std::string cmd;
                                                std::shared_ptr<std::function<void()>> reload;
                                            };
                                            std::string fullCmd = lrp->removeCmd;
                                            size_t p = fullCmd.find("__ID__");
                                            if (p != std::string::npos) fullCmd.replace(p, 6, shellQuote(id));
                                            else fullCmd += " " + shellQuote(id);
                                            auto* rctx = new RmCtx{lrp->ui, fullCmd, lrp->reload};
                                            g_signal_connect_data(
                                                delB, "clicked",
                                                G_CALLBACK(+[](GtkButton*, gpointer rd) {
                                                    auto* rc = static_cast<RmCtx*>(rd);
                                                    std::string c = rc->cmd;
                                                    auto u = rc->ui;
                                                    auto rl = rc->reload;
                                                    std::thread([c, u, rl]() {
                                                        captureShellOutput(c + " >/dev/null 2>&1");
                                                        runExtWidgetStatusAsync(u);
                                                        if (rl && *rl) (*rl)();
                                                    }).detach();
                                                }),
                                                rctx,
                                                +[](gpointer rd, GClosure*) { delete static_cast<RmCtx*>(rd); },
                                                static_cast<GConnectFlags>(0));
                                            gtk_box_append(GTK_BOX(r), nl);
                                            gtk_box_append(GTK_BOX(r), delB);
                                            gtk_box_append(GTK_BOX(lrp->listBox), r);
                                        }
                                    }
                                }
                                delete lrp;
                                return G_SOURCE_REMOVE;
                            }, lr);
                        }).detach();
                    };
                    ui->loadConfigFn = [reloadList]() { if (reloadList && *reloadList) (*reloadList)(); };

                    GtkWidget* nameEntry = gtk_entry_new();
                    gtk_widget_add_css_class(nameEntry, "widget-entry");
                    gtk_entry_set_placeholder_text(GTK_ENTRY(nameEntry), namePh.c_str());
                    GtkWidget* valEntry = gtk_entry_new();
                    gtk_widget_add_css_class(valEntry, "widget-entry");
                    gtk_entry_set_placeholder_text(GTK_ENTRY(valEntry), valPh.c_str());
                    GtkWidget* addBtn = gtk_button_new_with_label("Adicionar");
                    gtk_widget_add_css_class(addBtn, "action-pill");

                    struct AddCtx {
                        std::shared_ptr<ExtWidgetUi> ui;
                        GtkWidget* nameEntry;
                        GtkWidget* valEntry;
                        std::string addCmd;
                        std::shared_ptr<std::function<void()>> reload;
                    };
                    auto* actx = new AddCtx{ui, nameEntry, valEntry, addCmd, reloadList};
                    g_signal_connect_data(
                        addBtn, "clicked",
                        G_CALLBACK(+[](GtkButton*, gpointer d) {
                            auto* ac = static_cast<AddCtx*>(d);
                            const char* n = gtk_editable_get_text(GTK_EDITABLE(ac->nameEntry));
                            const char* v = gtk_editable_get_text(GTK_EDITABLE(ac->valEntry));
                            std::string ns = n ? std::string(n) : "";
                            std::string vs = v ? std::string(v) : "";
                            if (ns.empty() || vs.empty() || ac->addCmd.empty()) return;
                            std::string cmd = ac->addCmd;
                            size_t p1 = cmd.find("__NAME__");
                            if (p1 != std::string::npos) cmd.replace(p1, 8, shellQuote(ns));
                            size_t p2 = cmd.find("__VALUE__");
                            if (p2 != std::string::npos) cmd.replace(p2, 9, shellQuote(vs));
                            gtk_editable_set_text(GTK_EDITABLE(ac->nameEntry), "");
                            gtk_editable_set_text(GTK_EDITABLE(ac->valEntry), "");
                            auto u = ac->ui;
                            auto rl = ac->reload;
                            std::thread([cmd, u, rl]() {
                                captureShellOutput(cmd + " >/dev/null 2>&1");
                                runExtWidgetStatusAsync(u);
                                if (rl && *rl) (*rl)();
                            }).detach();
                        }),
                        actx,
                        +[](gpointer d, GClosure*) { delete static_cast<AddCtx*>(d); },
                        static_cast<GConnectFlags>(0));

                    gtk_box_append(GTK_BOX(cfgBox), nameEntry);
                    gtk_box_append(GTK_BOX(cfgBox), valEntry);
                    gtk_box_append(GTK_BOX(cfgBox), addBtn);
                }

                gtk_box_append(GTK_BOX(body), cfgBox);

                // Botão "⚙" no cabeçalho do card (visível no modo edição)
                if (GtkWidget* hdr = gtk_widget_get_first_child(card)) {
                    GtkWidget* cfgBtn = gtk_button_new_with_label("⚙");
                    gtk_widget_add_css_class(cfgBtn, "widget-hdr-btn");
                    gtk_widget_set_tooltip_text(cfgBtn, "Configurar widget");
                    gtk_widget_set_visible(cfgBtn, st->editMode);
                    auto* uHolder = new std::shared_ptr<ExtWidgetUi>(ui);
                    g_signal_connect_data(
                        cfgBtn, "clicked",
                        G_CALLBACK(+[](GtkButton*, gpointer d) {
                            auto u = *static_cast<std::shared_ptr<ExtWidgetUi>*>(d);
                            if (!u || !u->configBox) return;
                            bool show = !gtk_widget_get_visible(u->configBox);
                            gtk_widget_set_visible(u->configBox, show);
                            if (show && u->loadConfigFn) u->loadConfigFn();
                        }),
                        uHolder,
                        +[](gpointer d, GClosure*) { delete static_cast<std::shared_ptr<ExtWidgetUi>*>(d); },
                        static_cast<GConnectFlags>(0));
                    // Insere ⚙ antes do botão −
                    if (ui->hideBtn && gtk_widget_get_parent(ui->hideBtn) == hdr) {
                        gtk_box_insert_child_after(GTK_BOX(hdr), cfgBtn, gtk_widget_get_prev_sibling(ui->hideBtn));
                    } else {
                        gtk_box_append(GTK_BOX(hdr), cfgBtn);
                    }
                    ui->configBtn = cfgBtn;
                }
            }

            gtk_box_append(GTK_BOX(st->todayBox), card);
            st->extCards.emplace_back(wid, card);
            st->extUis.push_back(ui);
            if (!statusCmd.empty()) {
                runExtWidgetStatusAsync(ui);
            }
        } catch (...) {}
    }
    applyWidgetLayout(st);
}
#endif

static void ncAnimateOpen(NcState* st) {
    if (!st || !st->ncWin) return;
    closeOtherPopovers("notifications");
    {
        std::ofstream f(runtimeDir() + "/snowleopard-overlay-open");
        f << "nc\n";
    }
    resetCalendarToday(st);
    refreshTodayWidgets(st);
#ifdef SNOWLEOPARD_WITH_WIDGETS
    refreshExternalWidgets(st);
#else
    applyWidgetLayout(st);
#endif
    rebuildNotificationsList(st);
    if (!gtk_widget_get_visible(GTK_WIDGET(st->ncWin))) {
        st->ncCurMargin = static_cast<double>(NcState::HIDDEN_MARGIN);
        if (gtk_layer_is_supported()) {
            gtk_layer_set_margin(st->ncWin, GTK_LAYER_SHELL_EDGE_RIGHT, NcState::HIDDEN_MARGIN);
        }
        gtk_widget_set_visible(GTK_WIDGET(st->ncWin), TRUE);
    }
    if (st->dismissWin) gtk_widget_set_visible(GTK_WIDGET(st->dismissWin), TRUE);
    gtk_window_present(st->ncWin);
    ncStartSlide(st, 0.0, 220.0, true);
}

static void ncToggle(NcState* st) {
    if (!st || !st->ncWin) return;
    if (gtk_widget_get_visible(GTK_WIDGET(st->ncWin)) && st->ncIsOpen) {
        ncAnimateClose(st);
    } else {
        ncAnimateOpen(st);
    }
}

static void refreshLocaleLabels(NcState* st, bool recreateCalendar) {
    if (!st || !st->ncWin) return;
    auto upper = [](const std::string& s) {
        return utf8Upper(s);
    };
    gtk_button_set_label(GTK_BUTTON(st->btnToday), tr(st, "nc.today", "Hoje").c_str());
    gtk_button_set_label(GTK_BUTTON(st->btnNotifs), tr(st, "nc.notifs", "Notificações").c_str());
    gtk_label_set_text(st->qcTitleLbl, upper(tr(st, "nc.quick", "Controles Rápidos")).c_str());
    gtk_label_set_text(st->dndLbl, tr(st, "nc.dnd", "Não Perturbe").c_str());
    gtk_button_set_label(st->dndBtn, st->dnd ? tr(st, "nc.on", "Ativado").c_str() : tr(st, "nc.off", "Desativado").c_str());
    gtk_label_set_text(st->tileLbl, tr(st, "nc.tiling", "Modo Tiling").c_str());
    gtk_button_set_label(st->btnShot, tr(st, "nc.screenshot", "Capturar Tela").c_str());
    gtk_label_set_text(st->sysTitleLbl, upper(tr(st, "nc.monitor", "Monitor do Sistema")).c_str());
    gtk_label_set_text(st->cpuNameLbl, tr(st, "nc.cpu", "Processador (CPU)").c_str());
    gtk_label_set_text(st->ramNameLbl, tr(st, "nc.ram", "Memória RAM").c_str());
    gtk_label_set_text(st->diskNameLbl, tr(st, "nc.disk", "Disco (Arch Linux)").c_str());
    gtk_label_set_text(st->calTitleLbl, upper(tr(st, "nc.calendar", "Calendário")).c_str());
    gtk_button_set_label(st->calTodayBtn, tr(st, "cal.today", "Hoje").c_str());
    gtk_button_set_label(st->clearBtn, tr(st, "nc.clear", "Limpar Tudo").c_str());
    if (recreateCalendar && st->calBody && st->calendar) {
        gtk_box_remove(GTK_BOX(st->calBody), st->calendar);
        st->calendar = gtk_calendar_new();
        gtk_box_append(GTK_BOX(st->calBody), st->calendar);
    }
    resetCalendarToday(st);
    refreshTodayWidgets(st);
#ifdef SNOWLEOPARD_WITH_WIDGETS
    refreshExternalWidgets(st);
#else
    applyWidgetLayout(st);
#endif
    rebuildNotificationsList(st);
}

static void applyNcTheme(NcState* st) {
    if (!st) return;
    json cfg = loadSettingsJson();
    std::string newLang = applyProcessLocale(cfg);
    bool langChanged = (newLang != st->langCode);
    st->langCode = newLang;
    st->loc = loadLocaleMap(st->langCode);

    bool dark = cfg.value("dark_mode", false);
    AccentPal pal = buildAccentPal(cfg.value("accent_color", "#2080eb"));

    if (!st->cssProv) {
        st->cssProv = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(
            gdk_display_get_default(), GTK_STYLE_PROVIDER(st->cssProv), GTK_STYLE_PROVIDER_PRIORITY_USER);
    }

    std::ostringstream css;
    css << NC_BASE_CSS;
    if (dark) css << "\n" << NC_DARK_CSS;
    css << "\nwindow.nc-dismiss-window, box.nc-dismiss-bg { background: rgba(0, 0, 0, 0.004); }\n"
        << "window.nc-window button.seg-btn.active, window.nc-window button.action-pill:hover:not(:disabled), window.nc-window button.action-pill.active, window.nc-window button.dnd-btn.active {\n"
        << "  background-image: linear-gradient(to bottom, " << pal.light << " 0%, " << pal.mid
        << " 48%, " << pal.base << " 52%, " << pal.dark << " 100%);\n"
        << "  border-color: " << pal.rgba45 << "; color: #ffffff;\n}\n"
        << "window.nc-window progressbar progress {\n"
        << "  background-image: linear-gradient(to right, " << pal.base << " 0%, " << pal.light << " 100%);\n}\n"
        << "window.nc-window box.hs-card.drop-hover {\n"
        << "  border: 2px solid " << pal.base << ";\n}\n"
        << "window.nc-window dropdown popover listview > row:selected {\n"
        << "  background-color: " << pal.base << "; color: #ffffff;\n}\n"
        << "window.nc-window calendar:selected, window.nc-window calendar grid label.day-number:selected {\n"
        << "  background: linear-gradient(to bottom, " << pal.light << " 0%, " << pal.base << " 100%);\n"
        << "  color: #ffffff; border-radius: 6px;\n}\n";

    gtk_css_provider_load_from_string(st->cssProv, css.str().c_str());
    refreshLocaleLabels(st, langChanged);
}

// ---- D-Bus org.freedesktop.Notifications handler ----
static void onDbusMethodCall(
    GDBusConnection*, const gchar*, const gchar*, const gchar*,
    const gchar* methodName, GVariant* params, GDBusMethodInvocation* invocation, gpointer userData)
{
    auto* st = static_cast<NcState*>(userData);
    if (std::strcmp(methodName, "GetCapabilities") == 0) {
        const gchar* caps[] = {"body", "body-markup", "icon-static", "persistence", nullptr};
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(^as)", caps));
    } else if (std::strcmp(methodName, "GetServerInformation") == 0) {
        g_dbus_method_invocation_return_value(
            invocation, g_variant_new("(ssss)", "SnowLeopardNotificationCenter", "Apple/Arch", "10.13", "1.2"));
    } else if (std::strcmp(methodName, "CloseNotification") == 0) {
        guint32 nid = 0;
        g_variant_get(params, "(u)", &nid);
        removeNotification(st, nid);
        g_dbus_method_invocation_return_value(invocation, nullptr);
    } else if (std::strcmp(methodName, "Notify") == 0) {
        const gchar* appName = nullptr;
        guint32 replacesId = 0;
        const gchar* appIcon = nullptr;
        const gchar* summary = nullptr;
        const gchar* body = nullptr;
        GVariant* actions = nullptr;
        GVariant* hints = nullptr;
        gint32 timeout = 0;
        g_variant_get(params, "(&su&s&s&s@as@a{sv}i)",
                      &appName, &replacesId, &appIcon, &summary, &body, &actions, &hints, &timeout);
        if (actions) g_variant_unref(actions);
        std::string desktopEntryHint;
        if (hints) {
            gchar* deStr = nullptr;
            if (g_variant_lookup(hints, "desktop-entry", "s", &deStr) && deStr) {
                desktopEntryHint = deStr;
                g_free(deStr);
            }
            g_variant_unref(hints);
        }

        uint32_t nid = (replacesId > 0) ? replacesId : st->nextId++;
        NotifItem item;
        item.id           = nid;
        item.appName      = (appName && *appName) ? appName : "Sistema";
        item.desktopEntry = desktopEntryHint;
        item.icon         = (appIcon && *appIcon) ? appIcon : "preferences-system-notifications";
        item.summary = (summary && *summary) ? summary : "Notificação";
        item.body    = body ? body : "";
        item.timeStr = nowTimeHHMM();

        auto& v = st->notifications;
        v.erase(std::remove_if(v.begin(), v.end(), [nid](const NotifItem& x) { return x.id == nid; }), v.end());
        v.push_back(item);
        if (v.size() > 40) v.erase(v.begin(), v.begin() + static_cast<long>(v.size() - 40));
        saveCache(st);
        rebuildNotificationsList(st);

        if (!st->dnd && (!st->ncWin || !gtk_widget_get_visible(GTK_WIDGET(st->ncWin)))) {
            showBanner(st, item);
        }
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(u)", nid));
    }
}

static const GDBusInterfaceVTable DBUS_VTABLE = {onDbusMethodCall, nullptr, nullptr, {nullptr}};

static void onBusAcquired(GDBusConnection* conn, const gchar*, gpointer userData) {
    auto* st = static_cast<NcState*>(userData);
    if (!st->dbusIntro) st->dbusIntro = g_dbus_node_info_new_for_xml(NOTIF_IFACE_XML, nullptr);
    if (!st->dbusIntro || !st->dbusIntro->interfaces || !st->dbusIntro->interfaces[0]) return;
    st->dbusRegId = g_dbus_connection_register_object(
        conn, "/org/freedesktop/Notifications",
        st->dbusIntro->interfaces[0], &DBUS_VTABLE, st, nullptr, nullptr);
}

static std::tuple<GtkWidget*, GtkWidget*, GtkLabel*> makeWidgetCard(const std::string& title, const char* iconName) {
    GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(card, "hs-card");

    GtkWidget* hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(hdr, "hs-card-header");
    GtkWidget* img = gtk_image_new_from_icon_name(iconName);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 14);
    gtk_box_append(GTK_BOX(hdr), img);

    std::string up = utf8Upper(title);
    GtkWidget* lbl = gtk_label_new(up.c_str());
    gtk_widget_add_css_class(lbl, "hs-card-header-title");
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_widget_set_hexpand(lbl, TRUE);
    gtk_box_append(GTK_BOX(hdr), lbl);
    gtk_box_append(GTK_BOX(card), hdr);

    GtkWidget* body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(body, "hs-card-body");
    gtk_box_append(GTK_BOX(card), body);
    return {card, body, GTK_LABEL(lbl)};
}

static void buildUi(NcState* st) {
    // 1. Sidebar window
    GtkWidget* win = gtk_application_window_new(st->app);
    st->ncWin = GTK_WINDOW(win);
    gtk_window_set_title(st->ncWin, "Central de Notificações");
    gtk_widget_add_css_class(win, "nc-window");
    gtk_window_set_decorated(st->ncWin, FALSE);
    gtk_window_set_resizable(st->ncWin, FALSE);
    gtk_window_set_default_size(st->ncWin, NcState::SIDEBAR_W, 1050);

    if (gtk_layer_is_supported()) {
        gtk_layer_init_for_window(st->ncWin);
        gtk_layer_set_namespace(st->ncWin, "snowleopard-notification-center");
        gtk_layer_set_layer(st->ncWin, GTK_LAYER_SHELL_LAYER_OVERLAY);
        gtk_layer_set_anchor(st->ncWin, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
        gtk_layer_set_anchor(st->ncWin, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_layer_set_anchor(st->ncWin, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
        gtk_layer_set_margin(st->ncWin, GTK_LAYER_SHELL_EDGE_TOP, 31);
        gtk_layer_set_margin(st->ncWin, GTK_LAYER_SHELL_EDGE_RIGHT, NcState::HIDDEN_MARGIN);
        gtk_layer_set_margin(st->ncWin, GTK_LAYER_SHELL_EDGE_BOTTOM, 0);
        gtk_layer_set_exclusive_zone(st->ncWin, -1);
        gtk_layer_set_keyboard_mode(st->ncWin, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
    }

    GtkEventController* keyCtrl = gtk_event_controller_key_new();
    g_signal_connect(keyCtrl, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint kv, guint, GdkModifierType, gpointer d) -> gboolean {
        if (kv == GDK_KEY_Escape) {
            auto* s = static_cast<NcState*>(d);
            if (s->editMode) {
                setEditMode(s, false);
            } else {
                ncAnimateClose(s);
            }
            return TRUE;
        }
        return FALSE;
    }), st);
    gtk_widget_add_controller(win, keyCtrl);

    GtkWidget* sidebar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(sidebar, "nc-sidebar");
    gtk_widget_set_size_request(sidebar, NcState::SIDEBAR_W, -1);
    gtk_window_set_child(st->ncWin, sidebar);

    // Segmented control
    GtkWidget* segWrap = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_add_css_class(segWrap, "seg-wrap");
    gtk_box_set_homogeneous(GTK_BOX(segWrap), TRUE);
    gtk_widget_set_hexpand(segWrap, TRUE);

    st->btnToday = gtk_button_new_with_label("Hoje");
    gtk_widget_add_css_class(st->btnToday, "seg-btn");
    gtk_widget_add_css_class(st->btnToday, "active");
    gtk_widget_set_hexpand(st->btnToday, TRUE);

    st->btnNotifs = gtk_button_new_with_label("Notificações");
    gtk_widget_add_css_class(st->btnNotifs, "seg-btn");
    gtk_widget_set_hexpand(st->btnNotifs, TRUE);

    gtk_box_append(GTK_BOX(segWrap), st->btnToday);
    gtk_box_append(GTK_BOX(segWrap), st->btnNotifs);
    gtk_box_append(GTK_BOX(sidebar), segWrap);

    GtkWidget* stackW = gtk_stack_new();
    st->stack = GTK_STACK(stackW);
    gtk_stack_set_transition_type(st->stack, GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT_RIGHT);
    gtk_stack_set_transition_duration(st->stack, 180);
    gtk_widget_set_vexpand(stackW, TRUE);
    gtk_box_append(GTK_BOX(sidebar), stackW);

    g_signal_connect(st->btnToday, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<NcState*>(d);
        gtk_widget_add_css_class(s->btnToday, "active");
        gtk_widget_remove_css_class(s->btnNotifs, "active");
        gtk_stack_set_visible_child_name(s->stack, "today");
        resetCalendarToday(s);
        refreshTodayWidgets(s);
    }), st);
    g_signal_connect(st->btnNotifs, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<NcState*>(d);
        gtk_widget_add_css_class(s->btnNotifs, "active");
        gtk_widget_remove_css_class(s->btnToday, "active");
        gtk_stack_set_visible_child_name(s->stack, "notifs");
        rebuildNotificationsList(s);
    }), st);

    // ---- TODAY TAB ----
    GtkWidget* todayScroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(todayScroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(todayScroll, TRUE);
    GtkWidget* todayBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(todayScroll), todayBox);

    GtkWidget* dateCard = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(dateCard, "date-card");
    GtkWidget* dLbl = gtk_label_new("");
    st->dateLbl = GTK_LABEL(dLbl);
    gtk_widget_add_css_class(dLbl, "today-date");
    gtk_widget_set_halign(dLbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(dateCard), dLbl);
    gtk_box_append(GTK_BOX(todayBox), dateCard);
    st->todayBox = todayBox;
    st->dateCard = dateCard;

    // Quick Controls card
    auto [qcCard, qcBody, qcTitle] = makeWidgetCard("Controles Rápidos", "preferences-system-symbolic");
    st->qcTitleLbl = qcTitle;

    GtkWidget* dndRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* dndL = gtk_label_new("Não Perturbe");
    st->dndLbl = GTK_LABEL(dndL);
    gtk_widget_add_css_class(dndL, "notif-summary");
    gtk_widget_set_halign(dndL, GTK_ALIGN_START);
    gtk_widget_set_hexpand(dndL, TRUE);
    GtkWidget* dndB = gtk_button_new_with_label("Desativado");
    st->dndBtn = GTK_BUTTON(dndB);
    gtk_widget_add_css_class(dndB, "action-pill");
    gtk_widget_add_css_class(dndB, "dnd-btn");
    g_signal_connect(dndB, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<NcState*>(d);
        s->dnd = !s->dnd;
        if (s->dnd) {
            gtk_button_set_label(s->dndBtn, tr(s, "nc.on", "Ativado").c_str());
            gtk_widget_add_css_class(GTK_WIDGET(s->dndBtn), "active");
        } else {
            gtk_button_set_label(s->dndBtn, tr(s, "nc.off", "Desativado").c_str());
            gtk_widget_remove_css_class(GTK_WIDGET(s->dndBtn), "active");
        }
    }), st);
    gtk_box_append(GTK_BOX(dndRow), dndL);
    gtk_box_append(GTK_BOX(dndRow), dndB);
    gtk_box_append(GTK_BOX(qcBody), dndRow);

    GtkWidget* tileRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* tileL = gtk_label_new("Modo Tiling");
    st->tileLbl = GTK_LABEL(tileL);
    gtk_widget_add_css_class(tileL, "notif-summary");
    gtk_widget_set_halign(tileL, GTK_ALIGN_START);
    gtk_widget_set_hexpand(tileL, TRUE);
    GtkWidget* tileB = gtk_button_new_with_label("Desativado");
    st->tileBtn = GTK_BUTTON(tileB);
    gtk_widget_add_css_class(tileB, "action-pill");
    gtk_widget_add_css_class(tileB, "dnd-btn");
    g_signal_connect(tileB, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<NcState*>(d);
        bool nowOn = !isTilingEnabled();
        std::string newVal = nowOn ? "all" : "none";
        std::string iniPath = homeDir() + "/.config/wayfire.ini";
        std::ifstream in(iniPath);
        if (in) {
            std::string txt((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            in.close();
            std::regex rx(R"(^tile_by_default\s*=.*$)", std::regex::multiline);
            txt = std::regex_replace(txt, rx, "tile_by_default = " + newVal);
            std::ofstream out(iniPath);
            if (out) out << txt;
        }
        if (nowOn) {
            gtk_button_set_label(s->tileBtn, tr(s, "nc.on", "Ativado").c_str());
            gtk_widget_add_css_class(GTK_WIDGET(s->tileBtn), "active");
        } else {
            gtk_button_set_label(s->tileBtn, tr(s, "nc.off", "Desativado").c_str());
            gtk_widget_remove_css_class(GTK_WIDGET(s->tileBtn), "active");
        }
        migrateAllWindowsTiling(nowOn);
    }), st);
    gtk_box_append(GTK_BOX(tileRow), tileL);
    gtk_box_append(GTK_BOX(tileRow), tileB);
    gtk_box_append(GTK_BOX(qcBody), tileRow);

    GtkWidget* actRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_set_homogeneous(GTK_BOX(actRow), TRUE);
    GtkWidget* btnShotW = gtk_button_new_with_label("Capturar Tela");
    st->btnShot = GTK_BUTTON(btnShotW);
    gtk_widget_add_css_class(btnShotW, "action-pill");
    g_signal_connect(btnShotW, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<NcState*>(d);
        ncAnimateClose(s);
        g_timeout_add(240, +[](gpointer) -> gboolean {
            spawnArgv({homeDir() + "/.local/bin/snowleopard-screenshot"});
            return G_SOURCE_REMOVE;
        }, nullptr);
    }), st);
    GtkWidget* btnSpotW = gtk_button_new_with_label("Spotlight");
    gtk_widget_add_css_class(btnSpotW, "action-pill");
    g_signal_connect(btnSpotW, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<NcState*>(d);
        ncAnimateClose(s);
        g_timeout_add(160, +[](gpointer) -> gboolean {
            spawnArgv({homeDir() + "/.local/bin/snowleopard-spotlight"});
            return G_SOURCE_REMOVE;
        }, nullptr);
    }), st);
    gtk_box_append(GTK_BOX(actRow), btnShotW);
    gtk_box_append(GTK_BOX(actRow), btnSpotW);
    gtk_box_append(GTK_BOX(qcBody), actRow);
    gtk_box_append(GTK_BOX(todayBox), qcCard);
    st->qcCard = qcCard;
    if (GtkWidget* hb = attachCardDnD(st, qcCard, "quick_controls")) st->builtinEditBtns.push_back(hb);

    // System Monitor card
    auto [sysCard, sysBody, sysTitle] = makeWidgetCard("Monitor do Sistema", "utilities-system-monitor-symbolic");
    st->sysTitleLbl = sysTitle;
    auto addMetricRow = [&](const char* name, GtkLabel*& outName, GtkLabel*& outVal, GtkProgressBar*& outBar) {
        GtkWidget* r = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        GtkWidget* nl = gtk_label_new(name);
        outName = GTK_LABEL(nl);
        gtk_widget_add_css_class(nl, "metric-label");
        gtk_widget_set_halign(nl, GTK_ALIGN_START);
        gtk_widget_set_hexpand(nl, TRUE);
        GtkWidget* vl = gtk_label_new("—");
        outVal = GTK_LABEL(vl);
        gtk_widget_add_css_class(vl, "metric-val");
        gtk_box_append(GTK_BOX(r), nl);
        gtk_box_append(GTK_BOX(r), vl);
        gtk_box_append(GTK_BOX(sysBody), r);
        GtkWidget* pb = gtk_progress_bar_new();
        outBar = GTK_PROGRESS_BAR(pb);
        gtk_box_append(GTK_BOX(sysBody), pb);
    };
    addMetricRow("Processador (CPU)", st->cpuNameLbl, st->cpuValLbl, st->cpuBar);
    addMetricRow("Memória RAM", st->ramNameLbl, st->ramValLbl, st->ramBar);
    addMetricRow("Disco (Arch Linux)", st->diskNameLbl, st->diskValLbl, st->diskBar);
    gtk_box_append(GTK_BOX(todayBox), sysCard);
    st->sysCard = sysCard;
    if (GtkWidget* hb = attachCardDnD(st, sysCard, "system_monitor")) st->builtinEditBtns.push_back(hb);

    // Calendar card (with Today reset button!)
    auto [calCard, calBody, calTitle] = makeWidgetCard("Calendário", "x-office-calendar-symbolic");
    st->calBody = calBody;
    st->calTitleLbl = calTitle;
    if (GtkWidget* calHdr = gtk_widget_get_first_child(calCard)) {
        GtkWidget* todayBtnW = gtk_button_new_with_label("Hoje");
        st->calTodayBtn = GTK_BUTTON(todayBtnW);
        gtk_widget_add_css_class(todayBtnW, "action-pill");
        g_signal_connect(todayBtnW, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
            resetCalendarToday(static_cast<NcState*>(d));
        }), st);
        gtk_box_append(GTK_BOX(calHdr), todayBtnW);
    }
    st->calendar = gtk_calendar_new();
    gtk_box_append(GTK_BOX(calBody), st->calendar);
    gtk_box_append(GTK_BOX(todayBox), calCard);
    st->calCard = calCard;
    if (GtkWidget* hb = attachCardDnD(st, calCard, "calendar")) st->builtinEditBtns.push_back(hb);

    // Botão estilo macOS "Editar Widgets" no rodapé da aba Hoje
    GtkWidget* editWrap = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_halign(editWrap, GTK_ALIGN_CENTER);
    GtkWidget* editBtnW = gtk_button_new_with_label("Editar Widgets");
    st->editWidgetsBtn = GTK_BUTTON(editBtnW);
    st->editWidgetsWrap = editWrap;
    gtk_widget_add_css_class(editBtnW, "action-pill");
    gtk_widget_add_css_class(editBtnW, "edit-widgets-btn");
    g_signal_connect(editBtnW, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<NcState*>(d);
        setEditMode(s, !s->editMode);
    }), st);
    gtk_box_append(GTK_BOX(editWrap), editBtnW);
    gtk_box_append(GTK_BOX(todayBox), editWrap);

    applyWidgetLayout(st);

    gtk_stack_add_named(st->stack, todayScroll, "today");

    // ---- NOTIFICATIONS TAB ----
    GtkWidget* nOuter = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_vexpand(nOuter, TRUE);

    GtkWidget* hdrRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(hdrRow, "notif-bar-card");
    GtkWidget* cntL = gtk_label_new("NOTIFICAÇÕES");
    st->notifCountLbl = GTK_LABEL(cntL);
    gtk_widget_add_css_class(cntL, "hs-card-header-title");
    gtk_widget_set_halign(cntL, GTK_ALIGN_START);
    gtk_widget_set_hexpand(cntL, TRUE);
    gtk_box_append(GTK_BOX(hdrRow), cntL);

    GtkWidget* clrBtnW = gtk_button_new_with_label("Limpar Tudo");
    st->clearBtn = GTK_BUTTON(clrBtnW);
    gtk_widget_add_css_class(clrBtnW, "action-pill");
    g_signal_connect(clrBtnW, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<NcState*>(d);
        s->notifications.clear();
        saveCache(s);
        rebuildNotificationsList(s);
    }), st);
    gtk_box_append(GTK_BOX(hdrRow), clrBtnW);
    gtk_box_append(GTK_BOX(nOuter), hdrRow);

    GtkWidget* nScroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(nScroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(nScroll, TRUE);
    st->notifListBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(nScroll), st->notifListBox);
    gtk_box_append(GTK_BOX(nOuter), nScroll);

    gtk_stack_add_named(st->stack, nOuter, "notifs");

    // 2. Transparent click-outside dismiss overlay
    GtkWidget* dWin = gtk_window_new();
    gtk_window_set_application(GTK_WINDOW(dWin), st->app);
    st->dismissWin = GTK_WINDOW(dWin);
    gtk_widget_add_css_class(dWin, "nc-dismiss-window");
    gtk_window_set_decorated(st->dismissWin, FALSE);
    if (gtk_layer_is_supported()) {
        gtk_layer_init_for_window(st->dismissWin);
        gtk_layer_set_namespace(st->dismissWin, "snowleopard-nc-dismiss");
        gtk_layer_set_layer(st->dismissWin, GTK_LAYER_SHELL_LAYER_OVERLAY);
        gtk_layer_set_anchor(st->dismissWin, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
        gtk_layer_set_anchor(st->dismissWin, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
        gtk_layer_set_anchor(st->dismissWin, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
        gtk_layer_set_anchor(st->dismissWin, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_layer_set_margin(st->dismissWin, GTK_LAYER_SHELL_EDGE_TOP, 31);
        gtk_layer_set_margin(st->dismissWin, GTK_LAYER_SHELL_EDGE_RIGHT, NcState::SIDEBAR_W);
        gtk_layer_set_exclusive_zone(st->dismissWin, -1);
        gtk_layer_set_keyboard_mode(st->dismissWin, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    }
    GtkWidget* bgBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(bgBox, "nc-dismiss-bg");
    gtk_widget_set_hexpand(bgBox, TRUE);
    gtk_widget_set_vexpand(bgBox, TRUE);
    gtk_window_set_child(st->dismissWin, bgBox);

    GtkGesture* outClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(outClick), 0);
    g_signal_connect(outClick, "pressed", G_CALLBACK(+[](GtkGestureClick*, int, double, double, gpointer d) {
        ncAnimateClose(static_cast<NcState*>(d));
    }), st);
    gtk_widget_add_controller(dWin, GTK_EVENT_CONTROLLER(outClick));
    gtk_widget_set_visible(dWin, FALSE);
    gtk_widget_set_visible(win, FALSE);

    // 3. Floating Top-Right Notification Banner (no Wayfire blur, outer shadow margin)
    GtkWidget* bWin = gtk_window_new();
    gtk_window_set_application(GTK_WINDOW(bWin), st->app);
    st->bannerWin = GTK_WINDOW(bWin);
    gtk_window_set_title(st->bannerWin, "High Sierra Notification Banner");
    gtk_widget_add_css_class(bWin, "banner-window");
    gtk_window_set_decorated(st->bannerWin, FALSE);
    gtk_window_set_resizable(st->bannerWin, FALSE);
    gtk_window_set_default_size(st->bannerWin, 368, -1);

    if (gtk_layer_is_supported()) {
        gtk_layer_init_for_window(st->bannerWin);
        gtk_layer_set_namespace(st->bannerWin, "snowleopard-banner");
        gtk_layer_set_layer(st->bannerWin, GTK_LAYER_SHELL_LAYER_OVERLAY);
        gtk_layer_set_anchor(st->bannerWin, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
        gtk_layer_set_anchor(st->bannerWin, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_layer_set_margin(st->bannerWin, GTK_LAYER_SHELL_EDGE_TOP, 32);
        gtk_layer_set_margin(st->bannerWin, GTK_LAYER_SHELL_EDGE_RIGHT, -360);
        gtk_layer_set_exclusive_zone(st->bannerWin, -1);
        gtk_layer_set_keyboard_mode(st->bannerWin, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    }

    GtkWidget* bCard = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_add_css_class(bCard, "banner-card");
    gtk_widget_set_size_request(bCard, 344, -1);
    gtk_window_set_child(st->bannerWin, bCard);

    GtkWidget* bIco = gtk_image_new_from_icon_name("preferences-system-notifications");
    st->bannerIcon = GTK_IMAGE(bIco);
    gtk_image_set_pixel_size(st->bannerIcon, 36);
    gtk_widget_set_valign(bIco, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(bCard), bIco);

    GtkWidget* tCol = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(tCol, TRUE);
    gtk_box_append(GTK_BOX(bCard), tCol);

    GtkWidget* tRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_append(GTK_BOX(tCol), tRow);

    GtkWidget* bApp = gtk_label_new("SISTEMA");
    st->bannerAppLbl = GTK_LABEL(bApp);
    gtk_widget_add_css_class(bApp, "hs-card-header-title");
    gtk_widget_set_halign(bApp, GTK_ALIGN_START);
    gtk_widget_set_hexpand(bApp, TRUE);
    gtk_box_append(GTK_BOX(tRow), bApp);

    GtkWidget* bTime = gtk_label_new("agora");
    st->bannerTimeLbl = GTK_LABEL(bTime);
    gtk_widget_add_css_class(bTime, "hs-card-time");
    gtk_box_append(GTK_BOX(tRow), bTime);

    GtkWidget* bClose = gtk_button_new_with_label("×");
    gtk_widget_add_css_class(bClose, "card-close-btn");
    g_signal_connect(bClose, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        bannerAnimateHide(static_cast<NcState*>(d));
    }), st);
    gtk_box_append(GTK_BOX(tRow), bClose);

    GtkWidget* bSum = gtk_label_new("");
    st->bannerSumLbl = GTK_LABEL(bSum);
    gtk_widget_add_css_class(bSum, "notif-summary");
    gtk_widget_set_halign(bSum, GTK_ALIGN_START);
    gtk_label_set_wrap(st->bannerSumLbl, TRUE);
    gtk_label_set_max_width_chars(st->bannerSumLbl, 36);
    gtk_box_append(GTK_BOX(tCol), bSum);

    GtkWidget* bBody = gtk_label_new("");
    st->bannerBodyLbl = GTK_LABEL(bBody);
    gtk_widget_add_css_class(bBody, "notif-body");
    gtk_widget_set_halign(bBody, GTK_ALIGN_START);
    gtk_label_set_wrap(st->bannerBodyLbl, TRUE);
    gtk_label_set_max_width_chars(st->bannerBodyLbl, 38);
    gtk_box_append(GTK_BOX(tCol), bBody);

    GtkGesture* banClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(banClick), GDK_BUTTON_PRIMARY);
    g_signal_connect(banClick, "pressed", G_CALLBACK(+[](GtkGestureClick*, gint, gdouble, gdouble, gpointer d) {
        auto* s = static_cast<NcState*>(d);
        focusNotificationApp(s->banAppName, s->banDesktopEntry);
        bannerAnimateHide(s);
    }), st);
    gtk_widget_add_controller(bIco, GTK_EVENT_CONTROLLER(banClick));
    gtk_widget_set_cursor_from_name(bIco, "pointer");

    GtkGesture* banClickCol = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(banClickCol), GDK_BUTTON_PRIMARY);
    g_signal_connect(banClickCol, "pressed", G_CALLBACK(+[](GtkGestureClick*, gint, gdouble, gdouble, gpointer d) {
        auto* s = static_cast<NcState*>(d);
        focusNotificationApp(s->banAppName, s->banDesktopEntry);
        bannerAnimateHide(s);
    }), st);
    gtk_widget_add_controller(bSum, GTK_EVENT_CONTROLLER(banClickCol));
    gtk_widget_set_cursor_from_name(bSum, "pointer");

    GtkGesture* banClickBody = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(banClickBody), GDK_BUTTON_PRIMARY);
    g_signal_connect(banClickBody, "pressed", G_CALLBACK(+[](GtkGestureClick*, gint, gdouble, gdouble, gpointer d) {
        auto* s = static_cast<NcState*>(d);
        focusNotificationApp(s->banAppName, s->banDesktopEntry);
        bannerAnimateHide(s);
    }), st);
    gtk_widget_add_controller(bBody, GTK_EVENT_CONTROLLER(banClickBody));
    gtk_widget_set_cursor_from_name(bBody, "pointer");

    gtk_widget_set_visible(bWin, FALSE);
}

static gboolean onNcSocket(GIOChannel*, GIOCondition, gpointer d) {
    auto* st = static_cast<NcState*>(d);
    char buf[128];
    ssize_t n = recv(st->sockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg(buf);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == ' ')) msg.pop_back();
    if (msg == "toggle") ncToggle(st);
    else if (msg == "close") ncAnimateClose(st);
    else if (msg == "reload") applyNcTheme(st);
    return G_SOURCE_CONTINUE;
}

} // namespace

extern "C" void sl_notifications_init(GtkApplication* app) {
    g_nc = new NcState();
    auto* st = g_nc;
    st->app = app;
    loadCache(st);
    buildUi(st);
    applyNcTheme(st);

    // Register org.freedesktop.Notifications on Session D-Bus
    st->dbusOwnerId = g_bus_own_name(
        G_BUS_TYPE_SESSION,
        "org.freedesktop.Notifications",
        static_cast<GBusNameOwnerFlags>(G_BUS_NAME_OWNER_FLAGS_REPLACE | G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT),
        onBusAcquired, nullptr, nullptr, st, nullptr);

    // Bind control DGRAM socket
    std::string sp = runtimeDir() + "/snowleopard-nc.sock";
    unlink(sp.c_str());
    st->sockFd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (st->sockFd >= 0) {
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
        if (bind(st->sockFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            GIOChannel* ch = g_io_channel_unix_new(st->sockFd);
            g_io_add_watch(ch, G_IO_IN, onNcSocket, st);
            g_io_channel_unref(ch);
        }
    }
}

extern "C" void sl_notifications_toggle() {
    ncToggle(g_nc);
}

extern "C" void sl_notifications_reload() {
    applyNcTheme(g_nc);
}

extern "C" void sl_notifications_shutdown() {
    if (!g_nc) return;
    if (g_nc->dbusOwnerId) g_bus_unown_name(g_nc->dbusOwnerId);
    if (g_nc->dbusIntro) g_dbus_node_info_unref(g_nc->dbusIntro);
    if (g_nc->sockFd >= 0) close(g_nc->sockFd);
    unlink((runtimeDir() + "/snowleopard-nc.sock").c_str());
    delete g_nc;
    g_nc = nullptr;
}
