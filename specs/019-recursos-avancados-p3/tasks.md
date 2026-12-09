# Checklist de Tarefas — `019`: Recursos Avançados (P3)

- **Spec:** `specs/019-recursos-avancados-p3/spec.md`
- **Plano:** `specs/019-recursos-avancados-p3/plan.md`
- **Bloqueio:** toda a implementação aguarda a verificação de endereços e CRCs (`docs/VERIFICACAO_ENDERECOS_961004.md`).

---

## Fase 1 — Investigação
- [ ] Confirmar CRCs das revisões `xmvsfur1`, `xmvsfjr2`, `xmvsfar1`, `xmvsfh` (Linux)
- [ ] Confirmar tabela QSound em `0x9006` e paletas em `0x1145A8`

## Fase 2 — Implementação
- [ ] Extração multi-região em `xmvsf_extract`
- [ ] Trilha customizada e Sound Test
- [ ] Paletas customizadas `palettes/<char>.txt`
- [ ] Roteador de 4 controles (2v2 Tag Team e co-op)

## Fase 3 — Testes e Verificação (Linux)
- [ ] `cmake --build build` com **0 warnings**
- [ ] `ctest --test-dir build --output-on-failure`
- [ ] `xmvsf_rollback_bench --assets extracted` no modo 2v2

## Fase 4 — Commit Atômico (Artigo VI)
- [ ] Um commit por requisito, Conventional Commits
