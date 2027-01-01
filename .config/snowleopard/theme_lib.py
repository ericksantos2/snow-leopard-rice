#!/usr/bin/env python3
"""Shared settings, Wayfire IPC, .desktop action parser, and macOS icon engine."""

import glob
import io
import json
import math
import os
import re
import socket
import struct
from pathlib import Path

SETTINGS_PATH = Path.home() / ".config" / "snowleopard" / "settings.json"
LOCALES_DIR = Path.home() / ".config" / "snowleopard" / "locales"
DEFAULT_SETTINGS = {
    "dark_mode": False,
    "macos_icons": True,
    "dock_style": "classic",
    "dock_autohide": False,
    "dock_autohide_delay_ms": 260,
    "dock_hover_effect": True,
    "dock_gap_classic": 1,
    "minimize_animation": "genie",  # "genie" | "zoom" | "squeezimize" | "fade"
    "topbar_style": "classic",
    "accent_color": "#2080eb",
    "language": "auto",  # "auto" | "pt_BR" | "en_US"
    "wallpaper": str(Path.home() / ".local" / "share" / "snowleopard-sddm" / "wallpaper.jpg"),
    "icon_theme": "WhiteSur",
    "blur_mode": "static",
    "blur_quality": "light",
    "dock_render_mode": "mipmap",
    "anim_fps_limit": 0,
    "dynamic_repaint_delay": True,
}

_LOCALE_CACHE: dict[str, dict[str, str]] = {}


def apply_process_locale(cfg: dict | None = None) -> str:
    """Apply C/GTK locale (LC_ALL/LC_TIME/LANG) so Gtk.Calendar and dates render in the chosen language."""
    import locale as _loc

    code = get_locale_code(cfg)
    posix_loc = "pt_BR.UTF-8" if code == "pt_BR" else "en_US.UTF-8"
    os.environ["LC_ALL"] = posix_loc
    os.environ["LC_TIME"] = posix_loc
    os.environ["LANG"] = posix_loc
    for cand in (posix_loc, posix_loc.replace("UTF-8", "utf8")):
        try:
            _loc.setlocale(_loc.LC_ALL, cand)
            break
        except _loc.Error:
            continue
    return code


def get_locale_code(cfg: dict | None = None) -> str:
    if cfg is None:
        cfg = load_settings()
    lang = (cfg.get("language") or "auto").strip()
    if lang != "auto":
        if (LOCALES_DIR / f"{lang}.json").exists():
            return lang
    env_lang = (os.environ.get("LC_ALL") or os.environ.get("LANG") or "").lower()
    if env_lang.startswith("pt"):
        return "pt_BR"
    # If Portuguese user directories already exist on this machine, default to pt_BR when LANG=en_US
    if (Path.home() / "Imagens").is_dir() and not (Path.home() / "Pictures").is_dir():
        return "pt_BR"
    return "en_US"


def load_locale(code: str | None = None) -> dict[str, str]:
    if code is None:
        code = get_locale_code()
    if code in _LOCALE_CACHE:
        return _LOCALE_CACHE[code]
    data: dict[str, str] = {}
    fallback = LOCALES_DIR / "pt_BR.json"
    if fallback.exists():
        try:
            data.update(json.loads(fallback.read_text(encoding="utf-8")))
        except Exception:
            pass
    p = LOCALES_DIR / f"{code}.json"
    if p.exists():
        try:
            data.update(json.loads(p.read_text(encoding="utf-8")))
        except Exception:
            pass
    _LOCALE_CACHE[code] = data
    return data


def tr(key: str, **kwargs) -> str:
    loc = load_locale()
    txt = loc.get(key, key)
    if kwargs:
        try:
            return txt.format(**kwargs)
        except Exception:
            return txt
    return txt


def get_desktop_dir() -> Path:
    """Return ~/Área de Trabalho (PT) or ~/Desktop (EN/other), creating it cleanly."""
    # Check xdg user-dirs first
    ud = Path.home() / ".config" / "user-dirs.dirs"
    if ud.exists():
        try:
            for line in ud.read_text(encoding="utf-8", errors="ignore").splitlines():
                if line.startswith("XDG_DESKTOP_DIR="):
                    val = line.split("=", 1)[1].strip().strip('"')
                    val = val.replace("$HOME", str(Path.home()))
                    p = Path(val)
                    if p != Path.home():
                        p.mkdir(parents=True, exist_ok=True)
                        return p
        except Exception:
            pass
    pt_dir = Path.home() / "Área de Trabalho"
    en_dir = Path.home() / "Desktop"
    if pt_dir.exists():
        return pt_dir
    if en_dir.exists():
        return en_dir
    target = pt_dir if get_locale_code() == "pt_BR" else en_dir
    target.mkdir(parents=True, exist_ok=True)
    return target


def accent_palette(hex_col: str | None = None) -> dict[str, str]:
    """Compute light/mid/dark Aqua gradient stops from any hex accent color."""
    if not hex_col:
        hex_col = load_settings().get("accent_color", "#2080eb")
    h = hex_col.strip().lstrip("#")
    if len(h) != 6:
        h = "2080eb"
    try:
        r = int(h[0:2], 16) / 255.0
        g = int(h[2:4], 16) / 255.0
        b = int(h[4:6], 16) / 255.0
    except ValueError:
        r, g, b = 0.125, 0.502, 0.922

    def to_hex(rv: float, gv: float, bv: float) -> str:
        return "#{:02x}{:02x}{:02x}".format(
            max(0, min(255, int(round(rv * 255)))),
            max(0, min(255, int(round(gv * 255)))),
            max(0, min(255, int(round(bv * 255)))),
        )

    def mix_white(f: float) -> str:
        return to_hex(r + (1.0 - r) * f, g + (1.0 - g) * f, b + (1.0 - b) * f)

    def mix_black(f: float) -> str:
        return to_hex(r * (1.0 - f), g * (1.0 - f), b * (1.0 - f))

    return {
        "base": to_hex(r, g, b),
        "light": mix_white(0.36),
        "mid": mix_white(0.14),
        "dark": mix_black(0.18),
        "rgba_22": f"rgba({int(r*255)}, {int(g*255)}, {int(b*255)}, 0.22)",
        "rgba_45": f"rgba({int(r*255)}, {int(g*255)}, {int(b*255)}, 0.45)",
    }


def load_settings() -> dict:
    cfg = dict(DEFAULT_SETTINGS)
    try:
        if SETTINGS_PATH.exists():
            data = json.loads(SETTINGS_PATH.read_text(encoding="utf-8"))
            if isinstance(data, dict):
                cfg.update(data)
    except Exception:
        pass
    return cfg


def save_settings(cfg: dict) -> None:
    SETTINGS_PATH.parent.mkdir(parents=True, exist_ok=True)
    SETTINGS_PATH.write_text(json.dumps(cfg, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


POPOVER_PID_FILES = {
    "arch-menu": "snowleopard-arch-menu.pid",
    "app-menu": "snowleopard-app-menu.pid",
    "volume": "snowleopard-volume-popover.pid",
    "bluetooth": "snowleopard-bluetooth-popover.pid",
    "wifi": "snowleopard-wifi-popover.pid",
    "calendar": "snowleopard-calendar-popover.pid",
    "screenshot": "snowleopard-screenshot-hud.pid",
}


def _send_dgram(sock_name: str, msg: bytes) -> None:
    rt = os.environ.get("XDG_RUNTIME_DIR") or f"/run/user/{os.getuid()}"
    sock_path = os.path.join(rt, sock_name)
    if os.path.exists(sock_path):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        try:
            s.sendto(msg, sock_path)
        except OSError:
            pass
        finally:
            s.close()


def close_notification_center() -> None:
    _send_dgram("snowleopard-nc.sock", b"close")


def close_other_popovers(exclude: str = "") -> None:
    """Ensure only ONE bar menu/popover or Notification Center is open at any time."""
    import signal

    rt = os.environ.get("XDG_RUNTIME_DIR") or f"/run/user/{os.getuid()}"
    my_pid = os.getpid()
    for tag, fname in POPOVER_PID_FILES.items():
        if tag == exclude:
            continue
        p = os.path.join(rt, fname)
        if not os.path.exists(p):
            continue
        try:
            pid = int(Path(p).read_text(encoding="utf-8").strip())
            if pid > 0 and pid != my_pid:
                os.kill(pid, signal.SIGTERM)
        except Exception:
            pass
        try:
            os.remove(p)
        except OSError:
            pass

    if exclude != "notifications":
        close_notification_center()
    if exclude != "downloads":
        _send_dgram("snowleopard-downloads-fan.sock", b"close")
    if exclude != "barmenu":
        _send_dgram("snowleopard-barmenu.sock", b"close")
    if exclude != "battery":
        _send_dgram("snowleopard-battery.sock", b"close")
    if exclude != "spotlight":
        _send_dgram("snowleopard-spotlight.sock", b"close")


def effective_icon_theme_name(icon_theme: str, dark_mode: bool) -> str:
    return "WhiteSur-dark" if dark_mode else "WhiteSur"


def make_icon_theme(icon_theme: str = "WhiteSur", dark_mode: bool = False):
    import gi

    gi.require_version("Gtk", "4.0")
    from gi.repository import Gtk

    theme = Gtk.IconTheme.new()
    paths = [
        os.path.expanduser("~/.local/share/icons"),
        "/var/lib/flatpak/exports/share/icons",
        "/usr/local/share/icons",
        "/usr/share/icons",
        "/usr/share/pixmaps",
    ]
    theme.set_search_path([p for p in paths if os.path.isdir(p)])
    theme.set_theme_name(effective_icon_theme_name(icon_theme, dark_mode))
    return theme


def find_wayfire_socket() -> str | None:
    env_sock = os.environ.get("WAYFIRE_SOCKET") or os.environ.get("_WAYFIRE_SOCKET")
    if env_sock and os.path.exists(env_sock):
        return env_sock
    rt = os.environ.get("XDG_RUNTIME_DIR") or f"/run/user/{os.getuid()}"
    matches = sorted(glob.glob(os.path.join(rt, "wayfire-*.socket")))
    return matches[0] if matches else None


def wayfire_call(method: str, data: dict | None = None, sock_path: str | None = None):
    sp = sock_path or find_wayfire_socket()
    if not sp:
        return None
    payload: dict = {"method": method}
    if data is not None:
        payload["data"] = data
    raw = json.dumps(payload).encode("utf-8")
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(1.5)
    try:
        s.connect(sp)
        s.sendall(struct.pack("<I", len(raw)) + raw)
        hdr = b""
        while len(hdr) < 4:
            chunk = s.recv(4 - len(hdr))
            if not chunk:
                return None
            hdr += chunk
        sz = struct.unpack("<I", hdr)[0]
        buf = b""
        while len(buf) < sz:
            chunk = s.recv(sz - len(buf))
            if not chunk:
                break
            buf += chunk
        return json.loads(buf.decode("utf-8"))
    except Exception:
        return None
    finally:
        s.close()


def strip_field_codes(exec_cmd: str) -> str:
    return re.sub(r"\s+%[fFuUdDnNickvm]", "", exec_cmd or "").strip()


def parse_desktop_file(path: str) -> dict | None:
    """Parse a .desktop file including all [Desktop Action ...] sections."""
    sections: dict[str, dict[str, str]] = {}
    cur_sec = ""
    try:
        with open(path, "r", encoding="utf-8", errors="ignore") as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith("#"):
                    continue
                if line.startswith("[") and line.endswith("]"):
                    cur_sec = line[1:-1]
                    sections.setdefault(cur_sec, {})
                    continue
                if cur_sec and "=" in line:
                    k, v = line.split("=", 1)
                    sections[cur_sec].setdefault(k.strip(), v.strip())
    except OSError:
        return None

    main = sections.get("Desktop Entry")
    if not main or main.get("Type") != "Application":
        return None
    if main.get("NoDisplay", "").lower() == "true" or main.get("Hidden", "").lower() == "true":
        return None

    name = main.get("Name[pt_BR]") or main.get("Name[pt]") or main.get("Name") or ""
    exec_cmd = main.get("Exec", "")
    if not name or not exec_cmd:
        return None

    actions_list = []
    raw_actions = [a.strip() for a in main.get("Actions", "").split(";") if a.strip()]
    for act_id in raw_actions:
        sec = sections.get(f"Desktop Action {act_id}")
        if not sec:
            continue
        aname = sec.get("Name[pt_BR]") or sec.get("Name[pt]") or sec.get("Name") or ""
        aexec = sec.get("Exec", "")
        if aname and aexec:
            actions_list.append({"id": act_id, "name": aname, "exec": strip_field_codes(aexec)})

    stem = os.path.splitext(os.path.basename(path))[0]
    return {
        "id": stem,
        "desktop_path": path,
        "name": name,
        "icon": main.get("Icon", ""),
        "exec": strip_field_codes(exec_cmd),
        "wmclass": main.get("StartupWMClass", ""),
        "keywords": main.get("Keywords", ""),
        "terminal": main.get("Terminal", "").lower() == "true",
        "actions": actions_list,
    }


def load_all_desktop_entries() -> list[dict]:
    dirs = [
        os.path.expanduser("~/.local/share/applications"),
        "/usr/local/share/applications",
        "/usr/share/applications",
        "/var/lib/flatpak/exports/share/applications",
        os.path.expanduser("~/.local/share/flatpak/exports/share/applications"),
    ]
    seen_files: set[str] = set()
    entries: list[dict] = []
    for d in dirs:
        if not os.path.isdir(d):
            continue
        for p in sorted(glob.glob(os.path.join(d, "*.desktop"))):
            bn = os.path.basename(p)
            if bn in seen_files:
                continue
            seen_files.add(bn)
            parsed = parse_desktop_file(p)
            if parsed:
                entries.append(parsed)
    return entries


def find_desktop_actions(app_name: str, win_class: str, exec_cmd: str) -> list[dict]:
    """Find [Desktop Action ...] entries matching a pinned/running Dock app."""
    entries = load_all_desktop_entries()
    class_tokens = {c.strip().lower() for c in (win_class or "").split("|") if c.strip()}
    name_l = (app_name or "").lower()
    exec_base = os.path.basename((exec_cmd or "").split()[0]).lower() if exec_cmd else ""

    for e in entries:
        e_id = e["id"].lower()
        e_wc = e["wmclass"].lower()
        e_nm = e["name"].lower()
        e_ex = os.path.basename(e["exec"].split()[0]).lower() if e["exec"] else ""
        if (
            (e_wc and e_wc in class_tokens)
            or (e_id in class_tokens)
            or any(tok in e_id or tok in e_wc for tok in class_tokens if len(tok) >= 3)
            or (exec_base and exec_base == e_ex and exec_base not in ("flatpak", "sh", "bash", "python3"))
            or (name_l and name_l == e_nm)
        ):
            if e["actions"]:
                return e["actions"]
    return []


# --- Shared macOS Squircle Icon Engine (Light & Dark Mode aware, toggleable!) ---
_ICON_TEX_CACHE: dict[tuple[str, int, bool, bool, bool], object] = {}


def clear_icon_cache() -> None:
    _ICON_TEX_CACHE.clear()


def build_macos_icon_texture(
    path: str,
    out_size: int = 46,
    macos_style: bool = True,
    dark_mode: bool = False,
    skip_plate: bool = False,
):
    """Render an icon as a Gdk.Texture with optional macOS squircle standardization & circular badge expansion."""
    import cairo
    import gi

    gi.require_version("Gdk", "4.0")
    gi.require_version("GdkPixbuf", "2.0")
    from gi.repository import Gdk, GdkPixbuf, GLib

    key = (path, out_size, macos_style, dark_mode, skip_plate)
    if key in _ICON_TEX_CACHE:
        return _ICON_TEX_CACHE[key]

    try:
        pb = GdkPixbuf.Pixbuf.new_from_file_at_scale(path, 128, 128, True)
    except Exception:
        return None
    if pb is None:
        return None

    ss = 2
    hi_sz = out_size * ss

    def _rrect(cr, x: float, y: float, w: float, h: float, r: float) -> None:
        cr.new_sub_path()
        cr.arc(x + w - r, y + r, r, -0.5 * math.pi, 0.0)
        cr.arc(x + w - r, y + h - r, r, 0.0, 0.5 * math.pi)
        cr.arc(x + r, y + h - r, r, 0.5 * math.pi, math.pi)
        cr.arc(x + r, y + r, r, math.pi, 1.5 * math.pi)
        cr.close_path()

    # Raw mode (when user disables macOS icon standardization, or for special Dock items like Trash/Downloads)
    if not macos_style or skip_plate:
        surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, hi_sz, hi_sz)
        cr = cairo.Context(surf)
        cr.set_antialias(cairo.ANTIALIAS_BEST)
        w, h = pb.get_width(), pb.get_height()
        target = hi_sz * 0.90
        sc = min(target / max(1, w), target / max(1, h))
        nw, nh = max(1, int(round(w * sc))), max(1, int(round(h * sc)))
        scaled = pb.scale_simple(nw, nh, GdkPixbuf.InterpType.BILINEAR)
        if scaled is not None:
            Gdk.cairo_set_source_pixbuf(cr, scaled, (hi_sz - nw) / 2.0, (hi_sz - nh) / 2.0)
            cr.paint()
        buf = io.BytesIO()
        surf.write_to_png(buf)
        tex = Gdk.Texture.new_from_bytes(GLib.Bytes.new(buf.getvalue()))
        _ICON_TEX_CACHE[key] = tex
        return tex

    w, h = pb.get_width(), pb.get_height()
    rs, nc = pb.get_rowstride(), pb.get_n_channels()
    data = pb.get_pixels()

    def rgb_at(px: float, py: float) -> tuple[int, int, int, int]:
        ix = max(0, min(w - 1, int(round(px))))
        iy = max(0, min(h - 1, int(round(py))))
        idx = iy * rs + ix * nc
        return (data[idx], data[idx + 1], data[idx + 2], 255 if nc < 4 else data[idx + 3])

    xs, ys = [], []
    for y in range(h):
        row_off = y * rs
        for x in range(w):
            a = 255 if nc < 4 else data[row_off + x * nc + 3]
            if a > 36:
                xs.append(x)
                ys.append(y)
    if not xs:
        return None

    x0, x1 = min(xs), max(xs)
    y0, y1 = min(ys), max(ys)
    bw = max(1, x1 - x0 + 1)
    bh = max(1, y1 - y0 + 1)
    cropped = pb.new_subpixbuf(x0, y0, bw, bh)

    opaque_count = 0
    bright_sum = 0.0
    sample_count = 0
    for y in range(y0, y1 + 1, 2):
        row_off = y * rs
        for x in range(x0, x1 + 1, 2):
            idx = row_off + x * nc
            a = 255 if nc < 4 else data[idx + 3]
            if a > 180:
                opaque_count += 4
                bright_sum += (0.299 * data[idx] + 0.587 * data[idx + 1] + 0.114 * data[idx + 2]) / 255.0
                sample_count += 1

    fill_ratio = min(1.0, opaque_count / max(1, bw * bh))
    aspect = bw / max(1, bh)
    edge_pts = [
        (x0 + 0.25 * bw, y0 + 3), (x0 + 0.75 * bw, y0 + 3),
        (x0 + 0.25 * bw, y1 - 3), (x0 + 0.75 * bw, y1 - 3),
        (x0 + 3, y0 + 0.25 * bh), (x0 + 3, y0 + 0.75 * bh),
        (x1 - 3, y0 + 0.25 * bh), (x1 - 3, y0 + 0.75 * bh),
    ]
    edge_hits = sum(1 for px, py in edge_pts if rgb_at(px, py)[3] > 180)
    already_squircle = (0.91 <= aspect <= 1.09) and (fill_ratio >= 0.88) and (edge_hits >= 7)

    is_circular_badge = False
    badge_c0 = (0.34, 0.38, 0.96)
    badge_c1 = (0.34, 0.38, 0.96)
    badge_gx, badge_gy = 0.0, 1.0
    if not already_squircle and (0.93 <= aspect <= 1.07) and (0.70 <= fill_ratio <= 0.86) and bw >= 32:
        cx_i, cy_i = (x0 + x1) / 2.0, (y0 + y1) / 2.0
        rx_i, ry_i = bw / 2.0, bh / 2.0
        ring86 = [
            rgb_at(cx_i + math.cos(k * math.pi / 8.0) * rx_i * 0.86,
                   cy_i + math.sin(k * math.pi / 8.0) * ry_i * 0.86)
            for k in range(16)
        ]
        if sum(1 for p in ring86 if p[3] > 200) >= 15:
            c_t82, c_t93 = rgb_at(cx_i, cy_i - ry_i * 0.82), rgb_at(cx_i, cy_i - ry_i * 0.93)
            c_b82, c_b93 = rgb_at(cx_i, cy_i + ry_i * 0.82), rgb_at(cx_i, cy_i + ry_i * 0.93)
            rad_diff = max(
                abs(c_t82[0] - c_t93[0]) + abs(c_t82[1] - c_t93[1]) + abs(c_t82[2] - c_t93[2]),
                abs(c_b82[0] - c_b93[0]) + abs(c_b82[1] - c_b93[1]) + abs(c_b82[2] - c_b93[2]),
            )
            max_step = max(
                abs(ring86[k][0] - ring86[(k + 1) % 16][0])
                + abs(ring86[k][1] - ring86[(k + 1) % 16][1])
                + abs(ring86[k][2] - ring86[(k + 1) % 16][2])
                for k in range(16)
            )
            if rad_diff <= 45 and max_step <= 65:
                is_circular_badge = True
                mean_r = sum(p[0] for p in ring86) / (16.0 * 255.0)
                mean_g = sum(p[1] for p in ring86) / (16.0 * 255.0)
                mean_b = sum(p[2] for p in ring86) / (16.0 * 255.0)
                gr_x = sum((ring86[k][0] / 255.0) * math.cos(k * math.pi / 8.0) for k in range(16)) / 8.0
                gg_x = sum((ring86[k][1] / 255.0) * math.cos(k * math.pi / 8.0) for k in range(16)) / 8.0
                gb_x = sum((ring86[k][2] / 255.0) * math.cos(k * math.pi / 8.0) for k in range(16)) / 8.0
                gr_y = sum((ring86[k][0] / 255.0) * math.sin(k * math.pi / 8.0) for k in range(16)) / 8.0
                gg_y = sum((ring86[k][1] / 255.0) * math.sin(k * math.pi / 8.0) for k in range(16)) / 8.0
                gb_y = sum((ring86[k][2] / 255.0) * math.sin(k * math.pi / 8.0) for k in range(16)) / 8.0
                mag = math.hypot(gr_x + gg_x + gb_x, gr_y + gg_y + gb_y)
                if mag > 0.01:
                    badge_gx = (gr_x + gg_x + gb_x) / mag
                    badge_gy = (gr_y + gg_y + gb_y) / mag
                scale_ext = 1.16
                dr = (gr_x * badge_gx + gr_y * badge_gy) * scale_ext
                dg = (gg_x * badge_gx + gg_y * badge_gy) * scale_ext
                db = (gb_x * badge_gx + gb_y * badge_gy) * scale_ext
                badge_c0 = (min(1.0, max(0.0, mean_r - dr)), min(1.0, max(0.0, mean_g - dg)), min(1.0, max(0.0, mean_b - db)))
                badge_c1 = (min(1.0, max(0.0, mean_r + dr)), min(1.0, max(0.0, mean_g + dg)), min(1.0, max(0.0, mean_b + db)))

    tile_sz = hi_sz * 0.87
    tile_x = (hi_sz - tile_sz) / 2.0
    tile_y = (hi_sz - tile_sz) / 2.0
    tile_r = tile_sz * 0.235

    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, hi_sz, hi_sz)
    cr = cairo.Context(surf)
    cr.set_antialias(cairo.ANTIALIAS_BEST)

    # Drop shadow
    _rrect(cr, tile_x, tile_y + hi_sz * 0.032, tile_sz, tile_sz, tile_r)
    cr.set_source_rgba(0.0, 0.0, 0.0, 0.26)
    cr.fill()

    if already_squircle:
        cr.save()
        _rrect(cr, tile_x, tile_y, tile_sz, tile_sz, tile_r)
        cr.clip()
        scaled = cropped.scale_simple(int(round(tile_sz)), int(round(tile_sz)), GdkPixbuf.InterpType.BILINEAR)
        if scaled is not None:
            Gdk.cairo_set_source_pixbuf(cr, scaled, tile_x, tile_y)
            cr.paint()
        cr.restore()
        _rrect(cr, tile_x + 0.5, tile_y + 0.5, tile_sz - 1.0, tile_sz - 1.0, tile_r - 0.5)
        cr.set_source_rgba(1.0, 1.0, 1.0, 0.26)
        cr.set_line_width(1.0)
        cr.stroke()
    elif is_circular_badge:
        tcx = tile_x + tile_sz / 2.0
        tcy = tile_y + tile_sz / 2.0
        half_t = tile_sz / 2.0
        grad = cairo.LinearGradient(
            tcx - badge_gx * half_t, tcy - badge_gy * half_t,
            tcx + badge_gx * half_t, tcy + badge_gy * half_t,
        )
        grad.add_color_stop_rgba(0.0, badge_c0[0], badge_c0[1], badge_c0[2], 1.0)
        grad.add_color_stop_rgba(1.0, badge_c1[0], badge_c1[1], badge_c1[2], 1.0)
        _rrect(cr, tile_x, tile_y, tile_sz, tile_sz, tile_r)
        cr.set_source(grad)
        cr.fill()

        g_sz = int(round(tile_sz * 0.92))
        gx = tile_x + (tile_sz - g_sz) / 2.0
        gy = tile_y + (tile_sz - g_sz) / 2.0
        scaled_badge = cropped.scale_simple(g_sz, g_sz, GdkPixbuf.InterpType.BILINEAR)
        if scaled_badge is not None:
            cr.save()
            cr.arc(tcx, tcy, (g_sz / 2.0) * 0.86, 0.0, 2.0 * math.pi)
            cr.clip()
            Gdk.cairo_set_source_pixbuf(cr, scaled_badge, gx, gy)
            cr.paint()
            cr.restore()
        _rrect(cr, tile_x + 0.6, tile_y + 0.6, tile_sz - 1.2, tile_sz - 1.2, tile_r - 0.6)
        cr.set_source_rgba(1.0, 1.0, 1.0, 0.30)
        cr.set_line_width(1.1)
        cr.stroke()
    else:
        avg_luma = (bright_sum / sample_count) if sample_count > 0 else 0.5
        # Follow user's dark_mode preference (or auto-dark if light glyph on light mode)
        use_dark_plate = dark_mode or (avg_luma > 0.86)
        _rrect(cr, tile_x, tile_y, tile_sz, tile_sz, tile_r)
        grad = cairo.LinearGradient(0, tile_y, 0, tile_y + tile_sz)
        if use_dark_plate:
            grad.add_color_stop_rgba(0.00, 0.25, 0.25, 0.25, 0.98)
            grad.add_color_stop_rgba(0.52, 0.18, 0.18, 0.18, 0.98)
            grad.add_color_stop_rgba(1.00, 0.12, 0.12, 0.12, 0.98)
        else:
            grad.add_color_stop_rgba(0.00, 0.995, 0.998, 1.000, 0.98)
            grad.add_color_stop_rgba(0.52, 0.945, 0.957, 0.976, 0.98)
            grad.add_color_stop_rgba(1.00, 0.865, 0.886, 0.922, 0.98)
        cr.set_source(grad)
        cr.fill()

        _rrect(cr, tile_x + 1.0, tile_y + 1.0, tile_sz - 2.0, tile_sz - 2.0, tile_r - 1.0)
        cr.set_source_rgba(1.0, 1.0, 1.0, 0.22 if use_dark_plate else 0.85)
        cr.set_line_width(1.2)
        cr.stroke()

        _rrect(cr, tile_x + 0.5, tile_y + 0.5, tile_sz - 1.0, tile_sz - 1.0, tile_r - 0.5)
        if use_dark_plate:
            cr.set_source_rgba(0.10, 0.10, 0.10, 0.52)
        else:
            cr.set_source_rgba(0.10, 0.12, 0.18, 0.24)
        cr.set_line_width(1.0)
        cr.stroke()

        glyph_max = tile_sz * 0.69
        sc = min(glyph_max / bw, glyph_max / bh)
        gw = max(1, int(round(bw * sc)))
        gh = max(1, int(round(bh * sc)))
        gx = tile_x + (tile_sz - gw) / 2.0
        gy = tile_y + (tile_sz - gh) / 2.0
        scaled_g = cropped.scale_simple(gw, gh, GdkPixbuf.InterpType.BILINEAR)
        if scaled_g is not None:
            cr.save()
            _rrect(cr, tile_x + 1.0, tile_y + 1.0, tile_sz - 2.0, tile_sz - 2.0, tile_r - 1.0)
            cr.clip()
            Gdk.cairo_set_source_pixbuf(cr, scaled_g, gx, gy)
            cr.paint()
            cr.restore()

    buf = io.BytesIO()
    surf.write_to_png(buf)
    tex = Gdk.Texture.new_from_bytes(GLib.Bytes.new(buf.getvalue()))
    _ICON_TEX_CACHE[key] = tex
    return tex
