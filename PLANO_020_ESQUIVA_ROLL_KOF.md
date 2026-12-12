# Plano de Implementação — Sistema de Rolamento / Esquiva Estilo KOF (`Spec 020: kof-roll-dodge`)

> **Projeto:** X-Men vs. Street Fighter: Hyper Reborn (CPS-2 Euro `961004`)  
> **Escopo:** Nova mecânica de **Esquiva / Rolamento no Chão** (frente atravessando o oponente e trás para recuar), combinando os **frames de agachamento** seguidos da **animação nativa de rolamento de recuperação (*ground tech roll*)** de cada um dos 19 personagens da ROM.  
> **Conformidade:** 100% Clean-Room (zero patches na ROM), C++20 com 0 warnings, 100% compatível com builds nativos e portáteis (AppImage / Windows `.exe`) e **determinismo GGPO 100% bit-exact** em `FullMachineState`.

---

## 1. Visão Geral e Mecânica de Gameplay

A mecânica traz a esquiva estilo ***The King of Fighters* (KOF '98 / 2002)** para o X-Men vs. Street Fighter: Hyper Reborn, usando 100% os sprites autênticos da Capcom já presentes na ROM:

| Ação | Comando (no chão) | Comportamento |
| :--- | :--- | :--- |
| **Forward Roll** (Esquiva p/ Frente) | **Neutro ou Frente + `LP + MP`** *(sem `HP`)* | O personagem se abaixa rapidamente e rola para frente com invencibilidade a golpes/projéteis, **atravessando o oponente** se estiver perto (trocando de lado, estilo KOF). |
| **Back Roll** (Esquiva p/ Trás) | **Trás + `LP + MP`** *(sem `HP`)* | O personagem se abaixa e rola para trás rapidamente para escapar de pressão/setup. |
| **Guard Cancel Roll** *(modo `KOF+Guard`)* | **Frente/Trás/Neutro + `LP + MP`** *(durante defesa)* | Funciona na defesa de **qualquer ataque (golpe normal, especial ou Hyper Combo)**: consome **1 barra de Super**, cancela o *blockstun* imediatamente e executa o Roll invencível (atravessando o oponente mesmo enquanto ele executa um especial!). |

### Regras de Input e Zero Golpes Aleatórios
- **Engolimento completo de botões (`swallow`):** ao detectar **`LP + MP`** (com janela de tolerância de 2–3 frames para pressionamento quase simultâneo e **sem `HP`** pressionado), o `RollSystem` **remove `LP` e `MP`** do input entregue ao M68k durante o disparo e a soltura dos botões — garantindo que **nenhum soco fraco, soco médio ou dash nativo acidental** vaze antes ou durante o rolamento.
- **Preservação do Dash (`LB` / `3P` / `MP+HP` / `F,F`):** exigir **`!HP`** garante que o botão **`LB` (`3P`)** continue executando Dash no chão e Air Dash no ar sem qualquer interferência!

---

## 2. Animação em 2 Estágios (Agachamento → Tech Roll)

Para a transição ficar natural e convincente (o lutador realmente se abaixa para entrar no rolamento), o `RollSystem` encadeia **duas animações nativas** de cada personagem via tabela universal da Capcom (`0x0008A918` / `0x0008A9D6`, `sub_010380` + `sub_001AE6`):

1. **Estágio 1 — Preparação / Agachamento (`frames 1..3`):**
   - Carrega os primeiros quadros da animação nativa de **agachamento** (`D0 = 0x0A`, `D1 = 0x0A` — já verificado em `recomp_part_02.cpp:12414`).
   - Dá peso visual à esquiva: o personagem baixa o centro de gravidade antes de iniciar o giro no chão.
2. **Estágio 2 — Rolamento (`frames 4..22`):**
   - Emenda diretamente na animação nativa de **Ground Recovery Roll (*tech roll*)** do personagem (meia-lua + botão ao cair no chão).
   - No **Back Roll**, toca a sequência de rolamento deslocando para trás (verificando na Fase 1 se a ROM possui sequência dedicada para trás ou se espelha/inverte a ordem dos quadros do tech roll).
3. **Estágio 3 — Retorno / Recovery (`frames 23..26`):**
   - Transiciona suavemente de volta para a postura agachada/em pé e devolve controle total à engine M68k.

---

## 3. Viabilidade Técnica Verificada na ROM Euro `961004`

Já verificamos no código recompilado (`recomp_out/`) e em `docs/DESCOBERTAS_RUNTIME_961004.md` que todos os ganchos necessários existem na Work RAM sem precisar modificar a ROM:

1. **Carregador Universal de Animações (`0x0008A918` / `0x0008A9D6`):**
   - `sub_010380` + `sub_001AE6` indexam por `char_id2` (`+0x52`) e escrevem `$34(A6)` (ponteiro da animação), `$3C(A6)` (timer), `$40(A6)` (sprite), `$62/$66(A6)` e `$70..$7F(A6)` (caixas).
   - Funciona de forma idêntica no build nativo (`XMVSF_ENABLE_RECOMP=ON`) e nos builds portáteis Clean-Room (`OFF`, AppImage/Windows).
2. **Invencibilidade Real a Golpes, Especiais e Projéteis (`+0x83`):**
   - `+0x83 = 0x00` desliga as hurtboxes (invencível); `+0x83 = 0x80` restaura vulnerabilidade no recovery.
3. **Travessia do Oponente — Cross-Through (`+0x7C`):**
   - `+0x7C = 0x0000` desliga a Pushbox durante o rolamento ativo, permitindo atravessar o oponente (inclusive enquanto ele executa um golpe ou especial!). Ao encerrar, restaura a Pushbox e a engine atualiza o `facing` (`+0x4B` bit 0) automaticamente.
4. **Guard Cancel Roll (Defesa de Golpe ou Especial):**
   - Detecta estado de guarda (`+0xA0 == 0x24` ou `0x26` — verificado em `docs/DESCOBERTAS_RUNTIME_961004.md` §4) e/ou *blockstun* ativo (`+0xD5 != 0` durante defesa).
   - Verifica se o time possui **`>= 1` barra de Super** (mesmo endereço de medidor usado no `Mvc2TeamSystem`), desconta **1 barra**, limpa o *blockstun* (`+0xD5 = 0`, `+0x06 = 0`) e dispara o Roll invencível imediatamente — atravessando inclusive especiais/Hypers multi-hit se rolar para frente!

---

## 4. Balanceamento e Frame Data

| Parâmetro | Valor Inicial | Comportamento |
| :--- | :--- | :--- |
| **Duração Total** | **26 frames** (~0,43 s @ 59,64 Hz) | Ágil e compatível com o ritmo do XMvSF. |
| **Animação: Agachamento** | **Frames 1 a 3** | Quadros iniciais do agachamento nativo (`0x0A / 0x0A`). |
| **Animação: Tech Roll** | **Frames 4 a 22** | Sequência nativa de rolamento no chão de cada personagem. |
| **Invencibilidade (i-frames)** | **Frames 1 a 19** (`+0x83 = 0x00`) | Invencível a golpes normais, especiais, Hypers e projéteis. |
| **Travessia (Sem Pushbox)** | **Frames 1 a 21** (`+0x7C = 0x0000`) | Atravessa o oponente livremente; restaura pushbox no frame 22. |
| **Recovery Punível** | **Frames 20 a 26** (7 frames vulneráveis) | `+0x83 = 0x80`, desaceleração suave até `0`; punível por leitura. |
| **Velocidade Horizontal** | **~7,5 px/frame** (pico), desacelerando no final | Distância aproximada `~150 px`, respeitando limites de parede e câmera (`0x002182`). |
| **Custo do Guard Cancel Roll** | **1 barra de Super** (modo `KOF+Guard`) | Permite escapar de blockstrings e especiais na defesa; se não tiver 1 barra, mantém a defesa normal. |
| **Cooldown anti-spam** | **4 frames** após término | Evita loop infinito segurando `LP+MP`. |
| **Feedback Visual** | Flash/rastro ciano sutil (Roll normal) / dourado-branco (Guard Cancel Roll) | Diferenciação visual clara de i-frames e de Guard Cancel Roll estilo KOF. |

---

## 5. Modos, Menu, Config e Padrão Inicial

- **Enum:** `enum class RollMode : u8 { Off = 0, Classic = 1, KofGuard = 2 };`
  - **`Off`**: desligado (100% Arcade original).
  - **`Classic`**: apenas Roll neutro (`LP+MP` no chão, frente/trás).
  - **`KOF+Guard`** *(Padrão Ligado)*: Roll neutro + **Guard Cancel Roll** (na defesa de golpe ou especial, gastando 1 barra de Super).
- **Menu de Pausa (`OverlayMenu`):** novo item **ESQUIVA / ROLL** (`OFF / CLASSIC / KOF+GUARD`) traduzido nos 6 idiomas, persistido em `xmvsf_config.ini` (`roll_mode=off|classic|kof`, padrão `kof`).
- **CLI (`xmvsf_runtime`):** `--roll off|classic|kof`.
- **Launcher (`xmvsf_launcher.py`):** seletor `Esquiva (Roll): Off / Classic / KOF+Guard` (padrão `KOF+Guard`, ligado) no CustomTkinter e no fallback Tkinter.

---

## 6. Fases de Execução

### Fase 1 — Investigação Empírica na ROM Euro `961004` (Obrigatória)
- Localizar em `recomp_out/recomp_part_02.cpp` a rotina nativa de **Ground Recovery Roll** e o par exato `(D0=bank, D1=anim_index)` usado em `sub_010380`.
- Validar em runtime na `961004` para os **19 personagens (`0x00..0x24`)**:
  - Sequência de agachamento (`0x0A / 0x0A`) + sequência de tech roll (frente e trás).
  - Como manter a máquina de estados M68k estável durante os 26 frames do Roll (sem sobrescrever `$34/$40` nem disparar ações indevidas).
  - Endereço exato do medidor de Super de P1/P2 e validação do cancelamento de defesa em golpes normais e especiais (incluindo Hyper Combos multi-hit).
- Documentar em `docs/DESCOBERTAS_RUNTIME_961004.md` e criar a spec `specs/020-kof-roll-dodge/spec.md`.

### Fase 2 — Implementação do `RollSystem` + Determinismo GGPO
- Criar `include/xmvsf/hal/roll_system.hpp` e `src/hal/roll_system.cpp` com estado POD determinístico por jogador.
- Implementar detecção `LP+MP` (sem `HP`) com engolimento total de `LP`/`MP` (e janela de 3 frames), animação em 2 estágios (agachamento → tech roll), cross-through (`+0x7C = 0`), i-frames (`+0x83 = 0`), Guard Cancel Roll (gastando 1 barra em defesa de golpe ou especial) e overlay visual.
- Integrar em `HybridRunner` e em **`FullMachineState`** (`include/xmvsf/net/rollback.hpp` + `src/net/rollback.cpp` + CRC-32).

### Fase 3 — Menu de Pausa, Config INI, CLI e Launcher
- Adicionar `roll_mode` (padrão `RollMode::KofGuard`) em `RuntimeConfig`, `xmvsf_config.ini`, `OverlayMenu` (6 idiomas), `src/runtime/main.cpp` (`--roll`) e `tools/xmvsf_launcher.py`.

### Fase 4 — Testes Unitários, Determinismo GGPO e Validação Jogável
- Adicionar testes unitários em `tests/test_core_hal.cpp`:
  - Ativação `LP+MP` (sem `HP`) frente/trás e garantia de que `LP`/`MP` são 100% engolidos (sem soco nem dash).
  - Garantia de que `LP+MP+HP` (`LB`/`3P`) **não** dispara Roll (preserva Dash/Air Dash).
  - Transição de animação Estágio 1 (agachamento) → Estágio 2 (tech roll).
  - Invencibilidade (`+0x83 == 0`) nos frames 1–19 e recovery (`+0x83 == 0x80`) nos frames 20–26.
  - Travessia de oponente (`+0x7C == 0`).
  - Guard Cancel Roll durante defesa de golpe/especial consumindo 1 barra de Super (e bloqueado com `< 1` barra).
  - Round-trip de `xmvsf_config.ini` e determinismo no `FullMachineState`.
- Validar `cmake --build build` (**0 warnings**), `ctest --test-dir build --output-on-failure` e `./build/xmvsf_rollback_bench --assets extracted` (**100% bit-exact**, `< 16,77 ms`).
- Lançar o jogo para teste jogável ao vivo com vários personagens.
