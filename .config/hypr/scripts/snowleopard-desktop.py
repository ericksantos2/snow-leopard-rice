#!/usr/bin/env python3
"""Snow Leopard Modernized — Interactive Desktop Icons & Folders (~/Área de Trabalho or ~/Desktop)."""

import ctypes
import os
import signal
import socket
import subprocess
import sys
from pathlib import Path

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
    build_macos_icon_texture,
    close_other_popovers,
    get_desktop_dir,
    load_settings,
    make_icon_theme,
    tr,
)

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
gi.require_version("GdkPixbuf", "2.0")
from gi.repository import Gdk, Gio, GLib, Gtk, Pango

try:
    gi.require_version("Gtk4LayerShell", "1.0")
    from gi.repository import Gtk4LayerShell as LayerShell

    HAS_LAYER_SHELL = True
except Exception:
    LayerShell = None
    HAS_LAYER_SHELL = False

RT_DIR = Path(os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}"))
PID_FILE = RT_DIR / "snowleopard-desktop.pid"
SOCK_FILE = RT_DIR / "snowleopard-desktop.sock"

CSS = """
window.desktop-win {
    background: transparent;
    font-family: "Inter", sans-serif;
}
.desktop-grid {
    padding: 18px 22px;
}
button.desk-item {
    background: transparent;
    border: 1px solid transparent;
    border-radius: 12px;
    padding: 8px 6px;
    min-width: 92px;
    transition: background 120ms ease;
}
button.desk-item:hover {
    background: rgba(255, 255, 255, 0.16);
    border-color: rgba(255, 255, 255, 0.28);
}
button.desk-item.selected {
    background: rgba(32, 128, 235, 0.34);
    border-color: rgba(120, 195, 255, 0.72);
}
.desk-label {
    color: #ffffff;
    font-size: 12px;
    font-weight: 600;
    text-shadow: 0 1px 4px rgba(0, 0, 0, 0.92), 0 0 2px rgba(0, 0, 0, 0.85);
}
popover.desk-popover > contents {
    background: linear-gradient(to bottom, rgba(44, 48, 58, 0.94), rgba(26, 29, 36, 0.94));
    border: 1px solid rgba(255, 255, 255, 0.18);
    border-radius: 11px;
    padding: 4px;
    color: #edf1f8;
    box-shadow: 0 14px 34px rgba(0, 0, 0, 0.50);
}
button.desk-ctx-item {
    background: transparent;
    border: none;
    border-radius: 6px;
    padding: 5px 12px;
    color: #edf1f8;
    font-size: 12.5px;
    font-weight: 500;
}
button.desk-ctx-item:hover {
    background: linear-gradient(to bottom, #54aefb, #2080eb);
    color: #ffffff;
}
button.desk-ctx-item.danger:hover {
    background: linear-gradient(to bottom, #ff7b72, #e03e36);
}
separator.desk-sep {
    background: rgba(255, 255, 255, 0.14);
    min-height: 1px;
    margin: 4px 6px;
}
.desk-prompt-box {
    padding: 10px 12px;
    min-width: 240px;
}
entry.desk-entry {
    background: rgba(20, 23, 30, 0.85);
    border: 1px solid rgba(255, 255, 255, 0.24);
    border-radius: 7px;
    color: #ffffff;
    padding: 5px 10px;
}
"""


class DesktopWindow(Gtk.ApplicationWindow):
    def __init__(self, app: Gtk.Application):
        super().__init__(application=app, title="Desktop")
        self.add_css_class("desktop-win")
        self.set_decorated(False)
        self.set_resizable(True)

        self.settings = load_settings()
        self.desktop_dir = get_desktop_dir()
        self.theme = make_icon_theme(
            self.settings.get("icon_theme", "WhiteSur"),
            bool(self.settings.get("dark_mode", False)),
        )
        self._selected_btn: Gtk.Button | None = None

        if HAS_LAYER_SHELL and LayerShell is not None:
            LayerShell.init_for_window(self)
            LayerShell.set_namespace(self, "snowleopard-desktop")
            LayerShell.set_layer(self, LayerShell.Layer.BACKGROUND)
            LayerShell.set_anchor(self, LayerShell.Edge.TOP, True)
            LayerShell.set_anchor(self, LayerShell.Edge.BOTTOM, True)
            LayerShell.set_anchor(self, LayerShell.Edge.LEFT, True)
            LayerShell.set_anchor(self, LayerShell.Edge.RIGHT, True)
            LayerShell.set_margin(self, LayerShell.Edge.TOP, 32)
            LayerShell.set_margin(self, LayerShell.Edge.BOTTOM, 66)
            LayerShell.set_exclusive_zone(self, -1)
            LayerShell.set_keyboard_mode(self, LayerShell.KeyboardMode.ON_DEMAND)

        self.root = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        self.root.set_hexpand(True)
        self.root.set_vexpand(True)
        self.set_child(self.root)

        self.flow = Gtk.FlowBox()
        self.flow.add_css_class("desktop-grid")
        self.flow.set_selection_mode(Gtk.SelectionMode.NONE)
        self.flow.set_homogeneous(True)
        self.flow.set_min_children_per_line(1)
        self.flow.set_max_children_per_line(14)
        self.flow.set_row_spacing(12)
        self.flow.set_column_spacing(12)
        self.flow.set_valign(Gtk.Align.START)
        self.flow.set_halign(Gtk.Align.START)
        self.root.append(self.flow)

        # Left click on Desktop clears selection & dismisses Notification Center / open popovers
        bg_left = Gtk.GestureClick.new()
        bg_left.set_button(1)
        bg_left.connect("pressed", self._on_bg_left)
        self.root.add_controller(bg_left)

        # Right click on empty Desktop opens folder/desktop context menu
        bg_right = Gtk.GestureClick.new()
        bg_right.set_button(3)
        bg_right.connect("pressed", self._on_bg_right)
        self.root.add_controller(bg_right)

        # Watch ~/Área de Trabalho (or ~/Desktop) for live changes
        gdir = Gio.File.new_for_path(str(self.desktop_dir))
        self._monitor = gdir.monitor_directory(Gio.FileMonitorFlags.NONE, None)
        self._monitor.connect("changed", lambda *_a: self.refresh_items())

        self.refresh_items()

    def reload(self) -> None:
        self.settings = load_settings()
        self.desktop_dir = get_desktop_dir()
        self.theme = make_icon_theme(
            self.settings.get("icon_theme", "WhiteSur"),
            bool(self.settings.get("dark_mode", False)),
        )
        self.refresh_items()

    def _on_bg_left(self, _g, _n, x, y) -> None:
        close_other_popovers("desktop")
        picked = self.pick(x, y, Gtk.PickFlags.DEFAULT)
        w = picked
        while w is not None:
            if isinstance(w, Gtk.Button):
                return
            w = w.get_parent()
        if self._selected_btn is not None:
            self._selected_btn.remove_css_class("selected")
            self._selected_btn = None

    def _on_bg_right(self, _g, _n, x, y) -> None:
        close_other_popovers("desktop")
        picked = self.pick(x, y, Gtk.PickFlags.DEFAULT)
        w = picked
        while w is not None:
            if isinstance(w, Gtk.Button):
                return
            w = w.get_parent()
        self._open_desktop_menu(x, y)

    def _resolve_item_icon(self, path: Path) -> Gtk.Image:
        cands = ["folder"] if path.is_dir() else []
        if not cands:
            ctype, _ = Gio.content_type_guess(path.name, None)
            gicon = Gio.content_type_get_icon(ctype) if ctype else None
            if isinstance(gicon, Gio.ThemedIcon):
                cands.extend(gicon.get_names())
            cands.extend(["text-x-generic", "application-octet-stream"])
        for ic in cands:
            if self.theme.has_icon(ic):
                info = self.theme.lookup_icon(ic, None, 128, 1, Gtk.TextDirection.NONE, 0)
                if info is not None and info.get_file() and info.get_file().get_path():
                    tex = build_macos_icon_texture(
                        info.get_file().get_path(),
                        out_size=54,
                        macos_style=False,
                        skip_plate=True,
                    )
                    if tex is not None:
                        img = Gtk.Image.new_from_paintable(tex)
                        img.set_pixel_size(54)
                        return img
        img = Gtk.Image.new_from_icon_name("folder" if path.is_dir() else "text-x-generic")
        img.set_pixel_size(54)
        return img

    def refresh_items(self) -> None:
        child = self.flow.get_first_child()
        while child is not None:
            nxt = child.get_next_sibling()
            self.flow.remove(child)
            child = nxt
        self._selected_btn = None

        if not self.desktop_dir.is_dir():
            return
        items = sorted(
            [p for p in self.desktop_dir.iterdir() if not p.name.startswith(".")],
            key=lambda p: (not p.is_dir(), p.name.lower()),
        )
        for p in items:
            btn = Gtk.Button()
            btn.add_css_class("desk-item")
            col = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
            col.set_halign(Gtk.Align.CENTER)
            col.append(self._resolve_item_icon(p))
            lbl = Gtk.Label(label=p.name)
            lbl.add_css_class("desk-label")
            lbl.set_ellipsize(Pango.EllipsizeMode.END)
            lbl.set_max_width_chars(13)
            lbl.set_lines(2)
            lbl.set_wrap(True)
            lbl.set_justify(Gtk.Justification.CENTER)
            col.append(lbl)
            btn.set_child(col)

            g_click = Gtk.GestureClick.new()
            g_click.set_button(1)

            def on_left(_g, n_press, _x, _y, b=btn, target=p):
                if self._selected_btn is not None and self._selected_btn is not b:
                    self._selected_btn.remove_css_class("selected")
                b.add_css_class("selected")
                self._selected_btn = b
                if n_press >= 2:
                    self._open_path(target)

            g_click.connect("pressed", on_left)
            btn.add_controller(g_click)

            g_right = Gtk.GestureClick.new()
            g_right.set_button(3)
            g_right.connect("pressed", lambda _g, _n, _x, _y, b=btn, target=p: self._open_item_menu(b, target))
            btn.add_controller(g_right)

            self.flow.append(btn)

    def _open_path(self, p: Path) -> None:
        cmd = ["thunar", str(p)] if p.is_dir() else ["xdg-open", str(p)]
        subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)

    def _open_desktop_menu(self, x: float, y: float) -> None:
        pop = Gtk.Popover()
        pop.add_css_class("desk-popover")
        pop.set_parent(self.root)
        rect = Gdk.Rectangle()
        rect.x, rect.y, rect.width, rect.height = int(x), int(y), 1, 1
        pop.set_pointing_to(rect)
        pop.set_has_arrow(False)

        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)

        def add_act(lbl: str, cb, danger: bool = False):
            b = Gtk.Button(label=lbl)
            b.add_css_class("desk-ctx-item")
            if danger:
                b.add_css_class("danger")
            if isinstance(b.get_child(), Gtk.Label):
                b.get_child().set_halign(Gtk.Align.START)
            b.connect("clicked", lambda *_: (pop.popdown(), cb()))
            box.append(b)

        add_act(tr("desktop.new_folder"), lambda: self._prompt_name(tr("desktop.folder_prompt"), tr("desktop.default_folder"), self._create_folder, x, y))
        sep = Gtk.Separator(orientation=Gtk.Orientation.HORIZONTAL)
        sep.add_css_class("desk-sep")
        box.append(sep)
        add_act(tr("desktop.open_files"), lambda: self._open_path(self.desktop_dir))
        add_act(tr("desktop.open_terminal"), lambda: subprocess.Popen(["kitty", "--directory", str(self.desktop_dir)], start_new_session=True))
        add_act(tr("desktop.change_wp"), lambda: subprocess.Popen([os.path.expanduser("~/.local/bin/snowleopard-settings")], start_new_session=True))
        add_act(tr("desktop.refresh"), self.refresh_items)

        pop.set_child(box)
        pop.connect("closed", lambda p: p.unparent())
        pop.popup()

    def _open_item_menu(self, anchor: Gtk.Widget, p: Path) -> None:
        pop = Gtk.Popover()
        pop.add_css_class("desk-popover")
        pop.set_parent(anchor)

        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=2)

        def add_act(lbl: str, cb, danger: bool = False):
            b = Gtk.Button(label=lbl)
            b.add_css_class("desk-ctx-item")
            if danger:
                b.add_css_class("danger")
            if isinstance(b.get_child(), Gtk.Label):
                b.get_child().set_halign(Gtk.Align.START)
            b.connect("clicked", lambda *_: (pop.popdown(), cb()))
            box.append(b)

        add_act(tr("desktop.open"), lambda: self._open_path(p))
        add_act(tr("desktop.rename"), lambda: self._prompt_name(tr("desktop.rename"), p.name, lambda new_n: self._rename_item(p, new_n), anchor=anchor))
        sep = Gtk.Separator(orientation=Gtk.Orientation.HORIZONTAL)
        sep.add_css_class("desk-sep")
        box.append(sep)
        add_act(tr("desktop.trash"), lambda: subprocess.Popen(["gio", "trash", str(p)], start_new_session=True), danger=True)

        pop.set_child(box)
        pop.connect("closed", lambda pp: pp.unparent())
        pop.popup()

    def _prompt_name(self, title: str, initial: str, on_ok, x: float = 120, y: float = 120, anchor: Gtk.Widget | None = None) -> None:
        pop = Gtk.Popover()
        pop.add_css_class("desk-popover")
        if anchor is not None:
            pop.set_parent(anchor)
        else:
            pop.set_parent(self.root)
            rect = Gdk.Rectangle()
            rect.x, rect.y, rect.width, rect.height = int(x), int(y), 1, 1
            pop.set_pointing_to(rect)

        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        box.add_css_class("desk-prompt-box")
        lbl = Gtk.Label(label=title, xalign=0)
        box.append(lbl)

        ent = Gtk.Entry()
        ent.add_css_class("desk-entry")
        ent.set_text(initial)
        box.append(ent)

        ok_btn = Gtk.Button(label="OK")
        ok_btn.add_css_class("desk-ctx-item")
        box.append(ok_btn)

        def submit(*_a):
            val = ent.get_text().strip()
            pop.popdown()
            if val:
                on_ok(val)

        ent.connect("activate", submit)
        ok_btn.connect("clicked", submit)

        pop.set_child(box)
        pop.connect("closed", lambda p: p.unparent())
        pop.popup()
        ent.grab_focus()

    def _create_folder(self, name: str) -> None:
        target = self.desktop_dir / name
        idx = 2
        while target.exists():
            target = self.desktop_dir / f"{name} ({idx})"
            idx += 1
        target.mkdir(parents=True, exist_ok=True)
        self.refresh_items()

    def _rename_item(self, p: Path, new_name: str) -> None:
        dst = p.parent / new_name
        if dst != p and not dst.exists():
            try:
                p.rename(dst)
                self.refresh_items()
            except OSError:
                pass


class DesktopApp(Gtk.Application):
    def __init__(self):
        super().__init__(application_id="com.snowleopard.desktop")
        self.win: DesktopWindow | None = None

    def do_activate(self):
        if self.win is None:
            provider = Gtk.CssProvider()
            provider.load_from_data(CSS.encode("utf-8"))
            Gtk.StyleContext.add_provider_for_display(
                Gdk.Display.get_default(),
                provider,
                Gtk.STYLE_PROVIDER_PRIORITY_USER,
            )
            self.win = DesktopWindow(self)
            self.win.present()


def main() -> None:
    PID_FILE.write_text(str(os.getpid()))
    app = DesktopApp()
    app.hold()

    SOCK_FILE.unlink(missing_ok=True)
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
    srv.bind(str(SOCK_FILE))
    srv.setblocking(False)

    def on_sock(_fd, _cond):
        try:
            msg = srv.recv(128).decode("utf-8", errors="ignore").strip()
            if msg == "reload" and app.win is not None:
                app.win.reload()
        except Exception:
            pass
        return GLib.SOURCE_CONTINUE

    GLib.io_add_watch(srv.fileno(), GLib.IO_IN, on_sock)
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
    app.run([])


if __name__ == "__main__":
    main()
