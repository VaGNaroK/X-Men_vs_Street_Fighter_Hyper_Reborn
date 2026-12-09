# Checklist de Tarefas — `018`: Widescreen 16:9 e Qualidade de Vida (P2)

- **Spec:** `specs/018-widescreen-qol-p2/spec.md`
- **Plano:** `specs/018-widescreen-qol-p2/plan.md`
- **Bloqueio:** toda a implementação aguarda a verificação na 961004 (`docs/VERIFICACAO_ENDERECOS_961004.md`).

---

## Fase 1 — Investigação
- [ ] Confirmar os hooks de câmera e parede em `recomp_out/` (Linux)
- [ ] Confirmar `0xFF5113`, `0xFF5460` e a troca de banco de sprites `0xFF7A9A`

## Fase 2 — Implementação
- [ ] `ViewShift` + `FarPlanes` (`kWideStages[11]`) no `PpuRenderer`
- [ ] Filtro `ThePanel` para HUD
- [ ] Modo "Paredes Invisíveis" como padrão de netplay
- [ ] Modo "Wide Play" opcional (padrão desligado)
- [ ] Resolução `512×224`
- [ ] Free Play, Straight to Title, Board Settings e Stage Select no `OverlayMenu` e no launcher
- [ ] `One Frame Less` experimental

## Fase 3 — Testes e Verificação (Linux)
- [ ] `cmake --build build` com **0 warnings**
- [ ] `ctest --test-dir build --output-on-failure`
- [ ] `xmvsf_rollback_bench --assets extracted`
- [ ] Verificação visual nos 11 estágios com `corners.txt`

## Fase 4 — Commit Atômico (Artigo VI)
- [ ] Um commit por requisito, Conventional Commits
