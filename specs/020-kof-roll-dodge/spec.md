# Spec 020 — Sistema de Rolamento / Esquiva Estilo KOF (`kof-roll-dodge`)

- **Status:** Em Implementação
- **Versão alvo:** `v0.1.0-alpha.5`
- **Revisão ROM verificada:** Capcom CPS-2 Euro `961004` (`xmvsf`)
- **Constituição:** 100% Clean-Room, C++20 0-warnings, GGPO Rollback 100% bit-exact (`FullMachineState`), modo Arcade original preservável (`RollMode::Off`).

## 1. Requisitos Funcionais

1. **RF-01 — Ativação no Chão (`LP + MP` sem `HP`):**
   - Pressionar **`LP + MP`** simultaneamente (janela de tolerância de 3 frames, exigindo **`!HP`** para preservar `LB`/`3P` Dash e Air Dash) no chão dispara o rolamento:
     - **Neutro ou Frente + `LP + MP`** → **Forward Roll** (rola para frente e atravessa o oponente).
     - **Trás + `LP + MP`** → **Back Roll** (rola para trás).
   - **Engolimento de botões (`swallow`):** `LP` e `MP` são removidos do input enviado ao M68k durante o disparo e soltura dos botões, evitando qualquer soco aleatório ou dash nativo acidental.
2. **RF-02 — Animação em 2 Estágios (Agachamento → Tech Roll):**
   - **Frames 1..3:** quadros iniciais do agachamento nativo (`Bank 0x0A, D1 = 0x08/0x0A`) via tabela universal `0x0008A918` / `0x0008A9D6`.
   - **Frames 4..22:** sequência nativa de rolamento de recuperação de cada personagem (`Bank 0x24, D1 = 0x04` para Forward Roll e `D1 = 0x02` para Back Roll), mapeada proporcionalmente aos frames ativos.
   - **Frames 23..26:** recuperação agachada (`Bank 0x0A, D1 = 0x0A`) retornando à postura em pé (`+0xA4 = 0`).
   - Exclui Boss Apocalypse (`char_id2 == 0x0010`).
3. **RF-03 — Invencibilidade, Cross-Through e Recovery:**
   - **Frames 1..19:** invencível a golpes normais, especiais, Hypers e projéteis (`+0x83 = 0x00`, `+0xF6 = 1`, attack boxes `+0x70/+0x72 = 0`).
   - **Frames 1..21:** sem Pushbox (`+0x7C = 0x0000`), permitindo atravessar o oponente livremente. Ao término, restaura Pushbox (`+0x7C = 4`) e atualiza `facing` (`+0x4B` bit 0) caso tenha cruzado o oponente.
   - **Frames 20..26:** recovery vulnerável (`+0x83 = 0x80`) com desaceleração suave até velocidade `0`.
4. **RF-04 — Guard Cancel Roll (`RollMode::KofGuard`):**
   - Durante defesa (`+0xA0 == 0x24` ou `0x26`) de **qualquer golpe normal, especial ou Hyper Combo**, pressionar `LP + MP` (sem `HP`) com **`>= 1` barra de Super** (`+0x214 >= 1`) consome **1 barra** (sincronizada em Point e Partner), limpa *blockstun*/*hitstop* (`+0xD5 = 0`, `+0x85 = 0`, `+0x06 = 0`) e inicia o Roll invencível imediatamente (atravessando o oponente mesmo durante um especial).
5. **RF-05 — Configuração, Menu, CLI e Launcher:**
   - `RollMode`: `Off (0)`, `Classic (1)`, `KofGuard (2)` — **padrão `KofGuard` (ligado)**.
   - Persistido em `xmvsf_config.ini` (`roll_mode=off|classic|kof`), editável no `OverlayMenu` (6 idiomas), CLI `--roll off|classic|kof` e seletor no `xmvsf_launcher.py`.
6. **RF-06 — Determinismo GGPO Rollback:**
   - Todo o estado mutável de `RollSystem` (`PlayerState[2]`) deve constar em `FullMachineState` (`include/xmvsf/net/rollback.hpp`) e entrar no `compute_full_state_crc32()`.
