# Checklist de Tarefas — `018`: Widescreen 16:9 e Qualidade de Vida (P2)

- **Spec:** `specs/018-widescreen-qol-p2/spec.md`
- **Plano:** `specs/018-widescreen-qol-p2/plan.md`
- **Bloqueio:** toda a implementação aguarda a verificação na 961004 (`docs/VERIFICACAO_ENDERECOS_961004.md`).

---

## Fase 1 — Investigação
- [x] Renderer: verificado em runtime (961004) que 480/512 não têm colunas pretas no estágio 1 e revelam mais sprites; expansão simétrica centraliza o HUD.
- [ ] Confirmar os hooks de câmera e parede em `recomp_out/` (Linux)
- [ ] Confirmar `0xFF5113`, `0xFF5460` e a troca de banco de sprites `0xFF7A9A`

## Fase 2 — Implementação
- [ ] `ViewShift` + `FarPlanes` (`kWideStages[11]`) no `PpuRenderer` *(bloqueado)*
- [ ] Filtro `ThePanel` para HUD *(bloqueado; expansão simétrica já centraliza — verificado no estágio 1)*
- [ ] Modo "Paredes Invisíveis" como padrão de netplay *(verificado sem colunas pretas em 480/512 no estágio 1; falta os 11 estágios)*
- [ ] Modo "Wide Play" opcional (padrão desligado) *(bloqueado: hooks de ROM)*
- [x] Resolução `512×224` (`--ws-width 480|512`, commit `6383349`) + testes de largura do renderer
- [x] Free Play (`0xFF5460`) no `OverlayMenu`, launcher, CLI (`--free-play`) e INI — verificado na 961004
- [ ] Straight to Title, Board Settings e Stage Select — **bloqueado** (hooks/ranges da 961023 não batem com a 961004)
- [ ] `One Frame Less` experimental

## Fase 3 — Testes e Verificação (Linux)
- [ ] `cmake --build build` com **0 warnings**
- [ ] `ctest --test-dir build --output-on-failure`
- [ ] `xmvsf_rollback_bench --assets extracted`
- [ ] Verificação visual nos 11 estágios com `corners.txt`

## Fase 4 — Commit Atômico (Artigo VI)
- [ ] Um commit por requisito, Conventional Commits
