# Plano Técnico — `NNN`: <Título da Feature>

- **Spec de Referência:** `specs/NNN-<slug>/spec.md`
- **Constituição:** `.specify/memory/constitution.md`

---

## 1. Arquitetura e Fluxo de Dados
Explique onde a feature se encaixa no pipeline por frame (`Input -> pre_frame -> HybridRunner::step_frame -> post_frame -> AudioSystem -> PpuRenderer -> Palette Overrides -> VideoGL -> Present`).

## 2. Arquivos Criados / Modificados
| Arquivo | Ação | Responsabilidade |
|---|---|---|
| `include/xmvsf/...` | Criar / Editar | ... |
| `src/...` | Criar / Editar | ... |
| `tests/test_core_hal.cpp` | Editar | Testes unitários |

## 3. Estruturas de Dados e Snapshot de Rollback
Descreva as structs principais, campos de `Snapshot` POD e integração com `net::FullMachineState`.

## 4. Persistência e Configuração (`OverlayMenu` / `xmvsf_config.ini`)
Descreva novas chaves INI, valores padrão, opções do menu de pausa e flags de CLI (se houver).

## 5. Riscos Técnicos e Mitigações
| Risco | Impacto | Mitigação |
|---|---|---|
| ... | ... | ... |

## 6. Portões de Verificação (Quality Gates)
1. `cmake --build build` → **0 warnings**
2. `ctest --test-dir build --output-on-failure` → **100% PASS**
3. `./build/xmvsf_rollback_bench --assets extracted` → **100% bit-exact, < 16.77 ms**
4. `git status --short` → apenas código/specs limpos, **seguido de commit Git atômico obrigatório em toda modificação** (para facilitar retorno de regressão via `git revert` / `git bisect`).
