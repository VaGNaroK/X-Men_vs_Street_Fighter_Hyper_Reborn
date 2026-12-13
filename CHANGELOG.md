# Changelog — X-Men vs. Street Fighter: Hyper Reborn

Todas as mudanças notáveis deste projeto são documentadas neste arquivo.
O projeto segue versionamento semântico em fase **Alpha** (`0.1.0-alpha.N`).

---

## [v0.1.0-alpha.6] — 2026-12-13

### Melhorado
- **Air Dash Universal — Distância e Duração no padrão Magneto/Storm:** calibrado para `16 frames` × `10,5 px/f` (`~168 px` p/ frente), `14 frames` × `9,5 px/f` (`~133 px` p/ trás) e `16 frames` nas diagonais (`8,5 px/f` X / `7,0 px/f` Y), mantendo o cancelamento por ataque a partir do frame 2.
- **Air Dash Universal — Flashes Brancos Estilo Capcom:** substituídas as antigas barras ciano/douradas por **2 flashes horizontais afilados com núcleo branco puro e halo azul-gelo** (inspirados na corrida do Wolverine), exibidos apenas em dashes horizontais (frente/trás, sem poluição nas diagonais) e perfeitamente alinhados às costas do personagem em ambos os sentidos (subtraindo `origin_x = 64` e `origin_y = 16` do viewport CPS-2).

### Corrigido
- **Animação do Roll KOF (`abaixa > rola > levanta`):** estendido o Tech Roll nativo (`Bank 0x24`) até o frame 26 (`kRollAnimEnd = 26`), removendo o agachamento duplo extra que ocorria nos últimos 4 frames antes de voltar ao Idle em pé.

---

## [v0.1.0-alpha.5] — 2026-12-12

### Adicionado
- **Sistema de Rolamento / Esquiva estilo KOF (Spec 020 — `RollSystem`):**
  - Comando **`LP + MP` (sem `HP`)** no chão com engolimento total dos botões (zero socos aleatórios e sem interferir no `LB`/`3P` de Dash/Air Dash).
  - **Forward Roll** (neutro ou frente + `LP+MP`) atravessando o oponente via bypass nativo de pushbox (`+0x0105` em `sub_0104D0`) com acompanhamento suave de câmera e troca automática de direção (*facing*) ao cruzar.
  - **Back Roll** (trás + `LP+MP`) recuando rapidamente com a sequência nativa de rolamento para trás (`Bank 0x24, D1=0x02`).
  - **Animação autêntica em 2 estágios** para todos os 18 lutadores jogáveis (tabela ROM `0x0008A918`): preparação de agachamento (`Bank 0x0A`) → tech roll nativo (`Bank 0x24, D1=0x04 / 0x02`) → retorno limpo ao Idle (`sub_01291E`).
  - **Guard Cancel Roll (`KOF+Guard`, ligado por padrão):** durante a defesa de qualquer golpe normal, especial ou Hyper Combo, gasta **1 barra de Super** (`+0x214`), cancela *blockstun*/*hitstop* e rola invencível atravessando o oponente.
  - Integração completa no **Menu de Pausa (`ESQUIVA ROLL`: `Off / Classic / KOF+Guard`)**, `xmvsf_config.ini` (`roll_mode=`), CLI (`--roll off|classic|kof`), **Launcher (`xmvsf_launcher.py`)** e **GGPO Rollback (`FullMachineState` + CRC-32)**.
  - Documentação das descobertas de animação e pushbox da ROM Euro `961004` em `docs/DESCOBERTAS_RUNTIME_961004.md` e plano em `PLANO_020_ESQUIVA_ROLL_KOF.md`.

### Corrigido
- **Empacotamento Windows Portable (`Failed loading SDL3 library.`):** `packaging/build_windows_portable.ps1` agora resolve e empacota recursivamente **todas as DLLs transitivas do MinGW64** (via `objdump -p`) para `xmvsf_*.exe`, `SDL2.dll` e `SDL3.dll`, e executa um teste real de `LoadLibraryW` com MSYS2 removido do `PATH` no próprio CI; `tools/xmvsf_launcher.py` também injeta a pasta dos binários no `PATH` ao lançar o jogo.
- **Dash Aéreo após Especial Triplo do P2:** corrigido decay de hitstun do Team Hyper em `mvc2_team_system.cpp` que gravava `$D5` mesmo fora de hitstun (ex.: *chip damage* na defesa), o que travava o `AirDashSystem` até o fim do round.
- **Capa da Storm durante o Roll:** zerado o flag `$66` (`0x0100 -> 0x0000`) durante a rolagem e restaurado no retorno ao Idle, eliminando a capa destacada flutuando acima do corpo sem disparar efeitos indevidos de vento.

---

## [v0.1.0-alpha.4] — 2026-12-10

### Adicionado
- **Opção de placa Free Play (RF-06):** `0xFF5460=1` por frame no menu, CLI (`--free-play`), INI e Launcher.
- **Modo Widescreen `512×224` (BUG-07 / RF-04):** `--ws-width 480|512` + testes de largura do renderer.
- **Documentação consolidada da ROM Euro `961004`** (`docs/DESCOBERTAS_RUNTIME_961004.md`) e suíte `xmvsf_verify_addresses_tests`.

### Corrigido
- **Empacotamento Windows:** inclusão inicial de `SDL3.dll` (MSYS2 `sdl2-compat`) e script `build_windows_portable.ps1` 100% ASCII.
- **BUG-02 / BUG-06 / BUG-08:** tabela de câmera por estágio (`0x002182`), checagem de IRQ após `DIVU`/`DIVS` no código recompilado e padronização do rótulo para **Euro `961004`**.

---

## [v0.1.0-alpha.3] — 2026-12-09

### Corrigido
- **Builds portáteis Clean-Room (Linux AppImage / Windows `.exe`):** unificação dos loops de execução em `src/runtime/main.cpp` para usar o `HybridRunner` completo também com `-DXMVSF_ENABLE_RECOMP=OFF`, ativando 100% das features Hyper Reborn (3v3 MvC2, HUD nativo, Cut-In Triplo, Dash Aéreo Universal, Parry, Secret Roster, Menu de Pausa e Modo Treino) nos pacotes portáteis.

---

## [v0.1.0-alpha.2] — 2026-12-09

### Adicionado
- **Documentação bilíngue:** `README.md` (Português principal) e `README.en.md` (Inglês).
- **CI/CD Windows MinGW64:** correção de localização do MSYS2 (`msys2-location`) e fallback `find_package(SDL2 CONFIG)`.

---

## [v0.1.0-alpha.1] — 2026-12-09

### Adicionado
- **Primeira release Alpha pública** do *X-Men vs. Street Fighter: Hyper Reborn*:
  - Port nativo C++20 Clean-Room + Recompilador Estático M68k (3.657 funções nativas) + Áudio Z80/QSound + GGPO Rollback 100% bit-exact.
  - Modo **3v3 MvC2** completo (HUD nativo 3 barras, Assists `LK+MK`/`MK+HK`, Team Hyper Combo `LB+LT` com Cut-In Triplo 3-em-1, 3 retratos no Character Select).
  - **Dash Aéreo Universal** (2-Way / 8-Way MvC2), **SF3 Parry**, **Secret Roster** (Zero Chun-Li & Shadow), **Modo Treino Pro**, **Menu de Pausa** em 6 idiomas e **Launcher GUI CustomTkinter** com builds portáteis Linux `.AppImage` e Windows `.zip`.
