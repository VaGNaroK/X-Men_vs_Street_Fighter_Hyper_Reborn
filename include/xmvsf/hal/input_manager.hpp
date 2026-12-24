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
    i16 axis_rx = 0; ///< Right stick X in [-32768..32767]
    i16 axis_ry = 0; ///< Right stick Y in [-32768..32767]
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

/// Physical button/trigger/stick/dpad sources available for remapping on USB Gamepads, Fightsticks & Hitboxes.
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
    DpadUp,
    DpadDown,
    DpadLeft,
    DpadRight,
    LStickUp,
    LStickDown,
    LStickLeft,
    LStickRight,
    RStickUp,
    RStickDown,
    RStickLeft,
    RStickRight,
    Auto, ///< Directional actions only: accepts D-Pad + Left Stick automatically
};

/// Remappable CPS-2 / MvC2 game actions per player (directions + 6 buttons + macros + Start/Coin).
enum class GameButtonAction : u8 {
    Up = 0,
    Down = 1,
    Left = 2,
    Right = 3,
    Lp = 4,
    Mp = 5,
    Hp = 6,
    Lk = 7,
    Mk = 8,
    Hk = 9,
    Assist1 = 10, // LB: 3P macro in 2v2, Assist 1 / Hold-Tag / Team Hyper in 3v3
    Assist2 = 11, // LT: 3K macro in 2v2, Assist 2 / Hold-Tag / Team Hyper in 3v3
    Start = 12,
    Coin = 13,
    Count = 14,
};

/// Per-player USB Gamepad / Arcade Stick / Hitbox mapping (host-only, zero rollback state impact).
struct GamepadButtonMap {
    static constexpr std::size_t kActionCount = static_cast<std::size_t>(GameButtonAction::Count);
    std::array<PadControl, kActionCount> bindings{};

    [[nodiscard]] static constexpr GamepadButtonMap default_capcom() noexcept {
        return GamepadButtonMap{{
            PadControl::Auto,  // Up    (D-Pad Up or Left Stick Up)
            PadControl::Auto,  // Down  (D-Pad Down or Left Stick Down)
            PadControl::Auto,  // Left  (D-Pad Left or Left Stick Left)
            PadControl::Auto,  // Right (D-Pad Right or Left Stick Right)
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
        if (ctrl != PadControl::None && ctrl != PadControl::Auto) {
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

/// Remappable CPS-2 / MvC2 keyboard actions per player (directions + 6 buttons + macros + Start/Coin).
enum class KeyAction : u8 {
    Up = 0,
    Down = 1,
    Left = 2,
    Right = 3,
    Lp = 4,
    Mp = 5,
    Hp = 6,
    Lk = 7,
    Mk = 8,
    Hk = 9,
    Assist1 = 10,
    Assist2 = 11,
    Start = 12,
    Coin = 13,
    Count = 14,
};

/// Per-player Keyboard scancode mapping (SDL_Scancode values; host-only, zero rollback state impact).
struct KeyboardButtonMap {
    static constexpr std::size_t kActionCount = static_cast<std::size_t>(KeyAction::Count);
    std::array<int, kActionCount> scancodes{};

    // Standard SDL_Scancode integer values (layout-independent across OSes)
    [[nodiscard]] static constexpr KeyboardButtonMap default_p1() noexcept {
        return KeyboardButtonMap{{
            26, // SDL_SCANCODE_W (Up)
            22, // SDL_SCANCODE_S (Down)
            4,  // SDL_SCANCODE_A (Left)
            7,  // SDL_SCANCODE_D (Right)
            13, // SDL_SCANCODE_J (LP)
            14, // SDL_SCANCODE_K (MP)
            15, // SDL_SCANCODE_L (HP)
            24, // SDL_SCANCODE_U (LK)
            12, // SDL_SCANCODE_I (MK)
            18, // SDL_SCANCODE_O (HK)
            20, // SDL_SCANCODE_Q (Assist1 / 3P)
            8,  // SDL_SCANCODE_E (Assist2 / 3K)
            30, // SDL_SCANCODE_1 (Start)
            34, // SDL_SCANCODE_5 (Coin)
        }};
    }

    [[nodiscard]] static constexpr KeyboardButtonMap default_p2() noexcept {
        return KeyboardButtonMap{{
            82, // SDL_SCANCODE_UP
            81, // SDL_SCANCODE_DOWN
            80, // SDL_SCANCODE_LEFT
            79, // SDL_SCANCODE_RIGHT
            92, // SDL_SCANCODE_KP_4 (LP)
            93, // SDL_SCANCODE_KP_5 (MP)
            94, // SDL_SCANCODE_KP_6 (HP)
            89, // SDL_SCANCODE_KP_1 (LK)
            90, // SDL_SCANCODE_KP_2 (MK)
            91, // SDL_SCANCODE_KP_3 (HK)
            98, // SDL_SCANCODE_KP_0 (Assist1 / 3P)
            99, // SDL_SCANCODE_KP_PERIOD (Assist2 / 3K)
            31, // SDL_SCANCODE_2 (Start)
            35, // SDL_SCANCODE_6 (Coin)
        }};
    }

    [[nodiscard]] constexpr int get(KeyAction act) const noexcept {
        return scancodes[static_cast<std::size_t>(act)];
    }

    constexpr void set(KeyAction act, int scancode) noexcept {
        scancodes[static_cast<std::size_t>(act)] = scancode;
    }

    /// Assigns `scancode` to `act`; if another action for the same player used it, swaps cleanly.
    constexpr void bind_with_swap(KeyAction act, int scancode) noexcept {
        const std::size_t dst = static_cast<std::size_t>(act);
        if (scancode > 0) {
            for (std::size_t i = 0; i < kActionCount; ++i) {
                if (i != dst && scancodes[i] == scancode) {
                    scancodes[i] = scancodes[dst];
                    break;
                }
            }
        }
        scancodes[dst] = scancode;
    }

    /// Removes `scancode` from any action in this map (sets to 0 / NONE) to prevent P1/P2 key collisions.
    constexpr void unbind_scancode(int scancode) noexcept {
        if (scancode <= 0) return;
        for (int& sc : scancodes) {
            if (sc == scancode) {
                sc = 0;
            }
        }
    }

    /// Returns true if any action in this map uses `scancode`.
    [[nodiscard]] constexpr bool uses_scancode(int scancode) const noexcept {
        if (scancode <= 0) return false;
        for (int sc : scancodes) {
            if (sc == scancode) return true;
        }
        return false;
    }

    [[nodiscard]] bool operator==(const KeyboardButtonMap&) const noexcept = default;
};

[[nodiscard]] std::string key_scancode_name(int scancode);
[[nodiscard]] int parse_key_scancode(std::string_view name, int fallback = 0) noexcept;
[[nodiscard]] bool is_pad_control_pressed(
    const GamepadSnapshot& pad,
    PadControl ctrl,
    i16 trigger_threshold = 8000,
    i16 stick_deadzone = 10000) noexcept;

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

    void set_keyboard_map(int player_idx, const KeyboardButtonMap& map) noexcept {
        key_maps_[static_cast<std::size_t>(player_idx & 1)] = map;
    }
    [[nodiscard]] const KeyboardButtonMap& keyboard_map(int player_idx) const noexcept {
        return key_maps_[static_cast<std::size_t>(player_idx & 1)];
    }

    [[nodiscard]] bool has_any_gamepad() const noexcept {
        return connected_count() > 0u;
    }
    [[nodiscard]] bool has_gamepad_for_player(int player_idx) const noexcept {
        const std::size_t p = static_cast<std::size_t>(player_idx & 1);
        const std::size_t slot = swap_pads_ ? (1u - p) : p;
        return slots_[slot].controller != nullptr || slots_[slot].joystick != nullptr;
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
    std::array<KeyboardButtonMap, kMaxSlots> key_maps_{
        KeyboardButtonMap::default_p1(),
        KeyboardButtonMap::default_p2()
    };
    std::array<u32, kMaxSlots> capture_prev_mask_{0u, 0u};
    bool initialized_ = false;
    bool swap_pads_ = false;
    bool assist_buttons_enabled_ = false;
};

} // namespace xmvsf::hal
