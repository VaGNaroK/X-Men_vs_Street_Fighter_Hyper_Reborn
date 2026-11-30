# Plano Técnico — `009`: Trace determinístico da máquina

## Arquitetura
- Nova lib estática `cps2_debug` (`include/xmvsf/debug/machine_trace.hpp`, `src/debug/machine_trace.cpp`), registrada em `CMakeLists.txt` com `xmvsf_set_warnings`.
- `MachineTrace` singleton com ring buffer fixo de `TraceRecord` POD (72 B), índice atômico de escrita, `flush()` com `std::ofstream` sob mutex e filtros por nível/categoria/janela de frames.
- Helpers `inline` no header constroem registros a partir de **valores primitivos** — a lib não chama `MemoryBus`/`M68kContext`, evitando dependência circular (`cps2_hal` → `cps2_debug` → `cps2_hal`).
- `cps2_hal`, `cps2_m68k` e `xmvsf_runtime` chamam `machine_trace().write(...)` diretamente.

## Formato de registro (`TraceRecord`, 72 bytes)
```
u8 kind; u8 flags; u16 pad; u64 frame; u64 v[8];
```
Layouts documentados no header por `TraceKind`: `Frame`, `Dispatch`, `Fighter`, `Team`, `Hook`, `Sprite`, `Damage`, `Input`, `Stall`.

## Instrumentação (T3/T4)
- `src/runtime/main.cpp`: `FRAME` (input bruto/efetivo, CRC, ciclos, native/fallback, game_mode/round_state/team_mode) e `INPUT`.
- `src/m68k/cpu_context.cpp`: `DISPATCH` antes/depois de `dispatch_indirect()` com registradores e ciclos; `HOOK` + `SPRITE` em `run_mvc2_partner2_pass()`; watchdog com ring local dos últimos PCs → `STALL`.
- `src/hal/mvc2_team_system.cpp`: `TEAM_STATE` e `FIGHTER_SLOT` em `pre_frame`, `post_frame`, trigger do Hyper, spawn e update; `DAMAGE` no refund 0.45x.

## Watchdog (T5)
- `trace().watchdog_cycles()` (default 500000) e `trace().should_stall(cycles)`; ao disparar, grava `STALL` com os últimos 8 PCs e força `yield_requested = true` apenas se o trace estiver ativo (diagnóstico, nunca em produção).

## CLI e visualizador (T6)
- Runtime: `--trace <path>`, `--trace-level 0..3`, `--trace-filter <mask>`, `--trace-frames A:B`, `--trace-flush-every N`, `--trace-text`, `--trace-watchdog-cycles N`.
- `src/tools/trace_view_main.cpp` → executável `xmvsf_trace_view`: `--frame N`, `--filter`, `--slots`, `--stalls`, `--csv`.

## Fases
1. **T1** spec/plan/tasks (este documento).
2. **T2** núcleo do trace + CMake.
3. **T3** instrumentação FRAME/DISPATCH/FIGHTER/TEAM/INPUT.
4. **T4** sondas SPRITE/DAMAGE/HOOK.
5. **T5** watchdog STALL.
6. **T6** CLI + visualizador.
7. **T7** testes, build/ctest/bench, commit.
