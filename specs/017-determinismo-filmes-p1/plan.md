# Plano Técnico — `017`: Determinismo de Longa Duração e Filmes de Regressão (P1)

- **Spec de Referência:** `specs/017-determinismo-filmes-p1/spec.md`
- **Constituição:** `.specify/memory/constitution.md`

---

## 1. Arquitetura e Fluxo de Dados
Os filmes alimentam o `FrameInput` no início de cada frame, antes de `HybridRunner::step_frame`:
`movie reader -> FrameInput -> pre_frame -> HybridRunner::step_frame -> post_frame -> ...`.
O ponto de checagem de IRQ (BUG-06) fica dentro do recompilador, depois do `divs` em `0x001614`.

## 2. Arquivos Criados / Modificados

| Arquivo | Ação | Responsabilidade |
|---|---|---|
| `src/m68k/recompiler.cpp` | Editar | BUG-06: ponto de checagem após `divs` (`0x001618`) |
| `src/m68k/hybrid_runner.cpp` | Editar | Mesmo ponto no caminho do interpretador, para paridade |
| `include/xmvsf/net/movie.hpp` | Criar | Leitor de filme `frame p1 p2 [p3 p4]` |
| `src/net/movie.cpp` | Criar | Implementação do leitor |
| `src/tools/trace_main.cpp`, `src/tools/diff_main.cpp`, `src/tools/rollback_bench_main.cpp` | Editar | Opção `--movie` |
| `src/runtime/main.cpp` | Editar | `--movie` com `--headless` |
| `tests/movies/*.txt` | Criar | Filmes de regressão (apenas inputs) |
| `CMakeLists.txt` | Editar | Registrar `movie.cpp` na lib `cps2_net` |
| `include/xmvsf/net/rollback.hpp`, `src/net/rollback.cpp` | Editar (BUG-08 `addon_ram_`) | Snapshot de `addon_ram_` |
| `src/hal/memory_bus.cpp` | Editar (BUG-08) | Serialização de `addon_ram_` |
| `tests/test_core_hal.cpp` | Editar | Teste do parser de filme e do snapshot de `addon_ram_` |

## 3. Estruturas de Dados e Snapshot de Rollback
- `MovieFrame { u32 frame; u16 p1; u16 p2; u16 p3; u16 p4; }` — POD, sem estado de simulação.
- `addon_ram_` (`0x660000..0x663FFF`, 16 KB) entra em `FullMachineState` como blob determinístico, e `compute_full_state_crc32()` inclui esse blob.
- Mudança de layout invalida snapshots antigos. Isso deve ser documentado no commit.

## 4. Persistência e Configuração (`OverlayMenu` / `xmvsf_config.ini`)
Nenhuma chave nova. `--movie` é um flag de CLI.

## 5. Riscos Técnicos e Mitigações

| Risco | Impacto | Mitigação |
|---|---|---|
| Ponto de IRQ muda o timing do VBlank | Dessincronia em todos os filmes | Validar com `ladder.txt` nativo vs interpretador antes de aceitar |
| `addon_ram_` no snapshot aumenta o custo do rollback | Estoura o orçamento de 16.77 ms | Medir com `xmvsf_rollback_bench` |
| Mudança de layout quebra snapshots salvos | Estados antigos inválidos | Versionar o snapshot ou documentar a quebra |
| Filmes com dados da ROM | Violação clean-room | Filmes contêm só inputs; revisar no `git status` |

## 6. Portões de Verificação (Quality Gates)
1. `cmake --build build` → **0 warnings**
2. `ctest --test-dir build --output-on-failure` → **100% PASS**
3. `./build/xmvsf_rollback_bench --assets extracted --movie tests/movies/hyper_reborn_3v3_parry_airdash.txt` → **0 divergências**, **< 16.77 ms**
4. `git status --short` → apenas código, specs e filmes; **commit atômico**.
