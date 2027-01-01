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
                          Alvos padrão: shell, spotlight, wf-bar-tools, tooltip-guard,
                                        wf-click, settings, wayfire-plugins
                          Standalone (debug): standalone-dock, standalone-downloads-fan,
                                              standalone-launchpad, standalone-mission-control,
                                              standalone-wallpaper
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

should_build_explicit() {
    local target="$1"
    [[ -n "$ONLY_TARGETS" && ",${ONLY_TARGETS}," == *",${target},"* ]]
}

log() {
    printf '\033[1;34m==>\033[0m %s\n' "$*"
}

mkdir -p "$OUT_DIR/bin" "$OUT_DIR/lib/wayfire"

# ------------------------------------------------------------------------------
# 1. Aplicativos GTK4 + LayerShell em C++
# ------------------------------------------------------------------------------
if should_build "shell" || should_build "spotlight" || \
   should_build_explicit "standalone-dock" || should_build_explicit "standalone-downloads-fan" || \
   should_build_explicit "standalone-launchpad" || should_build_explicit "standalone-mission-control" || \
   should_build_explicit "standalone-wallpaper"; then
    GTK4_CFLAGS="$(pkg-config --cflags gtk4 gtk4-layer-shell-0 cairo gdk-pixbuf-2.0 gio-2.0)"
    GTK4_LIBS="$(pkg-config --libs gtk4 gtk4-layer-shell-0 cairo gdk-pixbuf-2.0 gio-2.0)"
fi

if should_build "shell"; then
    log "Compilando snowleopard-shell unificado (C++17 / 10 módulos em 1 contexto GPU GTK4)..."
    PULSE_CFLAGS="$(pkg-config --cflags libpulse)"
    PULSE_LIBS="$(pkg-config --libs libpulse)"
    OBJ_DIR="$(mktemp -d)"
    trap 'rm -rf "${OBJ_DIR:-}"' EXIT

    SHELL_INC="-I$REPO_ROOT/src/snowleopard-shell"
    SHELL_SRCS=(
        "main:$REPO_ROOT/src/snowleopard-shell/main.cpp:"
        "mod_wallpaper:$REPO_ROOT/src/snowleopard-shell/mod_wallpaper.cpp:"
        "mod_desktop:$REPO_ROOT/src/snowleopard-shell/mod_desktop.cpp:"
        "mod_scale_spaces:$REPO_ROOT/src/snowleopard-shell/mod_scale_spaces.cpp:"
        "mod_notifications:$REPO_ROOT/src/snowleopard-shell/mod_notifications.cpp:"
        "mod_osd:$REPO_ROOT/src/snowleopard-shell/mod_osd.cpp:"
        "mod_barmenu:$REPO_ROOT/src/snowleopard-shell/mod_barmenu.cpp:"
        "mod_clipboard:$REPO_ROOT/src/snowleopard-shell/mod_clipboard.cpp:"
        "mod_battery:$REPO_ROOT/src/snowleopard-shell/mod_battery.cpp:"
        "mod_spotlight:$REPO_ROOT/src/snowleopard-shell/mod_spotlight.cpp:"
        "mod_wifi:$REPO_ROOT/src/snowleopard-shell/mod_wifi.cpp:"
        "mod_bluetooth:$REPO_ROOT/src/snowleopard-shell/mod_bluetooth.cpp:"
        "mod_calendar:$REPO_ROOT/src/snowleopard-shell/mod_calendar.cpp:"
        "mod_volume:$REPO_ROOT/src/snowleopard-shell/mod_volume.cpp:"
        "mod_audio_guard:$REPO_ROOT/src/snowleopard-shell/mod_audio_guard.cpp:"
        "mod_dock:$REPO_ROOT/src/snowleopard-dock/main.cpp:-DSNOWLEOPARD_SHELL_MODULE"
        "mod_launchpad:$REPO_ROOT/src/snowleopard-launchpad/main.cpp:-DSNOWLEOPARD_SHELL_MODULE"
        "mod_downloads_fan:$REPO_ROOT/src/snowleopard-downloads-fan/main.cpp:-DSNOWLEOPARD_SHELL_MODULE"
        "mod_mission_control:$REPO_ROOT/src/snowleopard-mission-control/main.cpp:-DSNOWLEOPARD_SHELL_MODULE"
    )

    PIDS=()
    OBJS=()
    for entry in "${SHELL_SRCS[@]}"; do
        IFS=':' read -r name src extra_flag <<< "$entry"
        obj="$OBJ_DIR/${name}.o"
        OBJS+=("$obj")
        (
            # shellcheck disable=SC2086
            "$CXX" -std=c++17 -O2 -Wall -Wextra $SHELL_INC $extra_flag $GTK4_CFLAGS $PULSE_CFLAGS \
                -c "$src" -o "$obj"
        ) &
        PIDS+=("$!")
    done

    FAIL=0
    for pid in "${PIDS[@]}"; do
        if ! wait "$pid"; then
            FAIL=1
        fi
    done
    if [[ "$FAIL" -ne 0 ]]; then
        echo "ERRO: falha ao compilar um ou mais módulos de snowleopard-shell." >&2
        exit 1
    fi

    # shellcheck disable=SC2086
    "$CXX" -std=c++17 -O2 "${OBJS[@]}" \
        -o "$OUT_DIR/bin/snowleopard-shell" \
        $GTK4_LIBS $PULSE_LIBS -lm -pthread

    # Variante opcional com suporte a widgets externos (empacotada no mesmo tar.gz; escolhida na instalação)
    log "Compilando variante snowleopard-shell-widgets (-DSNOWLEOPARD_WITH_WIDGETS)..."
    MOD_NOTIF_W="$OBJ_DIR/mod_notifications_widgets.o"
    # shellcheck disable=SC2086
    "$CXX" -std=c++17 -O2 -Wall -Wextra $SHELL_INC -DSNOWLEOPARD_WITH_WIDGETS $GTK4_CFLAGS \
        -c "$REPO_ROOT/src/snowleopard-shell/mod_notifications.cpp" -o "$MOD_NOTIF_W"
    W_OBJS=()
    for o in "${OBJS[@]}"; do
        if [[ "$(basename "$o")" == "mod_notifications.o" ]]; then
            W_OBJS+=("$MOD_NOTIF_W")
        else
            W_OBJS+=("$o")
        fi
    done
    # shellcheck disable=SC2086
    "$CXX" -std=c++17 -O2 "${W_OBJS[@]}" \
        -o "$OUT_DIR/bin/snowleopard-shell-widgets" \
        $GTK4_LIBS $PULSE_LIBS -lm -pthread

    # Symlinks multi-call para despacho CLI sub-milissegundo e compatibilidade retroativa
    for link_name in \
        snowleopard-dock \
        snowleopard-downloads-fan \
        snowleopard-launchpad \
        snowleopard-mission-control \
        snowleopard-wallpaper \
        snowleopard-notifications \
        snowleopard-desktop \
        snowleopard-scale-spaces \
        snowleopard-barmenu \
        snowleopard-clipboard \
        snowleopard-battery \
        snowleopard-spotlight \
        snowleopard-wifi \
        snowleopard-bluetooth \
        snowleopard-calendar \
        snowleopard-volume; do
        ln -sf snowleopard-shell "$OUT_DIR/bin/${link_name}"
    done
    rm -rf "$OBJ_DIR"
    OBJ_DIR=""
fi

if should_build_explicit "standalone-dock"; then
    log "Compilando snowleopard-dock standalone (C++17)..."
    # shellcheck disable=SC2086
    "$CXX" -std=c++17 -O2 -Wall -Wextra \
        "$REPO_ROOT/src/snowleopard-dock/main.cpp" \
        -o "$OUT_DIR/bin/snowleopard-dock" \
        $GTK4_CFLAGS $GTK4_LIBS -lm -pthread
fi

if should_build_explicit "standalone-downloads-fan"; then
    log "Compilando snowleopard-downloads-fan standalone (C++17)..."
    # shellcheck disable=SC2086
    "$CXX" -std=c++17 -O2 -Wall -Wextra \
        "$REPO_ROOT/src/snowleopard-downloads-fan/main.cpp" \
        -o "$OUT_DIR/bin/snowleopard-downloads-fan" \
        $GTK4_CFLAGS $GTK4_LIBS -lm -pthread
fi

if should_build_explicit "standalone-launchpad"; then
    log "Compilando snowleopard-launchpad standalone (C++17)..."
    # shellcheck disable=SC2086
    "$CXX" -std=c++17 -O2 -Wall -Wextra \
        "$REPO_ROOT/src/snowleopard-launchpad/main.cpp" \
        -o "$OUT_DIR/bin/snowleopard-launchpad" \
        $GTK4_CFLAGS $GTK4_LIBS -lm -pthread
fi

if should_build_explicit "standalone-mission-control"; then
    log "Compilando snowleopard-mission-control standalone (C++17)..."
    # shellcheck disable=SC2086
    "$CXX" -std=c++17 -O2 -Wall -Wextra \
        "$REPO_ROOT/src/snowleopard-mission-control/main.cpp" \
        -o "$OUT_DIR/bin/snowleopard-mission-control" \
        $GTK4_CFLAGS $GTK4_LIBS -lm -pthread
fi

if should_build_explicit "standalone-spotlight"; then
    log "Compilando snowleopard-spotlight standalone (C++23)..."
    # shellcheck disable=SC2086
    "$CXX" -std=c++23 -O2 -Wall -Wextra \
        "$REPO_ROOT/src/snowleopard-spotlight/main.cpp" \
        -o "$OUT_DIR/bin/snowleopard-spotlight" \
        $GTK4_CFLAGS $GTK4_LIBS -lm -pthread
fi

if should_build_explicit "standalone-wallpaper"; then
    log "Compilando snowleopard-wallpaper standalone (C++17)..."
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
