// Snow Leopard Modernized — Native C++17 GTK4 Calendar Popover
// Hosted inside snowleopard-shell (0 Python processes, instant open, unified popover_style.hpp).

#include "popover_style.hpp"

#include <ctime>

namespace {

using namespace sl;

static const char* const PT_WEEKDAYS[7] = {
    "Domingo", "Segunda-feira", "Terça-feira", "Quarta-feira",
    "Quinta-feira", "Sexta-feira", "Sábado"
};
static const char* const EN_WEEKDAYS[7] = {
    "Sunday", "Monday", "Tuesday", "Wednesday",
    "Thursday", "Friday", "Saturday"
};
static const char* const PT_MONTHS[13] = {
    "", "Janeiro", "Fevereiro", "Março", "Abril", "Maio", "Junho",
    "Julho", "Agosto", "Setembro", "Outubro", "Novembro", "Dezembro"
};
static const char* const EN_MONTHS[13] = {
    "", "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};

struct CalendarPopoverState {
    GtkApplication* app      = nullptr;
    GtkWindow*      win      = nullptr;
    GtkWidget*      card     = nullptr;
    GtkWidget*      titleLbl = nullptr;
    GtkWidget*      subLbl   = nullptr;
    GtkWidget*      calendar = nullptr;
    GtkWidget*      btnToday = nullptr;
    GtkWidget*      btnNc    = nullptr;
    GtkCssProvider* cssProv  = nullptr;

    bool        dark     = false;
    bool        blurOff  = false;
    AccentPal   pal      = buildAccentPal("#2080eb");
    std::string langCode = "pt_BR";
    std::map<std::string, std::string> loc;

    bool isOpen = false;
    int  sockFd = -1;
};

static CalendarPopoverState* g_cal = nullptr;

static std::string calSockPath() {
    return runtimeDir() + "/snowleopard-calendar.sock";
}

static std::string trCal(CalendarPopoverState* st, const std::string& key, const std::string& fallback) {
    if (!st) return fallback;
    auto it = st->loc.find(key);
    return (it != st->loc.end() && !it->second.empty()) ? it->second : fallback;
}

static void applyCalendarCss(CalendarPopoverState* st) {
    if (!st) return;
    json cfg = loadSettingsJson();
    st->dark     = cfg.value("dark_mode", false);
    st->blurOff  = isBlurOff(cfg);
    st->pal      = buildAccentPal(cfg.value("accent_color", std::string("#2080eb")));
    st->langCode = getLocaleCode(cfg);
    st->loc      = loadLocaleMap(st->langCode);

    const char* cardBg     = popoverCardBg(st->dark, st->blurOff);
    const char* cardBorder = popoverCardBorder(st->dark, st->blurOff);
    const char* cardShadow = popoverCardShadow(st->dark);

    std::ostringstream css;
    if (st->dark) {
        css << "window.sl-cal-win { background: transparent; color: #f0f0f0; "
            << "font-family: \"Inter\", \"SF Pro Text\", sans-serif; font-size: 13px; }\n"
            << ".sl-cal-card { background: " << cardBg << "; border-radius: 14px; "
            << "border: 1px solid " << cardBorder << "; box-shadow: " << cardShadow << "; "
            << "padding: 14px 16px 12px 16px; }\n"
            << ".sl-cal-title { font-size: 14px; font-weight: 700; color: #f2f2f2; }\n"
            << ".sl-cal-sub { font-size: 11.5px; font-weight: 500; color: #a2a2a2; margin-bottom: 6px; }\n"
            << "calendar.sl-cal-widget { background: transparent; border: none; box-shadow: none; "
            << "padding: 2px 0; color: #f0f0f0; font-size: 12.5px; }\n"
            << "calendar.sl-cal-widget > header { padding: 2px 4px 6px 4px; font-weight: 700; "
            << "color: #f2f2f2; background: transparent; border: none; box-shadow: none; }\n"
            << "calendar.sl-cal-widget > header button { color: #e0e0e0; background: transparent; "
            << "background-image: none; border: none; box-shadow: none; border-radius: 6px; }\n"
            << "calendar.sl-cal-widget > header button:hover { background: rgba(255, 255, 255, 0.10); }\n"
            << "calendar.sl-cal-widget:selected, calendar.sl-cal-widget grid label.day-number:selected { "
            << "background: linear-gradient(to bottom, " << st->pal.light << " 0%, " << st->pal.base << " 100%); "
            << "color: #ffffff; border-radius: 7px; }\n"
            << "separator.sl-cal-sep { background: rgba(255, 255, 255, 0.12); min-height: 1px; margin: 9px 0 8px 0; }\n"
            << "button.sl-cal-pill { background: linear-gradient(to bottom, rgba(64, 64, 64, 0.88), rgba(44, 44, 44, 0.88)); "
            << "background-image: none; box-shadow: none; border: 1px solid rgba(255, 255, 255, 0.18); "
            << "border-radius: 7px; padding: 5px 11px; color: #f0f0f0; font-size: 12px; font-weight: 600; }\n"
            << "button.sl-cal-pill:hover { background: linear-gradient(to bottom, " << st->pal.light << " 0%, "
            << st->pal.base << " 100%); color: #ffffff; border-color: " << st->pal.rgba45 << "; }\n";
    } else {
        css << "window.sl-cal-win { background: transparent; color: #181c24; "
            << "font-family: \"Inter\", \"SF Pro Text\", sans-serif; font-size: 13px; }\n"
            << ".sl-cal-card { background: " << cardBg << "; border-radius: 14px; "
            << "border: 1px solid " << cardBorder << "; box-shadow: " << cardShadow << "; "
            << "padding: 14px 16px 12px 16px; }\n"
            << ".sl-cal-title { font-size: 14px; font-weight: 700; color: #141923; }\n"
            << ".sl-cal-sub { font-size: 11.5px; font-weight: 500; color: #556072; margin-bottom: 6px; }\n"
            << "calendar.sl-cal-widget { background: transparent; border: none; box-shadow: none; "
            << "padding: 2px 0; color: #181c24; font-size: 12.5px; }\n"
            << "calendar.sl-cal-widget > header { padding: 2px 4px 6px 4px; font-weight: 700; "
            << "color: #141923; background: transparent; border: none; box-shadow: none; }\n"
            << "calendar.sl-cal-widget > header button { color: #1e2736; background: transparent; "
            << "background-image: none; border: none; box-shadow: none; border-radius: 6px; }\n"
            << "calendar.sl-cal-widget > header button:hover { background: rgba(30, 42, 62, 0.08); }\n"
            << "calendar.sl-cal-widget:selected, calendar.sl-cal-widget grid label.day-number:selected { "
            << "background: linear-gradient(to bottom, " << st->pal.light << " 0%, " << st->pal.base << " 100%); "
            << "color: #ffffff; border-radius: 7px; }\n"
            << "separator.sl-cal-sep { background: rgba(25, 36, 52, 0.12); min-height: 1px; margin: 9px 0 8px 0; }\n"
            << "button.sl-cal-pill { background: linear-gradient(to bottom, rgba(255, 255, 255, 0.82), rgba(235, 239, 246, 0.80)); "
            << "background-image: none; box-shadow: none; border: 1px solid rgba(30, 42, 62, 0.18); "
            << "border-radius: 7px; padding: 5px 11px; color: #1a2130; font-size: 12px; font-weight: 600; }\n"
            << "button.sl-cal-pill:hover { background: linear-gradient(to bottom, " << st->pal.light << " 0%, "
            << st->pal.base << " 100%); color: #ffffff; border-color: " << st->pal.rgba45 << "; }\n";
    }

    if (!st->cssProv) {
        st->cssProv = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(
            gdk_display_get_default(),
            GTK_STYLE_PROVIDER(st->cssProv),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2);
    }
    std::string cssStr = css.str();
    gtk_css_provider_load_from_string(st->cssProv, cssStr.c_str());
}

static void refreshCalendarDate(CalendarPopoverState* st) {
    if (!st) return;
    std::time_t now = std::time(nullptr);
    std::tm lt{};
    localtime_r(&now, &lt);

    bool isPt = (st->langCode.rfind("pt", 0) == 0);
    int wday = std::max(0, std::min(6, lt.tm_wday));
    int mon  = std::max(1, std::min(12, lt.tm_mon + 1));
    int day  = lt.tm_mday;
    int year = lt.tm_year + 1900;

    std::string weekdayTxt = isPt ? PT_WEEKDAYS[wday] : EN_WEEKDAYS[wday];
    std::string dateTxt = isPt
        ? (std::to_string(day) + " de " + PT_MONTHS[mon] + " de " + std::to_string(year))
        : (std::string(EN_MONTHS[mon]) + " " + std::to_string(day) + ", " + std::to_string(year));

    if (st->titleLbl) gtk_label_set_label(GTK_LABEL(st->titleLbl), weekdayTxt.c_str());
    if (st->subLbl)   gtk_label_set_label(GTK_LABEL(st->subLbl), dateTxt.c_str());
    if (st->btnToday) gtk_button_set_label(GTK_BUTTON(st->btnToday), trCal(st, "cal.today", "Hoje").c_str());
    if (st->btnNc)    gtk_button_set_label(GTK_BUTTON(st->btnNc), trCal(st, "cal.open_nc", "Central de Notificações").c_str());

    if (st->calendar) {
        GDateTime* dt = g_date_time_new_now_local();
        if (dt) {
            gtk_calendar_set_date(GTK_CALENDAR(st->calendar), dt);
            g_date_time_unref(dt);
        }
    }
}

static void closeCalendarPopover(CalendarPopoverState* st) {
    if (!st || !st->isOpen) return;
    st->isOpen = false;
    if (st->win) gtk_widget_set_visible(GTK_WIDGET(st->win), FALSE);
    unlink((runtimeDir() + "/snowleopard-overlay-open").c_str());
}

static void toggleCalendarPopover(CalendarPopoverState* st) {
    if (!st || !st->win) return;
    if (st->isOpen) {
        closeCalendarPopover(st);
        return;
    }
    closeOtherPopovers("calendar");
    applyCalendarCss(st);
    refreshCalendarDate(st);

    if (GdkMonitor* mon = activeMonitorForPopover()) {
        gtk_layer_set_monitor(st->win, mon);
        g_object_unref(mon);
    }

    st->isOpen = true;
    {
        std::ofstream f(runtimeDir() + "/snowleopard-overlay-open");
        f << "calendar\n";
    }
    gtk_widget_set_visible(GTK_WIDGET(st->win), TRUE);
    gtk_window_present(st->win);
}

static gboolean onCalSocket(GIOChannel*, GIOCondition, gpointer d) {
    auto* st = static_cast<CalendarPopoverState*>(d);
    char buf[128];
    ssize_t n = recv(st->sockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg = trimStr(std::string(buf));

    if (msg == "close")       closeCalendarPopover(st);
    else if (msg == "reload") applyCalendarCss(st);
    else if (msg == "toggle") toggleCalendarPopover(st);
    return G_SOURCE_CONTINUE;
}

} // namespace

extern "C" void sl_calendar_init(GtkApplication* app) {
    if (g_cal) return;
    g_cal = new CalendarPopoverState();
    auto* st = g_cal;
    st->app = app;
    applyCalendarCss(st);

    GtkWidget* w = initPopoverOverlayWindow(app, "sl-cal-win", "sl-cal-card", 6, 20, &st->card);
    st->win = GTK_WINDOW(w);
    gtk_box_set_spacing(GTK_BOX(st->card), 4);
    gtk_widget_set_size_request(st->card, 298, -1);

    st->titleLbl = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(st->titleLbl), 0.0f);
    gtk_widget_add_css_class(st->titleLbl, "sl-cal-title");
    gtk_box_append(GTK_BOX(st->card), st->titleLbl);

    st->subLbl = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(st->subLbl), 0.0f);
    gtk_widget_add_css_class(st->subLbl, "sl-cal-sub");
    gtk_box_append(GTK_BOX(st->card), st->subLbl);

    st->calendar = gtk_calendar_new();
    gtk_widget_add_css_class(st->calendar, "sl-cal-widget");
    gtk_box_append(GTK_BOX(st->card), st->calendar);

    GtkWidget* sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep, "sl-cal-sep");
    gtk_box_append(GTK_BOX(st->card), sep);

    GtkWidget* foot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    st->btnToday = gtk_button_new_with_label("Hoje");
    gtk_widget_add_css_class(st->btnToday, "sl-cal-pill");
    g_signal_connect(st->btnToday, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<CalendarPopoverState*>(d);
        if (!s || !s->calendar) return;
        GDateTime* dt = g_date_time_new_now_local();
        if (dt) {
            gtk_calendar_set_date(GTK_CALENDAR(s->calendar), dt);
            g_date_time_unref(dt);
        }
    }), st);
    gtk_box_append(GTK_BOX(foot), st->btnToday);

    st->btnNc = gtk_button_new_with_label("Central de Notificações");
    gtk_widget_add_css_class(st->btnNc, "sl-cal-pill");
    gtk_widget_set_hexpand(st->btnNc, TRUE);
    g_signal_connect(st->btnNc, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        closeCalendarPopover(static_cast<CalendarPopoverState*>(d));
        sl_notifications_toggle();
    }), st);
    gtk_box_append(GTK_BOX(foot), st->btnNc);
    gtk_box_append(GTK_BOX(st->card), foot);

    refreshCalendarDate(st);

    GtkGesture* gClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gClick), 0);
    g_signal_connect(gClick, "pressed", G_CALLBACK(+[](GtkGestureClick*, int, double x, double y, gpointer d) {
        auto* s = static_cast<CalendarPopoverState*>(d);
        GtkWidget* picked = gtk_widget_pick(GTK_WIDGET(s->win), x, y, GTK_PICK_DEFAULT);
        bool inside = (picked == s->card) || (picked && gtk_widget_is_ancestor(picked, s->card));
        if (!inside) closeCalendarPopover(s);
    }), st);
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(gClick));

    GtkEventController* kCtrl = gtk_event_controller_key_new();
    g_signal_connect(kCtrl, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer d) -> gboolean {
        if (keyval == GDK_KEY_Escape) {
            closeCalendarPopover(static_cast<CalendarPopoverState*>(d));
            return TRUE;
        }
        return FALSE;
    }), st);
    gtk_widget_add_controller(w, kCtrl);

    st->sockFd = bindPopoverSocket(calSockPath(), onCalSocket, st);
}

extern "C" void sl_calendar_reload() {
    applyCalendarCss(g_cal);
}

extern "C" void sl_calendar_shutdown() {
    if (!g_cal) return;
    if (g_cal->cssProv) g_object_unref(g_cal->cssProv);
    if (g_cal->sockFd >= 0) close(g_cal->sockFd);
    unlink(calSockPath().c_str());
    delete g_cal;
    g_cal = nullptr;
}
