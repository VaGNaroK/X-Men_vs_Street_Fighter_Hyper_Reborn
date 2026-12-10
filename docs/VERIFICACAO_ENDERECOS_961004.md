# Handoff — Verificação de endereços para a ROM `xmvsf` Euro 961004

> Documento para continuidade por outro agente de IA (ou desenvolvedor). Leia inteiro antes de agir.
> Data de referência: `2026-12-09`. Branch: `main`. Último commit conhecido: ver seção 3.

---

> **Atualização:** a verificação foi executada e todas as descobertas estão consolidadas em
> [`docs/DESCOBERTAS_RUNTIME_961004.md`](DESCOBERTAS_RUNTIME_961004.md).

## 1. Contexto e problema

- O projeto **XMVSF: Hyper Reborn** (C++20, port nativo de *X-Men vs. Street Fighter*, CPS-2) é **clean-room**. Não versiona ROM, chave `.key`, `extracted/` nem `recomp_out/`. Ver `AGENTS.md` e `.specify/memory/constitution.md`.
- A ROM **do usuário é a Euro 961004** (confirmado pelo usuário).
- A análise `ANALISE_BUGS_E_MELHORIAS.md` foi feita comparando com o projeto open-source **`tmcleroy/cps2recomp`**, que usa a revisão **961023**. Muitos endereços de ROM (tabelas, hooks de código, frame de RNG, filmes) vieram de lá.
- **Conclusão:** endereços de ROM citados na análise **não podem ser assumidos** para a 961004. Endereços de RAM são mais prováveis de coincidir, mas também precisam de confirmação.
- O rótulo `Euro 961023` aparecia no código e na documentação do próprio projeto e estava **errado** para a ROM do usuário. **Corrigido (BUG-08, commit de rótulo):** agora é `Euro 961004`.

## 2. Itens bloqueados: verificar na 961004

Estado: **bloqueado** significa que não se implementa a correção até a verificação, e que a spec deve ser revisada antes.

| Item | Onde está | Motivo | Como verificar |
|---|---|---|---|
| BUG-02 (polaridade de `+0x4B`, offsets `0x0100`/`0x0148`) | análise, `specs/016` Etapa 4, `air_dash.cpp` | Conflito interno (`0x4B` x `0xA3`) e origem em `cps2recomp` | Script (tabela) + verificação em runtime (seção 5) |
| BUG-03 (pushbox `0xA4`, tabela `0x08B022`, geometria `0x356000`) | análise, `specs/016` Etapa 5 | Tabela de ROM do `cps2recomp` | Script (`BUG03-*`) |
| BUG-04 (`0xA0`, `0x64`, `can_act`) | análise, `specs/016` Etapa 5 | Origem em `cps2recomp` | Script (`BUG04-anim`) + runtime |
| BUG-06 (IRQ após `divs` em `0x001614`, frame 5227) | análise, `specs/017` | Específico da revisão; frame de referência é do `cps2recomp` | Script (`BUG06-*`) + paridade em runtime |
| Seção 5 (hooks `0x0155A2`, `0x015B6A`, `0x001ED6`, `0x001F40`, `0x010806`, `0x074488`, `0x00C0D8`, `0x00FB14`, `0x00BAEA`, `0x00B1E8`, `0x000E26`, `0x075BF2`; paletas `0x1145A8`; música Z80 `0x9006`) | análise seção 5, `specs/018`, `specs/019` | Endereços de código/ROM do `cps2recomp` | Script (`HOOK-*`, `SEC55-*`) |
| Filmes `ladder`, `versus`, `corners` | `specs/017` | Gravados no `cps2recomp`; inputs podem não corresponder à 961004 | Regravar para a 961004 (não reutilizar) |

**Não bloqueados por esta verificação** (mas que dependem de runtime):
- **BUG-01** (troca de structs no tag-in): premissa da análise, já implementada e commitada (`edb3deb`). Verificar em runtime (seção 5).
- **BUG-05** (hitstop `0x0085`): o próprio projeto já usa `0x0085` em `parry_system.cpp`. Baixo risco.

## 3. Estado do repositório

- Repositório de trabalho: `C:\Users\Educ1\Downloads\xmvsf-clone` (clone de `https://github.com/VaGNaroK/X-Men_vs_Street_Fighter_Hyper_Reborn.git`). A pasta original `X-Men_vs_Street_Fighter_Hyper_Reborn-main` **não tem `.git`** e não deve ser usada para commit.
- Identidade de commit já configurada no clone: `VaGNaroK <indialuz42@gmail.com>`.
- **Push só com pedido explícito do usuário** (`AGENTS.md`, seção 1.5).
- Commits relevantes (do mais antigo ao mais recente):
  - `3fff459` docs: análise de bugs e melhorias
  - `ce36b17` fix(secret-roster): hitstop como byte `0x0085` (BUG-05)
  - `6e45775` docs(spec): spec 016
  - `e10e899` refactor: header `xmvsf_ram_map.hpp` (Etapa 1)
  - `edb3deb` fix(hal): slot fixo do ponto (BUG-01)
  - `9aaf34c`, `3c807f4`, `49af34c` docs(spec): specs 017, 018, 019
  - `b288214` docs: status da análise e checklist da spec 016
- Última versão enviada ao `origin/main`: `b288214`.

## 4. Ambiente de build (Windows desta máquina)

Ferramentas instaladas fora do PATH do sistema, em `C:\Users\Educ1\Downloads\xmvsf-tools`:
- `w64devkit\bin` (GCC 16.2, Ninja)
- `SDL2-2.30.9\x86_64-w64-mingw32\bin` (DLL do SDL2 em runtime)
- CMake 4.5.1 em `C:\Users\Educ1\AppData\Roaming\Python\Python313\Scripts` (via pip)

Configurar e compilar (PowerShell, a partir de `Downloads`):
```powershell
$dir = 'C:\Users\Educ1\Downloads\xmvsf-tools'
$env:PATH = "$dir\SDL2-2.30.9\x86_64-w64-mingw32\bin;$dir\w64devkit\bin;C:\Users\Educ1\AppData\Roaming\Python\Python313\Scripts;$env:PATH"
$sdl = "$dir\SDL2-2.30.9\x86_64-w64-mingw32\lib\cmake\SDL2"
cmake -S xmvsf-clone -B xmvsf-clone\build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++ -DSDL2_DIR="$sdl" -DXMVSF_ENABLE_RECOMP=OFF
cmake --build xmvsf-clone\build
ctest --test-dir xmvsf-clone\build --output-on-failure
```
- Último build: **0 warnings**. `xmvsf_core_hal_tests` passa.
- `xmvsf_launcher_tests` **falha no Windows** (pré-existente): o teste espera `/opt/xmvsf`. Não é regressão. Deve rodar no Linux.
- Sem `extracted/` e sem `recomp_out/`, `xmvsf_rollback_bench` não roda. Isso é esperado nesta máquina.

## 5. Como rodar a verificação (no Linux, com a ROM do usuário)

Pré-requisitos: ROM `xmvsf` Euro 961004 (chips + `xmvsf.key`) em uma pasta local (ex.: `./roms/`). **Nunca commitar** nada que saia dela.

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/xmvsf_extract --rom-dir ./roms --out-dir extracted      # gera rom_data.bin, rom_opcodes.bin, z80_prog.bin
python3 tools/verify_rom_addresses.py --assets extracted --json extracted/report_961004.json
```

Se o `rom_opcodes.bin` não for gerado (sem `xmvsf.key`), o script marca os checks de código como `SKIP`. Isso invalida a verificação de código.

### Interpretação dos status
- `[OK]`: o valor esperado (pela análise) foi confirmado na 961004.
- `[FAIL]`: o valor esperado **não** bate. O endereço ou o padrão precisa ser corrigido na spec. Não corrigir o código sem pesquisar o novo endereço.
- `[INFO]`: só mostra os bytes. Conferir manualmente contra a descrição.
- `[SKIP]`: arquivo ausente.
- `BUG08-revision`: mostra o campo `revision` do `manifest.json`. O extrator agora grava `Euro 961004` (BUG-08 corrigido).

### Procurar um endereço novo quando um check falhar
```bash
python3 tools/verify_rom_addresses.py --assets extracted --find 9B6E0210
```
Lista todos os endereços onde a sequência aparece em `rom_opcodes.bin` (código) e em `rom_data.bin` (dados). Use o padrão de bytes da instrução (ou da tabela) esperada.

### Checks estáticos e sua base
- **Código** (`rom_opcodes.bin`, decriptado): instruções. Ex.: `SUB.W D5,(d16,A6)` = `9B6E` + `d16`.
- **Dados** (`rom_data.bin`, visão crua): tabelas e vetores. Ex.: vetor de Level 2 IRQ em `0x68`.
- **Z80** (`z80_prog.bin`): tabela de música em `0x9006`.
- Endereços de RAM **não** são verificáveis de forma estática. Ver seção 6.

## 6. Verificações que exigem execução (runtime)

Não há script para isso ainda. O próximo agente pode usar `xmvsf_trace` (`--input`, `--assets`) e `xmvsf_diff`:
- **BUG-01:** confirmar que, após um tag-in, a struct do Point (`0xFF4000`/`0xFF4400`) continua sendo o lutador em tela, e que `+0x220` muda de valor. Se o Point não for o ativo, a premissa está errada e o commit `edb3deb` precisa ser revisto.
- **BUG-02:** confirmar a polaridade de `+0x4B` e de `+0xA3` (direção). Hoje os dois arquivos do projeto divergem.
- **BUG-04:** confirmar se `0xA0`, `0x64` e `0x85` mudam como a análise descreve, em movimento, golpe e hitstop.
- **BUG-06:** paridade nativo x interpretador em uma sequência longa, com filme regravado para a 961004.
- **Widescreen:** verificação visual nos 11 estágios (colunas pretas).
- **Rollback:** `./build/xmvsf_rollback_bench --assets extracted` bit-exact, `< 16.77 ms`, sempre que mexer em `SecretRoster`, `ParrySystem`, `AirDashSystem`, `TrainingSystem`.

## 7. Ações pendentes (ordem sugerida)

1. [x] Rodar a verificação (seção 5) e salvar o relatório fora do Git — ver `docs/DESCOBERTAS_RUNTIME_961004.md`.
2. Para cada `[FAIL]`: procurar o padrão com `--find`, decidir o endereço correto, atualizar a análise e a spec, e só depois codar.
3. Atualizar `ANALISE_BUGS_E_MELHORIAS.md` e as specs `016`–`019` com o resultado (`verificado na 961004` ou `corrigido para 961004`).
4. [x] Corrigir o rótulo BUG-08 (feito):
   - `src/tools/extractor_main.cpp` (texto e `"revision"` do manifest)
   - `src/core/rom_manifest.cpp` (identificador renomeado para `kXmvsfEuro961004Specs`, `xmvsf_euro_961004_specs`)
   - `tools/xmvsf_launcher.py` (6 strings)
   - `README.md`, `README.en.md`, `packaging/*`
   - **Decisão pendente do usuário:** renomear identificadores de API e alterar `.specify/memory/constitution.md` (art. I, item 3) e o histórico `specs/001`–`015`. Não fazer sem confirmação.
5. Só então decidir os commits de BUG-02, 03, 04, 06 e da seção 5, um commit por item (Conventional Commits, `AGENTS.md` seção 1).

## 8. Regras que não podem ser quebradas

- **Clean-room:** nunca commitar ROM, `.key`, `extracted/`, `recomp_out/`, `*.bin`, relatórios com bytes da ROM, capturas.
- **Commit atômico** por modificação validada. Antes: `cmake --build build` com 0 warnings e `ctest` (`AGENTS.md`).
- **Push** apenas com pedido explícito.
- **Modo Arcade** preservado com features extras desligadas (Artigo IV.2).
- **Determinismo:** qualquer estado que afete a simulação entra em `FullMachineState` e no CRC-32 (Artigo III.2).
- **Não chutar endereços** (Artigo IV.1): só usar o que o script ou o runtime confirmam na 961004.

## 9. Mapa de arquivos

| Assunto | Arquivo |
|---|---|
| Análise e roadmap | `ANALISE_BUGS_E_MELHORIAS.md` |
| Verificador de endereços | `tools/verify_rom_addresses.py` |
| Testes do verificador | `tests/test_verify_rom_addresses.py` (registrado no `ctest`) |
| Este documento | `docs/VERIFICACAO_ENDERECOS_961004.md` |
| Constituição | `.specify/memory/constitution.md` |
| Specs | `specs/016`–`019` (P0 a P3) |
| Mapa de RAM | `include/xmvsf/hal/xmvsf_ram_map.hpp` |
| Extrator (saída e rótulo) | `src/tools/extractor_main.cpp` |
| ROM e manifesto | `src/core/rom_manifest.cpp`, `include/xmvsf/core/rom_manifest.hpp` |
| Bus e carga da ROM | `src/hal/memory_bus.cpp` (`load_program_rom`) |
| Leitura de código x dados | `src/m68k/cpu_context.cpp` (`prog_read` = opcodes, `mem_read` = bus) |
| Parry | `src/hal/parry_system.cpp` |
| Treino | `src/hal/training_mode.cpp` |
| Secret Roster | `src/hal/secret_roster.cpp` |
| Air Dash | `src/hal/air_dash.cpp` |
| 3v3 | `src/hal/mvc2_team_system.cpp` |
| Recompilador (RNG / divs) | `src/m68k/recompiler.cpp`, `src/m68k/hybrid_runner.cpp` |
| Launcher | `tools/xmvsf_launcher.py` |

## 10. Limitações conhecidas

- O verificador é **estático**. Ele não prova comportamento, só que bytes e ponteiros estão onde a análise diz.
- A visão de dados e a de código podem divergir para uma mesma tabela. O script usa `rom_data.bin` para tabelas, porque o M68k lê tabelas via `mem_read` (visão de dados). Se uma tabela for lida por `prog_read` (PC-relativo), a visão correta é `rom_opcodes.bin`. Confirmar no recompilado, caso a caso.
- Os valores esperados de `HOOK-dmg-*` (`9B6E0210`) são uma **dedução** da instrução `sub.w d5,0x210(a6)` citada na análise. Se falharem, pode ser só a dedução errada. Confirmar a instrução real com o `--find` e com um disassembler.
- O launcher no Windows falha em um teste pré-existente.
