# Plano Técnico — `010`: Configuração de Botões no Menu de Pausa

- **Spec de Referência:** `specs/010-button-config-menu/spec.md`
- **Constituição:** `.specify/memory/constitution.md`

## 1. Arquitetura
- `include/xmvsf/hal/input_manager.hpp` / `src/hal/input_manager.cpp`: `PadControl`, `GameButtonAction`, `GamepadButtonMap`, `GamepadSnapshot` (`btn_guide`, `btn_l3`, `btn_r3`), `merge_gamepad_into_player(..., const GamepadButtonMap*)`, `set_button_map()`, `poll_pressed_control()`.
- `include/xmvsf/hal/overlay_menu.hpp` / `src/hal/overlay_menu.cpp`: `RuntimeConfig::pad_maps[2]`, persistência INI (`p1_*`/`p2_*`), sub-tela `BUTTON CONFIG` no `OverlayMenu` (`384x224` RGBA8) com captura ao vivo.
- `src/runtime/main.cpp`: repassar `rt_cfg.pad_maps` para `InputManager` em `apply_and_save_cfg()` e encaminhar `poll_pressed_control()` quando o menu estiver em modo de captura.

## 2. Portões de Verificação
1. `cmake --build build` → **0 warnings**
2. `ctest --test-dir build --output-on-failure` → **100% PASS**
3. `./build/xmvsf_rollback_bench --assets extracted` → **100% bit-exact, < 16.77 ms**
4. Commit Git atômico por fase validada.
