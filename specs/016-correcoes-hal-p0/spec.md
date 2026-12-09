# Spec `016`: Correções Críticas da HAL (P0 — Análise de Bugs)

- **Status:** `Draft`
- **Criado em:** `2026-12-09`
- **Constituição Aplicável:** `.specify/memory/constitution.md`
- **Origem:** `ANALISE_BUGS_E_MELHORIAS.md` (Fase P0)
- **Bloqueios (verificar na 961004):** RF-02 (BUG-02), RF-03 e RF-04 (BUG-03/04). Endereços de ROM vieram do `cps2recomp` (revisão 961023). Ver `docs/VERIFICACAO_ENDERECOS_961004.md`. RF-01 e RF-05 já estão implementados (ver `edb3deb` e `ce36b17`), mas a premissa do BUG-01 também deve ser confirmada na 961004.

---

## 1. Objetivo e Motivação
A análise da `v0.1.0-alpha.3` identificou bugs na camada HAL que afetam diretamente a experiência do jogador: Parry, Modo Treino e Secret Roster deixam de funcionar depois de um Tag-In ou KO; o Air Dash pode executar para o lado errado; o visualizador de hitboxes e o Frame Data do Treino mostram dados incorretos. Esta spec agrupa as correções P0 para que cada uma seja commitada isoladamente, com teste de regressão.

## 2. Requisitos Funcionais (User Stories & Critérios de Aceitação)
- **RF-01 (BUG-01):** Como jogador, quero que Parry, Treino anti-KO e Secret Boost continuem valendo depois de trocar de personagem, para que os sistemas não sejam desligados pela troca de pick.
  - **Critério de Aceitação:** com `FF4000+0x220 = 1` e `FF4800+0x220 = 0`, o slot ativo continua sendo o ponto (`0xFF4000`/`0xFF4400`), não o parceiro.
- **RF-02 (BUG-02):** Como jogador, quero que o Air Dash 8-Way vá para a direção que estou segurando.
  - **Critério de Aceitação:** neutro/forward/back geram direção correta; dash cancela em hitstun/hurt com os offsets corretos.
- **RF-03 (BUG-03):** Como treinador, quero que o visualizador de hitboxes mostre apenas caixas ativas.
  - **Critério de Aceitação:** gates `0x82` (CanHit) e `0x83` (CanBeHit) respeitados; 2ª attack box, 4ª hurtbox e throw range exibidos; máscara `0x1FFF`.
- **RF-04 (BUG-04):** Como treinador, quero que o Frame Data meça apenas ataques reais e pause durante hitstop.
  - **Critério de Aceitação:** andar, pular, agachar ou defender não disparam medição; contadores congelam com `0x85 != 0`.
- **RF-05 (BUG-05):** Como jogador, quero que o boost do Shadow e da Zero Chun-Li respeite o hitstop real.
  - **Critério de Aceitação:** o boost não aplica com `byte 0x0085 != 0`.

## 3. Contratos de Hardware CPS-2 / Memória M68k
Endereços listados na análise (`ANALISE_BUGS_E_MELHORIAS.md`, seção 4). Antes de qualquer alteração de comportamento, cada endereço deve ser confirmado em `recomp_out/` ou `xmvsf_diff` (Artigo IV).

| Endereço / Offset | Tipo | Descrição Verificada |
|---|---|---|
| `0xFF4000`/`0xFF4400` + `0x0220` | `u8` | Índice do pick (`0`/`1`) trocado junto com a struct — **não** indica fora de tela |
| `0xFF4000`/`0xFF4400` + `0x0085` | `u8` | Timer de hitstop (freeze) |
| `0xFF4000`/`0xFF4400` + `0x004E` | `u16` | Não é o hitstop (usado indevidamente por `secret_roster.cpp` até agora) |
| `0xFF4000`/`0xFF4400` + `0x00A3` | `u8` | Facing (`1` = direita) segundo `parry_system.cpp` / `mvc2_team_system.cpp` |
| `0xFF4000`/`0xFF4400` + `0x004B` | `u8` | Flip/facing usado por `air_dash.cpp` — **polaridade divergente, a confirmar** |
| `0xFF4000`/`0xFF4400` + `0x0006` | `u16` | Controle (`0` = próprio) |
| `0xFF4000`/`0xFF4400` + `0x00D5` | `u8` | Hitstun |
| `0xFF4000`/`0xFF4400` + `0x0082` / `0x0083` | `u8` | `kCanHit` / `kCanBeHit` |
| `0xFF4000`/`0xFF4400` + `0x0064` | `u8` | `kAttackPhase` (`0x80` ataque, `0x40` recovery) |
| `0xFF4000`/`0xFF4400` + `0x00A4` | `u8` | PushBox ID (tabela ROM `0x08B022`) |

## 4. Requisitos Não-Funcionais e Invariantes
- **Build:** 0 warnings sob `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`.
- **Determinismo / Rollback:** as correções alteram lógica que já faz parte do `FullMachineState` (`SecretRoster`, `ParrySystem`, `AirDashSystem`, `TrainingSystem`). Não é esperado novo campo de snapshot; qualquer mudança de layout deve atualizar `compute_full_state_crc32()`. Rollback de 8 frames deve ficar `< 16.77 ms`.
- **Modo Arcade Puro:** cada feature continua desligável pelo Menu de Pausa / `xmvsf_config.ini` (`secret_roster`, `secret_boost`, `sf3 parry`, `air dash off`). Com features extras desligadas, o comportamento Arcade não muda.
- **Segurança Legal:** nenhum asset da Capcom no código ou no Git.
- **Controle de Regressão (Commit Atômico):** um commit por bug, validado com build e testes antes do commit.

## 5. Fora de Escopo (Non-Goals)
- Refatoração ampla para `xmvsf_ram_map.hpp` (Etapa 1 do plano; não é pré-requisito para o BUG-05).
- BUG-06 (RNG/`divs`), BUG-07 (widescreen), BUG-08 (rótulo `961004`, `addon_ram_`) — ficam para as fases P1/P2.
- Hooks no `M68kContext` e filmes de regressão (Fases P1/P3).

## 6. Estratégia de Verificação
- Testes unitários em `tests/test_core_hal.cpp` (`ctest --test-dir build --output-on-failure`) para cada bug.
- Verificação diferencial em `xmvsf_diff` para a polaridade de `+0x4B` e `+0xA3` (BUG-02).
- `./build/xmvsf_rollback_bench --assets extracted` para as correções em `SecretRoster`, `ParrySystem` e `AirDashSystem`.
- **Commit Git atômico obrigatório** a cada modificação validada.
