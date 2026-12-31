# Spec 025 — Replays Determinísticos (`.xvsrep`), Replay Takeover & Modo TAS

## 1. Objetivo
Aproveitar a arquitetura 100% determinística do motor GGPO Rollback (`FullMachineState` + `FrameInput`) para oferecer:
1. **Replays Determinísticos (`.xvsrep`)**: gravação automática de partidas **Online GGPO** e **Arcade/VS locais** com rotação automática dos últimos **50 replays** (protegendo permanentemente replays favoritos e filmes TAS).
2. **Replay Takeover (estilo Street Fighter 6 / Tekken 8)**: pausar qualquer replay, assumir o controle de **P1 (`F1`)** ou **P2 (`F2`)** enquanto o oponente repete exatamente os inputs gravados, e tentar novamente (`Backspace`) em `< 1 ms`.
3. **Modo TAS (Tool-Assisted Speedrun / Combo Lab)**: rerecord a partir de qualquer frame (`R`), avanço quadro-a-quadro (`.`), câmera lenta (`0.25x` / `0.5x`), 4 slots de SaveState acoplados à timeline (`F5`–`F8` / `1`–`4`) e exportação `tas_*.xvsrep` com contador de rerecords.

## 2. Invariantes & Requisitos
- **Clean-Room & Determinismo GGPO:** `ReplayRecorder` e `ReplayPlayer` são estritamente observadores/produtores externos ao `FullMachineState`; nenhum estado mutável de replay contamina `compute_full_state_crc32()`.
- **Armazenamento Persistente:** Replays ficam em `<user_profile_dir>/replays/` (`%APPDATA%/xmvsf-hyper-reborn/replays/` no Windows, `~/.config/xmvsf-hyper-reborn/replays/` no Linux), fora de pastas versionadas ou da ROM.
- **Formato Binário `.xvsrep` v1:**
  - Magic `XVSR` (`0x52535658`), versão `1`, `ReplayKind` (`AutoArcade`, `AutoOnline`, `Manual`, `TasMovie`), `ReplayRules` (regras exatas da partida), nicknames/países, `total_frames`, `rerecord_count`, `final_crc32`.
  - Snapshot inicial opcional de `FullMachineState` comprimido via zero-RLE (usado em partidas locais/TAS iniciadas no meio da sessão; omitido em partidas Online iniciadas do Frame 0).
  - Stream de `FrameInput` comprimido via RLE (`count + p1_bits + p2_bits`).
- **Tipografia Arcade XMVSF (Spec 022):** Barra HUD inferior de Replay/Takeover/TAS usa `xmvsf::hal::draw_xmvsf_arcade_text(...)`.

## 3. Controles no Runtime
- **Menu `TAB` -> `AUTO REPLAY`**: ativa/desativa gravação automática (`auto_replay=1` em `xmvsf_config.ini`).
- **Menu `TAB` -> `REPLAYS / TAS`**: lista os replays mais recentes ou inicia nova gravação TAS (`+ START NEW TAS RECORDING`).
- **CLI / Launcher**: `--replay <arquivo.xvsrep>` ou botão **Replays / TAS** no `xmvsf_launcher.py`.
- **Durante Replay / Takeover / TAS:**
  - `Space`: Play / Pause | `.`: Avanço +1 frame | `←`: Rewind (-3s) | `→` / `,`: Velocidade (`0.25x` .. `4x`)
  - `H`: Overlay de Hitboxes + Frame Data + Histórico de Inputs | `V`: Mostrar/ocultar barra HUD
  - `F1` / `F2`: Assumir P1 / P2 (**Replay Takeover**) | `Backspace`: Repetir tentativa | `F3`: Voltar ao Watch
  - `R`: Iniciar **TAS Rerecord** no frame atual | `F5`–`F8`: Salvar TAS Slots 1–4 | `1`–`4`: Carregar TAS Slots 1–4 | `S`: Salvar filme `tas_*.xvsrep` | `ESC`: Sair do Replay/TAS.

## 4. Critérios de Aceitação
- Build C++20 com **0 warnings** sob `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`.
- `ctest --test-dir build --output-on-failure` 100% PASS (incluindo `test_deterministic_replay_takeover_and_tas` e `test_build_runtime_command_with_replay_flag`).
- `./build/xmvsf_rollback_bench --assets extracted` 100.00% bit-exact (`< 16.77 ms`).
