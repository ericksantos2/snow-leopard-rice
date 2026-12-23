#!/usr/bin/env bash
# ==============================================================================
# Snow Leopard Modernized — Build de todos os componentes nativos
# Compila C++, C, Rust e os plugins customizados do Wayfire para ./dist/
# ==============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
OUT_DIR="${REPO_ROOT}/dist"
ONLY_TARGETS=""
SKIP_RUST=0
SKIP_WAYFIRE=0

CXX="${CXX:-g++}"
CC="${CC:-gcc}"

usage() {
    cat <<EOF
Uso: $0 [opções]

Compila todos os binários e bibliotecas da interface para um diretório de saída
(padrão: ./dist), pronto para uso com ./install.sh --local ou empacotamento em Release.

Opções:
  --out DIR               Diretório de saída (padrão: ./dist)
  --only TARGETS          Compila apenas os alvos listados (separados por vírgula)
                          Alvos: dock, downloads-fan, launchpad, mission-control,
                                 spotlight, wallpaper, wf-bar-tools, tooltip-guard,
                                 wf-click, settings, wayfire-plugins
  --skip-rust             Pula a compilação do snowleopard-settings (Rust)
  --skip-wayfire-plugins  Pula a compilação dos plugins customizados do Wayfire
  -h, --help              Mostra esta ajuda
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --out)
            OUT_DIR="$2"
            shift 2
            ;;
        --only)
            ONLY_TARGETS="$2"
            shift 2
            ;;
        --skip-rust)
            SKIP_RUST=1
            shift
            ;;
        --skip-wayfire-plugins)
            SKIP_WAYFIRE=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Opção desconhecida: $1" >&2
            usage >&2
            exit 1
            ;;
    esac
done

should_build() {
    local target="$1"
    if [[ -z "$ONLY_TARGETS" ]]; then
        return 0
    fi
    [[ ",${ONLY_TARGETS}," == *",${target},"* ]]
}

log() {
    printf '\033[1;34m==>\033[0m %s\n' "$*"
}

mkdir -p "$OUT_DIR/bin" "$OUT_DIR/lib/wayfire"

# ------------------------------------------------------------------------------
# 1. Aplicativos GTK4 + LayerShell em C++
# ------------------------------------------------------------------------------
if should_build "dock" || should_build "downloads-fan" || should_build "launchpad" || \
   should_build "mission-control" || should_build "spotlight" || should_build "wallpaper"; then
    GTK4_CFLAGS="$(pkg-config --cflags gtk4 gtk4-layer-shell-0 cairo gdk-pixbuf-2.0 gio-2.0)"
    GTK4_LIBS="$(pkg-config --libs gtk4 gtk4-layer-shell-0 cairo gdk-pixbuf-2.0 gio-2.0)"
fi

if should_build "dock"; then
    log "Compilando snowleopard-dock (C++17)..."
    # shellcheck disable=SC2086
    "$CXX" -std=c++17 -O2 -Wall -Wextra \
        "$REPO_ROOT/src/snowleopard-dock/main.cpp" \
        -o "$OUT_DIR/bin/snowleopard-dock" \
        $GTK4_CFLAGS $GTK4_LIBS -lm -pthread
fi

if should_build "downloads-fan"; then
    log "Compilando snowleopard-downloads-fan (C++17)..."
    # shellcheck disable=SC2086
    "$CXX" -std=c++17 -O2 -Wall -Wextra \
        "$REPO_ROOT/src/snowleopard-downloads-fan/main.cpp" \
        -o "$OUT_DIR/bin/snowleopard-downloads-fan" \
        $GTK4_CFLAGS $GTK4_LIBS -lm -pthread
fi

if should_build "launchpad"; then
    log "Compilando snowleopard-launchpad (C++17)..."
    # shellcheck disable=SC2086
    "$CXX" -std=c++17 -O2 -Wall -Wextra \
        "$REPO_ROOT/src/snowleopard-launchpad/main.cpp" \
        -o "$OUT_DIR/bin/snowleopard-launchpad" \
        $GTK4_CFLAGS $GTK4_LIBS -lm -pthread
fi

if should_build "mission-control"; then
    log "Compilando snowleopard-mission-control (C++17)..."
    # shellcheck disable=SC2086
    "$CXX" -std=c++17 -O2 -Wall -Wextra \
        "$REPO_ROOT/src/snowleopard-mission-control/main.cpp" \
        -o "$OUT_DIR/bin/snowleopard-mission-control" \
        $GTK4_CFLAGS $GTK4_LIBS -lm -pthread
fi

if should_build "spotlight"; then
    log "Compilando snowleopard-spotlight (C++23)..."
    # shellcheck disable=SC2086
    "$CXX" -std=c++23 -O2 -Wall -Wextra \
        "$REPO_ROOT/src/snowleopard-spotlight/main.cpp" \
        -o "$OUT_DIR/bin/snowleopard-spotlight" \
        $GTK4_CFLAGS $GTK4_LIBS -lm -pthread
fi

if should_build "wallpaper"; then
    log "Compilando snowleopard-wallpaper (C++17)..."
    # shellcheck disable=SC2086
    "$CXX" -std=c++17 -O2 -Wall -Wextra \
        "$REPO_ROOT/src/snowleopard-wallpaper/main.cpp" \
        -o "$OUT_DIR/bin/snowleopard-wallpaper" \
        $GTK4_CFLAGS $GTK4_LIBS -lm -pthread
fi

# ------------------------------------------------------------------------------
# 2. Ferramentas da barra em C++ (Wayfire IPC)
# ------------------------------------------------------------------------------
if should_build "wf-bar-tools"; then
    log "Compilando wf-menubar e wf-ws (C++17)..."
    "$CXX" -std=c++17 -O2 -Wall -Wextra \
        "$REPO_ROOT/src/wf-bar-tools/wf-menubar.cpp" \
        -o "$OUT_DIR/bin/wf-menubar" -pthread
    "$CXX" -std=c++17 -O2 -Wall -Wextra \
        "$REPO_ROOT/src/wf-bar-tools/wf-ws.cpp" \
        -o "$OUT_DIR/bin/wf-ws" -pthread
fi

# ------------------------------------------------------------------------------
# 3. Utilitários em C puro
# ------------------------------------------------------------------------------
if should_build "tooltip-guard"; then
    log "Compilando waybar-tooltip-guard.so (C / LD_PRELOAD)..."
    "$CC" -O2 -shared -fPIC -Wall -Wextra \
        "$REPO_ROOT/src/waybar-tooltip-guard/guard.c" \
        -o "$OUT_DIR/lib/waybar-tooltip-guard.so" -ldl
fi

if should_build "wf-click"; then
    log "Compilando wf-click (C / wayland-client)..."
    WL_CFLAGS="$(pkg-config --cflags wayland-client)"
    WL_LIBS="$(pkg-config --libs wayland-client)"
    # shellcheck disable=SC2086
    "$CC" -O2 -Wall -Wextra \
        "$REPO_ROOT/src/wf-click/wf-click.c" \
        -o "$OUT_DIR/bin/wf-click" \
        $WL_CFLAGS $WL_LIBS
fi

# ------------------------------------------------------------------------------
# 4. Ajustes do Sistema em Rust (snowleopard-settings)
# ------------------------------------------------------------------------------
if [[ "$SKIP_RUST" -eq 0 ]] && should_build "settings"; then
    log "Compilando snowleopard-settings (Rust / Cargo --release)..."
    cargo build --release --manifest-path "$REPO_ROOT/src/snowleopard-settings/Cargo.toml"
    install -m 755 \
        "$REPO_ROOT/src/snowleopard-settings/target/release/snowleopard-settings" \
        "$OUT_DIR/bin/snowleopard-settings"
fi

# ------------------------------------------------------------------------------
# 5. Plugins customizados do Wayfire (C++17 / shared modules)
# ------------------------------------------------------------------------------
if [[ "$SKIP_WAYFIRE" -eq 0 ]] && should_build "wayfire-plugins"; then
    WF_CFLAGS="$(pkg-config --cflags wayfire wf-config)"
    WF_LIBS="$(pkg-config --libs wayfire wf-config)"
    WF_DIR="$REPO_ROOT/wayfire-plugins"
    WF_COMMON_FLAGS="-std=c++17 -O2 -fPIC -shared -DWLR_USE_UNSTABLE -DWAYFIRE_PLUGIN -I${WF_DIR}/stub-inc"

    log "Compilando plugin Wayfire: libdecoration.so..."
    # shellcheck disable=SC2086
    "$CXX" $WF_COMMON_FLAGS \
        -I"$WF_DIR/decor" \
        "$WF_DIR/decor/decoration.cpp" \
        "$WF_DIR/decor/deco-subsurface.cpp" \
        "$WF_DIR/decor/deco-button.cpp" \
        "$WF_DIR/decor/deco-layout.cpp" \
        "$WF_DIR/decor/deco-theme.cpp" \
        -o "$OUT_DIR/lib/wayfire/libdecoration.so" \
        $WF_CFLAGS $WF_LIBS

    log "Compilando plugin Wayfire: libanimate.so (com efeito Genie)..."
    # shellcheck disable=SC2086
    "$CXX" $WF_COMMON_FLAGS \
        -I"$WF_DIR/animate" \
        "$WF_DIR/animate/animate.cpp" \
        "$WF_DIR/animate/fire/fire.cpp" \
        "$WF_DIR/animate/fire/particle.cpp" \
        -o "$OUT_DIR/lib/wayfire/libanimate.so" \
        $WF_CFLAGS $WF_LIBS

    log "Compilando plugin Wayfire: libscale.so..."
    # shellcheck disable=SC2086
    "$CXX" $WF_COMMON_FLAGS \
        -I"$WF_DIR/scale" \
        "$WF_DIR/scale/scale.cpp" \
        "$WF_DIR/scale/scale-title-overlay.cpp" \
        "$WF_DIR/common/move-drag-interface.cpp" \
        -o "$OUT_DIR/lib/wayfire/libscale.so" \
        $WF_CFLAGS $WF_LIBS

    log "Compilando plugin Wayfire: libsimple-tile.so..."
    # shellcheck disable=SC2086
    "$CXX" $WF_COMMON_FLAGS \
        -I"$WF_DIR/tile" \
        "$WF_DIR/tile/tile-plugin.cpp" \
        "$WF_DIR/tile/tree.cpp" \
        "$WF_DIR/tile/tree-controller.cpp" \
        "$WF_DIR/common/move-drag-interface.cpp" \
        -o "$OUT_DIR/lib/wayfire/libsimple-tile.so" \
        $WF_CFLAGS $WF_LIBS
fi

log "Build concluído com sucesso em: $OUT_DIR"
ls -lh "$OUT_DIR/bin" "$OUT_DIR/lib" "$OUT_DIR/lib/wayfire"
