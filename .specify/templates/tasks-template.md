# Checklist de Tarefas — `NNN`: <Título da Feature>

- **Spec:** `specs/NNN-<slug>/spec.md`
- **Plano:** `specs/NNN-<slug>/plan.md`

---

## Fase 1 — Investigação e Preparação
- [ ] Verificar endereços/registradores CPS-2 em `recomp_out/` (se aplicável)
- [ ] Confirmar contratos com `MemoryBus`, `PpuRenderer`, `AudioSystem` e `FullMachineState`

## Fase 2 — Implementação Core
- [ ] Criar/atualizar headers em `include/xmvsf/...`
- [ ] Implementar lógica em `src/...` e registrar no `CMakeLists.txt`
- [ ] Integrar no loop nativo em `src/runtime/main.cpp`
- [ ] Integrar no `OverlayMenu`, `RuntimeConfig` (`xmvsf_config.ini`) e `FullMachineState`

## Fase 3 — Testes e Verificação
- [ ] Adicionar testes unitários em `tests/test_core_hal.cpp`
- [ ] Rodar `cmake --build build` e confirmar **0 warnings**
- [ ] Rodar `ctest --test-dir build --output-on-failure` (**100% PASS**)
- [ ] Rodar `./build/xmvsf_rollback_bench --assets extracted` (**bit-exact, < 16.77 ms**)
- [ ] Remover arquivos temporários (`/tmp/...`)

## Fase 4 — Commit Atômico Obrigatório por Modificação (Artigo VI da Constituição)
- [ ] **Regra de Regressão:** fazer commit isolado a cada modificação validada (nunca acumular alterações diferentes sem commit), garantindo retorno rápido com `git revert` / `git bisect`
- [ ] Revisar `git status --short` (confirmar ausência de ROMs, `.key`, `extracted/`, `recomp_out/`, `build/`, `*.png`)
- [ ] Executar `git add` e `git commit` com mensagem Conventional Commits clara
- [ ] Confirmar `git status --short` limpo
