#!/usr/bin/env python3
"""Snow Leopard Modernized — Status do ícone de Wi-Fi para a Waybar (nmcli)."""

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
        env = os.environ.copy()
        env["LC_ALL"] = "C"
        env["LANG"] = "C"
        res = subprocess.run(
            args,
            capture_output=True,
            text=True,
            timeout=timeout,
            check=False,
            env=env,
        )
        return (res.stdout or "").strip()
    except (OSError, subprocess.SubprocessError):
        return ""


def signal_icon(sig: int) -> str:
    if sig >= 75:
        return "󰤨"
    if sig >= 50:
        return "󰤥"
    if sig >= 25:
        return "󰤢"
    return "󰤟"


def main() -> None:
    cfg = load_settings()
    if not bool(cfg.get("show_wifi_menubar", True)):
        print(json.dumps({"text": "", "class": "hidden"}, ensure_ascii=False))
        return

    if not shutil.which("nmcli"):
        print(json.dumps({"text": "", "class": "hidden"}, ensure_ascii=False))
        return

    # Verifica se existe algum adaptador Wi-Fi no hardware (em desktop sem Wi-Fi, oculta automaticamente)
    devs = run_cmd(["nmcli", "-t", "-f", "TYPE,STATE", "device"])
    wifi_lines = [ln for ln in devs.splitlines() if ln.startswith("wifi:")]
    if not wifi_lines:
        print(json.dumps({"text": "", "class": "hidden"}, ensure_ascii=False))
        return

    radio = run_cmd(["nmcli", "radio", "wifi"]).lower()
    if radio not in ("enabled", "habilitado"):
        print(json.dumps({"text": "󰤭", "class": "off"}, ensure_ascii=False))
        return

    active_out = run_cmd(["nmcli", "-t", "-f", "ACTIVE,SIGNAL", "device", "wifi", "list", "--rescan", "no"])
    for ln in active_out.splitlines():
        parts = ln.split(":")
        if len(parts) >= 2 and parts[0].strip().lower() in ("yes", "sim", "*"):
            sig = int(parts[1]) if parts[1].isdigit() else 80
            print(json.dumps({"text": signal_icon(sig), "class": "connected"}, ensure_ascii=False))
            return

    print(json.dumps({"text": "󰤯", "class": "disconnected"}, ensure_ascii=False))


if __name__ == "__main__":
    main()
