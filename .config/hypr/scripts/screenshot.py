#!/usr/bin/env python3
"""
Snow Leopard Modernized — Freeze-Frame macOS Screenshot Utility (GTK4 + LayerShell + Cairo)
- Captures BOTH frozen frames (without cursor & with cursor) BEFORE mapping any UI
- Toggle "Cursor: Sim / Não" live on the frozen canvas
- Instant auto-capture on mouse release when dragging to select an area!
- Optional Edit (Satty) or Entire Screen capture
"""

import ctypes
import datetime
import os
import shutil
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
from theme_lib import accent_palette, close_other_popovers, get_locale_code, load_settings

import cairo
import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import Gdk, GdkPixbuf, Gtk

try:
    gi.require_version("Gtk4LayerShell", "1.0")
    from gi.repository import Gtk4LayerShell as LayerShell

    HAS_LAYER_SHELL = True
except (ValueError, ImportError):
    LayerShell = None
    HAS_LAYER_SHELL = False

APP_ID = "com.snowleopard.screenshotbar"
RT_DIR = os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
PID_FILE = os.path.join(RT_DIR, "snowleopard-screenshot-hud.pid")
SAVE_DIR = os.path.expanduser("~/Imagens/Screenshots")
FREEZE_NOCURSOR = os.path.join(RT_DIR, f"snowleopard-freeze-nc-{os.getpid()}.png")
FREEZE_CURSOR = os.path.join(RT_DIR, f"snowleopard-freeze-c-{os.getpid()}.png")


def build_css(dark: bool, pal: dict[str, str]) -> str:
    if dark:
        return f"""
window {{
    background: transparent;
    color: #eef2f8;
    font-family: "Inter", "JetBrainsMono Nerd Font Propo", sans-serif;
    font-size: 13px;
}}
.popover-card {{
    background: linear-gradient(to bottom, rgba(38, 42, 52, 0.92), rgba(24, 27, 34, 0.90));
    backdrop-filter: blur(26px);
    border-radius: 14px;
    border: 1px solid rgba(255, 255, 255, 0.18);
    box-shadow: 0 18px 44px rgba(0, 0, 0, 0.56), inset 0 1px 0 rgba(255, 255, 255, 0.14);
    padding: 8px 12px;
}}
button.hud-btn {{
    background: rgba(255, 255, 255, 0.10);
    border: 1px solid rgba(255, 255, 255, 0.16);
    border-radius: 10px;
    padding: 7px 13px;
    color: #edf1f8;
    font-weight: 600;
}}
button.hud-btn:hover, button.hud-btn.active {{
    background: linear-gradient(to bottom, {pal['light']} 0%, {pal['mid']} 48%, {pal['base']} 52%, {pal['dark']} 100%);
    border-color: {pal['rgba_45']};
    color: #ffffff;
}}
button.hud-close {{
    min-width: 28px;
    min-height: 28px;
    padding: 0;
    border-radius: 99px;
    background: rgba(255, 255, 255, 0.12);
    border: 1px solid rgba(255, 255, 255, 0.16);
    color: #dce3ee;
    font-weight: 700;
}}
button.hud-close:hover {{
    background: linear-gradient(to bottom, #ff7b72, #e5484d);
    color: #ffffff;
}}
"""
    return f"""
window {{
    background: transparent;
    color: #181c24;
    font-family: "Inter", "JetBrainsMono Nerd Font Propo", sans-serif;
    font-size: 13px;
}}
.popover-card {{
    background: linear-gradient(to bottom, rgba(246, 249, 254, 0.92) 0%, rgba(226, 233, 244, 0.90) 100%);
    backdrop-filter: blur(24px);
    border-radius: 14px;
    border: 1px solid rgba(255, 255, 255, 0.72);
    box-shadow: 0 16px 40px rgba(0, 0, 0, 0.36), inset 0 1px 0 rgba(255, 255, 255, 0.88);
    padding: 8px 12px;
}}
button.hud-btn {{
    background: rgba(255, 255, 255, 0.72);
    border: 1px solid rgba(25, 38, 56, 0.16);
    border-radius: 10px;
    padding: 7px 13px;
    color: #181c24;
    font-weight: 600;
}}
button.hud-btn:hover, button.hud-btn.active {{
    background: linear-gradient(to bottom, {pal['light']} 0%, {pal['mid']} 48%, {pal['base']} 52%, {pal['dark']} 100%);
    border-color: {pal['rgba_45']};
    color: #ffffff;
}}
button.hud-close {{
    min-width: 28px;
    min-height: 28px;
    padding: 0;
    border-radius: 99px;
    background: rgba(25, 38, 56, 0.08);
    border: 1px solid rgba(25, 38, 56, 0.12);
    color: #3a4454;
    font-weight: 700;
}}
button.hud-close:hover {{
    background: linear-gradient(to bottom, #ff7b72, #e5484d);
    color: #ffffff;
}}
"""


def notify(msg: str) -> None:
    if shutil.which("notify-send"):
        subprocess.Popen(["notify-send", "Screenshot", msg], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def make_output_path() -> str:
    os.makedirs(SAVE_DIR, exist_ok=True)
    ts = datetime.datetime.now().strftime("%Y-%m-%d_%H-%M-%S")
    return os.path.join(SAVE_DIR, f"Screenshot_{ts}.png")


def copy_file_to_clipboard(path: str) -> None:
    if shutil.which("wl-copy"):
        with open(path, "rb") as f:
            subprocess.run(["wl-copy", "--type", "image/png"], stdin=f, check=False)


def toggle_existing() -> bool:
    if os.path.exists(PID_FILE):
        try:
            old_pid = int(open(PID_FILE, encoding="utf-8").read().strip())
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


class FrozenScreenshotWindow(Gtk.ApplicationWindow):
    def __init__(
        self,
        app: Gtk.Application,
        pb_nocursor: GdkPixbuf.Pixbuf,
        pb_cursor: GdkPixbuf.Pixbuf,
        is_pt: bool,
        pal: dict[str, str],
    ):
        super().__init__(application=app, title="Captura de Tela")
        self.pb_nocursor = pb_nocursor
        self.pb_cursor = pb_cursor
        self.include_cursor = True
        self.edit_mode = False
        self.is_pt = is_pt
        self.pal = pal
        self.set_decorated(False)
        self.set_resizable(False)
        self.set_default_size(pb_cursor.get_width(), pb_cursor.get_height())

        self.dragging = False
        self.x0 = self.y0 = self.x1 = self.y1 = 0.0

        hx = pal["base"].lstrip("#")
        self.acc_r = int(hx[0:2], 16) / 255.0
        self.acc_g = int(hx[2:4], 16) / 255.0
        self.acc_b = int(hx[4:6], 16) / 255.0

        if HAS_LAYER_SHELL and LayerShell is not None:
            LayerShell.init_for_window(self)
            LayerShell.set_namespace(self, "snowleopard-screenshot-hud")
            LayerShell.set_layer(self, LayerShell.Layer.OVERLAY)
            dpy = Gdk.Display.get_default()
            if dpy is not None:
                mons = dpy.get_monitors()
                primary_mon = None
                best_x = 10**9
                for i in range(mons.get_n_items()):
                    m = mons.get_item(i)
                    if m is None:
                        continue
                    if m.get_connector() == "DP-3":
                        primary_mon = m
                        break
                    g = m.get_geometry()
                    if g.x < best_x:
                        best_x = g.x
                        primary_mon = m
                if primary_mon is not None:
                    LayerShell.set_monitor(self, primary_mon)
            LayerShell.set_anchor(self, LayerShell.Edge.TOP, True)
            LayerShell.set_anchor(self, LayerShell.Edge.BOTTOM, True)
            LayerShell.set_anchor(self, LayerShell.Edge.LEFT, True)
            LayerShell.set_anchor(self, LayerShell.Edge.RIGHT, True)
            LayerShell.set_margin(self, LayerShell.Edge.TOP, 0)
            LayerShell.set_margin(self, LayerShell.Edge.BOTTOM, 0)
            LayerShell.set_margin(self, LayerShell.Edge.LEFT, 0)
            LayerShell.set_margin(self, LayerShell.Edge.RIGHT, 0)
            LayerShell.set_exclusive_zone(self, -1)
            LayerShell.set_keyboard_mode(self, LayerShell.KeyboardMode.EXCLUSIVE)

        key_ctrl = Gtk.EventControllerKey()
        key_ctrl.connect("key-pressed", self._on_key)
        self.add_controller(key_ctrl)

        overlay = Gtk.Overlay()
        overlay.set_hexpand(True)
        overlay.set_vexpand(True)
        self.set_child(overlay)

        self.canvas = Gtk.DrawingArea()
        self.canvas.set_size_request(pb_cursor.get_width(), pb_cursor.get_height())
        self.canvas.set_hexpand(True)
        self.canvas.set_vexpand(True)
        self.canvas.set_draw_func(self._on_draw)
        self.canvas.set_cursor_from_name("crosshair")
        overlay.set_child(self.canvas)

        drag = Gtk.GestureDrag.new()
        drag.set_button(1)
        drag.connect("drag-begin", self._on_drag_begin)
        drag.connect("drag-update", self._on_drag_update)
        drag.connect("drag-end", self._on_drag_end)
        self.canvas.add_controller(drag)

        # Floating Control Pill
        self.hud = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        self.hud.add_css_class("popover-card")
        self.hud.set_halign(Gtk.Align.CENTER)
        self.hud.set_valign(Gtk.Align.END)
        self.hud.set_margin_bottom(96)

        hint_lbl = Gtk.Label(
            label="Arraste p/ recortar na hora:" if is_pt else "Drag to capture area:"
        )
        hint_lbl.set_margin_start(4)
        hint_lbl.set_margin_end(2)
        self.hud.append(hint_lbl)

        self.btn_cursor = Gtk.Button()
        self.btn_cursor.add_css_class("hud-btn")
        self.btn_cursor.add_css_class("active")
        self._sync_cursor_btn()
        self.btn_cursor.connect("clicked", self._toggle_cursor)
        self.hud.append(self.btn_cursor)

        if shutil.which("satty"):
            self.btn_edit = Gtk.Button(label="󰏫  " + ("Editar" if is_pt else "Edit"))
            self.btn_edit.add_css_class("hud-btn")
            self.btn_edit.connect("clicked", self._toggle_edit)
            self.hud.append(self.btn_edit)

        btn_full = Gtk.Button(label="󰍹  " + ("Tela Inteira" if is_pt else "Entire Screen"))
        btn_full.add_css_class("hud-btn")
        btn_full.connect("clicked", lambda *_: self._finish(full=True, edit=self.edit_mode))
        self.hud.append(btn_full)

        close_btn = Gtk.Button(label="×")
        close_btn.add_css_class("hud-close")
        close_btn.set_valign(Gtk.Align.CENTER)
        close_btn.connect("clicked", lambda *_: self.close())
        self.hud.append(close_btn)

        overlay.add_overlay(self.hud)

    def _active_pb(self) -> GdkPixbuf.Pixbuf:
        return self.pb_cursor if self.include_cursor else self.pb_nocursor

    def _sync_cursor_btn(self) -> None:
        if self.is_pt:
            txt = "󰇀  Cursor: Sim" if self.include_cursor else "󰇀  Cursor: Não"
        else:
            txt = "󰇀  Cursor: Yes" if self.include_cursor else "󰇀  Cursor: No"
        self.btn_cursor.set_label(txt)
        if self.include_cursor:
            self.btn_cursor.add_css_class("active")
        else:
            self.btn_cursor.remove_css_class("active")

    def _toggle_cursor(self, *_args) -> None:
        self.include_cursor = not self.include_cursor
        self._sync_cursor_btn()
        self.canvas.queue_draw()

    def _toggle_edit(self, *_args) -> None:
        self.edit_mode = not self.edit_mode
        if self.edit_mode:
            self.btn_edit.add_css_class("active")
        else:
            self.btn_edit.remove_css_class("active")

    def _sel_rect(self) -> tuple[int, int, int, int]:
        pb = self._active_pb()
        w, h = pb.get_width(), pb.get_height()
        rx0 = max(0, min(w - 1, int(round(min(self.x0, self.x1)))))
        ry0 = max(0, min(h - 1, int(round(min(self.y0, self.y1)))))
        rx1 = max(rx0 + 1, min(w, int(round(max(self.x0, self.x1)))))
        ry1 = max(ry0 + 1, min(h, int(round(max(self.y0, self.y1)))))
        return rx0, ry0, rx1 - rx0, ry1 - ry0

    def _on_draw(self, _area, cr: cairo.Context, width: int, height: int) -> None:
        Gdk.cairo_set_source_pixbuf(cr, self._active_pb(), 0, 0)
        cr.paint()

        if self.dragging:
            rx, ry, rw, rh = self._sel_rect()
            if rw >= 4 and rh >= 4:
                cr.save()
                cr.rectangle(0, 0, width, height)
                cr.rectangle(rx, ry, rw, rh)
                cr.set_fill_rule(cairo.FILL_RULE_EVEN_ODD)
                cr.set_source_rgba(0.03, 0.05, 0.10, 0.42)
                cr.fill()
                cr.restore()

                cr.set_source_rgba(self.acc_r, self.acc_g, self.acc_b, 0.96)
                cr.set_line_width(2.0)
                cr.rectangle(rx + 1.0, ry + 1.0, rw - 2.0, rh - 2.0)
                cr.stroke()

                dim_txt = f"{rw} × {rh}"
                cr.select_font_face(cr, "Inter", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
                cr.set_font_size(12.0)
                ext = cr.text_extents(dim_txt)
                pw, ph = ext.width + 18, 24
                px = min(width - pw - 8, max(8, rx + 4))
                py = ry - ph - 8 if ry > ph + 14 else ry + 8
                cr.set_source_rgba(0.08, 0.10, 0.14, 0.84)
                cr.rectangle(px, py, pw, ph)
                cr.fill()
                cr.set_source_rgba(1.0, 1.0, 1.0, 0.96)
                cr.move_to(px + 9, py + 16)
                cr.show_text(dim_txt)
        else:
            cr.set_source_rgba(0.0, 0.0, 0.0, 0.10)
            cr.rectangle(0, 0, width, height)
            cr.fill()

    def _on_drag_begin(self, _g, x: float, y: float) -> None:
        self.dragging = True
        self.x0 = self.x1 = x
        self.y0 = self.y1 = y
        self.canvas.queue_draw()

    def _on_drag_update(self, _g, dx: float, dy: float) -> None:
        self.x1 = self.x0 + dx
        self.y1 = self.y0 + dy
        self.canvas.queue_draw()

    def _on_drag_end(self, _g, dx: float, dy: float) -> None:
        self.dragging = False
        self.x1 = self.x0 + dx
        self.y1 = self.y0 + dy
        _, _, rw, rh = self._sel_rect()
        if rw >= 12 and rh >= 12:
            # Capture immediately on mouse release!
            self._finish(full=False, edit=self.edit_mode)
        else:
            self.canvas.queue_draw()

    def _on_key(self, _c, keyval: int, _kc: int, _state) -> bool:
        if keyval == Gdk.KEY_Escape:
            self.close()
            return True
        if keyval in (Gdk.KEY_Return, Gdk.KEY_KP_Enter):
            self._finish(full=True, edit=self.edit_mode)
            return True
        return False

    def _finish(self, full: bool, edit: bool) -> None:
        out_path = make_output_path()
        src = self._active_pb()
        if full:
            pb = src
        else:
            rx, ry, rw, rh = self._sel_rect()
            pb = src.new_subpixbuf(rx, ry, rw, rh)
        pb.savev(out_path, "png", [], [])
        self.close()

        if edit and shutil.which("satty"):
            subprocess.Popen(
                ["satty", "--filename", out_path, "--output-filename", out_path, "--copy-command", "wl-copy"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            return

        copy_file_to_clipboard(out_path)
        msg = (
            f"Salvo em ~/Imagens/Screenshots e copiado! ({os.path.basename(out_path)})"
            if self.is_pt
            else f"Saved to ~/Imagens/Screenshots & copied! ({os.path.basename(out_path)})"
        )
        notify(msg)


class ScreenshotHudApp(Gtk.Application):
    def __init__(self, pb_nocursor: GdkPixbuf.Pixbuf, pb_cursor: GdkPixbuf.Pixbuf):
        super().__init__(application_id=APP_ID)
        self.pb_nocursor = pb_nocursor
        self.pb_cursor = pb_cursor

    def do_activate(self):
        cfg = load_settings()
        dark = bool(cfg.get("dark_mode", False))
        pal = accent_palette(cfg.get("accent_color", "#2080eb"))
        is_pt = get_locale_code(cfg).startswith("pt")
        provider = Gtk.CssProvider()
        provider.load_from_data(build_css(dark, pal).encode("utf-8"))
        Gtk.StyleContext.add_provider_for_display(
            Gdk.Display.get_default(),
            provider,
            Gtk.STYLE_PROVIDER_PRIORITY_USER,
        )
        win = FrozenScreenshotWindow(self, self.pb_nocursor, self.pb_cursor, is_pt, pal)
        win.present()


def main() -> None:
    if len(sys.argv) > 1 and sys.argv[1] == "--full":
        out_path = make_output_path()
        subprocess.run(["grim", "-c", out_path], check=False)
        if os.path.isfile(out_path):
            copy_file_to_clipboard(out_path)
            notify(f"Salvo e copiado! ({os.path.basename(out_path)})")
        return

    if toggle_existing():
        return

    if not shutil.which("grim"):
        notify("Instale grim (sudo pacman -S grim)")
        return

    # Freeze BOTH without-cursor and with-cursor screenshots on primary monitor (DP-3) BEFORE any window maps!
    primary_out = "DP-3"
    r1 = subprocess.run(["grim", "-o", primary_out, FREEZE_NOCURSOR], check=False)
    if r1.returncode != 0:
        r1 = subprocess.run(["grim", FREEZE_NOCURSOR], check=False)
        r2 = subprocess.run(["grim", "-c", FREEZE_CURSOR], check=False)
    else:
        r2 = subprocess.run(["grim", "-o", primary_out, "-c", FREEZE_CURSOR], check=False)
    try:
        if r1.returncode != 0 or r2.returncode != 0:
            return
        pb_nocursor = GdkPixbuf.Pixbuf.new_from_file(FREEZE_NOCURSOR)
        pb_cursor = GdkPixbuf.Pixbuf.new_from_file(FREEZE_CURSOR)
    finally:
        for f in (FREEZE_NOCURSOR, FREEZE_CURSOR):
            try:
                os.remove(f)
            except OSError:
                pass

    close_other_popovers("screenshot")
    open(PID_FILE, "w", encoding="utf-8").write(str(os.getpid()))
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
    try:
        ScreenshotHudApp(pb_nocursor, pb_cursor).run([])
    finally:
        try:
            if os.path.exists(PID_FILE) and int(open(PID_FILE).read().strip()) == os.getpid():
                os.remove(PID_FILE)
        except Exception:
            pass


if __name__ == "__main__":
    main()
