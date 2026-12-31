#!/usr/bin/env python3
"""Snow Leopard Modernized — Status do ícone de Bluetooth para a Waybar."""

import json
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.expanduser("~/.config/snowleopard"))
try:
    from theme_lib import load_settings
except Exception:
    def load_settings() -> dict:
        return {}


def run_cmd(args: list[str], timeout: float = 2.0) -> str:
    try:
        res = subprocess.run(
            args,
            capture_output=True,
            text=True,
            timeout=timeout,
            check=False,
        )
        return (res.stdout or "").strip()
    except (OSError, subprocess.SubprocessError):
        return ""


def main() -> None:
    cfg = load_settings()
    if not bool(cfg.get("show_bluetooth_menubar", True)):
        print(json.dumps({"text": "", "class": "hidden"}, ensure_ascii=False))
        return

    only_when_available = bool(cfg.get("bluetooth_menubar_only_when_available", False))

    if not shutil.which("bluetoothctl"):
        if only_when_available:
            print(json.dumps({"text": "", "class": "hidden"}, ensure_ascii=False))
        else:
            print(json.dumps({"text": "󰂲", "class": "off"}, ensure_ascii=False))
        return

    show_out = run_cmd(["bluetoothctl", "show"])
    has_controller = bool(show_out) and "No default controller" not in show_out
    if not has_controller:
        if only_when_available:
            print(json.dumps({"text": "", "class": "hidden"}, ensure_ascii=False))
        else:
            print(json.dumps({"text": "󰂲", "class": "off"}, ensure_ascii=False))
        return

    if "Powered: yes" not in show_out:
        print(json.dumps({"text": "󰂲", "class": "off"}, ensure_ascii=False))
        return

    conn_out = run_cmd(["bluetoothctl", "devices", "Connected"])
    connected = [ln for ln in conn_out.splitlines() if ln.strip().startswith("Device ")]
    if connected:
        print(json.dumps({"text": "󰂱", "class": "connected"}, ensure_ascii=False))
    else:
        print(json.dumps({"text": "󰂯", "class": "on"}, ensure_ascii=False))


if __name__ == "__main__":
    main()
