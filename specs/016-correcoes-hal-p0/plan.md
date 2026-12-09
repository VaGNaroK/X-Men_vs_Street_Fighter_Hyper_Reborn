# Plano Técnico — `016`: Correções Críticas da HAL (P0)

- **Spec de Referência:** `specs/016-correcoes-hal-p0/spec.md`
- **Constituição:** `.specify/memory/constitution.md`

---

## 1. Arquitetura e Fluxo de Dados
As correções ficam em módulos que rodam no pipeline por frame da HAL:
`Input -> pre_frame -> HybridRunner::step_frame -> post_frame -> AudioSystem -> PpuRenderer -> Palette Overrides -> VideoGL -> Present`.

- `SecretRoster::post_frame` (BUG-05): aplica o boost de movimento e de animação do Shadow e da Zero Chun-Li, ao ler o hitstop.
- `ParrySystem`, `TrainingSystem` e `SecretRoster` (BUG-01): hoje cada um chama `find_active_fighter_slot()` localmente. A correção troca por slot fixo (`team & 1`).
- `AirDashSystem` (BUG-02): leitura de direção, hurt e hitstun.
- `TrainingSystem` (BUG-03 e BUG-04): coleta de hitboxes e Frame Data.

## 2. Arquivos Criados / Modificados

| Arquivo | Ação | Responsabilidade |
|---|---|---|
| `src/hal/secret_roster.cpp` | Editar | BUG-05: `kOffHitstop = 0x0085` lido como `u8` |
| `tests/test_core_hal.cpp` | Editar | Teste de hitstop (byte `0x85`) no `test_secret_roster()` |
| `specs/016-correcoes-hal-p0/spec.md` | Criar | Especificação |
| `specs/016-correcoes-hal-p0/plan.md` | Criar | Este plano |
| `specs/016-correcoes-hal-p0/tasks.md` | Criar | Checklist de execução |
| `src/hal/parry_system.cpp`, `src/hal/training_mode.cpp` | Editar (P0 etapa 3) | BUG-01 |
| `src/hal/air_dash.cpp` | Editar (P0 etapa 4) | BUG-02 |
| `src/hal/training_mode.cpp` | Editar (P0 etapa 5) | BUG-03 e BUG-04 |
| `include/xmvsf/hal/xmvsf_ram_map.hpp` | Criar (P0 etapa 1) | Mapa centralizado de endereços |

## 3. Estruturas de Dados e Snapshot de Rollback
Nenhuma struct nova na Etapa 2 (BUG-05). A correção só troca a leitura de memória. O estado persistido por `SecretRoster::capture()` não muda, então `FullMachineState` e o CRC-32 não precisam ser alterados nesta etapa.

Nas etapas seguintes, qualquer campo novo de estado (por exemplo, contadores de Frame Data) deve entrar em `FullMachineState`.

## 4. Persistência e Configuração (`OverlayMenu` / `xmvsf_config.ini`)
Nenhuma chave nova. As features continuam controladas pelas opções existentes.

## 5. Riscos Técnicos e Mitigações

| Risco | Impacto | Mitigação |
|---|---|---|
| Mudar `kOffHitstop` altera o timing do boost do Shadow e da Zero Chun-Li | Diferença de velocidade em combate | Teste unitário que verifica o bloqueio com `0x85 != 0` e o boost sem hitstop |
| `0x0085` ser lido como byte afeta a comparação `!= 0u` | Warning de conversão | Usar `const u8` e comparar com `0u` |
| Polaridade de `+0x4B` e `+0xA3` divergem | Air Dash na direção errada | Provar com `xmvsf_diff` antes da Etapa 4; não alterar sem evidência |
| Rollback de determinismo muda | Dessincronia em netplay | Rodar `xmvsf_rollback_bench` (requer `extracted/` e `recomp_out/`) |

## 6. Portões de Verificação (Quality Gates)
1. `cmake --build build` → **0 warnings**
2. `ctest --test-dir build --output-on-failure` → **100% PASS**
3. `./build/xmvsf_rollback_bench --assets extracted` → **100% bit-exact, < 16.77 ms** (quando a etapa tocar `SecretRoster`, `ParrySystem`, `AirDashSystem`, `TrainingSystem`)
4. `git status --short` → apenas código e specs, **seguido de commit atômico**.

## 7. Ordem de Execução
1. **Etapa 0:** spec, plano e tarefas (commit `docs:`).
2. **Etapa 2 (BUG-05):** correção + teste (commit `fix(secret-roster):`).
3. Etapa 1 (mapa de endereços), depois Etapas 3, 4 e 5 — cada uma em commit próprio e com validação.
