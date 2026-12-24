#!/usr/bin/env python3
"""
Mac OS X Snow Leopard / macOS High Sierra & Big Sur Notification Center & D-Bus Notification Daemon
- Implements org.freedesktop.Notifications on the session D-Bus
- Adapts visual style to topbar_style:
  * 'classic': High Sierra full-height frosted-glass sidebar
  * 'blur' & 'transparent': macOS Big Sur floating blurred rounded cards
- Applies selected locale (pt_BR / en_US) BEFORE GTK init so Gtk.Calendar is properly localized
- Tiling toggle migrates ALL already-open windows across workspaces via Wayfire simple-tile/set-layout
"""

import ctypes
import datetime
import json
import math
import os
import re
import signal
import socket
import subprocess
import sys
from pathlib import Path

try:
    ctypes.CDLL("libgtk4-layer-shell.so")
except Exception:
    pass

sys.path.insert(0, os.path.expanduser("~/.config/snowleopard"))
from theme_lib import (
    accent_palette,
    apply_process_locale,
    close_other_popovers,
    get_locale_code,
    load_locale,
    load_settings,
    wayfire_call,
)

# Apply process locale BEFORE GTK loads so Gtk.Calendar months & weekdays match settings.json!
_INIT_CFG = load_settings()
_INIT_LANG = apply_process_locale(_INIT_CFG)

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
from gi.repository import Gdk, Gio, GLib, Gtk

try:
    gi.require_version("Gtk4LayerShell", "1.0")
    from gi.repository import Gtk4LayerShell as LayerShell

    HAS_LAYER_SHELL = True
except Exception:
    LayerShell = None
    HAS_LAYER_SHELL = False

CACHE_FILE = Path.home() / ".cache" / "snowleopard-notifications.json"
PID_FILE = Path(f"/run/user/{os.getuid()}") / "snowleopard-notifications.pid"
NC_SOCK_FILE = Path(os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")) / "snowleopard-nc.sock"

NOTIF_IFACE_XML = """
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
"""

CSS = """
window.nc-window, window.banner-window {
    background-color: transparent;
    background-image: none;
    color: #161b22;
    font-family: "Inter", "JetBrainsMono Nerd Font", monospace;
}

/* Classic High Sierra Right-Side Notification Center Sidebar */
box.nc-sidebar {
    background-image: linear-gradient(
        to bottom,
        rgba(246, 246, 248, 0.50) 0%,
        rgba(246, 246, 248, 0.50) 100%
    );
    background-color: transparent;
    backdrop-filter: blur(28px);
    border-left: 1px solid rgba(255, 255, 255, 0.68);
    box-shadow:
        inset 1px 0 0 rgba(255, 255, 255, 0.72),
        -4px 0 14px rgba(0, 0, 0, 0.22);
    padding: 14px 14px 16px 14px;
}

/* Segmented Control (Hoje | Notificações) */
box.seg-wrap {
    background: rgba(180, 190, 204, 0.45);
    border: 1px solid rgba(110, 122, 140, 0.35);
    border-radius: 7px;
    padding: 2px;
    margin-bottom: 10px;
}

button.seg-btn {
    background: transparent;
    border: none;
    border-radius: 5px;
    padding: 4px 14px;
    color: #28303d;
    font-size: 12px;
    font-weight: 600;
    min-height: 22px;
}

button.seg-btn:hover {
    background: rgba(255, 255, 255, 0.35);
}

button.seg-btn.active {
    background-image: linear-gradient(
        to bottom,
        #66b8ff 0%,
        #2b88f0 52%,
        #166fd8 100%
    );
    color: #ffffff;
    text-shadow: 0 -1px 0 rgba(0, 0, 0, 0.28);
    box-shadow:
        0 1px 2px rgba(0, 0, 0, 0.20),
        inset 0 1px 0 rgba(255, 255, 255, 0.45);
}

/* Today Date Header */
box.date-card {
    background: transparent;
    border: none;
    padding: 0;
}

label.today-date {
    color: #161b24;
    font-size: 19px;
    font-weight: 600;
    margin-top: 2px;
    margin-bottom: 10px;
}

/* Widget & Notification Cards */
box.hs-card {
    background: rgba(246, 249, 254, 0.56);
    border: 1px solid rgba(255, 255, 255, 0.65);
    border-radius: 11px;
    box-shadow:
        0 2px 6px rgba(0, 0, 0, 0.10),
        inset 0 1px 0 rgba(255, 255, 255, 0.75);
    margin-bottom: 10px;
}

box.hs-card-header {
    background: rgba(220, 228, 240, 0.62);
    border-top-left-radius: 10px;
    border-top-right-radius: 10px;
    border-bottom: 1px solid rgba(150, 162, 180, 0.28);
    padding: 6px 10px;
}

label.hs-card-header-title {
    color: #364152;
    font-size: 11px;
    font-weight: 700;
    letter-spacing: 0.4px;
}

label.hs-card-time {
    color: #5a6678;
    font-size: 11px;
    font-weight: 500;
}

box.hs-card-body {
    padding: 10px 12px;
}

label.notif-summary {
    color: #141922;
    font-size: 13px;
    font-weight: 700;
}

label.notif-body {
    color: #2e3746;
    font-size: 12px;
    font-weight: 500;
    margin-top: 2px;
}

button.card-close-btn {
    background: transparent;
    border: none;
    border-radius: 99px;
    padding: 0px 5px;
    min-width: 18px;
    min-height: 18px;
    color: #546072;
    font-size: 13px;
    font-weight: 700;
}

button.card-close-btn:hover {
    background: rgba(0, 0, 0, 0.10);
    color: #141922;
}

button.action-pill {
    background-image: linear-gradient(
        to bottom,
        rgba(255, 255, 255, 0.82) 0%,
        rgba(226, 233, 244, 0.78) 100%
    );
    border: 1px solid rgba(120, 134, 154, 0.42);
    border-radius: 7px;
    padding: 4px 10px;
    color: #1c2430;
    font-size: 11.5px;
    font-weight: 600;
}

progressbar trough {
    background: rgba(160, 172, 190, 0.38);
    border-radius: 99px;
    min-height: 6px;
}

progressbar progress {
    border-radius: 99px;
    min-height: 6px;
}

label.metric-label {
    color: #2b3545;
    font-size: 11.5px;
    font-weight: 600;
}

label.metric-val {
    color: #4b586c;
    font-size: 11px;
    font-weight: 600;
}

label.empty-label {
    color: #546072;
    font-size: 13px;
    font-weight: 600;
    margin-top: 48px;
}

calendar {
    background: transparent;
    border: none;
    color: #1a212c;
    font-size: 12px;
}

/* Top-Right Floating Notification Banner */
box.banner-card {
    background-image: linear-gradient(
        to bottom,
        rgba(250, 250, 252, 0.95) 0%,
        rgba(228, 235, 246, 0.93) 100%
    );
    background-color: transparent;
    border-radius: 14px;
    border: 1px solid rgba(255, 255, 255, 0.78);
    box-shadow:
        0 4px 12px rgba(0, 0, 0, 0.20),
        inset 0 1px 0 rgba(255, 255, 255, 0.85);
    margin: 6px 12px 14px 12px;
    padding: 10px 12px;
}
"""

CSS_DARK_OVERRIDES = """
window.nc-window, window.banner-window { color: #edf1f8; }
box.nc-sidebar {
    background-image: linear-gradient(to bottom, rgba(36, 40, 50, 0.80) 0%, rgba(22, 25, 32, 0.78) 100%);
    border-left: 1px solid rgba(255, 255, 255, 0.16);
    box-shadow: inset 1px 0 0 rgba(255, 255, 255, 0.10), -4px 0 18px rgba(0, 0, 0, 0.45);
}
box.seg-wrap { background: rgba(20, 23, 30, 0.56); border-color: rgba(255, 255, 255, 0.14); }
button.seg-btn { color: #cfd6e4; }
button.seg-btn:hover { background: rgba(255, 255, 255, 0.10); }
label.today-date { color: #f2f5fa; }
box.hs-card {
    background: rgba(44, 48, 58, 0.74);
    border: 1px solid rgba(255, 255, 255, 0.14);
    box-shadow: 0 3px 10px rgba(0, 0, 0, 0.28), inset 0 1px 0 rgba(255, 255, 255, 0.08);
}
box.hs-card-header {
    background: rgba(56, 62, 74, 0.62);
    border-bottom: 1px solid rgba(255, 255, 255, 0.10);
}
label.hs-card-header-title { color: #b8c2d4; }
label.hs-card-time { color: #94a0b4; }
label.notif-summary { color: #f2f5fa; }
label.notif-body { color: #cfd6e4; }
button.card-close-btn { color: #a4aec0; }
button.card-close-btn:hover { background: rgba(255, 255, 255, 0.14); color: #ffffff; }
button.action-pill {
    background-image: linear-gradient(to bottom, rgba(72, 78, 92, 0.85), rgba(52, 57, 68, 0.85));
    border-color: rgba(255, 255, 255, 0.18);
    color: #eef2f8;
}
label.metric-label { color: #e2e8f2; }
label.metric-val, label.empty-label { color: #9ea8ba; }
calendar { color: #edf1f8; }
box.banner-card {
    background-image: linear-gradient(to bottom, rgba(44, 48, 58, 0.94) 0%, rgba(26, 29, 36, 0.92) 100%);
    border: 1px solid rgba(255, 255, 255, 0.22);
    box-shadow: 0 5px 14px rgba(0, 0, 0, 0.42), inset 0 1px 0 rgba(255, 255, 255, 0.14);
}
"""

PT_WEEKDAYS = [
    "Segunda-feira",
    "Terça-feira",
    "Quarta-feira",
    "Quinta-feira",
    "Sexta-feira",
    "Sábado",
    "Domingo",
]
PT_MONTHS = [
    "",
    "janeiro",
    "fevereiro",
    "março",
    "abril",
    "maio",
    "junho",
    "julho",
    "agosto",
    "setembro",
    "outubro",
    "novembro",
    "dezembro",
]
EN_WEEKDAYS = [
    "Monday",
    "Tuesday",
    "Wednesday",
    "Thursday",
    "Friday",
    "Saturday",
    "Sunday",
]
EN_MONTHS = [
    "",
    "January",
    "February",
    "March",
    "April",
    "May",
    "June",
    "July",
    "August",
    "September",
    "October",
    "November",
    "December",
]


def format_localized_date(lang_code: str) -> str:
    now = datetime.datetime.now()
    if lang_code.startswith("pt"):
        return f"{PT_WEEKDAYS[now.weekday()]}, {now.day} de {PT_MONTHS[now.month]}"
    return f"{EN_WEEKDAYS[now.weekday()]}, {EN_MONTHS[now.month]} {now.day}"


def read_sys_metrics(free_word: str) -> tuple[float, str, float, str, float, str]:
    try:
        cores = os.cpu_count() or 4
        with open("/proc/loadavg", "r") as f:
            l1 = float(f.read().split()[0])
        cpu_frac = min(1.0, max(0.03, l1 / cores))
        cpu_txt = f"{int(cpu_frac * 100)}%"
    except Exception:
        cpu_frac, cpu_txt = 0.12, "12%"

    try:
        mem = {}
        with open("/proc/meminfo", "r") as f:
            for line in f:
                parts = line.split(":")
                if len(parts) == 2:
                    mem[parts[0].strip()] = int(parts[1].strip().split()[0])
        total_kb = mem.get("MemTotal", 16000000)
        avail_kb = mem.get("MemAvailable", 10000000)
        used_kb = max(0, total_kb - avail_kb)
        ram_frac = min(1.0, used_kb / max(1, total_kb))
        ram_txt = f"{used_kb / 1048576:.1f} / {total_kb / 1048576:.0f} GB"
    except Exception:
        ram_frac, ram_txt = 0.35, "5.4 / 16 GB"

    try:
        st = os.statvfs("/")
        total_b = st.f_blocks * st.f_frsize
        free_b = st.f_bavail * st.f_frsize
        used_b = max(0, total_b - free_b)
        disk_frac = min(1.0, used_b / max(1, total_b))
        disk_txt = f"{free_b / (1024**3):.0f} GB {free_word}"
    except Exception:
        disk_frac, disk_txt = 0.5, f"77 GB {free_word}"

    return cpu_frac, cpu_txt, ram_frac, ram_txt, disk_frac, disk_txt


def migrate_all_windows_tiling(enable: bool) -> None:
    """Migrate ALL currently open unminimized toplevel windows into or out of simple-tile."""
    try:
        wsets = wayfire_call("window-rules/list-wsets") or []
        views = wayfire_call("window-rules/list-views") or []
        if not wsets:
            return
        ws = wsets[0]
        ws_idx = ws.get("index", 1)
        cur_ws = ws.get("workspace") or {"x": 0, "y": 0, "grid_width": 4, "grid_height": 1}
        cur_x = int(cur_ws.get("x", 0))
        grid_w = max(1, int(cur_ws.get("grid_width", 4)))

        if not enable:
            # Clear simple-tile layout across all workspaces (Wayfire automatically restores floating geometry!)
            for wx in range(grid_w):
                wayfire_call(
                    "simple-tile/set-layout",
                    {
                        "wset-index": ws_idx,
                        "workspace": {"x": wx, "y": 0},
                        "layout": {"vertical-split": []},
                    },
                )
            return

        # Group all mapped, unminimized toplevel views by their workspace index
        by_ws: dict[int, list[int]] = {}
        for v in views:
            if not v.get("mapped") or v.get("type") != "toplevel" or v.get("minimized"):
                continue
            vid = v.get("id")
            if vid is None:
                continue
            g = v.get("geometry") or {}
            cx = float(g.get("x", 0.0)) + float(g.get("width", 100.0)) / 2.0
            rel_x = int(math.floor(cx / 1920.0))
            wx = max(0, min(grid_w - 1, cur_x + rel_x))
            by_ws.setdefault(wx, []).append(int(vid))

        for wx, vids in by_ws.items():
            if not vids:
                continue
            if len(vids) == 1:
                layout = {"vertical-split": [{"view-id": vids[0], "weight": 1.0}]}
            elif len(vids) == 2:
                layout = {
                    "vertical-split": [
                        {"view-id": vids[0], "weight": 1.0},
                        {"view-id": vids[1], "weight": 1.0},
                    ]
                }
            else:
                layout = {
                    "vertical-split": [
                        {"view-id": vids[0], "weight": 1.2},
                        {
                            "weight": 1.0,
                            "horizontal-split": [{"view-id": vid, "weight": 1.0} for vid in vids[1:]],
                        },
                    ]
                }
            wayfire_call(
                "simple-tile/set-layout",
                {
                    "wset-index": ws_idx,
                    "workspace": {"x": wx, "y": 0},
                    "layout": layout,
                },
            )
    except Exception:
        pass


class HighSierraBanner(Gtk.Window):
    def __init__(self, app: Gtk.Application):
        super().__init__(application=app, title="High Sierra Notification Banner")
        self.add_css_class("banner-window")
        self.set_decorated(False)
        self.set_resizable(False)
        self.set_default_size(368, -1)
        self._hide_timer_id = 0

        if HAS_LAYER_SHELL and LayerShell is not None:
            LayerShell.init_for_window(self)
            LayerShell.set_namespace(self, "snowleopard-banner")
            LayerShell.set_layer(self, LayerShell.Layer.OVERLAY)
            LayerShell.set_anchor(self, LayerShell.Edge.TOP, True)
            LayerShell.set_anchor(self, LayerShell.Edge.RIGHT, True)
            LayerShell.set_margin(self, LayerShell.Edge.TOP, 32)
            LayerShell.set_margin(self, LayerShell.Edge.RIGHT, -360)
            LayerShell.set_exclusive_zone(self, -1)
            LayerShell.set_keyboard_mode(self, LayerShell.KeyboardMode.NONE)

        self._anim_id = 0
        self._cur_margin = -360.0
        self._anim_from = -360.0
        self._anim_to = 0.0
        self._anim_start_us = 0
        self._anim_dur_us = 210_000
        self._closing = False

        self.card = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)
        self.card.add_css_class("banner-card")
        self.card.set_size_request(344, -1)
        self.set_child(self.card)

        self.icon_img = Gtk.Image.new_from_icon_name("preferences-system-notifications")
        self.icon_img.set_pixel_size(36)
        self.icon_img.set_valign(Gtk.Align.START)
        self.card.append(self.icon_img)

        text_col = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        text_col.set_hexpand(True)
        self.card.append(text_col)

        top_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        text_col.append(top_row)

        self.app_lbl = Gtk.Label(label="SISTEMA")
        self.app_lbl.add_css_class("hs-card-header-title")
        self.app_lbl.set_halign(Gtk.Align.START)
        self.app_lbl.set_hexpand(True)
        top_row.append(self.app_lbl)

        self.time_lbl = Gtk.Label(label="agora")
        self.time_lbl.add_css_class("hs-card-time")
        top_row.append(self.time_lbl)

        close_btn = Gtk.Button(label="×")
        close_btn.add_css_class("card-close-btn")
        close_btn.connect("clicked", lambda *_: self.animate_hide())
        top_row.append(close_btn)

        self.sum_lbl = Gtk.Label(label="")
        self.sum_lbl.add_css_class("notif-summary")
        self.sum_lbl.set_halign(Gtk.Align.START)
        self.sum_lbl.set_wrap(True)
        self.sum_lbl.set_max_width_chars(36)
        text_col.append(self.sum_lbl)

        self.body_lbl = Gtk.Label(label="")
        self.body_lbl.add_css_class("notif-body")
        self.body_lbl.set_halign(Gtk.Align.START)
        self.body_lbl.set_wrap(True)
        self.body_lbl.set_max_width_chars(38)
        text_col.append(self.body_lbl)

    def _start_slide(self, target_margin: float, duration_ms: int, closing: bool) -> None:
        if self._anim_id:
            GLib.source_remove(self._anim_id)
            self._anim_id = 0
        self._anim_from = self._cur_margin
        self._anim_to = target_margin
        self._anim_start_us = GLib.get_monotonic_time()
        self._anim_dur_us = max(1, duration_ms * 1000)
        self._closing = closing
        self._anim_id = GLib.timeout_add(6, self._step_slide)

    def _step_slide(self) -> bool:
        now_us = GLib.get_monotonic_time()
        t = min(1.0, max(0.0, (now_us - self._anim_start_us) / self._anim_dur_us))
        ease = 1.0 - (1.0 - t) ** 3
        self._cur_margin = self._anim_from + (self._anim_to - self._anim_from) * ease
        if HAS_LAYER_SHELL and LayerShell is not None:
            LayerShell.set_margin(self, LayerShell.Edge.RIGHT, int(round(self._cur_margin)))
        surf = self.get_surface()
        if surf is not None:
            surf.queue_render()
        self.card.queue_draw()

        if t >= 1.0:
            self._anim_id = 0
            if self._closing:
                self.set_visible(False)
            return False
        return True

    def show_banner(self, item: dict) -> None:
        if self._hide_timer_id:
            GLib.source_remove(self._hide_timer_id)
            self._hide_timer_id = 0

        icon_name = item.get("icon") or "preferences-system-notifications"
        if os.path.isfile(icon_name):
            self.icon_img.set_from_file(icon_name)
        else:
            self.icon_img.set_from_icon_name(icon_name)

        self.app_lbl.set_text((item.get("app_name") or "Notificação").upper())
        self.sum_lbl.set_text(item.get("summary") or "")
        body = item.get("body") or ""
        self.body_lbl.set_text(body)
        self.body_lbl.set_visible(bool(body))

        if not self.get_visible():
            self._cur_margin = -360.0
            if HAS_LAYER_SHELL and LayerShell is not None:
                LayerShell.set_margin(self, LayerShell.Edge.RIGHT, -360)
            self.set_visible(True)
        self.present()
        self._start_slide(0.0, 210, closing=False)
        self._hide_timer_id = GLib.timeout_add(4500, self._auto_hide)

    def animate_hide(self) -> None:
        if self._hide_timer_id:
            GLib.source_remove(self._hide_timer_id)
            self._hide_timer_id = 0
        self._start_slide(-360.0, 190, closing=True)

    def _auto_hide(self) -> bool:
        self._hide_timer_id = 0
        self.animate_hide()
        return False


class HighSierraNotificationCenter(Gtk.ApplicationWindow):
    SIDEBAR_W = 356
    HIDDEN_MARGIN = -344

    def __init__(self, app: "NotificationCenterApp"):
        super().__init__(application=app, title="Central de Notificações")
        self.nc_app = app
        self.add_css_class("nc-window")
        self.set_decorated(False)
        self.set_resizable(False)
        self.set_default_size(self.SIDEBAR_W, 1050)

        self._anim_id = 0
        self._cur_margin = float(self.HIDDEN_MARGIN)
        self._anim_from = float(self.HIDDEN_MARGIN)
        self._anim_to = 0.0
        self._anim_start_us = 0
        self._anim_dur_us = 210_000
        self._is_open = False

        if HAS_LAYER_SHELL and LayerShell is not None:
            LayerShell.init_for_window(self)
            LayerShell.set_namespace(self, "snowleopard-notification-center")
            LayerShell.set_layer(self, LayerShell.Layer.OVERLAY)
            LayerShell.set_anchor(self, LayerShell.Edge.TOP, True)
            LayerShell.set_anchor(self, LayerShell.Edge.RIGHT, True)
            LayerShell.set_anchor(self, LayerShell.Edge.BOTTOM, True)
            LayerShell.set_margin(self, LayerShell.Edge.TOP, 31)
            LayerShell.set_margin(self, LayerShell.Edge.RIGHT, self.HIDDEN_MARGIN)
            LayerShell.set_margin(self, LayerShell.Edge.BOTTOM, 0)
            LayerShell.set_exclusive_zone(self, -1)
            LayerShell.set_keyboard_mode(self, LayerShell.KeyboardMode.ON_DEMAND)

        key_ctrl = Gtk.EventControllerKey()
        key_ctrl.connect("key-pressed", self._on_key)
        self.add_controller(key_ctrl)

        self.sidebar = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        self.sidebar.add_css_class("nc-sidebar")
        self.sidebar.set_size_request(356, -1)
        self.set_child(self.sidebar)

        top_bar = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        self.sidebar.append(top_bar)

        seg_wrap = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=2)
        seg_wrap.add_css_class("seg-wrap")
        seg_wrap.set_homogeneous(True)
        seg_wrap.set_hexpand(True)
        top_bar.append(seg_wrap)

        self.btn_today = Gtk.Button(label=self._t("nc.today", "Hoje"))
        self.btn_today.add_css_class("seg-btn")
        self.btn_today.add_css_class("active")
        self.btn_today.set_hexpand(True)
        self.btn_today.connect("clicked", lambda *_: self.switch_tab("today"))
        seg_wrap.append(self.btn_today)

        self.btn_notifs = Gtk.Button(label=self._t("nc.notifs", "Notificações"))
        self.btn_notifs.add_css_class("seg-btn")
        self.btn_notifs.set_hexpand(True)
        self.btn_notifs.connect("clicked", lambda *_: self.switch_tab("notifs"))
        seg_wrap.append(self.btn_notifs)

        self.stack = Gtk.Stack()
        self.stack.set_transition_type(Gtk.StackTransitionType.SLIDE_LEFT_RIGHT)
        self.stack.set_transition_duration(180)
        self.stack.set_vexpand(True)
        self.sidebar.append(self.stack)

        self._build_today_tab()
        self._build_notifs_tab()
        self.rebuild_notifications_list()
        self.sync_topbar_mode()

        self._dismiss_win = Gtk.Window(application=app)
        self._dismiss_win.add_css_class("nc-dismiss-window")
        self._dismiss_win.set_decorated(False)
        if HAS_LAYER_SHELL and LayerShell is not None:
            LayerShell.init_for_window(self._dismiss_win)
            LayerShell.set_namespace(self._dismiss_win, "snowleopard-nc-dismiss")
            LayerShell.set_layer(self._dismiss_win, LayerShell.Layer.OVERLAY)
            LayerShell.set_anchor(self._dismiss_win, LayerShell.Edge.TOP, True)
            LayerShell.set_anchor(self._dismiss_win, LayerShell.Edge.BOTTOM, True)
            LayerShell.set_anchor(self._dismiss_win, LayerShell.Edge.LEFT, True)
            LayerShell.set_anchor(self._dismiss_win, LayerShell.Edge.RIGHT, True)
            LayerShell.set_margin(self._dismiss_win, LayerShell.Edge.TOP, 31)
            LayerShell.set_margin(self._dismiss_win, LayerShell.Edge.RIGHT, self.SIDEBAR_W)
            LayerShell.set_exclusive_zone(self._dismiss_win, -1)
            LayerShell.set_keyboard_mode(self._dismiss_win, LayerShell.KeyboardMode.NONE)
        bg_box = Gtk.Box()
        bg_box.add_css_class("nc-dismiss-bg")
        bg_box.set_hexpand(True)
        bg_box.set_vexpand(True)
        self._dismiss_win.set_child(bg_box)
        out_click = Gtk.GestureClick.new()
        out_click.set_button(0)
        out_click.connect("pressed", lambda *_: self.animate_close())
        self._dismiss_win.add_controller(out_click)
        self._dismiss_win.set_visible(False)

        self.connect("notify::is-active", lambda w, _p: self.animate_close() if (self._is_open and not w.is_active()) else None)

    def _t(self, key: str, default: str = "") -> str:
        return self.nc_app.loc.get(key, default or key)

    def sync_topbar_mode(self) -> None:
        return

    def refresh_locale_labels(self, recreate_calendar: bool = False) -> None:
        self.btn_today.set_label(self._t("nc.today", "Hoje"))
        self.btn_notifs.set_label(self._t("nc.notifs", "Notificações"))
        self.qc_title_lbl.set_text(self._t("nc.quick", "Controles Rápidos").upper())
        self.dnd_lbl.set_text(self._t("nc.dnd", "Não Perturbe"))
        self.dnd_btn.set_label(self._t("nc.on", "Ativado") if self.nc_app.dnd else self._t("nc.off", "Desativado"))
        self.tile_lbl.set_text(self._t("nc.tiling", "Modo Tiling"))
        self.tile_btn.set_label(self._t("nc.on", "Ativado") if self._is_tiling_enabled() else self._t("nc.off", "Desativado"))
        self.btn_shot.set_label(self._t("nc.screenshot", "Capturar Tela"))
        self.sys_title_lbl.set_text(self._t("nc.monitor", "Monitor do Sistema").upper())
        self.cpu_name_lbl.set_text(self._t("nc.cpu", "Processador (CPU)"))
        self.ram_name_lbl.set_text(self._t("nc.ram", "Memória RAM"))
        self.disk_name_lbl.set_text(self._t("nc.disk", "Disco (Arch Linux)"))
        self.cal_title_lbl.set_text(self._t("nc.calendar", "Calendário").upper())
        if hasattr(self, "cal_today_btn"):
            self.cal_today_btn.set_label(self._t("cal.today", "Hoje"))
        self.clear_btn.set_label(self._t("nc.clear", "Limpar Tudo"))
        if recreate_calendar and hasattr(self, "cal_body"):
            self.cal_body.remove(self.calendar)
            self.calendar = Gtk.Calendar()
            self.cal_body.append(self.calendar)
        self.reset_calendar_today()
        self.refresh_today_widgets()
        self.rebuild_notifications_list()

    def _on_key(self, _ctrl, keyval, _keycode, _state):
        if keyval == Gdk.KEY_Escape:
            self.animate_close()
            return True
        return False

    def _start_slide(self, target_margin: float, duration_ms: int, opening: bool) -> None:
        if self._anim_id:
            GLib.source_remove(self._anim_id)
            self._anim_id = 0
        self._is_open = opening
        self._anim_from = self._cur_margin
        self._anim_to = target_margin
        self._anim_start_us = GLib.get_monotonic_time()
        self._anim_dur_us = max(1, duration_ms * 1000)
        self._anim_id = GLib.timeout_add(6, self._step_slide)

    def _step_slide(self) -> bool:
        now_us = GLib.get_monotonic_time()
        t = min(1.0, max(0.0, (now_us - self._anim_start_us) / self._anim_dur_us))
        ease = 1.0 - (1.0 - t) ** 3
        self._cur_margin = self._anim_from + (self._anim_to - self._anim_from) * ease
        if HAS_LAYER_SHELL and LayerShell is not None:
            LayerShell.set_margin(self, LayerShell.Edge.RIGHT, int(round(self._cur_margin)))
        surf = self.get_surface()
        if surf is not None:
            surf.queue_render()
        self.sidebar.queue_draw()

        if t >= 1.0:
            self._anim_id = 0
            if not self._is_open:
                self.set_visible(False)
            return False
        return True

    def reset_calendar_today(self) -> None:
        if hasattr(self, "calendar") and self.calendar is not None:
            now = GLib.DateTime.new_now_local()
            if now is not None:
                self.calendar.select_day(now)

    def animate_open(self) -> None:
        close_other_popovers("notifications")
        try:
            open(f"/run/user/{os.getuid()}/snowleopard-overlay-open", "w").write("nc\n")
        except OSError:
            pass
        self.reset_calendar_today()
        self.refresh_today_widgets()
        self.rebuild_notifications_list()
        if not self.get_visible():
            self._cur_margin = float(self.HIDDEN_MARGIN)
            if HAS_LAYER_SHELL and LayerShell is not None:
                LayerShell.set_margin(self, LayerShell.Edge.RIGHT, self.HIDDEN_MARGIN)
            self.set_visible(True)
        if getattr(self, "_dismiss_win", None) is not None:
            self._dismiss_win.set_visible(True)
        self.present()
        self._start_slide(0.0, 220, opening=True)

    def animate_close(self) -> None:
        try:
            os.remove(f"/run/user/{os.getuid()}/snowleopard-overlay-open")
        except OSError:
            pass
        if getattr(self, "_dismiss_win", None) is not None:
            self._dismiss_win.set_visible(False)
        if not self.get_visible():
            self._is_open = False
            return
        self._start_slide(float(self.HIDDEN_MARGIN), 200, opening=False)

    def switch_tab(self, tab_name: str) -> None:
        if tab_name == "today":
            self.btn_today.add_css_class("active")
            self.btn_notifs.remove_css_class("active")
            self.stack.set_visible_child_name("today")
            self.reset_calendar_today()
            self.refresh_today_widgets()
        else:
            self.btn_notifs.add_css_class("active")
            self.btn_today.remove_css_class("active")
            self.stack.set_visible_child_name("notifs")
            self.rebuild_notifications_list()

    def _make_widget_card(self, title: str, icon_name: str) -> tuple[Gtk.Box, Gtk.Box, Gtk.Label]:
        card = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)
        card.add_css_class("hs-card")

        hdr = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        hdr.add_css_class("hs-card-header")
        img = Gtk.Image.new_from_icon_name(icon_name)
        img.set_pixel_size(14)
        hdr.append(img)

        lbl = Gtk.Label(label=title.upper())
        lbl.add_css_class("hs-card-header-title")
        lbl.set_halign(Gtk.Align.START)
        lbl.set_hexpand(True)
        hdr.append(lbl)
        card.append(hdr)

        body = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        body.add_css_class("hs-card-body")
        card.append(body)
        return card, body, lbl

    def _build_today_tab(self) -> None:
        scroll = Gtk.ScrolledWindow()
        scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        scroll.set_vexpand(True)

        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        scroll.set_child(box)

        date_card = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        date_card.add_css_class("date-card")
        self.date_lbl = Gtk.Label(label=format_localized_date(self.nc_app.lang_code))
        self.date_lbl.add_css_class("today-date")
        self.date_lbl.set_halign(Gtk.Align.START)
        date_card.append(self.date_lbl)
        box.append(date_card)

        # 1. Quick Controls & Do Not Disturb + Tiling Mode Card
        qc_card, qc_body, self.qc_title_lbl = self._make_widget_card(
            self._t("nc.quick", "Controles Rápidos"), "preferences-system-symbolic"
        )
        dnd_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        self.dnd_lbl = Gtk.Label(label=self._t("nc.dnd", "Não Perturbe"))
        self.dnd_lbl.add_css_class("notif-summary")
        self.dnd_lbl.set_halign(Gtk.Align.START)
        self.dnd_lbl.set_hexpand(True)
        dnd_row.append(self.dnd_lbl)

        self.dnd_btn = Gtk.Button(label=self._t("nc.off", "Desativado"))
        self.dnd_btn.add_css_class("action-pill")
        self.dnd_btn.add_css_class("dnd-btn")
        self.dnd_btn.connect("clicked", self._toggle_dnd)
        dnd_row.append(self.dnd_btn)
        qc_body.append(dnd_row)

        tile_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        self.tile_lbl = Gtk.Label(label=self._t("nc.tiling", "Modo Tiling"))
        self.tile_lbl.add_css_class("notif-summary")
        self.tile_lbl.set_halign(Gtk.Align.START)
        self.tile_lbl.set_hexpand(True)
        tile_row.append(self.tile_lbl)

        tiling_on = self._is_tiling_enabled()
        self.tile_btn = Gtk.Button(label=self._t("nc.on", "Ativado") if tiling_on else self._t("nc.off", "Desativado"))
        self.tile_btn.add_css_class("action-pill")
        self.tile_btn.add_css_class("dnd-btn")
        if tiling_on:
            self.tile_btn.add_css_class("active")
        self.tile_btn.connect("clicked", self._toggle_tiling)
        tile_row.append(self.tile_btn)
        qc_body.append(tile_row)

        action_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        self.btn_shot = Gtk.Button(label=self._t("nc.screenshot", "Capturar Tela"))
        self.btn_shot.add_css_class("action-pill")
        self.btn_shot.set_hexpand(True)
        self.btn_shot.connect(
            "clicked",
            lambda *_: (
                self.animate_close(),
                subprocess.Popen([os.path.expanduser("~/.local/bin/snowleopard-screenshot")]),
            ),
        )
        action_row.append(self.btn_shot)

        btn_spot = Gtk.Button(label="Spotlight")
        btn_spot.add_css_class("action-pill")
        btn_spot.set_hexpand(True)
        btn_spot.connect(
            "clicked",
            lambda *_: (
                self.animate_close(),
                subprocess.Popen([os.path.expanduser("~/.local/bin/snowleopard-spotlight")]),
            ),
        )
        action_row.append(btn_spot)
        qc_body.append(action_row)
        box.append(qc_card)

        # 2. System Monitor Card (CPU, RAM, Disk)
        sys_card, sys_body, self.sys_title_lbl = self._make_widget_card(
            self._t("nc.monitor", "Monitor do Sistema"), "utilities-system-monitor-symbolic"
        )

        cpu_top = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL)
        self.cpu_name_lbl = Gtk.Label(label=self._t("nc.cpu", "Processador (CPU)"))
        self.cpu_name_lbl.add_css_class("metric-label")
        self.cpu_name_lbl.set_halign(Gtk.Align.START)
        self.cpu_name_lbl.set_hexpand(True)
        self.cpu_val_lbl = Gtk.Label(label="12%")
        self.cpu_val_lbl.add_css_class("metric-val")
        cpu_top.append(self.cpu_name_lbl)
        cpu_top.append(self.cpu_val_lbl)
        sys_body.append(cpu_top)
        self.cpu_bar = Gtk.ProgressBar()
        sys_body.append(self.cpu_bar)

        ram_top = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL)
        self.ram_name_lbl = Gtk.Label(label=self._t("nc.ram", "Memória RAM"))
        self.ram_name_lbl.add_css_class("metric-label")
        self.ram_name_lbl.set_halign(Gtk.Align.START)
        self.ram_name_lbl.set_hexpand(True)
        self.ram_val_lbl = Gtk.Label(label="5.2 / 16 GB")
        self.ram_val_lbl.add_css_class("metric-val")
        ram_top.append(self.ram_name_lbl)
        ram_top.append(self.ram_val_lbl)
        sys_body.append(ram_top)
        self.ram_bar = Gtk.ProgressBar()
        sys_body.append(self.ram_bar)

        disk_top = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL)
        self.disk_name_lbl = Gtk.Label(label=self._t("nc.disk", "Disco (Arch Linux)"))
        self.disk_name_lbl.add_css_class("metric-label")
        self.disk_name_lbl.set_halign(Gtk.Align.START)
        self.disk_name_lbl.set_hexpand(True)
        self.disk_val_lbl = Gtk.Label(label="77 GB")
        self.disk_val_lbl.add_css_class("metric-val")
        disk_top.append(self.disk_name_lbl)
        disk_top.append(self.disk_val_lbl)
        sys_body.append(disk_top)
        self.disk_bar = Gtk.ProgressBar()
        sys_body.append(self.disk_bar)

        box.append(sys_card)

        # 3. Calendar Widget Card
        cal_card, self.cal_body, self.cal_title_lbl = self._make_widget_card(
            self._t("nc.calendar", "Calendário"), "x-office-calendar-symbolic"
        )
        cal_hdr = cal_card.get_first_child()
        if cal_hdr is not None:
            self.cal_today_btn = Gtk.Button(label=self._t("cal.today", "Hoje"))
            self.cal_today_btn.add_css_class("action-pill")
            self.cal_today_btn.connect("clicked", lambda *_: self.reset_calendar_today())
            cal_hdr.append(self.cal_today_btn)
        self.calendar = Gtk.Calendar()
        self.cal_body.append(self.calendar)
        box.append(cal_card)

        self.stack.add_named(scroll, "today")
        self.refresh_today_widgets()

    def _build_notifs_tab(self) -> None:
        outer = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        outer.set_vexpand(True)

        hdr_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        hdr_row.add_css_class("notif-bar-card")
        self.notif_count_lbl = Gtk.Label(label=self._t("nc.notifs", "Notificações").upper())
        self.notif_count_lbl.add_css_class("hs-card-header-title")
        self.notif_count_lbl.set_halign(Gtk.Align.START)
        self.notif_count_lbl.set_hexpand(True)
        hdr_row.append(self.notif_count_lbl)

        self.clear_btn = Gtk.Button(label=self._t("nc.clear", "Limpar Tudo"))
        self.clear_btn.add_css_class("action-pill")
        self.clear_btn.connect("clicked", lambda *_: self.nc_app.clear_all_notifications())
        hdr_row.append(self.clear_btn)
        outer.append(hdr_row)

        scroll = Gtk.ScrolledWindow()
        scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        scroll.set_vexpand(True)
        outer.append(scroll)

        self.notif_list_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        scroll.set_child(self.notif_list_box)

        self.stack.add_named(outer, "notifs")

    def _is_tiling_enabled(self) -> bool:
        try:
            ini = Path.home() / ".config" / "wayfire.ini"
            txt = ini.read_text(encoding="utf-8")
            for line in txt.splitlines():
                if line.strip().startswith("tile_by_default"):
                    return line.split("=", 1)[1].strip() == "all"
        except Exception:
            pass
        return False

    def _toggle_tiling(self, *_args) -> None:
        ini = Path.home() / ".config" / "wayfire.ini"
        enabled = self._is_tiling_enabled()
        new_val = "none" if enabled else "all"
        try:
            txt = ini.read_text(encoding="utf-8")
            txt2 = re.sub(r"^tile_by_default\s*=.*$", f"tile_by_default = {new_val}", txt, flags=re.MULTILINE)
            ini.write_text(txt2, encoding="utf-8")
        except Exception:
            pass
        now_on = not enabled
        if now_on:
            self.tile_btn.set_label(self._t("nc.on", "Ativado"))
            self.tile_btn.add_css_class("active")
        else:
            self.tile_btn.set_label(self._t("nc.off", "Desativado"))
            self.tile_btn.remove_css_class("active")
        # Immediately migrate ALL already-open windows across workspaces!
        migrate_all_windows_tiling(now_on)

    def _toggle_dnd(self, *_args) -> None:
        self.nc_app.dnd = not self.nc_app.dnd
        if self.nc_app.dnd:
            self.dnd_btn.set_label(self._t("nc.on", "Ativado"))
            self.dnd_btn.add_css_class("active")
        else:
            self.dnd_btn.set_label(self._t("nc.off", "Desativado"))
            self.dnd_btn.remove_css_class("active")

    def refresh_today_widgets(self) -> None:
        self.date_lbl.set_text(format_localized_date(self.nc_app.lang_code))
        free_word = self._t("nc.free", "livres")
        c_f, c_t, r_f, r_t, d_f, d_t = read_sys_metrics(free_word)
        self.cpu_bar.set_fraction(c_f)
        self.cpu_val_lbl.set_text(c_t)
        self.ram_bar.set_fraction(r_f)
        self.ram_val_lbl.set_text(r_t)
        self.disk_bar.set_fraction(d_f)
        self.disk_val_lbl.set_text(d_t)

    def rebuild_notifications_list(self) -> None:
        child = self.notif_list_box.get_first_child()
        while child is not None:
            nxt = child.get_next_sibling()
            self.notif_list_box.remove(child)
            child = nxt

        items = self.nc_app.notifications
        self.notif_count_lbl.set_text(f"{self._t('nc.notifs', 'Notificações').upper()} ({len(items)})")

        if not items:
            empty = Gtk.Label(label=self._t("nc.empty", "Nenhuma notificação nova"))
            empty.add_css_class("empty-label")
            empty.set_halign(Gtk.Align.CENTER)
            self.notif_list_box.append(empty)
            return

        for item in reversed(items):
            card = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)
            card.add_css_class("hs-card")

            hdr = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
            hdr.add_css_class("hs-card-header")

            icon_name = item.get("icon") or "preferences-system-notifications"
            if os.path.isfile(icon_name):
                img = Gtk.Image.new_from_file(icon_name)
            else:
                img = Gtk.Image.new_from_icon_name(icon_name)
            img.set_pixel_size(14)
            hdr.append(img)

            app_lbl = Gtk.Label(label=(item.get("app_name") or "SISTEMA").upper())
            app_lbl.add_css_class("hs-card-header-title")
            app_lbl.set_halign(Gtk.Align.START)
            app_lbl.set_hexpand(True)
            hdr.append(app_lbl)

            t_lbl = Gtk.Label(label=item.get("time_str") or "agora")
            t_lbl.add_css_class("hs-card-time")
            hdr.append(t_lbl)

            nid = item.get("id", 0)
            c_btn = Gtk.Button(label="×")
            c_btn.add_css_class("card-close-btn")
            c_btn.connect("clicked", lambda _b, i=nid: self.nc_app.remove_notification(i))
            hdr.append(c_btn)
            card.append(hdr)

            body_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
            body_box.add_css_class("hs-card-body")

            s_lbl = Gtk.Label(label=item.get("summary") or "")
            s_lbl.add_css_class("notif-summary")
            s_lbl.set_halign(Gtk.Align.START)
            s_lbl.set_wrap(True)
            s_lbl.set_max_width_chars(38)
            body_box.append(s_lbl)

            b_txt = item.get("body") or ""
            if b_txt:
                b_lbl = Gtk.Label(label=b_txt)
                b_lbl.add_css_class("notif-body")
                b_lbl.set_halign(Gtk.Align.START)
                b_lbl.set_wrap(True)
                b_lbl.set_max_width_chars(40)
                body_box.append(b_lbl)

            card.append(body_box)
            self.notif_list_box.append(card)


class NotificationCenterApp(Gtk.Application):
    def __init__(self):
        super().__init__(
            application_id="org.snowleopard.NotificationCenter",
            flags=Gio.ApplicationFlags.FLAGS_NONE,
        )
        self.cfg = _INIT_CFG
        self.lang_code = _INIT_LANG
        self.loc = load_locale(self.lang_code)
        self.notifications: list[dict] = []
        self.next_id = 1
        self.dnd = False
        self.nc_win: HighSierraNotificationCenter | None = None
        self.banner_win: HighSierraBanner | None = None
        self._dbus_reg_id = 0
        self._css_provider: Gtk.CssProvider | None = None
        self._load_cache()

    def _load_cache(self) -> None:
        try:
            if CACHE_FILE.exists():
                self.notifications = json.loads(CACHE_FILE.read_text(encoding="utf-8"))
                if self.notifications:
                    self.next_id = max(n.get("id", 0) for n in self.notifications) + 1
        except Exception:
            self.notifications = []

        if not self.notifications:
            self.notifications = [
                {
                    "id": 1,
                    "app_name": "Mac OS X Snow Leopard",
                    "icon": "preferences-desktop-theme",
                    "summary": "Central de Notificações pronta",
                    "body": "Clique no ícone no canto superior direito ou pressione Super+N.",
                    "time_str": datetime.datetime.now().strftime("%H:%M"),
                }
            ]
            self.next_id = 2

    def _save_cache(self) -> None:
        try:
            CACHE_FILE.parent.mkdir(parents=True, exist_ok=True)
            CACHE_FILE.write_text(
                json.dumps(self.notifications[-40:], ensure_ascii=False, indent=2),
                encoding="utf-8",
            )
        except Exception:
            pass

    def apply_theme(self) -> None:
        self.cfg = load_settings()
        new_lang = apply_process_locale(self.cfg)
        lang_changed = new_lang != self.lang_code
        self.lang_code = new_lang
        self.loc = load_locale(self.lang_code)

        dark = bool(self.cfg.get("dark_mode", False))
        pal = accent_palette(self.cfg.get("accent_color", "#2080eb"))
        display = Gdk.Display.get_default()
        if self._css_provider is None:
            self._css_provider = Gtk.CssProvider()
            Gtk.StyleContext.add_provider_for_display(
                display,
                self._css_provider,
                Gtk.STYLE_PROVIDER_PRIORITY_USER,
            )
        accent_css = f"""
        window.nc-dismiss-window, box.nc-dismiss-bg {{ background: rgba(0, 0, 0, 0.004); }}
        button.seg-btn.active, button.action-pill:hover, button.dnd-btn.active {{
            background-image: linear-gradient(to bottom, {pal['light']} 0%, {pal['mid']} 48%, {pal['base']} 52%, {pal['dark']} 100%);
            border-color: {pal['rgba_45']};
            color: #ffffff;
        }}
        progressbar progress {{
            background-image: linear-gradient(to right, {pal['base']} 0%, {pal['light']} 100%);
        }}
        calendar:selected, calendar grid label.day-number:selected {{
            background: linear-gradient(to bottom, {pal['light']} 0%, {pal['base']} 100%);
            color: #ffffff;
            border-radius: 6px;
        }}
        """
        css_text = CSS + ("\n" + CSS_DARK_OVERRIDES if dark else "") + "\n" + accent_css
        self._css_provider.load_from_data(css_text.encode("utf-8"))

        if self.nc_win is not None:
            self.nc_win.sync_topbar_mode()
            self.nc_win.refresh_locale_labels(recreate_calendar=lang_changed)

    def do_startup(self) -> None:
        Gtk.Application.do_startup(self)
        self.apply_theme()
        self._register_dbus_notifications()

    def do_activate(self) -> None:
        if self.nc_win is None:
            self.nc_win = HighSierraNotificationCenter(self)
            self.banner_win = HighSierraBanner(self)
            self.nc_win.set_visible(False)
            self.banner_win.set_visible(False)

    def toggle_sidebar(self) -> None:
        if self.nc_win is None:
            self.do_activate()
        if self.nc_win.get_visible() and self.nc_win._is_open:
            self.nc_win.animate_close()
        else:
            self.nc_win.animate_open()

    def remove_notification(self, nid: int) -> None:
        self.notifications = [n for n in self.notifications if n.get("id") != nid]
        self._save_cache()
        if self.nc_win is not None:
            self.nc_win.rebuild_notifications_list()

    def clear_all_notifications(self) -> None:
        self.notifications.clear()
        self._save_cache()
        if self.nc_win is not None:
            self.nc_win.rebuild_notifications_list()

    def _register_dbus_notifications(self) -> None:
        node_info = Gio.DBusNodeInfo.new_for_xml(NOTIF_IFACE_XML)
        iface_info = node_info.lookup_interface("org.freedesktop.Notifications")

        def on_bus_acquired(conn: Gio.DBusConnection, _name: str) -> None:
            self._dbus_reg_id = conn.register_object(
                "/org/freedesktop/Notifications",
                iface_info,
                self._on_dbus_method_call,
                None,
                None,
            )

        Gio.bus_own_name(
            Gio.BusType.SESSION,
            "org.freedesktop.Notifications",
            Gio.BusNameOwnerFlags.REPLACE | Gio.BusNameOwnerFlags.ALLOW_REPLACEMENT,
            on_bus_acquired,
            None,
            None,
        )

    def _on_dbus_method_call(
        self,
        _conn: Gio.DBusConnection,
        _sender: str,
        _path: str,
        _iface: str,
        method: str,
        params: GLib.Variant,
        invocation: Gio.DBusMethodInvocation,
    ) -> None:
        if method == "GetCapabilities":
            invocation.return_value(GLib.Variant("(as)", (["body", "body-markup", "icon-static", "persistence"],)))
        elif method == "GetServerInformation":
            invocation.return_value(
                GLib.Variant("(ssss)", ("SnowLeopardNotificationCenter", "Apple/Arch", "10.13", "1.2"))
            )
        elif method == "CloseNotification":
            nid = params.unpack()[0]
            self.remove_notification(nid)
            invocation.return_value(None)
        elif method == "Notify":
            app_name, replaces_id, app_icon, summary, body, _actions, _hints, _timeout = params.unpack()
            nid = replaces_id if replaces_id > 0 else self.next_id
            if replaces_id == 0:
                self.next_id += 1

            item = {
                "id": nid,
                "app_name": app_name or "Sistema",
                "icon": app_icon or "preferences-system-notifications",
                "summary": summary or "Notificação",
                "body": body or "",
                "time_str": datetime.datetime.now().strftime("%H:%M"),
            }
            self.notifications = [n for n in self.notifications if n.get("id") != nid]
            self.notifications.append(item)
            if len(self.notifications) > 40:
                self.notifications = self.notifications[-40:]
            self._save_cache()

            if self.nc_win is not None:
                self.nc_win.rebuild_notifications_list()
            if not self.dnd and self.banner_win is not None:
                if self.nc_win is None or not self.nc_win.get_visible():
                    self.banner_win.show_banner(item)

            invocation.return_value(GLib.Variant("(u)", (nid,)))


def send_toggle_signal() -> bool:
    if PID_FILE.exists():
        try:
            pid = int(PID_FILE.read_text().strip())
            os.kill(pid, signal.SIGUSR1)
            return True
        except Exception:
            pass
    return False


def main() -> None:
    if "--toggle" in sys.argv:
        if send_toggle_signal():
            return
        subprocess.Popen([sys.executable, __file__, "--show-on-start"])
        return

    PID_FILE.write_text(str(os.getpid()))
    app = NotificationCenterApp()
    app.hold()

    def _on_sigusr1(*_args):
        app.toggle_sidebar()
        return GLib.SOURCE_CONTINUE

    def _on_sigusr2(*_args):
        app.apply_theme()
        return GLib.SOURCE_CONTINUE

    GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGUSR1, _on_sigusr1)
    GLib.unix_signal_add(GLib.PRIORITY_DEFAULT, signal.SIGUSR2, _on_sigusr2)

    NC_SOCK_FILE.unlink(missing_ok=True)
    ctrl_sock = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    ctrl_sock.bind(str(NC_SOCK_FILE))
    ctrl_sock.setblocking(False)

    def _on_ctrl_msg(_fd, _cond):
        try:
            msg = ctrl_sock.recv(128).decode("utf-8", errors="ignore").strip()
            if msg == "close" and app.nc_win is not None and app.nc_win._is_open:
                app.nc_win.animate_close()
            elif msg == "toggle":
                app.toggle_sidebar()
        except Exception:
            pass
        return GLib.SOURCE_CONTINUE

    GLib.io_add_watch(ctrl_sock.fileno(), GLib.IO_IN, _on_ctrl_msg)

    if "--show-on-start" in sys.argv:
        GLib.timeout_add(300, lambda *_: (app.toggle_sidebar(), False)[1])

    app.run([])


if __name__ == "__main__":
    main()
