# Plano Técnico — `019`: Recursos Avançados (P3)

- **Spec de Referência:** `specs/019-recursos-avancados-p3/spec.md`
- **Constituição:** `.specify/memory/constitution.md`

---

## 1. Arquitetura e Fluxo de Dados
- **Extração multi-região:** entra em `xmvsf_extract` (`src/tools/extractor_main.cpp`), antes do pipeline de runtime.
- **Trilha e paletas:** saem do pipeline de simulação. A trilha é lida pelo `AudioSystem` (saída do host). As paletas entram em `Palette Overrides`, depois do `PpuRenderer`.
- **Roteador de 4 jogadores:** entra em `InputManager` antes de `pre_frame`, gerando um `FrameInput` por jogador da placa.

## 2. Arquivos Criados / Modificados

| Arquivo | Ação | Responsabilidade |
|---|---|---|
| `src/tools/extractor_main.cpp`, `src/core/rom_manifest.cpp`, `include/xmvsf/core/rom_manifest.hpp` | Editar | Revisões `xmvsfur1`, `xmvsfjr2`, `xmvsfar1`, `xmvsfh` |
| `src/audio/audio_system.cpp`, `include/xmvsf/audio/audio_system.hpp` | Editar | Trilha customizada e Sound Test |
| `src/hal/palette_override.cpp`, `include/xmvsf/hal/palette_override.hpp` | Criar | Leitor de `palettes/<char>.txt` |
| `src/hal/input_manager.cpp`, `include/xmvsf/hal/input_manager.hpp` | Editar | Roteador de 4 controles |
| `src/hal/mvc2_team_system.cpp` | Editar | Leitura do pick index via `ram::kOffPickIndex` e `ram::point_slot` |
| `CMakeLists.txt` | Editar | Registrar novos arquivos |
| `tests/test_core_hal.cpp` | Editar | Testes de leitura de tabela e roteador |

## 3. Estruturas de Dados e Snapshot de Rollback
- Trilha, paletas e Sound Test: **fora de `FullMachineState`** (cosméticos).
- Roteador de 4 jogadores: nenhum estado novo. Só mapeia controles para `FrameInput`, que já é o que entra no rollback.

## 4. Persistência e Configuração (`OverlayMenu` / `xmvsf_config.ini`)
- `region = euro` (revisão padrão, `xmvsf`)
- `custom_music_dir = ""`
- `custom_palettes = 0`
- `players = 2` (`2` ou `4`)
- `mode = arcade` (`arcade`, `2v2_tag`, `coop`)

## 5. Riscos Técnicos e Mitigações

| Risco | Impacto | Mitigação |
|---|---|---|
| CRC de outra revisão não bate | Extração falha | Validar `rom_manifest` com a ROM real antes de liberar |
| Trilha customizada atrasa o áudio | Dessincronia de áudio | Carregar em background; nunca alterar o estado do Z80 |
| 4 jogadores em rollback | Dessincronia | Ambos os peers recebem o mesmo `FrameInput` |
| Paleta customizada vaza para o arcade | Quebra do modo Arcade | Carregar só com `custom_palettes = 1` |

## 6. Portões de Verificação (Quality Gates)
1. `cmake --build build` → **0 warnings**
2. `ctest --test-dir build --output-on-failure` → **100% PASS**
3. `xmvsf_rollback_bench --assets extracted` → **bit-exact** no modo 2v2
4. `xmvsf_extract` nas quatro revisões (Linux, com as ROMs do usuário).
5. `git status --short` → commit atômico.
