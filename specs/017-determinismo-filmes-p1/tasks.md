# Checklist de Tarefas — `017`: Determinismo de Longa Duração e Filmes de Regressão (P1)

- **Spec:** `specs/017-determinismo-filmes-p1/spec.md`
- **Plano:** `specs/017-determinismo-filmes-p1/plan.md`
- **Bloqueio:** BUG-06 e filmes de regressão só depois da verificação na 961004 (`docs/VERIFICACAO_ENDERECOS_961004.md`).

---

## Fase 1 — Investigação e Preparação
- [ ] Confirmar `0x001608`..`0x00161A` e `0x00069A` em `recomp_out/` (Linux)
- [ ] Confirmar layout de `addon_ram_` e `FullMachineState` (`include/xmvsf/net/rollback.hpp`)

## Fase 2 — Implementação
- [ ] BUG-06: ponto de checagem após `divs` em `recompiler.cpp` e `hybrid_runner.cpp`
- [ ] Leitor `--movie` em `include/xmvsf/net/movie.hpp` e `src/net/movie.cpp`
- [ ] Opção `--movie` em `xmvsf_trace`, `xmvsf_diff`, `xmvsf_rollback_bench` e `xmvsf_runtime --headless`
- [ ] Criar `tests/movies/ladder.txt`, `versus.txt`, `corners.txt`, `hyper_reborn_3v3_parry_airdash.txt`
- [ ] BUG-08: `addon_ram_` no `SaveState` e CRC

## Fase 3 — Testes e Verificação (Linux)
- [ ] `cmake --build build` com **0 warnings**
- [ ] `ctest --test-dir build --output-on-failure` (**100% PASS**)
- [ ] `xmvsf_rollback_bench --assets extracted` (**bit-exact, < 16.77 ms**)
- [ ] Paridade nativo vs interpretador em `ladder.txt`

## Fase 4 — Pendências
- [ ] Confirmar a revisão da ROM (`961004` x `961023`) e só então renomear os rótulos

## Fase 5 — Commit Atômico (Artigo VI)
- [ ] Um commit por requisito, Conventional Commits
- [ ] `git status --short` limpo (sem ROMs, `.key`, `extracted/`, `recomp_out/`, `build/`)
