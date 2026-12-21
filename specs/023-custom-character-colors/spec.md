# Spec 023 — Sistema de Cores Personalizadas de Personagens (6-Button Color Select)

**Status:** Implementado (`v0.2.0-alpha.10`)  
**Domínio:** HAL / PPU / Character Select / Rollback Netcode  
**Arquivos Principais:**
- `include/xmvsf/hal/custom_palette.hpp`
- `src/hal/custom_palette.cpp`
- `include/xmvsf/net/rollback.hpp` / `src/net/rollback.cpp`
- `include/xmvsf/hal/overlay_menu.hpp` / `src/hal/overlay_menu.cpp`
- `src/runtime/main.cpp`
- `tests/test_core_hal.cpp` (`test_custom_palette`)

---

## 1. Motivação & Visão Geral

No *X-Men vs. Street Fighter* (Capcom CPS-2, Euro `961004`), cada personagem possui nativamente apenas **2 cores** selecionáveis (`Soco` = P1, `Chute` = P2). A **Spec 023** expande o sistema de cores de forma **100% Clean-Room em C++20** (sem patchear ROMs e sem embutir bytes proprietários) para **6 cores independentes por personagem** (padrão *Marvel vs. Capcom 2* / *Street Fighter Alpha 3*), com preview ao vivo na tela de seleção, preservação absoluta de pele/olhos/detalhes originais e determinismo 100% bit-exact para GGPO Rollback.

---

## 2. Requisitos Funcionais

### RF-01 — Seleção Direta pelos 6 Botões de Ataque
Na tela de seleção de personagem, o botão usado para confirmar escolhe automaticamente a cor daquele personagem (de forma **independente** para cada membro do time em 2v2 e 3v3):

| Botão | Slot | Nome | Comportamento |
| :--- | :---: | :--- | :--- |
| **`LP`** | `C1` | `P1` | Cor 1 nativa do Arcade (100% original) |
| **`MP`** | `C2` | `P2` | Cor 2 nativa do Arcade (mapeada para confirmação de Chute no M68k) |
| **`HP`** | `C3` | `BROWN` | Tema Marrom-Chocolate clássico + detalhes Tan/Dourado |
| **`LK`** | `C4` | `NOIR` | Tema Preto Fosco / Grafite com curva de contraste e brilho especular nítido |
| **`MK`** | `C5` | `VIOLET` | Tema Roxo Royal vibrante |
| **`HK`** | `C6` | `SILVER` | Tema Cinza-Prata metálico |

### RF-02 — Preview Ao Vivo no Character Select
- Apertar **`LB`** (`Assist1` ou acorde `3P` em 2v2) cicla para a cor anterior; **`LT`** (`Assist2` ou acorde `3K` em 2v2) cicla para a próxima cor (`C1..C6`).
- O sprite animado do personagem na tela de seleção atualiza **em tempo real**, exibindo um selo discreto `C1..C6 <TEMA>` usando a **Tipografia Arcade XMVSF (Spec 022)**.
- Confirmar com qualquer botão após ciclar trava a cor pré-visualizada; mover o cursor para outro personagem limpa o preview.

### RF-03 — Máscaras Exatas de 15 Bits por Lutador (Pele 100% Intocada)
- Cada um dos **18 lutadores jogáveis** (`0x00..0x24`, exceto boss `0x10`) possui um par de máscaras de 15 bits (`primary_mask`, `secondary_mask`) derivadas do layout de índices de roupa da paleta CPS-2 (`0x1145A8`).
- Qualquer índice fora das máscaras (**pele, olhos, dentes, garras, cabelo, contorno preto e acentos icônicos como cinto do Wolverine, faixa/luvas do Ryu, visor do Cyclops, boina da Cammy e cabelo do Akuma**) permanece **100% bit-exact na paleta original da Capcom**.
- Em temas escuros (`val_scale < 0.65`, como `NOIR`), a função `apply_theme_value()` aplica uma curva de contraste com realce especular para preservar dobras de kimono, relevo de botas, luvas e ombreiras.
- Flashes de impacto brancos (`is_flash_palette`), fade-in/fade-out de brilho CPS-2, paleta exclusiva do **Shadow** (`SecretRoster`) e flash azul do **SF3 Parry** (`ParrySystem`) são integralmente preservados.

### RF-04 — Persistência em 2v2, 3v3, Tag-In, Assist e VS Screen
- As cores selecionadas são indexadas por `(team, char_id >> 1)` (`team_char_color[2][19]`), acompanhando automaticamente cada lutador na tela VS, em combate, em trocas de Tag-In, em chamadas de Assistente (3v3 MvC2) e na tela de Vitória — sem jamais vazar a cor de um personagem para outro membro do time.

### RF-05 — Paletas Customizáveis pelo Usuário (`extracted/palettes/custom_colors.ini`)
- Na inicialização, `CustomPaletteSystem::load_user_palettes()` carrega opcionalmente overrides em formato texto simples RGB hex (`[char_XX_cN]` com `colors = #RRGGBB, ...`, 15 cores para `C3..C6`), permitindo personalização livre sem recompilar.

### RF-06 — Menu de Pausa & Determinismo GGPO Rollback
- Opção **`6-BTN COLORS`** no Menu de Pausa (`TAB` / `START 2s`), persistida como `custom_colors=1|0` em `extracted/xmvsf_config.ini`. Quando desligada, restaura o comportamento puro de 2 cores do arcade.
- `CustomPaletteSystem::Snapshot` (POD compacto) é serializado em `FullMachineState` (`has_custom_palette`) e entra no CRC-32 de `compute_full_state_crc32()`.

---

## 3. Validação & Invariantes
- Build C++20 limpo com **0 warnings** (`-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`).
- Suíte unitária `test_custom_palette()` em `tests/test_core_hal.cpp` cobrindo preview `LB`/`LT`, seleção direta nos 6 botões, preservação bit-exact de pele/contorno/flash branco, `FullMachineState` save/restore e round-trip de `xmvsf_config.ini`.
- Determinismo 100% bit-exact comprovado em `./build/xmvsf_rollback_bench --assets extracted`.
