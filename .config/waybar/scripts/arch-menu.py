#!/usr/bin/env python3
"""Snow Leopard Modernized — macOS-style Arch Menu Dropdown (GTK4 LayerShell)."""

import ctypes
import os
import platform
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

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
from gi.repository import Gdk, Gtk

try:
    gi.require_version("Gtk4LayerShell", "1.0")
    from gi.repository import Gtk4LayerShell as LayerShell

    HAS_LAYER_SHELL = True
except (ValueError, ImportError):
    LayerShell = None
    HAS_LAYER_SHELL = False

APP_ID = "com.snowleopard.archmenu"
PID_FILE = os.path.join(
    os.environ.get("XDG_RUNTIME_DIR", "/tmp"), "snowleopard-arch-menu.pid"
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
    border-radius: 12px;
    border: 1px solid rgba(255, 255, 255, 0.68);
    box-shadow:
        0 8px 24px rgba(0, 0, 0, 0.18),
        inset 0 1px 0 rgba(255, 255, 255, 0.72);
}

.menu-root {
    padding: 6px 5px;
}

button.menu-item {
    box-shadow: none; background-image: none; min-height: 0; outline: none;
    background: transparent;
    border: 1px solid transparent;
    border-radius: 6px;
    padding: 5px 11px;
    margin: 1px 0;
    color: #181c24;
    font-weight: 500;
    transition: background 90ms ease;
}

button.menu-item:hover {
    background: #2080eb;
    border-color: transparent;
    color: #ffffff;
    text-shadow: none;
}

button.menu-item:hover .item-icon,
button.menu-item:hover .item-hint {
    color: #ffffff;
}

button.menu-item:disabled {
    opacity: 0.48;
}

.item-icon {
    font-family: "JetBrainsMono Nerd Font Propo", "JetBrainsMono Nerd Font", sans-serif;
    font-size: 15px;
    color: #364152;
    min-width: 20px;
}

.item-hint {
    font-size: 11px;
    color: rgba(0, 0, 0, 0.45);
    font-weight: 500;
}

separator.menu-sep {
    background: rgba(25, 38, 56, 0.13);
    min-height: 1px;
    margin: 5px 8px;
}

.panel-box {
    padding: 12px 14px;
}

.about-logo {
    font-family: "JetBrainsMono Nerd Font Propo", "JetBrainsMono Nerd Font", sans-serif;
    font-size: 38px;
    color: #2080eb;
    margin-bottom: 2px;
}

.about-title {
    font-size: 15px;
    font-weight: 700;
    color: #141820;
}

.about-sub {
    font-size: 11.5px;
    color: #5b6678;
    margin-bottom: 8px;
}

.spec-key {
    font-size: 12px;
    font-weight: 600;
    color: #4b5565;
}

.spec-val {
    font-size: 12px;
    font-weight: 500;
    color: #181c24;
}

.confirm-title {
    font-size: 13.5px;
    font-weight: 700;
    color: #141820;
}

.confirm-desc {
    font-size: 12px;
    color: #4b5565;
    margin-top: 2px;
    margin-bottom: 10px;
}

button.silver-btn {
    background: rgba(0, 0, 0, 0.05);
    color: #1c222d;
    border: 1px solid rgba(0, 0, 0, 0.08);
    border-radius: 7px;
    padding: 5px 12px;
    font-size: 12.5px;
    font-weight: 600;
    box-shadow: none;
}

button.silver-btn:hover {
    background: rgba(0, 0, 0, 0.09);
}

button.aqua-btn {
    background: linear-gradient(
        to bottom,
        #6bc2ff 0%,
        #3898f6 48%,
        #2080eb 52%,
        #4caafa 100%
    );
    color: #ffffff;
    border: 1px solid rgba(18, 84, 168, 0.55);
    border-radius: 7px;
    padding: 5px 14px;
    font-size: 12.5px;
    font-weight: 600;
    text-shadow: none;
    box-shadow: none;
}
"""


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


def get_system_info() -> list[tuple[str, str]]:
    kernel = platform.release()
    wm_ver = "Wayfire"
    try:
        out = subprocess.check_output(["wayfire", "--version"], text=True, stderr=subprocess.DEVNULL)
        first_line = out.splitlines()[0] if out else ""
        if first_line:
            wm_ver = "Wayfire " + first_line.split("-")[0]
    except Exception:
        pass

    cpu = "Desconhecido"
    try:
        with open("/proc/cpuinfo", "r", encoding="utf-8") as f:
            for line in f:
                if line.startswith("model name"):
                    cpu = line.split(":", 1)[1].strip()
                    cpu = cpu.replace("(R)", "").replace("(TM)", "").replace("  ", " ")
                    break
    except OSError:
        pass

    mem = "Desconhecido"
    try:
        with open("/proc/meminfo", "r", encoding="utf-8") as f:
            for line in f:
                if line.startswith("MemTotal:"):
                    kb = int(line.split()[1])
                    gb = round(kb / (1024 * 1024))
                    mem = f"{gb} GB"
                    break
    except OSError:
        pass

    return [
        ("WM", wm_ver),
        ("Kernel", kernel),
        ("CPU", cpu),
        ("Memória", mem),
    ]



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


class ArchMenuWindow(Gtk.ApplicationWindow):
    def __init__(self, app: Gtk.Application):
        super().__init__(application=app, title="Menu Arch")
        self.set_decorated(False)
        self.set_resizable(True)
        self._pending_cmd: list[str] | None = None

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

        self.card = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        self.card.add_css_class("popover-card")
        self.card.set_halign(Gtk.Align.START)
        self.card.set_valign(Gtk.Align.START)
        self.card.set_margin_top(6)
        self.card.set_margin_start(6)
        backdrop.append(self.card)

        click_ctrl = Gtk.GestureClick.new()
        click_ctrl.set_button(0)
        click_ctrl.connect("pressed", self._on_backdrop_click)
        self.add_controller(click_ctrl)

        self.stack = Gtk.Stack()
        self.stack.set_transition_type(Gtk.StackTransitionType.CROSSFADE)
        self.stack.set_transition_duration(120)
        self.stack.set_vhomogeneous(False)
        self.stack.set_hhomogeneous(False)
        self.card.append(self.stack)

        self.stack.add_named(self._build_main_menu(), "menu")
        self.stack.add_named(self._build_about_view(), "about")
        self.confirm_box, self.confirm_title, self.confirm_desc, self.confirm_ok_btn = (
            self._build_confirm_view()
        )
        self.stack.add_named(self.confirm_box, "confirm")
        self.stack.set_visible_child_name("menu")

    def _on_backdrop_click(self, _gesture, _n_press, x, y) -> None:
        picked = self.pick(x, y, Gtk.PickFlags.DEFAULT)
        inside = (picked is self.card) or (picked is not None and picked.is_ancestor(self.card))
        if not inside:
            self.close()

    def _on_key_pressed(self, _ctrl, keyval, _keycode, _state) -> bool:
        if keyval == Gdk.KEY_Escape:
            if self.stack.get_visible_child_name() != "menu":
                self.stack.set_visible_child_name("menu")
            else:
                self.close()
            return True
        return False

    def _make_item(self, icon: str, label: str, callback=None, hint: str | None = None, sensitive: bool = True) -> Gtk.Button:
        btn = Gtk.Button()
        btn.add_css_class("menu-item")
        btn.set_sensitive(sensitive)

        row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=9)
        row.set_valign(Gtk.Align.CENTER)

        ico = Gtk.Label(label=icon)
        ico.add_css_class("item-icon")
        row.append(ico)

        txt = Gtk.Label(label=label, xalign=0)
        txt.set_hexpand(True)
        row.append(txt)

        if hint:
            h = Gtk.Label(label=hint)
            h.add_css_class("item-hint")
            row.append(h)

        btn.set_child(row)
        if callback is not None:
            btn.connect("clicked", callback)
        return btn

    def _make_sep(self) -> Gtk.Separator:
        sep = Gtk.Separator(orientation=Gtk.Orientation.HORIZONTAL)
        sep.add_css_class("menu-sep")
        return sep

    def _build_main_menu(self) -> Gtk.Box:
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)
        box.add_css_class("menu-root")
        box.set_size_request(242, -1)

        box.append(self._make_item("󰣇", "Sobre Este Arch", self._show_about))
        box.append(self._make_sep())
        box.append(self._make_item("󰒓", "Ajustes do Sistema...", self._open_settings))
        box.append(self._make_item("󰑐", "Reiniciar Painel Superior", self._restart_waybar, hint="Super+Shift+B"))
        box.append(self._make_item("󰑐", "Reiniciar Dock", self._restart_dock))
        box.append(self._make_sep())
        box.append(
            self._make_item(
                "󰜉",
                "Reiniciar...",
                lambda _b: self._ask_confirm(
                    "Reiniciar o computador?",
                    "Todos os aplicativos abertos serão encerrados.",
                    "Reiniciar",
                    ["systemctl", "reboot"],
                ),
            )
        )
        box.append(
            self._make_item(
                "󰐥",
                "Desligar...",
                lambda _b: self._ask_confirm(
                    "Desligar o computador?",
                    "Todos os aplicativos abertos serão encerrados.",
                    "Desligar",
                    ["systemctl", "poweroff"],
                ),
            )
        )
        box.append(self._make_sep())
        box.append(self._make_item("󰌾", "Bloquear Tela", self._lock_screen, hint="Super+L"))
        box.append(
            self._make_item(
                "󰍃",
                "Finalizar Sessão...",
                lambda _b: self._ask_confirm(
                    "Finalizar sessão do Wayfire?",
                    "Você voltará para a tela de login.",
                    "Sair",
                    ["sh", "-c", "pkill -TERM wayfire"],
                ),
            )
        )
        return box

    def _build_about_view(self) -> Gtk.Box:
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        box.add_css_class("panel-box")
        box.set_size_request(280, -1)

        logo = Gtk.Label(label="󰣇")
        logo.add_css_class("about-logo")
        box.append(logo)

        title = Gtk.Label(label="Arch Linux")
        title.add_css_class("about-title")
        box.append(title)

        sub = Gtk.Label(label="Snow Leopard Modernized")
        sub.add_css_class("about-sub")
        box.append(sub)

        grid = Gtk.Grid(column_spacing=12, row_spacing=4)
        grid.set_margin_bottom(10)
        for i, (k, v) in enumerate(get_system_info()):
            kl = Gtk.Label(label=k, xalign=1)
            kl.add_css_class("spec-key")
            vl = Gtk.Label(label=v, xalign=0)
            vl.add_css_class("spec-val")
            vl.set_wrap(True)
            vl.set_max_width_chars(24)
            grid.attach(kl, 0, i, 1, 1)
            grid.attach(vl, 1, i, 1, 1)
        box.append(grid)

        back = Gtk.Button(label="Voltar")
        back.add_css_class("silver-btn")
        back.set_halign(Gtk.Align.CENTER)
        back.connect("clicked", lambda _b: self.stack.set_visible_child_name("menu"))
        box.append(back)
        return box

    def _build_confirm_view(self):
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=4)
        box.add_css_class("panel-box")
        box.set_size_request(264, -1)

        title = Gtk.Label(label="", xalign=0)
        title.add_css_class("confirm-title")
        box.append(title)

        desc = Gtk.Label(label="", xalign=0)
        desc.add_css_class("confirm-desc")
        desc.set_wrap(True)
        box.append(desc)

        actions = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=8)
        actions.set_halign(Gtk.Align.END)

        cancel_btn = Gtk.Button(label="Cancelar")
        cancel_btn.add_css_class("silver-btn")
        cancel_btn.connect("clicked", lambda _b: self.stack.set_visible_child_name("menu"))
        actions.append(cancel_btn)

        ok_btn = Gtk.Button(label="Confirmar")
        ok_btn.add_css_class("aqua-btn")
        ok_btn.connect("clicked", self._run_confirmed)
        actions.append(ok_btn)

        box.append(actions)
        return box, title, desc, ok_btn

    def _show_about(self, _btn: Gtk.Button) -> None:
        self.stack.set_visible_child_name("about")

    def _open_settings(self, _btn: Gtk.Button) -> None:
        self.close()
        subprocess.Popen(
            [os.path.expanduser("~/.local/bin/snowleopard-settings")],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
        )

    def _restart_waybar(self, _btn: Gtk.Button) -> None:
        self.close()
        subprocess.Popen(
            [os.path.expanduser("~/.local/bin/snowleopard-restart-waybar")],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
        )

    def _restart_dock(self, _btn: Gtk.Button) -> None:
        self.close()
        subprocess.Popen(
            [os.path.expanduser("~/.local/bin/snowleopard-restart-dock")],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
        )

    def _lock_screen(self, _btn: Gtk.Button) -> None:
        self.close()
        subprocess.Popen(
            [os.path.expanduser("~/.local/bin/snowleopard-lock")],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
        )

    def _ask_confirm(self, title: str, desc: str, ok_label: str, cmd: list[str]) -> None:
        self._pending_cmd = cmd
        self.confirm_title.set_label(title)
        self.confirm_desc.set_label(desc)
        self.confirm_ok_btn.set_label(ok_label)
        self.stack.set_visible_child_name("confirm")

    def _run_confirmed(self, _btn: Gtk.Button) -> None:
        cmd = self._pending_cmd
        self.close()
        if cmd:
            subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class ArchMenuApp(Gtk.Application):
    def __init__(self):
        super().__init__(application_id=APP_ID)

    def do_activate(self):
        sys.path.insert(0, os.path.expanduser("~/.config/snowleopard"))
        from theme_lib import accent_palette, load_settings
        cfg = load_settings()
        dark = bool(cfg.get("dark_mode", False))
        blur_off = (cfg.get("blur_mode", "static") == "off")
        pal = accent_palette(cfg.get("accent_color", "#2080eb"))
        dark_bg = "linear-gradient(to bottom, #2c2c2c 0%, #202020 100%)" if blur_off else "linear-gradient(to bottom, rgba(44, 44, 44, 0.72) 0%, rgba(30, 30, 30, 0.68) 100%)"
        dark_css = f"""
        window {{ color: #f0f0f0; }}
        .popover-card {{
            background: {dark_bg};
            border: 1px solid rgba(255, 255, 255, 0.14);
            box-shadow: 0 16px 40px rgba(0, 0, 0, 0.54), inset 0 1px 0 rgba(255, 255, 255, 0.10);
        }}
        button.menu-item {{ color: #f0f0f0; }}
        .item-icon {{ color: #b4b4b4; }}
        .item-hint {{ color: #9a9a9a; }}
        separator.menu-sep {{ background: rgba(255, 255, 255, 0.11); }}
        .about-title, .spec-val {{ color: #f4f4f4; }}
        .about-sub, .spec-key {{ color: #a4a4a4; }}
        """ if dark else ("""
        .popover-card {
            background: linear-gradient(to bottom, #f7f7f9 0%, #eceef2 100%);
            border: 1px solid rgba(0, 0, 0, 0.14);
        }
        """ if blur_off else "")
        acc_css = f"""
        .about-logo {{ color: {pal['base']}; }}
        button.menu-item:hover, button.aqua-btn {{
            background: {pal['base']};
            border-color: transparent;
            color: #ffffff;
        }}
        """
        provider = Gtk.CssProvider()
        provider.load_from_data((CSS + "\n" + dark_css + "\n" + acc_css).encode("utf-8"))
        Gtk.StyleContext.add_provider_for_display(
            Gdk.Display.get_default(),
            provider,
            Gtk.STYLE_PROVIDER_PRIORITY_USER,
        )
        win = ArchMenuWindow(self)
        win.present()


def main() -> None:
    if toggle_existing_instance():
        return

    sys.path.insert(0, os.path.expanduser("~/.config/snowleopard"))
    from theme_lib import close_other_popovers
    close_other_popovers("arch-menu")

    write_pid()

    def handle_sig(_signum, _frame):
        cleanup_pid()
        sys.exit(0)

    signal.signal(signal.SIGTERM, handle_sig)
    signal.signal(signal.SIGINT, handle_sig)

    try:
        app = ArchMenuApp()
        app.run(None)
    finally:
        cleanup_pid()


if __name__ == "__main__":
    main()
