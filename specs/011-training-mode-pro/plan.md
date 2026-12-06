# Plano Técnico — `011`: Training Mode Pro

- **Spec:** `specs/011-training-mode-pro/spec.md`
- **Arquivos:** `include/xmvsf/hal/training_mode.hpp`, `src/hal/training_mode.cpp`, `include/xmvsf/hal/overlay_menu.hpp`, `src/hal/overlay_menu.cpp`, `src/runtime/main.cpp`, `tests/test_core_hal.cpp`.
- **Pipeline:**
  1. `TrainingSystem::pre_frame(bus)` registra Input History (host-only), aplica Dummy Record/Playback nos inputs do P2 e protege HP/Timer.
  2. `TrainingSystem::post_frame(bus)` mede dano, Frame Data (`Startup`, `Active`, `Advantage`) e captura snapshots read-only das caixas de colisão CPS-2 para renderização no overlay RGBA8.
  3. `TrainingSystem::render_overlay_rgba()` desenha Hitboxes (fundo), Input History (esquerda), Dummy badge (topo) e Combo + Frame Data HUD (rodapé).
