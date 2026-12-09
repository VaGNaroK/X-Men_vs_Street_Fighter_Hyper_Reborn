# Plano Técnico — `018`: Widescreen 16:9 e Qualidade de Vida (P2)

- **Spec de Referência:** `specs/018-widescreen-qol-p2/spec.md`
- **Constituição:** `.specify/memory/constitution.md`

---

## 1. Arquitetura e Fluxo de Dados
Widescreen acontece no fim do pipeline: `... -> PpuRenderer -> Palette Overrides -> VideoGL -> Present`. O `PpuRenderer` recebe `ViewShift` e `FarPlanes` por estágio e não altera a Work RAM.
Wide Play é a única parte que toca o pipeline de simulação, pelos hooks de câmera e parede.
One Frame Less fica na troca de banco de sprites no VBlank, por isso é o item de maior risco de determinismo.

## 2. Arquivos Criados / Modificados

| Arquivo | Ação | Responsabilidade |
|---|---|---|
| `include/xmvsf/hal/ppu_renderer.hpp`, `src/hal/ppu_renderer.cpp` | Editar | `ViewShift`, `FarPlanes`, `kWideStages[11]`, `512×224` |
| `src/hal/overlay_menu.cpp`, `include/xmvsf/hal/overlay_menu.hpp` | Editar | Opções Free Play, Board Settings, Stage Select, Wide Play, One Frame Less |
| `src/m68k/cpu_context.cpp` | Editar | Hooks de PC para Wide Play, Board Settings, Stage Select e Straight to Title |
| `src/runtime/main.cpp` | Editar | Flags `--widescreen`, `--wide-play`, `--one-frame-less` |
| `tools/xmvsf_launcher.py` | Editar | Controles das novas opções |
| `tests/test_core_hal.cpp` | Editar | Testes de `xmvsf_config.ini` das novas chaves |
| `packaging/*` | Sem mudança | — |

## 3. Estruturas de Dados e Snapshot de Rollback
- `WideConfig { u16 view_shift; u16 far_plane[11]; bool panel_filter; }` — cosmético, fora de `FullMachineState`.
- `WidePlay` altera câmera e parede. Se afetar a simulação, o estado de câmera precisa ir para `FullMachineState`. Se só ajustar o clamp de apresentação, fica fora. Decidir no Linux com `xmvsf_rollback_bench`.
- `OneFrameLess` não entra em snapshot, porque só reordena a apresentação.

## 4. Persistência e Configuração (`OverlayMenu` / `xmvsf_config.ini`)
Novas chaves (todas com padrão desligado, para preservar o Arcade):
- `wide_play = 0`
- `one_frame_less = 0`
- `free_play = 0`
- `straight_to_title = 0`
- `board_difficulty`, `board_damage`, `board_timer`, `board_speed`, `board_autoguard`, `board_joinin`, `board_continue`, `board_demo_sound` (valores de fábrica)
- `training_stage = -1` (`-1` = aleatório, como no Arcade)

## 5. Riscos Técnicos e Mitigações

| Risco | Impacto | Mitigação |
|---|---|---|
| Wide Play desincroniza o netplay | Dessincronia | Padrão desligado; teste com `xmvsf_rollback_bench` |
| One Frame Less muda o estado pós-VBlank | Dessincronia | Não alterar nada além da apresentação; teste de CRC |
| Board Settings alteram RAM de forma não-Arcade | Quebra do modo Arcade | Restaurar valores de fábrica ao abrir o Test Menu (`F2`) |
| Filtro `ThePanel` desalinha o HUD | Visual incorreto | Teste visual com `corners.txt` |

## 6. Portões de Verificação (Quality Gates)
1. `cmake --build build` → **0 warnings**
2. `ctest --test-dir build --output-on-failure` → **100% PASS**
3. `./build/xmvsf_rollback_bench --assets extracted` → **bit-exact, < 16.77 ms**
4. Verificação visual de colunas pretas nos 11 estágios (Linux).
5. `git status --short` → commit atômico.
