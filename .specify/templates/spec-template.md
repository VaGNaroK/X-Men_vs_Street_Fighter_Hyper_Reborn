# Spec `NNN`: <Título da Feature>

- **Status:** `Draft` | `Approved` | `Implemented`
- **Criado em:** `YYYY-MM-DD`
- **Constituição Aplicável:** `.specify/memory/constitution.md`

---

## 1. Objetivo e Motivação
Descreva o problema ou oportunidade do ponto de vista do jogador e da engenharia do port nativo CPS-2.

## 2. Requisitos Funcionais (User Stories & Critérios de Aceitação)
- **RF-01:** Como jogador, quero ... para que ...
  - **Critério de Aceitação:** ...
- **RF-02:** ...

## 3. Contratos de Hardware CPS-2 / Memória M68k (se aplicável)
Liste apenas endereços e registradores verificados em `recomp_out/` ou `xmvsf_diff`:

| Endereço / Registrador | Tipo | Descrição Verificada |
|---|---|---|
| `0xFFxxxx` | `u8`/`u16`/`u32` | ... |

## 4. Requisitos Não-Funcionais e Invariantes
- **Build:** 0 warnings sob `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`.
- **Determinismo / Rollback:** Impacto em `net::FullMachineState` e `compute_full_state_crc32()` (ou justificativa se puramente cosmético no host).
- **Modo Arcade Puro:** Como desligar/isolar a feature via `OverlayMenu` / `xmvsf_config.ini`.
- **Segurança Legal:** Nenhum asset proprietário da Capcom embutido no código ou no Git.
- **Controle de Regressão (Commit Atômico):** Toda modificação (etapa, correção ou ajuste) deve ser commitada isoladamente no Git assim que validada, facilitando `git revert` / `git bisect` em caso de regressão.

## 5. Fora de Escopo (Non-Goals)
- Liste explicitamente o que **não** faz parte desta spec.

## 6. Estratégia de Verificação
- Testes unitários em `tests/test_core_hal.cpp` (`ctest`)
- Verificação diferencial / visual em `xmvsf_diff` (se aplicável)
- Benchmark de rollback em `xmvsf_rollback_bench` (se aplicável)
- **Commit Git atômico obrigatório** a cada modificação validada (para facilitar retorno de regressão).
