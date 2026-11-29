#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/input.hpp"

#include <array>
#include <string>
#include <vector>

struct _SDL_GameController;
struct _SDL_Joystick;
union SDL_Event;

namespace xmvsf::hal {

/// Normalized controller snapshot (independent of SDL so mapping logic is 100% unit-testable).
struct GamepadSnapshot {
    bool connected = false;
    bool dpad_up = false;
    bool dpad_down = false;
    bool dpad_left = false;
    bool dpad_right = false;
    i16 axis_lx = 0; ///< Left stick X in [-32768..32767]
    i16 axis_ly = 0; ///< Left stick Y in [-32768..32767]
    i16 trigger_l = 0; ///< Left trigger in [0..32767]
    i16 trigger_r = 0; ///< Right trigger in [0..32767]
    bool btn_a = false;     ///< South (Cross / A) -> LK
    bool btn_b = false;     ///< East  (Circle / B) -> MK
    bool btn_x = false;     ///< West  (Square / X) -> LP
    bool btn_y = false;     ///< North (Triangle / Y) -> MP
    bool btn_lb = false;    ///< L1 / LB -> 3P macro (LP+MP+HP)
    bool btn_rb = false;    ///< R1 / RB -> HP
    bool btn_start = false; ///< Start / Options -> Start
    bool btn_back = false;  ///< Select / Share / Back -> Coin
};

/// Resolves simultaneous opposite cardinal directions (Left+Right -> neutral, Up+Down -> neutral).
void sanitize_socd(PlayerInput& p) noexcept;

/// Merges a normalized gamepad snapshot into `PlayerInput` using Capcom 6-button CPS-2 layout.
/// When `assist_buttons_enabled` is true (3v3 MvC2 mode), LB/LT act as dedicated Assist 1 / Assist 2.
void merge_gamepad_into_player(
    const GamepadSnapshot& pad,
    PlayerInput& dst,
    i16 stick_deadzone = 10000,
    i16 trigger_threshold = 8000,
    bool assist_buttons_enabled = false) noexcept;

/// SDL2 USB Gamepad / Fightstick + 2-Player Keyboard Manager with hot-plug support.
///
/// Supports up to 2 controllers simultaneously:
/// - Standard SDL GameControllers (Xbox, PlayStation, Switch Pro, 8BitDo, Hori, etc.)
/// - Generic USB Joysticks / Arcade Fightsticks (raw HID fallback when not in GameControllerDB)
/// - Seamless OR-merge with 2-Player keyboard controls + live P1/P2 pad swap (`F6`).
class InputManager {
public:
    static constexpr std::size_t kMaxSlots = 2;
    static constexpr i16 kDefaultStickDeadzone = 10000;
    static constexpr i16 kDefaultTriggerThreshold = 8000;

    InputManager() = default;
    ~InputManager();

    InputManager(const InputManager&) = delete;
    InputManager& operator=(const InputManager&) = delete;

    /// Initializes SDL2 GameController & Joystick subsystems and opens already-plugged devices.
    [[nodiscard]] bool init(std::string& error_out);
    void shutdown() noexcept;

    /// Processes SDL hot-plug events (CONTROLLERDEVICEADDED/REMOVED, JOYDEVICEADDED/REMOVED).
    void handle_sdl_event(const SDL_Event& ev) noexcept;

    /// Polls 2P keyboard + all connected USB gamepads/fightsticks and fills CPS-2 `InputState`.
    void poll(InputState& out_input) noexcept;

    /// Swaps which player (P1 vs P2) receives Slot 0 vs Slot 1 gamepad inputs.
    void toggle_swap_pads() noexcept;
    void set_swap_pads(bool swap) noexcept { swap_pads_ = swap; }
    [[nodiscard]] bool pads_swapped() const noexcept { return swap_pads_; }

    /// When enabled (3v3 MvC2 mode), Gamepad LB/LT map to Assist 1 / Assist 2 instead of 3P/3K macros.
    void set_assist_buttons_enabled(bool enabled) noexcept { assist_buttons_enabled_ = enabled; }
    [[nodiscard]] bool assist_buttons_enabled() const noexcept { return assist_buttons_enabled_; }

    /// Lists human-readable names of currently connected controller slots.
    [[nodiscard]] std::vector<std::string> connected_summary() const;
    [[nodiscard]] std::size_t connected_count() const noexcept;

private:
    struct PadSlot {
        _SDL_GameController* controller = nullptr;
        _SDL_Joystick* joystick = nullptr; // Used for raw non-GameController USB sticks
        int instance_id = -1;
        std::string name;
        bool is_game_controller = false;
    };

    void scan_existing_devices() noexcept;
    void try_open_device(int device_index) noexcept;
    void close_by_instance_id(int instance_id) noexcept;
    void close_slot(std::size_t slot) noexcept;
    [[nodiscard]] bool has_instance_id(int instance_id) const noexcept;
    [[nodiscard]] int find_free_slot() const noexcept;
    [[nodiscard]] GamepadSnapshot sample_slot(std::size_t slot) const noexcept;

    std::array<PadSlot, kMaxSlots> slots_{};
    bool initialized_ = false;
    bool swap_pads_ = false;
    bool assist_buttons_enabled_ = false;
};

} // namespace xmvsf::hal
