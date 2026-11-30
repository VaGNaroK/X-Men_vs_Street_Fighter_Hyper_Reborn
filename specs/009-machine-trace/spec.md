# Spec `009`: Trace determinístico em tempo real da máquina

- **Status:** `Approved`
- **Criado em:** `2026-11-30`
- **Constituição Aplicável:** `.specify/memory/constitution.md`

---

## 1. Objetivo e Motivação
Depurar falhas que só aparecem em partida real (Team Hyper mostrando só 2 lutadores, sprites bugadas no 2º lutador, Sabretooth preso andando para frente, loops de hit infinito) exige observar o estado da máquina **frame a frame**, sem alterar a simulação. Hoje só existem contadores agregados (`HybridStats`, `RollbackStats`) e screenshots pontuais; não há trilha de decisão.

## 2. Requisitos Funcionais
- **RF-01:** Como desenvolvedor, quero ligar um trace binário via CLI para que cada frame registre input, CRC, ciclos e contadores nativos/fallback.
  - **Critério:** `--trace <arquivo>` produz registros `FRAME` legíveis por `xmvsf_trace_view`.
- **RF-02:** Como desenvolvedor, quero registrar cada `dispatch_indirect` com PC, registradores e ciclos gastos para identificar rotinas em loop.
  - **Critério:** nível 2 emite `DISPATCH`; watchdog emite `STALL` com os últimos PCs quando uma chamada excede o limite.
- **RF-03:** Como desenvolvedor, quero observar os campos dos 4 slots de hardware e dos 2 slots virtuais (`0xFE0000`, `0xFE0400`) a cada transição do Team Hyper.
  - **Critério:** registros `FIGHTER_SLOT` e `TEAM_STATE` contêm `$4/$6/$8/$A0/$A1/$D6/$259/$106`, posição, HP, `$8C`, `$85`, `$48/$4A` e `participants/p2_mask/flash/exit`.
- **RF-04:** Como desenvolvedor, quero saber quantas sprites foram submetidas por slot e com que ponteiro de animação.
  - **Critério:** registros `SPRITE_SUBMIT` no draw do Partner 2 (`sub_004058`/`sub_003F4E`).
- **RF-05:** Como desenvolvedor, quero filtrar por nível, janela de frames e categoria para controlar volume.
  - **Critério:** `--trace-level`, `--trace-frames A:B`, `--trace-filter`.
- **RF-06:** Como desenvolvedor, quero um visualizador offline.
  - **Critério:** `xmvsf_trace_view <arquivo> --frame N --filter ... --stalls` imprime texto/CSV.

## 3. Contratos de Hardware CPS-2 / Memória M68k (verificados em `recomp_out/`)

| Endereço / Registrador | Tipo | Descrição Verificada |
|---|---|---|
| `0xFF4000/4400/4800/4C00` | structs | 4 slots de lutador Capcom (`A5=0xFF8000`, `-$4000/-$3C00/-$3800/-$3400(A5)`) |
| `0xFE0000`, `0xFE0400` | structs | slots virtuais P1/P2 Partner 2 (2 KB, `MemoryBus::ext_fighter_ram_`) |
| `$4`, `$6`, `$8` | `u16` | state machine do lutador; jump table `0x00C0E4` (`$4=2` → `RTS` em `0x00E46A`) |
| `$A0`, `$A1` | `u8` | ação atual/anterior; `$2A` = especial/Hyper |
| `$D6`, `$4D`, `$4C` | `u8` | ID e variantes do especial (tabela `0x011EDE`) |
| `$259` | `u8` | `6`=VarCounter/Assist, `0x0C`=VarCombo Hyper |
| `$106` | `u8` | invulnerabilidade de startup |
| `$8C`, `$85`, `$68` | `u32`/`u8`/`u32` | ponteiro de animação, índice de frame, tabela de hitbox (`sub_010380`) |
| `$48`, `$4A`, `$228` | `u8`/`u8`/`u32` | paleta OBJ e ponteiro CRAM (`sub_0100E2`) |
| `0x08A918`, `0x08A9D6` | ROM | tabelas de frames de animação e hitbox por `$52` |

## 4. Requisitos Não-Funcionais e Invariantes
- **Build:** 0 warnings sob `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`.
- **Determinismo:** o trace é **somente leitura**; nenhuma escrita em `MemoryBus`, `M68kContext` ou subsistemas. CRC de `FullMachineState` idêntico com trace on/off (teste de regressão).
- **Overhead:** < 5% no nível 1; ring buffer POD sem I/O no hot path; flush assíncrono/periódico.
- **Modo Arcade Puro:** trace desligado por default; `--trace` é a única forma de ativar.
- **Segurança Legal:** nenhum asset proprietário é escrito no trace; apenas valores numéricos de estado.

## 5. Fora de Escopo (Non-Goals)
- Não corrigir os bugs observados (esta spec só instrumenta).
- Não gravar ROM, VRAM bruta ou áudio no trace.
- Não alterar `FullMachineState` / `compute_full_state_crc32()`.

## 6. Estratégia de Verificação
- Testes unitários: ring wrap, encode/decode de registros, filtros, CRC inalterado, watchdog.
- `cmake --build build`, `ctest --test-dir build --output-on-failure`, `xmvsf_rollback_bench --assets extracted`.
- Repro headless com `xmvsf_trace --input`/`--shot` e inspeção via `xmvsf_trace_view`.
- **Commit Git obrigatório** ao final.
