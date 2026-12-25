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
* **Paleta de cores oficial ([COLORS.md](COLORS.md)):** no **Modo Escuro**, todas as cores neutras (fundos, vidro, cards, popovers, barras, inputs e textos) **devem ser estritamente neutras (`R == G == B`, grafite/preto puro — ex.: `#181818`, `#242424`, `#2a2a2a`, `rgba(36, 36, 36, 0.84)`, `#f0f0f0`, `#9a9a9a`)**. **NUNCA** use preto/cinza azulado (slate/navy) no modo escuro. Não altere as cores do Modo Claro sem pedido explícito.
* **Não instalar automaticamente na sessão do usuário:** após editar ou compilar em `dist/`, **não** copie binários/configs para `~/.local/bin/` ou `~/.config/` nem reinicie processos da sessão ativa (`snowleopard-shell`, `waybar`, `wayfire`, etc.) sem pedido explícito. Deixe apenas compilado em `dist/` e commitado localmente para o usuário instalar manualmente quando quiser.
* **Releases:** binários pré-compilados vão no release de código (`snowleopard-prebuilt-linux-<arch>.tar.gz` + `SHA256SUMS.txt`), e ícones/cursores (`WhiteSur` + `macOS`) vão na tag dedicada `assets-v1` (`snowleopard-icons-cursors.tar.xz` + `SHA256SUMS-assets.txt`).
* **Licenças:** o código em `wayfire-plugins/` deriva do Wayfire v0.11.0 (MIT — mantenha `wayfire-plugins/LICENSE`). Os ícones/cursores em `assets-v1` são GPL-3.0.
