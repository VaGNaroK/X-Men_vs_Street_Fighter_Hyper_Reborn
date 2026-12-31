#include "xmvsf/net/online_overlay.hpp"

#include "xmvsf/hal/arcade_text.hpp"
#include "xmvsf/hal/country_flags.hpp"

#include <algorithm>
#include <cstdio>

namespace xmvsf::net {

namespace {

inline void blend_px(std::vector<u8>& rgba, int w, int h, int x, int y, u8 r, u8 g, u8 b, u8 a) noexcept {
    if (x < 0 || y < 0 || x >= w || y >= h || a == 0u) return;
    const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                             static_cast<std::size_t>(x)) * 4u;
    if (off + 3u >= rgba.size()) return;
    if (a == 255u || rgba[off + 3u] == 0u) {
        rgba[off + 0u] = r;
        rgba[off + 1u] = g;
        rgba[off + 2u] = b;
        rgba[off + 3u] = a;
        return;
    }
    const u32 ia = 255u - a;
    rgba[off + 0u] = static_cast<u8>((static_cast<u32>(r) * a + static_cast<u32>(rgba[off + 0u]) * ia) / 255u);
    rgba[off + 1u] = static_cast<u8>((static_cast<u32>(g) * a + static_cast<u32>(rgba[off + 1u]) * ia) / 255u);
    rgba[off + 2u] = static_cast<u8>((static_cast<u32>(b) * a + static_cast<u32>(rgba[off + 2u]) * ia) / 255u);
    rgba[off + 3u] = static_cast<u8>(std::min<u32>(255u, static_cast<u32>(rgba[off + 3u]) + a));
}

inline void fill_box(std::vector<u8>& rgba, int w, int h, int x0, int y0, int bw, int bh,
                     u8 r, u8 g, u8 b, u8 a) noexcept {
    for (int y = y0; y < y0 + bh; ++y) {
        for (int x = x0; x < x0 + bw; ++x) {
            blend_px(rgba, w, h, x, y, r, g, b, a);
        }
    }
}

inline void draw_rect_border(std::vector<u8>& rgba, int w, int h, int x0, int y0, int bw, int bh,
                             u8 r, u8 g, u8 b, u8 a) noexcept {
    fill_box(rgba, w, h, x0, y0, bw, 1, r, g, b, a);
    fill_box(rgba, w, h, x0, y0 + bh - 1, bw, 1, r, g, b, a);
    fill_box(rgba, w, h, x0, y0, 1, bh, r, g, b, a);
    fill_box(rgba, w, h, x0 + bw - 1, y0, 1, bh, r, g, b, a);
}

// Compact 5x7 pixel font for crisp table rows inside 384x224
struct SmallGlyph { char ch; u8 rows[7]; };
constexpr SmallGlyph kSmallFont[] = {
    {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}}, {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}}, {'D', {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
    {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}}, {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}}, {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}}, {'J', {0x07,0x02,0x02,0x02,0x12,0x12,0x0C}},
    {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}}, {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}}, {'N', {0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
    {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
    {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}}, {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}}, {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
    {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}}, {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}}, {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
    {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}}, {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
    {'2', {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}}, {'3', {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}},
    {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}}, {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
    {'6', {0x0E,0x10,0x1E,0x11,0x11,0x11,0x0E}}, {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
    {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}}, {'9', {0x0E,0x11,0x11,0x0F,0x01,0x01,0x0E}},
    {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}}, {'_', {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}},
    {':', {0x00,0x04,0x04,0x00,0x04,0x04,0x00}}, {'.', {0x00,0x00,0x00,0x00,0x00,0x04,0x04}},
    {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}}, {'!', {0x04,0x04,0x04,0x04,0x04,0x00,0x04}},
    {'[', {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}}, {']', {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}},
    {'(', {0x02,0x04,0x08,0x08,0x08,0x04,0x02}}, {')', {0x08,0x04,0x02,0x02,0x02,0x04,0x08}},
    {'|', {0x04,0x04,0x04,0x04,0x04,0x04,0x04}}, {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
};

void draw_small_text(std::vector<u8>& rgba, int w, int h, int x0, int y0,
                     const std::string& text, u8 r, u8 g, u8 b) noexcept {
    int cx = x0;
    for (char raw_ch : text) {
        const char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(raw_ch)));
        const SmallGlyph* gl = nullptr;
        for (const auto& item : kSmallFont) {
            if (item.ch == ch) { gl = &item; break; }
        }
        if (gl != nullptr) {
            for (int ry = 0; ry < 7; ++ry) {
                for (int rx = 0; rx < 5; ++rx) {
                    if ((gl->rows[ry] & (1u << (4 - rx))) != 0u) {
                        blend_px(rgba, w, h, cx + rx + 1, y0 + ry + 1, 0u, 0u, 0u, 220u);
                        blend_px(rgba, w, h, cx + rx, y0 + ry, r, g, b, 255u);
                    }
                }
            }
        }
        cx += 6;
    }
}

} // namespace

OnlineUiAction OnlineOverlay::update_lobby_input(
    bool up_edge,
    bool down_edge,
    bool confirm_edge,
    bool block_edge,
    bool cancel_edge,
    const LobbyClient& lobby,
    const PlayerIdentity& self_id,
    bool left_edge,
    bool right_edge,
    bool chat_edge) {
    if (!lobby_open_) return OnlineUiAction::None;
    if (cancel_edge) {
        lobby_open_ = false;
        return OnlineUiAction::CloseLobby;
    }

    if (left_edge) {
        quick_chat_idx_ = static_cast<u8>((quick_chat_idx_ + LobbyClient::kQuickChatCount - 1u) % LobbyClient::kQuickChatCount);
    }
    if (right_edge) {
        quick_chat_idx_ = static_cast<u8>((quick_chat_idx_ + 1u) % LobbyClient::kQuickChatCount);
    }
    if (chat_edge && lobby.is_registered()) {
        return OnlineUiAction::SendQuickChat;
    }

    const auto& plist = lobby.players();
    const int count = static_cast<int>(plist.size());
    if (count > 0) {
        if (up_edge) selected_idx_ = (selected_idx_ - 1 + count) % count;
        if (down_edge) selected_idx_ = (selected_idx_ + 1) % count;
        selected_idx_ = std::clamp(selected_idx_, 0, count - 1);
        const auto& target = plist[static_cast<std::size_t>(selected_idx_)];
        if (target.pid_hex != self_id.player_id_hex) {
            if (block_edge) {
                selected_pid_ = target.pid_hex;
                selected_nick_ = target.nickname;
                return OnlineUiAction::ToggleBlock;
            }
            if (confirm_edge) {
                selected_pid_ = target.pid_hex;
                selected_nick_ = target.nickname;
                if (target.status == LobbyPlayerStatus::InMatch && target.match_id != 0u) {
                    return OnlineUiAction::SpectateMatch;
                }
                return OnlineUiAction::SendChallenge;
            }
        }
    } else {
        selected_idx_ = 0;
    }
    return OnlineUiAction::None;
}

bool OnlineOverlay::needs_render(
    const LobbyClient& lobby,
    const NetplaySession& netplay,
    const SpectatorReceiver* spectator) const noexcept {
    return lobby_open_ ||
           lobby.incoming_challenge().has_value() ||
           netplay.is_active() ||
           (spectator != nullptr && spectator->is_active());
}

void OnlineOverlay::update_match_score(
    bool in_game,
    u16 game_mode,
    u8 active_players,
    u8 round_state,
    u32 p1_total_hp,
    u32 p2_total_hp) noexcept {
    if (!in_game || game_mode != 0x0008u || active_players != 0x03u) {
        prev_round_state_ = round_state;
        match_win_latched_ = false;
        return;
    }
    if (round_state == 0x08u) {
        match_win_latched_ = false;
    } else if (prev_round_state_ == 0x08u && round_state == 0x0Au && !match_win_latched_) {
        match_win_latched_ = true;
        if (p1_total_hp > p2_total_hp) {
            ++p1_wins_;
        } else if (p2_total_hp > p1_total_hp) {
            ++p2_wins_;
        }
    }
    prev_round_state_ = round_state;
}

void OnlineOverlay::render_rgba(
    int canvas_w,
    int canvas_h,
    u64 now_ms,
    const PlayerIdentity& self_id,
    bool accept_arcade_challenges,
    const LobbyClient& lobby,
    const NetplaySession& netplay,
    std::vector<u8>& out_rgba,
    bool clear_canvas,
    const SpectatorReceiver* spectator) const {
    if (canvas_w <= 0 || canvas_h <= 0) return;
    const std::size_t needed = static_cast<std::size_t>(canvas_w) * static_cast<std::size_t>(canvas_h) * 4u;
    if (clear_canvas || out_rgba.size() != needed) {
        out_rgba.assign(needed, 0u);
    }

    const int ox = (canvas_w - 384) / 2;

    // 1. Compact centered Online Scoreboard HUD (sits cleanly above the timer without covering names/HP)
    if (netplay.is_active()) {
        const auto st = netplay.stats();
        const int cx = ox + 192;
        constexpr int kBarY = 1;
        constexpr int kBarH = 13;

        if (st.desync_detected) {
            char msg[48]{};
            std::snprintf(msg, sizeof(msg), "DESYNC F%llu!", static_cast<unsigned long long>(st.desync_frame));
            const int tw = static_cast<int>(std::string_view(msg).size()) * 6;
            const int bw = tw + 16;
            const int bx = cx - bw / 2;
            fill_box(out_rgba, canvas_w, canvas_h, bx, kBarY, bw, kBarH, 48u, 10u, 14u, 225u);
            draw_rect_border(out_rgba, canvas_w, canvas_h, bx, kBarY, bw, kBarH, 255u, 70u, 70u, 245u);
            draw_small_text(out_rgba, canvas_w, canvas_h, bx + 8, kBarY + 3, msg, 255u, 90u, 90u);
        } else if (st.state != NetplayState::Running) {
            const std::string& msg = st.status_text.empty() ? std::string("CONNECTING...") : st.status_text;
            const int tw = static_cast<int>(msg.size()) * 6;
            const int bw = std::min(260, tw + 16);
            const int bx = cx - bw / 2;
            fill_box(out_rgba, canvas_w, canvas_h, bx, kBarY, bw, kBarH, 10u, 16u, 32u, 215u);
            draw_rect_border(out_rgba, canvas_w, canvas_h, bx, kBarY, bw, kBarH, 255u, 210u, 80u, 235u);
            draw_small_text(out_rgba, canvas_w, canvas_h, bx + 8, kBarY + 3, msg, 255u, 220u, 110u);
        } else {
            auto clamp_nick = [](const std::string& s, const char* fallback) -> std::string {
                if (s.empty()) return fallback;
                return (s.size() > 10u) ? s.substr(0u, 10u) : s;
            };
            const std::string p1_cc = st.is_host ? st.local_country : st.remote_country;
            const std::string p1_nk = clamp_nick(st.is_host ? st.local_nick : st.remote_nick, "P1");
            const std::string p2_cc = st.is_host ? st.remote_country : st.local_country;
            const std::string p2_nk = clamp_nick(st.is_host ? st.remote_nick : st.local_nick, "P2");
            const std::string p1_sc = std::to_string(p1_wins_);
            const std::string p2_sc = std::to_string(p2_wins_);

            constexpr int kFlagW = 16;
            constexpr int kPadX  = 4;
            constexpr int kFlagGap = 3;
            constexpr int kScoreGap = 4;
            constexpr int kSepW = 10; // centered "-"

            const int p1_nk_w = static_cast<int>(p1_nk.size()) * 6;
            const int p1_sc_w = static_cast<int>(p1_sc.size()) * 6;
            const int p2_sc_w = static_cast<int>(p2_sc.size()) * 6;
            const int p2_nk_w = static_cast<int>(p2_nk.size()) * 6;

            const int left_w  = kPadX + 8 + kFlagW + kFlagGap + p1_nk_w + kScoreGap + p1_sc_w + 3;
            const int right_w = 3 + p2_sc_w + kScoreGap + p2_nk_w + kFlagGap + kFlagW + kPadX;
            const int half_w  = std::max(left_w, right_w);
            const int bw      = half_w * 2 + kSepW;
            const int bx      = cx - bw / 2;

            fill_box(out_rgba, canvas_w, canvas_h, bx, kBarY, bw, kBarH, 8u, 14u, 28u, 205u);
            draw_rect_border(out_rgba, canvas_w, canvas_h, bx, kBarY, bw, kBarH, 72u, 200u, 255u, 225u);

            // Discreet connection signal dot (green <75ms, yellow 75..140ms, red >140ms) — zero debug text!
            u8 dot_r = 56u, dot_g = 232u, dot_b = 120u;
            if (st.rtt_ms > 140u) {
                const bool pulse = (st.rtt_ms > 220u) && (((now_ms / 250u) & 1u) != 0u);
                dot_r = pulse ? 255u : 230u; dot_g = pulse ? 120u : 64u; dot_b = 64u;
            } else if (st.rtt_ms >= 75u) {
                dot_r = 255u; dot_g = 208u; dot_b = 56u;
            }
            const int dot_x = bx + 4;
            const int dot_y = kBarY + 4;
            fill_box(out_rgba, canvas_w, canvas_h, dot_x - 1, dot_y - 1, 7, 7, 4u, 8u, 18u, 230u);
            fill_box(out_rgba, canvas_w, canvas_h, dot_x, dot_y, 5, 5, dot_r, dot_g, dot_b, 255u);

            // Center separator "-"
            draw_small_text(out_rgba, canvas_w, canvas_h, cx - 2, kBarY + 3, "-", 130u, 215u, 255u);

            // Left side (right-aligned toward center): [FLAG] VAGNAROK 3
            const int p1_sc_x = cx - kSepW / 2 - 3 - p1_sc_w;
            const int p1_nk_x = p1_sc_x - kScoreGap - p1_nk_w;
            const int p1_fl_x = p1_nk_x - kFlagGap - kFlagW;
            hal::draw_country_flag_rgba(out_rgba, canvas_w, canvas_h, p1_fl_x, kBarY + 1, p1_cc.empty() ? "XX" : p1_cc);
            draw_small_text(out_rgba, canvas_w, canvas_h, p1_nk_x, kBarY + 3, p1_nk, 255u, 235u, 110u);
            draw_small_text(out_rgba, canvas_w, canvas_h, p1_sc_x, kBarY + 3, p1_sc, 255u, 255u, 255u);

            // Right side (left-aligned from center): 2 KALLEW [FLAG]
            const int p2_sc_x = cx + kSepW / 2 + 3;
            const int p2_nk_x = p2_sc_x + p2_sc_w + kScoreGap;
            const int p2_fl_x = p2_nk_x + p2_nk_w + kFlagGap;
            draw_small_text(out_rgba, canvas_w, canvas_h, p2_sc_x, kBarY + 3, p2_sc, 255u, 255u, 255u);
            draw_small_text(out_rgba, canvas_w, canvas_h, p2_nk_x, kBarY + 3, p2_nk, 120u, 225u, 255u);
            hal::draw_country_flag_rgba(out_rgba, canvas_w, canvas_h, p2_fl_x, kBarY + 1, p2_cc.empty() ? "XX" : p2_cc);
        }
    } else if (spectator != nullptr && spectator->is_active()) {
        // 1b. Spectator Mode compact top HUD bar (buffering / live scoreboard)
        const int cx = ox + 192;
        constexpr int kBarY = 1;
        constexpr int kBarH = 13;
        const auto& si = spectator->info();
        if (spectator->is_buffering()) {
            char msg[64]{};
            if (!spectator->is_synced()) {
                std::snprintf(msg, sizeof(msg), "SPEC SYNC %u%%  (ESC:EXIT)",
                              static_cast<unsigned>(spectator->snapshot_progress_pct()));
            } else {
                std::snprintf(msg, sizeof(msg), "SPEC BUFFER %zu/%zuF  (ESC:EXIT)",
                              spectator->buffered_frames(), SpectatorReceiver::kTargetBufferFrames);
            }
            const int tw = static_cast<int>(std::string_view(msg).size()) * 6;
            const int bw = std::min(300, tw + 16);
            const int bx = cx - bw / 2;
            fill_box(out_rgba, canvas_w, canvas_h, bx, kBarY, bw, kBarH, 14u, 12u, 36u, 225u);
            draw_rect_border(out_rgba, canvas_w, canvas_h, bx, kBarY, bw, kBarH, 180u, 120u, 255u, 240u);
            draw_small_text(out_rgba, canvas_w, canvas_h, bx + 8, kBarY + 3, msg, 220u, 190u, 255u);
        } else {
            auto clamp_nick = [](const std::string& s, const char* fallback) -> std::string {
                if (s.empty()) return fallback;
                return (s.size() > 9u) ? s.substr(0u, 9u) : s;
            };
            const std::string p1_nk = clamp_nick(si.p1_nick, "P1");
            const std::string p2_nk = clamp_nick(si.p2_nick, "P2");
            const std::string p1_sc = std::to_string(p1_wins_);
            const std::string p2_sc = std::to_string(p2_wins_);
            const int p1_w = 16 + 3 + static_cast<int>(p1_nk.size()) * 6 + 4 + static_cast<int>(p1_sc.size()) * 6;
            const int p2_w = static_cast<int>(p2_sc.size()) * 6 + 4 + static_cast<int>(p2_nk.size()) * 6 + 3 + 16;
            const int bw = 34 + p1_w + 14 + p2_w + 8;
            const int bx = cx - bw / 2;
            fill_box(out_rgba, canvas_w, canvas_h, bx, kBarY, bw, kBarH, 14u, 10u, 32u, 215u);
            draw_rect_border(out_rgba, canvas_w, canvas_h, bx, kBarY, bw, kBarH, 192u, 120u, 255u, 235u);
            draw_small_text(out_rgba, canvas_w, canvas_h, bx + 4, kBarY + 3, "SPEC", 210u, 140u, 255u);
            int cur_x = bx + 34;
            hal::draw_country_flag_rgba(out_rgba, canvas_w, canvas_h, cur_x, kBarY + 1, si.p1_country.empty() ? "XX" : si.p1_country);
            cur_x += 19;
            draw_small_text(out_rgba, canvas_w, canvas_h, cur_x, kBarY + 3, p1_nk, 255u, 235u, 110u);
            cur_x += static_cast<int>(p1_nk.size()) * 6 + 4;
            draw_small_text(out_rgba, canvas_w, canvas_h, cur_x, kBarY + 3, p1_sc, 255u, 255u, 255u);
            cur_x += static_cast<int>(p1_sc.size()) * 6 + 4;
            draw_small_text(out_rgba, canvas_w, canvas_h, cur_x, kBarY + 3, "-", 180u, 150u, 255u);
            cur_x += 10;
            draw_small_text(out_rgba, canvas_w, canvas_h, cur_x, kBarY + 3, p2_sc, 255u, 255u, 255u);
            cur_x += static_cast<int>(p2_sc.size()) * 6 + 4;
            draw_small_text(out_rgba, canvas_w, canvas_h, cur_x, kBarY + 3, p2_nk, 120u, 225u, 255u);
            cur_x += static_cast<int>(p2_nk.size()) * 6 + 3;
            hal::draw_country_flag_rgba(out_rgba, canvas_w, canvas_h, cur_x, kBarY + 1, si.p2_country.empty() ? "XX" : si.p2_country);
        }
    }

    // 2. Live Arcade "HERE COMES A NEW CHALLENGER!" top banner
    if (const auto& inc = lobby.incoming_challenge(); inc.has_value()) {
        ++banner_age_;
        const int bx = ox + 34;
        const int by = 18;
        const int bw = 316;
        const int bh = 44;
        fill_box(out_rgba, canvas_w, canvas_h, bx, by, bw, bh, 12u, 16u, 36u, 235u);
        draw_rect_border(out_rgba, canvas_w, canvas_h, bx, by, bw, bh, 255u, 210u, 52u, 255u);
        hal::draw_xmvsf_speed_bars(out_rgba, canvas_w, canvas_h, bx + 6, by + 6, 304, true, 220u, true);
        hal::draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, bx + 92, by + 4,
                                    "NEW CHALLENGER!", hal::ArcadeTextPalette::GoldFire, 1, banner_age_, 255u);

        hal::draw_country_flag_rgba(out_rgba, canvas_w, canvas_h, bx + 14, by + 18, inc->from_country);
        char line1[80]{};
        std::snprintf(line1, sizeof(line1), "%s [%s]  %s  DELAY:%uF",
                      inc->from_nick.c_str(), inc->from_country.c_str(),
                      (inc->team_mode != 0u ? "3V3" : "2V2"),
                      static_cast<unsigned>(inc->input_delay));
        draw_small_text(out_rgba, canvas_w, canvas_h, bx + 34, by + 20, line1, 255u, 255u, 255u);

        const u64 rem_s = (inc->expires_at_ms > now_ms) ? ((inc->expires_at_ms - now_ms + 999u) / 1000u) : 0u;
        char line2[80]{};
        std::snprintf(line2, sizeof(line2), "[START] ACCEPT   [BACK] DECLINE   (%lluS)",
                      static_cast<unsigned long long>(rem_s));
        draw_small_text(out_rgba, canvas_w, canvas_h, bx + 28, by + 33, line2, 130u, 248u, 180u);
    } else {
        banner_age_ = 0;
    }

    // 3. In-Game Online Challengers Lobby Modal (F1 / Pause Menu)
    if (!lobby_open_) return;

    const int mx = ox + 20;
    const int my = 16;
    const int mw = 344;
    const int mh = 192;
    fill_box(out_rgba, canvas_w, canvas_h, mx, my, mw, mh, 10u, 14u, 30u, 240u);
    draw_rect_border(out_rgba, canvas_w, canvas_h, mx, my, mw, mh, 76u, 210u, 255u, 255u);
    draw_rect_border(out_rgba, canvas_w, canvas_h, mx + 2, my + 2, mw - 4, mh - 4, 255u, 200u, 48u, 200u);

    hal::draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, mx + 82, my + 6,
                                "ONLINE CHALLENGERS", hal::ArcadeTextPalette::ElectricCyan, 1, -1, 255u);

    // Self identity bar
    fill_box(out_rgba, canvas_w, canvas_h, mx + 8, my + 21, mw - 16, 17, 20u, 32u, 64u, 230u);
    hal::draw_country_flag_rgba(out_rgba, canvas_w, canvas_h, mx + 12, my + 24, self_id.country);
    char self_hdr[96]{};
    const std::string short_id = (self_id.player_id_hex.size() >= 8u)
        ? self_id.player_id_hex.substr(0u, 8u) : self_id.player_id_hex;
    std::snprintf(self_hdr, sizeof(self_hdr), "%s ID:%s ARCADE:%s",
                  self_id.nickname.c_str(), short_id.c_str(),
                  accept_arcade_challenges ? "ON" : "OFF");
    draw_small_text(out_rgba, canvas_w, canvas_h, mx + 32, my + 26, self_hdr, 255u, 232u, 120u);

    // Column headers
    draw_small_text(out_rgba, canvas_w, canvas_h, mx + 12, my + 43, "FLAG PLAYER", 140u, 195u, 255u);
    draw_small_text(out_rgba, canvas_w, canvas_h, mx + 168, my + 43, "MODE", 140u, 195u, 255u);
    draw_small_text(out_rgba, canvas_w, canvas_h, mx + 204, my + 43, "PING", 140u, 195u, 255u);
    draw_small_text(out_rgba, canvas_w, canvas_h, mx + 248, my + 43, "STATUS", 140u, 195u, 255u);

    const auto& plist = lobby.players();
    const auto& cfeed = lobby.chat_feed();
    const int kMaxVisible = cfeed.empty() ? 5 : 4;
    if (!lobby.is_connected()) {
        draw_small_text(out_rgba, canvas_w, canvas_h, mx + 24, my + 74,
                        "LOBBY OFFLINE. START LOBBY SERVER OR", 255u, 160u, 120u);
        draw_small_text(out_rgba, canvas_w, canvas_h, mx + 24, my + 88,
                        "SET --LOBBY IP:PORT IN LAUNCHER.", 220u, 220u, 220u);
    } else if (plist.empty()) {
        draw_small_text(out_rgba, canvas_w, canvas_h, mx + 44, my + 80,
                        "NO PLAYERS ONLINE YET...", 210u, 220u, 240u);
    } else {
        const int start_i = std::max(0, selected_idx_ - kMaxVisible + 1);
        for (int row = 0; row < kMaxVisible; ++row) {
            const int idx = start_i + row;
            if (idx >= static_cast<int>(plist.size())) break;
            const auto& pl = plist[static_cast<std::size_t>(idx)];
            const int ry = my + 54 + row * 16;
            const bool is_sel = (idx == selected_idx_);
            const bool is_self = (pl.pid_hex == self_id.player_id_hex);

            if (is_sel) {
                fill_box(out_rgba, canvas_w, canvas_h, mx + 8, ry - 1, mw - 16, 14, 44u, 82u, 148u, 235u);
                draw_rect_border(out_rgba, canvas_w, canvas_h, mx + 8, ry - 1, mw - 16, 14, 255u, 220u, 64u, 255u);
            } else if ((row & 1) == 1) {
                fill_box(out_rgba, canvas_w, canvas_h, mx + 8, ry - 1, mw - 16, 14, 16u, 22u, 44u, 170u);
            }

            hal::draw_country_flag_rgba(out_rgba, canvas_w, canvas_h, mx + 12, ry + 1, pl.country);
            const std::string disp_nick = is_self ? (pl.nickname + " (YOU)") : pl.nickname;
            draw_small_text(out_rgba, canvas_w, canvas_h, mx + 32, ry + 3, disp_nick,
                            is_sel ? 255u : 235u, is_sel ? 255u : 240u, is_sel ? 160u : 250u);
            draw_small_text(out_rgba, canvas_w, canvas_h, mx + 168, ry + 3,
                            pl.team_mode != 0u ? "3V3" : "2V2", 140u, 230u, 255u);

            char pbuf[16]{};
            std::snprintf(pbuf, sizeof(pbuf), "%uMS", pl.ping_ms);
            const u8 pr = (pl.ping_ms <= 60u) ? 110u : ((pl.ping_ms <= 120u) ? 255u : 255u);
            const u8 pg = (pl.ping_ms <= 60u) ? 245u : ((pl.ping_ms <= 120u) ? 215u : 100u);
            const u8 pb = (pl.ping_ms <= 60u) ? 140u : ((pl.ping_ms <= 120u) ? 80u : 90u);
            draw_small_text(out_rgba, canvas_w, canvas_h, mx + 204, ry + 3, pbuf, pr, pg, pb);

            const char* st_str = "FREE";
            u8 sr = 120u, sg = 245u, sb = 160u;
            if (!is_self && lobby.is_blocked(pl.pid_hex)) {
                st_str = "BLOCKED";
                sr = 255u; sg = 85u; sb = 85u;
            } else if (pl.status == LobbyPlayerStatus::InMatch) {
                st_str = "IN MATCH";
                sr = 255u; sg = 120u; sb = 110u;
            } else if (pl.status == LobbyPlayerStatus::Arcade) {
                st_str = pl.accept_challenges ? "ARCADE" : "BUSY";
                sr = pl.accept_challenges ? 255u : 160u;
                sg = pl.accept_challenges ? 220u : 160u;
                sb = pl.accept_challenges ? 100u : 170u;
            }
            draw_small_text(out_rgba, canvas_w, canvas_h, mx + 248, ry + 3, st_str, sr, sg, sb);
        }
    }

    // Quick Chat Feed (last 2 messages) + Quick Chat Selector Bar (Spec 027)
    if (!cfeed.empty()) {
        const std::size_t show_n = std::min<std::size_t>(cfeed.size(), 2u);
        const std::size_t base_i = cfeed.size() - show_n;
        for (std::size_t k = 0u; k < show_n; ++k) {
            const auto& cm = cfeed[base_i + k];
            const int cy = my + mh - 46 + static_cast<int>(k) * 10;
            char cbuf[80]{};
            const char* phrase = (cm.phrase_id < LobbyClient::kQuickChatCount)
                ? LobbyClient::kQuickChatPhrases[cm.phrase_id] : "";
            std::snprintf(cbuf, sizeof(cbuf), "[%s] %s: %s",
                          cm.country.c_str(), cm.nick.c_str(), phrase);
            draw_small_text(out_rgba, canvas_w, canvas_h, mx + 12, cy, cbuf, 235u, 245u, 175u);
        }
    }

    // Status / Quick Chat bar & footer hints
    const u8 mr = lobby.nick_in_use_error() ? 255u : 160u;
    const u8 mg = lobby.nick_in_use_error() ? 90u : 230u;
    const u8 mb = lobby.nick_in_use_error() ? 90u : 255u;
    if (lobby.nick_in_use_error() || !lobby.status_message().empty()) {
        // Show Quick Chat selector on the right of the status bar when connected & registered
        if (lobby.is_registered() && !lobby.nick_in_use_error()) {
            char qbuf[48]{};
            std::snprintf(qbuf, sizeof(qbuf), "CHAT:< %s > (MP/C)",
                          LobbyClient::kQuickChatPhrases[quick_chat_idx_ % LobbyClient::kQuickChatCount]);
            draw_small_text(out_rgba, canvas_w, canvas_h, mx + 12, my + mh - 24, qbuf, 120u, 245u, 210u);
        } else {
            draw_small_text(out_rgba, canvas_w, canvas_h, mx + 12, my + mh - 24, lobby.status_message(), mr, mg, mb);
        }
    }
    bool sel_in_match = false;
    if (selected_idx_ >= 0 && selected_idx_ < static_cast<int>(plist.size())) {
        const auto& sp = plist[static_cast<std::size_t>(selected_idx_)];
        sel_in_match = (sp.pid_hex != self_id.player_id_hex &&
                        sp.status == LobbyPlayerStatus::InMatch && sp.match_id != 0u);
    }
    const char* footer = (netplay.is_active() || (spectator != nullptr && spectator->is_active()))
        ? "SHIFT+F1:LEAVE MATCH  F1/ESC:CLOSE"
        : (sel_in_match
            ? "UP/DN:SEL LP:WATCH LT/RT:CHAT MP/C:SEND"
            : "UP/DN:SEL LP:CHAL HP/B:BLK LT/RT:CHAT");
    draw_small_text(out_rgba, canvas_w, canvas_h, mx + 12, my + mh - 12, footer, 180u, 195u, 220u);
}

} // namespace xmvsf::net
