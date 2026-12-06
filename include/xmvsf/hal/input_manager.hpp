#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/input.hpp"

#include <array>
#include <string>
#include <string_view>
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
    bool btn_guide = false; ///< Home / Guide (b8) -> Coin fallback on arcade sticks
    bool btn_l3 = false;    ///< Left Stick Click (b9)
    bool btn_r3 = false;    ///< Right Stick Click (b10)
};

/// Physical button/trigger sources available for remapping on USB Gamepads & Arcade Sticks.
enum class PadControl : u8 {
    None = 0,
    A,
    B,
    X,
    Y,
    LB,
    RB,
    LT,
    RT,
    Back,
    Start,
    Guide,
    L3,
    R3,
};

/// Remappable CPS-2 / MvC2 game actions per player.
enum class GameButtonAction : u8 {
    Lp = 0,
    Mp = 1,
    Hp = 2,
    Lk = 3,
    Mk = 4,
    Hk = 5,
    Assist1 = 6, // LB: 3P macro in 2v2, Assist 1 / Hold-Tag / Team Hyper in 3v3
    Assist2 = 7, // LT: 3K macro in 2v2, Assist 2 / Hold-Tag / Team Hyper in 3v3
    Start = 8,
    Coin = 9,
    Count = 10,
};

/// Per-player USB Gamepad / Arcade Stick button mapping (host-only, zero rollback state impact).
struct GamepadButtonMap {
    static constexpr std::size_t kActionCount = static_cast<std::size_t>(GameButtonAction::Count);
    std::array<PadControl, kActionCount> bindings{};

    [[nodiscard]] static constexpr GamepadButtonMap default_capcom() noexcept {
        return GamepadButtonMap{{
            PadControl::X,     // Lp
            PadControl::Y,     // Mp
            PadControl::RB,    // Hp
            PadControl::A,     // Lk
            PadControl::B,     // Mk
            PadControl::RT,    // Hk
            PadControl::LB,    // Assist1 / 3P
            PadControl::LT,    // Assist2 / 3K
            PadControl::Start, // Start
            PadControl::Back,  // Coin (also accepts Guide as fallback when Guide is unbound)
        }};
    }

    [[nodiscard]] constexpr PadControl get(GameButtonAction act) const noexcept {
        return bindings[static_cast<std::size_t>(act)];
    }

    constexpr void set(GameButtonAction act, PadControl ctrl) noexcept {
        bindings[static_cast<std::size_t>(act)] = ctrl;
    }

    /// Assigns `ctrl` to `act`; if another action already used `ctrl`, swaps cleanly to avoid duplicates.
    constexpr void bind_with_swap(GameButtonAction act, PadControl ctrl) noexcept {
        const std::size_t dst = static_cast<std::size_t>(act);
        if (ctrl != PadControl::None) {
            for (std::size_t i = 0; i < kActionCount; ++i) {
                if (i != dst && bindings[i] == ctrl) {
                    bindings[i] = bindings[dst];
                    break;
                }
            }
        }
        bindings[dst] = ctrl;
    }

    [[nodiscard]] bool operator==(const GamepadButtonMap&) const noexcept = default;
};

[[nodiscard]] const char* pad_control_name(PadControl ctrl) noexcept;
[[nodiscard]] PadControl parse_pad_control(std::string_view name, PadControl fallback = PadControl::None) noexcept;
[[nodiscard]] bool is_pad_control_pressed(
    const GamepadSnapshot& pad,
    PadControl ctrl,
    i16 trigger_threshold = 8000) noexcept;

/// Resolves simultaneous opposite cardinal directions (Left+Right -> neutral, Up+Down -> neutral).
void sanitize_socd(PlayerInput& p) noexcept;

/// Merges a normalized gamepad snapshot into `PlayerInput` using `map` (or Capcom 6-button default when null).
/// When `assist_buttons_enabled` is true (3v3 MvC2 mode), Assist1/Assist2 map to dedicated Assist 1 / Assist 2.
void merge_gamepad_into_player(
    const GamepadSnapshot& pad,
    PlayerInput& dst,
    i16 stick_deadzone = 10000,
    i16 trigger_threshold = 8000,
    bool assist_buttons_enabled = false,
    const GamepadButtonMap* map = nullptr) noexcept;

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

    /// Sets/gets per-player (0 = P1, 1 = P2) custom USB gamepad / arcade stick button mapping.
    void set_button_map(int player_idx, const GamepadButtonMap& map) noexcept {
        button_maps_[static_cast<std::size_t>(player_idx & 1)] = map;
    }
    [[nodiscard]] const GamepadButtonMap& button_map(int player_idx) const noexcept {
        return button_maps_[static_cast<std::size_t>(player_idx & 1)];
    }

    /// Resets edge-detection baseline before entering interactive button capture mode.
    void begin_button_capture(int player_idx) noexcept;

    /// Returns the first newly-pressed `PadControl` on `player_idx`'s controller (or `PadControl::None`).
    [[nodiscard]] PadControl poll_pressed_control(int player_idx) noexcept;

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
    std::array<GamepadButtonMap, kMaxSlots> button_maps_{
        GamepadButtonMap::default_capcom(),
        GamepadButtonMap::default_capcom()
    };
    std::array<u16, kMaxSlots> capture_prev_mask_{0u, 0u};
    bool initialized_ = false;
    bool swap_pads_ = false;
    bool assist_buttons_enabled_ = false;
};

} // namespace xmvsf::hal
