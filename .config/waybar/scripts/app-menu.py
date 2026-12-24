#!/usr/bin/env python3
"""Snow Leopard / macOS Contextual Top Menu Bar Popover (GTK4 LayerShell, Light & Dark)."""

import ctypes
import os
import signal
import subprocess
import sys
import threading
import time

try:
    ctypes.CDLL("libgtk4-layer-shell.so.0")
except OSError:
    try:
        ctypes.CDLL("libgtk4-layer-shell.so")
    except OSError:
        pass

sys.path.insert(0, os.path.expanduser("~/.config/snowleopard"))
from theme_lib import close_other_popovers, find_desktop_actions, get_locale_code, load_locale, load_settings, save_settings, wayfire_call

import gi

gi.require_version("Gtk", "4.0")
gi.require_version("Gdk", "4.0")
gi.require_version("Pango", "1.0")
from gi.repository import Gdk, Gtk, Pango

try:
    gi.require_version("Gtk4LayerShell", "1.0")
    from gi.repository import Gtk4LayerShell as LayerShell

    HAS_LAYER_SHELL = True
except Exception:
    LayerShell = None
    HAS_LAYER_SHELL = False

WTYPE_BIN = os.path.expanduser("~/.local/bin/wtype")
RT_DIR = os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
PID_FILE = os.path.join(RT_DIR, "snowleopard-app-menu.pid")
LAST_MENU_FILE = os.path.join(RT_DIR, "snowleopard-app-menu.last")

CSS_LIGHT = """
window { background: transparent; color: #141820; font-family: "Inter", sans-serif; font-size: 13px; }
.popover-card {
    background: linear-gradient(to bottom, rgba(246, 248, 252, 0.64) 0%, rgba(238, 242, 248, 0.58) 100%);
    backdrop-filter: blur(26px);
    border-radius: 12px;
    border: 1px solid rgba(255, 255, 255, 0.68);
    box-shadow: 0 8px 24px rgba(0, 0, 0, 0.18), inset 0 1px 0 rgba(255, 255, 255, 0.72);
}
.menu-root { padding: 6px 5px; }
button.menu-item {
    box-shadow: none; background-image: none; min-height: 0; outline: none;
    background: transparent; border: 1px solid transparent; border-radius: 6px;
    padding: 5px 11px; margin: 1px 0; color: #141820; font-weight: 500;
}
button.menu-item:hover {
    background: #2080eb;
    border-color: transparent; color: #ffffff;
    text-shadow: none;
}
button.menu-item:hover .item-hint { color: #ffffff; }
button.menu-item:disabled { opacity: 0.45; }
.item-hint { font-size: 11px; color: rgba(20, 24, 32, 0.55); font-weight: 500; }
.menu-hdr { font-size: 11px; font-weight: 700; color: rgba(20, 24, 32, 0.62); padding: 3px 11px 4px 11px; }
separator.menu-sep { background: rgba(20, 30, 46, 0.14); min-height: 1px; margin: 5px 8px; }
"""

CSS_DARK = """
window { background: transparent; color: #edf1f8; font-family: "Inter", sans-serif; font-size: 13px; }
.popover-card {
    background: linear-gradient(to bottom, rgba(38, 42, 52, 0.68) 0%, rgba(26, 29, 36, 0.64) 100%);
    backdrop-filter: blur(26px);
    border-radius: 12px;
    border: 1px solid rgba(255, 255, 255, 0.16);
    box-shadow: 0 14px 36px rgba(0, 0, 0, 0.52), inset 0 1px 0 rgba(255, 255, 255, 0.12);
}
.menu-root { padding: 6px 5px; }
button.menu-item {
    box-shadow: none; background-image: none; min-height: 0; outline: none;
    background: transparent; border: 1px solid transparent; border-radius: 6px;
    padding: 5px 11px; margin: 1px 0; color: #edf1f8; font-weight: 500;
}
button.menu-item:hover {
    background: #2080eb;
    border-color: transparent; color: #ffffff;
    text-shadow: none;
}
button.menu-item:hover .item-hint { color: #ffffff; }
button.menu-item:disabled { opacity: 0.45; }
.item-hint { font-size: 11px; color: rgba(237, 241, 248, 0.58); font-weight: 500; }
.menu-hdr { font-size: 11px; font-weight: 700; color: rgba(237, 241, 248, 0.65); padding: 3px 11px 4px 11px; }
separator.menu-sep { background: rgba(255, 255, 255, 0.12); min-height: 1px; margin: 5px 8px; }
"""

APP_LAUNCH_MAP = {
    "kitty": ("Terminal", "kitty"),
    "thunar": ("Arquivos", "thunar"),
    "antigravity": ("Antigravity", os.path.expanduser("~/.local/share/antigravity/antigravity")),
    "zen": ("Zen Browser", "/opt/zen-browser-bin/zen-bin"),
    "code-oss": ("VS Code", "code-oss"),
    "vlc": ("VLC", "vlc"),
    "discord": ("Discord", "discord"),
    "firefox": ("Firefox", "firefox"),
    "google-chrome": ("Google Chrome", "google-chrome-stable"),
    "com.snowleopard.settings": ("Ajustes do Sistema", os.path.expanduser("~/.local/bin/snowleopard-settings")),
}

MENU_X_OFFSETS = {
    "app": 46,
    "file": 140,
    "edit": 212,
    "view": 274,
    "window": 356,
}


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


def run_bg(cmd: str) -> None:
    try:
        subprocess.Popen(["sh", "-c", cmd], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    except Exception:
        pass


def send_shortcut(vid: int | None, mods: list[str], key: str) -> None:
    """Refocus target window after popover closes and dispatch real Wayland keystroke via wtype."""
    if not os.path.exists(WTYPE_BIN):
        return

    def _worker():
        if vid is not None:
            wayfire_call("window-rules/focus-view", {"id": vid})
        time.sleep(0.075)
        args = [WTYPE_BIN]
        for m in mods:
            args += ["-M", m]
        args += ["-k", key]
        for m in reversed(mods):
            args += ["-m", m]
        subprocess.run(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)

    threading.Thread(target=_worker, daemon=True).start()


def get_focused_info() -> tuple[int | None, str, str, dict]:
    res = wayfire_call("window-rules/get-focused-view") or {}
    info = res.get("info") if isinstance(res, dict) else None
    if not isinstance(info, dict) or not info.get("id"):
        return None, "", "Desktop", {}
    vid = info.get("id")
    app_id = (info.get("app-id") or "").strip()
    title = (info.get("title") or app_id or "Desktop").strip()
    return vid, app_id, title, info


class ContextualMenuWindow(Gtk.ApplicationWindow):
    def __init__(self, app: Gtk.Application, menu_kind: str):
        super().__init__(application=app, title="Menu")
        self.menu_kind = menu_kind
        self.set_decorated(False)
        self.set_resizable(True)

        self._cm = cursor_monitor()
        if HAS_LAYER_SHELL and LayerShell is not None:
            LayerShell.init_for_window(self)
            if self._cm and self._cm[0] is not None:
                LayerShell.set_monitor(self, self._cm[0])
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

        self.card = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)
        self.card.add_css_class("popover-card")
        self.card.set_size_request(264, -1)
        self.card.set_halign(Gtk.Align.START)
        self.card.set_valign(Gtk.Align.START)
        self.card.set_margin_top(6)
        ml = self._compute_menu_x(menu_kind)
        self.card.set_margin_start(ml)
        backdrop.append(self.card)

        click_ctrl = Gtk.GestureClick.new()
        click_ctrl.set_button(0)
        click_ctrl.connect("pressed", self._on_backdrop_click)
        self.add_controller(click_ctrl)

        self.menu_box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0)
        self.menu_box.add_css_class("menu-root")
        self.card.append(self.menu_box)

        self._populate()

    def _compute_menu_x(self, menu_kind: str) -> int:
        """Compute exact Waybar button X using Pango metrics matching waybar/style.css."""
        try:
            cfg = load_settings()
            lang_code = get_locale_code(cfg)
            loc = load_locale(lang_code)
            _vid, app_id, _title, _info = get_focused_info()
            aid_l = app_id.lower()
            is_pt = lang_code.startswith("pt")
            if aid_l == "thunar":
                app_label = "Arquivos" if is_pt else "Files"
            elif aid_l in ("com.snowleopard.settings", "snowleopard-settings"):
                app_label = "Ajustes do Sistema" if is_pt else "System Settings"
            else:
                app_label = APP_LAUNCH_MAP.get(aid_l, (app_id or "Desktop", ""))[0]

            probe = Gtk.Label()

            def px_w(text: str, desc_str: str) -> int:
                lay = probe.create_pango_layout(text)
                lay.set_font_description(Pango.FontDescription.from_string(desc_str))
                w, _h = lay.get_pixel_size()
                return int(w)

            launcher_w = 4 + 14 + px_w("󰣇", "JetBrainsMono Nerd Font Propo 20px") + 12 + 2
            app_font, item_font = "Inter Bold 13.5px", "Inter Medium 13.5px"
            app_ml, app_pl, app_pr, app_mr = 0, 10, 10, 2
            it_ml, it_pl, it_pr, it_mr = 1, 9, 9, 1

            slots = [
                ("app", app_label, app_font, app_ml, app_pl, app_pr, app_mr),
                ("file", loc.get("menu.file", "Arquivo"), item_font, it_ml, it_pl, it_pr, it_mr),
                ("edit", loc.get("menu.edit", "Editar"), item_font, it_ml, it_pl, it_pr, it_mr),
                ("view", loc.get("menu.view", "Visualizar"), item_font, it_ml, it_pl, it_pr, it_mr),
                ("window", loc.get("menu.window", "Janela"), item_font, it_ml, it_pl, it_pr, it_mr),
            ]
            x = launcher_w
            for slot_k, label, font_s, ml_s, pl_s, pr_s, mr_s in slots:
                bw = pl_s + px_w(label, font_s) + pr_s
                box_x = x + ml_s
                if slot_k == menu_kind:
                    out_w = int(self._cm[2]) if self._cm else 1920
                    return max(4, min(out_w - 270, box_x))
                x += ml_s + bw + mr_s
        except Exception:
            pass
        return MENU_X_OFFSETS.get(menu_kind, 136)

    def _on_backdrop_click(self, _gesture, _n_press, x, y) -> None:
        picked = self.pick(x, y, Gtk.PickFlags.DEFAULT)
        inside = (picked is self.card) or (picked is not None and picked.is_ancestor(self.card))
        if not inside:
            self.close()

    def _add_header(self, text: str) -> None:
        lbl = Gtk.Label(label=text)
        lbl.add_css_class("menu-hdr")
        lbl.set_halign(Gtk.Align.START)
        self.menu_box.append(lbl)

    def _add_sep(self) -> None:
        sep = Gtk.Separator(orientation=Gtk.Orientation.HORIZONTAL)
        sep.add_css_class("menu-sep")
        self.menu_box.append(sep)

    def _add_item(self, label: str, hint: str, callback, enabled: bool = True) -> None:
        btn = Gtk.Button()
        btn.add_css_class("menu-item")
        btn.set_sensitive(enabled)
        row = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=12)
        lbl = Gtk.Label(label=label)
        lbl.set_halign(Gtk.Align.START)
        lbl.set_hexpand(True)
        row.append(lbl)
        if hint:
            h = Gtk.Label(label=hint)
            h.add_css_class("item-hint")
            row.append(h)
        btn.set_child(row)
        btn.connect("clicked", lambda *_: (self.close(), callback()))
        self.menu_box.append(btn)

    def _populate(self) -> None:
        vid, app_id, _title, info = get_focused_info()
        aid_l = app_id.lower()
        friendly, launch_cmd = APP_LAUNCH_MAP.get(aid_l, (app_id or "Desktop", ""))
        has_win = vid is not None
        desktop_actions = find_desktop_actions(friendly, app_id, launch_cmd) if app_id else []

        # ------------------------------------------------------------------
        # 1. ACTIVE APP NAME MENU: ONLY Hide & Quit (no Settings, no duplicate New Window)
        # ------------------------------------------------------------------
        if self.menu_kind == "app":
            self._add_header(friendly.upper())
            self._add_item(
                f"Ocultar {friendly}",
                "Super+H",
                lambda: wayfire_call("wm-actions/set-minimized", {"view_id": vid, "state": True}),
                enabled=has_win,
            )
            self._add_sep()
            self._add_item(
                f"Encerrar {friendly}",
                "Super+Q",
                lambda: wayfire_call("window-rules/close-view", {"id": vid}),
                enabled=has_win,
            )
            return

        # ------------------------------------------------------------------
        # 2. FILE ("Arquivo") — Mirrors each app's actual File menu
        # ------------------------------------------------------------------
        if self.menu_kind == "file":
            if aid_l == "thunar":
                self._add_item("Nova Aba", "Ctrl+T", lambda: send_shortcut(vid, ["ctrl"], "t"), enabled=has_win)
                self._add_item("Nova Janela", "Ctrl+N", lambda: send_shortcut(vid, ["ctrl"], "n"), enabled=has_win)
                self._add_item("Criar Pasta...", "Ctrl+Shift+N", lambda: send_shortcut(vid, ["ctrl", "shift"], "n"), enabled=has_win)
                self._add_sep()
                self._add_item("Propriedades...", "Alt+Enter", lambda: send_shortcut(vid, ["alt"], "Return"), enabled=has_win)
                self._add_item("Abrir Pasta Pessoal", "Alt+Home", lambda: send_shortcut(vid, ["alt"], "Home"), enabled=has_win)
                self._add_sep()
                self._add_item("Fechar Aba", "Ctrl+W", lambda: send_shortcut(vid, ["ctrl"], "w"), enabled=has_win)
                self._add_item("Fechar Janela", "Super+Q", lambda: wayfire_call("window-rules/close-view", {"id": vid}), enabled=has_win)
            elif aid_l in ("zen", "firefox", "google-chrome"):
                self._add_item("Nova Aba", "Ctrl+T", lambda: send_shortcut(vid, ["ctrl"], "t"), enabled=has_win)
                self._add_item("Nova Janela", "Ctrl+N", lambda: send_shortcut(vid, ["ctrl"], "n"), enabled=has_win)
                if desktop_actions:
                    for act in desktop_actions:
                        if "priv" in act["name"].lower() or "anônim" in act["name"].lower() or "anonim" in act["name"].lower() or "incognito" in act["name"].lower():
                            self._add_item(act["name"], "Ctrl+Shift+P", lambda c=act["exec"]: run_bg(c))
                            break
                else:
                    self._add_item("Nova Janela Privativa", "Ctrl+Shift+P", lambda: send_shortcut(vid, ["ctrl", "shift"], "p"), enabled=has_win)
                self._add_item("Reabrir Aba Fechada", "Ctrl+Shift+T", lambda: send_shortcut(vid, ["ctrl", "shift"], "t"), enabled=has_win)
                self._add_sep()
                self._add_item("Abrir Arquivo...", "Ctrl+O", lambda: send_shortcut(vid, ["ctrl"], "o"), enabled=has_win)
                self._add_item("Salvar Página Como...", "Ctrl+S", lambda: send_shortcut(vid, ["ctrl"], "s"), enabled=has_win)
                self._add_item("Imprimir...", "Ctrl+P", lambda: send_shortcut(vid, ["ctrl"], "p"), enabled=has_win)
                self._add_sep()
                self._add_item("Fechar Aba", "Ctrl+W", lambda: send_shortcut(vid, ["ctrl"], "w"), enabled=has_win)
                self._add_item("Fechar Janela", "Super+Q", lambda: wayfire_call("window-rules/close-view", {"id": vid}), enabled=has_win)
            elif aid_l in ("antigravity", "code-oss"):
                self._add_item("Novo Arquivo", "Ctrl+N", lambda: send_shortcut(vid, ["ctrl"], "n"), enabled=has_win)
                self._add_item("Nova Janela", "Ctrl+Shift+N", lambda: send_shortcut(vid, ["ctrl", "shift"], "n"), enabled=has_win)
                self._add_item("Abrir Arquivo...", "Ctrl+O", lambda: send_shortcut(vid, ["ctrl"], "o"), enabled=has_win)
                self._add_sep()
                self._add_item("Salvar", "Ctrl+S", lambda: send_shortcut(vid, ["ctrl"], "s"), enabled=has_win)
                self._add_item("Salvar Como...", "Ctrl+Shift+S", lambda: send_shortcut(vid, ["ctrl", "shift"], "s"), enabled=has_win)
                self._add_sep()
                self._add_item("Fechar Editor", "Ctrl+W", lambda: send_shortcut(vid, ["ctrl"], "w"), enabled=has_win)
                self._add_item("Fechar Janela", "Super+Q", lambda: wayfire_call("window-rules/close-view", {"id": vid}), enabled=has_win)
            elif aid_l == "kitty":
                self._add_item("Nova Aba", "Ctrl+Shift+T", lambda: send_shortcut(vid, ["ctrl", "shift"], "t"), enabled=has_win)
                self._add_item("Nova Janela", "Ctrl+Shift+N", lambda: send_shortcut(vid, ["ctrl", "shift"], "n"), enabled=has_win)
                self._add_sep()
                self._add_item("Fechar Aba", "Ctrl+Shift+W", lambda: send_shortcut(vid, ["ctrl", "shift"], "w"), enabled=has_win)
                self._add_item("Fechar Janela", "Super+Q", lambda: wayfire_call("window-rules/close-view", {"id": vid}), enabled=has_win)
            else:
                if launch_cmd:
                    self._add_item(f"Nova Janela ({friendly})", "", lambda: run_bg(launch_cmd))
                if desktop_actions:
                    for act in desktop_actions[:3]:
                        self._add_item(act["name"], "", lambda c=act["exec"]: run_bg(c))
                if not has_win:
                    self._add_item("Abrir Arquivos", "Super+E", lambda: run_bg("thunar"))
                    self._add_item("Novo Terminal", "Super+T", lambda: run_bg("kitty"))
                    self._add_item("Capturar Tela...", "Print", lambda: run_bg(os.path.expanduser("~/.local/bin/snowleopard-screenshot")))
                if has_win:
                    self._add_sep()
                    self._add_item("Fechar Janela", "Super+Q", lambda: wayfire_call("window-rules/close-view", {"id": vid}))
            return

        # ------------------------------------------------------------------
        # 3. EDIT ("Editar") — App-specific editing shortcuts
        # ------------------------------------------------------------------
        if self.menu_kind == "edit":
            if aid_l == "thunar":
                self._add_item("Recortar", "Ctrl+X", lambda: send_shortcut(vid, ["ctrl"], "x"), enabled=has_win)
                self._add_item("Copiar", "Ctrl+C", lambda: send_shortcut(vid, ["ctrl"], "c"), enabled=has_win)
                self._add_item("Colar", "Ctrl+V", lambda: send_shortcut(vid, ["ctrl"], "v"), enabled=has_win)
                self._add_item("Mover para Lixeira", "Del", lambda: send_shortcut(vid, [], "Delete"), enabled=has_win)
                self._add_sep()
                self._add_item("Renomear...", "F2", lambda: send_shortcut(vid, [], "F2"), enabled=has_win)
                self._add_item("Selecionar Tudo", "Ctrl+A", lambda: send_shortcut(vid, ["ctrl"], "a"), enabled=has_win)
                self._add_sep()
                self._add_item("Localizar Arquivos...", "Ctrl+F", lambda: send_shortcut(vid, ["ctrl"], "f"), enabled=has_win)
                self._add_item("Preferências do Arquivos...", "", lambda: run_bg("thunar-settings"))
            elif aid_l == "kitty":
                self._add_item("Copiar", "Ctrl+Shift+C", lambda: send_shortcut(vid, ["ctrl", "shift"], "c"), enabled=has_win)
                self._add_item("Colar", "Ctrl+Shift+V", lambda: send_shortcut(vid, ["ctrl", "shift"], "v"), enabled=has_win)
                self._add_sep()
                self._add_item("Limpar Tela", "Ctrl+L", lambda: send_shortcut(vid, ["ctrl"], "l"), enabled=has_win)
            elif has_win:
                self._add_item("Desfazer", "Ctrl+Z", lambda: send_shortcut(vid, ["ctrl"], "z"))
                self._add_item("Refazer", "Ctrl+Shift+Z", lambda: send_shortcut(vid, ["ctrl", "shift"], "z"))
                self._add_sep()
                self._add_item("Recortar", "Ctrl+X", lambda: send_shortcut(vid, ["ctrl"], "x"))
                self._add_item("Copiar", "Ctrl+C", lambda: send_shortcut(vid, ["ctrl"], "c"))
                self._add_item("Colar", "Ctrl+V", lambda: send_shortcut(vid, ["ctrl"], "v"))
                self._add_item("Selecionar Tudo", "Ctrl+A", lambda: send_shortcut(vid, ["ctrl"], "a"))
                self._add_sep()
                self._add_item("Localizar...", "Ctrl+F", lambda: send_shortcut(vid, ["ctrl"], "f"))
                if aid_l in ("antigravity", "code-oss"):
                    self._add_item("Substituir...", "Ctrl+H", lambda: send_shortcut(vid, ["ctrl"], "h"))
                    self._add_item("Buscar em Arquivos", "Ctrl+Shift+F", lambda: send_shortcut(vid, ["ctrl", "shift"], "f"))
            else:
                self._add_item("Buscar no Spotlight...", "Super+Espaço", lambda: run_bg(os.path.expanduser("~/.local/bin/snowleopard-spotlight")))
                self._add_item("Abrir Launchpad", "Super+A", lambda: run_bg(os.path.expanduser("~/.local/bin/snowleopard-launchpad") + " --toggle"))
                self._add_sep()
                self._add_item("Limpar Área de Transferência", "", lambda: run_bg("wl-copy --clear"))
            return

        # ------------------------------------------------------------------
        # 4. VIEW ("Visualizar") — Real view controls per app + desktop views
        # ------------------------------------------------------------------
        if self.menu_kind == "view":
            is_fs = bool(info.get("fullscreen", False))
            if aid_l == "thunar":
                self._add_item("Visualizar como Ícones", "Ctrl+1", lambda: send_shortcut(vid, ["ctrl"], "1"), enabled=has_win)
                self._add_item("Lista Detalhada", "Ctrl+2", lambda: send_shortcut(vid, ["ctrl"], "2"), enabled=has_win)
                self._add_item("Lista Compacta", "Ctrl+3", lambda: send_shortcut(vid, ["ctrl"], "3"), enabled=has_win)
                self._add_sep()
                self._add_item("Mostrar Arquivos Ocultos", "Ctrl+H", lambda: send_shortcut(vid, ["ctrl"], "h"), enabled=has_win)
                self._add_item("Painel Lateral (Atalhos)", "Ctrl+B", lambda: send_shortcut(vid, ["ctrl"], "b"), enabled=has_win)
                self._add_item("Dividir Tela", "F3", lambda: send_shortcut(vid, [], "F3"), enabled=has_win)
                self._add_item("Barra de Menus Interna", "Ctrl+M", lambda: send_shortcut(vid, ["ctrl"], "m"), enabled=has_win)
                self._add_sep()
                self._add_item("Aumentar Zoom", "Ctrl++", lambda: send_shortcut(vid, ["ctrl"], "equal"), enabled=has_win)
                self._add_item("Diminuir Zoom", "Ctrl+-", lambda: send_shortcut(vid, ["ctrl"], "minus"), enabled=has_win)
                self._add_item("Recarregar", "F5", lambda: send_shortcut(vid, [], "F5"), enabled=has_win)
            elif aid_l in ("zen", "firefox", "google-chrome"):
                self._add_item("Recarregar Página", "Ctrl+R", lambda: send_shortcut(vid, ["ctrl"], "r"), enabled=has_win)
                self._add_item("Mais Zoom", "Ctrl++", lambda: send_shortcut(vid, ["ctrl"], "equal"), enabled=has_win)
                self._add_item("Menos Zoom", "Ctrl+-", lambda: send_shortcut(vid, ["ctrl"], "minus"), enabled=has_win)
                self._add_item("Tamanho Real", "Ctrl+0", lambda: send_shortcut(vid, ["ctrl"], "0"), enabled=has_win)
                self._add_sep()
                self._add_item("Ferramentas do Desenvolvedor", "F12", lambda: send_shortcut(vid, [], "F12"), enabled=has_win)
                self._add_item("Sair da Tela Cheia" if is_fs else "Tela Cheia", "Super+Shift+F", lambda: wayfire_call("wm-actions/set-fullscreen", {"view_id": vid, "state": not is_fs}), enabled=has_win)
            elif aid_l in ("antigravity", "code-oss"):
                self._add_item("Paleta de Comandos...", "Ctrl+Shift+P", lambda: send_shortcut(vid, ["ctrl", "shift"], "p"), enabled=has_win)
                self._add_item("Barra Lateral", "Ctrl+B", lambda: send_shortcut(vid, ["ctrl"], "b"), enabled=has_win)
                self._add_item("Terminal Integrado", "Ctrl+J", lambda: send_shortcut(vid, ["ctrl"], "j"), enabled=has_win)
                self._add_sep()
                self._add_item("Aumentar Zoom", "Ctrl++", lambda: send_shortcut(vid, ["ctrl"], "equal"), enabled=has_win)
                self._add_item("Diminuir Zoom", "Ctrl+-", lambda: send_shortcut(vid, ["ctrl"], "minus"), enabled=has_win)
                self._add_item("Sair da Tela Cheia" if is_fs else "Tela Cheia", "Super+Shift+F", lambda: wayfire_call("wm-actions/set-fullscreen", {"view_id": vid, "state": not is_fs}), enabled=has_win)
            else:
                self._add_item("Sair da Tela Cheia" if is_fs else "Entrar em Tela Cheia", "Super+Shift+F", lambda: wayfire_call("wm-actions/set-fullscreen", {"view_id": vid, "state": not is_fs}), enabled=has_win)
                self._add_item("Mission Control (Visão Geral)", "Super+Tab", lambda: run_bg(os.path.expanduser("~/.local/bin/snowleopard-mission-control") + " --toggle"))
                self._add_item("Todos os Workspaces (Expo)", "Super+`", lambda: wayfire_call("expo/toggle"))
            self._add_sep()
            cfg = load_settings()
            dark_now = bool(cfg.get("dark_mode", False))

            def toggle_dark():
                c = load_settings()
                c["dark_mode"] = not bool(c.get("dark_mode", False))
                save_settings(c)
                run_bg(os.path.expanduser("~/.local/bin/snowleopard-apply-theme"))

            self._add_item("Mudar para Modo Claro" if dark_now else "Mudar para Modo Escuro", "", toggle_dark)
            return

        # ------------------------------------------------------------------
        # 5. WINDOW ("Janela")
        # ------------------------------------------------------------------
        if self.menu_kind == "window":
            self._add_item("Minimizar", "Super+H", lambda: wayfire_call("wm-actions/set-minimized", {"view_id": vid, "state": True}), enabled=has_win)
            self._add_item("Maximizar / Restaurar", "Super+F11", lambda: wayfire_call("grid/slot_c", {"view_id": vid}), enabled=has_win)
            self._add_sep()
            self._add_item("Encaixar à Esquerda", "Super+←", lambda: wayfire_call("grid/slot_l", {"view_id": vid}), enabled=has_win)
            self._add_item("Encaixar à Direita", "Super+→", lambda: wayfire_call("grid/slot_r", {"view_id": vid}), enabled=has_win)
            self._add_item(
                "Sempre no Topo",
                "",
                lambda: wayfire_call("wm-actions/set-always-on-top", {"view_id": vid, "state": not bool(info.get("always-on-top", False))}),
                enabled=has_win,
            )
            if aid_l == "thunar":
                self._add_sep()
                self._add_item("Abrir Pasta Downloads", "", lambda: run_bg(f"thunar '{os.path.expanduser('~/Downloads')}'"))
                self._add_item("Abrir Lixeira", "", lambda: run_bg("thunar trash:///"))
            self._add_sep()
            for ws in (1, 2, 3, 4):
                self._add_item(
                    f"Mover para Workspace {ws}",
                    f"Super+Shift+{ws}",
                    lambda n=ws: (
                        wayfire_call("vswitch/send-view", {"view_id": vid, "x": n - 1, "y": 0}),
                        wayfire_call("vswitch/set-workspace", {"x": n - 1, "y": 0, "output-id": 1}),
                    ),
                    enabled=has_win,
                )


class AppMenuApp(Gtk.Application):
    def __init__(self, menu_kind: str):
        super().__init__(application_id=f"com.snowleopard.appmenu.{menu_kind}")
        self.menu_kind = menu_kind

    def do_activate(self):
        from theme_lib import accent_palette
        cfg = load_settings()
        dark = bool(cfg.get("dark_mode", False))
        blur_off = (cfg.get("blur_mode", "static") == "off")
        pal = accent_palette(cfg.get("accent_color", "#2080eb"))
        css = CSS_DARK if dark else CSS_LIGHT
        if dark:
            bg = "linear-gradient(to bottom, #2c2c2c 0%, #202020 100%)" if blur_off else "linear-gradient(to bottom, rgba(44, 44, 44, 0.72) 0%, rgba(30, 30, 30, 0.68) 100%)"
            css += f"""
        .popover-card {{
            background: {bg};
            border: 1px solid rgba(255, 255, 255, 0.14);
        }}
        """
        elif blur_off:
            css += """
        .popover-card {
            background: linear-gradient(to bottom, #f7f7f9 0%, #eceef2 100%);
            border: 1px solid rgba(0, 0, 0, 0.14);
        }
        """
        css += f"""
        button.menu-item:hover {{
            background: {pal['base']};
            border-color: transparent;
            color: #ffffff;
        }}
        """
        provider = Gtk.CssProvider()
        provider.load_from_data(css.encode("utf-8"))
        Gtk.StyleContext.add_provider_for_display(
            Gdk.Display.get_default(),
            provider,
            Gtk.STYLE_PROVIDER_PRIORITY_USER,
        )
        win = ContextualMenuWindow(self, self.menu_kind)
        win.present()


def main() -> None:
    menu_kind = sys.argv[1] if len(sys.argv) > 1 else "file"
    prev_kind = ""
    if os.path.exists(PID_FILE):
        try:
            pid = int(open(PID_FILE).read().strip())
            if os.path.exists(LAST_MENU_FILE):
                prev_kind = open(LAST_MENU_FILE).read().strip()
            os.kill(pid, signal.SIGTERM)
            os.remove(PID_FILE)
            if prev_kind == menu_kind:
                return
        except Exception:
            pass

    close_other_popovers("app-menu")
    open(PID_FILE, "w").write(str(os.getpid()))
    open(LAST_MENU_FILE, "w").write(menu_kind)
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
    try:
        AppMenuApp(menu_kind).run([])
    finally:
        try:
            if os.path.exists(PID_FILE) and int(open(PID_FILE).read().strip()) == os.getpid():
                os.remove(PID_FILE)
        except Exception:
            pass


if __name__ == "__main__":
    main()
