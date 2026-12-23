#define _POSIX_C_SOURCE 200809L
#include <linux/input-event-codes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client-protocol.h>
#include <wayland-client.h>

static uint32_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000ULL);
}

static const struct wl_interface *vptr_mgr_types[] = {
    &wl_seat_interface,
    NULL, /* filled in below */
};

static const struct wl_interface *vptr_mgr_v2_types[] = {
    &wl_seat_interface,
    &wl_output_interface,
    NULL, /* filled in below */
};

static struct wl_interface zwlr_virtual_pointer_v1_interface_def;

static const struct wl_message zwlr_virtual_pointer_manager_v1_requests[] = {
    { "create_virtual_pointer", "?on", vptr_mgr_types },
    { "destroy", "", NULL },
    { "create_virtual_pointer_with_output", "2?o?on", vptr_mgr_v2_types },
};

static const struct wl_interface zwlr_virtual_pointer_manager_v1_interface_def = {
    "zwlr_virtual_pointer_manager_v1", 2,
    3, zwlr_virtual_pointer_manager_v1_requests,
    0, NULL,
};

static const struct wl_message zwlr_virtual_pointer_v1_requests[] = {
    { "motion", "uff", NULL },
    { "motion_absolute", "uuuuu", NULL },
    { "button", "uuu", NULL },
    { "axis", "uuf", NULL },
    { "frame", "", NULL },
    { "axis_source", "u", NULL },
    { "axis_stop", "uu", NULL },
    { "axis_discrete", "uufi", NULL },
    { "destroy", "", NULL },
};

static struct wl_interface zwlr_virtual_pointer_v1_interface_def = {
    "zwlr_virtual_pointer_v1", 2,
    9, zwlr_virtual_pointer_v1_requests,
    0, NULL,
};

struct app_state {
    struct wl_seat *seat;
    struct wl_proxy *mgr;
    uint32_t mgr_version;
};

static void registry_global(void *data, struct wl_registry *reg, uint32_t name,
                            const char *iface, uint32_t version) {
    struct app_state *st = (struct app_state *)data;
    if (strcmp(iface, "wl_seat") == 0 && !st->seat) {
        st->seat = wl_registry_bind(reg, name, &wl_seat_interface, 1);
    } else if (strcmp(iface, "zwlr_virtual_pointer_manager_v1") == 0 && !st->mgr) {
        st->mgr_version = version < 2 ? version : 2;
        st->mgr = (struct wl_proxy *)wl_registry_bind(
            reg, name, &zwlr_virtual_pointer_manager_v1_interface_def, st->mgr_version);
    }
}

static void registry_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener reg_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static void msleep(int ms) {
    struct timespec ts = { .tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

int main(int argc, char **argv) {
    vptr_mgr_types[1] = &zwlr_virtual_pointer_v1_interface_def;
    vptr_mgr_v2_types[2] = &zwlr_virtual_pointer_v1_interface_def;

    if (argc < 4) {
        fprintf(stderr, "Uso: %s <move|click> <x> <y> [btn_or_totalW] [totalW] [totalH]\n", argv[0]);
        return 2;
    }

    const char *mode = argv[1];
    int is_click = (strcmp(mode, "click") == 0);
    int is_move = (strcmp(mode, "move") == 0);
    if (!is_click && !is_move) {
        fprintf(stderr, "Modo invalido: %s (use move ou click)\n", mode);
        return 2;
    }

    int x = atoi(argv[2]);
    int y = atoi(argv[3]);
    uint32_t btn = BTN_LEFT;
    int total_w = 3840;
    int total_h = 1080;

    if (is_move) {
        if (argc >= 6) {
            total_w = atoi(argv[4]);
            total_h = atoi(argv[5]);
        }
    } else {
        if (argc >= 5) {
            if (strcmp(argv[4], "right") == 0) btn = BTN_RIGHT;
            else if (strcmp(argv[4], "middle") == 0) btn = BTN_MIDDLE;
            else if (strcmp(argv[4], "left") != 0) total_w = atoi(argv[4]);
        }
        if (argc >= 7) {
            total_w = atoi(argv[5]);
            total_h = atoi(argv[6]);
        }
    }
    if (total_w <= 0) total_w = 3840;
    if (total_h <= 0) total_h = 1080;
    if (x < 0) x = 0;
    if (y < 0) y = 0;

    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) {
        fprintf(stderr, "Falha ao conectar no display Wayland\n");
        return 1;
    }

    struct app_state st = {0};
    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &reg_listener, &st);
    wl_display_roundtrip(dpy);

    if (!st.mgr) {
        fprintf(stderr, "zwlr_virtual_pointer_manager_v1 nao disponivel no compositor\n");
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        return 1;
    }

    /* opcode 0: create_virtual_pointer(seat, new_id) */
    struct wl_proxy *vptr = wl_proxy_marshal_flags(
        st.mgr, 0, &zwlr_virtual_pointer_v1_interface_def,
        st.mgr_version, 0, st.seat, NULL);
    wl_display_roundtrip(dpy);

    if (!vptr) {
        fprintf(stderr, "Falha ao criar ponteiro virtual\n");
        return 1;
    }

    /* opcode 1: motion_absolute(time, x, y, x_extent, y_extent) */
    wl_proxy_marshal_flags(vptr, 1, NULL, wl_proxy_get_version(vptr), 0,
                           now_ms(), (uint32_t)x, (uint32_t)y,
                           (uint32_t)total_w, (uint32_t)total_h);
    /* opcode 4: frame() */
    wl_proxy_marshal_flags(vptr, 4, NULL, wl_proxy_get_version(vptr), 0);
    wl_display_flush(dpy);

    if (is_click) {
        msleep(35);
        /* opcode 2: button(time, button, state=1 pressed) */
        wl_proxy_marshal_flags(vptr, 2, NULL, wl_proxy_get_version(vptr), 0,
                               now_ms(), btn, 1U);
        wl_proxy_marshal_flags(vptr, 4, NULL, wl_proxy_get_version(vptr), 0);
        wl_display_flush(dpy);

        msleep(40);
        /* opcode 2: button(time, button, state=0 released) */
        wl_proxy_marshal_flags(vptr, 2, NULL, wl_proxy_get_version(vptr), 0,
                               now_ms(), btn, 0U);
        wl_proxy_marshal_flags(vptr, 4, NULL, wl_proxy_get_version(vptr), 0);
        wl_display_flush(dpy);
        msleep(30);
    }

    /* Cleanly destroy virtual pointer (opcode 8) & manager (opcode 1) */
    wl_proxy_marshal_flags(vptr, 8, NULL, wl_proxy_get_version(vptr), WL_MARSHAL_FLAG_DESTROY);
    wl_proxy_marshal_flags(st.mgr, 1, NULL, wl_proxy_get_version(st.mgr), WL_MARSHAL_FLAG_DESTROY);
    if (st.seat) wl_seat_destroy(st.seat);
    wl_registry_destroy(reg);
    wl_display_roundtrip(dpy);
    wl_display_disconnect(dpy);
    return 0;
}
