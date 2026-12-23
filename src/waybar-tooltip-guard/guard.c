#define _GNU_SOURCE
#include <dlfcn.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Zero direct GTK3/GLib linkage! Safe if anything ever loads this .so,
// AND constructor immediately strips LD_PRELOAD inside waybar so child processes never inherit it.

typedef unsigned int guint;
typedef int gint;
typedef int gboolean;
typedef unsigned long gulong;
typedef void* gpointer;
typedef struct _GList { gpointer data; struct _GList* next; struct _GList* prev; } GList;

static int  g_is_waybar = 0;
static char g_rt[256]   = {0};

// Dynamically resolved GLib/GTK3 symbols (only resolved inside waybar)
static int (*real_g_application_run)(gpointer, int, char**) = NULL;
static guint (*fn_g_timeout_add)(guint, gboolean (*)(gpointer), gpointer) = NULL;
static gpointer (*fn_gtk_settings_get_default)(void) = NULL;
static void (*fn_g_object_set)(gpointer, const char*, ...) = NULL;
static GList* (*fn_gtk_window_list_toplevels)(void) = NULL;
static void (*fn_g_list_free)(GList*) = NULL;
static const char* (*fn_gtk_widget_get_name)(gpointer) = NULL;
static int (*fn_gtk_window_get_type_hint)(gpointer) = NULL;
static void (*fn_gtk_widget_hide)(gpointer) = NULL;
static gboolean (*fn_gtk_widget_get_visible)(gpointer) = NULL;
static gulong (*fn_gtk_container_get_type)(void) = NULL;
static gulong (*fn_gtk_event_box_get_type)(void) = NULL;
static gboolean (*fn_g_type_check_instance_is_a)(gpointer, gulong) = NULL;
static void (*fn_gtk_container_foreach)(gpointer, void (*)(gpointer, gpointer), gpointer) = NULL;
static void (*fn_gtk_widget_add_events)(gpointer, gint) = NULL;
static gpointer (*fn_g_object_get_data)(gpointer, const char*) = NULL;
static void (*fn_g_object_set_data)(gpointer, const char*, gpointer) = NULL;
static gulong (*fn_g_signal_connect_data)(gpointer, const char*, gpointer, gpointer, gpointer, int) = NULL;
static gpointer (*fn_gtk_widget_get_style_context)(gpointer) = NULL;
static void (*fn_gtk_style_context_add_class)(gpointer, const char*) = NULL;
static void (*fn_gtk_style_context_remove_class)(gpointer, const char*) = NULL;

__attribute__((constructor))
static void guard_ctor(void) {
    FILE* f = fopen("/proc/self/comm", "r");
    if (!f) return;
    char comm[64] = {0};
    if (fgets(comm, sizeof(comm), f)) {
        size_t n = strlen(comm);
        while (n > 0 && (comm[n - 1] == '\n' || comm[n - 1] == '\r')) comm[--n] = '\0';
        if (strcmp(comm, "waybar") == 0) {
            g_is_waybar = 1;
            // CRITICAL: Prevent GTK4 child processes spawned by waybar on-click from inheriting LD_PRELOAD!
            unsetenv("LD_PRELOAD");
        }
    }
    fclose(f);
}

static bool pid_alive(const char* fname) {
    char path[384];
    snprintf(path, sizeof(path), "%s/%s", g_rt, fname);
    FILE* f = fopen(path, "r");
    if (!f) return false;
    int pid = 0;
    int ok = fscanf(f, "%d", &pid);
    fclose(f);
    if (ok != 1 || pid <= 1) return false;
    return kill(pid, 0) == 0;
}

static bool any_overlay_open(void) {
    if (!g_rt[0]) {
        const char* rt = getenv("XDG_RUNTIME_DIR");
        snprintf(g_rt, sizeof(g_rt), "%s", rt && *rt ? rt : "/run/user/1000");
    }
    char flag[384];
    snprintf(flag, sizeof(flag), "%s/snowleopard-overlay-open", g_rt);
    if (access(flag, F_OK) == 0) return true;
    const char* pids[] = {
        "snowleopard-app-menu.pid",
        "snowleopard-appmenu.pid",
        "snowleopard-arch-menu.pid",
        "snowleopard-calendar-popover.pid",
        "snowleopard-volume-popover.pid",
        "snowleopard-screenshot-hud.pid",
        "snowleopard-spotlight.pid",
        "snowleopard-mc.pid",
        NULL,
    };
    for (int i = 0; pids[i]; ++i) {
        if (pid_alive(pids[i])) return true;
    }
    return false;
}

static void toggle_hover_class_recursive(gpointer widget, gpointer add_flag) {
    if (!widget || !fn_gtk_widget_get_style_context) return;
    gpointer sc = fn_gtk_widget_get_style_context(widget);
    if (sc) {
        if (add_flag) fn_gtk_style_context_add_class(sc, "sl-hover");
        else fn_gtk_style_context_remove_class(sc, "sl-hover");
    }
    if (fn_gtk_container_get_type && fn_g_type_check_instance_is_a && fn_gtk_container_foreach) {
        if (fn_g_type_check_instance_is_a(widget, fn_gtk_container_get_type())) {
            fn_gtk_container_foreach(widget, toggle_hover_class_recursive, add_flag);
        }
    }
}

static gboolean on_module_enter(gpointer widget, gpointer event, gpointer user_data) {
    (void)event;
    (void)user_data;
    if (!any_overlay_open()) {
        toggle_hover_class_recursive(widget, (gpointer)1);
    }
    return 0; // FALSE: let event propagate normally
}

static gboolean on_module_leave(gpointer widget, gpointer event, gpointer user_data) {
    (void)event;
    (void)user_data;
    toggle_hover_class_recursive(widget, NULL);
    return 0;
}

static void hook_event_boxes_recursive(gpointer widget, gpointer user_data) {
    (void)user_data;
    if (!widget) return;
    if (fn_gtk_event_box_get_type && fn_g_type_check_instance_is_a &&
        fn_g_type_check_instance_is_a(widget, fn_gtk_event_box_get_type())) {
        if (fn_g_object_get_data && !fn_g_object_get_data(widget, "sl-hov")) {
            fn_g_object_set_data(widget, "sl-hov", (gpointer)1);
            // GDK_ENTER_NOTIFY_MASK (1<<12) | GDK_LEAVE_NOTIFY_MASK (1<<13)
            if (fn_gtk_widget_add_events) {
                fn_gtk_widget_add_events(widget, (1 << 12) | (1 << 13));
            }
            if (fn_g_signal_connect_data) {
                fn_g_signal_connect_data(widget, "enter-notify-event", (gpointer)on_module_enter, NULL, NULL, 0);
                fn_g_signal_connect_data(widget, "leave-notify-event", (gpointer)on_module_leave, NULL, NULL, 0);
            }
        }
    }
    if (fn_gtk_container_get_type && fn_g_type_check_instance_is_a && fn_gtk_container_foreach) {
        if (fn_g_type_check_instance_is_a(widget, fn_gtk_container_get_type())) {
            fn_gtk_container_foreach(widget, hook_event_boxes_recursive, NULL);
        }
    }
}

static void hide_active_tooltips_and_clear_hover(bool overlay_open) {
    if (!fn_gtk_window_list_toplevels || !fn_g_list_free) return;
    GList* tops = fn_gtk_window_list_toplevels();
    for (GList* it = tops; it; it = it->next) {
        gpointer win = it->data;
        if (!win) continue;
        const char* nm = fn_gtk_widget_get_name ? fn_gtk_widget_get_name(win) : NULL;
        int hint = fn_gtk_window_get_type_hint ? fn_gtk_window_get_type_hint(win) : 0;
        // GDK_WINDOW_TYPE_HINT_TOOLTIP == 10
        if (overlay_open && (hint == 10 || (nm && strcmp(nm, "gtk-tooltip") == 0))) {
            if (fn_gtk_widget_get_visible && fn_gtk_widget_hide && fn_gtk_widget_get_visible(win)) {
                fn_gtk_widget_hide(win);
            }
        } else if (nm && strcmp(nm, "waybar") == 0) {
            hook_event_boxes_recursive(win, NULL);
            if (overlay_open) {
                toggle_hover_class_recursive(win, NULL);
            }
        }
    }
    fn_g_list_free(tops);
}

static gboolean poll_guard(gpointer data) {
    (void)data;
    static int last_open = -1;
    static int tick = 0;
    bool now_open = any_overlay_open();
    if ((int)now_open != last_open) {
        last_open = (int)now_open;
        if (fn_gtk_settings_get_default && fn_g_object_set) {
            gpointer s = fn_gtk_settings_get_default();
            if (s) {
                fn_g_object_set(s, "gtk-enable-tooltips", now_open ? 0 : 1, NULL);
            }
        }
        hide_active_tooltips_and_clear_hover(now_open);
    } else if (now_open || (tick % 8 == 0)) {
        hide_active_tooltips_and_clear_hover(now_open);
    }
    ++tick;
    return 1; // G_SOURCE_CONTINUE
}

static void resolve_gtk_symbols(void) {
    fn_g_timeout_add                 = dlsym(RTLD_DEFAULT, "g_timeout_add");
    fn_gtk_settings_get_default      = dlsym(RTLD_DEFAULT, "gtk_settings_get_default");
    fn_g_object_set                  = dlsym(RTLD_DEFAULT, "g_object_set");
    fn_gtk_window_list_toplevels     = dlsym(RTLD_DEFAULT, "gtk_window_list_toplevels");
    fn_g_list_free                   = dlsym(RTLD_DEFAULT, "g_list_free");
    fn_gtk_widget_get_name           = dlsym(RTLD_DEFAULT, "gtk_widget_get_name");
    fn_gtk_window_get_type_hint      = dlsym(RTLD_DEFAULT, "gtk_window_get_type_hint");
    fn_gtk_widget_hide               = dlsym(RTLD_DEFAULT, "gtk_widget_hide");
    fn_gtk_widget_get_visible        = dlsym(RTLD_DEFAULT, "gtk_widget_get_visible");
    fn_gtk_container_get_type        = dlsym(RTLD_DEFAULT, "gtk_container_get_type");
    fn_gtk_event_box_get_type        = dlsym(RTLD_DEFAULT, "gtk_event_box_get_type");
    fn_g_type_check_instance_is_a    = dlsym(RTLD_DEFAULT, "g_type_check_instance_is_a");
    fn_gtk_container_foreach         = dlsym(RTLD_DEFAULT, "gtk_container_foreach");
    fn_gtk_widget_add_events         = dlsym(RTLD_DEFAULT, "gtk_widget_add_events");
    fn_g_object_get_data             = dlsym(RTLD_DEFAULT, "g_object_get_data");
    fn_g_object_set_data             = dlsym(RTLD_DEFAULT, "g_object_set_data");
    fn_g_signal_connect_data         = dlsym(RTLD_DEFAULT, "g_signal_connect_data");
    fn_gtk_widget_get_style_context  = dlsym(RTLD_DEFAULT, "gtk_widget_get_style_context");
    fn_gtk_style_context_add_class   = dlsym(RTLD_DEFAULT, "gtk_style_context_add_class");
    fn_gtk_style_context_remove_class = dlsym(RTLD_DEFAULT, "gtk_style_context_remove_class");
}

int g_application_run(gpointer app, int argc, char** argv) {
    if (!real_g_application_run) {
        real_g_application_run = dlsym(RTLD_NEXT, "g_application_run");
    }
    if (g_is_waybar) {
        resolve_gtk_symbols();
        if (fn_g_timeout_add) {
            fn_g_timeout_add(70, poll_guard, NULL);
        }
    }
    return real_g_application_run(app, argc, argv);
}
