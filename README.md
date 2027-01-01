# Snow Leopard Modernized — Wayfire Desktop Interface

Monorepo da interface desktop **Snow Leopard Modernized** construída sobre o compositor **Wayfire** (Wayland) no Arch Linux, combinando aplicativos nativos em **C++**, **C** e **Rust**, plugins customizados do Wayfire (incluindo efeito *Genie* e barra de título estilo macOS) e popovers/scripts em **Python (GTK4)**.

**Acesso rápido:** [Showcase](#showcase) · [Instalação rápida](#como-instalar-installsh) · [Dependências](#dependências-arch-linux) · [Como Compilar](#como-compilar-build) · [Releases no GitHub](https://github.com/ericksantos2/snow-leopard-rice/releases) · [Arquitetura & Stack](#arquitetura--stack) · [Pós-instalação](#pós-instalação) · [Licença](#licença-e-créditos)

> **Atalhos de instalação:** [Instalar/atualizar via `curl` (1 comando)](#modo-1--instalação-e-atualização-em-1-comando-via-curl-padrão) | [Instalar com build local (`--local`)](#modo-2--usando-binários-compilados-localmente---local) | [Publicar Releases](#preparando-e-publicando-binários-e-assets-no-github-releases) | [Estrutura do repo](#estrutura-do-monorepo)

![Snow Leopard Modernized — Desktop](assets/screenshots/desktop.png)

---

## Showcase

| Leque de Downloads & Notificações | Launchpad (Blur Kawase & Grupos) |
| :---: | :---: |
| ![Leque de Downloads e Notificações](assets/screenshots/downloads-fan.png) | ![Launchpad](assets/screenshots/launchpad.png) |
| **Decoração de Janelas & Menu Global** | **Ajustes do Sistema (Rust) & Central de Notificações** |
| ![Decoração de Janelas e Menu Global](assets/screenshots/window-decor-menubar.png) | ![Ajustes do Sistema e Central de Notificações](assets/screenshots/settings-notifications.png) |

---

## Arquitetura & Stack

| Componente                                         | Linguagem      | Stack / Bibliotecas                                         | Origem                                                           | Artefato                                                   |
| :------------------------------------------------- | :------------- | :---------------------------------------------------------- | :--------------------------------------------------------------- | :--------------------------------------------------------- |
| **Shell Unificado** *(10 módulos em 1 contexto GPU)* | C++17         | GTK4, `gtk4-layer-shell`, Cairo, GdkPixbuf, GIO/GDBus, `nlohmann/json` | `src/snowleopard-shell/` + `src/snowleopard-{dock,launchpad,downloads-fan,mission-control}/` | `bin/snowleopard-shell` + 9 symlinks multi-call            |
| ↳ *Wallpaper Retina* (`ffmpeg` Lanczos + Unsharp)  | C++17          | Integrado ao `snowleopard-shell` (hot-swap ao vivo)         | `src/snowleopard-shell/mod_wallpaper.cpp`                        | `bin/snowleopard-wallpaper` *(symlink)*                    |
| ↳ *Dock, Launchpad, Leque de Downloads, Mission Control* | C++17    | Integrados ao `snowleopard-shell`                           | `src/snowleopard-{dock,launchpad,downloads-fan,mission-control}/` | `bin/snowleopard-{dock,launchpad,downloads-fan,mission-control}` *(symlinks)* |
| ↳ *Menus da Barra (Arch/App), Notificações (D-Bus), Desktop, Scale Spaces, OSD, Audio Guard* | C++17 | Integrados ao `snowleopard-shell` (zero Python residente)   | `src/snowleopard-shell/mod_{barmenu,notifications,desktop,scale_spaces,osd,audio_guard}.cpp` | `bin/snowleopard-{barmenu,notifications,desktop,scale-spaces}` *(symlinks)* |
| **Ajustes do Sistema**                             | Rust           | `gtk4` (`v4_12`), `serde`, `serde_json`                     | `src/snowleopard-settings/`                                      | `bin/snowleopard-settings`                                 |
| **Spotlight** *(sob demanda)*                      | C++23          | GTK4, `gtk4-layer-shell`                                    | `src/snowleopard-spotlight/`                                     | `bin/snowleopard-spotlight`                                |
| **Menu/Workspaces Waybar**                         | C++17          | Wayfire IPC (Unix socket), `nlohmann/json`                  | `src/wf-bar-tools/`                                              | `bin/wf-menubar`, `bin/wf-ws`                              |
| **Guard de Tooltip Waybar**                        | C              | `LD_PRELOAD` (`libdl`)                                      | `src/waybar-tooltip-guard/`                                      | `lib/waybar-tooltip-guard.so`                              |
| **Helper de Clique Wayland**                       | C              | `wayland-client`                                            | `src/wf-click/`                                                  | `bin/wf-click`                                             |
| **Plugins Wayfire customizados**                   | C++17          | Wayfire `0.11.0`, `wf-config`, `wlroots`, Cairo, Pango      | `wayfire-plugins/`                                               | `lib/wayfire/lib{decoration,animate,scale,simple-tile}.so` |
| **Popovers da Waybar / Aplicador de Tema** *(sob demanda)* | Python 3 | PyGObject (GTK4), `gtk4-layer-shell` (`ctypes`), Cairo      | `.config/waybar/scripts/`, `local/bin/snowleopard-apply-theme`   | Scripts sob demanda (0 MB em repouso)                      |
| **Screenshot (Multi-Monitor)**                     | C / Wayland    | `grim` + `slurp` + `swappy` + `wf-ws` + `wl-clipboard`      | `.config/swappy/`, `local/bin/snowleopard-screenshot`            | Nativo (sem Python)                                        |
| **SDDM / Plymouth**                                | QML / Plymouth | QtQuick (SDDM), Plymouth script                             | `local/share/snowleopard-{sddm,plymouth}/`                       | Temas opcionais                                            |

---

## Estrutura do Monorepo

```text
projeto-interface/
├── assets/
│   └── screenshots/         # Capturas de tela do showcase usadas neste README
├── .config/                 # Configurações e scripts Python (instalados em ~/.config/)
│   ├── environment.d/       # WAYFIRE_PLUGIN_PATH e cursor macOS
│   ├── gtk-3.0/             # Tema GTK3 e CSS do Thunar/accent
│   ├── gtk-4.0/             # Tema GTK4 e accent
│   ├── hypr/                # hyprlock.conf e dock.json
│   ├── kitty/               # Tema Frosted Aurora do Kitty
│   ├── qt5ct/ & qt6ct/      # Configuração de fontes/estilo Qt
│   ├── swappy/              # Configuração do editor de captura de tela Swappy (grim + slurp + swappy)
│   ├── snowleopard/         # settings.json, theme_lib.py, locales (pt_BR / en_US) e grupos do Launchpad
│   ├── waybar/              # config.jsonc, CSS (dark/light/accent) e popovers sob demanda (Arch, App, Volume, Calendário)
│   ├── wayfire.ini          # Configuração principal do Wayfire
│   ├── wayfire-safe.ini     # Configuração mínima do modo de segurança
│   └── wofi/                # Estilo do Wofi
├── local/                   # Scripts e ativos (instalados em ~/.local/ e ~/.icons/)
│   ├── bin/                 # Scripts Bash/Python sob demanda (apply-theme, screenshot, lock, instaladores, wrappers)
│   ├── icons/default/       # Herança de cursor macOS
│   └── share/               # .desktop, SVGs próprios, temas SDDM e Plymouth
├── src/                     # Código-fonte dos binários compilados (C++, C e Rust)
├── wayfire-plugins/         # Código-fonte dos 4 plugins customizados do Wayfire (+ patch v0.11.0)
├── scripts/
│   ├── build-all.sh         # Compila tudo em ./dist/
│   └── package-release.sh   # Empacota ./dist/ em ./release/snowleopard-prebuilt-linux-x86_64.tar.gz
├── Makefile                 # Atalhos para build, empacotamento e instalação local
└── install.sh               # Instalador (GitHub Releases ou build local com --local)
```

---

## Dependências (Arch Linux)

### 1. Dependências de runtime (para usar a interface)

> **Arch Linux:** o `./install.sh` (inclusive via `curl | bash`) já verifica e **instala automaticamente** as dependências ausentes via `sudo pacman -S --needed` — incluindo `cliphist`, driver de decodificação de vídeo por hardware (VA-API) conforme a GPU detectada e, em notebooks, `brightnessctl`, `swayidle` e `power-profiles-daemon`.

Caso prefira instalar manualmente antes:

```bash
sudo pacman -S --needed \
  wayfire waybar hyprlock kitty nemo nemo-fileroller ffmpegthumbnailer playerctl wofi \
  gtk4 gtk4-layer-shell cairo gdk-pixbuf2 pango \
  python python-gobject python-cairo \
  wireplumber pipewire ffmpeg wlr-randr grim slurp swappy wl-clipboard cliphist \
  xdg-desktop-portal inter-font ttf-jetbrains-mono-nerd curl git tar xz
```

**Fontes e extras recomendados (repositórios oficiais / AUR):**
- Fontes: `inter-font`, `ttf-jetbrains-mono-nerd`
- Ícones (`WhiteSur`) e cursores (`macOS`): instalados automaticamente pelo `./install.sh` a partir da tag `assets-v1` (opcionalmente também disponíveis no AUR como `whitesur-icon-theme` e `apple_cursor`)
- Notebooks (instalados automaticamente pelo `install.sh` ao detectar bateria): `brightnessctl`, `swayidle` e `power-profiles-daemon`
- Opcionais: `sddm` (para o tema de login), `plymouth` (para o boot splash) e `bluez` / `bluez-utils` (Bluetooth via `snowleopard-install-bluetooth`)

### 2. Dependências adicionais para compilar do código-fonte

```bash
sudo pacman -S --needed \
  base-devel pkgconf nlohmann-json rust cargo \
  wayfire wf-config wlroots0.20 pixman wayland
```

> **Nota sobre ABI do Wayfire:** os plugins em `wayfire-plugins/` são baseados no **Wayfire 0.11.0** (`/usr/include/wayfire`). Caso o seu sistema esteja numa versão diferente do Wayfire, compile os plugins localmente para corresponder exatamente à ABI instalada.

---

## Como Compilar (Build)

### Opção A — Compilar tudo de uma vez (recomendado)

```bash
./scripts/build-all.sh
# ou via Makefile:
make build
```

Todos os artefatos compilados serão gerados em `./dist/`:
- `./dist/bin/snowleopard-shell` + 9 symlinks multi-call (`snowleopard-{barmenu,dock,launchpad,downloads-fan,mission-control,wallpaper,notifications,desktop,scale-spaces}`)
- `./dist/bin/` — demais binários (`snowleopard-settings`, `snowleopard-spotlight`, `wf-menubar`, `wf-ws`, `wf-click`)
- `./dist/lib/waybar-tooltip-guard.so`
- `./dist/lib/wayfire/` — 4 plugins (`libdecoration.so`, `libanimate.so`, `libscale.so`, `libsimple-tile.so`)

Você também pode compilar apenas partes específicas:

```bash
make build-shell            # apenas o daemon unificado snowleopard-shell
make build-cpp              # apenas os binários C++ (shell, spotlight, wf-bar-tools)
make build-c                # apenas waybar-tooltip-guard.so e wf-click
make build-rust             # apenas snowleopard-settings
make build-wayfire-plugins  # apenas os 4 plugins do Wayfire

# ou escolhendo alvos individuais:
./scripts/build-all.sh --only shell,spotlight,settings
```

---

### Opção B — Comandos manuais por componente

#### 1. Shell Unificado (`snowleopard-shell`) e Spotlight em C++

Defina primeiro as flags compartilhadas:

```bash
mkdir -p dist/bin dist/lib/wayfire
GTK4_FLAGS="$(pkg-config --cflags --libs gtk4 gtk4-layer-shell-0 cairo gdk-pixbuf-2.0 gio-2.0)"
```

Compile o `snowleopard-shell` (via script recomendado, que compila todos os módulos em paralelo e cria os 9 symlinks) e o Spotlight:

```bash
# Shell Unificado (C++17 — Wallpaper, Dock, Launchpad, Downloads Fan, Mission Control, Desktop, Scale Spaces, Notificações, Audio Guard)
./scripts/build-all.sh --only shell

# Spotlight (C++23 — processo sob demanda)
g++ -std=c++23 -O2 src/snowleopard-spotlight/main.cpp -o dist/bin/snowleopard-spotlight $GTK4_FLAGS -lm -pthread
```

#### 2. Ferramentas IPC da Waybar em C++

```bash
g++ -std=c++17 -O2 src/wf-bar-tools/wf-menubar.cpp -o dist/bin/wf-menubar -pthread
g++ -std=c++17 -O2 src/wf-bar-tools/wf-ws.cpp      -o dist/bin/wf-ws -pthread
```

#### 3. Utilitários em C puro

```bash
# Guard LD_PRELOAD de tooltips da Waybar
gcc -O2 -shared -fPIC src/waybar-tooltip-guard/guard.c -o dist/lib/waybar-tooltip-guard.so -ldl

# Emulador/helper de clique Wayland
gcc -O2 src/wf-click/wf-click.c -o dist/bin/wf-click $(pkg-config --cflags --libs wayland-client)
```

#### 4. Ajustes do Sistema em Rust (`snowleopard-settings`)

```bash
cargo build --release --manifest-path src/snowleopard-settings/Cargo.toml
install -m 755 src/snowleopard-settings/target/release/snowleopard-settings dist/bin/snowleopard-settings
```

#### 5. Plugins customizados do Wayfire (C++17)

```bash
WF_FLAGS="$(pkg-config --cflags --libs wayfire wf-config)"
WF_COMMON="-std=c++17 -O2 -fPIC -shared -DWLR_USE_UNSTABLE -DWAYFIRE_PLUGIN -Iwayfire-plugins/stub-inc"

# Decoração de janelas (traffic lights Snow Leopard)
g++ $WF_COMMON -Iwayfire-plugins/decor \
  wayfire-plugins/decor/decoration.cpp \
  wayfire-plugins/decor/deco-subsurface.cpp \
  wayfire-plugins/decor/deco-button.cpp \
  wayfire-plugins/decor/deco-layout.cpp \
  wayfire-plugins/decor/deco-theme.cpp \
  -o dist/lib/wayfire/libdecoration.so $WF_FLAGS

# Animações (inclui efeito Genie ao minimizar)
g++ $WF_COMMON -Iwayfire-plugins/animate \
  wayfire-plugins/animate/animate.cpp \
  wayfire-plugins/animate/fire/fire.cpp \
  wayfire-plugins/animate/fire/particle.cpp \
  -o dist/lib/wayfire/libanimate.so $WF_FLAGS

# Scale (Exposé / visão geral nativa)
g++ $WF_COMMON -Iwayfire-plugins/scale \
  wayfire-plugins/scale/scale.cpp \
  wayfire-plugins/scale/scale-title-overlay.cpp \
  wayfire-plugins/common/move-drag-interface.cpp \
  -o dist/lib/wayfire/libscale.so $WF_FLAGS

# Simple-Tile (tiling opcional)
g++ $WF_COMMON -Iwayfire-plugins/tile \
  wayfire-plugins/tile/tile-plugin.cpp \
  wayfire-plugins/tile/tree.cpp \
  wayfire-plugins/tile/tree-controller.cpp \
  wayfire-plugins/common/move-drag-interface.cpp \
  -o dist/lib/wayfire/libsimple-tile.so $WF_FLAGS
```

> O arquivo `wayfire-plugins/wayfire-v0.11.0.patch` também está incluído como referência completa de todas as alterações feitas sobre o Wayfire `v0.11.0`.

---

## Preparando e Publicando Binários e Assets no GitHub Releases

Para não precisar reenviar os ~144 MB (descompactados) de ícones e cursores em toda atualização da interface, o fluxo separa **duas tags de Release**:

### 1. Release dedicado de ícones e cursores — tag `assets-v1` (sobe uma única vez)

```bash
./scripts/package-release.sh --assets-only
# ou:
make package-assets
```

Isso gera em `./release/`:
- `snowleopard-icons-cursors.tar.xz` (`WhiteSur`, `WhiteSur-dark`, `WhiteSur-light`, `macOS`, `macOS-White`)
- `SHA256SUMS-assets.txt`

No GitHub, crie um Release com a tag **`assets-v1`**, faça upload desses dois arquivos e **desmarque a opção "Set as the latest release"** (para que `latest` sempre aponte para o release mais recente dos binários).

### 2. Release de binários — tags `v1.0.0`, `v1.1.0`, ... (a cada atualização)

**Jeito rápido (1 comando via GitHub CLI `gh`):**
```bash
./scripts/publish-release.sh v1.1.1 --build
# ou via Makefile:
make release TAG=v1.1.1 BUILD=1
```
Esse comando compila, empacota, gera os patch notes automaticamente a partir dos commits, faz `git push` e publica o Release já marcado como **Latest** com os artefatos anexados (use `--dry-run` para simular antes).

**Ou manualmente:**
```bash
./scripts/package-release.sh --build
# ou:
make build && make package
```

Isso gera em `./release/`:
- `snowleopard-prebuilt-linux-x86_64.tar.gz` (~1,9 MB)
- `SHA256SUMS.txt`

No GitHub, crie o Release (ex.: `v1.1.1`, marcado como **Latest**) e suba esses dois arquivos.

### 3. Aponte o `install.sh` para o seu repositório

O [install.sh](install.sh) já vem configurado com `GITHUB_REPO="ericksantos2/snow-leopard-rice"` (pode ser sobrescrito via `--repo`).

---

## Como Instalar (`install.sh`)

O script `install.sh` faz backup automático das suas configurações atuais (em `~/.backup-snowleopard-YYYYMMDD-HHMMSS/`), copia `.config/` e `local/`, ajusta os caminhos para o seu `$HOME`/`$UID`, instala os binários pré-compilados de `latest`, baixa os ícones (`WhiteSur`) e cursores (`macOS`) da tag `assets-v1` e **salva a versão instalada em `~/.config/snowleopard/installed-version`**.

### Modo 1 — Instalação e atualização em 1 comando via `curl` (padrão)

> Requer `git`, `curl`, `tar`, `xz` e `python` instalados (`sudo pacman -S git curl tar xz python`).

```bash
curl -fsSL https://raw.githubusercontent.com/ericksantos2/snow-leopard-rice/main/install.sh | bash
```

**Atualizações automáticas:** basta rodar **o mesmo comando acima** novamente no futuro:
- Se houver uma release mais nova no GitHub (`v1.1.0 > v1.0.0`), o script **atualiza automaticamente** (preservando `settings.json`, `dock.json` e `launchpad-groups.json`, e pulando o re-download dos ícones se `assets-v1` já estiver instalado).
- Se você já estiver na versão mais recente, ele avisa e encerra sem baixar nada de novo.

Também é possível passar opções via `bash -s --`:

```bash
# Apenas verificar se há atualização disponível:
curl -fsSL https://raw.githubusercontent.com/ericksantos2/snow-leopard-rice/main/install.sh | bash -s -- --check-update

# Forçar reinstalação mesmo estando na mesma versão:
curl -fsSL https://raw.githubusercontent.com/ericksantos2/snow-leopard-rice/main/install.sh | bash -s -- --force

# Simular sem alterar arquivos:
curl -fsSL https://raw.githubusercontent.com/ericksantos2/snow-leopard-rice/main/install.sh | bash -s -- --dry-run

# Instalar uma versão específica ou manter o clone salvo numa pasta:
curl -fsSL https://raw.githubusercontent.com/ericksantos2/snow-leopard-rice/main/install.sh | bash -s -- --release v1.0.0 --clone-dir ~/snow-leopard-rice
```

Ou, se preferir clonar manualmente antes:

```bash
git clone https://github.com/ericksantos2/snow-leopard-rice.git
cd snow-leopard-rice
./install.sh
```

### Modo 2 — Usando binários compilados localmente (`--local`)

Se preferir compilar localmente em vez de baixar os binários do GitHub:

```bash
# 1. Compila tudo em ./dist/
./scripts/build-all.sh

# 2. Instala apontando para o build local (padrão: ./dist)
./install.sh --local ./dist

# Também aceita apontar para qualquer diretório customizado, tarball local e/ou assets locais:
./install.sh --local /caminho/para/meu-build
./install.sh --local ./release/snowleopard-prebuilt-linux-x86_64.tar.gz
./install.sh --local ./dist --local-assets ./release/snowleopard-icons-cursors.tar.xz
```

### Outras opções úteis do `install.sh`

```bash
./install.sh --check-update             # Verifica versão instalada vs. último release
./install.sh --force                    # Força reinstalação mesmo já estando atualizado
./install.sh --reset-configs            # Na atualização, sobrescreve também settings/dock/launchpad
./install.sh --skip-deps                # Ignora a verificação de dependências (não recomendado)
./install.sh --no-menu                  # Pula o menu interativo de extras pós-instalação
./install.sh --dry-run --local ./dist   # Simula a instalação sem modificar arquivos
./install.sh --skip-assets              # Pula o download/instalação dos ícones e cursores
./install.sh --configs-only             # Instala apenas configs/scripts/temas (sem mexer nos binários)
./install.sh --skip-backup              # Pula o backup automático
./install.sh --local ./dist --with-sddm --with-boot --with-bluetooth --with-safe-session
```

> Ao finalizar a instalação num terminal interativo (inclusive via `curl | bash`), o `install.sh` exibe um menu onde você pode navegar com **Tab** / **↑↓**, marcar/desmarcar com **Espaço** e confirmar com **Enter** para instalar o tema **SDDM**, registrar a sessão **Wayfire Segurança**, instalar o **Plymouth**, ativar o **Bluetooth** ou apenas finalizar.

---

## Pós-instalação

1. Garanta que `~/.local/bin` esteja no seu `PATH`.
2. Ajuste os monitores e taxas de atualização na seção `[output:...]` de `~/.config/wayfire.ini` (ou pela aba **Telas** nos Ajustes).
3. Opcionalmente, instale os extras de sistema (requerem `sudo`):
   ```bash
   ~/.local/bin/snowleopard-install-safe-session   # Registra sessão "Wayfire Segurança"
   sudo ~/.local/bin/snowleopard-install-sddm      # Instala o tema SDDM Snow Leopard
   sudo ~/.local/bin/snowleopard-install-boot      # Instala o tema Plymouth de boot silencioso
   sudo ~/.local/bin/snowleopard-install-bluetooth     # Instala bluez/bluez-utils e ativa bluetooth.service
   sudo ~/.local/bin/snowleopard-install-nvidia-prime  # Configura GPU híbrida NVIDIA (PRIME Offload + RTD3)
   ```

---

## Licença e Créditos

* **Este repositório:** [MIT License](LICENSE)
* **Plugins em `wayfire-plugins/`:** derivados do **Wayfire v0.11.0** — [MIT License](wayfire-plugins/LICENSE) (`Copyright (c) 2018 Iliya Bozhinov`).
* **Ícones e cursores (`assets-v1`):** pacote `snowleopard-icons-cursors.tar.xz` distribuído separadamente nos Releases — **GPL-3.0** (`WhiteSur-icon-theme` / `apple_cursor`).
