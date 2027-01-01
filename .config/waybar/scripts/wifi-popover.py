#!/usr/bin/env python3
"""Snow Leopard Modernized — Popover de Wi-Fi para a Waybar (GTK4 LayerShell + nmcli)."""

import ctypes
import glob
import json
import os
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

APP_ID = "com.snowleopard.wifipopover"
PID_FILE = os.path.join(
    os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}"),
    "snowleopard-wifi-popover.pid",
)


def tr(key: str, fallback: str) -> str:
    return _LOC.get(key, fallback)


def build_css(dark: bool, blur_off: bool, pal: dict[str, str]) -> str:
    acc = pal["base"]
    acc_rgba_bg = f"rgba({int(acc[1:3],16)}, {int(acc[3:5],16)}, {int(acc[5:7],16)}, 0.18)"
    acc_rgba_bd = f"rgba({int(acc[1:3],16)}, {int(acc[3:5],16)}, {int(acc[5:7],16)}, 0.42)"

    if dark:
        card_bg = (
            "linear-gradient(to bottom, #2c2c2c 0%, #202020 100%)"
            if blur_off
            else "linear-gradient(to bottom, rgba(38, 38, 38, 0.86) 0%, rgba(24, 24, 24, 0.84) 100%)"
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
    border-radius: 14px;
    border: 1px solid rgba(255, 255, 255, 0.16);
    box-shadow: 0 16px 38px rgba(0, 0, 0, 0.52), inset 0 1px 0 rgba(255, 255, 255, 0.12);
    padding: 14px 16px;
}}
.section-title {{ font-size: 13px; font-weight: 700; color: #f0f0f0; }}
.section-subtitle {{ font-size: 11px; font-weight: 700; color: #9a9a9a; letter-spacing: 0.5px; }}
.scan-btn {{
    background: rgba(54, 54, 54, 0.72);
    color: #cccccc;
    border: 1px solid rgba(255, 255, 255, 0.14);
    border-radius: 7px;
    padding: 2px 9px;
    min-height: 22px;
    font-size: 11px;
    font-weight: 600;
}}
.scan-btn:hover {{ background: rgba(64, 64, 64, 0.88); color: #f0f0f0; }}
separator.glass-sep {{ background: rgba(255, 255, 255, 0.12); min-height: 1px; margin: 6px 0; }}
switch {{ background: rgba(255, 255, 255, 0.16); border-radius: 99px; min-width: 38px; min-height: 20px; }}
switch:checked {{ background: {acc}; }}
switch slider {{ background: #f0f0f0; border-radius: 99px; min-width: 16px; min-height: 16px; margin: 2px; }}
button.device-row {{
    background: transparent;
    border: 1px solid transparent;
    border-radius: 9px;
    padding: 6px 8px;
    color: #f0f0f0;
}}
button.device-row:hover {{ background: rgba(255, 255, 255, 0.08); border-color: rgba(255, 255, 255, 0.10); }}
button.device-row.active {{ background: {acc_rgba_bg}; border-color: {acc_rgba_bd}; }}
.device-icon-badge {{
    min-width: 28px; min-height: 28px; border-radius: 99px;
    background: rgba(255, 255, 255, 0.12); color: #dcdcdc;
    font-family: "JetBrainsMono Nerd Font Propo", "JetBrainsMono Nerd Font", monospace;
    font-size: 14px;
}}
.device-icon-badge.active {{ background: {acc}; color: #ffffff; }}
.device-name {{ font-size: 12.5px; font-weight: 600; color: #f0f0f0; }}
.device-meta {{ font-size: 11px; color: #9a9a9a; }}
.device-check {{ font-size: 13px; font-weight: 700; color: {acc}; }}
.empty-msg {{ font-size: 12px; color: #9a9a9a; padding: 8px 4px; }}
.status-msg {{ font-size: 11.5px; color: #cccccc; padding: 4px 2px 0 2px; }}
.status-msg.err {{ color: #ff7b72; }}
entry.pw-entry {{
    background: rgba(20, 20, 20, 0.88);
    border: 1px solid rgba(255, 255, 255, 0.18);
    border-radius: 7px;
    padding: 4px 8px;
    color: #f0f0f0;
    font-size: 12px;
}}
button.connect-btn {{
    background: {acc};
    color: #ffffff;
    border: none;
    border-radius: 7px;
    padding: 4px 10px;
    font-size: 11.5px;
    font-weight: 600;
}}
scrollbar, scrollbar trough {{ background: transparent; border: none; box-shadow: none; }}
scrollbar slider {{ background: rgba(255, 255, 255, 0.22); border-radius: 999px; min-width: 6px; min-height: 28px; margin: 2px; }}
scrollbar slider:hover {{ background: rgba(255, 255, 255, 0.38); min-width: 7px; }}
"""

    card_bg = (
        "linear-gradient(to bottom, #f7f7f9 0%, #eceef2 100%)"
        if blur_off
        else "linear-gradient(to bottom, rgba(246, 248, 252, 0.82) 0%, rgba(236, 240, 247, 0.78) 100%)"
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
    border-radius: 14px;
    border: 1px solid rgba(255, 255, 255, 0.72);
    box-shadow: 0 12px 30px rgba(0, 0, 0, 0.22), inset 0 1px 0 rgba(255, 255, 255, 0.78);
    padding: 14px 16px;
}}
.section-title {{ font-size: 13px; font-weight: 700; color: #181c24; }}
.section-subtitle {{ font-size: 11px; font-weight: 700; color: #5b6678; letter-spacing: 0.5px; }}
.scan-btn {{
    background: rgba(255, 255, 255, 0.72);
    color: #2c3646;
    border: 1px solid rgba(120, 134, 154, 0.35);
    border-radius: 7px;
    padding: 2px 9px;
    min-height: 22px;
    font-size: 11px;
    font-weight: 600;
}}
.scan-btn:hover {{ background: rgba(255, 255, 255, 0.94); }}
separator.glass-sep {{ background: rgba(30, 40, 55, 0.12); min-height: 1px; margin: 6px 0; }}
switch {{ background: rgba(120, 134, 154, 0.32); border-radius: 99px; min-width: 38px; min-height: 20px; }}
switch:checked {{ background: {acc}; }}
switch slider {{ background: #ffffff; border-radius: 99px; min-width: 16px; min-height: 16px; margin: 2px; }}
button.device-row {{
    background: transparent;
    border: 1px solid transparent;
    border-radius: 9px;
    padding: 6px 8px;
    color: #181c24;
}}
button.device-row:hover {{ background: rgba(255, 255, 255, 0.58); border-color: rgba(120, 134, 154, 0.22); }}
button.device-row.active {{ background: {acc_rgba_bg}; border-color: {acc_rgba_bd}; }}
.device-icon-badge {{
    min-width: 28px; min-height: 28px; border-radius: 99px;
    background: rgba(120, 134, 154, 0.18); color: #2c3646;
    font-family: "JetBrainsMono Nerd Font Propo", "JetBrainsMono Nerd Font", monospace;
    font-size: 14px;
}}
.device-icon-badge.active {{ background: {acc}; color: #ffffff; }}
.device-name {{ font-size: 12.5px; font-weight: 600; color: #181c24; }}
.device-meta {{ font-size: 11px; color: #5b6678; }}
.device-check {{ font-size: 13px; font-weight: 700; color: {acc}; }}
.empty-msg {{ font-size: 12px; color: #5b6678; padding: 8px 4px; }}
.status-msg {{ font-size: 11.5px; color: #364152; padding: 4px 2px 0 2px; }}
.status-msg.err {{ color: #d94646; }}
entry.pw-entry {{
    background: rgba(255, 255, 255, 0.92);
    border: 1px solid rgba(120, 134, 154, 0.42);
    border-radius: 7px;
    padding: 4px 8px;
    color: #181c24;
    font-size: 12px;
}}
button.connect-btn {{
    background: {acc};
    color: #ffffff;
    border: none;
    border-radius: 7px;
    padding: 4px 10px;
    font-size: 11.5px;
    font-weight: 600;
}}
scrollbar, scrollbar trough {{ background: transparent; border: none; box-shadow: none; }}
scrollbar slider {{ background: rgba(40, 48, 61, 0.26); border-radius: 999px; min-width: 6px; min-height: 28px; margin: 2px; }}
scrollbar slider:hover {{ background: rgba(40, 48, 61, 0.46); min-width: 7px; }}
"""


def signal_waybar() -> None:
    subprocess.Popen(["pkill", "-RTMIN+10", "waybar"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def run_cmd(args: list[str], timeout: float = 8.0) -> tuple[int, str]:
    try:
        env = os.environ.copy()
        env["LC_ALL"] = "C"
        env["LANG"] = "C"
        res = subprocess.run(args, capture_output=True, text=True, timeout=timeout, check=False, env=env)
        out = ((res.stdout or "") + "\n" + (res.stderr or "")).strip()
        return res.returncode, out
    except (OSError, subprocess.SubprocessError) as exc:
        return 1, str(exc)


def signal_icon(sig: int) -> str:
    if sig >= 75:
        return "󰤨"
    if sig >= 50:
        return "󰤥"
    if sig >= 25:
        return "󰤢"
    return "󰤟"


def fetch_wifi_state(rescan: bool = False) -> dict:
    if not shutil.which("nmcli"):
        return {"has_wifi": False, "enabled": False, "device": "", "networks": [], "saved": set()}

    rc, devs = run_cmd(["nmcli", "-t", "-f", "DEVICE,TYPE,STATE", "device"], timeout=3.0)
    wifi_dev = ""
    for ln in devs.splitlines():
        parts = ln.split(":")
        if len(parts) >= 2 and parts[1] == "wifi":
            wifi_dev = parts[0]
            break
    if not wifi_dev:
        return {"has_wifi": False, "enabled": False, "device": "", "networks": [], "saved": set()}

    _, radio = run_cmd(["nmcli", "radio", "wifi"], timeout=3.0)
    enabled = radio.strip().lower() in ("enabled", "habilitado")
    if not enabled:
        return {"has_wifi": True, "enabled": False, "device": wifi_dev, "networks": [], "saved": set()}

    if rescan:
        run_cmd(["nmcli", "device", "wifi", "rescan"], timeout=8.0)

    _, con_out = run_cmd(["nmcli", "-t", "-f", "NAME,TYPE", "connection", "show"], timeout=3.0)
    saved = set()
    for ln in con_out.splitlines():
        if ln.endswith(":802-11-wireless"):
            saved.add(ln[: -len(":802-11-wireless")])

    _, act_con_out = run_cmd(["nmcli", "-t", "-f", "NAME,TYPE", "connection", "show", "--active"], timeout=3.0)
    active_conns = set()
    for ln in act_con_out.splitlines():
        if ln.endswith(":802-11-wireless"):
            active_conns.add(ln[: -len(":802-11-wireless")])

    _, raw = run_cmd(
        ["nmcli", "-t", "-f", "ACTIVE,SSID,SIGNAL,SECURITY", "device", "wifi", "list", "--rescan", "no"],
        timeout=5.0,
    )
    by_ssid: dict[str, dict] = {}
    for ln in raw.splitlines():
        parts = ln.split(":")
        if len(parts) < 4:
            continue
        ssid = parts[1].strip()
        if not ssid:
            continue
        active = parts[0].strip().lower() in ("yes", "sim", "*") or (ssid in active_conns)
        sig = int(parts[2]) if parts[2].isdigit() else 0
        sec = ":".join(parts[3:]).strip()
        prev = by_ssid.get(ssid)
        if prev is None or (active and not prev["active"]) or (active == prev["active"] and sig > prev["signal"]):
            by_ssid[ssid] = {
                "ssid": ssid,
                "active": active,
                "signal": sig,
                "security": sec,
                "saved": ssid in saved,
            }

    nets = sorted(by_ssid.values(), key=lambda n: (not n["active"], -n["signal"], n["ssid"].lower()))
    return {"has_wifi": True, "enabled": True, "device": wifi_dev, "networks": nets, "saved": saved}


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
        hdr = s.recv(4)
        if len(hdr) < 4:
            s.close()
            return None
        n = struct.unpack("<I", hdr)[0]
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
    display = Gdk.Display.get_default()
    if display is None:
        return None
    pos = wayfire_call("window-rules/get_cursor_position")
    outs = wayfire_call("window-rules/list-outputs")
    if not isinstance(pos, dict) or not isinstance(outs, list):
        return None
    cx, cy = pos.get("pos", {}).get("x"), pos.get("pos", {}).get("y")
    if cx is None or cy is None:
        return None
    for o in outs:
        g = o.get("geometry") or {}
        ox, oy, ow, oh = g.get("x", 0), g.get("y", 0), g.get("width", 0), g.get("height", 0)
        if ox <= cx < ox + ow and oy <= cy < oy + oh:
            monitors = display.get_monitors()
            for i in range(monitors.get_n_items()):
                mon = monitors.get_item(i)
                if mon and mon.get_connector() == o.get("name"):
                    return mon
    return None


def toggle_existing_instance() -> bool:
    if not os.path.exists(PID_FILE):
        return False
    try:
        pid = int(open(PID_FILE, encoding="utf-8").read().strip())
        os.kill(pid, signal.SIGTERM)
        return True
    except (ValueError, OSError):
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
        if os.path.exists(PID_FILE) and int(open(PID_FILE, encoding="utf-8").read().strip()) == os.getpid():
            os.remove(PID_FILE)
    except (ValueError, OSError):
        pass


class WifiPopoverWindow(Gtk.ApplicationWindow):
    def __init__(self, app: Gtk.Application):
        super().__init__(application=app)
        self.set_title("Wi-Fi")
        self.set_decorated(False)
        self._updating = False
        self._busy = False
        self._device = ""
        self._pw_ssid = ""

        cfg = load_settings()
        dark = bool(cfg.get("dark_mode", False))
        blur_off = bool(cfg.get("disable_blur", False))
        pal = accent_palette(cfg.get("accent_color", "#2080eb"))

        prov = Gtk.CssProvider()
        prov.load_from_string(build_css(dark, blur_off, pal))
        Gtk.StyleContext.add_provider_for_display(
            Gdk.Display.get_default(), prov, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION
        )

        if HAS_LAYER_SHELL and LayerShell.is_supported():
            LayerShell.init_for_window(self)
            LayerShell.set_namespace(self, "snowleopard-popover")
            LayerShell.set_layer(self, LayerShell.Layer.OVERLAY)
            LayerShell.set_anchor(self, LayerShell.Edge.TOP, True)
            LayerShell.set_anchor(self, LayerShell.Edge.RIGHT, True)
            LayerShell.set_anchor(self, LayerShell.Edge.BOTTOM, True)
            LayerShell.set_anchor(self, LayerShell.Edge.LEFT, True)
            LayerShell.set_margin(self, LayerShell.Edge.TOP, 31)
            LayerShell.set_exclusive_zone(self, -1)
            LayerShell.set_keyboard_mode(self, LayerShell.KeyboardMode.ON_DEMAND)
            mon = cursor_monitor()
            if mon is not None:
                LayerShell.set_monitor(self, mon)

        root = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)
        root.set_hexpand(True)
        root.set_vexpand(True)

        self.card = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        self.card.add_css_class("popover-card")
        self.card.set_size_request(310, -1)
        self.card.set_halign(Gtk.Align.END)
        self.card.set_valign(Gtk.Align.START)
        self.card.set_margin_top(6)
        self.card.set_margin_end(54)

        hdr = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        title = Gtk.Label(label="Wi-Fi", xalign=0)
        title.add_css_class("section-title")
        title.set_hexpand(True)
        hdr.append(title)

        self.scan_btn = Gtk.Button(label="Atualizar")
        self.scan_btn.add_css_class("scan-btn")
        self.scan_btn.connect("clicked", self._on_rescan)
        hdr.append(self.scan_btn)

        self.power_sw = Gtk.Switch()
        self.power_sw.set_valign(Gtk.Align.CENTER)
        self.power_sw.connect("state-set", self._on_power_toggled)
        hdr.append(self.power_sw)
        self.card.append(hdr)

        sep = Gtk.Separator(orientation=Gtk.Orientation.HORIZONTAL)
        sep.add_css_class("glass-sep")
        self.card.append(sep)

        sub = Gtk.Label(label="REDES", xalign=0)
        sub.add_css_class("section-subtitle")
        self.card.append(sub)

        # Caixa de senha inline (aparece ao clicar em rede protegida nova)
        self.pw_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        self.pw_lbl = Gtk.Label(label="", xalign=0)
        self.pw_lbl.add_css_class("device-meta")
        self.pw_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        self.pw_entry = Gtk.PasswordEntry()
        self.pw_entry.add_css_class("pw-entry")
        self.pw_entry.set_property("placeholder-text", "Senha do Wi-Fi")
        self.pw_entry.set_show_peek_icon(True)
        self.pw_entry.set_hexpand(True)
        self.pw_entry.connect("activate", lambda _e: self._submit_password())
        pw_btn = Gtk.Button(label="Conectar")
        pw_btn.add_css_class("connect-btn")
        pw_btn.connect("clicked", lambda _b: self._submit_password())
        self.pw_row.append(self.pw_entry)
        self.pw_row.append(pw_btn)
        self.pw_box.append(self.pw_lbl)
        self.pw_box.append(self.pw_row)
        self.pw_box.set_visible(False)
        self.card.append(self.pw_box)

        scroll = Gtk.ScrolledWindow()
        scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        scroll.set_propagate_natural_height(True)
        scroll.set_max_content_height(260)
        self.nets_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=3)
        scroll.set_child(self.nets_box)
        self.card.append(scroll)

        self.status_lbl = Gtk.Label(label="", xalign=0)
        self.status_lbl.add_css_class("status-msg")
        self.status_lbl.set_wrap(True)
        self.status_lbl.set_visible(False)
        self.card.append(self.status_lbl)

        sep2 = Gtk.Separator(orientation=Gtk.Orientation.HORIZONTAL)
        sep2.add_css_class("glass-sep")
        self.card.append(sep2)

        settings_btn = Gtk.Button()
        settings_btn.add_css_class("device-row")
        s_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)
        s_ico = Gtk.Label(label="󰒓")
        s_ico.add_css_class("device-icon-badge")
        s_lbl = Gtk.Label(label="Ajustes de Wi-Fi...", xalign=0)
        s_lbl.add_css_class("device-name")
        s_row.append(s_ico)
        s_row.append(s_lbl)
        settings_btn.set_child(s_row)
        settings_btn.connect("clicked", self._on_settings_clicked)
        self.card.append(settings_btn)

        root.append(self.card)
        self.set_child(root)

        click = Gtk.GestureClick()
        click.connect("pressed", self._on_backdrop_click)
        root.add_controller(click)

        key = Gtk.EventControllerKey()
        key.connect("key-pressed", self._on_key_pressed)
        self.add_controller(key)

        self.connect("close-request", self._on_close)
        self.refresh_async(rescan=False)

    def _on_close(self, _w) -> bool:
        cleanup_pid()
        return False

    def _on_key_pressed(self, _ctrl, kv, _kc, _st) -> bool:
        if kv == Gdk.KEY_Escape:
            self.close()
            return True
        return False

    def _on_backdrop_click(self, _g, _n, x, y) -> None:
        picked = self.pick(x, y, Gtk.PickFlags.DEFAULT)
        if picked is not self.card and (picked is None or not picked.is_ancestor(self.card)):
            self.close()

    def _set_status(self, msg: str, is_err: bool = False) -> None:
        self.status_lbl.set_label(msg)
        self.status_lbl.set_visible(bool(msg))
        if is_err:
            self.status_lbl.add_css_class("err")
        else:
            self.status_lbl.remove_css_class("err")

    def refresh_async(self, rescan: bool = False) -> None:
        def worker():
            st = fetch_wifi_state(rescan=rescan)
            GLib.idle_add(self._apply_state, st)

        threading.Thread(target=worker, daemon=True).start()

    def _apply_state(self, st: dict) -> bool:
        self._updating = True
        self._device = st.get("device", "")
        has_wifi = st["has_wifi"]
        enabled = st["enabled"]

        self.power_sw.set_sensitive(has_wifi and not self._busy)
        self.power_sw.set_active(enabled)
        self.scan_btn.set_sensitive(has_wifi and enabled and not self._busy)

        ch = self.nets_box.get_first_child()
        while ch is not None:
            nxt = ch.get_next_sibling()
            self.nets_box.remove(ch)
            ch = nxt

        if not has_wifi:
            lbl = Gtk.Label(label="Nenhum adaptador Wi-Fi encontrado.", xalign=0)
            lbl.add_css_class("empty-msg")
            self.nets_box.append(lbl)
        elif not enabled:
            lbl = Gtk.Label(label="Wi-Fi desativado.", xalign=0)
            lbl.add_css_class("empty-msg")
            self.nets_box.append(lbl)
        elif not st["networks"]:
            lbl = Gtk.Label(label="Nenhuma rede encontrada. Clique em Atualizar.", xalign=0)
            lbl.add_css_class("empty-msg")
            lbl.set_wrap(True)
            self.nets_box.append(lbl)
        else:
            for net in st["networks"]:
                self.nets_box.append(self._build_net_row(net))

        self._updating = False
        return False

    def _build_net_row(self, net: dict) -> Gtk.Button:
        btn = Gtk.Button()
        btn.add_css_class("device-row")
        if net["active"]:
            btn.add_css_class("active")

        row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)
        ico = Gtk.Label(label=signal_icon(net["signal"]))
        ico.add_css_class("device-icon-badge")
        if net["active"]:
            ico.add_css_class("active")
        row.append(ico)

        col = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=1)
        col.set_hexpand(True)
        nm = Gtk.Label(label=net["ssid"], xalign=0)
        nm.add_css_class("device-name")
        nm.set_ellipsize(Pango.EllipsizeMode.END)
        nm.set_max_width_chars(22)
        sec_txt = "Conectado" if net["active"] else (
            f"{net['signal']}% • {'Salva' if net['saved'] else ('Protegida' if net['security'] and net['security'] != '--' else 'Aberta')}"
        )
        meta = Gtk.Label(label=sec_txt, xalign=0)
        meta.add_css_class("device-meta")
        col.append(nm)
        col.append(meta)
        row.append(col)

        if net["active"]:
            chk = Gtk.Label(label="✓")
            chk.add_css_class("device-check")
            row.append(chk)
        elif net["security"] and net["security"] != "--":
            lk = Gtk.Label(label="󰌾")
            lk.add_css_class("device-meta")
            row.append(lk)

        btn.set_child(row)
        btn.connect("clicked", self._on_net_clicked, net)
        return btn

    def _on_power_toggled(self, _sw: Gtk.Switch, active: bool) -> bool:
        if self._updating:
            return False
        self._busy = True
        self.pw_box.set_visible(False)
        self._set_status("Ativando Wi-Fi..." if active else "Desativando Wi-Fi...")

        def worker():
            run_cmd(["nmcli", "radio", "wifi", "on" if active else "off"], timeout=5.0)
            signal_waybar()
            GLib.idle_add(self._finish_action, "", False)

        threading.Thread(target=worker, daemon=True).start()
        return False

    def _on_rescan(self, _btn: Gtk.Button) -> None:
        if self._busy:
            return
        self._busy = True
        self._set_status("Buscando redes...")

        def worker():
            st = fetch_wifi_state(rescan=True)
            GLib.idle_add(self._finish_rescan, st)

        threading.Thread(target=worker, daemon=True).start()

    def _finish_rescan(self, st: dict) -> bool:
        self._busy = False
        self._set_status("")
        self._apply_state(st)
        return False

    def _on_net_clicked(self, _btn: Gtk.Button, net: dict) -> None:
        if self._busy:
            return
        ssid = net["ssid"]
        if net["active"]:
            self._busy = True
            self.pw_box.set_visible(False)
            self._set_status(f"Desconectando de {ssid}...")

            def worker():
                rc, out = run_cmd(["nmcli", "device", "disconnect", self._device], timeout=8.0)
                signal_waybar()
                GLib.idle_add(self._finish_action, "" if rc == 0 else out, rc != 0)

            threading.Thread(target=worker, daemon=True).start()
            return

        needs_pw = bool(net["security"] and net["security"] != "--") and not net["saved"]
        if needs_pw:
            self._pw_ssid = ssid
            self.pw_lbl.set_label(f"Senha para \"{ssid}\":")
            self.pw_entry.set_text("")
            self.pw_box.set_visible(True)
            self.pw_entry.grab_focus()
            return

        self._connect_network(ssid, None)

    def _submit_password(self) -> None:
        pw = self.pw_entry.get_text()
        if not self._pw_ssid or not pw:
            return
        self.pw_box.set_visible(False)
        self._connect_network(self._pw_ssid, pw)

    def _connect_network(self, ssid: str, password: str | None) -> None:
        self._busy = True
        self._set_status(f"Conectando a {ssid}...")

        def worker():
            args = ["nmcli", "device", "wifi", "connect", ssid]
            if password:
                args.extend(["password", password])
            rc, out = run_cmd(args, timeout=15.0)
            signal_waybar()
            msg = "" if rc == 0 else f"Falha ao conectar: {out.splitlines()[-1] if out else 'erro'}"
            GLib.idle_add(self._finish_action, msg, rc != 0)

        threading.Thread(target=worker, daemon=True).start()

    def _finish_action(self, msg: str, is_err: bool) -> bool:
        self._busy = False
        self._set_status(msg, is_err)
        self.refresh_async(rescan=False)
        return False

    def _on_settings_clicked(self, _btn: Gtk.Button) -> None:
        self.close()
        subprocess.Popen(
            [os.path.expanduser("~/.local/bin/snowleopard-settings"), "--tab", "wifi"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
        )


class WifiPopoverApp(Gtk.Application):
    def __init__(self):
        super().__init__(application_id=APP_ID)

    def do_activate(self):
        win = WifiPopoverWindow(self)
        win.present()


def main() -> None:
    if toggle_existing_instance():
        return
    close_other_popovers("wifi")
    write_pid()
    signal.signal(signal.SIGTERM, lambda *_: (cleanup_pid(), sys.exit(0)))
    app = WifiPopoverApp()
    app.run([])
    cleanup_pid()


if __name__ == "__main__":
    main()
