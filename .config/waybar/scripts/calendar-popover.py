#!/usr/bin/env python3
"""Snow Leopard Modernized — macOS-style Waybar Clock Calendar Popover (GTK4 LayerShell)."""

import ctypes
import datetime
import os
import signal
import subprocess
import sys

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
    get_locale_code,
    load_locale,
    load_settings,
)

# Apply locale BEFORE importing GTK so Gtk.Calendar renders month/weekdays in chosen language!
_INIT_CFG = load_settings()
_LANG_CODE = apply_process_locale(_INIT_CFG)
_LOC = load_locale(_LANG_CODE)

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
from gi.repository import Gdk, GLib, Gtk

try:
    gi.require_version("Gtk4LayerShell", "1.0")
    from gi.repository import Gtk4LayerShell as LayerShell

    HAS_LAYER_SHELL = True
except (ValueError, ImportError):
    LayerShell = None
    HAS_LAYER_SHELL = False

APP_ID = "com.snowleopard.calendarpopover"
PID_FILE = os.path.join(
    os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}"),
    "snowleopard-calendar-popover.pid",
)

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


def build_css(dark: bool, pal: dict[str, str]) -> str:
    if dark:
        return f"""
window {{
    background: transparent;
    color: #edf1f8;
    font-family: "Inter", "SF Pro Text", sans-serif;
    font-size: 13px;
}}
.popover-card {{
    background: linear-gradient(to bottom, rgba(38, 42, 52, 0.68) 0%, rgba(26, 29, 36, 0.64) 100%);
    backdrop-filter: blur(26px);
    border-radius: 14px;
    border: 1px solid rgba(255, 255, 255, 0.16);
    box-shadow: 0 16px 38px rgba(0, 0, 0, 0.52), inset 0 1px 0 rgba(255, 255, 255, 0.12);
    padding: 14px 16px 12px 16px;
}}
.cal-title {{
    font-size: 14px;
    font-weight: 700;
    color: #f4f7fc;
}}
.cal-sub {{
    font-size: 11.5px;
    font-weight: 500;
    color: #9ba5b8;
    margin-bottom: 6px;
}}
calendar.sl-cal {{
    background: transparent;
    border: none;
    box-shadow: none;
    padding: 2px 0;
    color: #edf1f8;
    font-size: 12.5px;
}}
calendar.sl-cal > header {{
    padding: 2px 4px 6px 4px;
    font-weight: 700;
    color: #f4f7fc;
    background: transparent;
    border: none;
    box-shadow: none;
}}
calendar.sl-cal > header button {{
    color: #dce3ee;
    background: transparent;
    background-image: none;
    border: none;
    box-shadow: none;
    border-radius: 6px;
}}
calendar.sl-cal > header button:hover {{
    background: rgba(255, 255, 255, 0.10);
}}
calendar.sl-cal:selected,
calendar.sl-cal grid label.day-number:selected {{
    background: linear-gradient(to bottom, {pal['light']} 0%, {pal['base']} 100%);
    color: #ffffff;
    border-radius: 7px;
}}
separator.glass-sep {{
    background: rgba(255, 255, 255, 0.12);
    min-height: 1px;
    margin: 9px 0 8px 0;
}}
button.cal-pill {{
    background: linear-gradient(to bottom, rgba(64, 70, 84, 0.88), rgba(44, 48, 58, 0.88));
    background-image: none;
    box-shadow: none;
    border: 1px solid rgba(255, 255, 255, 0.18);
    border-radius: 7px;
    padding: 5px 11px;
    color: #edf1f8;
    font-size: 12px;
    font-weight: 600;
}}
button.cal-pill:hover {{
    background: linear-gradient(to bottom, {pal['light']} 0%, {pal['base']} 100%);
    color: #ffffff;
    border-color: {pal['rgba_45']};
}}
"""
    return f"""
window {{
    background: transparent;
    color: #181c24;
    font-family: "Inter", "SF Pro Text", sans-serif;
    font-size: 13px;
}}
.popover-card {{
    background: linear-gradient(to bottom, rgba(246, 248, 252, 0.64) 0%, rgba(238, 242, 248, 0.58) 100%);
    backdrop-filter: blur(26px);
    border-radius: 14px;
    border: 1px solid rgba(255, 255, 255, 0.68);
    box-shadow: 0 8px 24px rgba(0, 0, 0, 0.18), inset 0 1px 0 rgba(255, 255, 255, 0.72);
    padding: 14px 16px 12px 16px;
}}
.cal-title {{
    font-size: 14px;
    font-weight: 700;
    color: #141923;
}}
.cal-sub {{
    font-size: 11.5px;
    font-weight: 500;
    color: #556072;
    margin-bottom: 6px;
}}
calendar.sl-cal {{
    background: transparent;
    border: none;
    box-shadow: none;
    padding: 2px 0;
    color: #181e28;
    font-size: 12.5px;
}}
calendar.sl-cal > header {{
    padding: 2px 4px 6px 4px;
    font-weight: 700;
    color: #141923;
    background: transparent;
    border: none;
    box-shadow: none;
}}
calendar.sl-cal > header button {{
    color: #2c3545;
    background: transparent;
    background-image: none;
    border: none;
    box-shadow: none;
    border-radius: 6px;
}}
calendar.sl-cal > header button:hover {{
    background: rgba(0, 0, 0, 0.07);
}}
calendar.sl-cal:selected,
calendar.sl-cal grid label.day-number:selected {{
    background: linear-gradient(to bottom, {pal['light']} 0%, {pal['base']} 100%);
    color: #ffffff;
    border-radius: 7px;
}}
separator.glass-sep {{
    background: rgba(25, 38, 56, 0.12);
    min-height: 1px;
    margin: 9px 0 8px 0;
}}
button.cal-pill {{
    background: rgba(0, 0, 0, 0.06);
    background-image: none;
    box-shadow: none;
    border: 1px solid rgba(30, 42, 62, 0.18);
    border-radius: 7px;
    padding: 5px 11px;
    color: #1b222e;
    font-size: 12px;
    font-weight: 600;
}}
button.cal-pill:hover {{
    background: linear-gradient(to bottom, {pal['light']} 0%, {pal['base']} 100%);
    color: #ffffff;
    border-color: {pal['rgba_45']};
}}
"""


def toggle_existing_instance() -> bool:
    if os.path.exists(PID_FILE):
        try:
            with open(PID_FILE, "r", encoding="utf-8") as f:
                old_pid = int(f.read().strip())
            if old_pid != os.getpid():
                os.kill(old_pid, signal.SIGTERM)
                os.remove(PID_FILE)
                return True
        except Exception:
            try:
                os.remove(PID_FILE)
            except OSError:
                pass
    return False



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


class CalendarPopoverWindow(Gtk.ApplicationWindow):
    def __init__(self, app: Gtk.Application):
        super().__init__(application=app, title=_LOC.get("cal.title", "Calendário"))
        self.set_decorated(False)
        self.set_resizable(True)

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
        key_ctrl.connect("key-pressed", lambda _c, k, _kc, _s: (self.close(), True)[1] if k == Gdk.KEY_Escape else False)
        self.add_controller(key_ctrl)

        backdrop = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        backdrop.set_hexpand(True)
        backdrop.set_vexpand(True)
        self.set_child(backdrop)

        self.card = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        self.card.add_css_class("popover-card")
        self.card.set_halign(Gtk.Align.END)
        self.card.set_valign(Gtk.Align.START)
        self.card.set_margin_top(6)
        self.card.set_margin_end(20)
        self.card.set_size_request(298, -1)
        backdrop.append(self.card)

        click_ctrl = Gtk.GestureClick.new()
        click_ctrl.set_button(0)
        click_ctrl.connect("pressed", self._on_backdrop_click)
        self.add_controller(click_ctrl)

        now = datetime.datetime.now()
        is_pt = _LANG_CODE.startswith("pt")
        weekday_txt = PT_WEEKDAYS[now.weekday()] if is_pt else EN_WEEKDAYS[now.weekday()]
        date_txt = (
            f"{now.day} de {PT_MONTHS[now.month]} de {now.year}"
            if is_pt
            else f"{EN_MONTHS[now.month]} {now.day}, {now.year}"
        )

        title_lbl = Gtk.Label(label=weekday_txt, xalign=0)
        title_lbl.add_css_class("cal-title")
        self.card.append(title_lbl)

        sub_lbl = Gtk.Label(label=date_txt, xalign=0)
        sub_lbl.add_css_class("cal-sub")
        self.card.append(sub_lbl)

        self.calendar = Gtk.Calendar()
        self.calendar.add_css_class("sl-cal")
        self.card.append(self.calendar)

        sep = Gtk.Separator(orientation=Gtk.Orientation.HORIZONTAL)
        sep.add_css_class("glass-sep")
        self.card.append(sep)

        foot = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        btn_today = Gtk.Button(label=_LOC.get("cal.today", "Hoje"))
        btn_today.add_css_class("cal-pill")
        btn_today.connect("clicked", self._go_today)
        foot.append(btn_today)

        btn_nc = Gtk.Button(label=_LOC.get("cal.open_nc", "Central de Notificações"))
        btn_nc.add_css_class("cal-pill")
        btn_nc.set_hexpand(True)
        btn_nc.connect(
            "clicked",
            lambda *_: (
                self.close(),
                subprocess.Popen([os.path.expanduser("~/.local/bin/snowleopard-notifications"), "--toggle"]),
            ),
        )
        foot.append(btn_nc)
        self.card.append(foot)

    def _go_today(self, *_args) -> None:
        dt = GLib.DateTime.new_now_local()
        self.calendar.select_day(dt)

    def _on_backdrop_click(self, _g, _n, x, y) -> None:
        picked = self.pick(x, y, Gtk.PickFlags.DEFAULT)
        inside = (picked is self.card) or (picked is not None and picked.is_ancestor(self.card))
        if not inside:
            self.close()


class CalendarPopoverApp(Gtk.Application):
    def __init__(self):
        super().__init__(application_id=APP_ID)

    def do_activate(self):
        cfg = load_settings()
        dark = bool(cfg.get("dark_mode", False))
        blur_off = (cfg.get("blur_mode", "static") == "off")
        pal = accent_palette(cfg.get("accent_color", "#2080eb"))
        css_text = build_css(dark, pal)
        if dark:
            bg = "linear-gradient(to bottom, #2c2c2c 0%, #202020 100%)" if blur_off else "linear-gradient(to bottom, rgba(44, 44, 44, 0.72) 0%, rgba(30, 30, 30, 0.68) 100%)"
            css_text += f"\n.popover-card {{ background: {bg}; border: 1px solid rgba(255, 255, 255, 0.14); }}\n"
        elif blur_off:
            css_text += "\n.popover-card { background: linear-gradient(to bottom, #f7f7f9 0%, #eceef2 100%); border: 1px solid rgba(0, 0, 0, 0.14); }\n"
        provider = Gtk.CssProvider()
        provider.load_from_data(css_text.encode("utf-8"))
        Gtk.StyleContext.add_provider_for_display(
            Gdk.Display.get_default(),
            provider,
            Gtk.STYLE_PROVIDER_PRIORITY_USER,
        )
        CalendarPopoverWindow(self).present()


def main() -> None:
    if toggle_existing_instance():
        return
    close_other_popovers("calendar")
    with open(PID_FILE, "w", encoding="utf-8") as f:
        f.write(str(os.getpid()))
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
    try:
        CalendarPopoverApp().run(None)
    finally:
        try:
            if os.path.exists(PID_FILE) and int(open(PID_FILE).read().strip()) == os.getpid():
                os.remove(PID_FILE)
        except Exception:
            pass


if __name__ == "__main__":
    main()
