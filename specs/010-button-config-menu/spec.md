# Spec `010`: Configuração de Botões no Menu de Pausa

- **Status:** `In Implementation`
- **Criado em:** `2026-12-06`
- **Constituição Aplicável:** `.specify/memory/constitution.md`

---

## 1. Objetivo e Motivação
Permitir que o jogador remapeie os botões do controle USB / arcade stick (**P1 e P2 independentes**) diretamente no **Menu de Pausa** (`TAB` ou segurar `START` 3s), com captura ao vivo (*"PRESS BUTTON..."*) e persistência automática em `extracted/xmvsf_config.ini`.

## 2. Requisitos Funcionais
- **RF-01:** Sub-tela `BUTTON CONFIG` acessível pelo Menu de Pausa principal, com alternância entre `P1` e `P2`.
- **RF-02:** Remapeamento individual das 10 ações (`LP`, `MP`, `HP`, `LK`, `MK`, `HK`, `ASSIST 1 / 3P`, `ASSIST 2 / 3K`, `START`, `COIN / SELECT`) para qualquer fonte física (`A`, `B`, `X`, `Y`, `LB`, `RB`, `LT`, `RT`, `BACK`, `START`, `GUIDE`, `L3`, `R3`).
- **RF-03:** Captura interativa ao vivo (*"PRESS BUTTON..."*) com troca limpa (swap) se o botão escolhido já estiver atribuído a outra ação do mesmo jogador, cancelamento via `ESC` e timeout automático de 5s.
- **RF-04:** Botão `RESET DEFAULTS` restaurando o layout padrão Capcom 6-botões para o jogador selecionado.
- **RF-05:** Persistência automática em `extracted/xmvsf_config.ini` (`p1_lp=...`, ..., `p2_coin=...`), 100% retrocompatível com arquivos INI antigos.

## 3. Requisitos Não-Funcionais e Invariantes
- **Build:** 0 warnings em C++20 (`-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`).
- **Determinismo GGPO:** zero impacto em `FullMachineState` / `compute_full_state_crc32()` (remapeamento ocorre apenas na tradução host → `PlayerInput`).
- **Controle de Regressão (Artigo VI):** commit Git atômico ao concluir cada fase validada.
