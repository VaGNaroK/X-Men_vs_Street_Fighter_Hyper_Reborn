# Spec 027 — Evolução do Modo Online (Lobby `F1`, Sinal, Quick Chat & Modo Espectador)

## 1. Objetivo
Aprimorar a experiência das partidas online GGPO e do Lobby `F1` mantendo o HUD limpo e zero impacto no ping/determinismo:
1. **Indicador Discreto de Sinal:** bolinha 5×5 px (verde `< 75 ms`, amarela `75..140 ms`, vermelha `> 140 ms`) na pílula do placar online, sem exibir números de debug.
2. **Frases Rápidas no Lobby `F1` (Quick Chat):** 6 frases pré-definidas (`GGS!`, `ONE MORE!`, `WAIT 1 MIN`, `NICE COMBO!`, `BRB / AFK`, `LETS PLAY!`) navegáveis com `← / →` e enviadas com `MP / Y` (ou `C`), com rate-limit de 1.5s no servidor e mini-feed no modal `F1`.
3. **Modo Espectador (Spectator — Início da Partida + Join Mid-Match):**
   - Jogadores em `IN MATCH` expõem `mid` (`match_id`) no Lobby `F1`; pressionar `LP / Enter` solicita `SPECTATE` (`WATCH`).
   - **Início da partida (Frame 0):** stream binário ultraleve `XVSP` (lotes de 10 `FrameInput`s confirmados) roteado pelo servidor de Lobby, com buffer de 60 frames (~1.0s) no espectador e zero rollback.
   - **Join no meio da luta (Mid-Match):** Host captura `FullMachineState`, comprime via zero-RLE e transmite em chunks `XVSS` de 1024 bytes (4 chunks/frame, com recuperação seletiva `SPEC_NACK`) validados via `compute_full_state_crc32()`.

## 2. Critérios de Aceitação
- Build C++20 com **0 warnings**, `ctest` **3/3 PASS** (incluindo `test_online_spectator_and_quick_chat` e `test_lobby_server_quick_chat_and_spectator_fanout`) e `xmvsf_rollback_bench` **100.00% bit-exact** (`< 16.77 ms`).
