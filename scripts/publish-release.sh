#!/usr/bin/env bash
# ==============================================================================
# Snow Leopard Modernized — Publicação automática de Release no GitHub (via gh)
#
# Em um único comando:
#   1. (Opcional --build) Compila todos os binários/plugins em ./dist/
#   2. Empacota ./release/snowleopard-prebuilt-linux-<arch>.tar.gz + SHA256SUMS.txt
#   3. Faz git push origin main
#   4. Gera patch notes automaticamente a partir dos commits desde a última tag v*
#   5. Cria e publica o Release no GitHub como Latest com os artefatos anexados
#
# Exemplos:
#   ./scripts/publish-release.sh v1.1.1
#   ./scripts/publish-release.sh v1.1.1 --build
#   ./scripts/publish-release.sh v1.1.1 --title "v1.1.1 — Telas, Sobre e Swappy"
#   ./scripts/publish-release.sh v1.1.1 --dry-run
# ==============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
ARCH="$(uname -m)"
BIN_ASSET_NAME="snowleopard-prebuilt-linux-${ARCH}.tar.gz"
RELEASE_DIR="${REPO_ROOT}/release"
GITHUB_REPO="${SNOWLEOPARD_GITHUB_REPO:-ericksantos2/snow-leopard-rice}"

TAG=""
TITLE=""
NOTES_FILE=""
DO_BUILD=0
DRAFT=0
ALLOW_DIRTY=0
DRY_RUN=0

log()  { printf '\033[1;34m==>\033[0m %s\n' "$*"; }
ok()   { printf '\033[1;32m  ✓\033[0m %s\n' "$*"; }
warn() { printf '\033[1;33m  !\033[0m %s\n' "$*" >&2; }
err()  { printf '\033[1;31mERRO:\033[0m %s\n' "$*" >&2; }

usage() {
    cat <<EOF
Uso: $0 <TAG> [opções]

Publica um novo Release de binários no GitHub (${GITHUB_REPO}) via GitHub CLI (gh).

Argumentos:
  TAG                     Tag semver do release (ex.: v1.1.1, v1.2.0)

Opções:
  --build                 Compila tudo (./scripts/build-all.sh) antes de empacotar
  --title "TÍTULO"        Título do Release (padrão: "<TAG> — Snow Leopard Modernized")
  --notes-file ARQUIVO    Usa um arquivo Markdown próprio como descrição do Release
  --draft                 Cria o Release como rascunho (Draft) no GitHub
  --allow-dirty           Permite publicar mesmo com alterações não commitadas
  --dry-run               Mostra os comandos e os patch notes sem dar push nem publicar
  -h, --help              Mostra esta ajuda

Exemplos:
  $0 v1.1.1
  $0 v1.1.1 --build
  $0 v1.1.1 --dry-run
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --build)
            DO_BUILD=1
            shift
            ;;
        --title)
            TITLE="$2"
            shift 2
            ;;
        --notes-file)
            NOTES_FILE="$2"
            shift 2
            ;;
        --draft)
            DRAFT=1
            shift
            ;;
        --allow-dirty)
            ALLOW_DIRTY=1
            shift
            ;;
        --dry-run)
            DRY_RUN=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        -*)
            err "Opção desconhecida: $1"
            usage >&2
            exit 1
            ;;
        *)
            if [[ -z "$TAG" ]]; then
                TAG="$1"
                shift
            else
                err "Argumento extra inesperado: $1"
                usage >&2
                exit 1
            fi
            ;;
    esac
done

if [[ -z "$TAG" ]]; then
    err "Informe a tag do release (ex.: v1.1.1)."
    usage >&2
    exit 1
fi

if [[ ! "$TAG" =~ ^v[0-9]+\.[0-9]+\.[0-9]+([-.][0-9A-Za-z.]+)?$ ]]; then
    err "Tag inválida: '${TAG}'. Use formato semver começando com 'v' (ex.: v1.1.1)."
    exit 1
fi

if [[ -z "$TITLE" ]]; then
    TITLE="${TAG} — Snow Leopard Modernized"
fi

if ! command -v gh >/dev/null 2>&1; then
    err "GitHub CLI ('gh') não encontrado. Instale com: sudo pacman -S github-cli"
    exit 1
fi

if ! gh auth status >/dev/null 2>&1; then
    err "Você não está autenticado no GitHub CLI. Rode: gh auth login"
    exit 1
fi

cd "$REPO_ROOT"

if [[ "$ALLOW_DIRTY" -eq 0 ]] && [[ -n "$(git status --porcelain)" ]]; then
    err "Existem alterações não commitadas no repositório:"
    git status -s >&2
    echo "Faça commit antes de publicar ou passe --allow-dirty." >&2
    exit 1
fi

if gh release view "$TAG" --repo "$GITHUB_REPO" >/dev/null 2>&1; then
    err "O Release '${TAG}' já existe em ${GITHUB_REPO}."
    echo "Use uma tag nova (ex.: próxima versão) ou remova o release antigo antes." >&2
    exit 1
fi

# 1. Empacota (e opcionalmente compila)
if [[ "$DRY_RUN" -eq 1 ]]; then
    if [[ "$DO_BUILD" -eq 1 ]]; then
        log "[dry-run] ./scripts/package-release.sh --build"
    else
        log "[dry-run] ./scripts/package-release.sh"
    fi
else
    if [[ "$DO_BUILD" -eq 1 ]]; then
        log "Compilando e empacotando binários..."
        "$SCRIPT_DIR/package-release.sh" --build
    else
        log "Empacotando binários de ./dist/..."
        "$SCRIPT_DIR/package-release.sh"
    fi
fi

TARBALL="${RELEASE_DIR}/${BIN_ASSET_NAME}"
SUMS_FILE="${RELEASE_DIR}/SHA256SUMS.txt"

if [[ "$DRY_RUN" -eq 0 ]]; then
    if [[ ! -f "$TARBALL" || ! -f "$SUMS_FILE" ]]; then
        err "Artefatos não encontrados em ${RELEASE_DIR}/."
        exit 1
    fi
fi

# 2. Gera patch notes automaticamente (se --notes-file não foi informado)
TMP_NOTES=""
trap 'rm -f "${TMP_NOTES:-}"' EXIT

if [[ -n "$NOTES_FILE" ]]; then
    if [[ ! -f "$NOTES_FILE" ]]; then
        err "Arquivo de notas não encontrado: ${NOTES_FILE}"
        exit 1
    fi
    FINAL_NOTES="$NOTES_FILE"
else
    TMP_NOTES="$(mktemp)"
    git fetch --tags --quiet 2>/dev/null || true
    PREV_TAG="$(git tag -l 'v*' --sort=-v:refname | head -n1 || true)"
    if [[ -n "$PREV_TAG" ]]; then
        CHANGES="$(git log "${PREV_TAG}..HEAD" --no-merges --pretty=format:'- %s (`%h`)' || true)"
    else
        CHANGES="$(git log -n 20 --no-merges --pretty=format:'- %s (`%h`)' || true)"
    fi
    if [[ -z "$CHANGES" ]]; then
        CHANGES="- Atualização de binários e configurações da interface."
    fi

    cat > "$TMP_NOTES" <<EOF
## Novidades da ${TAG}

${CHANGES}

### Como instalar ou atualizar
Se você já tem a interface instalada, basta rodar o mesmo comando para atualizar automaticamente:
\`\`\`bash
curl -fsSL https://raw.githubusercontent.com/${GITHUB_REPO}/main/install.sh | bash
\`\`\`
EOF
    FINAL_NOTES="$TMP_NOTES"
fi

# 3. Push da branch atual + criação do Release
CURRENT_BRANCH="$(git rev-parse --abbrev-ref HEAD)"

if [[ "$DRY_RUN" -eq 1 ]]; then
    log "[dry-run] git push origin ${CURRENT_BRANCH}"
    log "[dry-run] gh release create '${TAG}' '${TARBALL}' '${SUMS_FILE}' --repo '${GITHUB_REPO}' --target '${CURRENT_BRANCH}' --title '${TITLE}' --latest"
    echo ""
    echo "----- Prévia dos Patch Notes -----"
    cat "$FINAL_NOTES"
    echo "----------------------------------"
    exit 0
fi

log "Enviando commits da branch '${CURRENT_BRANCH}' para origin..."
git push origin "$CURRENT_BRANCH"
ok "Push concluído."

GH_FLAGS=(
    --repo "$GITHUB_REPO"
    --target "$CURRENT_BRANCH"
    --title "$TITLE"
    --notes-file "$FINAL_NOTES"
)
if [[ "$DRAFT" -eq 1 ]]; then
    GH_FLAGS+=(--draft)
else
    GH_FLAGS+=(--latest)
fi

log "Publicando Release ${TAG} no GitHub (${GITHUB_REPO})..."
gh release create "$TAG" "$TARBALL" "$SUMS_FILE" "${GH_FLAGS[@]}"
ok "Release ${TAG} publicado com sucesso!"
echo "  https://github.com/${GITHUB_REPO}/releases/tag/${TAG}"
