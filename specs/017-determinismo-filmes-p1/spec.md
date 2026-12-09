# Spec `017`: Determinismo de Longa Duração e Filmes de Regressão (P1)

- **Status:** `Draft`
- **Criado em:** `2026-12-09`
- **Constituição Aplicável:** `.specify/memory/constitution.md`
- **Origem:** `ANALISE_BUGS_E_MELHORIAS.md` (Fase P1, BUG-06 e BUG-08)
- **Bloqueios (verificar na 961004):** RF-01 (BUG-06) e RF-03 (filmes gravados no `cps2recomp`). RF-02 (`--movie`) e RF-04 (`addon_ram_`) não dependem da ROM, mas o rótulo de RF-04 segue pendente. Ver `docs/VERIFICACAO_ENDERECOS_961004.md`.

---

## 1. Objetivo e Motivação
Garantir paridade bit-exact entre o código recompilado e o interpretador em execuções longas, e criar uma base de regressão reproduzível com "filmes" (sequências de input por frame) versionados no repositório.

## 2. Requisitos Funcionais (User Stories & Critérios de Aceitação)
- **RF-01 (BUG-06):** Como desenvolvedor, quero que o RNG do M68k (`divs` em `0x001614`) seja idêntico entre recompilado e interpretador.
  - **Critério de Aceitação:** ponto de checagem de IRQ/ciclo em `0x001618` após o `divs`; o VBlank (`0x00069A`) ocorre na mesma ordem que no interpretador em um filme de 40.000 frames.
- **RF-02:** Como testador, quero rodar um filme com `--movie <arquivo.txt>`.
  - **Critério de Aceitação:** formato `frame p1_hex p2_hex [p3_hex p4_hex]`, aceito por `xmvsf_trace`, `xmvsf_diff`, `xmvsf_rollback_bench` e `xmvsf_runtime --headless`.
- **RF-03:** Como mantenedor, quero filmes de regressão versionados em `tests/movies/`.
  - **Critério de Aceitação:** `ladder.txt`, `versus.txt`, `corners.txt` e `hyper_reborn_3v3_parry_airdash.txt` contêm apenas inputs (sem dados da ROM).
- **RF-04 (BUG-08):** Como mantenedor, quero o `SaveState` com `addon_ram_` e o rótulo da revisão documentado de forma consistente.
  - **Critério de Aceitação (`addon_ram_`):** `addon_ram_` entra no snapshot ou fica zerada e read-only, com CRC atualizado.
  - **Critério de Aceitação (rótulo):** **PENDENTE.** A revisão (`961004` ou `961023`) precisa ser confirmada contra um datafile conhecido antes de qualquer renomeação. Os CRCs estão em `src/core/rom_manifest.cpp`.

## 3. Contratos de Hardware CPS-2 / Memória M68k
| Endereço / Registrador | Tipo | Descrição Verificada |
|---|---|---|
| `0x001608` / `0x001614` / `0x00161A` | código M68k | Rotina de RNG; `divs` em `0x001614` (~150 ciclos) antes do store em `0x00161A` |
| `0x00069A` | código M68k | Handler de VBlank, também consome RNG |
| `0x660000`..`0x663FFF` | `u8` (addon RAM) | Escrita permitida, fora do `SaveState` hoje |

Todos os endereços devem ser confirmados em `recomp_out/` ou `xmvsf_diff` antes de alterar o recompilador (Artigo IV).

## 4. Requisitos Não-Funcionais e Invariantes
- **Build:** 0 warnings sob `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`.
- **Determinismo / Rollback:** qualquer mudança em `addon_ram_` precisa estar em `FullMachineState` e no CRC-32. Rollback de 8 frames `< 16.77 ms`.
- **Modo Arcade Puro:** a checagem de IRQ não altera o comportamento de jogo com features extras desligadas.
- **Segurança Legal:** os filmes contêm apenas inputs (botões por frame), nunca dados da ROM, `recomp_out/` ou `extracted/`.
- **Controle de Regressão (Commit Atômico):** um commit por requisito.

## 5. Fora de Escopo (Non-Goals)
- Correção de widescreen (Spec 018).
- Filmes com gravação a partir de sessões humanas.
- Renomeação de rótulos de revisão em `README`, constituição e launcher sem confirmação.

## 6. Estratégia de Verificação
- `ctest --test-dir build --output-on-failure` (inclui `xmvsf_core_hal_tests`).
- `xmvsf_diff` e `xmvsf_trace` com `--movie ladder.txt` comparando nativo e interpretador.
- `xmvsf_rollback_bench --assets extracted --movie hyper_reborn_3v3_parry_airdash.txt` com 0 divergências de CRC-32.
- **Nota:** as validações desta spec devem ser executadas no Linux, com `extracted/` e `recomp_out/`.
