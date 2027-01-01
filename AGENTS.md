# Instruções para Agentes de IA (`AGENTS.md`)

Este arquivo define as convenções deste monorepo (**Snow Leopard Modernized — Wayfire**).

## Commits e Idioma

* **Todas as mensagens de commit devem ser escritas em português (pt-BR)**, seguindo o padrão Conventional Commits:
  * `feat: ...` — nova funcionalidade
  * `fix: ...` — correção de bug
  * `docs: ...` — alterações de documentação (`README.md`, etc.)
  * `chore: ...` — organização, scripts, build, manutenção
  * `refactor: ...` — refatoração sem mudança de comportamento
* Exemplo: `docs: adiciona links rápidos no README e define repositório no install.sh`
* Respostas, comentários novos e documentação também devem ser preferencialmente em **português (pt-BR)**.
* **Git push:** agentes podem fazer **commits locais**, mas **NUNCA devem executar `git push` sozinhos**. O `git push` só deve ser feito quando o usuário pedir explicitamente na mensagem (ou deixado para o próprio usuário fazer manualmente).

## Regras do Monorepo

* **Não commitar artefatos gerados:** `dist/`, `release/` e `src/snowleopard-settings/target/` ficam fora do Git (já listados no `.gitignore`).
* **Portabilidade:** nunca use caminhos fixos de usuário (ex.: `/home/usuario`) ou UIDs fixos.
  * Em scripts Python/Bash e código C++/Rust: use `$HOME`, `Path.home()`, `os.path.expanduser("~")` ou `SUDO_USER`.
  * Em arquivos de configuração estáticos (`.config/` e `local/share/`): use os placeholders `__HOME__`, `__UID__`, `__DISPLAY_NAME__` e `__INITIAL__`, que são substituídos pelo `install.sh`.
* **Build e validação:** após alterar código C++, C, Rust ou `wayfire-plugins/`, valide com `./scripts/build-all.sh` (ou `--only <alvo>`). Após alterar scripts Bash, valide com `bash -n`.
* **Não instalar automaticamente na sessão do usuário:** após editar ou compilar em `dist/`, **não** copie binários/configs para `~/.local/bin/` ou `~/.config/` nem reinicie processos da sessão ativa (`snowleopard-shell`, `waybar`, `wayfire`, etc.) sem pedido explícito. Deixe apenas compilado em `dist/` e commitado localmente para o usuário instalar manualmente quando quiser.
* **Releases:** binários pré-compilados vão no release de código (`snowleopard-prebuilt-linux-<arch>.tar.gz` + `SHA256SUMS.txt`), e ícones/cursores (`WhiteSur` + `macOS`) vão na tag dedicada `assets-v1` (`snowleopard-icons-cursors.tar.xz` + `SHA256SUMS-assets.txt`).
* **Licenças:** o código em `wayfire-plugins/` deriva do Wayfire v0.11.0 (MIT — mantenha `wayfire-plugins/LICENSE`). Os ícones/cursores em `assets-v1` são GPL-3.0.

## Paleta Oficial de Cores

### Modo Escuro — Grafite Neutro Puro (Regra Obrigatória)

* **PROIBIDO usar preto/cinza azulado (slate/navy) no Modo Escuro!**
* Toda cor neutra do modo escuro (fundos, vidro, cards, popovers, barras, inputs, separadores e textos) **DEVE ter `R == G == B` (saturação 0%)**, alinhada à Dock, ao `snowleopard-settings` e às barras de título do Wayfire (`0.20 0.20 0.20`).
* **Exemplos proibidos:** `#1c202a`, `#222630`, `#242834`, `#282c36`, `rgba(36, 40, 50, ...)`, `rgba(44, 48, 58, ...)`, `#9ea8ba`, `#f0f4fa`.
* A única cor cromática permitida no modo escuro é o `accent_color` (padrão `#2080eb`) em seleções, foco e botões primários (além de cores semânticas explícitas de erro/sucesso).

| Uso | Hex / RGB | RGBA (Vidro / Blur) |
| --- | --- | --- |
| Fundo profundo / Backdrop / Scrim | `#121212` | `rgba(12, 12, 12, 0.72)` / `rgba(16, 16, 16, 0.86)` |
| Barra superior / Fundo principal | `#1c1c1c` | `rgba(28, 28, 28, 0.84)` → `rgba(20, 20, 20, 0.82)` |
| Popover da barra (padrão único) | `#2c2c2c` → `#202020` (`blur_mode == "off"`) | `rgba(44, 44, 44, 0.72)` → `rgba(30, 30, 30, 0.68)` (borda `rgba(255, 255, 255, 0.14)`) |
| Painel lateral / Janela elevada | `#242424` → `#181818` | `rgba(36, 36, 36, 0.86)` → `rgba(22, 22, 22, 0.84)` |
| Card / Container elevado | `#2a2a2a` | `rgba(42, 42, 42, 0.78)` |
| Header de Card / Botão secundário | `#343434` → `#2a2a2a` | `rgba(54, 54, 54, 0.72)` → `rgba(42, 42, 42, 0.72)` |
| Hover de item / botão secundário | `#3e3e3e` | `rgba(64, 64, 64, 0.88)` |
| Campo de texto (Input / Entry) | `#181818` | `rgba(20, 20, 20, 0.84)` |
| Barra de título (Wayfire) | Ativa `0.20 0.20 0.20 1.0` / Inativa `0.16 0.16 0.16 1.0` | — |
| Textos (principal / secundário / muted) | `#f0f0f0` / `#cccccc` / `#9a9a9a` | — |
| Bordas / Separadores | — | `rgba(255, 255, 255, 0.12)` a `rgba(255, 255, 255, 0.22)` |

### Modo Claro

* O **Modo Claro** está finalizado (estilo Snow Leopard Aqua prateado/gelado) e **não deve ser alterado** sem pedido explícito.

## Arquitetura da Interface e Consistência (Regra Obrigatória)

* **Tudo que é interface residente/interativa pertence ao `snowleopard-shell` (C++17 / GTK4):**
  * Novos popovers, menus, OSDs ou overlays da barra **DEVEM** ser implementados como módulos `mod_*.cpp` em `src/snowleopard-shell/` (despachados por symlink multi-call em `main.cpp` e registrados em `scripts/build-all.sh`, `install.sh` e `scripts/package-release.sh`).
  * **PROIBIDO** criar novos popovers ou scripts de status em Python/GTK isolados em `.config/waybar/scripts/`.
* **Fonte única de estilo para popovers (`src/snowleopard-shell/popover_style.hpp`):**
  * Todo popover **DEVE** usar `sl::popoverCardBg(dark, blurOff)`, `sl::popoverCardBorder(dark, blurOff)`, `sl::popoverCardShadow(dark)` e `sl::isBlurOff(cfg)`.
  * **Nunca** hardcode fundos/opacidades diferentes por popover, nem leia a chave inexistente `disable_blur` — a chave oficial em `settings.json` é sempre `blur_mode` (`"static" | "dynamic" | "off"`).
  * Como todos os módulos compartilham o mesmo `GtkApplication` / `GdkDisplay`, **sempre escope seletores CSS** pela classe da janela do módulo (ex.: `window.sl-wifi-win switch`, `.sl-wifi-card`) para evitar vazamento de estilo entre módulos.
  * Todo popover deve usar `sl::initPopoverOverlayWindow(...)` (namespace `"snowleopard-popover"` para blur do Wayfire) e registrar seu socket em `sl::closeOtherPopovers(...)`.
* **O que permanece fora do `snowleopard-shell` (e por quê):**
  * `src/snowleopard-settings` (Rust / GTK4): app de ajustes aberto sob demanda.
  * `waybar` + `src/wf-bar-tools/` (`wf-menubar`, `wf-ws`) + `src/waybar-tooltip-guard/`: barra superior e seus utilitários de IPC/`LD_PRELOAD`.
  * `wayfire-plugins/`: módulos compartilhados do compositor Wayfire (`libdecoration`, `libanimate`, `libscale`, `libsimple-tile`).
  * `snowleopard-widgets` (repo separado): widgets opcionais da Central de Notificações (`-DSNOWLEOPARD_WITH_WIDGETS`).
  * `local/bin/snowleopard-apply-theme`, `.config/snowleopard/theme_lib.py` e `local/bin/snowleopard-autostart`: scripts CLI pontuais (não-residentes) em Python que podem ser migrados no futuro.
