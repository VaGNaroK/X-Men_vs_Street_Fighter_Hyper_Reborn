#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/net/lobby_client.hpp"
#include "xmvsf/net/netplay_session.hpp"
#include "xmvsf/net/player_identity.hpp"
#include "xmvsf/net/spectator.hpp"

#include <string>
#include <vector>

namespace xmvsf::net {

enum class OnlineUiAction : u8 {
    None = 0,
    SendChallenge,
    SpectateMatch,
    ToggleBlock,
    SendQuickChat,
    AcceptChallenge,
    DeclineChallenge,
    CloseLobby,
};

/// Renders the In-Game Online Challengers Lobby (`F1`), the live Arcade
/// `"NEW CHALLENGER!"` banner, and the compact GGPO Netplay HUD onto an RGBA8 canvas.
class OnlineOverlay {
public:
    OnlineOverlay() = default;

    [[nodiscard]] bool is_lobby_open() const noexcept { return lobby_open_; }
    void open_lobby() noexcept { lobby_open_ = true; }
    void close_lobby() noexcept { lobby_open_ = false; }
    void toggle_lobby() noexcept { lobby_open_ = !lobby_open_; }

    /// Processes edge-triggered navigation when the Lobby overlay is open.
    /// Returns `SendChallenge` or `ToggleBlock` with `selected_target_pid()`/`selected_target_nick()` populated.
    [[nodiscard]] OnlineUiAction update_lobby_input(
        bool up_edge,
        bool down_edge,
        bool confirm_edge,
        bool block_edge,
        bool cancel_edge,
        const LobbyClient& lobby,
        const PlayerIdentity& self_id,
        bool left_edge = false,
        bool right_edge = false,
        bool chat_edge = false);

    [[nodiscard]] const std::string& selected_target_pid() const noexcept { return selected_pid_; }
    [[nodiscard]] const std::string& selected_target_nick() const noexcept { return selected_nick_; }
    [[nodiscard]] u8 selected_quick_chat_id() const noexcept { return quick_chat_idx_; }

    /// Returns true if any online UI element needs compositing this frame.
    [[nodiscard]] bool needs_render(
        const LobbyClient& lobby,
        const NetplaySession& netplay,
        const SpectatorReceiver* spectator = nullptr) const noexcept;

    /// Resets the session win scoreboard (`0 - 0`) when starting or leaving an online match.
    void reset_match_score() noexcept {
        p1_wins_ = 0u;
        p2_wins_ = 0u;
        prev_round_state_ = 0u;
        match_win_latched_ = false;
    }

    /// Tracks P1/P2 match wins on the exact committed `round_state: 0x08 -> 0x0A` transition.
    void update_match_score(
        bool in_game,
        u16 game_mode,
        u8 active_players,
        u8 round_state,
        u32 p1_total_hp,
        u32 p2_total_hp) noexcept;

    [[nodiscard]] u32 p1_wins() const noexcept { return p1_wins_; }
    [[nodiscard]] u32 p2_wins() const noexcept { return p2_wins_; }

    /// Composites Lobby modal (if open), Arcade "NEW CHALLENGER!" banner (if incoming),
    /// and/or active Netplay scoreboard HUD onto `out_rgba` (384x224 or widescreen canvas).
    void render_rgba(
        int canvas_w,
        int canvas_h,
        u64 now_ms,
        const PlayerIdentity& self_id,
        bool accept_arcade_challenges,
        const LobbyClient& lobby,
        const NetplaySession& netplay,
        std::vector<u8>& out_rgba,
        bool clear_canvas = true,
        const SpectatorReceiver* spectator = nullptr) const;

private:
    bool lobby_open_ = false;
    int selected_idx_ = 0;
    u8 quick_chat_idx_ = 0u;
    std::string selected_pid_;
    std::string selected_nick_;
    mutable int banner_age_ = 0;
    u32 p1_wins_ = 0u;
    u32 p2_wins_ = 0u;
    u8 prev_round_state_ = 0u;
    bool match_win_latched_ = false;
};

} // namespace xmvsf::net
