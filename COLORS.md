# Paleta Oficial de Cores — Snow Leopard Modernized (`COLORS.md`)

Este documento define o padrão obrigatório de cores da interface para todos os módulos (`snowleopard-shell`, `snowleopard-settings`, `snowleopard-spotlight`, `snowleopard-launchpad`, `waybar`, `SDDM`, `hyprlock`, plugins do `Wayfire` e popovers).

---

## Regra de Ouro — Modo Escuro (Grafite Neutro Puro)

> **PROIBIDO usar preto/cinza azulado (slate/navy) no Modo Escuro!**
>
> Toda cor neutra do modo escuro (fundos, superfícies de vidro, cards, popovers, barras, inputs, separadores e textos) **DEVE ter `R == G == B` (saturação 0%)**, alinhada à Dock, ao `snowleopard-settings` e às barras de título do Wayfire (`0.20 0.20 0.20`).
>
> Exemplos **PROIBIDOS**: `#1c202a`, `#222630`, `#242834`, `#282c36`, `rgba(36, 40, 50, ...)`, `rgba(44, 48, 58, ...)`, `#9ea8ba`, `#f0f4fa`.
>
> A única cor cromática permitida no modo escuro é o **`accent_color`** (padrão `#2080eb`) em itens selecionados, botões primários, foco de input e barras de progresso — além de cores semânticas explícitas (vermelho para erro/perigo, verde para sucesso).

### Tokens Oficiais do Modo Escuro (`R == G == B`)

| Uso | Hex / RGB | RGBA (Vidro / Blur) |
| --- | --- | --- |
| **Fundo profundo / Backdrop / Scrim** | `#121212` | `rgba(12, 12, 12, 0.72)` / `rgba(16, 16, 16, 0.86)` |
| **Barra superior / Fundo principal** | `#1c1c1c` | `rgba(28, 28, 28, 0.84)` → `rgba(20, 20, 20, 0.82)` |
| **Painel lateral / Janela / Popover (gradiente)** | `#242424` → `#181818` | `rgba(36, 36, 36, 0.86)` → `rgba(22, 22, 22, 0.84)` |
| **Card / Container elevado** | `#2a2a2a` | `rgba(42, 42, 42, 0.78)` |
| **Header de Card / Botão secundário** | `#343434` → `#2a2a2a` | `rgba(54, 54, 54, 0.72)` → `rgba(42, 42, 42, 0.72)` |
| **Hover de item / botão secundário** | `#3e3e3e` | `rgba(64, 64, 64, 0.88)` |
| **Campo de texto (Input / Entry)** | `#181818` | `rgba(20, 20, 20, 0.84)` |
| **Barra de título (Wayfire `[decoration]`)** | Ativa `0.20 0.20 0.20 1.0` / Inativa `0.16 0.16 0.16 1.0` | — |
| **Texto principal** | `#f0f0f0` / `#ffffff` | — |
| **Texto secundário** | `#cccccc` / `#b8b8b8` | — |
| **Texto discreto / Muted / Hora** | `#9a9a9a` | — |
| **Bordas / Separadores** | — | `rgba(255, 255, 255, 0.12)` a `rgba(255, 255, 255, 0.22)` |

---

## Modo Claro (Snow Leopard Aqua Clássico)

O **Modo Claro** já está finalizado e **não deve ser alterado** sem pedido explícito:
- Usa os tons prateados/gelados clássicos do macOS Snow Leopard (`#eef2f9`, `#e2e8f2`, texto `#161b22`, gradiente prata na top bar e na Dock).
- Ao ajustar cores do modo escuro em qualquer componente, **preserve intactas todas as cores do modo claro**.
