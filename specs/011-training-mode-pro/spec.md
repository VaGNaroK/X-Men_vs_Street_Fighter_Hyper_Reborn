# Spec `011`: Training Mode Pro (Hitbox Viewer + Input History + Frame Data + Dummy Record/Playback)

- **Status:** `In Implementation`
- **Criado em:** `2026-12-06`
- **Constituição Aplicável:** `.specify/memory/constitution.md`

---

## 1. Objetivo
Transformar o Training Mode em uma ferramenta completa de treino estilo *SF6 / MvC Fighting Collection*, preservando 100% o modo Arcade quando `Training Mode == Off` e mantendo determinismo bit-exact GGPO.

## 2. Requisitos Funcionais
- **RF-01 (Input History):** Histórico lateral de 10 entradas do P1 (seta direcional 8-vias + badges coloridos de botões + contador de frames `01..99`).
- **RF-02 (Frame Data HUD):** Medição ao vivo de `Startup`, `Active` e `Frame Advantage` (`+XF` verde / `-XF` vermelho / `0F` amarelo) no rodapé de treino.
- **RF-03 (Hitbox Viewer):** Caixas de colisão verificadas na ROM CPS-2 (Azul = Pushbox, Verde = Hurtbox, Vermelho = Hitbox de lutadores/assists/projéteis) alinhadas à câmera live.
- **RF-04 (Dummy Record / Playback / Loop):** Gravação de até 600 frames (~10s) no P2 via `F9` (gravar/parar) e `F10` (reproduzir / loop), redirecionando inputs do P1 para o P2 durante a gravação.
- **RF-05 (Pause Menu & INI):** Toggles independentes `HITBOX VIEWER`, `INPUT HISTORY` e `FRAME DATA` no Menu de Pausa salvos em `extracted/xmvsf_config.ini`.

## 3. Invariantes
- Build C++20 com 0 warnings, `ctest` 100%, `xmvsf_rollback_bench` bit-exact (< 16.77 ms), commit atômico por fase.
