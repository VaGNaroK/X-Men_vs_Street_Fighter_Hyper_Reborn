# Checklist de Tarefas — `011`: Training Mode Pro

- [ ] **Fase 1**: Criar Spec `011` + implementar `Input History` (10 linhas P1 com setas 8-vias, badges coloridos e duração) + commit atômico.
- [ ] **Fase 2**: Implementar `Frame Data HUD` ao vivo (`Startup`, `Active`, `Frame Advantage`) + commit atômico.
- [ ] **Fase 3**: Auditar caixas CPS-2 em `recomp_out/` (`sub_07C600` / `$68` / `$70..$7C`) e implementar `Hitbox / Hurtbox / Pushbox Viewer` + commit atômico.
- [ ] **Fase 4**: Implementar `P2 Dummy Record / Playback / Loop` (`F9` / `F10`, até 600 frames) + commit atômico.
- [ ] **Fase 5**: Adicionar toggles no `OverlayMenu` / `xmvsf_config.ini`, testes unitários em `tests/test_core_hal.cpp`, validação final (`build`, `ctest`, `xmvsf_rollback_bench`) + commit atômico.
