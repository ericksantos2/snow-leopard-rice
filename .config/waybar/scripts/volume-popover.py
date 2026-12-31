#!/usr/bin/env python3
"""Snow Leopard Modernized — macOS-style Volume & Audio Output Popover (GTK4 LayerShell)."""

import ctypes
import glob
import json
import os
import re
import signal
import socket
import struct
import subprocess
import sys

try:
    ctypes.CDLL("libgtk4-layer-shell.so.0")
except OSError:
    try:
        ctypes.CDLL("libgtk4-layer-shell.so")
    except OSError:
        pass

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
from gi.repository import Gdk, Gtk, Pango

try:
    gi.require_version("Gtk4LayerShell", "1.0")
    from gi.repository import Gtk4LayerShell as LayerShell

    HAS_LAYER_SHELL = True
except (ValueError, ImportError):
    LayerShell = None
    HAS_LAYER_SHELL = False

APP_ID = "com.snowleopard.audiopopover"
PID_FILE = os.path.join(
    os.environ.get("XDG_RUNTIME_DIR", "/tmp"), "snowleopard-volume-popover.pid"
)

CSS = """
window {
    background: transparent;
    color: #181c24;
    font-family: "Inter", "SF Pro Text", "Adwaita Sans", "JetBrainsMono Nerd Font Propo", sans-serif;
    font-size: 13px;
}

.popover-card {
    background: linear-gradient(
        to bottom,
        rgba(246, 248, 252, 0.64) 0%,
        rgba(238, 242, 248, 0.58) 100%
    );
    backdrop-filter: blur(26px);
    border-radius: 14px;
    border: 1px solid rgba(255, 255, 255, 0.68);
    box-shadow:
        0 8px 24px rgba(0, 0, 0, 0.18),
        inset 0 1px 0 rgba(255, 255, 255, 0.72);
    padding: 14px 16px 14px 16px;
}

.section-title {
    font-size: 13px;
    font-weight: 700;
    color: #181c24;
}

.section-subtitle {
    font-size: 11px;
    font-weight: 700;
    color: #5b6678;
    letter-spacing: 0.5px;
    margin-top: 2px;
    margin-bottom: 4px;
}

.vol-percent {
    font-size: 12px;
    font-weight: 600;
    color: #4b5565;
    margin-right: 4px;
}

.mute-btn {
    min-width: 28px;
    min-height: 28px;
    padding: 0;
    border-radius: 99px;
    background: rgba(30, 42, 60, 0.08);
    background-image: none;
    box-shadow: none;
    color: #1f2530;
    border: 1px solid rgba(30, 42, 60, 0.10);
    font-family: "JetBrainsMono Nerd Font Propo", "JetBrainsMono Nerd Font", sans-serif;
    font-size: 16px;
    transition: all 140ms ease;
}

.mute-btn:hover {
    background: rgba(30, 42, 60, 0.14);
}

.mute-btn.muted {
    background: linear-gradient(to bottom, #ff7b72, #e5484d);
    color: #ffffff;
    border-color: rgba(160, 30, 35, 0.45);
}

scale.aqua-slider {
    padding: 8px 0 6px 0;
}

scale.aqua-slider trough {
    min-height: 8px;
    border-radius: 99px;
    background: rgba(0, 0, 0, 0.10);
    box-shadow: none;
    border: 1px solid rgba(25, 36, 52, 0.10);
}

scale.aqua-slider highlight {
    min-height: 8px;
    border-radius: 99px;
    background: linear-gradient(
        to bottom,
        #73c8ff 0%,
        #3a9af7 48%,
        #1f7fe9 52%,
        #52adfc 100%
    );
    box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.55);
}

scale.aqua-slider.muted highlight {
    background: linear-gradient(to bottom, #a9b2bf, #8892a1);
}

scale.aqua-slider slider {
    min-width: 18px;
    min-height: 18px;
    margin: -6px 0;
    border-radius: 99px;
    background: linear-gradient(to bottom, #ffffff 0%, #e5ebf3 100%);
    border: 1px solid rgba(25, 38, 56, 0.28);
    box-shadow: 0 0.5px 2px rgba(0, 0, 0, 0.25);
}

separator.glass-sep {
    background: rgba(25, 38, 56, 0.12);
    min-height: 1px;
    margin: 8px 0 8px 0;
}

button.device-row {
    background: transparent;
    background-image: none;
    box-shadow: none;
    border: 1px solid transparent;
    border-radius: 9px;
    padding: 7px 9px;
    margin: 2px 0;
    color: #181c24;
    transition: all 130ms ease;
}

button.device-row:hover {
    background: rgba(255, 255, 255, 0.62);
    border-color: rgba(25, 38, 56, 0.10);
}

button.device-row.active {
    background: rgba(255, 255, 255, 0.72);
    border-color: rgba(32, 128, 235, 0.25);
    box-shadow: 0 1px 2px rgba(0, 0, 0, 0.05);
}

.device-icon-badge {
    min-width: 28px;
    min-height: 28px;
    border-radius: 99px;
    background: rgba(25, 38, 56, 0.10);
    color: #2c3545;
    font-family: "JetBrainsMono Nerd Font Propo", "JetBrainsMono Nerd Font", sans-serif;
    font-size: 16px;
}

.device-icon-badge.active {
    background: linear-gradient(
        to bottom,
        #6bc2ff 0%,
        #3898f6 48%,
        #2080eb 52%,
        #4caafa 100%
    );
    color: #ffffff;
    box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.50), 0 1px 2px rgba(20, 88, 175, 0.30);
}

.device-name {
    font-size: 12.5px;
    font-weight: 500;
    color: #1a202a;
}

.device-name.active {
    font-weight: 600;
    color: #10151e;
}

.device-check {
    font-size: 13px;
    font-weight: 700;
    color: #1f7fe9;
}

scrollbar, scrollbar trough {
    background: transparent;
    border: none;
    box-shadow: none;
}
scrollbar slider {
    background: rgba(40, 48, 61, 0.26);
    border-radius: 999px;
    min-width: 6px;
    min-height: 28px;
    margin: 2px;
}
scrollbar slider:hover {
    background: rgba(40, 48, 61, 0.46);
    min-width: 7px;
}
"""

CSS_DARK_OVERRIDES = """
window { color: #f0f0f0; }
.popover-card {
    background: linear-gradient(to bottom, rgba(38, 38, 38, 0.80) 0%, rgba(24, 24, 24, 0.78) 100%);
    border: 1px solid rgba(255, 255, 255, 0.16);
    box-shadow:
        0 16px 38px rgba(0, 0, 0, 0.52),
        inset 0 1px 0 rgba(255, 255, 255, 0.12);
}
.section-title { color: #f2f2f2; }
.section-subtitle { color: rgba(255, 255, 255, 0.58); }
.vol-percent { color: rgba(255, 255, 255, 0.72); }
.mute-btn {
    background: rgba(255, 255, 255, 0.10);
    color: #f0f0f0;
    border: 1px solid rgba(255, 255, 255, 0.12);
}
.mute-btn:hover { background: rgba(255, 255, 255, 0.18); }
scale.aqua-slider trough {
    background: rgba(255, 255, 255, 0.14);
    border: 1px solid rgba(255, 255, 255, 0.10);
}
separator.glass-sep { background: rgba(255, 255, 255, 0.12); }
button.device-row { color: #f0f0f0; }
button.device-row:hover {
    background: rgba(255, 255, 255, 0.10);
    border-color: rgba(255, 255, 255, 0.12);
}
button.device-row.active {
    background: rgba(66, 152, 245, 0.20);
    border-color: rgba(84, 174, 251, 0.40);
}
.device-icon-badge {
    background: rgba(255, 255, 255, 0.12);
    color: #dcdcdc;
}
.device-name { color: #e0e0e0; }
.device-name.active { color: #ffffff; }
.device-check { color: #5eb5ff; }
.mixer-app-name { color: #e0e0e0; }
.mixer-app-name.playing { color: #ffffff; }
.mixer-mute-btn {
    background: rgba(255, 255, 255, 0.08);
    color: #e0e0e0;
    border: 1px solid rgba(255, 255, 255, 0.10);
}
.mixer-mute-btn:hover { background: rgba(255, 255, 255, 0.16); }
scrollbar slider { background: rgba(255, 255, 255, 0.22); }
scrollbar slider:hover { background: rgba(255, 255, 255, 0.38); }
"""

CSS_MIXER_EXTRA = """
.mixer-row {
    padding: 4px 2px 6px 2px;
}
.mixer-app-name {
    font-size: 12px;
    font-weight: 500;
    color: #242c38;
}
.mixer-app-name.playing {
    font-weight: 600;
    color: #0f1724;
}
.mixer-dot {
    font-size: 8px;
    color: #1f7fe9;
}
.mixer-mute-btn {
    background: rgba(0, 0, 0, 0.05);
    background-image: none;
    box-shadow: none;
    border: 1px solid rgba(0, 0, 0, 0.08);
    border-radius: 99px;
    min-width: 24px;
    min-height: 24px;
    padding: 0;
    font-size: 12px;
    color: #2b3442;
}
.mixer-mute-btn:hover { background: rgba(0, 0, 0, 0.10); }
.mixer-mute-btn.muted { color: #d94646; }
scale.mixer-slider {
    min-height: 16px;
    padding: 0;
}
scale.mixer-slider trough { min-height: 4px; }
scale.mixer-slider slider { min-width: 13px; min-height: 13px; margin: -5px 0; }
"""

APP_VOL_CACHE = os.path.expanduser("~/.cache/snowleopard-app-volumes.json")

KEY_ALIASES = {
    "zen-bin": "zen",
    "zen-alpha": "zen",
    "zen browser": "zen",
    "firefox-esr": "firefox",
    "firefox-bin": "firefox",
    "mozilla firefox": "firefox",
    "google-chrome": "chrome",
    "chrome": "chrome",
    "chromium-browser": "chromium",
    "antigravity": "antigravity",
    "discord": "discord",
    "vesktop": "vesktop",
    "spotify": "spotify",
    "vlc": "vlc",
    "mpv": "mpv",
}

FRIENDLY_NAMES = {
    "zen": "Zen Browser",
    "firefox": "Firefox",
    "chrome": "Google Chrome",
    "chromium": "Chromium",
    "antigravity": "Antigravity",
    "spotify": "Spotify",
    "discord": "Discord",
    "vesktop": "Vesktop",
    "vlc": "VLC",
    "mpv": "MPV",
    "kitty": "Kitty",
    "thunar": "Thunar",
    "nemo": "Nemo",
    "pengvin": "PengVIn",
}

IGNORED_MIXER_APPS = {
    "dock",
    "audiopopover",
    "archmenu",
    "appmenu",
    "calendarpopover",
    "screenshotbar",
    "downloadsfan",
    "launchpad",
    "desktop",
    "missioncontrol",
    "settings",
    "waybar",
    "handy",
    "webkitwebprocess",
    "xdg-desktop-portal-gtk",
}


def normalize_app_key(raw: str) -> str:
    s = (raw or "").strip().lower()
    if not s:
        return ""
    if s in KEY_ALIASES:
        return KEY_ALIASES[s]
    s = re.sub(r"(\.bin|-bin|\.exe|\.appimage|-audio|_audio|-playback)$", "", s)
    if s in KEY_ALIASES:
        return KEY_ALIASES[s]
    if "." in s and not s.startswith("."):
        s = s.split(".")[-1]
    s = re.sub(r"[^a-z0-9]+", "-", s).strip("-")
    return KEY_ALIASES.get(s, s)


def load_app_vol_cache() -> dict:
    try:
        with open(APP_VOL_CACHE, "r", encoding="utf-8") as f:
            data = json.load(f)
            if isinstance(data, dict):
                return data
    except (OSError, json.JSONDecodeError):
        pass
    return {}


def save_app_vol_cache(data: dict) -> None:
    try:
        os.makedirs(os.path.dirname(APP_VOL_CACHE), exist_ok=True)
        tmp = APP_VOL_CACHE + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(data, f, indent=2, ensure_ascii=False)
        os.replace(tmp, APP_VOL_CACHE)
    except OSError:
        pass


def get_open_wayfire_apps() -> dict[str, str]:
    apps: dict[str, str] = {}
    sock_path = os.environ.get("WAYFIRE_SOCKET")
    if not sock_path:
        cands = sorted(glob.glob(f"/run/user/{os.getuid()}/wayfire-*.socket"))
        sock_path = cands[0] if cands else ""
    if not sock_path:
        return apps
    try:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(0.4)
        s.connect(sock_path)
        payload = json.dumps({"method": "window-rules/list-views"}).encode("utf-8")
        s.sendall(struct.pack("<I", len(payload)) + payload)
        raw_len = s.recv(4)
        if len(raw_len) < 4:
            s.close()
            return apps
        n = struct.unpack("<I", raw_len)[0]
        buf = b""
        while len(buf) < n:
            chunk = s.recv(n - len(buf))
            if not chunk:
                break
            buf += chunk
        s.close()
        views = json.loads(buf.decode("utf-8"))
        if isinstance(views, list):
            for v in views:
                if not v.get("mapped") or v.get("type") != "toplevel":
                    continue
                if v.get("layer", "workspace") != "workspace":
                    continue
                app_id = (v.get("app-id") or "").strip()
                if not app_id:
                    continue
                key = normalize_app_key(app_id)
                if not key or key in IGNORED_MIXER_APPS or app_id.lower().startswith("com.snowleopard."):
                    continue
                if key not in apps:
                    apps[key] = FRIENDLY_NAMES.get(key, app_id.split(".")[-1].replace("-", " ").title())
    except Exception:
        pass
    return apps


def get_mixer_entries() -> list[dict]:
    cache = load_app_vol_cache()
    cache_dirty = False
    active_by_key: dict[str, dict] = {}

    raw = run_cmd(["pactl", "--format=json", "list", "sink-inputs"])
    if raw:
        try:
            for inp in json.loads(raw):
                idx = str(inp.get("index", ""))
                if not idx:
                    continue
                props = inp.get("properties") or {}
                app_name = (props.get("application.name") or "").strip()
                binary = (props.get("application.process.binary") or "").strip()
                node_name = (props.get("node.name") or "").strip()
                media_name = (props.get("media.name") or "").strip()
                key = (
                    normalize_app_key(binary)
                    or normalize_app_key(app_name)
                    or normalize_app_key(node_name)
                    or normalize_app_key(media_name)
                )
                if not key or key in IGNORED_MIXER_APPS:
                    continue
                vol = 100
                vmap = inp.get("volume") or {}
                if isinstance(vmap, dict):
                    for ch in vmap.values():
                        if isinstance(ch, dict):
                            ps = str(ch.get("value_percent", "")).strip().rstrip("%")
                            if ps.isdigit():
                                vol = max(0, min(100, int(ps)))
                                break
                mute = bool(inp.get("mute", False))
                display = FRIENDLY_NAMES.get(key, app_name or key.title())
                if key not in active_by_key:
                    active_by_key[key] = {
                        "key": key,
                        "name": display,
                        "volume": vol,
                        "mute": mute,
                        "indices": [idx],
                        "playing": True,
                    }
                else:
                    active_by_key[key]["indices"].append(idx)
                if cache.get(key, {}).get("volume") != vol or cache.get(key, {}).get("mute") != mute:
                    cache[key] = {"name": display, "volume": vol, "mute": mute}
                    cache_dirty = True
        except json.JSONDecodeError:
            pass

    if cache_dirty:
        save_app_vol_cache(cache)

    entries: list[dict] = list(active_by_key.values())
    open_apps = get_open_wayfire_apps()
    for key, display in open_apps.items():
        if key in active_by_key:
            continue
        saved = cache.get(key) or {}
        entries.append(
            {
                "key": key,
                "name": saved.get("name") or display,
                "volume": int(saved.get("volume", 100)),
                "mute": bool(saved.get("mute", False)),
                "indices": [],
                "playing": False,
            }
        )
    return entries


def disable_scale_scroll(scale: Gtk.Scale) -> None:
    """Remove o controlador de scroll interno do GtkScale para o scroll ir ao container pai."""
    ctrls = scale.observe_controllers()
    to_remove = []
    for i in range(ctrls.get_n_items()):
        c = ctrls.get_item(i)
        if isinstance(c, Gtk.EventControllerScroll):
            to_remove.append(c)
    for c in to_remove:
        scale.remove_controller(c)


def get_mic_status() -> tuple[int, bool]:
    vol = 100
    muted = False
    raw_v = run_cmd(["pactl", "get-source-volume", "@DEFAULT_SOURCE@"])
    m = re.search(r"(\d+)%", raw_v)
    if m:
        vol = max(0, min(100, int(m.group(1))))
    raw_m = run_cmd(["pactl", "get-source-mute", "@DEFAULT_SOURCE@"]).lower()
    if "yes" in raw_m:
        muted = True
    return vol, muted


def load_sl_settings() -> dict:
    try:
        with open(
            os.path.expanduser("~/.config/snowleopard/settings.json"),
            "r",
            encoding="utf-8",
        ) as f:
            return json.load(f)
    except (OSError, json.JSONDecodeError):
        return {}


def is_dark_mode() -> bool:
    return bool(load_sl_settings().get("dark_mode", False))


def is_mixer_enabled() -> bool:
    return bool(load_sl_settings().get("show_volume_mixer", True))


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


def run_cmd(args: list[str]) -> str:
    res = subprocess.run(args, capture_output=True, text=True, check=False)
    return res.stdout.strip()


def get_sinks() -> tuple[str, list[dict]]:
    default_sink = run_cmd(["pactl", "get-default-sink"])
    raw = run_cmd(["pactl", "--format=json", "list", "sinks"])
    if not raw:
        return default_sink, []
    try:
        sinks = json.loads(raw)
    except json.JSONDecodeError:
        return default_sink, []

    result = []
    for s in sinks:
        vols = list(s.get("volume", {}).values())
        pct = 0
        if vols:
            m = re.search(r"(\d+)%", str(vols[0].get("value_percent", "0%")))
            if m:
                pct = int(m.group(1))
        result.append(
            {
                "name": s.get("name", ""),
                "description": s.get("description") or s.get("name", "Saída"),
                "mute": bool(s.get("mute", False)),
                "volume": min(max(pct, 0), 100),
            }
        )
    return default_sink, result


def prettify_name(desc: str) -> str:
    cleaned = desc
    for suffix in (" Analog Stereo", " Digital Stereo", " Audio Controller"):
        cleaned = cleaned.replace(suffix, "")
    cleaned = re.sub(r"\s+", " ", cleaned).strip()
    return cleaned or desc


def icon_for_device(desc: str, name: str) -> str:
    text = f"{desc} {name}".lower()
    if any(k in text for k in ("headset", "headphone", "earbud", "airpod", "bluetooth", "bluez")):
        return "󰋋"
    if any(k in text for k in ("hdmi", "displayport", "dp", "monitor", "navi", "nvidia")):
        return "󰍹"
    return "󰓃"


def speaker_icon(vol: int, muted: bool) -> str:
    if muted or vol == 0:
        return "󰖁"
    if vol < 35:
        return "󰕿"
    if vol < 70:
        return "󰖀"
    return "󰕾"



def cursor_monitor():
    """Return (Gdk.Monitor|None, out_x, out_w, cursor_x) for the output under the cursor, or None."""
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


class AudioPopoverWindow(Gtk.ApplicationWindow):
    def __init__(self, app: Gtk.Application):
        super().__init__(application=app, title="Som")
        self.set_decorated(False)
        self.set_resizable(True)

        self._updating_ui = False
        self._default_sink = ""
        self._sinks: list[dict] = []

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
            # Leave Waybar (top 30px) uncovered so clicking the icon again toggles closed
            LayerShell.set_margin(self, LayerShell.Edge.TOP, 30)
            LayerShell.set_exclusive_zone(self, -1)
            LayerShell.set_keyboard_mode(self, LayerShell.KeyboardMode.EXCLUSIVE)

        # Esc closes popover
        key_ctrl = Gtk.EventControllerKey()
        key_ctrl.connect("key-pressed", self._on_key_pressed)
        self.add_controller(key_ctrl)

        # Transparent backdrop catches outside clicks (hovering out NEVER closes!)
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
        self.card.set_margin_end(16)
        backdrop.append(self.card)

        click_ctrl = Gtk.GestureClick.new()
        click_ctrl.set_button(0)
        click_ctrl.connect("pressed", self._on_backdrop_click)
        self.add_controller(click_ctrl)

        # Header
        header = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
        title_lbl = Gtk.Label(label="Som", xalign=0)
        title_lbl.add_css_class("section-title")
        title_lbl.set_hexpand(True)
        header.append(title_lbl)

        self.pct_label = Gtk.Label(label="0%")
        self.pct_label.add_css_class("vol-percent")
        header.append(self.pct_label)

        self.mute_btn = Gtk.Button(label="󰕾")
        self.mute_btn.add_css_class("mute-btn")
        self.mute_btn.connect("clicked", self._on_mute_clicked)
        header.append(self.mute_btn)

        self.card.append(header)

        # Glossy Aqua Volume Slider
        self.adj = Gtk.Adjustment(value=50, lower=0, upper=100, step_increment=2, page_increment=5)
        self.slider = Gtk.Scale(orientation=Gtk.Orientation.HORIZONTAL, adjustment=self.adj)
        self.slider.set_draw_value(False)
        self.slider.set_hexpand(True)
        self.slider.add_css_class("aqua-slider")
        disable_scale_scroll(self.slider)
        self.slider.connect("value-changed", self._on_slider_changed)
        self.card.append(self.slider)

        # Microphone Volume Slider
        mic_hdr = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        mic_hdr.set_valign(Gtk.Align.CENTER)
        mic_hdr.set_margin_top(6)
        mic_title = Gtk.Label(label="Microfone", xalign=0)
        mic_title.add_css_class("section-title")
        mic_title.set_hexpand(True)
        mic_hdr.append(mic_title)

        self.mic_pct_label = Gtk.Label(label="100%")
        self.mic_pct_label.add_css_class("vol-percent")
        mic_hdr.append(self.mic_pct_label)

        self.mic_mute_btn = Gtk.Button(label="󰍬")
        self.mic_mute_btn.add_css_class("mute-btn")
        self.mic_mute_btn.connect("clicked", self._on_mic_mute_clicked)
        mic_hdr.append(self.mic_mute_btn)
        self.card.append(mic_hdr)

        self.mic_adj = Gtk.Adjustment(value=100, lower=0, upper=100, step_increment=2, page_increment=5)
        self.mic_slider = Gtk.Scale(orientation=Gtk.Orientation.HORIZONTAL, adjustment=self.mic_adj)
        self.mic_slider.set_draw_value(False)
        self.mic_slider.set_hexpand(True)
        self.mic_slider.add_css_class("aqua-slider")
        disable_scale_scroll(self.mic_slider)
        self.mic_slider.connect("value-changed", self._on_mic_slider_changed)
        self.card.append(self.mic_slider)

        sep = Gtk.Separator(orientation=Gtk.Orientation.HORIZONTAL)
        sep.add_css_class("glass-sep")
        self.card.append(sep)

        out_lbl = Gtk.Label(label="SAÍDA", xalign=0)
        out_lbl.add_css_class("section-subtitle")
        self.card.append(out_lbl)

        self.devices_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
        self.card.append(self.devices_box)

        self._mixer_enabled = is_mixer_enabled()
        self.mixer_box = None
        if self._mixer_enabled:
            sep_mix = Gtk.Separator(orientation=Gtk.Orientation.HORIZONTAL)
            sep_mix.add_css_class("glass-sep")
            self.card.append(sep_mix)

            mix_lbl = Gtk.Label(label="APLICATIVOS", xalign=0)
            mix_lbl.add_css_class("section-subtitle")
            self.card.append(mix_lbl)

            mix_scroll = Gtk.ScrolledWindow()
            mix_scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
            mix_scroll.set_propagate_natural_height(True)
            mix_scroll.set_max_content_height(210)
            self.mixer_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
            mix_scroll.set_child(self.mixer_box)
            self.card.append(mix_scroll)

        sep2 = Gtk.Separator(orientation=Gtk.Orientation.HORIZONTAL)
        sep2.add_css_class("glass-sep")
        self.card.append(sep2)

        settings_btn = Gtk.Button()
        settings_btn.add_css_class("device-row")
        s_row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)
        s_row.set_valign(Gtk.Align.CENTER)
        s_ico = Gtk.Label(label="󰒓")
        s_ico.add_css_class("device-icon-badge")
        s_ico.set_halign(Gtk.Align.CENTER)
        s_ico.set_valign(Gtk.Align.CENTER)
        s_lbl = Gtk.Label(label="Ajustes de Som...", xalign=0)
        s_lbl.add_css_class("device-name")
        s_lbl.set_hexpand(True)
        s_row.append(s_ico)
        s_row.append(s_lbl)
        settings_btn.set_child(s_row)
        settings_btn.connect("clicked", self._on_sound_settings_clicked)
        self.card.append(settings_btn)

        self.refresh()

    def _on_backdrop_click(self, _gesture, _n_press, x, y) -> None:
        picked = self.pick(x, y, Gtk.PickFlags.DEFAULT)
        inside = (picked is self.card) or (picked is not None and picked.is_ancestor(self.card))
        if not inside:
            self.close()

    def _on_key_pressed(self, _ctrl, keyval, _keycode, _state) -> bool:
        if keyval == Gdk.KEY_Escape:
            self.close()
            return True
        return False

    def refresh(self) -> None:
        self._updating_ui = True
        try:
            self._default_sink, self._sinks = get_sinks()
            active = next(
                (s for s in self._sinks if s["name"] == self._default_sink),
                self._sinks[0] if self._sinks else None,
            )

            if active:
                vol = active["volume"]
                muted = active["mute"]
                self.adj.set_value(vol)
                self.pct_label.set_label("Mudo" if muted else f"{vol}%")
                self.mute_btn.set_label(speaker_icon(vol, muted))
                if muted:
                    self.mute_btn.add_css_class("muted")
                    self.slider.add_css_class("muted")
                else:
                    self.mute_btn.remove_css_class("muted")
                    self.slider.remove_css_class("muted")

            mic_vol, mic_muted = get_mic_status()
            self.mic_adj.set_value(mic_vol)
            self.mic_pct_label.set_label("Mudo" if mic_muted else f"{mic_vol}%")
            self.mic_mute_btn.set_label("󰍭" if mic_muted else "󰍬")
            if mic_muted:
                self.mic_mute_btn.add_css_class("muted")
                self.mic_slider.add_css_class("muted")
            else:
                self.mic_mute_btn.remove_css_class("muted")
                self.mic_slider.remove_css_class("muted")

            child = self.devices_box.get_first_child()
            while child is not None:
                nxt = child.get_next_sibling()
                self.devices_box.remove(child)
                child = nxt

            for sink in self._sinks:
                is_active = sink["name"] == self._default_sink
                btn = Gtk.Button()
                btn.add_css_class("device-row")
                if is_active:
                    btn.add_css_class("active")

                row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=10)
                row.set_valign(Gtk.Align.CENTER)

                badge = Gtk.Label(label=icon_for_device(sink["description"], sink["name"]))
                badge.add_css_class("device-icon-badge")
                if is_active:
                    badge.add_css_class("active")
                badge.set_halign(Gtk.Align.CENTER)
                badge.set_valign(Gtk.Align.CENTER)
                row.append(badge)

                name_lbl = Gtk.Label(label=prettify_name(sink["description"]), xalign=0)
                name_lbl.add_css_class("device-name")
                if is_active:
                    name_lbl.add_css_class("active")
                name_lbl.set_hexpand(True)
                name_lbl.set_ellipsize(Pango.EllipsizeMode.END)
                name_lbl.set_max_width_chars(28)
                row.append(name_lbl)

                if is_active:
                    chk = Gtk.Label(label="✓")
                    chk.add_css_class("device-check")
                    row.append(chk)

                btn.set_child(row)
                btn.connect("clicked", self._on_device_clicked, sink["name"])
                self.devices_box.append(btn)

            if self._mixer_enabled and self.mixer_box is not None:
                self._refresh_mixer()
        finally:
            self._updating_ui = False

    def _refresh_mixer(self) -> None:
        assert self.mixer_box is not None
        child = self.mixer_box.get_first_child()
        while child is not None:
            nxt = child.get_next_sibling()
            self.mixer_box.remove(child)
            child = nxt

        entries = get_mixer_entries()
        if not entries:
            empty = Gtk.Label(label="Nenhum aplicativo aberto", xalign=0)
            empty.add_css_class("vol-percent")
            self.mixer_box.append(empty)
            return

        for entry in entries:
            item = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)
            item.add_css_class("mixer-row")

            top = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=6)
            top.set_valign(Gtk.Align.CENTER)

            if entry["playing"]:
                dot = Gtk.Label(label="●")
                dot.add_css_class("mixer-dot")
                top.append(dot)

            name_lbl = Gtk.Label(label=entry["name"], xalign=0)
            name_lbl.add_css_class("mixer-app-name")
            if entry["playing"]:
                name_lbl.add_css_class("playing")
            name_lbl.set_hexpand(True)
            name_lbl.set_ellipsize(Pango.EllipsizeMode.END)
            name_lbl.set_max_width_chars(22)
            top.append(name_lbl)

            pct_lbl = Gtk.Label(label="Mudo" if entry["mute"] else f"{entry['volume']}%")
            pct_lbl.add_css_class("vol-percent")
            top.append(pct_lbl)

            mbtn = Gtk.Button(label=speaker_icon(entry["volume"], entry["mute"]))
            mbtn.add_css_class("mixer-mute-btn")
            if entry["mute"]:
                mbtn.add_css_class("muted")
            top.append(mbtn)
            item.append(top)

            adj = Gtk.Adjustment(value=entry["volume"], lower=0, upper=100, step_increment=2, page_increment=5)
            sc = Gtk.Scale(orientation=Gtk.Orientation.HORIZONTAL, adjustment=adj)
            sc.set_draw_value(False)
            sc.set_hexpand(True)
            sc.add_css_class("aqua-slider")
            sc.add_css_class("mixer-slider")
            disable_scale_scroll(sc)
            if entry["mute"]:
                sc.add_css_class("muted")
            item.append(sc)

            state = {"key": entry["key"], "name": entry["name"], "vol": entry["volume"], "mute": entry["mute"]}

            def apply_app_audio(st: dict) -> None:
                cache = load_app_vol_cache()
                cache[st["key"]] = {"name": st["name"], "volume": st["vol"], "mute": st["mute"]}
                save_app_vol_cache(cache)
                raw = run_cmd(["pactl", "--format=json", "list", "sink-inputs"])
                if not raw:
                    return
                try:
                    for inp in json.loads(raw):
                        idx = str(inp.get("index", ""))
                        if not idx:
                            continue
                        props = inp.get("properties") or {}
                        k1 = normalize_app_key(props.get("application.process.binary") or "")
                        k2 = normalize_app_key(props.get("application.name") or "")
                        k3 = normalize_app_key(props.get("node.name") or "")
                        k4 = normalize_app_key(props.get("media.name") or "")
                        if st["key"] in (k1, k2, k3, k4):
                            subprocess.Popen(
                                ["pactl", "set-sink-input-mute", idx, "1" if st["mute"] else "0"],
                                stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL,
                            )
                            subprocess.Popen(
                                ["pactl", "set-sink-input-volume", idx, f"{st['vol']}%"],
                                stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL,
                            )
                except json.JSONDecodeError:
                    pass

            def on_app_slider(scale_w, st=state, pl=pct_lbl, mb=mbtn):
                if self._updating_ui:
                    return
                v = int(round(scale_w.get_value()))
                st["vol"] = v
                st["mute"] = False
                pl.set_label(f"{v}%")
                mb.set_label(speaker_icon(v, False))
                mb.remove_css_class("muted")
                scale_w.remove_css_class("muted")
                apply_app_audio(st)

            def on_app_mute(_b, st=state, pl=pct_lbl, mb=mbtn, sc_w=sc):
                st["mute"] = not st["mute"]
                pl.set_label("Mudo" if st["mute"] else f"{st['vol']}%")
                mb.set_label(speaker_icon(st["vol"], st["mute"]))
                if st["mute"]:
                    mb.add_css_class("muted")
                    sc_w.add_css_class("muted")
                else:
                    mb.remove_css_class("muted")
                    sc_w.remove_css_class("muted")
                apply_app_audio(st)

            sc.connect("value-changed", on_app_slider)
            mbtn.connect("clicked", on_app_mute)
            self.mixer_box.append(item)

    def _on_slider_changed(self, scale: Gtk.Scale) -> None:
        if self._updating_ui:
            return
        val = int(round(scale.get_value()))
        subprocess.Popen(
            ["pactl", "set-sink-mute", "@DEFAULT_SINK@", "0"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        subprocess.Popen(
            ["pactl", "set-sink-volume", "@DEFAULT_SINK@", f"{val}%"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        self.pct_label.set_label(f"{val}%")
        self.mute_btn.set_label(speaker_icon(val, False))
        self.mute_btn.remove_css_class("muted")
        self.slider.remove_css_class("muted")

    def _on_mute_clicked(self, _btn: Gtk.Button) -> None:
        subprocess.run(
            ["pactl", "set-sink-mute", "@DEFAULT_SINK@", "toggle"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
        self.refresh()

    def _on_mic_slider_changed(self, scale: Gtk.Scale) -> None:
        if self._updating_ui:
            return
        val = int(round(scale.get_value()))
        subprocess.Popen(
            ["pactl", "set-source-mute", "@DEFAULT_SOURCE@", "0"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        subprocess.Popen(
            ["pactl", "set-source-volume", "@DEFAULT_SOURCE@", f"{val}%"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        self.mic_pct_label.set_label(f"{val}%")
        self.mic_mute_btn.set_label("󰍬")
        self.mic_mute_btn.remove_css_class("muted")
        self.mic_slider.remove_css_class("muted")

    def _on_mic_mute_clicked(self, _btn: Gtk.Button) -> None:
        subprocess.run(
            ["pactl", "set-source-mute", "@DEFAULT_SOURCE@", "toggle"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
        self.refresh()

    def _on_sound_settings_clicked(self, _btn: Gtk.Button) -> None:
        self.close()
        subprocess.Popen(
            [os.path.expanduser("~/.local/bin/snowleopard-settings"), "--tab", "sound"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
        )

    def _on_device_clicked(self, _btn: Gtk.Button, sink_name: str) -> None:
        subprocess.run(
            ["pactl", "set-default-sink", sink_name],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
        raw_inputs = run_cmd(["pactl", "--format=json", "list", "sink-inputs"])
        if raw_inputs:
            try:
                for inp in json.loads(raw_inputs):
                    idx = str(inp.get("index", ""))
                    if idx:
                        subprocess.run(
                            ["pactl", "move-sink-input", idx, sink_name],
                            stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL,
                            check=False,
                        )
            except json.JSONDecodeError:
                pass
        self.refresh()


class AudioPopoverApp(Gtk.Application):
    def __init__(self):
        super().__init__(application_id=APP_ID)

    def do_activate(self):
        cfg = load_sl_settings()
        dark = bool(cfg.get("dark_mode", False))
        blur_off = (cfg.get("blur_mode", "static") == "off")
        provider = Gtk.CssProvider()
        css_text = CSS + CSS_MIXER_EXTRA + (CSS_DARK_OVERRIDES if dark else "")
        if dark:
            bg = "linear-gradient(to bottom, #2c2c2c 0%, #202020 100%)" if blur_off else "linear-gradient(to bottom, rgba(44, 44, 44, 0.72) 0%, rgba(30, 30, 30, 0.68) 100%)"
            css_text += f"\n.popover-card {{ background: {bg}; border: 1px solid rgba(255, 255, 255, 0.14); }}\n"
        elif blur_off:
            css_text += "\n.popover-card { background: linear-gradient(to bottom, #f7f7f9 0%, #eceef2 100%); border: 1px solid rgba(0, 0, 0, 0.14); }\n"
        provider.load_from_data(css_text.encode("utf-8"))
        Gtk.StyleContext.add_provider_for_display(
            Gdk.Display.get_default(),
            provider,
            Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION,
        )
        win = AudioPopoverWindow(self)
        win.present()


def main() -> None:
    if toggle_existing_instance():
        return

    sys.path.insert(0, os.path.expanduser("~/.config/snowleopard"))
    from theme_lib import close_other_popovers
    close_other_popovers("volume")

    write_pid()

    def handle_sig(_signum, _frame):
        cleanup_pid()
        sys.exit(0)

    signal.signal(signal.SIGTERM, handle_sig)
    signal.signal(signal.SIGINT, handle_sig)

    try:
        app = AudioPopoverApp()
        app.run(None)
    finally:
        cleanup_pid()


if __name__ == "__main__":
    main()
