# Spec 021 — Sistema de Combo Breaker (`combo-breaker`)

- **Status:** Em Implementação
- **Versão alvo:** `v0.1.0-alpha.7`
- **Revisão ROM verificada:** Capcom CPS-2 Euro `961004` (`xmvsf`)
- **Constituição:** 100% Clean-Room, C++20 0-warnings, GGPO Rollback 100% bit-exact (`FullMachineState`), modo Arcade original preservável (`ComboBreakerMode::Off`).

## 1. Requisitos Funcionais

1. **RF-01 — Ativação durante Combo (`MP + MK`, chão ou ar):**
   - Pressionar **`MP + MK`** (`Y + B` no controle / `K + I` no teclado, tolerância de 3 frames) enquanto estiver **sofrendo combo** (*hitstun* ou *juggle* no ar: `+0x06 != 0` ou `+0xD5 != 0` ou ação de hit `0x34`/`0x36`), fora de Super Freeze (`0xFF500A == 0`) e possuindo **`>= 1` barra de Super** (`+0x214 >= 1`), dispara o **Combo Breaker**.
   - Consome **1 barra de Super** (`+0x214`, sincronizada em Point e Partner) e engole `MP` e `MK`.
2. **RF-02 — Animação em 2 Estágios no Defensor (`22 frames`):**
   - **Frames 1..8 (Defesa + Escudo):** sai do *hitstun*, fica invencível (`+0x83 = 0x00`), exibe a pose nativa de **Defesa** (`Bank 0x0A, D1=0x00` no chão / `Bank 0x0C, D1=0x00` no ar) com o **escudo de defesa azul-branco padrão do jogo** na frente do personagem + breve impacto visual.
   - **Frames 9..22 (Empurrão Advancing Guard):** emenda na animação nativa de **Empurrão (`Bank 0x0A, D1=0x04` / `Bank 0x0C, D1=0x04`)** com onda expansiva de empurrão. Ao encerrar, retorna limpo ao Idle (`Bank 0x00, D1=0x00`) no chão ou restaura gravidade (`+0x20`) no ar.
3. **RF-03 — Efeito no Oponente (Dano de Soco Forte + Voo até a Parede → Knockdown):**
   - Interrompe o ataque do oponente (zera hitboxes `+0x70/+0x72 = 0`).
   - Se o oponente **não estiver defendendo** (`+0xA0 != 0x24 && +0xA0 != 0x26`), aplica **dano equivalente a um Soco Forte (`14` pontos na escala de `144` HP)** em `+0x210` (clamped em `>= 1` ou até `0`, sincronizado com HUD `0xFF5040`/`0xFF5044`).
   - Lança o oponente **voando para trás** (`~11 px/f` + arco vertical) com animação nativa de voo (`Bank 0x1C, D1=0x20`) até atingir a parede/borda oposta da tela (**wall splat / bounce** com pausa curta de 6 frames + animação `Bank 0x1C, D1=0x22`) e **cair no chão em knockdown** (`Bank 0x1C, D1=0x34`).
4. **RF-04 — Configuração, Menu, CLI e Launcher:**
   - `ComboBreakerMode`: `Off (0)`, `On (1)` — **padrão `On` (ligado)**.
   - Persistido em `xmvsf_config.ini` (`combo_breaker=on|off`), editável no `OverlayMenu` (6 idiomas), CLI `--combo-breaker on|off` e toggle no `xmvsf_launcher.py`.
5. **RF-05 — Determinismo GGPO Rollback:**
   - Todo o estado mutável de `ComboBreakerSystem` deve constar em `FullMachineState` (`include/xmvsf/net/rollback.hpp`) e entrar no `compute_full_state_crc32()`.
