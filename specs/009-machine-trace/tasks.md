# Checklist de Tarefas — `009`: Trace determinístico da máquina

- **Spec:** `specs/009-machine-trace/spec.md`
- **Plano:** `specs/009-machine-trace/plan.md`

---

## Fase 1 — Investigação e Preparação
- [x] Verificar endereços/registradores CPS-2 em `recomp_out/` (`$4`, `$A0`, `$D6`, `$259`, `$8C`, `$85`, `$68`, tabelas `0x08A918`/`0x08A9D6`)
- [x] Confirmar contratos com `MemoryBus`, `M68kContext`, `Mvc2TeamSystem` e `FullMachineState` (trace não entra no CRC)

## Fase 2 — Implementação Core
- [x] Criar `include/xmvsf/debug/machine_trace.hpp` e `src/debug/machine_trace.cpp` (ring POD, filtros, flush)
- [x] Registrar lib `cps2_debug` no `CMakeLists.txt` com warnings
- [x] Instrumentar `FRAME`/`INPUT` no loop de `src/runtime/main.cpp`
- [x] Instrumentar `DISPATCH`/`HOOK`/`SPRITE`/`STALL` em `src/m68k/cpu_context.cpp`
- [x] Instrumentar `FIGHTER_SLOT`/`TEAM_STATE`/`DAMAGE` em `src/hal/mvc2_team_system.cpp`
- [x] Implementar watchdog com ring dos últimos PCs
- [x] CLI `--trace*` no runtime e executável `xmvsf_trace_view`

## Fase 3 — Testes e Verificação
- [x] Adicionar testes unitários (`tests/test_machine_trace.cpp`) — ring wrap, flush/leitura de disco, filtros, CRC inalterado, watchdog
- [x] Rodar `cmake --build build` e confirmar **0 warnings**
- [x] Rodar `ctest --test-dir build --output-on-failure` (**100% PASS**)
- [x] Rodar `./build/xmvsf_rollback_bench --assets extracted` (**bit-exact, 12.08 ms < 16.77 ms**)
- [x] Gerar trace headless de reprodução e validar com `xmvsf_trace_view` (639414 registros em 8 s; FRAME/INPUT/DISP/HOOK/SPRITE/STALL decodificados)
- [x] **Bug caçado com o trace**: sessão real detectou Hyper triplo no frame 2260 (`parts=3`, `p2=1`) com 3º lutador em `$FE0000` com **HP=0** e parceiro em `$FF4800` com **`$52=0`**. Causa: o clear `$A0..$21F` em `spawn_team_hyper_fighter()` zerava o HP do parceiro antigo **antes** de copiá-lo para o membro, e um membro com `$52=0` gerava sprites inválidas. Corrigido (ordem de preservação + reparo determinístico do `$52`) e coberto por teste de regressão.

## Fase 4 — Commit Obrigatório (Artigo VI da Constituição)
- [x] Revisar `git status --short` (ausência de ROMs, `.key`, `extracted/`, `recomp_out/`, `build/`, `*.png`, `*.bin` de trace)
- [x] Executar `git add` e `git commit` Conventional Commits
- [x] Confirmar `git status --short` limpo
