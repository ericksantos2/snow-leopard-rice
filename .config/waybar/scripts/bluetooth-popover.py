#!/usr/bin/env python3
"""Snow Leopard Modernized — Popover de Bluetooth para a Waybar (GTK4 LayerShell)."""

import ctypes
import glob
import json
import os
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import threading

try:
    ctypes.CDLL("libgtk4-layer-shell.so.0")
except OSError:
    try:
        ctypes.CDLL("libgtk4-layer-shell.so")
    except OSError:
        pass

sys.path.insert(0, os.path.expanduser("~/.config/snowleopard"))
from theme_lib import (
    accent_palette,
    apply_process_locale,
    close_other_popovers,
    load_locale,
    load_settings,
)

_INIT_CFG = load_settings()
_LANG_CODE = apply_process_locale(_INIT_CFG)
_LOC = load_locale(_LANG_CODE)

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
from gi.repository import Gdk, GLib, Gtk, Pango

try:
    gi.require_version("Gtk4LayerShell", "1.0")
    from gi.repository import Gtk4LayerShell as LayerShell

    HAS_LAYER_SHELL = True
except (ValueError, ImportError):
    LayerShell = None
    HAS_LAYER_SHELL = False

APP_ID = "com.snowleopard.bluetoothpopover"
PID_FILE = os.path.join(
    os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}"),
    "snowleopard-bluetooth-popover.pid",
)
ANSI_RE = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")


def tr(key: str, fallback: str) -> str:
    return _LOC.get(key, fallback)


def build_css(dark: bool, blur_off: bool, pal: dict[str, str]) -> str:
    acc = pal["base"]
    acc_l = pal["light"]
    acc_d = pal["dark"]
    acc_rgba_bg = f"rgba({int(acc[1:3],16)}, {int(acc[3:5],16)}, {int(acc[5:7],16)}, 0.18)"
    acc_rgba_bd = f"rgba({int(acc[1:3],16)}, {int(acc[3:5],16)}, {int(acc[5:7],16)}, 0.40)"

    if dark:
        card_bg = (
            "linear-gradient(to bottom, #2c2c2c 0%, #202020 100%)"
            if blur_off
            else "linear-gradient(to bottom, rgba(38, 38, 38, 0.84) 0%, rgba(24, 24, 24, 0.82) 100%)"
        )
        return f"""
window {{
    background: transparent;
    color: #f0f0f0;
    font-family: "Inter", "SF Pro Text", "Adwaita Sans", "JetBrainsMono Nerd Font Propo", sans-serif;
    font-size: 13px;
}}
.popover-card {{
    background: {card_bg};
    backdrop-filter: blur(26px);
    border-radius: 14px;
    border: 1px solid rgba(255, 255, 255, 0.16);
    box-shadow: 0 16px 38px rgba(0, 0, 0, 0.52), inset 0 1px 0 rgba(255, 255, 255, 0.12);
    padding: 14px 16px 14px 16px;
}}
.section-title {{
    font-size: 13px;
    font-weight: 700;
    color: #f0f0f0;
}}
.section-subtitle {{
    font-size: 11px;
    font-weight: 700;
    color: #9a9a9a;
    letter-spacing: 0.5px;
}}
.scan-btn {{
    background: rgba(54, 54, 54, 0.72);
    background-image: none;
    box-shadow: none;
    color: #cccccc;
    border: 1px solid rgba(255, 255, 255, 0.14);
    border-radius: 7px;
    padding: 2px 9px;
    min-height: 22px;
    font-size: 11px;
    font-weight: 600;
}}
.scan-btn:hover {{
    background: rgba(64, 64, 64, 0.88);
    color: #f0f0f0;
}}
.scan-btn.scanning {{
    background: {acc_rgba_bg};
    border-color: {acc_rgba_bd};
    color: #f0f0f0;
}}
separator.glass-sep {{
    background: rgba(255, 255, 255, 0.12);
    min-height: 1px;
    margin: 6px 0;
}}
switch {{
    background: rgba(255, 255, 255, 0.16);
    border-radius: 99px;
    min-width: 38px;
    min-height: 20px;
}}
switch:checked {{
    background: {acc};
}}
switch slider {{
    background: #f0f0f0;
    border-radius: 99px;
    min-width: 16px;
    min-height: 16px;
    margin: 2px;
}}
button.device-row {{
    background: transparent;
    background-image: none;
    box-shadow: none;
    border: 1px solid transparent;
    border-radius: 9px;
    padding: 6px 8px;
    color: #f0f0f0;
    transition: all 120ms ease;
}}
button.device-row:hover {{
    background: rgba(255, 255, 255, 0.10);
    border-color: rgba(255, 255, 255, 0.12);
}}
button.device-row.active {{
    background: {acc_rgba_bg};
    border-color: {acc_rgba_bd};
}}
.device-icon-badge {{
    min-width: 28px;
    min-height: 28px;
    border-radius: 99px;
    background: rgba(255, 255, 255, 0.12);
    color: #dcdcdc;
    font-family: "JetBrainsMono Nerd Font Propo", "JetBrainsMono Nerd Font", sans-serif;
    font-size: 14px;
}}
.device-icon-badge.active {{
    background: linear-gradient(to bottom, {acc_l} 0%, {acc} 55%, {acc_d} 100%);
    color: #ffffff;
}}
.device-name {{
    font-size: 12.5px;
    font-weight: 500;
    color: #e0e0e0;
}}
.device-name.active {{
    font-weight: 600;
    color: #ffffff;
}}
.device-state {{
    font-size: 11px;
    color: #9a9a9a;
}}
.device-state.connected {{
    color: {acc_l};
    font-weight: 600;
}}
.empty-msg {{
    font-size: 12px;
    color: #9a9a9a;
    padding: 10px 4px;
}}
.status-msg {{
    font-size: 11.5px;
    color: #cccccc;
    padding: 4px 2px 0 2px;
}}
.status-msg.err {{
    color: #ff7b72;
}}
scrollbar, scrollbar trough {{
    background: transparent;
    border: none;
    box-shadow: none;
}}
scrollbar slider {{
    background: rgba(255, 255, 255, 0.22);
    border-radius: 999px;
    min-width: 6px;
    min-height: 28px;
    margin: 2px;
}}
scrollbar slider:hover {{
    background: rgba(255, 255, 255, 0.38);
    min-width: 7px;
}}
"""

    card_bg = (
        "linear-gradient(to bottom, #f7f7f9 0%, #eceef2 100%)"
        if blur_off
        else "linear-gradient(to bottom, rgba(246, 248, 252, 0.72) 0%, rgba(236, 240, 247, 0.66) 100%)"
    )
    return f"""
window {{
    background: transparent;
    color: #181c24;
    font-family: "Inter", "SF Pro Text", "Adwaita Sans", "JetBrainsMono Nerd Font Propo", sans-serif;
    font-size: 13px;
}}
.popover-card {{
    background: {card_bg};
    backdrop-filter: blur(26px);
    border-radius: 14px;
    border: 1px solid rgba(255, 255, 255, 0.68);
    box-shadow: 0 8px 24px rgba(0, 0, 0, 0.18), inset 0 1px 0 rgba(255, 255, 255, 0.72);
    padding: 14px 16px 14px 16px;
}}
.section-title {{
    font-size: 13px;
    font-weight: 700;
    color: #181c24;
}}
.section-subtitle {{
    font-size: 11px;
    font-weight: 700;
    color: #5b6678;
    letter-spacing: 0.5px;
}}
.scan-btn {{
    background: rgba(30, 42, 60, 0.08);
    background-image: none;
    box-shadow: none;
    color: #1f2530;
    border: 1px solid rgba(30, 42, 60, 0.12);
    border-radius: 7px;
    padding: 2px 9px;
    min-height: 22px;
    font-size: 11px;
    font-weight: 600;
}}
.scan-btn:hover {{
    background: rgba(30, 42, 60, 0.14);
}}
.scan-btn.scanning {{
    background: {acc_rgba_bg};
    border-color: {acc_rgba_bd};
    color: {acc_d};
}}
separator.glass-sep {{
    background: rgba(25, 36, 52, 0.12);
    min-height: 1px;
    margin: 6px 0;
}}
switch {{
    background: rgba(30, 42, 60, 0.18);
    border-radius: 99px;
    min-width: 38px;
    min-height: 20px;
}}
switch:checked {{
    background: {acc};
}}
switch slider {{
    background: #ffffff;
    border-radius: 99px;
    min-width: 16px;
    min-height: 16px;
    margin: 2px;
}}
button.device-row {{
    background: transparent;
    background-image: none;
    box-shadow: none;
    border: 1px solid transparent;
    border-radius: 9px;
    padding: 6px 8px;
    color: #1a202a;
    transition: all 120ms ease;
}}
button.device-row:hover {{
    background: rgba(30, 42, 60, 0.08);
    border-color: rgba(30, 42, 60, 0.10);
}}
button.device-row.active {{
    background: {acc_rgba_bg};
    border-color: {acc_rgba_bd};
}}
.device-icon-badge {{
    min-width: 28px;
    min-height: 28px;
    border-radius: 99px;
    background: rgba(30, 42, 60, 0.09);
    color: #2c3544;
    font-family: "JetBrainsMono Nerd Font Propo", "JetBrainsMono Nerd Font", sans-serif;
    font-size: 14px;
}}
.device-icon-badge.active {{
    background: linear-gradient(to bottom, {acc_l} 0%, {acc} 55%, {acc_d} 100%);
    color: #ffffff;
}}
.device-name {{
    font-size: 12.5px;
    font-weight: 500;
    color: #1a202a;
}}
.device-name.active {{
    font-weight: 600;
    color: #10151e;
}}
.device-state {{
    font-size: 11px;
    color: #5b6678;
}}
.device-state.connected {{
    color: {acc};
    font-weight: 600;
}}
.empty-msg {{
    font-size: 12px;
    color: #5b6678;
    padding: 10px 4px;
}}
.status-msg {{
    font-size: 11.5px;
    color: #364152;
    padding: 4px 2px 0 2px;
}}
.status-msg.err {{
    color: #d94646;
}}
scrollbar, scrollbar trough {{
    background: transparent;
    border: none;
    box-shadow: none;
}}
scrollbar slider {{
    background: rgba(40, 48, 61, 0.26);
    border-radius: 999px;
    min-width: 6px;
    min-height: 28px;
    margin: 2px;
}}
scrollbar slider:hover {{
    background: rgba(40, 48, 61, 0.46);
    min-width: 7px;
}}
"""


def signal_waybar() -> None:
    subprocess.Popen(
        ["pkill", "-RTMIN+9", "waybar"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def run_cmd(args: list[str], timeout: float = 4.0) -> tuple[int, str]:
    try:
        res = subprocess.run(
            args,
            capture_output=True,
            text=True,
            timeout=timeout,
            check=False,
        )
        out = ANSI_RE.sub("", (res.stdout or "") + ("\n" + res.stderr if res.stderr else "")).strip()
        return res.returncode, out
    except (OSError, subprocess.SubprocessError) as exc:
        return -1, str(exc)


def icon_for_bt_device(icon_name: str, name: str) -> str:
    txt = f"{icon_name} {name}".lower()
    if any(k in txt for k in ("audio", "headset", "headphone", "earbud", "buds", "airpod", "speaker")):
        return "󰋋"
    if any(k in txt for k in ("mouse", "trackpad")):
        return "󰍽"
    if "keyboard" in txt:
        return "󰌌"
    if any(k in txt for k in ("gaming", "joystick", "gamepad", "controller", "dualsense", "xbox")):
        return "󰊗"
    if any(k in txt for k in ("phone", "android", "iphone", "galaxy")):
        return "󰏲"
    if any(k in txt for k in ("watch", "band")):
        return "󰖉"
    return "󰂯"


def fetch_bt_state() -> dict:
    if not shutil.which("bluetoothctl"):
        return {"has_controller": False, "powered": False, "discovering": False, "devices": []}

    _, show_out = run_cmd(["bluetoothctl", "show"], timeout=3.0)
    if not show_out or "No default controller" in show_out:
        return {"has_controller": False, "powered": False, "discovering": False, "devices": []}

    powered = "Powered: yes" in show_out
    discovering = "Discovering: yes" in show_out
    devices: list[dict] = []

    if powered:
        _, dev_out = run_cmd(["bluetoothctl", "devices"], timeout=3.0)
        for line in dev_out.splitlines():
            m = re.match(r"Device\s+([0-9A-Fa-f:]{17})\s*(.*)$", line.strip())
            if not m:
                continue
            mac = m.group(1)
            name = m.group(2).strip() or mac
            _, info = run_cmd(["bluetoothctl", "info", mac], timeout=2.5)
            paired = "Paired: yes" in info
            connected = "Connected: yes" in info
            icon_m = re.search(r"Icon:\s*(.+)", info)
            bat_m = re.search(r"Battery Percentage:.*\((\d+)\)", info)
            devices.append(
                {
                    "mac": mac,
                    "name": name,
                    "paired": paired,
                    "connected": connected,
                    "icon": icon_m.group(1).strip() if icon_m else "",
                    "battery": int(bat_m.group(1)) if bat_m else None,
                }
            )
        devices.sort(key=lambda d: (not d["connected"], not d["paired"], d["name"].lower()))

    return {
        "has_controller": True,
        "powered": powered,
        "discovering": discovering,
        "devices": devices,
    }


def wayfire_call(method: str):
    sock_path = os.environ.get("WAYFIRE_SOCKET")
    if not sock_path:
        cands = sorted(glob.glob(f"/run/user/{os.getuid()}/wayfire-*.socket"))
        sock_path = cands[0] if cands else ""
    if not sock_path:
        return None
    try:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(0.35)
        s.connect(sock_path)
        payload = json.dumps({"method": method}).encode("utf-8")
        s.sendall(struct.pack("<I", len(payload)) + payload)
        raw_len = s.recv(4)
        if len(raw_len) < 4:
            s.close()
            return None
        n = struct.unpack("<I", raw_len)[0]
        buf = b""
        while len(buf) < n:
            chunk = s.recv(n - len(buf))
            if not chunk:
                break
            buf += chunk
        s.close()
        return json.loads(buf.decode("utf-8"))
    except Exception:
        return None


def cursor_monitor():
    try:
        cp = wayfire_call("window-rules/get_cursor_position") or {}
        pos = cp.get("pos") or {}
        cx, cy = float(pos["x"]), float(pos["y"])
        outs = wayfire_call("window-rules/list-outputs") or []
        for o in outs:
            g = o["geometry"]
            if g["x"] <= cx < g["x"] + g["width"] and g["y"] <= cy < g["y"] + g["height"]:
                gm = None
                disp = Gdk.Display.get_default()
                mons = disp.get_monitors() if disp else None
                for i in range(mons.get_n_items() if mons else 0):
                    m = mons.get_item(i)
                    if m.get_connector() == o["name"]:
                        gm = m
                return gm, float(g["x"]), float(g["width"]), cx
    except Exception:
        pass
    return None


def toggle_existing_instance() -> bool:
    if os.path.exists(PID_FILE):
        try:
            with open(PID_FILE, "r", encoding="utf-8") as f:
                old_pid = int(f.read().strip())
            if old_pid != os.getpid():
                os.kill(old_pid, signal.SIGTERM)
                try:
                    os.remove(PID_FILE)
                except OSError:
                    pass
                return True
        except (ValueError, ProcessLookupError, PermissionError, OSError):
            try:
                os.remove(PID_FILE)
            except OSError:
                pass
    return False


def write_pid() -> None:
    try:
        with open(PID_FILE, "w", encoding="utf-8") as f:
            f.write(str(os.getpid()))
    except OSError:
        pass


def cleanup_pid() -> None:
    try:
        if os.path.exists(PID_FILE):
            with open(PID_FILE, "r", encoding="utf-8") as f:
                if int(f.read().strip()) == os.getpid():
                    os.remove(PID_FILE)
    except (ValueError, OSError):
        pass


class BluetoothPopoverWindow(Gtk.ApplicationWindow):
    def __init__(self, app: Gtk.Application):
        super().__init__(application=app, title="Bluetooth")
        self.set_decorated(False)
        self.set_resizable(True)

        self._updating = False
        self._busy = False
        self._scan_proc: subprocess.Popen | None = None
        self._poll_id = 0

        if HAS_LAYER_SHELL and LayerShell is not None:
            LayerShell.init_for_window(self)
            _cm = cursor_monitor()
            if _cm and _cm[0] is not None:
                LayerShell.set_monitor(self, _cm[0])
            LayerShell.set_namespace(self, "snowleopard-popover")
            LayerShell.set_layer(self, LayerShell.Layer.OVERLAY)
            LayerShell.set_anchor(self, LayerShell.Edge.TOP, True)
            LayerShell.set_anchor(self, LayerShell.Edge.BOTTOM, True)
            LayerShell.set_anchor(self, LayerShell.Edge.LEFT, True)
            LayerShell.set_anchor(self, LayerShell.Edge.RIGHT, True)
            LayerShell.set_margin(self, LayerShell.Edge.TOP, 30)
            LayerShell.set_exclusive_zone(self, -1)
            LayerShell.set_keyboard_mode(self, LayerShell.KeyboardMode.EXCLUSIVE)

        key_ctrl = Gtk.EventControllerKey()
        key_ctrl.connect("key-pressed", self._on_key_pressed)
        self.add_controller(key_ctrl)

        backdrop = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        backdrop.set_hexpand(True)
        backdrop.set_vexpand(True)
        self.set_child(backdrop)

        self.card = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        self.card.add_css_class("popover-card")
        self.card.set_size_request(316, -1)
        self.card.set_halign(Gtk.Align.END)
        self.card.set_valign(Gtk.Align.START)
        self.card.set_margin_top(6)
        self.card.set_margin_end(54)
        backdrop.append(self.card)

        click_ctrl = Gtk.GestureClick.new()
        click_ctrl.set_button(0)
        click_ctrl.connect("pressed", self._on_backdrop_click)
        self.add_controller(click_ctrl)

        # Cabeçalho: título + switch liga/desliga
        header = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        title_lbl = Gtk.Label(label=tr("bt.title", "Bluetooth"), xalign=0)
        title_lbl.add_css_class("section-title")
        title_lbl.set_hexpand(True)
        header.append(title_lbl)

        self.power_sw = Gtk.Switch()
        self.power_sw.set_valign(Gtk.Align.CENTER)
        self.power_sw.connect("state-set", self._on_power_toggled)
        header.append(self.power_sw)
        self.card.append(header)

        sep1 = Gtk.Separator(orientation=Gtk.Orientation.HORIZONTAL)
        sep1.add_css_class("glass-sep")
        self.card.append(sep1)

        # Cabeçalho da lista + botão Buscar
        dev_hdr = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        dev_lbl = Gtk.Label(label=tr("bt.devices_header", "DISPOSITIVOS"), xalign=0)
        dev_lbl.add_css_class("section-subtitle")
        dev_lbl.set_hexpand(True)
        dev_hdr.append(dev_lbl)

        self.scan_btn = Gtk.Button(label=tr("bt.scan", "Buscar"))
        self.scan_btn.add_css_class("scan-btn")
        self.scan_btn.connect("clicked", self._on_scan_clicked)
        dev_hdr.append(self.scan_btn)
        self.card.append(dev_hdr)

        scroll = Gtk.ScrolledWindow()
        scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        scroll.set_propagate_natural_height(True)
        scroll.set_max_content_height(260)
        self.devices_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        scroll.set_child(self.devices_box)
        self.card.append(scroll)

        self.status_lbl = Gtk.Label(label="", xalign=0)
        self.status_lbl.add_css_class("status-msg")
        self.status_lbl.set_wrap(True)
        self.status_lbl.set_visible(False)
        self.card.append(self.status_lbl)

        sep2 = Gtk.Separator(orientation=Gtk.Orientation.HORIZONTAL)
        sep2.add_css_class("glass-sep")
        self.card.append(sep2)

        # Rodapé: Ajustes de Bluetooth...
        settings_btn = Gtk.Button()
        settings_btn.add_css_class("device-row")
        s_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)
        s_row.set_valign(Gtk.Align.CENTER)
        s_ico = Gtk.Label(label="󰒓")
        s_ico.add_css_class("device-icon-badge")
        s_ico.set_halign(Gtk.Align.CENTER)
        s_ico.set_valign(Gtk.Align.CENTER)
        s_lbl = Gtk.Label(label=tr("bt.open_settings", "Ajustes de Bluetooth..."), xalign=0)
        s_lbl.add_css_class("device-name")
        s_lbl.set_hexpand(True)
        s_row.append(s_ico)
        s_row.append(s_lbl)
        settings_btn.set_child(s_row)
        settings_btn.connect("clicked", self._on_settings_clicked)
        self.card.append(settings_btn)

        self.connect("close-request", self._on_close)
        self.refresh_async()
        self._poll_id = GLib.timeout_add(2500, self._on_poll)

    def _stop_scan_proc(self) -> None:
        if self._scan_proc is not None and self._scan_proc.poll() is None:
            try:
                self._scan_proc.terminate()
            except OSError:
                pass
        self._scan_proc = None

    def _on_close(self, _win) -> bool:
        if self._poll_id:
            GLib.source_remove(self._poll_id)
            self._poll_id = 0
        self._stop_scan_proc()
        return False

    def _on_key_pressed(self, _ctrl, keyval, _keycode, _state) -> bool:
        if keyval == Gdk.KEY_Escape:
            self.close()
            return True
        return False

    def _on_backdrop_click(self, _gesture, _n_press, x, y) -> None:
        alloc = self.card.get_allocation()
        ok, rect = self.card.compute_bounds(self)
        if ok:
            if not (
                rect.origin.x <= x <= rect.origin.x + rect.size.width
                and rect.origin.y <= y <= rect.origin.y + rect.size.height
            ):
                self.close()
        elif alloc.width > 0:
            if not (alloc.x <= x <= alloc.x + alloc.width and alloc.y <= y <= alloc.y + alloc.height):
                self.close()

    def _set_status(self, msg: str, is_err: bool = False) -> None:
        self.status_lbl.set_label(msg)
        if is_err:
            self.status_lbl.add_css_class("err")
        else:
            self.status_lbl.remove_css_class("err")
        self.status_lbl.set_visible(bool(msg))

    def _on_poll(self) -> bool:
        if not self._busy:
            self.refresh_async()
        return True

    def refresh_async(self) -> None:
        def worker():
            state = fetch_bt_state()
            GLib.idle_add(self._apply_state, state)

        threading.Thread(target=worker, daemon=True).start()

    def _apply_state(self, state: dict) -> bool:
        self._updating = True
        has_ctrl = state["has_controller"]
        powered = state["powered"]
        scanning = state["discovering"] or (
            self._scan_proc is not None and self._scan_proc.poll() is None
        )

        self.power_sw.set_sensitive(has_ctrl)
        self.power_sw.set_active(powered)
        self.scan_btn.set_sensitive(has_ctrl and powered and not self._busy)
        if scanning:
            self.scan_btn.set_label(tr("bt.scanning", "Buscando..."))
            self.scan_btn.add_css_class("scanning")
        else:
            self.scan_btn.set_label(tr("bt.scan", "Buscar"))
            self.scan_btn.remove_css_class("scanning")

        child = self.devices_box.get_first_child()
        while child is not None:
            nxt = child.get_next_sibling()
            self.devices_box.remove(child)
            child = nxt

        if not has_ctrl:
            lbl = Gtk.Label(label=tr("bt.no_adapter", "Nenhum adaptador Bluetooth encontrado."), xalign=0)
            lbl.add_css_class("empty-msg")
            lbl.set_wrap(True)
            self.devices_box.append(lbl)
        elif not powered:
            lbl = Gtk.Label(label=tr("bt.off_msg", "Bluetooth desativado."), xalign=0)
            lbl.add_css_class("empty-msg")
            self.devices_box.append(lbl)
        elif not state["devices"]:
            msg = (
                tr("bt.searching_msg", "Procurando dispositivos próximos...")
                if scanning
                else tr("bt.empty_msg", "Nenhum dispositivo encontrado. Clique em Buscar.")
            )
            lbl = Gtk.Label(label=msg, xalign=0)
            lbl.add_css_class("empty-msg")
            lbl.set_wrap(True)
            self.devices_box.append(lbl)
        else:
            for dev in state["devices"]:
                self.devices_box.append(self._build_device_row(dev))

        self._updating = False
        return False

    def _build_device_row(self, dev: dict) -> Gtk.Button:
        btn = Gtk.Button()
        btn.add_css_class("device-row")
        if dev["connected"]:
            btn.add_css_class("active")

        row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)
        row.set_valign(Gtk.Align.CENTER)

        ico = Gtk.Label(label=icon_for_bt_device(dev["icon"], dev["name"]))
        ico.add_css_class("device-icon-badge")
        if dev["connected"]:
            ico.add_css_class("active")
        ico.set_halign(Gtk.Align.CENTER)
        ico.set_valign(Gtk.Align.CENTER)
        row.append(ico)

        txt_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=1)
        txt_box.set_hexpand(True)

        name_lbl = Gtk.Label(label=dev["name"], xalign=0)
        name_lbl.set_ellipsize(Pango.EllipsizeMode.END)
        name_lbl.add_css_class("device-name")
        if dev["connected"]:
            name_lbl.add_css_class("active")
        txt_box.append(name_lbl)

        if dev["connected"]:
            st_txt = tr("bt.connected", "Conectado")
            if dev["battery"] is not None:
                st_txt += f" • {dev['battery']}%"
        elif dev["paired"]:
            st_txt = tr("bt.paired", "Pareado")
        else:
            st_txt = tr("bt.available", "Disponível")

        st_lbl = Gtk.Label(label=st_txt, xalign=0)
        st_lbl.add_css_class("device-state")
        if dev["connected"]:
            st_lbl.add_css_class("connected")
        txt_box.append(st_lbl)
        row.append(txt_box)

        btn.set_child(row)
        btn.connect("clicked", self._on_device_clicked, dev)
        return btn

    def _on_power_toggled(self, _sw: Gtk.Switch, active: bool) -> bool:
        if self._updating:
            return False
        self._busy = True
        if not active:
            self._stop_scan_proc()

        def worker():
            run_cmd(["bluetoothctl", "power", "on" if active else "off"], timeout=5.0)
            signal_waybar()
            GLib.idle_add(self._finish_action, "", False)

        threading.Thread(target=worker, daemon=True).start()
        return False

    def _on_scan_clicked(self, _btn: Gtk.Button) -> None:
        if self._scan_proc is not None and self._scan_proc.poll() is None:
            self._stop_scan_proc()
            run_cmd(["bluetoothctl", "scan", "off"], timeout=2.0)
            self.refresh_async()
            return

        try:
            self._scan_proc = subprocess.Popen(
                ["bluetoothctl", "--timeout", "12", "scan", "on"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
        except OSError as exc:
            self._set_status(str(exc), True)
        self.refresh_async()

    def _on_device_clicked(self, _btn: Gtk.Button, dev: dict) -> None:
        if self._busy:
            return
        self._busy = True
        mac = dev["mac"]
        name = dev["name"]

        if dev["connected"]:
            self._set_status(f"{tr('bt.disconnecting', 'Desconectando')} {name}...")
        else:
            self._set_status(f"{tr('bt.connecting', 'Conectando a')} {name}...")

        def worker():
            if dev["connected"]:
                code, out = run_cmd(["bluetoothctl", "disconnect", mac], timeout=10.0)
                ok = code == 0
            else:
                if not dev["paired"]:
                    run_cmd(["bluetoothctl", "pair", mac], timeout=18.0)
                run_cmd(["bluetoothctl", "trust", mac], timeout=4.0)
                code, out = run_cmd(["bluetoothctl", "connect", mac], timeout=15.0)
                ok = code == 0 and ("Connection successful" in out or "Connected: yes" in out)
            signal_waybar()
            msg = "" if ok else (out.splitlines()[-1] if out else tr("bt.action_failed", "Falha na conexão."))
            GLib.idle_add(self._finish_action, msg, not ok)

        threading.Thread(target=worker, daemon=True).start()

    def _finish_action(self, msg: str, is_err: bool) -> bool:
        self._busy = False
        self._set_status(msg, is_err)
        self.refresh_async()
        return False

    def _on_settings_clicked(self, _btn: Gtk.Button) -> None:
        self.close()
        subprocess.Popen(
            [os.path.expanduser("~/.local/bin/snowleopard-settings"), "--tab", "bluetooth"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
        )


class BluetoothPopoverApp(Gtk.Application):
    def __init__(self):
        super().__init__(application_id=APP_ID)

    def do_activate(self):
        cfg = load_settings()
        dark = bool(cfg.get("dark_mode", False))
        blur_off = cfg.get("blur_mode", "static") == "off"
        pal = accent_palette(cfg.get("accent_color", "#2080eb"))
        provider = Gtk.CssProvider()
        provider.load_from_data(build_css(dark, blur_off, pal).encode("utf-8"))
        Gtk.StyleContext.add_provider_for_display(
            Gdk.Display.get_default(),
            provider,
            Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION,
        )
        win = BluetoothPopoverWindow(self)
        win.present()


def main() -> None:
    if toggle_existing_instance():
        return

    close_other_popovers("bluetooth")
    write_pid()

    def handle_sig(_signum, _frame):
        cleanup_pid()
        sys.exit(0)

    signal.signal(signal.SIGTERM, handle_sig)
    signal.signal(signal.SIGINT, handle_sig)

    try:
        app = BluetoothPopoverApp()
        app.run(None)
    finally:
        cleanup_pid()


if __name__ == "__main__":
    main()
