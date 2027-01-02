#!/usr/bin/env bash
# ==============================================================================
# Snow Leopard Modernized (Wayfire) — Instalador & Atualizador
#
# Instalação / atualização em um único comando (sem precisar clonar antes):
#   curl -fsSL https://raw.githubusercontent.com/ericksantos2/snow-leopard-rice/main/install.sh | bash
#
# Comportamento de versão:
#   - Salva a versão instalada em ~/.config/snowleopard/installed-version.
#   - Ao rodar novamente, compara com a versão mais recente nos Releases do GitHub:
#       • Se houver versão mais nova -> atualiza automaticamente (preservando
#         settings.json, dock.json e launchpad-groups.json, e sem rebaixar os
#         ícones/cursores se a tag assets-v1 já estiver instalada).
#       • Se já estiver atualizado -> avisa e encerra sem rebaixar nada
#         (use --force para forçar reinstalação).
#
# Modos de obtenção dos binários nativos (C++, C, Rust e plugins Wayfire):
#   1) GitHub Releases (padrão): baixa o pacote pré-compilado da aba Releases
#   2) Build local (--local [DIR|TARBALL]): usa artefatos compilados localmente
# ==============================================================================
set -euo pipefail

main() {
    local ORIG_ARGS=("$@")

    # ==========================================================================
    # CONFIGURAÇÃO DO REPOSITÓRIO GITHUB
    # ==========================================================================
    local GITHUB_REPO="${SNOWLEOPARD_GITHUB_REPO:-ericksantos2/snow-leopard-rice}"
    local RELEASE_TAG="${SNOWLEOPARD_RELEASE_TAG:-latest}"
    local ASSETS_RELEASE_TAG="${SNOWLEOPARD_ASSETS_TAG:-assets-v1}"
    local CLONE_BRANCH="${SNOWLEOPARD_BRANCH:-main}"
    local CLONE_DIR=""
    local VERSION_FILE="${HOME}/.config/snowleopard/installed-version"

    local SELF_PATH="${BASH_SOURCE[0]:-}"
    local SCRIPT_DIR=""
    local INVOKED_VIA_PIPE=1
    if [[ -n "$SELF_PATH" && -e "$SELF_PATH" ]]; then
        SCRIPT_DIR="$(cd "$(dirname "$SELF_PATH")" && pwd)"
        INVOKED_VIA_PIPE=0
    fi

    local ARCH
    ARCH="$(uname -m)"
    local ASSET_NAME="snowleopard-prebuilt-linux-${ARCH}.tar.gz"
    local ASSETS_TAR_NAME="snowleopard-icons-cursors.tar.xz"

    local MODE="release"        # release | local | configs-only
    local EXPLICIT_RELEASE=0
    local LOCAL_PATH=""
    local LOCAL_ASSETS_PATH=""
    local SKIP_ASSETS=0
    local SKIP_DEPS=0
    local FORCE=0
    local RESET_CONFIGS=0
    local CHECK_UPDATE_ONLY=0
    local DRY_RUN=0
    local SKIP_BACKUP=0
    local WITH_SDDM=0
    local WITH_BOOT=0
    local WITH_SAFE_SESSION=0
    local WITH_CEDILLA=0
    local WITH_WIDGETS=0
    local WITH_NEMO_EXTRAS=0
    local WITH_BLUETOOTH=0
    local WITH_NVIDIA_PRIME=0
    local WITH_NETWORK_SHARE=0
    local NO_MENU=0

    log()  { printf '\033[1;34m==>\033[0m %s\n' "$*"; }
    ok()   { printf '\033[1;32m  ✓\033[0m %s\n' "$*"; }
    warn() { printf '\033[1;33m  !\033[0m %s\n' "$*" >&2; }
    err()  { printf '\033[1;31mERRO:\033[0m %s\n' "$*" >&2; }

    usage() {
        cat <<EOF
Uso:
  # Instalação ou atualização automática em um comando:
  curl -fsSL https://raw.githubusercontent.com/${GITHUB_REPO}/main/install.sh | bash

  # Passando opções via curl:
  curl -fsSL https://raw.githubusercontent.com/${GITHUB_REPO}/main/install.sh | bash -s -- [opções]

  # Ou rodando localmente após clonar o repositório:
  ./install.sh [opções]

Instala ou atualiza a interface Snow Leopard Modernized (~/.config e ~/.local).
A versão instalada fica salva em ~/.config/snowleopard/installed-version.

Modos de obtenção dos binários compilados:
  (padrão)                Baixa o pacote pré-compilado da aba Releases do GitHub
                          e atualiza automaticamente se houver versão mais recente
  --local [CAMINHO]       Usa binários compilados localmente em vez do GitHub.
                          CAMINHO pode ser:
                            - diretório de build com bin/ e lib/ (padrão: ./dist)
                            - arquivo .tar.gz gerado por ./scripts/package-release.sh
  --configs-only          Instala apenas configurações, scripts Python/Bash e temas

Opções de Versão e Atualização:
  --check-update          Apenas verifica a versão instalada vs. versão mais recente no GitHub
  --force                 Força reinstalação mesmo se já estiver na versão mais recente
                          (também rebaixa ícones/cursores)
  --reset-configs         Em atualizações, sobrescreve também settings.json, dock.json e
                          launchpad-groups.json (por padrão eles são preservados)

Opções de Repositório / Release (GitHub):
  --repo OWNER/REPO       Define o repositório GitHub (padrão: ${GITHUB_REPO})
  --branch BRANCH         Branch ao clonar automaticamente via curl (padrão: ${CLONE_BRANCH})
  --clone-dir DIR         Mantém o clone do repositório em DIR em vez de pasta temporária
  --release TAG           Tag do release de binários ou 'latest' (padrão: ${RELEASE_TAG})
  --assets-release TAG    Tag dedicada dos ícones/cursores macOS (padrão: ${ASSETS_RELEASE_TAG})

Opções de Ícones e Cursores (WhiteSur + macOS):
  --local-assets CAMINHO  Usa um .tar.xz local ou pasta com macOS/WhiteSur em vez do GitHub
  --skip-assets           Não baixa nem instala o pacote de ícones/cursores macOS

Outras opções:
  --skip-deps             Ignora a verificação de dependências do sistema (não recomendado)
  --skip-backup           Não cria backup automático das configs existentes
  --dry-run               Mostra o que seria feito sem alterar arquivos
  --with-sddm             Ao final, executa sudo snowleopard-install-sddm
  --with-boot             Ao final, executa sudo snowleopard-install-boot (Plymouth)
  --with-safe-session     Ao final, registra a sessão "Wayfire Segurança"
  --with-cedilla          Ao final, configura correção de cedilha (ç) para teclados internacionais (fcitx5)
  --with-widgets          Usa a variante snowleopard-shell-widgets (com suporte a widgets externos)
  --with-nemo-extras      Ao final, instala folder-color-nemo (pastas coloridas) via AUR (yay/paru)
  --with-bluetooth        Ao final, executa sudo snowleopard-install-bluetooth (bluez + bluetooth.service)
  --with-nvidia-prime     Ao final, executa sudo snowleopard-install-nvidia-prime (GPU híbrida + RTD3)
  --with-network-share    Ao final, executa sudo snowleopard-install-network-share (Samba + nemo-share)
  --no-menu               Não exibe o menu interativo de extras ao final da instalação
  -h, --help              Mostra esta ajuda

Exemplos:
  # 1. Instalar ou atualizar automaticamente em 1 comando:
  curl -fsSL https://raw.githubusercontent.com/${GITHUB_REPO}/main/install.sh | bash

  # 2. Apenas checar se há atualização disponível:
  curl -fsSL https://raw.githubusercontent.com/${GITHUB_REPO}/main/install.sh | bash -s -- --check-update

  # 3. Forçar reinstalação mesmo estando na mesma versão:
  curl -fsSL https://raw.githubusercontent.com/${GITHUB_REPO}/main/install.sh | bash -s -- --force

  # 4. Instalar usando build local em ./dist:
  ./scripts/build-all.sh
  ./install.sh --local ./dist
EOF
    }

    while [[ $# -gt 0 ]]; do
        case "$1" in
            --local)
                MODE="local"
                if [[ $# -ge 2 && "$2" != -* ]]; then
                    LOCAL_PATH="$2"
                    shift 2
                else
                    LOCAL_PATH="${SCRIPT_DIR:-$PWD}/dist"
                    shift
                fi
                ;;
            --local=*)
                MODE="local"
                LOCAL_PATH="${1#*=}"
                shift
                ;;
            --local-assets)
                LOCAL_ASSETS_PATH="$2"
                shift 2
                ;;
            --local-assets=*)
                LOCAL_ASSETS_PATH="${1#*=}"
                shift
                ;;
            --skip-assets)
                SKIP_ASSETS=1
                shift
                ;;
            --skip-deps)
                SKIP_DEPS=1
                shift
                ;;
            --force)
                FORCE=1
                shift
                ;;
            --reset-configs)
                RESET_CONFIGS=1
                shift
                ;;
            --check-update)
                CHECK_UPDATE_ONLY=1
                shift
                ;;
            --repo)
                GITHUB_REPO="$2"
                shift 2
                ;;
            --branch)
                CLONE_BRANCH="$2"
                shift 2
                ;;
            --clone-dir)
                CLONE_DIR="$2"
                shift 2
                ;;
            --release)
                RELEASE_TAG="$2"
                EXPLICIT_RELEASE=1
                shift 2
                ;;
            --assets-release)
                ASSETS_RELEASE_TAG="$2"
                shift 2
                ;;
            --configs-only)
                MODE="configs-only"
                shift
                ;;
            --skip-backup)
                SKIP_BACKUP=1
                shift
                ;;
            --dry-run)
                DRY_RUN=1
                shift
                ;;
            --with-sddm)
                WITH_SDDM=1
                shift
                ;;
            --with-boot)
                WITH_BOOT=1
                shift
                ;;
            --with-safe-session)
                WITH_SAFE_SESSION=1
                shift
                ;;
            --with-cedilla)
                WITH_CEDILLA=1
                shift
                ;;
            --with-widgets)
                WITH_WIDGETS=1
                shift
                ;;
            --with-nemo-extras)
                WITH_NEMO_EXTRAS=1
                shift
                ;;
            --with-bluetooth)
                WITH_BLUETOOTH=1
                shift
                ;;
            --with-nvidia-prime)
                WITH_NVIDIA_PRIME=1
                shift
                ;;
            --with-network-share)
                WITH_NETWORK_SHARE=1
                shift
                ;;
            --no-menu)
                NO_MENU=1
                shift
                ;;
            -h|--help)
                usage
                exit 0
                ;;
            *)
                err "Opção desconhecida: $1"
                usage >&2
                exit 1
                ;;
        esac
    done

    if [[ "$EUID" -eq 0 ]]; then
        err "Execute este instalador como usuário normal (não use sudo)."
        exit 1
    fi

    run_cmd() {
        if [[ "$DRY_RUN" -eq 1 ]]; then
            echo "  [dry-run] $*"
        else
            "$@"
        fi
    }

    require_cmd() {
        local cmd="$1"
        local pkg="${2:-$1}"
        if ! command -v "$cmd" >/dev/null 2>&1; then
            err "'${cmd}' não encontrado. Instale com: sudo pacman -S ${pkg}"
            exit 1
        fi
    }

    is_repo_configured() {
        [[ -n "$GITHUB_REPO" && "$GITHUB_REPO" != "SEU_USUARIO/projeto-interface" ]]
    }

    # Monta o comando exato para reexecutar o instalador (local ou via curl) com uma flag extra
    format_rerun_cmd() {
        local extra_flag="$1"
        local args_str=""
        local arg
        for arg in "${ORIG_ARGS[@]}"; do
            [[ "$arg" == "$extra_flag" ]] && continue
            args_str+=" $(printf '%q' "$arg")"
        done
        args_str+=" ${extra_flag}"

        if [[ "$INVOKED_VIA_PIPE" -eq 1 ]]; then
            printf 'curl -fsSL https://raw.githubusercontent.com/%s/%s/install.sh | bash -s --%s' \
                "$GITHUB_REPO" "$CLONE_BRANCH" "$args_str"
        else
            printf '%s%s' "${SELF_PATH:-./install.sh}" "$args_str"
        fi
    }

    # Verifica (e instala automaticamente no Arch Linux) dependências de runtime da interface
    check_runtime_dependencies() {
        if [[ "$SKIP_DEPS" -eq 1 ]]; then
            warn "Verificação de dependências ignorada (--skip-deps)."
            if ! command -v cliphist >/dev/null 2>&1; then
                warn "AVISO: 'cliphist' não está instalado — o histórico da área de transferência (Super+V) NÃO funcionará até instalar: sudo pacman -S cliphist"
            fi
            return 0
        fi

        log "Verificando dependências de runtime da interface..."

        local runtime_pkgs=(
            wayfire waybar hyprlock kitty nemo nemo-fileroller ffmpegthumbnailer playerctl
            gtk4 gtk4-layer-shell cairo gdk-pixbuf2 pango
            python python-gobject python-cairo
            ffmpeg wlr-randr grim slurp swappy wl-clipboard cliphist
            xdg-desktop-portal polkit-gnome inter-font ttf-jetbrains-mono-nerd
            noto-fonts noto-fonts-emoji noto-fonts-cjk noto-fonts-extra
        )

        # Áudio: respeita PulseAudio se já estiver instalado (evita conflito com pipewire-pulse/wireplumber)
        if command -v pacman >/dev/null 2>&1; then
            if pacman -Qi pulseaudio >/dev/null 2>&1; then
                runtime_pkgs+=(libpulse)
            else
                runtime_pkgs+=(wireplumber pipewire pipewire-pulse)
            fi
        else
            runtime_pkgs+=(wireplumber pipewire)
        fi

        # Detecta notebook (bateria real do sistema, ignorando periféricos HID)
        local is_laptop=0
        local ps_dir ps_type ps_scope
        for ps_dir in /sys/class/power_supply/*; do
            [[ -d "$ps_dir" ]] || continue
            ps_type="$(cat "$ps_dir/type" 2>/dev/null || true)"
            ps_scope="$(cat "$ps_dir/scope" 2>/dev/null || true)"
            if [[ "$ps_type" == "Battery" && "$ps_scope" != "Device" ]]; then
                is_laptop=1
                break
            fi
        done

        # Detecta driver de GPU para decodificação de vídeo por hardware (VA-API)
        local vaapi_pkg=""
        local drm_card drv_name
        for drm_card in /sys/class/drm/card[0-9]*; do
            [[ -d "$drm_card" && "$drm_card" != *-* ]] || continue
            if [[ -L "$drm_card/device/driver" ]]; then
                drv_name="$(basename "$(readlink -f "$drm_card/device/driver")")"
                case "$drv_name" in
                    i915|xe)        vaapi_pkg="intel-media-driver" ;;
                    amdgpu|radeon)  vaapi_pkg="libva-mesa-driver" ;;
                esac
            fi
        done

        if command -v pacman >/dev/null 2>&1; then
            if [[ "$is_laptop" -eq 1 ]]; then
                runtime_pkgs+=(brightnessctl swayidle power-profiles-daemon)
            fi
            if [[ -n "$vaapi_pkg" ]]; then
                runtime_pkgs+=("$vaapi_pkg")
            fi
        fi

        # Se estiver rodando via curl (fora do clone), também exige git/curl/tar/xz
        if [[ -z "$SCRIPT_DIR" || ! -d "${SCRIPT_DIR}/.config" ]]; then
            runtime_pkgs+=(git curl tar xz)
        fi

        local missing_pkgs=()
        if command -v pacman >/dev/null 2>&1; then
            local missing_out
            missing_out="$(pacman -T "${runtime_pkgs[@]}" 2>/dev/null || true)"
            if [[ -n "$missing_out" ]]; then
                while IFS= read -r line; do
                    [[ -n "$line" ]] && missing_pkgs+=("$line")
                done <<< "$missing_out"
            fi

            if [[ "${#missing_pkgs[@]}" -gt 0 ]]; then
                log "Dependências ausentes no Arch Linux serão instaladas automaticamente:"
                printf '  • %s\n' "${missing_pkgs[@]}"
                if printf '%s\n' "${missing_pkgs[@]}" | grep -qx "cliphist"; then
                    echo "  (Nota: 'cliphist' é obrigatório para o histórico da área de transferência Super+V funcionar.)"
                fi
                echo ""
                if [[ "$DRY_RUN" -eq 1 ]]; then
                    echo "  [dry-run] sudo pacman -S --needed ${missing_pkgs[*]}"
                else
                    local pac_rc=0
                    if [[ ! -t 0 && -r /dev/tty ]]; then
                        sudo pacman -S --needed "${missing_pkgs[@]}" </dev/tty || pac_rc=$?
                    else
                        sudo pacman -S --needed "${missing_pkgs[@]}" || pac_rc=$?
                    fi
                    if [[ "$pac_rc" -ne 0 ]]; then
                        err "Falha ao instalar as dependências automaticamente (código ${pac_rc})."
                        echo "Instale manualmente com:" >&2
                        echo "  sudo pacman -S --needed ${missing_pkgs[*]}" >&2
                        echo "" >&2
                        echo "Ou, se quiser ignorar esta verificação (não recomendado), rode com --skip-deps:" >&2
                        echo "  $(format_rerun_cmd "--skip-deps")" >&2
                        exit 1
                    fi
                fi
                ok "Dependências de runtime instaladas com sucesso!"
            else
                ok "Todas as dependências de runtime já estão instaladas."
            fi

            # Em notebooks, ativa power-profiles-daemon se instalado e ainda inativo
            if [[ "$is_laptop" -eq 1 && "$DRY_RUN" -eq 0 ]] && command -v powerprofilesctl >/dev/null 2>&1 && command -v systemctl >/dev/null 2>&1; then
                if ! systemctl is-active --quiet power-profiles-daemon.service 2>/dev/null; then
                    log "Ativando serviço power-profiles-daemon.service (planos de energia para notebook)..."
                    if [[ ! -t 0 && -r /dev/tty ]]; then
                        sudo systemctl enable --now power-profiles-daemon.service </dev/tty 2>/dev/null || true
                    else
                        sudo systemctl enable --now power-profiles-daemon.service 2>/dev/null || true
                    fi
                fi
            fi

            echo "  Dica opcional (AUR): folder-color-nemo (pastas coloridas no Nemo) e mpvpaper (wallpapers de vídeo/GIF)."
        else
            # Fallback para distros não-Arch: verifica comandos essenciais e bindings GTK4
            local missing_items=()
            local cmd
            for cmd in wayfire waybar hyprlock kitty nemo ffmpeg wlr-randr grim slurp swappy wl-copy cliphist wpctl python3 tar xz; do
                command -v "$cmd" >/dev/null 2>&1 || missing_items+=("$cmd")
            done
            if command -v python3 >/dev/null 2>&1; then
                if ! python3 -c "import gi; gi.require_version('Gtk', '4.0'); import cairo" >/dev/null 2>&1; then
                    missing_items+=("python-gobject/gtk4/python-cairo")
                fi
            fi
            if command -v ldconfig >/dev/null 2>&1; then
                if ! ldconfig -p 2>/dev/null | grep -q 'libgtk4-layer-shell\.so'; then
                    missing_items+=("gtk4-layer-shell")
                fi
            fi

            if [[ "${#missing_items[@]}" -gt 0 ]]; then
                err "Dependências obrigatórias ausentes no sistema:"
                printf '  • %s\n' "${missing_items[@]}" >&2
                if printf '%s\n' "${missing_items[@]}" | grep -qx "cliphist"; then
                    warn "Sem 'cliphist', o histórico da área de transferência (Super+V) não funcionará."
                fi
                echo "" >&2
                echo "Instale os pacotes equivalentes na sua distribuição (no Arch Linux):" >&2
                echo "  sudo pacman -S --needed ${runtime_pkgs[*]}" >&2
                echo "" >&2
                echo "Ou, se quiser ignorar esta verificação (não recomendado), rode com --skip-deps:" >&2
                echo "  $(format_rerun_cmd "--skip-deps")" >&2
                exit 1
            fi
            ok "Dependências essenciais detectadas."
        fi
    }

    # Compara duas versões semver (ex.: v1.1.0 vs v1.0.0) usando sort -V
    # Retorna via stdout: "eq", "gt" (a > b) ou "lt" (a < b)
    compare_versions() {
        local a="${1#v}"
        local b="${2#v}"
        a="${a#V}"
        b="${b#V}"
        if [[ "$a" == "$b" ]]; then
            echo "eq"
            return 0
        fi
        local highest
        highest="$(printf '%s\n%s\n' "$a" "$b" | sort -V | tail -n1)"
        if [[ "$highest" == "$a" ]]; then
            echo "gt"
        else
            echo "lt"
        fi
    }

    # Resolve a tag mais recente do GitHub sem gastar limite da API (segue redirect /releases/latest)
    resolve_latest_tag() {
        require_cmd curl curl
        local effective_url tag
        effective_url="$(curl -fsSI -o /dev/null -w '%{url_effective}' -L "https://github.com/${GITHUB_REPO}/releases/latest" 2>/dev/null || true)"
        if [[ "$effective_url" == *"/releases/tag/"* ]]; then
            tag="${effective_url##*/releases/tag/}"
            tag="${tag%%\?*}"
            tag="${tag%%#*}"
            printf '%s' "$tag"
        fi
    }

    # Lê o estado da instalação atual (se existir)
    local INSTALLED_VERSION=""
    local INSTALLED_ASSETS_VERSION=""
    local INSTALLED_SOURCE=""
    local INSTALLED_COMMIT=""
    local IS_UPDATE=0

    if [[ -f "$VERSION_FILE" ]]; then
        INSTALLED_VERSION="$(grep -E '^INSTALLED_VERSION=' "$VERSION_FILE" | head -n1 | cut -d= -f2- || true)"
        INSTALLED_ASSETS_VERSION="$(grep -E '^INSTALLED_ASSETS_VERSION=' "$VERSION_FILE" | head -n1 | cut -d= -f2- || true)"
        INSTALLED_SOURCE="$(grep -E '^INSTALLED_SOURCE=' "$VERSION_FILE" | head -n1 | cut -d= -f2- || true)"
        INSTALLED_COMMIT="$(grep -E '^INSTALLED_COMMIT=' "$VERSION_FILE" | head -n1 | cut -d= -f2- || true)"
    fi

    # --------------------------------------------------------------------------
    # Verificação de versão instalada vs. versão disponível no GitHub Releases
    # --------------------------------------------------------------------------
    local RESOLVED_TAG="$RELEASE_TAG"

    if [[ "$MODE" == "release" || "$CHECK_UPDATE_ONLY" -eq 1 ]]; then
        if ! is_repo_configured; then
            err "O repositório GitHub (GITHUB_REPO) não está configurado."
            exit 1
        fi

        if [[ "$RELEASE_TAG" == "latest" ]]; then
            log "Verificando versão mais recente em ${GITHUB_REPO}..."
            local detected_tag
            detected_tag="$(resolve_latest_tag)"
            if [[ -n "$detected_tag" ]]; then
                RESOLVED_TAG="$detected_tag"
            else
                warn "Não foi possível resolver o número da tag 'latest'; prosseguindo com 'latest'."
            fi
        fi

        if [[ "$CHECK_UPDATE_ONLY" -eq 1 ]]; then
            echo "  Versão instalada : ${INSTALLED_VERSION:-não instalada}"
            echo "  Assets instalados: ${INSTALLED_ASSETS_VERSION:-não instalados}"
            echo "  Último release   : ${RESOLVED_TAG}"
            if [[ -n "$INSTALLED_VERSION" && "$RESOLVED_TAG" != "latest" && "$INSTALLED_VERSION" != local* ]]; then
                local cmp
                cmp="$(compare_versions "$RESOLVED_TAG" "$INSTALLED_VERSION")"
                if [[ "$cmp" == "gt" ]]; then
                    echo ""
                    log "Atualização disponível: ${INSTALLED_VERSION} → ${RESOLVED_TAG}"
                    echo "  Execute para atualizar:"
                    echo "    curl -fsSL https://raw.githubusercontent.com/${GITHUB_REPO}/main/install.sh | bash"
                elif [[ "$cmp" == "eq" ]]; then
                    ok "Você já está na versão mais recente (${INSTALLED_VERSION})."
                else
                    ok "Versão instalada (${INSTALLED_VERSION}) é mais recente que ${RESOLVED_TAG}."
                fi
            fi
            exit 0
        fi

        if [[ -n "$INSTALLED_VERSION" ]]; then
            if [[ "$FORCE" -eq 1 ]]; then
                IS_UPDATE=1
                log "Reinstalação forçada (--force): ${INSTALLED_VERSION} → ${RESOLVED_TAG}"
            elif [[ "$RESOLVED_TAG" != "latest" && "$INSTALLED_VERSION" != local* ]]; then
                local cmp
                cmp="$(compare_versions "$RESOLVED_TAG" "$INSTALLED_VERSION")"
                if [[ "$cmp" == "eq" ]]; then
                    ok "Snow Leopard Modernized já está na versão mais recente (${INSTALLED_VERSION})!"
                    echo "  Para reinstalar mesmo assim, passe --force:"
                    echo "    $(format_rerun_cmd "--force")"
                    exit 0
                elif [[ "$cmp" == "gt" ]]; then
                    IS_UPDATE=1
                    log "Nova versão disponível! Atualizando automaticamente: ${INSTALLED_VERSION} → ${RESOLVED_TAG}"
                else
                    if [[ "$EXPLICIT_RELEASE" -eq 1 ]]; then
                        IS_UPDATE=1
                        warn "Instalando versão anterior solicitada via --release: ${INSTALLED_VERSION} → ${RESOLVED_TAG}"
                    else
                        ok "Versão instalada (${INSTALLED_VERSION}) já é mais recente que ${RESOLVED_TAG}."
                        echo "  Use --force para substituir pela versão ${RESOLVED_TAG}."
                        exit 0
                    fi
                fi
            else
                IS_UPDATE=1
                log "Atualizando instalação existente (${INSTALLED_VERSION} → ${RESOLVED_TAG})..."
            fi
        else
            log "Iniciando instalação nova (versão: ${RESOLVED_TAG})..."
        fi
    elif [[ -n "$INSTALLED_VERSION" ]]; then
        IS_UPDATE=1
    fi

    check_runtime_dependencies

    # --------------------------------------------------------------------------
    # Diretório temporário (limpo automaticamente ao sair)
    # --------------------------------------------------------------------------
    TMP_DIR="$(mktemp -d)"
    trap 'rm -rf "${TMP_DIR:-}"' EXIT

    # --------------------------------------------------------------------------
    # Detecção ou clone automático do repositório (suporte a curl | bash)
    # --------------------------------------------------------------------------
    local REPO_DIR=""
    if [[ -n "$SCRIPT_DIR" && -d "${SCRIPT_DIR}/.config" && -d "${SCRIPT_DIR}/local" ]]; then
        REPO_DIR="$SCRIPT_DIR"
    else
        if ! command -v git >/dev/null 2>&1; then
            err "git não encontrado! O git é obrigatório para clonar o repositório automaticamente."
            echo "Instale com: sudo pacman -S git" >&2
            exit 1
        fi

        local repo_url="https://github.com/${GITHUB_REPO}.git"
        local target_clone_dir="${CLONE_DIR:-${TMP_DIR}/repo}"

        log "Repositório local não detectado — clonando ${repo_url} (branch: ${CLONE_BRANCH})..."
        if [[ -n "$CLONE_DIR" && -d "${CLONE_DIR}/.git" ]]; then
            log "Atualizando clone existente em ${CLONE_DIR}..."
            if [[ "$DRY_RUN" -eq 1 ]]; then
                echo "  [dry-run] git -C '${CLONE_DIR}' pull --ff-only"
            else
                git -C "$CLONE_DIR" pull --ff-only || warn "Não foi possível atualizar o clone existente; usando estado local."
            fi
            REPO_DIR="$(cd "$CLONE_DIR" && pwd)"
        else
            if [[ "$DRY_RUN" -eq 1 ]]; then
                echo "  [dry-run] git clone --depth 1 --branch '${CLONE_BRANCH}' '${repo_url}' '${target_clone_dir}'"
                REPO_DIR="$target_clone_dir"
            else
                git clone --depth 1 --branch "$CLONE_BRANCH" "$repo_url" "$target_clone_dir"
                REPO_DIR="$(cd "$target_clone_dir" && pwd)"
                ok "Repositório clonado em ${REPO_DIR}."
            fi
        fi
    fi

    # Verifica ferramentas básicas necessárias na instalação real
    if [[ "$DRY_RUN" -eq 0 ]]; then
        require_cmd tar tar
        require_cmd python3 python
    fi

    # --------------------------------------------------------------------------
    # Preparação dos artefatos binários (GitHub Releases OU diretório/tarball local)
    # --------------------------------------------------------------------------
    local STAGED_BINARIES_DIR=""

    prepare_from_github_release() {
        local base_url
        if [[ "$RESOLVED_TAG" == "latest" ]]; then
            base_url="https://github.com/${GITHUB_REPO}/releases/latest/download"
        else
            base_url="https://github.com/${GITHUB_REPO}/releases/download/${RESOLVED_TAG}"
        fi

        local tarball_url="${base_url}/${ASSET_NAME}"
        local sums_url="${base_url}/SHA256SUMS.txt"

        log "Baixando binários pré-compilados de GitHub Releases (${GITHUB_REPO} @ ${RESOLVED_TAG})..."
        echo "  URL: ${tarball_url}"

        if [[ "$DRY_RUN" -eq 1 ]]; then
            echo "  [dry-run] curl -fL '${tarball_url}' -o '${TMP_DIR}/${ASSET_NAME}'"
            echo "  [dry-run] tar -xzf '${TMP_DIR}/${ASSET_NAME}' -C '${TMP_DIR}/prebuilt'"
            STAGED_BINARIES_DIR="${TMP_DIR}/prebuilt"
            return 0
        fi

        require_cmd curl curl

        curl -fL --progress-bar "$tarball_url" -o "${TMP_DIR}/${ASSET_NAME}"

        if curl -fsSL "$sums_url" -o "${TMP_DIR}/SHA256SUMS.txt" 2>/dev/null; then
            log "Verificando integridade dos binários (SHA256SUMS.txt)..."
            (
                cd "$TMP_DIR"
                grep " ${ASSET_NAME}\$" SHA256SUMS.txt | sha256sum -c -
            )
        else
            warn "SHA256SUMS.txt não encontrado no release; pulando verificação de checksum."
        fi

        mkdir -p "${TMP_DIR}/prebuilt"
        tar -xzf "${TMP_DIR}/${ASSET_NAME}" -C "${TMP_DIR}/prebuilt"
        STAGED_BINARIES_DIR="${TMP_DIR}/prebuilt"
    }

    prepare_from_local() {
        if [[ -z "$LOCAL_PATH" ]]; then
            LOCAL_PATH="${REPO_DIR}/dist"
        fi

        if [[ -f "$LOCAL_PATH" ]]; then
            log "Usando tarball local: ${LOCAL_PATH}"
            if [[ "$DRY_RUN" -eq 1 ]]; then
                echo "  [dry-run] tar -xzf '${LOCAL_PATH}' -C '${TMP_DIR}/prebuilt'"
                STAGED_BINARIES_DIR="${TMP_DIR}/prebuilt"
                return 0
            fi
            mkdir -p "${TMP_DIR}/prebuilt"
            tar -xzf "$LOCAL_PATH" -C "${TMP_DIR}/prebuilt"
            STAGED_BINARIES_DIR="${TMP_DIR}/prebuilt"
        elif [[ -d "$LOCAL_PATH" ]]; then
            log "Usando diretório de build local: ${LOCAL_PATH}"
            STAGED_BINARIES_DIR="$(cd "$LOCAL_PATH" && pwd)"
        else
            err "Caminho local não encontrado: ${LOCAL_PATH}"
            echo "Compile primeiro com: ./scripts/build-all.sh" >&2
            exit 1
        fi
    }

    validate_staged_binaries() {
        [[ "$DRY_RUN" -eq 1 ]] && return 0

        local required=(
            "bin/snowleopard-shell"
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

        local missing=0
        for f in "${required[@]}"; do
            if [[ ! -f "${STAGED_BINARIES_DIR}/${f}" ]]; then
                warn "Artefato ausente: ${STAGED_BINARIES_DIR}/${f}"
                missing=1
            fi
        done

        if [[ "$missing" -ne 0 ]]; then
            err "Alguns binários/plugins obrigatórios não foram encontrados em ${STAGED_BINARIES_DIR}."
            echo "Dica: execute ./scripts/build-all.sh para gerar todos os artefatos." >&2
            exit 1
        fi

        if [[ -f "${STAGED_BINARIES_DIR}/BUILD_INFO.txt" ]] && command -v pkg-config >/dev/null 2>&1; then
            local built_wf sys_wf
            built_wf="$(grep '^wayfire_version=' "${STAGED_BINARIES_DIR}/BUILD_INFO.txt" | cut -d= -f2 || true)"
            sys_wf="$(pkg-config --modversion wayfire 2>/dev/null || true)"
            if [[ -n "$built_wf" && -n "$sys_wf" && "$built_wf" != "$sys_wf" ]]; then
                warn "Os plugins Wayfire foram compilados para Wayfire ${built_wf}, mas o sistema possui ${sys_wf}."
                warn "Se o Wayfire falhar ao carregar plugins, recompile localmente: ./scripts/build-all.sh --only wayfire-plugins"
            fi
        fi
    }

    # --------------------------------------------------------------------------
    # Ícones (WhiteSur) e Cursores (macOS) — Tag dedicada (assets-v1) ou local
    # --------------------------------------------------------------------------
    local FINAL_ASSETS_VERSION="$INSTALLED_ASSETS_VERSION"

    install_icons_and_cursors() {
        if [[ "$SKIP_ASSETS" -eq 1 ]]; then
            log "Pulando instalação de ícones e cursores (--skip-assets)."
            return 0
        fi

        local dst_icons="${HOME}/.local/share/icons"

        # Em atualizações normais (sem --force e sem --local-assets), pula o download de 11 MB
        # se a mesma tag de assets já estiver instalada em disco
        if [[ "$IS_UPDATE" -eq 1 && "$FORCE" -eq 0 && -z "$LOCAL_ASSETS_PATH" && \
              "$INSTALLED_ASSETS_VERSION" == "$ASSETS_RELEASE_TAG" && \
              -d "${dst_icons}/macOS" && -d "${dst_icons}/WhiteSur" ]]; then
            ok "Ícones WhiteSur e cursores macOS (${ASSETS_RELEASE_TAG}) já estão atualizados; pulando download."
            FINAL_ASSETS_VERSION="$ASSETS_RELEASE_TAG"
            return 0
        fi

        run_cmd mkdir -p "$dst_icons"

        local resolved_local="$LOCAL_ASSETS_PATH"

        # Em modo --local sem --local-assets, detecta tarball local em ./release/ se existir
        if [[ -z "$resolved_local" && "$MODE" == "local" ]]; then
            if [[ -f "${REPO_DIR}/release/${ASSETS_TAR_NAME}" ]]; then
                resolved_local="${REPO_DIR}/release/${ASSETS_TAR_NAME}"
            elif [[ -d "$LOCAL_PATH" && -f "${LOCAL_PATH}/${ASSETS_TAR_NAME}" ]]; then
                resolved_local="${LOCAL_PATH}/${ASSETS_TAR_NAME}"
            fi
        fi

        if [[ -n "$resolved_local" ]]; then
            if [[ -f "$resolved_local" ]]; then
                log "Instalando ícones WhiteSur e cursores macOS a partir do arquivo local: ${resolved_local}"
                run_cmd tar -xJf "$resolved_local" -C "$dst_icons"
                FINAL_ASSETS_VERSION="local"
                ok "Ícones e cursores instalados em ${dst_icons}."
                return 0
            elif [[ -d "$resolved_local" ]]; then
                log "Instalando ícones WhiteSur e cursores macOS a partir da pasta local: ${resolved_local}"
                local copied=0
                for theme in macOS macOS-White WhiteSur WhiteSur-dark WhiteSur-light; do
                    if [[ -d "${resolved_local}/${theme}" ]]; then
                        run_cmd cp -a "${resolved_local}/${theme}" "${dst_icons}/"
                        copied=1
                    fi
                done
                if [[ "$copied" -eq 0 ]]; then
                    warn "Nenhum tema (macOS / WhiteSur) encontrado em ${resolved_local}."
                else
                    FINAL_ASSETS_VERSION="local"
                    ok "Ícones e cursores instalados em ${dst_icons}."
                fi
                return 0
            else
                err "Caminho de --local-assets não encontrado: ${resolved_local}"
                exit 1
            fi
        fi

        if ! is_repo_configured; then
            if [[ -d "${dst_icons}/macOS" && -d "${dst_icons}/WhiteSur" ]]; then
                ok "Ícones WhiteSur e cursores macOS já presentes em ${dst_icons}."
            else
                warn "Ícones/cursores macOS não instalados (GITHUB_REPO não configurado e nenhum --local-assets fornecido)."
            fi
            return 0
        fi

        local assets_base_url="https://github.com/${GITHUB_REPO}/releases/download/${ASSETS_RELEASE_TAG}"
        local assets_url="${assets_base_url}/${ASSETS_TAR_NAME}"
        local assets_sums_url="${assets_base_url}/SHA256SUMS-assets.txt"

        log "Baixando ícones WhiteSur e cursores macOS (${GITHUB_REPO} @ ${ASSETS_RELEASE_TAG})..."
        echo "  URL: ${assets_url}"

        if [[ "$DRY_RUN" -eq 1 ]]; then
            echo "  [dry-run] curl -fL '${assets_url}' -o '${TMP_DIR}/${ASSETS_TAR_NAME}'"
            echo "  [dry-run] tar -xJf '${TMP_DIR}/${ASSETS_TAR_NAME}' -C '${dst_icons}'"
            FINAL_ASSETS_VERSION="$ASSETS_RELEASE_TAG"
            ok "Ícones e cursores (simulação)."
            return 0
        fi

        require_cmd curl curl
        require_cmd xz xz

        curl -fL --progress-bar "$assets_url" -o "${TMP_DIR}/${ASSETS_TAR_NAME}"

        if curl -fsSL "$assets_sums_url" -o "${TMP_DIR}/SHA256SUMS-assets.txt" 2>/dev/null; then
            log "Verificando integridade dos ícones/cursores (SHA256SUMS-assets.txt)..."
            (
                cd "$TMP_DIR"
                grep " ${ASSETS_TAR_NAME}\$" SHA256SUMS-assets.txt | sha256sum -c -
            )
        else
            warn "SHA256SUMS-assets.txt não encontrado em ${ASSETS_RELEASE_TAG}; pulando verificação de checksum."
        fi

        tar -xJf "${TMP_DIR}/${ASSETS_TAR_NAME}" -C "$dst_icons"
        FINAL_ASSETS_VERSION="$ASSETS_RELEASE_TAG"
        ok "Ícones WhiteSur e cursores macOS instalados em ${dst_icons}."
    }

    # --------------------------------------------------------------------------
    # Backup das configurações atuais
    # --------------------------------------------------------------------------
    backup_existing() {
        [[ "$SKIP_BACKUP" -eq 1 ]] && return 0

        local backup_dir="${HOME}/.backup-snowleopard-$(date +%Y%m%d-%H%M%S)"
        local targets=(
            "${HOME}/.config/wayfire.ini"
            "${HOME}/.config/wayfire-safe.ini"
            "${HOME}/.config/waybar"
            "${HOME}/.config/snowleopard"
            "${HOME}/.config/swappy"
            "${HOME}/.config/hypr"
            "${HOME}/.config/kitty"
            "${HOME}/.config/wofi"
            "${HOME}/.config/gtk-3.0"
            "${HOME}/.config/gtk-4.0"
            "${HOME}/.config/qt5ct"
            "${HOME}/.config/qt6ct"
            "${HOME}/.config/environment.d/wayfire-snowleopard.conf"
            "${HOME}/.config/environment.d/snowleopard-cursor.conf"
        )

        local any_exists=0
        for t in "${targets[@]}"; do
            if [[ -e "$t" ]]; then
                any_exists=1
                break
            fi
        done

        if [[ "$any_exists" -eq 0 ]]; then
            return 0
        fi

        log "Fazendo backup das configurações existentes em ${backup_dir}..."
        run_cmd mkdir -p "$backup_dir"
        for t in "${targets[@]}"; do
            if [[ -e "$t" ]]; then
                local rel="${t#"${HOME}/"}"
                run_cmd mkdir -p "${backup_dir}/$(dirname "$rel")"
                run_cmd cp -a "$t" "${backup_dir}/${rel}"
            fi
        done
        ok "Backup concluído."
    }

    # --------------------------------------------------------------------------
    # Preservação de preferências pessoais durante atualizações
    # --------------------------------------------------------------------------
    local PRESERVED_PREFS=(
        ".config/snowleopard/settings.json"
        ".config/snowleopard/launchpad-groups.json"
        ".config/snowleopard/desktop-positions.json"
        ".config/hypr/dock.json"
    )

    save_user_prefs_for_update() {
        [[ "$IS_UPDATE" -eq 0 || "$RESET_CONFIGS" -eq 1 ]] && return 0
        mkdir -p "${TMP_DIR}/preserved"
        for rel in "${PRESERVED_PREFS[@]}"; do
            if [[ -f "${HOME}/${rel}" ]]; then
                if [[ "$DRY_RUN" -eq 1 ]]; then
                    echo "  [dry-run] preservar preferência do usuário: ~/${rel}"
                else
                    mkdir -p "${TMP_DIR}/preserved/$(dirname "$rel")"
                    cp -a "${HOME}/${rel}" "${TMP_DIR}/preserved/${rel}"
                fi
            fi
        done
        # Preserva também waybar/config.jsonc para merge aditivo (nunca sobrescreve chaves locais)
        if [[ -f "${HOME}/.config/waybar/config.jsonc" ]]; then
            if [[ "$DRY_RUN" -eq 1 ]]; then
                echo "  [dry-run] preservar chaves locais de ~/.config/waybar/config.jsonc"
            else
                cp -a "${HOME}/.config/waybar/config.jsonc" "${TMP_DIR}/preserved/waybar-config.jsonc.prev"
            fi
        fi
        # Preserva todas as seções/chaves existentes do wayfire.ini (adiciona apenas chaves/seções novas)
        if [[ -f "${HOME}/.config/wayfire.ini" ]]; then
            if [[ "$DRY_RUN" -eq 1 ]]; then
                echo "  [dry-run] preservar chaves e seções existentes de ~/.config/wayfire.ini"
            else
                cp -a "${HOME}/.config/wayfire.ini" "${TMP_DIR}/preserved/wayfire.ini.prev"
            fi
        fi
    }

    restore_user_prefs_after_update() {
        [[ "$IS_UPDATE" -eq 0 || "$RESET_CONFIGS" -eq 1 ]] && return 0
        local restored=0
        for rel in "${PRESERVED_PREFS[@]}"; do
            if [[ -f "${TMP_DIR}/preserved/${rel}" ]]; then
                # Merge aditivo para JSONs (mantém chaves locais, adiciona apenas chaves novas do repo)
                if [[ "$rel" == *.json && -f "${HOME}/${rel}" ]]; then
                    python3 - "${TMP_DIR}/preserved/${rel}" "${HOME}/${rel}" << 'PYEOF'
import json, sys
from pathlib import Path

prev_p, cur_p = Path(sys.argv[1]), Path(sys.argv[2])
try:
    prev = json.loads(prev_p.read_text(encoding="utf-8"))
    new  = json.loads(cur_p.read_text(encoding="utf-8"))
except Exception:
    # Em caso de erro de parse, preserva o arquivo local intacto
    cur_p.write_text(prev_p.read_text(encoding="utf-8", errors="ignore"), encoding="utf-8")
    raise SystemExit(0)

def merge_add_missing(local, template):
    if isinstance(local, dict) and isinstance(template, dict):
        merged = dict(local)
        for k, v in template.items():
            if k not in merged:
                merged[k] = v
            else:
                merged[k] = merge_add_missing(merged[k], v)
        return merged
    return local

merged = merge_add_missing(prev, new)
cur_p.write_text(json.dumps(merged, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
PYEOF
                else
                    cp -a "${TMP_DIR}/preserved/${rel}" "${HOME}/${rel}"
                fi
                restored=1
            fi
        done

        # Merge aditivo para ~/.config/waybar/config.jsonc
        if [[ -f "${TMP_DIR}/preserved/waybar-config.jsonc.prev" && -f "${HOME}/.config/waybar/config.jsonc" ]]; then
            python3 - "${TMP_DIR}/preserved/waybar-config.jsonc.prev" "${HOME}/.config/waybar/config.jsonc" << 'PYEOF'
import json, sys
from pathlib import Path

prev_p, cur_p = Path(sys.argv[1]), Path(sys.argv[2])
try:
    prev = json.loads(prev_p.read_text(encoding="utf-8"))
    new  = json.loads(cur_p.read_text(encoding="utf-8"))
except Exception:
    cur_p.write_text(prev_p.read_text(encoding="utf-8", errors="ignore"), encoding="utf-8")
    raise SystemExit(0)

def merge_add_missing(local, template):
    if isinstance(local, dict) and isinstance(template, dict):
        merged = dict(local)
        for k, v in template.items():
            if k not in merged:
                merged[k] = v
            else:
                merged[k] = merge_add_missing(merged[k], v)
        return merged
    return local

merged = merge_add_missing(prev, new)

# Migra comandos legados de popovers/status em Python para os módulos C++ integrados ao snowleopard-shell
home_str = str(Path.home())
legacy_replacements = {
    ".config/waybar/scripts/wifi-status.py": f"{home_str}/.local/bin/snowleopard-wifi status",
    ".config/waybar/scripts/wifi-popover.py": f"{home_str}/.local/bin/snowleopard-wifi --toggle",
    ".config/waybar/scripts/bluetooth-status.py": f"{home_str}/.local/bin/snowleopard-bluetooth status",
    ".config/waybar/scripts/bluetooth-popover.py": f"{home_str}/.local/bin/snowleopard-bluetooth --toggle",
    ".config/waybar/scripts/calendar-popover.py": f"{home_str}/.local/bin/snowleopard-calendar --toggle",
    ".config/waybar/scripts/volume-popover.py": f"{home_str}/.local/bin/snowleopard-volume --toggle",
}
for mod_val in merged.values():
    if not isinstance(mod_val, dict):
        continue
    for field in ("exec", "on-click"):
        val = mod_val.get(field)
        if not isinstance(val, str):
            continue
        for suffix, target_cmd in legacy_replacements.items():
            if val.endswith(suffix):
                mod_val[field] = target_cmd
                break

# Garante que módulos novos da barra (ex.: custom/wifi, custom/bluetooth, custom/battery, pulseaudio)
# sejam inseridos em modules-right durante atualizações sem perder a ordem customizada.
if isinstance(merged.get("modules-right"), list) and isinstance(new.get("modules-right"), list):
    mr = ["pulseaudio" if m == "wireplumber" else m for m in merged["modules-right"]]
    tpl_mr = new["modules-right"]
    for idx, mod in enumerate(tpl_mr):
        if mod not in mr:
            # Tenta inserir antes do próximo módulo do template que já exista em mr
            inserted = False
            for nxt in tpl_mr[idx + 1:]:
                if nxt in mr:
                    mr.insert(mr.index(nxt), mod)
                    inserted = True
                    break
            if not inserted:
                mr.append(mod)
    merged["modules-right"] = mr
cur_p.write_text(json.dumps(merged, indent=4, ensure_ascii=False) + "\n", encoding="utf-8")
PYEOF
            restored=1
        fi

        # Merge aditivo para ~/.config/wayfire.ini:
        # mantém TODAS as seções/chaves locais intactas e só adiciona seções/chaves novas do repositório.
        if [[ -f "${TMP_DIR}/preserved/wayfire.ini.prev" && -f "${HOME}/.config/wayfire.ini" ]]; then
            python3 - "${TMP_DIR}/preserved/wayfire.ini.prev" "${HOME}/.config/wayfire.ini" << 'PYEOF'
import re, sys
from pathlib import Path

prev_txt = Path(sys.argv[1]).read_text(encoding="utf-8", errors="ignore")
new_txt  = Path(sys.argv[2]).read_text(encoding="utf-8", errors="ignore")
cur_path = Path(sys.argv[2])

sec_re = re.compile(r"^\s*\[([^\]]+)\]\s*$")
kv_re  = re.compile(r"^\s*([A-Za-z0-9_.\-:]+)\s*=")

def parse_ini(txt: str):
    order: list[str] = []
    sections: dict[str, list[str]] = {}
    keys: dict[str, set[str]] = {}
    preamble: list[str] = []
    cur = None
    for line in txt.splitlines():
        m = sec_re.match(line)
        if m:
            cur = m.group(1).strip()
            if cur not in sections:
                order.append(cur)
                sections[cur] = [line]
                keys[cur] = set()
            continue
        if cur is None:
            preamble.append(line)
            continue
        sections[cur].append(line)
        km = kv_re.match(line)
        if km:
            keys[cur].add(km.group(1).strip())
    return preamble, order, sections, keys

prev_pre, prev_ord, prev_sec, prev_keys = parse_ini(prev_txt)
_,        new_ord,  new_sec,  _         = parse_ini(new_txt)

added: list[str] = []
for sec in new_ord:
    if sec not in prev_sec:
        # Seção inteiramente nova no repositório
        prev_ord.append(sec)
        prev_sec[sec] = list(new_sec[sec])
        added.append(f"[{sec}] (nova seção)")
        continue
    # Seção já existe localmente: adiciona apenas chaves que ainda não existem
    for line in new_sec[sec][1:]:
        km = kv_re.match(line)
        if not km:
            continue
        k = km.group(1).strip()
        if k not in prev_keys[sec]:
            # Remove linhas em branco no final da seção antes de anexar a nova chave
            while prev_sec[sec] and prev_sec[sec][-1].strip() == "":
                prev_sec[sec].pop()
            prev_sec[sec].append(line)
            prev_keys[sec].add(k)
            added.append(f"[{sec}] {k}")
        elif sec == "command" and k in ("command_volume_up", "command_volume_down", "command_mute"):
            # Migra binds antigas somente-wpctl para fallback universal wpctl || pactl (suporta PulseAudio)
            for idx_l, existing_line in enumerate(prev_sec[sec]):
                if re.match(rf"^\s*{re.escape(k)}\s*=\s*wpctl\b", existing_line):
                    prev_sec[sec][idx_l] = line
                    added.append(f"[{sec}] {k} (atualizado para wpctl || pactl)")
                    break

out_lines: list[str] = []
out_lines.extend(prev_pre)
for sec in prev_ord:
    if out_lines and out_lines[-1].strip() != "":
        out_lines.append("")
    lines = prev_sec[sec]
    while lines and lines[-1].strip() == "":
        lines.pop()
    out_lines.extend(lines)

cur_path.write_text("\n".join(out_lines).rstrip() + "\n", encoding="utf-8")
if added:
    print("Novas configurações adicionadas em ~/.config/wayfire.ini:")
    for item in added:
        print(f"  + {item}")
PYEOF
            restored=1
        fi
        if [[ "$restored" -eq 1 ]]; then
            ok "Preferências locais preservadas por merge aditivo (somente chaves/seções novas foram adicionadas)."
        fi
    }

    # --------------------------------------------------------------------------
    # Substituição de placeholders (__HOME__, __UID__, __DISPLAY_NAME__, __INITIAL__)
    # --------------------------------------------------------------------------
    expand_placeholders() {
        local display_name initial uid_val
        display_name="$(getent passwd "$USER" | cut -d: -f5 | cut -d, -f1 || true)"
        if [[ -z "$display_name" ]]; then
            display_name="$USER"
        fi
        initial="$(printf '%s' "$display_name" | cut -c1 | tr '[:lower:]' '[:upper:]')"
        uid_val="$(id -u)"

        local files=(
            "${HOME}/.config/environment.d/wayfire-snowleopard.conf"
            "${HOME}/.config/environment.d/snowleopard-input.conf"
            "${HOME}/.config/wayfire.ini"
            "${HOME}/.config/waybar/config.jsonc"
            "${HOME}/.config/hypr/dock.json"
            "${HOME}/.config/hypr/hyprlock.conf"
            "${HOME}/.config/snowleopard/settings.json"
            "${HOME}/.config/swappy/config"
            "${HOME}/.local/share/wayfire-safe.desktop"
            "${HOME}/.local/share/applications/snowleopard-settings.desktop"
            "${HOME}/.local/share/snowleopard-sddm/theme.conf"
        )

        log "Ajustando caminhos para HOME=${HOME}, UID=${uid_val}, Usuário=${display_name}..."
        if [[ "$DRY_RUN" -eq 1 ]]; then
            echo "  [dry-run] expand __HOME__, __UID__, __DISPLAY_NAME__, __INITIAL__ nos arquivos instalados"
            return 0
        fi

        python3 - "$HOME" "$uid_val" "$display_name" "$initial" "${files[@]}" <<'PYEOF'
import sys
from pathlib import Path

home, uid_val, display_name, initial = sys.argv[1:5]
for fpath in sys.argv[5:]:
    p = Path(fpath)
    if not p.is_file():
        continue
    txt = p.read_text(encoding="utf-8")
    new_txt = (
        txt.replace("__HOME__", home)
           .replace("__UID__", uid_val)
           .replace("__DISPLAY_NAME__", display_name)
           .replace("__INITIAL__", initial)
    )
    if new_txt != txt:
        p.write_text(new_txt, encoding="utf-8")
PYEOF
        ok "Caminhos personalizados aplicados."
    }

    # --------------------------------------------------------------------------
    # Detecta navegador instalado para adicionar à Dock padrão em instalações novas
    # --------------------------------------------------------------------------
    add_detected_browser_to_dock() {
        [[ "$DRY_RUN" -eq 1 ]] && return 0
        # Não modifica dock.json preservada de uma instalação anterior
        if [[ "$IS_UPDATE" -eq 1 && "$RESET_CONFIGS" -eq 0 && -f "${TMP_DIR}/preserved/.config/hypr/dock.json" ]]; then
            return 0
        fi
        local dock_file="${HOME}/.config/hypr/dock.json"
        [[ -f "$dock_file" ]] || return 0

        python3 - "$dock_file" <<'PYEOF'
import json, shutil, sys
from pathlib import Path

dock_p = Path(sys.argv[1])
candidates = [
    ("firefox",              "firefox|Firefox|org.mozilla.firefox",         "firefox",              "Firefox"),
    ("zen-browser",          "zen|zen-browser|app.zen_browser.zen",         "zen-browser",          "Zen Browser"),
    ("helium-browser",       "helium",                                      "helium-browser",       "Helium Browser"),
    ("chromium",             "chromium|Chromium",                           "chromium",             "Chromium"),
    ("google-chrome-stable", "google-chrome|Google-chrome",                 "google-chrome",        "Google Chrome"),
    ("brave",                "brave-browser|Brave-browser",                 "brave-browser",        "Brave"),
    ("vivaldi-stable",       "vivaldi-stable|Vivaldi-stable",               "vivaldi",              "Vivaldi"),
    ("librewolf",            "librewolf|LibreWolf",                         "librewolf",            "LibreWolf"),
]

found = None
for cmd, cls, icon, name in candidates:
    if shutil.which(cmd):
        found = {"class": cls, "exec": cmd, "icon": icon, "name": name}
        break

if found:
    data = json.loads(dock_p.read_text(encoding="utf-8"))
    pinned = data.get("pinned", [])
    if not any(item.get("exec") == found["exec"] for item in pinned):
        # Insere logo após o Launchpad (índice 2)
        insert_idx = 2 if len(pinned) >= 2 else len(pinned)
        pinned.insert(insert_idx, found)
        data["pinned"] = pinned
        dock_p.write_text(json.dumps(data, indent=4, ensure_ascii=False) + "\n", encoding="utf-8")
PYEOF
    }

    # --------------------------------------------------------------------------
    # Configura variáveis de ambiente de login (WAYFIRE_PLUGIN_PATH, PATH, cursor)
    # para que os plugins customizados (decoração arredondada, Genie, etc.) carreguem
    # tanto via SDDM quanto via TTY (Bash, Zsh e Fish).
    # --------------------------------------------------------------------------
    configure_shell_environment() {
        log "Configurando variáveis de ambiente do Wayfire no login (~/.profile, ~/.bash_profile)..."
        if [[ "$DRY_RUN" -eq 1 ]]; then
            echo "  [dry-run] adicionar bloco SNOWLEOPARD_ENV em ~/.profile e ~/.bash_profile (e zsh/fish se presentes)"
            return 0
        fi

        python3 - "$HOME" <<'PYEOF'
import os, re, shutil, subprocess, sys
from pathlib import Path

home = Path(sys.argv[1])
has_fcitx = bool(shutil.which("fcitx5"))
has_pt_br = False
try:
    out = subprocess.check_output(["locale", "-a"], text=True, stderr=subprocess.DEVNULL)
    has_pt_br = any(l.strip().lower().startswith("pt_br.utf") for l in out.splitlines())
except Exception:
    pass

im_lines_posix = (
    'export GTK_IM_MODULE="fcitx"\n'
    'export QT_IM_MODULE="fcitx"\n'
    'export XMODIFIERS="@im=fcitx"\n'
    if has_fcitx else
    'export GTK_IM_MODULE="cedilla"\n'
    'export QT_IM_MODULE="cedilla"\n'
)
lc_ctype_posix = 'export LC_CTYPE="pt_BR.UTF-8"\n' if has_pt_br else ''

posix_block = f"""# SNOWLEOPARD_ENV_START
case ":$PATH:" in
    *":$HOME/.local/bin:"*) ;;
    *) export PATH="$HOME/.local/bin:$PATH" ;;
esac
export WAYFIRE_PLUGIN_PATH="$HOME/.local/lib/wayfire:/usr/lib/wayfire"
export WAYFIRE_PLUGIN_XML_PATH="/usr/share/wayfire/metadata"
export XCURSOR_THEME="macOS"
export XCURSOR_SIZE=24
export XCOMPOSEFILE="$HOME/.XCompose"
export ELECTRON_OZONE_PLATFORM_HINT="auto"
{lc_ctype_posix}{im_lines_posix}# SNOWLEOPARD_ENV_END
"""

def upsert_block(path: Path, block: str) -> None:
    if path.exists():
        txt = path.read_text(encoding="utf-8")
    else:
        txt = ""
    pattern = re.compile(r"# SNOWLEOPARD_ENV_START\n.*?# SNOWLEOPARD_ENV_END\n?", re.DOTALL)
    if pattern.search(txt):
        new_txt = pattern.sub(block, txt)
    else:
        sep = "\n" if txt and not txt.endswith("\n") else ""
        pad = "\n" if txt else ""
        new_txt = txt + sep + pad + block
    path.write_text(new_txt, encoding="utf-8")

# Sempre configura ~/.profile e ~/.bash_profile (lidos por SDDM, GDM e login Bash)
upsert_block(home / ".profile", posix_block)
upsert_block(home / ".bash_profile", posix_block)

# Se usar Zsh, também configura ~/.zprofile
if (home / ".zprofile").exists() or (home / ".zshrc").exists() or shutil.which("zsh"):
    upsert_block(home / ".zprofile", posix_block)

# Se usar Fish, cria conf.d/snowleopard.fish
if (home / ".config" / "fish").exists() or shutil.which("fish"):
    fish_conf = home / ".config" / "fish" / "conf.d" / "snowleopard.fish"
    fish_conf.parent.mkdir(parents=True, exist_ok=True)
    im_lines_fish = (
        'set -gx GTK_IM_MODULE "fcitx"\n'
        'set -gx QT_IM_MODULE "fcitx"\n'
        'set -gx XMODIFIERS "@im=fcitx"\n'
        if has_fcitx else
        'set -gx GTK_IM_MODULE "cedilla"\n'
        'set -gx QT_IM_MODULE "cedilla"\n'
    )
    lc_ctype_fish = 'set -gx LC_CTYPE "pt_BR.UTF-8"\n' if has_pt_br else ''
    fish_conf.write_text(
        "# Gerenciado pelo instalador Snow Leopard Modernized\n"
        "fish_add_path -p \"$HOME/.local/bin\"\n"
        "set -gx WAYFIRE_PLUGIN_PATH \"$HOME/.local/lib/wayfire:/usr/lib/wayfire\"\n"
        "set -gx WAYFIRE_PLUGIN_XML_PATH \"/usr/share/wayfire/metadata\"\n"
        "set -gx XCURSOR_THEME \"macOS\"\n"
        "set -gx XCURSOR_SIZE 24\n"
        "set -gx XCOMPOSEFILE \"$HOME/.XCompose\"\n"
        "set -gx ELECTRON_OZONE_PLATFORM_HINT \"auto\"\n"
        + lc_ctype_fish
        + im_lines_fish,
        encoding="utf-8",
    )
PYEOF
        ok "Variáveis WAYFIRE_PLUGIN_PATH, WAYFIRE_PLUGIN_XML_PATH, PATH e cursor configuradas."
    }

    # --------------------------------------------------------------------------
    # Garante que a pasta de Downloads (e Desktop / Screenshots) exista
    # Respeita xdg-user-dirs (~/.config/user-dirs.dirs) se já configurada
    # --------------------------------------------------------------------------
    ensure_user_dirs() {
        log "Verificando pastas do usuário (Downloads, Desktop, Screenshots)..."
        if [[ "$DRY_RUN" -eq 1 ]]; then
            echo "  [dry-run] garantir existência de XDG_DOWNLOAD_DIR (ou ~/Downloads), Desktop e Screenshots"
            return 0
        fi

        local dl_dir=""
        if command -v xdg-user-dir >/dev/null 2>&1; then
            dl_dir="$(xdg-user-dir DOWNLOAD 2>/dev/null || true)"
        elif [[ -f "${HOME}/.config/user-dirs.dirs" ]]; then
            local raw_dl
            raw_dl="$(grep -E '^XDG_DOWNLOAD_DIR=' "${HOME}/.config/user-dirs.dirs" | head -n1 | cut -d= -f2- | tr -d '"' || true)"
            dl_dir="${raw_dl/\$HOME/$HOME}"
        fi

        if [[ -n "$dl_dir" && "$dl_dir" != "$HOME" ]]; then
            mkdir -p "$dl_dir"
        elif [[ -d "${HOME}/Downloads" ]]; then
            dl_dir="${HOME}/Downloads"
        elif [[ -d "${HOME}/Transferências" ]]; then
            dl_dir="${HOME}/Transferências"
        elif [[ -d "${HOME}/Descargas" ]]; then
            dl_dir="${HOME}/Descargas"
        else
            dl_dir="${HOME}/Downloads"
            mkdir -p "$dl_dir"
        fi

        # Garante também pasta Desktop e Screenshots
        if [[ ! -d "${HOME}/Desktop" && ! -d "${HOME}/Área de Trabalho" ]]; then
            mkdir -p "${HOME}/Desktop"
        fi
        mkdir -p "${HOME}/Imagens/Screenshots"
        ok "Pasta de Downloads pronta: ${dl_dir}"
    }

    # --------------------------------------------------------------------------
    # Registro da versão instalada em ~/.config/snowleopard/installed-version
    # --------------------------------------------------------------------------
    write_installed_version() {
        local commit_sha=""
        if [[ -d "${REPO_DIR}/.git" ]] && command -v git >/dev/null 2>&1; then
            commit_sha="$(git -C "$REPO_DIR" rev-parse --short HEAD 2>/dev/null || true)"
        fi

        local save_version="$RESOLVED_TAG"
        if [[ "$MODE" == "local" ]]; then
            save_version="${commit_sha:+local-${commit_sha}}"
            save_version="${save_version:-local}"
        elif [[ "$MODE" == "configs-only" ]]; then
            save_version="${INSTALLED_VERSION:-configs-only}"
        fi

        log "Registrando versão instalada (${save_version}) em ${VERSION_FILE}..."
        if [[ "$DRY_RUN" -eq 1 ]]; then
            echo "  [dry-run] gravar INSTALLED_VERSION=${save_version} INSTALLED_ASSETS_VERSION=${FINAL_ASSETS_VERSION} em ${VERSION_FILE}"
            return 0
        fi

        mkdir -p "$(dirname "$VERSION_FILE")"
        cat > "$VERSION_FILE" <<EOF
INSTALLED_VERSION=${save_version}
INSTALLED_ASSETS_VERSION=${FINAL_ASSETS_VERSION}
INSTALLED_COMMIT=${commit_sha}
INSTALLED_SOURCE=${MODE}
INSTALLED_REPO=${GITHUB_REPO}
INSTALLED_AT=$(date -u +%Y-%m-%dT%H:%M:%SZ)
EOF
        ok "Versão salva em ${VERSION_FILE}."
    }

    # --------------------------------------------------------------------------
    # Execução principal
    # --------------------------------------------------------------------------
    if [[ "$MODE" == "release" ]]; then
        prepare_from_github_release
        validate_staged_binaries
    elif [[ "$MODE" == "local" ]]; then
        prepare_from_local
        validate_staged_binaries
    fi

    # --------------------------------------------------------------------------
    # Menu interativo pré-instalação: escolha da variante do snowleopard-shell
    # --------------------------------------------------------------------------
    show_pre_install_variant_menu() {
        if [[ "$MODE" == "configs-only" || "$DRY_RUN" -eq 1 || "$NO_MENU" -eq 1 || "$WITH_WIDGETS" -eq 1 ]]; then
            return 0
        fi
        if [[ ! -r /dev/tty || ! -w /dev/tty ]]; then
            return 0
        fi
        if [[ -n "${STAGED_BINARIES_DIR:-}" && ! -f "${STAGED_BINARIES_DIR}/bin/snowleopard-shell-widgets" ]]; then
            return 0
        fi

        local options=(
            "Padrão (Clean / mais leve) — sem suporte a widgets externos"
            "Com Widgets — ativa slot de widgets em ~/.config/snowleopard/widgets/"
        )
        local cursor=0
        local drawn=0

        trap 'printf "\033[?25h" >/dev/tty 2>/dev/null || true; rm -rf "${TMP_DIR:-}"' EXIT

        printf '\n' >/dev/tty
        printf '\033[?25l' >/dev/tty

        draw_variant_menu() {
            if [[ "$drawn" -eq 1 ]]; then
                # 3 cabeçalho + 2 opções + 1 rodapé = 6 linhas
                printf '\033[6A' >/dev/tty
            fi
            drawn=1

            printf '\r\033[2K\033[1;36m┌────────────────────────────────────────────────────────────────────┐\033[0m\n' >/dev/tty
            printf '\r\033[2K\033[1;36m│  Escolha a variante do Snow Leopard Shell                          │\033[0m\n' >/dev/tty
            printf '\r\033[2K\033[1;36m└────────────────────────────────────────────────────────────────────┘\033[0m\n' >/dev/tty

            local i mark prefix color_on color_off
            for i in 0 1; do
                if [[ "$cursor" -eq "$i" ]]; then
                    mark="\033[1;32m(●)\033[0m"
                    prefix="\033[1;34m❯\033[0m"
                    color_on="\033[1m"
                    color_off="\033[0m"
                else
                    mark="( )"
                    prefix=" "
                    color_on=""
                    color_off=""
                fi
                printf '\r\033[2K  %b %b %b%s%b\n' "$prefix" "$mark" "$color_on" "${options[$i]}" "$color_off" >/dev/tty
            done
            printf '\r\033[2K\033[2m  Tab / ↑↓: navegar  •  Enter: confirmar  •  Esc/q: padrão (clean)\033[0m\n' >/dev/tty
        }

        draw_variant_menu

        local key seq
        while true; do
            IFS= read -rsn1 key </dev/tty || break
            case "$key" in
                $'\t'|'j'|'J'|'k'|'K')
                    cursor=$(( 1 - cursor ))
                    ;;
                ''|$'\n'|$'\r')
                    break
                    ;;
                'q'|'Q')
                    cursor=0
                    break
                    ;;
                $'\x1b')
                    seq=""
                    if IFS= read -rsn1 -t 0.05 seq </dev/tty; then
                        if [[ "$seq" == "[" ]]; then
                            IFS= read -rsn1 -t 0.05 seq </dev/tty || seq=""
                            case "$seq" in
                                'A'|'B'|'Z') cursor=$(( 1 - cursor )) ;;
                            esac
                        fi
                    else
                        cursor=0
                        break
                    fi
                    ;;
            esac
            draw_variant_menu
        done

        # Limpa qualquer tecla residual (\r/\n) do buffer do terminal antes de seguir
        while IFS= read -rsn1 -t 0.05 _ </dev/tty; do :; done
        printf '\033[?25h\n' >/dev/tty
        WITH_WIDGETS="$cursor"
    }

    show_pre_install_variant_menu

    backup_existing
    save_user_prefs_for_update

    log "Instalando configurações em ~/.config/..."
    run_cmd mkdir -p "${HOME}/.config"
    run_cmd cp -a "${REPO_DIR}/.config/." "${HOME}/.config/"
    ok "Configurações copiadas para ~/.config/"

    log "Instalando scripts, ícones, .desktop e temas SDDM/Plymouth em ~/.local/ e ~/.icons/..."
    run_cmd mkdir -p "${HOME}/.local/bin" "${HOME}/.local/lib/wayfire" "${HOME}/.local/share" "${HOME}/.icons/default"
    run_cmd cp -af --remove-destination "${REPO_DIR}/local/bin/." "${HOME}/.local/bin/"
    run_cmd cp -a "${REPO_DIR}/local/share/." "${HOME}/.local/share/"
    run_cmd cp -a "${REPO_DIR}/local/icons/default/index.theme" "${HOME}/.icons/default/index.theme"
    # Remove scripts residentes/popovers obsoletos de versões anteriores (agora integrados ao snowleopard-shell em C++)
    run_cmd rm -f \
        "${HOME}/.local/bin/snowleopard-audio-mixer-guard" \
        "${HOME}/.config/hypr/scripts/snowleopard-notifications.py" \
        "${HOME}/.config/hypr/scripts/snowleopard-desktop.py" \
        "${HOME}/.config/waybar/scripts/wifi-popover.py" \
        "${HOME}/.config/waybar/scripts/wifi-status.py" \
        "${HOME}/.config/waybar/scripts/bluetooth-popover.py" \
        "${HOME}/.config/waybar/scripts/bluetooth-status.py" \
        "${HOME}/.config/waybar/scripts/calendar-popover.py" \
        "${HOME}/.config/waybar/scripts/volume-popover.py"
    ok "Scripts e ativos copiados."

    if [[ "$MODE" != "configs-only" ]]; then
        log "Instalando binários compilados e plugins do Wayfire..."
        run_cmd cp -af --remove-destination "${STAGED_BINARIES_DIR}/bin/." "${HOME}/.local/bin/"
        if [[ "$WITH_WIDGETS" -eq 1 && -f "${STAGED_BINARIES_DIR}/bin/snowleopard-shell-widgets" ]]; then
            log "Ativando variante snowleopard-shell-widgets (suporte a widgets externos)..."
            run_cmd cp -af --remove-destination "${STAGED_BINARIES_DIR}/bin/snowleopard-shell-widgets" "${HOME}/.local/bin/snowleopard-shell"
        fi
        run_cmd rm -f "${HOME}/.local/bin/snowleopard-shell-widgets"
        run_cmd cp -af --remove-destination "${STAGED_BINARIES_DIR}/lib/waybar-tooltip-guard.so" "${HOME}/.local/lib/"
        run_cmd cp -af --remove-destination "${STAGED_BINARIES_DIR}/lib/wayfire/." "${HOME}/.local/lib/wayfire/"
        ok "Binários e plugins instalados em ~/.local/bin e ~/.local/lib/wayfire."
    fi

    install_icons_and_cursors

    # Permissões de execução e limpeza de scripts obsoletos
    log "Ajustando permissões de execução..."
    if [[ "$DRY_RUN" -eq 1 ]]; then
        echo "  [dry-run] chmod +x ~/.local/bin/* ~/.config/hypr/scripts/*.py ~/.config/waybar/scripts/*.py"
    else
        rm -f "${HOME}/.config/waybar/scripts/arch-menu.py" "${HOME}/.config/waybar/scripts/app-menu.py"
        chmod +x "${HOME}/.local/bin/"* 2>/dev/null || true
        chmod +x "${HOME}/.config/hypr/scripts/"*.py 2>/dev/null || true
        chmod +x "${HOME}/.config/waybar/scripts/"*.py 2>/dev/null || true
        if command -v xdg-mime >/dev/null 2>&1 && [[ -f /usr/share/applications/nemo.desktop ]]; then
            xdg-mime default nemo.desktop inode/directory 2>/dev/null || true
        fi
        if command -v gsettings >/dev/null 2>&1; then
            gsettings set org.nemo.preferences show-hidden-files false 2>/dev/null || true
            gsettings set org.nemo.preferences show-image-thumbnails 'local-only' 2>/dev/null || true
            gsettings set org.nemo.preferences thumbnail-limit 104857600 2>/dev/null || true
            gsettings set org.nemo.preferences enable-delete true 2>/dev/null || true
            gsettings set org.nemo.preferences show-full-path-titles false 2>/dev/null || true
            gsettings set org.cinnamon.desktop.default-applications.terminal exec 'kitty' 2>/dev/null || true
        fi
        if [[ -f "${HOME}/.config/snowleopard/XCompose" ]]; then
            install -m 644 "${HOME}/.config/snowleopard/XCompose" "${HOME}/.XCompose"
        fi
        # Habilita IME Wayland para ç/Ç em apps Chromium/Electron (Helium, Brave, Chrome, VS Code, Spotify)
        for flags_file in \
            "${HOME}/.config/chromium-flags.conf" \
            "${HOME}/.config/chrome-flags.conf" \
            "${HOME}/.config/brave-flags.conf" \
            "${HOME}/.config/helium-browser-flags.conf" \
            "${HOME}/.config/helium-flags.conf" \
            "${HOME}/.config/electron-flags.conf" \
            "${HOME}/.config/code-flags.conf" \
            "${HOME}/.config/spotify-flags.conf"; do
            if [[ -f "$flags_file" ]]; then
                grep -qxF -- "--enable-wayland-ime" "$flags_file" || echo "--enable-wayland-ime" >> "$flags_file"
                grep -qxF -- "--wayland-text-input-version=3" "$flags_file" || echo "--wayland-text-input-version=3" >> "$flags_file"
            else
                printf '%s\n' "--enable-wayland-ime" "--wayland-text-input-version=3" "--ozone-platform-hint=auto" > "$flags_file"
            fi
        done
        if locale -a 2>/dev/null | grep -qi '^pt_br\.utf'; then
            echo "LC_CTYPE=pt_BR.UTF-8" >> "${HOME}/.config/environment.d/snowleopard-input.conf"
        fi
        if command -v fcitx5 >/dev/null 2>&1; then
            cat >> "${HOME}/.config/environment.d/snowleopard-input.conf" << 'IMEOF'
GTK_IM_MODULE=fcitx
QT_IM_MODULE=fcitx
XMODIFIERS=@im=fcitx
IMEOF
            if [[ ! -f "${HOME}/.config/fcitx5/conf/notifications.conf" ]] || ! grep -q '^\[HiddenNotifications\]' "${HOME}/.config/fcitx5/conf/notifications.conf" 2>/dev/null; then
                mkdir -p "${HOME}/.config/fcitx5/conf"
                if ! pgrep -x fcitx5 >/dev/null 2>&1; then
                    printf '[HiddenNotifications]\n0=wayland-diagnose-other\n' > "${HOME}/.config/fcitx5/conf/notifications.conf"
                fi
            fi
        else
            cat >> "${HOME}/.config/environment.d/snowleopard-input.conf" << 'IMEOF'
GTK_IM_MODULE=cedilla
QT_IM_MODULE=cedilla
IMEOF
        fi
    fi

    expand_placeholders
    restore_user_prefs_after_update
    if [[ "$DRY_RUN" -eq 0 && -x "${HOME}/.local/bin/snowleopard-apply-theme" && -f "${HOME}/.config/snowleopard/settings.json" ]]; then
        "${HOME}/.local/bin/snowleopard-apply-theme" >/dev/null 2>&1 || true
    fi
    add_detected_browser_to_dock
    configure_shell_environment
    ensure_user_dirs
    write_installed_version

    if [[ "$DRY_RUN" -eq 0 ]]; then
        if command -v update-desktop-database >/dev/null 2>&1; then
            update-desktop-database "${HOME}/.local/share/applications" 2>/dev/null || true
        fi
        if command -v gtk-update-icon-cache >/dev/null 2>&1; then
            for d in WhiteSur WhiteSur-dark WhiteSur-light; do
                if [[ -d "${HOME}/.local/share/icons/${d}" ]]; then
                    gtk-update-icon-cache -f -t "${HOME}/.local/share/icons/${d}" 2>/dev/null || true
                fi
            done
        fi
        if command -v gsettings >/dev/null 2>&1; then
            local gs_prefix=()
            if [[ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ]] && command -v dbus-run-session >/dev/null 2>&1; then
                gs_prefix=(dbus-run-session --)
            fi
            "${gs_prefix[@]}" gsettings set org.gnome.desktop.wm.preferences button-layout 'menu:minimize,maximize,close' 2>/dev/null || true
            "${gs_prefix[@]}" gsettings set org.gnome.desktop.interface cursor-theme 'macOS' 2>/dev/null || true
            "${gs_prefix[@]}" gsettings set org.gnome.desktop.interface cursor-size 24 2>/dev/null || true
            "${gs_prefix[@]}" gsettings set org.gnome.desktop.interface icon-theme 'WhiteSur-dark' 2>/dev/null || true
        fi
        # Impede que daemons concorrentes (dunst, mako, swaync) sejam ativados via D-Bus/systemd
        # e roubem org.freedesktop.Notifications do snowleopard-shell durante reinícios da sessão.
        for notif_svc in dunst.service mako.service swaync.service; do
            if [[ -f "/usr/lib/systemd/user/${notif_svc}" || -f "/lib/systemd/user/${notif_svc}" || -f "/etc/systemd/user/${notif_svc}" ]]; then
                if command -v systemctl >/dev/null 2>&1; then
                    systemctl --user stop "$notif_svc" >/dev/null 2>&1 || true
                    systemctl --user mask "$notif_svc" >/dev/null 2>&1 || true
                fi
                if [[ ! -L "${HOME}/.config/systemd/user/${notif_svc}" ]]; then
                    mkdir -p "${HOME}/.config/systemd/user"
                    ln -sf /dev/null "${HOME}/.config/systemd/user/${notif_svc}"
                fi
            fi
        done
        for notif_bin in dunst mako swaync; do
            pkill -x "$notif_bin" >/dev/null 2>&1 || true
        done
    fi

    # --------------------------------------------------------------------------
    # Menu interativo pós-instalação (Tab / ↑↓ navega, Espaço marca, Enter confirma)
    # --------------------------------------------------------------------------
    show_post_install_menu() {
        # Pula o menu se dry-run, --no-menu, já passou flags --with-*, ou sem TTY interativo
        if [[ "$DRY_RUN" -eq 1 || "$NO_MENU" -eq 1 ]]; then
            return 0
        fi
        if [[ "$WITH_SDDM" -eq 1 || "$WITH_BOOT" -eq 1 || "$WITH_SAFE_SESSION" -eq 1 || "$WITH_CEDILLA" -eq 1 || "$WITH_NEMO_EXTRAS" -eq 1 || "$WITH_BLUETOOTH" -eq 1 || "$WITH_NVIDIA_PRIME" -eq 1 || "$WITH_NETWORK_SHARE" -eq 1 ]]; then
            return 0
        fi
        if [[ ! -r /dev/tty || ! -w /dev/tty ]]; then
            return 0
        fi

        local items=(
            "Instalar tema SDDM Snow Leopard (tela de login — requer sudo)"
            "Registrar sessão 'Wayfire Segurança' no login (requer sudo)"
            "Instalar tema de boot Plymouth (logo Arch — requer sudo)"
            "Corrigir cedilha (ç) — para teclados internacionais (fcitx5)"
            "Pastas coloridas no Nemo: folder-color-nemo (AUR)"
            "Instalar e ativar Bluetooth: bluez + bluez-utils (requer sudo)"
            "GPU Híbrida NVIDIA: PRIME Offload + economia RTD3 (requer sudo)"
            "Compartilhamento de pastas na rede: Samba + nemo-share (requer sudo)"
        )
        local selected=(0 0 0 0 0 0 0 0)
        local cursor=0
        local total_rows=9   # 8 opções + 1 botão Finalizar/Aplicar
        local drawn=0

        # Garante restauração do cursor se usuário cancelar com Ctrl+C
        trap 'printf "\033[?25h" >/dev/tty 2>/dev/null || true; rm -rf "${TMP_DIR:-}"' EXIT

        printf '\n' >/dev/tty
        printf '\033[?25l' >/dev/tty

        draw_menu() {
            if [[ "$drawn" -eq 1 ]]; then
                # Volta para o início do bloco do menu (3 cabeçalho + 9 linhas + 1 rodapé = 13 linhas)
                printf '\033[13A' >/dev/tty
            fi
            drawn=1

            local sel_count=$(( selected[0] + selected[1] + selected[2] + selected[3] + selected[4] + selected[5] + selected[6] + selected[7] ))
            printf '\r\033[2K\033[1;36m┌────────────────────────────────────────────────────────────────────┐\033[0m\n' >/dev/tty
            printf '\r\033[2K\033[1;36m│  Extras opcionais pós-instalação                                   │\033[0m\n' >/dev/tty
            printf '\r\033[2K\033[1;36m└────────────────────────────────────────────────────────────────────┘\033[0m\n' >/dev/tty

            local i mark prefix color_on color_off
            for i in 0 1 2 3 4 5 6 7; do
                if [[ "${selected[$i]}" -eq 1 ]]; then
                    mark="\033[1;32m[x]\033[0m"
                else
                    mark="[ ]"
                fi
                if [[ "$cursor" -eq "$i" ]]; then
                    prefix="\033[1;34m❯\033[0m"
                    color_on="\033[1m"
                    color_off="\033[0m"
                else
                    prefix=" "
                    color_on=""
                    color_off=""
                fi
                printf '\r\033[2K  %b %b %b%s%b\n' "$prefix" "$mark" "$color_on" "${items[$i]}" "$color_off" >/dev/tty
            done

            local action_label
            if [[ "$sel_count" -eq 0 ]]; then
                action_label="Finalizar sem instalar extras"
            elif [[ "$sel_count" -eq 1 ]]; then
                action_label="Aplicar 1 extra selecionado e finalizar"
            else
                action_label="Aplicar ${sel_count} extras selecionados e finalizar"
            fi

            if [[ "$cursor" -eq 8 ]]; then
                printf '\r\033[2K  \033[1;34m❯\033[0m \033[1;32m→ %s\033[0m\n' "$action_label" >/dev/tty
            else
                printf '\r\033[2K    \033[2m→ %s\033[0m\n' "$action_label" >/dev/tty
            fi

            printf '\r\033[2K\033[2m  Tab / ↑↓: navegar  •  Espaço: marcar  •  Enter: confirmar  •  Esc/q: pular\033[0m\n' >/dev/tty
        }

        # Limpa teclas residuais (\r/\n) antes de abrir o menu pós-instalação
        while IFS= read -rsn1 -t 0.05 _ </dev/tty; do :; done
        draw_menu

        local key seq
        while true; do
            IFS= read -rsn1 key </dev/tty || break
            case "$key" in
                $'\t'|'j'|'J')
                    cursor=$(( (cursor + 1) % total_rows ))
                    ;;
                'k'|'K')
                    cursor=$(( (cursor - 1 + total_rows) % total_rows ))
                    ;;
                ' ')
                    if [[ "$cursor" -lt 8 ]]; then
                        selected[$cursor]=$(( 1 - selected[$cursor] ))
                    fi
                    ;;
                ''|$'\n'|$'\r')
                    # Enter apenas confirma o que foi marcado explicitamente com Espaço
                    break
                    ;;
                'q'|'Q')
                    selected=(0 0 0 0 0 0 0 0)
                    break
                    ;;
                $'\x1b')
                    # Lê sequência de escape (setas ↑/↓ ou Shift+Tab)
                    seq=""
                    if IFS= read -rsn1 -t 0.05 seq </dev/tty; then
                        if [[ "$seq" == "[" ]]; then
                            IFS= read -rsn1 -t 0.05 seq </dev/tty || seq=""
                            case "$seq" in
                                'A'|'Z') cursor=$(( (cursor - 1 + total_rows) % total_rows )) ;;
                                'B')     cursor=$(( (cursor + 1) % total_rows )) ;;
                            esac
                        fi
                    else
                        # Esc puro -> pular
                        selected=(0 0 0 0 0 0 0 0)
                        break
                    fi
                    ;;
            esac
            draw_menu
        done

        printf '\033[?25h\n' >/dev/tty

        WITH_SDDM="${selected[0]}"
        WITH_SAFE_SESSION="${selected[1]}"
        WITH_BOOT="${selected[2]}"
        WITH_CEDILLA="${selected[3]}"
        WITH_NEMO_EXTRAS="${selected[4]}"
        WITH_BLUETOOTH="${selected[5]}"
        WITH_NVIDIA_PRIME="${selected[6]}"
        WITH_NETWORK_SHARE="${selected[7]}"
    }

    show_post_install_menu

    if [[ "$WITH_SAFE_SESSION" -eq 1 ]]; then
        log "Instalando sessão Wayfire Segurança..."
        if [[ "$DRY_RUN" -eq 0 && ! -t 0 && -r /dev/tty ]]; then
            "${HOME}/.local/bin/snowleopard-install-safe-session" </dev/tty
        else
            run_cmd "${HOME}/.local/bin/snowleopard-install-safe-session"
        fi
    fi

    if [[ "$WITH_SDDM" -eq 1 ]]; then
        log "Instalando tema SDDM Snow Leopard (requer sudo)..."
        if [[ "$DRY_RUN" -eq 0 && ! -t 0 && -r /dev/tty ]]; then
            sudo "${HOME}/.local/bin/snowleopard-install-sddm" </dev/tty
        else
            run_cmd sudo "${HOME}/.local/bin/snowleopard-install-sddm"
        fi
    fi

    if [[ "$WITH_BOOT" -eq 1 ]]; then
        log "Instalando tema de boot Plymouth (requer sudo)..."
        if [[ "$DRY_RUN" -eq 0 && ! -t 0 && -r /dev/tty ]]; then
            sudo "${HOME}/.local/bin/snowleopard-install-boot" </dev/tty
        else
            run_cmd sudo "${HOME}/.local/bin/snowleopard-install-boot"
        fi
    fi

    if [[ "$WITH_CEDILLA" -eq 1 ]]; then
        log "Configurando correção de cedilha (ç) para teclados internacionais (fcitx5)..."
        if [[ "$DRY_RUN" -eq 0 && ! -t 0 && -r /dev/tty ]]; then
            "${HOME}/.local/bin/snowleopard-install-cedilla" </dev/tty
        else
            run_cmd "${HOME}/.local/bin/snowleopard-install-cedilla"
        fi
    fi

    if [[ "$WITH_NEMO_EXTRAS" -eq 1 ]]; then
        log "Instalando pastas coloridas no Nemo (folder-color-nemo via AUR)..."
        local aur_helper=""
        if command -v yay >/dev/null 2>&1; then
            aur_helper="yay"
        elif command -v paru >/dev/null 2>&1; then
            aur_helper="paru"
        fi
        if [[ -n "$aur_helper" ]]; then
            if [[ "$DRY_RUN" -eq 0 && ! -t 0 && -r /dev/tty ]]; then
                "$aur_helper" -S --needed --noconfirm folder-color-nemo </dev/tty
            else
                run_cmd "$aur_helper" -S --needed --noconfirm folder-color-nemo
            fi
            run_cmd nemo -q 2>/dev/null || true
            ok "Pastas coloridas (folder-color-nemo) instaladas! Reinicie o Nemo se já estiver aberto."
        else
            warn "Nenhum helper do AUR encontrado (yay ou paru). Instale manualmente:"
            echo "    yay -S folder-color-nemo"
        fi
    fi

    if [[ "$WITH_BLUETOOTH" -eq 1 ]]; then
        log "Instalando e ativando suporte a Bluetooth (requer sudo)..."
        if [[ "$DRY_RUN" -eq 0 && ! -t 0 && -r /dev/tty ]]; then
            sudo "${HOME}/.local/bin/snowleopard-install-bluetooth" </dev/tty
        else
            run_cmd sudo "${HOME}/.local/bin/snowleopard-install-bluetooth"
        fi
    fi

    if [[ "$WITH_NVIDIA_PRIME" -eq 1 ]]; then
        log "Configurando GPU híbrida NVIDIA PRIME + economia RTD3 (requer sudo)..."
        if [[ "$DRY_RUN" -eq 0 && ! -t 0 && -r /dev/tty ]]; then
            sudo "${HOME}/.local/bin/snowleopard-install-nvidia-prime" </dev/tty
        else
            run_cmd sudo "${HOME}/.local/bin/snowleopard-install-nvidia-prime"
        fi
    fi

    if [[ "$WITH_NETWORK_SHARE" -eq 1 ]]; then
        log "Configurando compartilhamento de pastas na rede (Samba + nemo-share, requer sudo)..."
        if [[ "$DRY_RUN" -eq 0 && ! -t 0 && -r /dev/tty ]]; then
            sudo "${HOME}/.local/bin/snowleopard-install-network-share" </dev/tty
        else
            run_cmd sudo "${HOME}/.local/bin/snowleopard-install-network-share"
        fi
    fi

    echo ""
    if [[ "$IS_UPDATE" -eq 1 ]]; then
        log "Atualização concluída (${INSTALLED_VERSION:-anterior} → ${RESOLVED_TAG})!"
        echo "  • Reinicie a sessão do Wayfire (ou rode snowleopard-apply-theme) para carregar os novos binários/plugins."
    else
        log "Instalação concluída!"
        echo "  • Se for iniciar o Wayfire agora neste mesmo terminal, rode: source ~/.profile && wayfire"
        echo "    (ou faça logout/login pelo SDDM para carregar WAYFIRE_PLUGIN_PATH automaticamente)."
        echo "  • Ajuste os nomes/resoluções dos seus monitores em ~/.config/wayfire.ini ([output:...])."
        echo "  • Para atualizar no futuro, basta rodar o mesmo comando curl novamente!"
        echo "  • Opcionais (requerem sudo):"
        echo "      sudo ~/.local/bin/snowleopard-install-sddm"
        echo "      sudo ~/.local/bin/snowleopard-install-boot"
        echo "      sudo ~/.local/bin/snowleopard-install-bluetooth"
        echo "      sudo ~/.local/bin/snowleopard-install-nvidia-prime"
        echo "      sudo ~/.local/bin/snowleopard-install-network-share"
        echo "      ~/.local/bin/snowleopard-install-safe-session"
    fi
}

main "$@"
