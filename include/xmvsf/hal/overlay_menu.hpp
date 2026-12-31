#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/air_dash.hpp"
#include "xmvsf/hal/combo_breaker.hpp"
#include "xmvsf/hal/input.hpp"
#include "xmvsf/hal/input_manager.hpp"
#include "xmvsf/hal/mvc2_team_system.hpp"
#include "xmvsf/hal/parry_system.hpp"
#include "xmvsf/hal/roll_system.hpp"
#include "xmvsf/hal/training_mode.hpp"
#include "xmvsf/hal/video_gl.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace xmvsf::hal {

/// UI languages supported by the Pause Menu & OSD toasts.
enum class UiLanguage : u8 {
    English    = 0,
    Portuguese = 1,
    Spanish    = 2,
    French     = 3,
    German     = 4,
    Italian    = 5,
};
inline constexpr int kUiLanguageCount = 6;

/// Localized toast identifiers used by the runtime host.
enum class UiToast : u8 {
    SettingsSaved = 0,
    SavedFrame,
    LoadedFrame,
    NoSaveState,
    ShotSaved,
};

[[nodiscard]] const char* ui_toast_label(UiLanguage lang, UiToast id) noexcept;

/// Persistent user preferences for the interactive runtime (saved as plain text INI).
struct RuntimeConfig {
    UiLanguage language = UiLanguage::English;
    FilterMode filter_mode = FilterMode::Nearest;
    CrtMode crt_mode = CrtMode::Off;
    AspectMode aspect_mode = AspectMode::Native;
    bool widescreen = false;
    bool free_play = false; ///< Board Free Play (writes 0xFF5460 each frame; verified on 961004)
    bool fullscreen = false;
    bool audio_muted = false;
    bool swap_pads = false;
    bool secret_roster = true;
    bool secret_boost = true;
    bool custom_colors = true; ///< 6-Button Custom Character Colors (LP..HK + LB/LT preview)
    i8 stage_select = -1;      ///< Stage Select (-1 = AUTO/Arcade, 0..10 = Capcom Stage ID 0x00..0x0A)
    ParryMode parry_mode = ParryMode::Classic;
    TrainingMode training_mode = TrainingMode::Off;
    bool training_hitboxes = false;
    bool training_inputs = true;
    bool training_framedata = true;
    DummyGuardMode training_guard = DummyGuardMode::Off;       ///< Training 2.0 Auto-Block (Spec 026)
    DummySlotMode training_dummy_slot = DummySlotMode::Slot1;  ///< Training 2.0 Dummy Slot / Random (Spec 026)
    TeamMode team_mode = TeamMode::Arcade2v2;
    AirDashMode air_dash_mode = AirDashMode::EightWay;
    RollMode roll_mode = RollMode::KofGuard; ///< KOF Roll / Guard Cancel Roll (Spec 020; ON by default)
    ComboBreakerMode combo_breaker_mode = ComboBreakerMode::On; ///< Combo Breaker MP+MK (Spec 021; ON by default)
    bool auto_replay = true; ///< Auto-record Arcade/VS & Online matches to .xvsrep (Spec 025; keeps last 50)
    std::array<GamepadButtonMap, 2> pad_maps{
        GamepadButtonMap::default_capcom(),
        GamepadButtonMap::default_capcom()
    };
    std::array<KeyboardButtonMap, 2> key_maps{
        KeyboardButtonMap::default_p1(),
        KeyboardButtonMap::default_p2()
    };
    /// Enabled `[section]` names from `extracted/xmvsf_patches.ini` (off by default, RF-03).
    std::vector<std::string> enabled_patch_sections;
};

[[nodiscard]] bool load_runtime_config(const std::filesystem::path& path, RuntimeConfig& out) noexcept;
[[nodiscard]] bool save_runtime_config(const std::filesystem::path& path, const RuntimeConfig& cfg) noexcept;

/// Actions emitted by `OverlayMenu` back to the runtime host.
enum class MenuAction : u8 {
    None = 0,
    Resume,
    SettingsChanged,
    SaveState,
    LoadState,
    Screenshot,
    EnterTestMenu,
    ResetGame,
    QuitGame,
    PlayReplay,
    DeleteReplay,
    StartTasMode,
};

/// Lightweight replay row supplied by the runtime host for the in-game `REPLAYS / TAS` submenu.
struct MenuReplayItem {
    std::filesystem::path path;
    std::string label;
    std::string meta;
};

/// Live runtime status displayed inside the Pause Menu footer / items.
struct MenuStatusInfo {
    bool has_savestate = false;
    u64 saved_frame = 0;
    bool audio_available = false;
    std::string pad_summary;
    std::size_t native_func_count = 0;
};

/// In-game arcade Pause Menu OSD + 2-second Start-hold detector (pure software RGBA8 renderer).
///
/// - Hold P1/P2 Start (gamepad or keyboard) for 2.0 seconds (120 frames @ 59.64 Hz) at any time
///   (title, character select, or live fight) to pause and open the modal settings overlay.
/// - Also supports instant open/close via `toggle()`.
/// - Navigable with Gamepad D-Pad/Analog + A/B/Start OR Keyboard WASD/Arrows + Enter/ESC.
class OverlayMenu {
public:
    static constexpr int kCanvasWidth  = 384;
    static constexpr int kCanvasHeight = 224;
    static constexpr int kHoldTriggerFrames = 120; // 2.0 seconds @ ~60 Hz
    static constexpr int kHoldShowBarFrames = 20;  // Show "HOLD START" bar after ~0.33s

    OverlayMenu() = default;

    [[nodiscard]] bool is_open() const noexcept { return open_; }
    void open() noexcept;
    void close() noexcept;
    void toggle() noexcept;

    /// Call once per frame during active gameplay to detect a 3-second Start hold.
    /// Returns true on the exact frame the menu opens.
    [[nodiscard]] bool update_gameplay_hold(bool start_held) noexcept;

    /// True if either the Pause Menu OR the "HOLD START..." progress indicator should be composited.
    [[nodiscard]] bool needs_overlay() const noexcept {
        return open_ || hold_frames_ >= kHoldShowBarFrames;
    }

    /// Processes gamepad + keyboard navigation while the menu is open (edge-triggered with repeat).
    /// Pass `captured_ctrl` when `is_capturing_button()` is true (Gamepad mode),
    /// or `captured_scancode` when `is_capturing_key()` is true (Keyboard mode).
    [[nodiscard]] MenuAction update_menu_input(
        const InputState& inp,
        bool key_confirm,
        bool key_cancel,
        RuntimeConfig& cfg,
        PadControl captured_ctrl = PadControl::None,
        int captured_scancode = 0,
        bool key_delete = false) noexcept;

    [[nodiscard]] bool is_in_button_config() const noexcept { return open_ && in_btn_config_; }
    [[nodiscard]] bool is_capturing_button() const noexcept { return open_ && in_btn_config_ && capturing_ && !btn_is_keyboard_; }
    [[nodiscard]] bool is_capturing_key() const noexcept { return open_ && in_btn_config_ && capturing_ && btn_is_keyboard_; }
    [[nodiscard]] bool is_capturing_any() const noexcept { return open_ && in_btn_config_ && capturing_; }
    [[nodiscard]] int button_config_player() const noexcept { return btn_player_; }
    [[nodiscard]] bool is_in_patch_menu() const noexcept { return open_ && in_patch_menu_; }
    [[nodiscard]] bool is_in_replay_menu() const noexcept { return open_ && in_replay_menu_; }
    [[nodiscard]] const std::filesystem::path& selected_replay_path() const noexcept {
        return selected_replay_path_;
    }
    void set_replay_entries(std::vector<MenuReplayItem> entries) {
        replay_entries_ = std::move(entries);
        const int max_idx = static_cast<int>(replay_entries_.size()) + 1;
        if (replay_selected_ > max_idx) replay_selected_ = max_idx;
        if (replay_selected_ < 0) replay_selected_ = 0;
        replay_delete_confirm_idx_ = -1;
    }
    void set_default_controls_keyboard(bool use_keyboard) noexcept {
        player_has_gamepad_[0] = !use_keyboard;
        player_has_gamepad_[1] = !use_keyboard;
    }
    void set_player_gamepads_connected(bool p1_has_pad, bool p2_has_pad) noexcept {
        player_has_gamepad_[0] = p1_has_pad;
        player_has_gamepad_[1] = p2_has_pad;
    }

    /// Registers the available `[section]` names parsed from `extracted/xmvsf_patches.ini` (RF-03).
    void set_patch_sections(std::vector<std::string> names) {
        patch_sections_ = std::move(names);
        patch_selected_ = 0;
    }

    /// Renders either the full Pause Menu modal or the compact "HOLD START" progress HUD into RGBA8 pixels.
    void render_rgba(
        const RuntimeConfig& cfg,
        const MenuStatusInfo& status,
        std::vector<u8>& out_rgba) const;

    [[nodiscard]] int selected_index() const noexcept { return selected_; }
    [[nodiscard]] int hold_frames() const noexcept { return hold_frames_; }
    void set_toast(const std::string& msg, int duration_frames = 120) {
        toast_msg_ = msg;
        toast_timer_ = duration_frames;
    }

private:
    static constexpr int kItemCount = 33;
    static constexpr int kVisibleRows = 17;
    static constexpr int kBtnConfigPadItems = 18; // Player + Device + 14 pad actions + Reset + Back
    static constexpr int kBtnConfigKeyItems = 18; // Player + Device + 14 key actions + Reset + Back
    static constexpr int kBtnVisibleRows = 13;
    static constexpr int kCaptureTimeoutFrames = 300; // 5.0 seconds @ ~60 Hz

    [[nodiscard]] int btn_config_item_count() const noexcept {
        return btn_is_keyboard_ ? kBtnConfigKeyItems : kBtnConfigPadItems;
    }

    [[nodiscard]] MenuAction activate_or_adjust(int item, int dir, RuntimeConfig& cfg) noexcept;
    [[nodiscard]] MenuAction activate_or_adjust_btn_config(int item, int dir, RuntimeConfig& cfg) noexcept;
    [[nodiscard]] MenuAction activate_or_adjust_patch_menu(int item, int dir, RuntimeConfig& cfg) noexcept;
    [[nodiscard]] MenuAction activate_or_adjust_replay_menu(int item, int dir) noexcept;

    bool open_ = false;
    bool in_btn_config_ = false;
    bool in_patch_menu_ = false;
    bool in_replay_menu_ = false;
    bool capturing_ = false;
    bool btn_is_keyboard_ = false;
    std::array<bool, 2> player_has_gamepad_{true, true};
    int btn_player_ = 0; // 0 = P1, 1 = P2
    int btn_selected_ = 0;
    mutable int btn_scroll_ = 0;
    int patch_selected_ = 0;
    mutable int patch_scroll_ = 0;
    std::vector<std::string> patch_sections_;
    int replay_selected_ = 0;
    mutable int replay_scroll_ = 0;
    int replay_delete_confirm_idx_ = -1;
    std::vector<MenuReplayItem> replay_entries_;
    std::filesystem::path selected_replay_path_;
    int capture_timeout_ = 0;
    int selected_ = 0;
    mutable int scroll_offset_ = 0;
    int hold_frames_ = 0;
    bool wait_start_release_ = false;

    // Edge/repeat tracking for crisp menu navigation
    bool prev_up_ = false;
    bool prev_down_ = false;
    bool prev_left_ = false;
    bool prev_right_ = false;
    bool prev_confirm_ = false;
    bool prev_cancel_ = false;
    bool prev_delete_ = false;
    int repeat_timer_ = 0;

    mutable std::string toast_msg_;
    mutable int toast_timer_ = 0;
};

} // namespace xmvsf::hal
