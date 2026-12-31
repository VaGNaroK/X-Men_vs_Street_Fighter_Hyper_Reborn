# Spec 026 — Modo Treino 2.0 (Fighting Game Lab)

## 1. Objetivo
Evoluir o `TrainingSystem` (`include/xmvsf/hal/training_mode.hpp`, `src/hal/training_mode.cpp`) com os 3 recursos essenciais de laboratório de jogos de luta:
1. **Reset Rápido de Posição (Centro / Canto Esquerdo / Canto Direito):** 1 botão no controle (`Coin / Select`) ou teclado (`Backspace`) reposiciona instantaneamente P1 e P2, restaura HP/Super e limpa contadores de combo/hitstun.
2. **Auto-Block (`OFF` / `ALWAYS` / `AFTER 1ST`):** permite validar combos verdadeiros (links/chains reais vs gaps/drops) usando a engine nativa de defesa da Capcom.
3. **Dummy Multi-Slot (`Slot 1 / 2 / 3` + `Random`):** grava até 3 situações independentes (~10s cada) e reproduz aleatoriamente entre os slots gravados para treino de reação contra mix-ups.

## 2. Controles & Configuração
- **Reset Rápido de Posição (apenas em luta ativa no Modo Treino):**
  - Controle/Hitbox: `Coin / Select` = **Centro** | `← + Coin` = **Canto Esquerdo** | `→ + Coin` = **Canto Direito**
  - Teclado: `Backspace` = **Centro** | `← + Backspace` = **Canto Esquerdo** | `→ + Backspace` = **Canto Direito**
- **Dummy Multi-Slot & Auto-Block:**
  - `F9`: Gravar / Parar gravação no Slot ativo
  - `Shift+F9`: Alternar `SLOT 1` → `SLOT 2` → `SLOT 3` → `RANDOM`
  - `F10`: Reproduzir / Loop (sorteia slots gravados automaticamente em `RANDOM`)
  - Menu `TAB`: `DUMMY GUARD` (`training_guard=off|always|after_hit`) e `DUMMY SLOT` (`training_dummy_slot=1|2|3|random`) persistidos em `xmvsf_config.ini`.

## 3. Determinismo & Critérios de Aceitação
- Todo estado mutável (`guard_armed`, `arena_center_x`, `arena_ground_y`, `dummy_rng`, toasts) reside em `TrainingSystem::Snapshot`, coberto por `FullMachineState` e `compute_full_state_crc32()`.
- Build C++20 com **0 warnings**, `ctest` **100% PASS** (`test_training_mode_2_0_lab`) e `xmvsf_rollback_bench` **100.00% bit-exact** (`< 16.77 ms`).
