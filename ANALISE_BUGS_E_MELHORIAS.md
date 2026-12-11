# Análise Técnica — Bugs, Correções e Melhorias (`XMVSF: Hyper Reborn`)

> **Data:** 2026-12-09  
> **Versão analisada:** `v0.1.0-alpha.3`  
> **Referência comparativa:** Análise comparativa clean-room baseada nos estudos de hardware/endereçamento e infraestrutura de testes do projeto open-source [`tmcleroy/cps2recomp`](https://github.com/tmcleroy/cps2recomp) (`games/xmvsf/src/` e `games/xmvsf/movies/`).  
> **Conformidade:** Todas as recomendações abaixo preservam os artigos da [Constituição do Projeto](.specify/memory/constitution.md) (Clean-Room, C++20 0-warnings, determinismo bit-exact GGPO em `FullMachineState`, orçamento de rollback `< 16,77 ms` e preservação do modo Arcade original).

---

## 1. Resumo Executivo e Compatibilidade da ROM

Ao auditar [src/core/rom_manifest.cpp](src/core/rom_manifest.cpp), verificou-se que os CRCs esperados pela nossa engine são **100% idênticos bit-a-bit** ao parent ROM set `xmvsf` (MAME/FBNeo — **Euro 961004**):

| Arquivo | CRC-32 no nosso `rom_manifest.cpp` | Revisão real |
| :--- | :--- | :--- |
| `xvse.03f` | `0xDB06413F` | `xmvsf` Euro 961004 |
| `xvse.04f` | `0xEF015AEF` | `xmvsf` Euro 961004 |
| `xvs.05a` | `0x7DB6025D` | `xmvsf` Euro 961004 |
| `xvs.06a` | `0xE8E2C75C` | `xmvsf` Euro 961004 |
| `xmvsf.key` | `0xD5C07311` | `xmvsf` Euro 961004 |

> **Observação documental:** Diversos comentários, strings de CLI e o [README.md](README.md) rotulavam a revisão como `Euro 961023` (corrigido para `Euro 961004` no BUG-08), porém os hashes verificados são da **`Euro 961004`** (a revisão padrão competitiva do Fightcade/FBNeo). Como o binário M68k é idêntico, **todos os endereços de ROM e Work RAM verificados em `xmvsf` correspondem 1:1 ao nosso projeto**.

---

## 2. Visão Geral dos Bugs Encontrados no Código Atual

| ID | Severidade | Subsistemas / Arquivos | Resumo do Problema |
| :--- | :--- | :--- | :--- |
| **BUG-01** | **Crítico** | `parry_system.cpp`, `training_mode.cpp`, `secret_roster.cpp` | Offset `+0x220` tratado erroneamente como `tagged_out`, quebrando Parry, Training e Secret Boost após qualquer Tag-In ou KO. |
| **BUG-02** | **Crítico** | `air_dash.cpp` | Polaridade de `+0x4B` (`facing`) invertida (`0=right, 1=left`); offsets de `hurt`/`hitstun` e câmera fallback divergentes. |
| **BUG-03** | **Alto** | `training_mode.cpp` | Visualizador de Hitboxes usa `0x7C` como Pushbox (é Throwable), ignora gates `0x82`/`0x83`, omite 2ª hitbox, 4ª hurtbox, throw range, flip vertical e projéteis. |
| **BUG-04** | **Alto** | `training_mode.cpp` | Frame Data HUD trata `action(0xA0) != 0` como ataque (dispara ao andar, pular, agachar ou defender) e não pausa durante hitstop (`0x85`). |
| **BUG-05** | **Médio** | `secret_roster.cpp` | `kOffHitstop` lê word `0x004E` em vez do byte `0x0085` (timer real de hitstop). |
| **BUG-06** | **Médio** | `recompiler.cpp` / `hybrid_runner.cpp` | Potencial dessincronização de RNG no `divs` em `0x001614` entre código recompilado e interpretador/hardware em runs longas. |
| **BUG-07** | **Médio** | `ppu_renderer.cpp` / `main.cpp` | `--widescreen` apenas amplia `origin_x`, expondo colunas pretas/wrap nas pontas dos estágios, culling prematuro de sprites e HUD sem compensação. |
| **BUG-08** | **Baixo** | `rom_manifest.cpp`, `extractor_main.cpp`, `README.md` | Rótulo `Euro 961023` em vez de `Euro 961004` nos textos/funções e `addon_ram_` ausente de `SaveState`. **Corrigido** (rótulos + `addon_ram_`). |

---

## 3. Detalhamento dos Bugs e Correções Recomendadas

### BUG-01 — Uso incorreto do offset `+0x220` (`kOffTaggedOut`) após Tag-In / KO
- **Arquivos afetados:**
  - `src/hal/parry_system.cpp` (linhas 44, 51–57, 263, 350, 509)
  - `src/hal/training_mode.cpp` (linhas 45, 53–59, 335–336, 515, 580)
  - `src/hal/secret_roster.cpp` (linhas 36, 555–563, 654–668)
- **Causa raiz:**  
  No XMvSF, ao ocorrer **Tag-In** ou **KO**, a rotina nativa `sub_010250` **troca o conteúdo completo das structs de lutador**. Portanto:
  - `0xFF4000` (P1) e `0xFF4400` (P2) **sempre** representam o lutador ativo em tela (*Point*).
  - `0xFF4800` (P1) e `0xFF4C00` (P2) **sempre** representam o parceiro no banco (*Partner* / *Assist*).
  - O byte `+0x220` guarda **qual pick** da equipe está ali (`0` = 1º personagem escolhido, `1` = 2º personagem escolhido), e é trocado junto com a struct.  
  O nosso próprio `src/hal/mvc2_team_system.cpp` (linhas 27–30 e 94–95) já documenta e respeita esse comportamento, mas os outros 3 arquivos implementam um helper `find_active_fighter_slot()` que procura qual slot tem `+0x220 == 0`.
- **Impacto prático:**
  - Antes do 1º tag, `FF4000+0x220 == 0`, então tudo aparenta funcionar.
  - Assim que o 2º personagem entra em campo (`FF4000+0x220 == 1`, `FF4800+0x220 == 0`), `find_active_fighter_slot()` passa a retornar o **slot do banco (`FF4800` / `FF4C00`)**:
    1. **Parry:** arma `$147`, lê `$11C` e pisca a paleta no personagem fora de tela — o Parry **para de funcionar completamente** até dar tag de volta.
    2. **Training Mode:** piso anti-KO, regeneração de HP, contador de dano e Frame Data passam a monitorar o personagem no banco — o P2 ativo **pode tomar KO no Modo Treino**.
    3. **Secret Roster:** Shadow e Zero Chun-Li perdem o Secret Boost (velocidade e dano) quando entram como 2º pick, e a regeneração passiva no banco da Zero Chun-Li verifica o slot invertido.
- **Correção:**
  - Remover a busca por `+0x220 == 0` em `parry_system.cpp`, `training_mode.cpp` e `secret_roster.cpp`.
  - Usar sempre `point_slot = team & 1` (`0xFF4000` / `0xFF4400`) e `partner_slot = 2 + (team & 1)` (`0xFF4800` / `0xFF4C00`).
  - Na regeneração de banco da Zero Chun-Li em `secret_roster.cpp`, verificar se o slot `partner_slot` (`FF4800`/`FF4C00`) está inativo (`read8(pbase + 0x00) == 0u`) em vez de testar `+0x220 != 0`.
  - Adicionar teste unitário em `tests/test_core_hal.cpp` simulando swap pós-tag (`FF4000+0x220 = 1`, `FF4800+0x220 = 0`) validando Parry, Training anti-KO e Secret Boost.

---

### BUG-02 — Polaridade invertida de `+0x4B` (`kOffFacing`) e offsets em `air_dash.cpp`

> **Status: corrigido (commits `8fca329` e `735b877`).** Polaridade de `+0x4B` (bit0 = direita), hurt `0x0006`, hitstun `0x00D5` e câmera por camada/estágio verificados em runtime na 961004.
- **Arquivo afetado:** `src/hal/air_dash.cpp` (linhas 16, 25, 29–30, 91–95, 257–268, 379)
- **Causa raiz:**
  1. `air_dash.cpp` declara `kOffFacing = 0x004Bu // byte (0=right, 1=left)` e testa `(facing == 0u)`. Porém, no XMvSF (`training_mode.cpp:29` e `xmvsf.h` do `cps2recomp`), **`+0x4B` tem `bit 0 == 1` para direita e `bit 0 == 0` para esquerda** (e `bit 1 == 1` para inversão vertical).
  2. `kOffHurtState = 0x0100u` e `kOffHitstun = 0x0148u` divergem dos offsets reais usados no restante do projeto (`0x0006u` = `kControl` e `0x00D5u` = `kOffHitstun`).
  3. O fallback de câmera usa `kAddrCameraX = 0x00FF5124u`, enquanto o registro real da câmera muda conforme o estágio (`0xFF5113`) entre `0xFF5240`, `0xFF52C0` e `0xFF5340`.
- **Impacto prático:**
  - No modo 8-Way com direcional neutro + `PP`/`LB`, o personagem executa **air-dash para trás** em vez de para frente.
  - Air-dash para frente aplica a velocidade e duração de backdash (`7.5 px/f`, `kBackFrames`) e backdash aplica velocidade/duração de forward dash (`8.5 px/f`, `kForwardFrames`).
  - Se o personagem estiver invertido verticalmente (`+0x4B & 0x02`), a comparação `facing == 0u` também falha.
  - A checagem `stunned_or_special` pode falhar em cancelar o air-dash durante hitstun/arremesso.
- **Correção:**
  - Substituir a leitura de direção por `const bool facing_right = (bus.read8(slot_base + kOffFacing) & 1u) != 0u;` (ou usar `kOffFacing = 0x00A3u` como em `parry_system.cpp` / `mvc2_team_system.cpp`).
  - Alinhar `kOffHurtState` para `0x0006u` (`control != 0` = fora de controle próprio) e `kOffHitstun` para `0x00D5u`.
  - Usar helper compartilhado `camera_record_for_stage(bus)` como fallback de `layer == 0`.
  - Adicionar testes unitários de direção forward/back/neutro 8-way em `tests/test_core_hal.cpp`.

---

### BUG-03 — Visualizador de Hitboxes incompleto/incorreto em `training_mode.cpp`

> **Status: bloqueado — verificar na 961004.** A tabela de pushbox (`0x08B022`) e a geometria de caixas vieram do `cps2recomp`. Ver `docs/VERIFICACAO_ENDERECOS_961004.md`.
- **Arquivo afetado:** `src/hal/training_mode.cpp` (linhas 30–38, 387–451, 709–728)
- **Problemas identificados:**
  1. **`0x7C` é `kThrowableBox`, não Pushbox:** hoje desenhamos `0x7C` como Pushbox. A Pushbox real é o byte **`0xA4`** (`kPushBox`), consultado via tabela na ROM em **`0x08B022`**: `box_addr = read32(0x08B022 + push_id * 2) + char_id2 * 4` (8 bytes: `cx, hw, cy, hh`).
  2. **Ausência dos flags de ativação `0x82` (`kCanHit`) e `0x83` (`kCanBeHit`):**
     - Sem `read8(obj + 0x83) != 0`, hurtboxes são desenhadas mesmo durante frames de invencibilidade (DPs, supers, wakeup).
     - Sem `read8(obj + 0x82) != 0`, índices residuais em `0x70`/`0x72` desenham hitboxes fora dos frames ativos.
  3. **Caixas faltando e máscara truncada:**
     - Faltam a **2ª attack box** (`0x72`), a **4ª hurtbox** (`0x7A`) e a distinção de **throw range** (bit 15 `0x8000` nas attack boxes, válido apenas quando `control(0x06) == 0`).
     - A máscara usada é `0x03FFu`, quando os índices da tabela de caixas usam **13 bits (`0x1FFFu`)**.
  4. **Flip vertical ignorado:** `(read8(obj + 0x4B) & 2u) != 0u` inverte o sinal de `cy` para hitboxes/hurtboxes (não para pushbox); além disso, `facing_right` deve testar `& 1u`, não `!= 0u`.
  5. **Projéteis ausentes:** projéteis ativos de cada jogador ficam numa lista de ponteiros de 32 bits crescendo para trás a partir de `0xFFE3D8` (P1) e `0xFFE3D8 + 0x150` (P2), terminando no primeiro ponteiro fora da faixa de objetos (`< 0xFF5000` ou `>= 0xFFFF00`). Hoje nenhum projétil tem hitbox desenhada.
- **Correção:**
  - Atualizar `collect_collision_boxes()` para:
    - Respeitar `kCanBeHit (0x83)` nas 4 hurtboxes (`0x74`, `0x76`, `0x78`, `0x7A`).
    - Respeitar `kCanHit (0x82)` nas 2 attack boxes (`0x70`, `0x72`) com máscara `0x1FFF` e estilo visual distinto para Throw Range (`bit 15 == 1` com `control == 0`).
    - Opcionalmente exibir `kThrowableBox (0x7C)` e calcular a Pushbox real via `0xA4` + `0x08B022`.
    - Tratar `(flip & 1)` e `(flip & 2)` separadamente.
    - Percorrer a lista de projéteis (`0xFFE3D8` / `0xFFE528`) e emitir suas hitboxes/hurtboxes.

---

- **Resultado da investigação em runtime (961004):** amostragem frame a frame de `0x70..0x7C`, `0x82`, `0x83`, `0xA4` e `0x4B`, em LP/LK/HK e estados de hit.
  - **`0x70` e `0x72` são as 2 attack boxes e só ficam não-zero nos frames ativos** (LP: 1 frame, `0x0E`; LK: 2 frames, `0x15`; HK: 9 frames, `0x70=0x1B`, `0x72=0x6C`). Em repouso `0x70=0`, `0x72=0x800B` (bit15 = throw range, deve ser ignorado como attack box). Isso **confirma** a existência da 2ª attack box.
  - **`0x74`, `0x76`, `0x78` são hurtboxes** (`1,2,3` em repouso; mudam para `0x18,0x19,0x1A` em certos golpes). **`0x7A` é a 4ª hurtbox**, `0` em repouso e não-zero em frames específicos, com flags nos bits 13/14 (`0x200F`, `0x4016`, `0x201C`) — mascarar com `0x1FFF`. **Implementado no commit `0293444`.**
  - **`0x82` é constante `0x80`** em todos os frames amostrados → como gate `!= 0` é inócuo (não filtra nada). **`0x83` varia `0x80`/`0`** (é `0` durante a ação `0x22`), então pode ser o gate de invencibilidade.
  - **`0xA4` NÃO é PushBox ID: é a postura** (`0` em pé, `2` agachado, `4` no ar, `6` caído). **`0x7C` acompanha a postura** (`4` em pé, `7` andando, `0` caído) e é o índice de caixa de empurrão/agarrão. Ou seja, a proposta de trocar Pushbox para `0xA4` + tabela `0x08B022` está **refutada**; o `0x7C` atual está coerente.
  - **`0x4B` bit1 (flip vertical):** usado, mas raro (16 frames no P1, em animações específicas). Deve ser tratado separado do bit0 (facing).
  - **Projéteis — confirmado e implementado (commit `d401ee6`):** a registry por jogador fica em **`0xFFE3D4` (P1) e `0xFFE524` (P2)** (`+0x150`), cresce para trás e termina no ponteiro do Point (`0xFF4000`/`0xFF4400`). Os objetos (pool em `0xFFD380..0xFFDBC0`, stride `0xC0`) usam o **mesmo layout de caixas do lutador**: a rajada óptica apareceu com `a0=0x2C`, `0x70=0x40` (hitbox), `0x74=0x41` (hurtbox), `0x6C=0x356800` (tabela de geometria de ROM válida), `chr=02`. Em 2027 os segmentos da rajada tinham `0x70=0x58`/`0x74=0x59`. Validado em runtime: a contagem de caixas do Training sobe de 8 para 17 nos frames do disparo. A posição usa `+0x0C/+0x10` e a câmera do jogador dono.

### BUG-04 — Cálculo de Frame Data com falsos positivos em `training_mode.cpp`

> **Status: corrigido (commit `3053d13`).** Verificado em runtime na 961004. O item de hitboxes ativas (`0x70`/`0x72`) foi descartado: ver nota abaixo.
- **Arquivo afetado:** `src/hal/training_mode.cpp` (linhas 37, 332–385)
- **Causa raiz:**
  - `kOffActionState (0xA0)` assume valores diferentes de zero para **andar (`0x02`)**, **pular (`0x06`)**, **agachar (`0x0C`)**, **defender (`0x24`/`0x26`)** e **apanhar (`0x36`)**. Portanto, `bus.read8(p1_base + 0xA0) != 0u` dispara medições de startup/advantage em movimentação comum!
  - O contador também não congela quando `kHitStop (0x85) != 0`, inflando os frames ativos/startup durante o freeze de impacto.
- **Correção:**
  - Detectar ataque via `kAttackPhase = 0x64` (`0x80` = ataque em andamento, `0x40` = recovery) e frames ativos via `kCanHit (0x82) != 0 && ((read16(0x70) & 0x1FFF) != 0 || (read16(0x72) & 0x1FFF) != 0)`.
  - Congelar incremento de startup/active/recovery enquanto `read8(base + 0x85) != 0` (hitstop).
  - Definir `can_act(base)` como `read16(base + 0x06) == 0 && action in {0x00, 0x02, 0x0C, 0x24, 0x26}` para calcular a vantagem (`ADV: +/-XF`) com precisão real de frame.

- **Resultado da verificação em runtime (961004):**
  - `0x64` confirmado: `0x80` durante o golpe e `0x40` na recuperação; `0x00` fora dele.
  - `0x85` confirmado como timer de hitstop.
  - **Correção de uma observação anterior:** numa primeira amostragem a cada 6 frames pareceu que `0x70`/`0x72` não marcavam hitbox ativa. Amostragem frame a frame (BUG-03) mostrou que **marcam**: `0x70`/`0x72` só ficam não-zero nos frames ativos (LP: 1 frame; LK: 2; HK: 9). O valor de `0x72` em repouso é `0x800B` (bit15 = throw range, não attack box).
  - A correção do BUG-04 usa `0x64` para detectar ataque e `0x64` + `0x82`/hitbox para os frames ativos; separar startup de active pela duração real do golpe continua dependendo de mais dados, mas a base de `0x70`/`0x72` é válida.

---

### BUG-05 — `kOffHitstop` em `secret_roster.cpp`
- **Arquivo afetado:** `src/hal/secret_roster.cpp` (linhas 29 e 577)
- **Causa raiz:** Lê `read16(fbase + 0x004Eu)` em vez de `read8(fbase + 0x0085u)`.
- **Correção:** Trocar para `kOffHitstop = 0x0085u` (`read8`), impedindo que o boost de deslocamento/animação atue durante hitstop.

---

### BUG-06 — Dessincronização de RNG no `divs` em `0x001614` (Recompilado vs Interpretador)

> **Status: corrigido (commit `7feb4c8`).** Rotina de RNG em `0x001608` e `DIVS.W` em `0x001614` confirmados na 961004 (`--find`). O VBlank nesta ROM está em `0x000538` (vetor `0x68`), não `0x69A`; o desvio de RNG em si não depende do endereço do handler.
- **Arquivos afetados:** `src/m68k/recompiler.cpp`, `src/m68k/hybrid_runner.cpp`
- **Causa raiz:** A rotina de RNG (`0x001608`) executa `DIVS.W` em `0x001614` (140 ciclos no interpretador) antes do store em `0x00161A`. O interpretador soma ciclos por instrução e serve IRQ **antes** da próxima; o código nativo não somava ciclos de `DIVS` nem verificava IRQ até um branch. Assim, um VBlank pendente durante o `DIVS` era servido **depois** do store, invertendo a ordem (o handler do VBlank também consome RNG) e dessincronizando o RNG em runs longas.
- **Correção:** O recompilador agora emite `ctx.check_budget(next_pc, 120/140)` imediatamente após `DIVU`/`DIVS`, servindo IRQ/ciclos na mesma ordem do interpretador/hardware. Validado com `xmvsf_diff` (100% nativo, todos os testes de paridade) e `xmvsf_rollback_bench` (bit-exact, 12,74 ms).

---

### BUG-07 & BUG-08 — Widescreen básico e divergências menores
- **Widescreen (`src/hal/ppu_renderer.cpp`):** Detalhado na Seção 5.1 abaixo.
- **Rótulo de revisão (`src/core/rom_manifest.cpp`, `src/tools/extractor_main.cpp`, `README.md`):** Padronizar documentação para `Euro 961004` (mantendo aliases se necessário).
- **`addon_ram_` em `src/hal/memory_bus.cpp`:** `MemoryBus` aloca e permite escrita em `addon_ram_` (`0x660000..0x663FFF`), mas não a inclui em `SaveState`. Embora o XMvSF não use addon RAM (bit 14 de `0x804030` desabilita), vale incluí-la ou torná-la read-only/zerada para manter o contrato de `SaveState` 100% fechado.

---

## 4. Melhoria Arquitetural Prioritária: Mapa Centralizado de Endereços (`xmvsf_ram_map.hpp`)

Os bugs **BUG-01**, **BUG-02**, **BUG-03**, **BUG-04** e **BUG-05** têm uma causa estrutural em comum: cada `.cpp` de `src/hal/` redeclara sua própria lista local de constantes `constexpr u32 kOff...`, gerando duplicação e contradições entre subsistemas.

**Proposta:** Criar um único header canônico `include/xmvsf/hal/xmvsf_ram_map.hpp` com todos os endereços de Work RAM e ROM verificados (e helpers compartilhados como `point_base(team)`, `partner_base(team)`, `camera_record_for_stage(bus)`, `is_facing_right(bus, base)`, `is_flipped_y(bus, base)`).

### Referência consolidada de endereços verificados (`xmvsf` Euro 961004, `A5 = 0xFF8000`)

| Categoria | Endereço / Offset | Tipo | Significado verificado |
| :--- | :--- | :--- | :--- |
| **Estado Global** | `0xFF5000` | `u8` | Estado do round (`0x08` = luta ativa) |
| | `0xFF5005` | `u8` | Resultado do round (`1` = P1 venceu, `2` = P2 venceu) |
| | `0xFF5008` / `0xFF5009` | `u8` / `u8` | Relógio BCD (`0x99`..`0x00`) e sub-frames do segundo |
| | `0xFF50B0..0xFF50B6` | `4×u16` | Picks dos times (P1 `[0,1]`, P2 `[0,1]`) |
| | `0xFF5100` / `0xFF5101` | `u8` / `u8` | Jogo em andamento / máscara de jogadores (`bit0`=P1, `bit1`=P2) |
| | `0xFF5104` / `0xFF5106` | `u16` / `u16` | `kGameStep` (`4`=Select, `8`=Match) / `kMatchStep` |
| | `0xFF5113` | `u8` | Estágio atual (`0..10`) |
| | `0xFF5180` / `0xFF51A0` | `0x20` B | Registros de seleção P1/P2 (`+0x00`=step `7`=done, `+0x03`=picks, `+0x0C`=cursor) |
| | `0xFF53E8` | `u8` | Modo de câmera (`0` = ambos lutadores, `4` = apenas P1) |
| | `0xFF5416` / `0xFF5418` | `u16` | Leitura atual do painel de controles P1 / P2 |
| | `0xFF545F` / `0xFF5460` / `0xFF5469` | `u8` | Créditos / **flag Free Play (verificado)** / Coin Mode (`0x12` não ativou free play) |
| | `0xFF2642` / `0xFF2648` | `u16` / `0x400` B | Fila de som (índice / ring buffer de 16 B por comando) |
| | `0xFFE3D8` (`+0x150` P2) | `u32[]` | Fim da lista de ponteiros de projéteis ativos |
| **Config da Placa** | `0xFFFCF2`..`0xFFFCFF` | `u8` | Dificuldade (`F2`), DemoSound (`F3`), Continue (`F5`), Timer (`F9`), Damage (`FA`), Event (`FB`), Speed (`FC`), JoinIn (`FD`), AutoGuard (`FF`) |
| **Struct Lutador** | `0xFF4000`/`4400`/`4800`/`4C00` | `0x400` B | P1 Point, P2 Point, P1 Partner, P2 Partner (**Point é sempre `4000`/`4400`**) |
| | `+0x00` / `+0x03` / `+0x06` | `u8`/`u8`/`u16` | Ativo / Humano (`1`=humano, `0`=CPU) / Controle (`0`=próprio, `0x0C`=hit/reeling) |
| | `+0x0C` / `+0x10` | `i32` (16.16) | Posição X / Y (`0x1D8` = chão; Y cresce para baixo) |
| | `+0x14` / `+0x1C` / `+0x20` | `i32` (16.16) | Velocidade X / Velocidade Y / Gravidade Y |
| | `+0x34` / `+0x4B` / `+0x52` | `u32`/`u8`/`u16` | Frame de animação / Flip (`bit0`=dir, `bit1`=invY) / ID do personagem (`0x00..0x24` par) |
| | `+0x64` / `+0x6C` | `u8` / `u32` | `kAttackPhase` (`0x80`=ataque, `0x40`=recovery) / Ponteiro da tabela de boxes na ROM |
| | `+0x70..+0x72` | `2×u16` | Attack boxes (máscara `0x1FFF`; `bit15`=throw range) |
| | `+0x74..+0x7A` | `4×u16` | Hurtboxes (máscara `0x1FFF`) |
| | `+0x7C` | `u16` | Throwable box |
| | `+0x82` / `+0x83` / `+0x85` | `u8` | `kCanHit` / `kCanBeHit` / `kHitStop` |
| | `+0xA0` / `+0xA3` / `+0xA4` | `u8` | Action (`00`=stand, `02`=walk, `06`=jump, `0C`=crouch, `24`/`26`=guard, `28`=atk, `36`=hit) / Facing vs oponente / PushBox ID |
| | `+0x210` / `+0x212` / `+0x214` / `+0x21A` | `u16`/`u16`/`u8`/`u16` | HP verde (`0x90` max) / Barra Super (`0x90`) / Nível Super (`0..3`) / HP vermelho |
| | `+0x217` / `+0x220` / `+0x224` / `+0x228` | `u8`/`u8`/`u32`/`u32` | Cor (`0`=P, `1`=K) / Índice do pick (`0`/`1`) / Ponteiro parceiro / Ponteiro paleta em `0x914000` |
| **ROM / Hooks** | `0x000E26` | Hook | Retorno da leitura de configurações da EEPROM (`board.cpp`) |
| | `0x001618` | Hook/Split | Ponto pós-`divs` do RNG (`0x001608`) para sincronia de IRQ |
| | `0x001ED6`, `0x001F40` | Hook | Teste horizontal de culling de objeto dentro da tela (Widescreen) |
| | `0x00B1E8` | Hook | Confirmação de personagem na tela de seleção |
| | `0x00BAEA` | Hook | Pós-seleção de estágio (permite Stage Select no Training) |
| | `0x00C0D8` | Hook | Step por frame de cada lutador (ideal para Frame Data / Training) |
| | `0x00FB14` | Hook | Decremento do timer do round |
| | `0x010806` | Hook | Clamp horizontal do lutador na parede da tela (Widescreen) |
| | `0x0155A2`, `0x015B6A` | Hook | `sub.w d5, 0x210(a6)` — ponto exato de aplicação de dano |
| | `0x074488` + 16 locais `kCameraKept` | Hook | Clamps de câmera por estágio (Widescreen) |
| | `0x075BF2` | Hook | Exibição da tela de título (Straight to Title) |
| | `0x01E7EC` / `0x08A918` / `0x08B022` / `0x1145A8` | Tabelas ROM | Ponteiros de câmera / Animações / Pushboxes / Paletas (`xvs.05a`) |
| | Z80 `0x9006` (`0x700` entradas) | Tabela Z80 | Tabela de músicas do driver QSound `1.16b` (`0x0B..0x1C` temas, `0x01..0x2B` menus) |

---

## 5. Melhorias Inspiradas em `games/xmvsf/src/`

> **Status: bloqueado — verificar na 961004.** Todos os hooks, tabelas de paleta e música citados nesta seção vêm do `cps2recomp` (revisão 961023). Não implementar sem verificação. Ver `docs/VERIFICACAO_ENDERECOS_961004.md`.

### 5.1. Widescreen 16:9 Profissional + Modo "Paredes Invisíveis"
- **Estado atual (verificado em runtime na 961004):** `PpuRenderer::render_frame()` amplia o framebuffer apenas alterando `origin_x` (expansão simétrica em X=256). Em 400 frames de combate no estágio 1, **não houve coluna preta nas bordas** em 480 nem em 512 (os scrolls têm wrap `0x1FF/0x3FF/0x7FF` e preenchem a tela), e 480/512 revelaram mais sprites (178 vs 174) por recorte em `width`, não em 384. A expansão simétrica também mantém o conteúdo (incluindo HUD) centralizado: tudo desloca +48 px (480) ou +64 px (512) junto com o centro. O que **não** é coberto sem hooks: o jogo ainda cula objetos fora dos limites 4:3 e não há dados por estágio (`kWideStages`) — pendente de verificação.
- **Melhorias propostas:**
  1. Implementar **Modo Paredes Invisíveis (padrão para GGPO/Netplay):** mantém 100% da lógica/limites 4:3 originais (zero alteração na Work RAM!), mas aplica `ViewShift` + `FarPlanes` por estágio (usando os dados dos 11 estágios de `kWideStages`) no `PpuRenderer` para nunca exibir colunas pretas.
  2. Implementar **Modo Wide Play (opcional offline):** aplicar os 16 hooks de clamp de câmera (`kCameraKept` + `0x074488`), expandir os limites de parede (`0x010806`) e os testes de culling (`0x001ED6`, `0x001F40`).
  3. Usar o filtro de HUD (`ThePanel`) para manter barras de vida, retratos e anúncios centralizados quando `ViewShift` desloca o palco.
  4. **Feito (commit `6383349`):** `512×224` via `--ws-width 480|512`, com testes de deslocamento de origem em 480/512 e PPM headless 512×224 validado. (Obs.: `512/224 ≈ 2.29`, não 16:9; a proporção real depende do PAR do CRT.)

### 5.2. Redução de 1 Frame de Input Lag ("One Frame Less")
- **Motivação:** O XMvSF atrasa a exibição em 1 frame (`16,77 ms`) no VBlank antes de trocar o banco de sprites (`0xFF7A9A` → `0x8040E0`) e aplicar os scrolls/bases em cache (`A5-0x2BC0`, `A5-0x2C40`, `A5-0x2BBA`).
- **Melhoria proposta:** Adicionar opção experimental `Low Latency (-1 Frame)` no Menu de Pausa e no Launcher, espelhando o mecanismo de `early_picture.cpp` sem alterar o estado determinístico pós-VBlank (e preservando compatibilidade com rollback).

### 5.3. Qualidade de Vida (QoL) e Configurações de Placa no Menu/Launcher
- **Free Play nativo (`0xFF5460`):** **feito e verificado na 961004.** Sem moeda, Start não inicia; escrevendo `0xFF5460=1` a cada frame, Start vai para a seleção sem créditos. `0xFF5469=0x12` **não** ativou free play. Toggle no Menu, Launcher, `--free-play` e `free_play` no INI.
- **Straight to Title (Pular Boot/Intro):** ao iniciar ou resetar, executar sem render/áudio em velocidade máxima até o hook `0x075BF2` (ou inserção de crédito), entrando direto na tela de título em < 1 segundo.
- **Configurações da Placa CPS-2 (Board Settings):** expor Dificuldade, Dano, Timer, Velocidade do Jogo (Normal / Turbo 1 / Turbo 2 / Free Select), Auto-Guard, Join-In, Continue e Demo Sound na interface de configuração (`xmvsf_config.ini`), aplicando no hook `0x000E26` e restaurando automaticamente caso o usuário abra o Test Menu (`F2`).
- **Seletor de Estágio no Modo Treino:** usar o hook `0x00BAEA` para gravar `0xFF5113` com o estágio escolhido (`0..10`), evitando depender do estágio aleatório do arcade.

### 5.4. Hooks Cirúrgicos na CPU (`M68kContext`) para Limpeza e Precisão
Hoje `M68kContext` já intercepta endereços específicos em `src/m68k/cpu_context.cpp` (linhas 171–193). Generalizar isso para um mecanismo leve e determinístico de hooks de PC (ativo tanto no Nativo quanto no Interpretador) permite:
- **Anti-KO preciso no Training (`0x0155A2`, `0x015B6A`):** limitar `D5` para deixar exatamente `1 HP` (em vez do piso atual de `56 HP`), garantindo que o medidor mostre a barra real durante combos longos.
- **Timer congelado sem sobrescrita bruta (`0x00FB14`):** interceptar o decremento de `kClockFrames`.
- **Frame Data exato (`0x00C0D8`):** coletar estado de cada lutador no momento exato do `PlayerStep`, antes das atualizações do próximo passo.

### 5.5. Expansões de Conteúdo e Suporte a Usuários
- **Extração Multi-Região (`xmvsf_extract`):** suportar também `xmvsfur1` (USA), `xmvsfjr2` (Japan), `xmvsfar1` (Asia) e `xmvsfh` (Hispanic) — os arquivos GFX, Z80 e QSound são idênticos, mudando apenas `03`/`04` e a `.key`.
- **Custom Soundtrack & Sound Test:** usando a tabela `0x9006` do driver QSound `1.16b` e o mapa dos 27 temas (`0x01..0x2B`), permitir substituir faixas por arquivos externos `.ogg`/`.wav` em pasta do usuário e adicionar um Sound Test no menu.
- **Paletas Customizadas (compatível com PalMod):** ler overrides opcionais por personagem (`palettes/<char>.txt` ou `xvs.05a` modificado localmente) aproveitando a tabela `0x1145A8` (`3 × 16` cores por variante), unificando com o sistema visual do `SecretRoster`.
- **Modo 4 Jogadores (Co-op / 2v2 Tag Team):** rotear 4 controles USB para os 2 jogadores da placa monitorando `0xFF5180+0x03` na seleção e `FF4000+0x220` na luta (expandindo inclusive para 3v3 Co-op no futuro).

---

## 6. Melhorias no Pipeline de Testes (`games/xmvsf/movies/` e `check_widescreen.sh`)

> **Status: bloqueado — verificar na 961004.** Os filmes do `cps2recomp` foram gravados na revisão 961023. Regravar para a 961004 antes de usar como regressão. Ver `docs/VERIFICACAO_ENDERECOS_961004.md`.

Atualmente `xmvsf_trace` e `xmvsf_diff` só aceitam inputs inline (`--input f0:f1:btns`) e rodam 900 frames por padrão. A infraestrutura de filmes de `cps2recomp` traz ganhos imediatos de qualidade:

1. **Suporte a `--movie <arquivo.txt>`** (formato simples `frame p1_hex p2_hex [p3_hex p4_hex]`) em `xmvsf_trace`, `xmvsf_diff`, `xmvsf_rollback_bench` e `xmvsf_runtime --headless`.
2. **Suíte de filmes de regressão versionados (`tests/movies/`):**
   - `ladder.txt` (~40.000 frames): cobre do boot até Apocalypse, luta final entre parceiros, ending e créditos — ideal para colher quase **100% dos seeds M68k** (zerando fallbacks ao interpretador) e testar paridade Nativo vs Interpretador em longa duração.
   - `versus.txt` (~12.000 frames): partida 2P completa com troca de golpes, supers e tags.
   - `corners.txt` (~3.800 frames): anda até as duas paredes em cada um dos 11 estágios para validação automatizada de Widescreen (script Python detectando colunas pretas nas bordas, nos moldes do `check_widescreen.sh`).
   - `hyper_reborn_3v3_parry_airdash.txt`: filme específico para validar **nossas features exclusivas** (`3v3`, `Assist`, `Team Hyper`, `Tag-In`, `SF3 Parry`, `Air Dash` e `Training`) sob `xmvsf_rollback_bench`, garantindo **0 dessincronizações de CRC-32 após Tag-In/KO**.
3. **Verificação automática de determinismo SaveState/Rollback:** rodar filmes longos com checkpoint no meio da luta, restaurar estado e provar hash de RAM/PPU idêntico até o fim do filme.

---

## 7. Roadmap Sugerido de Implementação

> **Descobertas consolidadas:** [`docs/DESCOBERTAS_RUNTIME_961004.md`](docs/DESCOBERTAS_RUNTIME_961004.md) reúne todas as medições de runtime (campos de lutador/objeto, projéteis, câmera, RNG, widescreen e armadilhas de teste).

> **Status (2026-12-09):** specs `016` a `019` criadas em `specs/`. Implementado sem validação por compilação nesta máquina: header `xmvsf_ram_map.hpp` e BUG-01 (validados com build e `xmvsf_core_hal_tests`). **Pendente de validação no Linux:** `ctest` completo (o `xmvsf_launcher_tests` falha no Windows por caminho Linux), `xmvsf_rollback_bench`, e todos os itens P1, P2 e P3, que estão só como especificação. O rótulo `Euro 961004` (BUG-08) **foi renomeado** em código, launcher, README, packaging e constituição.

### Verificação na ROM Euro 961004 (`tools/verify_rom_addresses.py`, 2026-12-09)

Executado com a ROM local do usuário (`xmvsf_extract` em pasta temporária). Resultado: `OK=4`, `FAIL=2`, `INFO=20`.

- **BUG-06 — `FAIL`:** o vetor de Level 2 IRQ (`0x000068`) aponta para `0x000538`, não para `0x00069A`. A premissa do hook em `0x001618` não foi confirmada e não deve ser implementada sem nova análise.
- **BUG-02 — `FAIL`:** o primeiro ponteiro da tabela de câmera (`0x01E7EC`) lê `0x00000000`. O endereço da tabela não bate na 961004.
- **OK:** `sub.w d5,0x210(a6)` em `0x0155A2` e `0x015B6A` (ponto de dano para o hook anti-KO); primeiro ponteiro da tabela de pushbox (`0x08B022`) aponta para dentro da ROM; `divs` em `0x001614`.
- **INFO (conferir manualmente):** tabelas de geometria (`0x356000`), animações (`0x08A918`), hooks de culling/wall/câmera/timer/frame-data/estágio/personagem/EEPROM/título, paleta `0x1145A8` e música Z80 `0x9006`. Como a análise ainda não confirmou esses bytes, eles continuam bloqueados.
- **BUG-08:** o `manifest.json` agora grava `Euro 961004` (corrigido).

Os itens BUG-02, BUG-03, BUG-04, BUG-06 e as seções 5 e 6 continuam bloqueados até que cada endereço seja confirmado com `--find` ou por runtime.

#### Verificação em runtime na 961004 (2026-12-09)

Sonda temporária (fora do repositório) que roda a ROM 961004 com inputs scriptados e lê a Work RAM por frame. Entrada: moeda no frame 500, Start em 540, seleção de P1 concluída (`0xFF5180=7`), partida ativa (`0xFF5000=8`) a partir de ~frame 1600.

| Item | Resultado | Evidência |
| :--- | :--- | :--- |
| **BUG-02: polaridade de `+0x4B`** | **Confirmado.** `bit0 = 1` significa direita e `0` esquerda. | Com P1 à esquerda de P2 (`x` 257 < 471), `+0x4B=01` e `+0xA3=01`. Depois da troca de lado (`x` 166 > 114), `+0x4B=00` e `+0xA3=00`. `+0xA3` acompanha `bit0` de `+0x4B` nos dois lados. |
| **BUG-02: `+0x100` / `+0x148`** | **Não confirmado.** | `+0x100` ficou `0x00` em todas as amostras. `+0x148` ficou `0x00` quase sempre, exceto um `0x08` em `+0x149` do P2 em ~1534. Não dá para afirmar que essas posições sejam o estado de hit. |
| **BUG-04: `+0xA0` não é só ataque** | **Confirmado.** | `0x02` ao andar, `0x0A`/`0x0C` agachado, `0x22`, `0x28` ataque, `0x2A`, `0x36` hit/reeling, `0x00` parado. |
| **BUG-04: `+0x64` (fase de ataque)** | **Confirmado.** | `0x80` durante o golpe (ex.: `A0=0x28` em 1408), `0x40` na recuperação (1516–1528). |
| **BUG-04: `+0x85` (hitstop)** | **Consistente com a análise.** | Fica `0x09` no frame de hit e `0x00` fora dele. |
| **BUG-03: `+0x82` / `+0x83`** | **Gates `!= 0` são consistentes.** | Valores normais são `0x80`. Em alguns frames `+0x83` vai a `0x00` (ex.: `A0=0x22`). |
| **BUG-03: `+0xA4` (PushBox ID)** | **Varia com a ação.** | `0x00` parado, `0x04` durante o movimento e o ataque, `0x06` em outras ações. Só varia, sem confirmar a tabela. |
| **BUG-03: `+0x7C` (throwable)** | Varia | `0x0004` na maioria dos frames e `0x0000` em alguns. |

**Achado importante:** o cenário do `xmvsf_rollback_bench` **não chega à luta**. Ele para na seleção de P1 (`0xFF5180` preso em `5`) e a partida nunca começa. O benchmark de determinismo cobre apenas o boot e a seleção. O teste de rollback em combate real ainda precisa de um script de inputs que complete a seleção (a sequência usada aqui fecha a seleção em ~frame 900).

**Não testado:** BUG-01 (troca de tag muda `+0x220`), porque o cenário não tem tag.

#### Endereços corretos encontrados na 961004 (`--find`)

| Item | Endereço correto (961004) | Evidência |
| :--- | :--- | :--- |
| VBlank (Level 2 IRQ) | handler em **`0x000538`** (não `0x69A`) | Vetor `0x68` = `0x538`. O código em `0x538` faz `MOVE.W ..., 0x8040E0` (troca de banco de sprites) e chama uma sub-rotina, como descrito na análise. |
| Câmera por estágio (BUG-02) | tabela de 5 ponteiros em **`0x002182`** (4 bytes cada): `0xFF51C0, 0xFF51C0, 0xFF52C0, 0xFF5240, 0xFF5340`; índice = `0x30/4` | Lida pelo código em `0x002182` e em `0x01139C`, indexada por `+0x30` (byte offset). Em runtime `+0x30=12` → record `0xFF5240`, X em `0xFF524C` (acompanha os lutadores). `0xFF5124` não é referenciado pela ROM e vale 0. |
| Tabela `0x01E7EC` (BUG-02) | **não** é a tabela de câmera | O código lê `MOVEA.L (0,A0),A0` a partir de `0x1E7EC`, um ponteiro intermediário que vale `0` no primeiro item. A checagem `BUG02-camptr` (ponteiro dentro da ROM) está errada para esta tabela. |
| Pushbox (BUG-03) | tabela em **`0x08B022`** | Referenciada pelo código em `0x01050A` e `0x05CFB4`. |
| Geometria de caixas (BUG-03) | tabela em **`0x356000`** | Referenciada pelo código em `0x04B3D4`, `0x0818A0`, `0x0818BE`, `0x081DF6`, `0x082174`, `0x082EC0`. |
| Animações (BUG-04) | tabela em **`0x08A918`** | Referenciada pelo código em `0x01039C`, `0x0103D4`, `0x01112E`, `0x081DC2`, `0x082E8C`. |
| RNG (BUG-06) | `divs` em `0x001614` confirmado (`81FC 7FED`), sub-rotina em `0x001608` | Rotina curta que termina em `RTS`. Premissa de IRQ no meio ainda não testada em runtime. |

**Dano confirmado:** `sub.w d5,0x210(a6)` em `0x0155A2` e `0x015B6A`. O hook anti-KO pode usar esses endereços.

**Verificador corrigido:** `BUG06-irq2` agora espera `0x538` e `BUG02-camtbl` verifica a tabela de câmera em `0x2182` (visão de código). Na ROM 961004 o relatório dá `OK=6`, `FAIL=0`.

Os endereços acima são **confirmados por referência no código**, mas o valor exato de cada byte da tabela e a semântica (ex.: qual índice de estágio) ainda dependem de runtime.

### Fase P0 — Correções Críticas de Bugs (Imediato)
- [x] Criar `include/xmvsf/hal/xmvsf_ram_map.hpp` centralizando os endereços verificados.
- [x] Corrigir **BUG-01** (`+0x220` / `find_active_fighter_slot`) em `parry_system.cpp`, `training_mode.cpp` e `secret_roster.cpp`.
- [x] Corrigir **BUG-02** em `air_dash.cpp`: polaridade de `+0x4B` (bit0 = direita), hurt em `0x0006` e hitstun em `0x00D5` (commit de correção do air dash, com testes de facing).
- [x] BUG-02, câmera (commit `735b877`): `+0x30` é offset de byte na tabela de ROM `0x2182` (índice `layer/4`), X/Y em `base+0x0C`/`+0x10`. O fallback `0xFF5124` (não referenciado, sempre 0) foi removido; validado em runtime (`layer=12 → 0xFF524C`, tracking dos lutadores).
- [x] Corrigir **BUG-04** (Frame Data `0x64`/`0x85`/`CanAct`) em `training_mode.cpp` (commit `3053d13`).
- [x] Corrigir **BUG-03** em `training_mode.cpp` (commit `0293444`): 2ª attack box (`0x72`, ignorar bit15), 4ª hurtbox (`0x7A`), máscara `0x1FFF`, bit0/bit1 de `0x4B` separados e gates `0x82`/`0x83`.
- [x] BUG-03, projéteis (commit `d401ee6`): enumerados pela registry `0xFFE3D4` (P1) / `0xFFE524` (P2), crescendo para trás e terminada pelo ponteiro do Point (`0xFF4000`/`0xFF4400`). Cada objeto usa o layout de caixas do lutador; a rajada óptica desenha hit/hurtbox (validado: 8 → 17 caixas nos frames do disparo).
- [x] Corrigir **BUG-05** (`kOffHitstop = 0x85`) em `secret_roster.cpp`.
- [ ] Adicionar testes unitários cobrindo todos os cenários acima em `tests/test_core_hal.cpp`.

### Fase P1 — Determinismo de Longa Duração e Infraestrutura de Filmes

> **Status:** BUG-06 **corrigido** (commit `7feb4c8`). Filmes ainda **pendentes** (os do `cps2recomp` são da 961023 e precisam ser regravados). BUG-08 **corrigido**: rótulo e identificadores padronizados para `Euro 961004` em código, docs e constituição.
- [x] Corrigir **BUG-06** (check de IRQ/ciclos após `DIVU`/`DIVS` no recompilador) — commit `7feb4c8`. Validado com `xmvsf_diff` e `xmvsf_rollback_bench`.
- [ ] Implementar leitor `--movie <arquivo.txt>` em `xmvsf_trace`, `xmvsf_diff` e `xmvsf_rollback_bench`.
- [ ] Criar filmes de regressão (`ladder`, `versus`, `corners`, `tag_parry_3v3`) e expandir cobertura de seeds nativos para ~100%.
- [x] Corrigir rótulo `Euro 961004` (`BUG-08`): textos, `revision`, identificadores `xmvsf_euro_961004_specs`/`kXmvsfEuro961004Specs`, launcher, README, packaging e constituição.
- [x] Auditar `addon_ram_` no `SaveState` (commit `6dbc521`: incluída em captura, restauração e checksum, com teste de roundtrip).

### Fase P2 — Widescreen 16:9 Real e Qualidade de Vida

> **Status: parcial.** RF-04 (`512×224`) **feito**; renderer verificado sem colunas pretas e com HUD centralizado por expansão simétrica (estágio 1). `ViewShift`/`FarPlanes`, hooks de culling/câmera e opções de placa seguem **bloqueados** (dependem de `kWideStages`/endereços do `cps2recomp`, não verificados).
- [x] `512×224` no runtime (`--ws-width`) + testes de largura do renderer (commit `6383349`).
- [x] Verificar widescreen 480/512 sem colunas pretas e centralização por expansão simétrica (estágio 1, 400 frames).
- [ ] `ViewShift` + `FarPlanes` (`kWideStages[11]`) + `ThePanel` + Paredes Invisíveis — **bloqueado: confirmar dados por estágio e hooks.**
- [x] `Free Play` (`0xFF5460`) — verificado e implementado (menu, launcher, CLI, INI).
- [ ] `Straight to Title` (`0x075BF2`), `Board Settings` (`0xFFFCF2..FF`, ranges desconhecidos) e `Stage Select (Training)` (`0x00BAEE`/`0xFF5113`) — **bloqueado**: padrões/hooks da 961023 não batem com a 961004.
- [ ] `One Frame Less` experimental — **bloqueado.**

### Fase P3 — Recursos Avançados

> **Status: bloqueado — verificar na 961004.** Tabelas de música (`0x9006`) e paletas (`0x1145A8`) e os CRCs das outras revisões não foram verificados.
- [ ] Extração multi-região (`xmvsfur1`, `xmvsfjr2`, `xmvsfar1`, `xmvsfh`) em `xmvsf_extract`.
- [ ] Suporte a Custom Soundtrack (tabela QSound `0x9006`) e Sound Test.
- [ ] Suporte a Custom Palettes / PalMod (`0x1145A8`).
- [ ] Roteador 4P Co-op / 2v2 Tag Team.

---

### Checklist Obrigatório antes de Cada Commit (conforme `AGENTS.md`)
1. `cmake --build build` com **0 warnings** (`-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`).
2. `ctest --test-dir build --output-on-failure` com **100% de aprovação**.
3. `./build/xmvsf_rollback_bench --assets extracted` validando determinismo 100% bit-exact e rollback de 8 frames `< 16,77 ms` quando houver mudanças em M68k, HAL, PPU, Áudio, Rollback, `SecretRoster`, `ParrySystem`, `TrainingSystem`, `Mvc2TeamSystem` ou `AirDashSystem`.
4. `git status --short` limpo de ROMs, chaves, `extracted/`, `recomp_out/` e `build/`.
5. Commit atômico em Conventional Commits (`fix:`, `feat:`, `refactor:`, `test:`, `docs:`).
