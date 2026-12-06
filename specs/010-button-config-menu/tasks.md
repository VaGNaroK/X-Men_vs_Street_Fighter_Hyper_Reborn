# Checklist de Tarefas — `010`: Configuração de Botões no Menu de Pausa

- [ ] **Fase 1**: Criar Spec `010` + implementar `PadControl`, `GameButtonAction`, `GamepadButtonMap` e captura de borda em `InputManager` + commit atômico.
- [ ] **Fase 2**: Persistir `pad_maps[2]` em `RuntimeConfig` (`load_runtime_config` / `save_runtime_config`) + commit atômico.
- [ ] **Fase 3**: Implementar sub-tela interativa `BUTTON CONFIG` no `OverlayMenu` + integrar em `src/runtime/main.cpp` + commit atômico.
- [ ] **Fase 4**: Adicionar testes unitários em `tests/test_core_hal.cpp`, validar build (0 warnings), `ctest` (100%), `xmvsf_rollback_bench` (bit-exact < 16.77 ms) + commit atômico.
