#!/usr/bin/env bash
# ==============================================================================
# Snow Leopard Modernized — Empacotador para GitHub Releases
#
# Gera:
#   - Binários (para cada release v1.x.y):
#       ./release/snowleopard-prebuilt-linux-<arch>.tar.gz
#       ./release/SHA256SUMS.txt
#   - Ícones e Cursores (para a tag dedicada assets-v1, uma única vez):
#       ./release/snowleopard-icons-cursors.tar.xz
#       ./release/SHA256SUMS-assets.txt
# ==============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
DIST_DIR="${REPO_ROOT}/dist"
RELEASE_DIR="${REPO_ROOT}/release"
ICONS_SRC_DIR="${HOME}/.local/share/icons"
ARCH="$(uname -m)"
BIN_ASSET_NAME="snowleopard-prebuilt-linux-${ARCH}.tar.gz"
ASSETS_TAR_NAME="snowleopard-icons-cursors.tar.xz"

DO_BUILD=0
PACK_BINARIES=1
PACK_ASSETS=0

usage() {
    cat <<EOF
Uso: $0 [opções]

Empacota artefatos em ./release/ prontos para subir na aba Releases do GitHub.

Opções:
  --build             Executa ./scripts/build-all.sh antes de empacotar os binários
  --with-assets       Empacota binários E também os ícones/cursores macOS
  --assets-only       Empacota APENAS snowleopard-icons-cursors.tar.xz (para a tag assets-v1)
  --icons-dir DIR     Diretório fonte de ícones/cursores (padrão: ~/.local/share/icons)
  --dist DIR          Diretório com os binários compilados (padrão: ./dist)
  --out DIR           Diretório de saída dos pacotes (padrão: ./release)
  -h, --help          Mostra esta ajuda
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --build)
            DO_BUILD=1
            shift
            ;;
        --with-assets)
            PACK_ASSETS=1
            shift
            ;;
        --assets-only)
            PACK_BINARIES=0
            PACK_ASSETS=1
            shift
            ;;
        --icons-dir)
            ICONS_SRC_DIR="$2"
            shift 2
            ;;
        --dist)
            DIST_DIR="$2"
            shift 2
            ;;
        --out)
            RELEASE_DIR="$2"
            shift 2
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

mkdir -p "$RELEASE_DIR"

# ------------------------------------------------------------------------------
# 1. Pacote de binários pré-compilados (para releases de código: v1.0.0, etc.)
# ------------------------------------------------------------------------------
if [[ "$PACK_BINARIES" -eq 1 ]]; then
    if [[ "$DO_BUILD" -eq 1 ]] || [[ ! -d "$DIST_DIR/bin" ]]; then
        "$SCRIPT_DIR/build-all.sh" --out "$DIST_DIR"
    fi

    REQUIRED_FILES=(
        "bin/snowleopard-shell"
        "bin/snowleopard-shell-widgets"
        "bin/snowleopard-dock"
        "bin/snowleopard-downloads-fan"
        "bin/snowleopard-launchpad"
        "bin/snowleopard-mission-control"
        "bin/snowleopard-notifications"
        "bin/snowleopard-desktop"
        "bin/snowleopard-scale-spaces"
        "bin/snowleopard-barmenu"
        "bin/snowleopard-clipboard"
        "bin/snowleopard-battery"
        "bin/snowleopard-wifi"
        "bin/snowleopard-bluetooth"
        "bin/snowleopard-calendar"
        "bin/snowleopard-volume"
        "bin/snowleopard-settings"
        "bin/snowleopard-spotlight"
        "bin/snowleopard-wallpaper"
        "bin/wf-menubar"
        "bin/wf-ws"
        "bin/wf-click"
        "lib/waybar-tooltip-guard.so"
        "lib/wayfire/libdecoration.so"
        "lib/wayfire/libanimate.so"
        "lib/wayfire/libscale.so"
        "lib/wayfire/libsimple-tile.so"
    )

    MISSING=0
    for f in "${REQUIRED_FILES[@]}"; do
        if [[ ! -f "$DIST_DIR/$f" ]]; then
            echo "ERRO: artefato ausente em $DIST_DIR/$f" >&2
            MISSING=1
        fi
    done
    if [[ "$MISSING" -ne 0 ]]; then
        echo "Execute primeiro: ./scripts/build-all.sh" >&2
        exit 1
    fi

    WF_VER="$(pkg-config --modversion wayfire 2>/dev/null || echo unknown)"
    cat > "$DIST_DIR/BUILD_INFO.txt" <<EOF
arch=${ARCH}
wayfire_version=${WF_VER}
built_at=$(date -u +%Y-%m-%dT%H:%M:%SZ)
EOF

    BIN_TARBALL="$RELEASE_DIR/$BIN_ASSET_NAME"
    tar -C "$DIST_DIR" -czf "$BIN_TARBALL" bin lib BUILD_INFO.txt
    (
        cd "$RELEASE_DIR"
        sha256sum "$BIN_ASSET_NAME" > SHA256SUMS.txt
    )

    echo "✓ Pacote de binários gerado:"
    ls -lh "$BIN_TARBALL" "$RELEASE_DIR/SHA256SUMS.txt"
fi

# ------------------------------------------------------------------------------
# 2. Pacote de ícones (WhiteSur) e cursores (macOS) para tag dedicada assets-v1
# ------------------------------------------------------------------------------
if [[ "$PACK_ASSETS" -eq 1 ]]; then
    ICON_THEMES=(
        "macOS"
        "macOS-White"
        "WhiteSur"
        "WhiteSur-dark"
        "WhiteSur-light"
    )

    FOUND_THEMES=()
    for theme in "${ICON_THEMES[@]}"; do
        if [[ -d "$ICONS_SRC_DIR/$theme" ]]; then
            FOUND_THEMES+=("$theme")
        else
            echo "AVISO: tema não encontrado em $ICONS_SRC_DIR/$theme (pulando)" >&2
        fi
    done

    if [[ "${#FOUND_THEMES[@]}" -eq 0 ]]; then
        echo "ERRO: nenhum tema de ícones/cursores encontrado em $ICONS_SRC_DIR" >&2
        exit 1
    fi

    ASSETS_TARBALL="$RELEASE_DIR/$ASSETS_TAR_NAME"
    echo "==> Compactando ícones e cursores (${FOUND_THEMES[*]}) com xz (pode levar alguns segundos)..."
    XZ_OPT="-T0 -6" tar -C "$ICONS_SRC_DIR" -cJf "$ASSETS_TARBALL" "${FOUND_THEMES[@]}"
    (
        cd "$RELEASE_DIR"
        sha256sum "$ASSETS_TAR_NAME" > SHA256SUMS-assets.txt
    )

    echo "✓ Pacote de ícones e cursores gerado:"
    ls -lh "$ASSETS_TARBALL" "$RELEASE_DIR/SHA256SUMS-assets.txt"
fi

echo ""
echo "Resumo para upload na aba Releases do GitHub:"
if [[ "$PACK_BINARIES" -eq 1 ]]; then
    echo "  • Release principal (ex.: v1.0.0 — marque como Latest):"
    echo "      - $BIN_ASSET_NAME"
    echo "      - SHA256SUMS.txt"
fi
if [[ "$PACK_ASSETS" -eq 1 ]]; then
    echo "  • Release dedicado de assets (tag: assets-v1 — DESMARQUE 'Set as the latest release'):"
    echo "      - $ASSETS_TAR_NAME"
    echo "      - SHA256SUMS-assets.txt"
fi
