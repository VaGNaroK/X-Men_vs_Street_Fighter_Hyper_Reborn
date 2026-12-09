# Checklist de Tarefas — `016`: Correções Críticas da HAL (P0)

- **Spec:** `specs/016-correcoes-hal-p0/spec.md`
- **Plano:** `specs/016-correcoes-hal-p0/plan.md`

---

## Etapa 0 — Especificação
- [x] Criar `spec.md` a partir do template
- [x] Criar `plan.md` a partir do template
- [x] Criar `tasks.md` a partir do template

## Etapa 2 — BUG-05 (`kOffHitstop` em `secret_roster.cpp`)
- [x] Trocar `kOffHitstop` para `0x0085` e leitura para `read8`
- [x] Atualizar o teste de `test_secret_roster()` para escrever `0xFF4085` (byte)
- [x] Adicionar verificação: hitstop ativo bloqueia o boost de movimento
- [x] Rodar `cmake --build build` com **0 warnings**
- [x] Rodar `ctest --test-dir build --output-on-failure` (`xmvsf_core_hal_tests` passa; `xmvsf_launcher_tests` falha por caminho Linux no Windows, pré-existente e fora desta correção)
- [x] Confirmar que o teste falha com o código antigo (regressão validada)
- [ ] Rodar `./build/xmvsf_rollback_bench --assets extracted` (**bit-exact, < 16.77 ms**)
- [ ] Commit atômico: `fix(secret-roster): lê hitstop como byte em 0x0085`

## Etapa 1 — Mapa centralizado de endereços
- [x] Criar `include/xmvsf/hal/xmvsf_ram_map.hpp`
- [x] Commit: `refactor: centraliza endereços verificados da Work RAM`

## Etapa 3 — BUG-01 (`+0x220` / `find_active_fighter_slot`)
- [x] Usar `ram::point_slot(team)` em `parry_system.cpp`, `training_mode.cpp` e `secret_roster.cpp`
- [x] Corrigir a regeneração da Zero Chun-Li (`partner_slot` inativo por `+0x00`)
- [x] Teste de helpers no cenário de troca (`test_tag_swap_active_slots`)
- [x] Build com 0 warnings e `xmvsf_core_hal_tests` passando
- [x] Commit: `fix(hal): usa slot fixo do ponto após tag-in/KO (BUG-01)`

## Etapa 4 — BUG-02 (polaridade de `+0x4B` em `air_dash.cpp`)

> **Bloqueado: verificar na 961004.** Não iniciar sem o resultado do `tools/verify_rom_addresses.py` e do `--find`.
- [ ] Provar a polaridade de `+0x4B` e `+0xA3` com `xmvsf_diff` / `recomp_out/`
- [ ] Alinhar `kOffFacing`, `kOffHurtState` (`0x0006`) e `kOffHitstun` (`0x00D5`)
- [ ] Usar helper de câmera por estágio
- [ ] Testes de direção forward/back/neutro 8-Way
- [ ] Validação e commit: `fix(air-dash): corrige polaridade de facing e offsets`

## Etapa 5 — BUG-03 e BUG-04 (`training_mode.cpp`)

> **Bloqueado: verificar na 961004.** Não iniciar sem o resultado do `tools/verify_rom_addresses.py` e do `--find`.
- [ ] Hitboxes: gates `0x82`/`0x83`, máscara `0x1FFF`, pushbox `0xA4`, flip e projéteis
- [ ] Frame Data: detecção por `0x64`, congelar com `0x85`, `can_act`
- [ ] Testes e validação
- [ ] Commits separados por bug

## Fase Final — Sincronização
- [ ] Marcar os itens concluídos em `ANALISE_BUGS_E_MELHORIAS.md` (seção 7)

## Fase 4 — Commit Atômico Obrigatório por Modificação (Artigo VI da Constituição)
- [ ] Revisar `git status --short` (confirmar ausência de ROMs, `.key`, `extracted/`, `recomp_out/`, `build/`, `*.png`)
- [ ] `git add` e `git commit` com mensagem Conventional Commits
- [ ] Confirmar `git status --short` limpo
