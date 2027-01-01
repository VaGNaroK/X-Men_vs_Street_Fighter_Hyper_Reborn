#include "xmvsf/net/replay_player.hpp"

#include "xmvsf/hal/arcade_text.hpp"
#include "xmvsf/hal/country_flags.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>

namespace xmvsf::net {

namespace {

// Minimal 5x7 uppercase bitmap font (shared crisp style with online_overlay.cpp)
constexpr std::array<u8, 7> glyph5(char ch) noexcept {
    switch (ch) {
        case 'A': return {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11};
        case 'B': return {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E};
        case 'C': return {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E};
        case 'D': return {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E};
        case 'E': return {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F};
        case 'F': return {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10};
        case 'G': return {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F};
        case 'H': return {0x11,0x11,0x11,0x1F,0x11,0x11,0x11};
        case 'I': return {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E};
        case 'J': return {0x07,0x02,0x02,0x02,0x12,0x12,0x0C};
        case 'K': return {0x11,0x12,0x14,0x18,0x14,0x12,0x11};
        case 'L': return {0x10,0x10,0x10,0x10,0x10,0x10,0x1F};
        case 'M': return {0x11,0x1B,0x15,0x15,0x11,0x11,0x11};
        case 'N': return {0x11,0x19,0x15,0x13,0x11,0x11,0x11};
        case 'O': return {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E};
        case 'P': return {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10};
        case 'Q': return {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D};
        case 'R': return {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11};
        case 'S': return {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E};
        case 'T': return {0x1F,0x04,0x04,0x04,0x04,0x04,0x04};
        case 'U': return {0x11,0x11,0x11,0x11,0x11,0x11,0x0E};
        case 'V': return {0x11,0x11,0x11,0x11,0x11,0x0A,0x04};
        case 'W': return {0x11,0x11,0x11,0x15,0x15,0x1B,0x11};
        case 'X': return {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11};
        case 'Y': return {0x11,0x11,0x0A,0x04,0x04,0x04,0x04};
        case 'Z': return {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F};
        case '0': return {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E};
        case '1': return {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E};
        case '2': return {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F};
        case '3': return {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E};
        case '4': return {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02};
        case '5': return {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E};
        case '6': return {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E};
        case '7': return {0x1F,0x01,0x02,0x04,0x08,0x08,0x08};
        case '8': return {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E};
        case '9': return {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C};
        case ':': return {0x00,0x04,0x04,0x00,0x04,0x04,0x00};
        case '.': return {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C};
        case '/': return {0x01,0x01,0x02,0x04,0x08,0x10,0x10};
        case '-': return {0x00,0x00,0x00,0x1F,0x00,0x00,0x00};
        case '+': return {0x00,0x04,0x04,0x1F,0x04,0x04,0x00};
        case '[': return {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E};
        case ']': return {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E};
        case '!': return {0x04,0x04,0x04,0x04,0x04,0x00,0x04};
        default:  return {0x00,0x00,0x00,0x00,0x00,0x00,0x00};
    }
}

void put_px(std::vector<u8>& rgba, int w, int h, int x, int y, u8 r, u8 g, u8 b, u8 a) noexcept {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                             static_cast<std::size_t>(x)) * 4u;
    if (a == 255u) {
        rgba[off + 0u] = r;
        rgba[off + 1u] = g;
        rgba[off + 2u] = b;
        rgba[off + 3u] = 255u;
    } else if (a > 0u) {
        const u32 alpha = a;
        const u32 inv = 255u - alpha;
        rgba[off + 0u] = static_cast<u8>((static_cast<u32>(r) * alpha + static_cast<u32>(rgba[off + 0u]) * inv) / 255u);
        rgba[off + 1u] = static_cast<u8>((static_cast<u32>(g) * alpha + static_cast<u32>(rgba[off + 1u]) * inv) / 255u);
        rgba[off + 2u] = static_cast<u8>((static_cast<u32>(b) * alpha + static_cast<u32>(rgba[off + 2u]) * inv) / 255u);
        rgba[off + 3u] = static_cast<u8>(std::min<u32>(255u, static_cast<u32>(rgba[off + 3u]) + alpha));
    }
}

void fill_box(std::vector<u8>& rgba, int w, int h, int x0, int y0, int bw, int bh,
              u8 r, u8 g, u8 b, u8 a) noexcept {
    for (int y = y0; y < y0 + bh; ++y) {
        for (int x = x0; x < x0 + bw; ++x) {
            put_px(rgba, w, h, x, y, r, g, b, a);
        }
    }
}

void draw_border(std::vector<u8>& rgba, int w, int h, int x0, int y0, int bw, int bh,
                 u8 r, u8 g, u8 b, u8 a) noexcept {
    for (int x = x0; x < x0 + bw; ++x) {
        put_px(rgba, w, h, x, y0, r, g, b, a);
        put_px(rgba, w, h, x, y0 + bh - 1, r, g, b, a);
    }
    for (int y = y0; y < y0 + bh; ++y) {
        put_px(rgba, w, h, x0, y, r, g, b, a);
        put_px(rgba, w, h, x0 + bw - 1, y, r, g, b, a);
    }
}

void draw_small_text(std::vector<u8>& rgba, int w, int h, int x0, int y0,
                     std::string_view text, u8 r, u8 g, u8 b) noexcept {
    int cx = x0;
    for (char ch : text) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
        const auto rows = glyph5(ch);
        for (int ry = 0; ry < 7; ++ry) {
            for (int rx = 0; rx < 5; ++rx) {
                if ((rows[static_cast<std::size_t>(ry)] & (0x10u >> rx)) != 0u) {
                    put_px(rgba, w, h, cx + rx + 1, y0 + ry + 1, 0u, 0u, 0u, 220u);
                    put_px(rgba, w, h, cx + rx,     y0 + ry,     r, g, b, 255u);
                }
            }
        }
        cx += 6;
    }
}

const char* speed_label(ReplaySpeed s) noexcept {
    switch (s) {
        case ReplaySpeed::Quarter: return "0.25X";
        case ReplaySpeed::Half:    return "0.5X";
        case ReplaySpeed::Normal:  return "1X";
        case ReplaySpeed::Fast2x:  return "2X";
        case ReplaySpeed::Fast4x:  return "4X";
    }
    return "1X";
}

} // namespace

void ReplayPlayer::start(ReplayData data, const std::filesystem::path& source_path) {
    data_ = std::move(data);
    source_path_ = source_path;
    cursor_ = 0u;
    mode_ = ReplayMode::Watch;
    speed_ = ReplaySpeed::Normal;
    paused_ = false;
    step_once_ = false;
    slowmo_tick_ = 0u;
    show_hud_bar_ = true;
    keyframes_.clear();
    takeover_anchor_state_.reset();
    takeover_anchor_frame_ = 0u;
    tas_slots_.clear();
    set_toast("REPLAY STARTED", 90);
}

void ReplayPlayer::start_fresh_tas(const ReplayHeader& hdr, const FullMachineState* initial_state) {
    data_ = ReplayData{};
    data_.header = hdr;
    data_.header.kind = ReplayKind::TasMovie;
    data_.header.rerecord_count = 0u;
    if (initial_state != nullptr) {
        data_.initial_state = *initial_state;
        data_.header.has_initial_state = 1u;
    } else {
        data_.initial_state.reset();
        data_.header.has_initial_state = 0u;
    }
    source_path_.clear();
    cursor_ = 0u;
    mode_ = ReplayMode::TasRecord;
    speed_ = ReplaySpeed::Normal;
    paused_ = true; // Start paused for frame-by-frame TAS precision
    step_once_ = false;
    slowmo_tick_ = 0u;
    show_hud_bar_ = true;
    tas_control_mask_ = 3u;
    keyframes_.clear();
    takeover_anchor_state_.reset();
    tas_slots_.clear();
    set_toast("TAS STUDIO READY (PAUSED)", 120);
}

void ReplayPlayer::stop() noexcept {
    mode_ = ReplayMode::Inactive;
    paused_ = false;
    step_once_ = false;
    cursor_ = 0u;
    keyframes_.clear();
    takeover_anchor_state_.reset();
    tas_slots_.clear();
    data_ = ReplayData{};
    toast_msg_.clear();
    toast_timer_ = 0;
}

void ReplayPlayer::cycle_speed_faster() noexcept {
    const u8 cur = static_cast<u8>(speed_);
    if (cur < static_cast<u8>(ReplaySpeed::Fast4x)) {
        speed_ = static_cast<ReplaySpeed>(cur + 1u);
    }
    set_toast(std::string("SPEED ") + speed_label(speed_), 60);
}

void ReplayPlayer::cycle_speed_slower() noexcept {
    const u8 cur = static_cast<u8>(speed_);
    if (cur > static_cast<u8>(ReplaySpeed::Quarter)) {
        speed_ = static_cast<ReplaySpeed>(cur - 1u);
    }
    set_toast(std::string("SPEED ") + speed_label(speed_), 60);
}

void ReplayPlayer::maybe_capture_keyframe(const FullMachineState& state) {
    if (!is_active() || mode_ == ReplayMode::TakeoverP1 || mode_ == ReplayMode::TakeoverP2) return;
    if ((cursor_ % kKeyframeInterval) != 0u) return;
    if (!keyframes_.empty() && keyframes_.back().frame == cursor_) return;
    if (keyframes_.size() >= kMaxKeyframes) {
        keyframes_.erase(keyframes_.begin());
    }
    keyframes_.push_back(Keyframe{cursor_, state});
}

bool ReplayPlayer::rewind(const LoadStateFn& load_fn) {
    if (!is_active() || !load_fn) return false;
    if (mode_ == ReplayMode::TakeoverP1 || mode_ == ReplayMode::TakeoverP2) {
        return retry_takeover(load_fn);
    }
    // Find latest keyframe strictly before cursor_ (or at least 30f earlier if available)
    const u32 target_max = (cursor_ > 30u) ? (cursor_ - 30u) : 0u;
    for (auto it = keyframes_.rbegin(); it != keyframes_.rend(); ++it) {
        if (it->frame <= target_max) {
            if (!load_fn(it->state)) return false;
            cursor_ = it->frame;
            // Drop any keyframes after the rewound position
            while (!keyframes_.empty() && keyframes_.back().frame > cursor_) {
                keyframes_.pop_back();
            }
            if (mode_ == ReplayMode::TasRecord) {
                if (cursor_ < data_.frames.size()) {
                    data_.frames.resize(cursor_);
                    ++data_.header.rerecord_count;
                }
            }
            set_toast("REWIND F" + std::to_string(cursor_), 75);
            return true;
        }
    }
    return false;
}

void ReplayPlayer::begin_takeover(int player_idx, const FullMachineState& current_state) {
    if (!is_active()) return;
    takeover_anchor_state_ = current_state;
    takeover_anchor_frame_ = cursor_;
    mode_ = (player_idx == 0) ? ReplayMode::TakeoverP1 : ReplayMode::TakeoverP2;
    paused_ = false;
    speed_ = ReplaySpeed::Normal;
    set_toast(player_idx == 0 ? "TAKEOVER P1! [BKSP:RETRY]" : "TAKEOVER P2! [BKSP:RETRY]", 140);
}

bool ReplayPlayer::retry_takeover(const LoadStateFn& load_fn) {
    if (!takeover_anchor_state_.has_value() || !load_fn) return false;
    if (!load_fn(*takeover_anchor_state_)) return false;
    cursor_ = takeover_anchor_frame_;
    paused_ = false;
    set_toast("RETRY TAKEOVER F" + std::to_string(cursor_), 75);
    return true;
}

bool ReplayPlayer::resume_watch_from_takeover(const LoadStateFn& load_fn) {
    if (!takeover_anchor_state_.has_value() || !load_fn) return false;
    if (!load_fn(*takeover_anchor_state_)) return false;
    cursor_ = takeover_anchor_frame_;
    mode_ = ReplayMode::Watch;
    paused_ = false;
    set_toast("RESUMED REPLAY", 90);
    return true;
}

void ReplayPlayer::begin_tas_rerecord(u8 control_mask) {
    if (!is_active()) return;
    tas_control_mask_ = (control_mask == 0u) ? 3u : (control_mask & 3u);
    if (cursor_ < data_.frames.size()) {
        data_.frames.resize(cursor_);
    }
    while (!keyframes_.empty() && keyframes_.back().frame > cursor_) {
        keyframes_.pop_back();
    }
    ++data_.header.rerecord_count;
    data_.header.kind = ReplayKind::TasMovie;
    mode_ = ReplayMode::TasRecord;
    paused_ = true;
    set_toast("TAS RERECORD #" + std::to_string(data_.header.rerecord_count), 120);
}

bool ReplayPlayer::save_tas_slot(std::size_t slot, const FullMachineState& current_state) {
    if (!is_active() || slot >= kTasSlotCount) return false;
    if (tas_slots_.size() < kTasSlotCount) {
        tas_slots_.resize(kTasSlotCount);
    }
    auto& sl = tas_slots_[slot];
    sl.valid = true;
    sl.frame = cursor_;
    sl.state = current_state;
    const std::size_t prefix_len = std::min<std::size_t>(cursor_, data_.frames.size());
    sl.frames_prefix.assign(data_.frames.begin(),
                            data_.frames.begin() + static_cast<std::ptrdiff_t>(prefix_len));
    set_toast("SAVED TAS SLOT " + std::to_string(slot + 1u) + " (F" + std::to_string(cursor_) + ")", 90);
    return true;
}

bool ReplayPlayer::load_tas_slot(std::size_t slot, const LoadStateFn& load_fn) {
    if (!is_active() || slot >= kTasSlotCount || !load_fn) return false;
    if (slot >= tas_slots_.size() || !tas_slots_[slot].valid) {
        set_toast("TAS SLOT " + std::to_string(slot + 1u) + " EMPTY", 75);
        return false;
    }
    const auto& sl = tas_slots_[slot];
    if (!load_fn(sl.state)) return false;
    cursor_ = sl.frame;
    data_.frames = sl.frames_prefix;
    while (!keyframes_.empty() && keyframes_.back().frame > cursor_) {
        keyframes_.pop_back();
    }
    ++data_.header.rerecord_count;
    data_.header.kind = ReplayKind::TasMovie;
    mode_ = ReplayMode::TasRecord;
    paused_ = true;
    set_toast("LOADED SLOT " + std::to_string(slot + 1u) + " RR:" + std::to_string(data_.header.rerecord_count), 90);
    return true;
}

bool ReplayPlayer::save_tas_movie(
    const std::filesystem::path& dir,
    u32 final_crc32,
    std::filesystem::path* saved_path_out) {
    if (!is_active() || data_.frames.empty()) return false;
    data_.header.kind = ReplayKind::TasMovie;
    data_.header.created_unix_ts = static_cast<u64>(std::time(nullptr));
    data_.header.total_frames = static_cast<u32>(data_.frames.size());
    data_.header.final_crc32 = final_crc32;
    const std::filesystem::path out_path = dir / make_replay_filename(data_.header);
    if (!save_replay_file(out_path, data_)) {
        set_toast("FAILED TO SAVE TAS!", 120);
        return false;
    }
    if (saved_path_out) *saved_path_out = out_path;
    set_toast("SAVED TAS MOVIE!", 140);
    return true;
}

int ReplayPlayer::compute_steps_for_tick() noexcept {
    if (!is_active()) return 0;
    if (paused_) {
        if (step_once_) {
            step_once_ = false;
            return 1;
        }
        return 0;
    }
    switch (speed_) {
        case ReplaySpeed::Quarter:
            return ((slowmo_tick_++ & 3u) == 0u) ? 1 : 0;
        case ReplaySpeed::Half:
            return ((slowmo_tick_++ & 1u) == 0u) ? 1 : 0;
        case ReplaySpeed::Normal:
            return 1;
        case ReplaySpeed::Fast2x:
            return 2;
        case ReplaySpeed::Fast4x:
            return 4;
    }
    return 1;
}

std::optional<FrameInput> ReplayPlayer::next_frame_input(FrameInput live_local_input) {
    if (!is_active()) return std::nullopt;

    if (mode_ == ReplayMode::Watch) {
        if (cursor_ >= data_.frames.size()) {
            paused_ = true;
            return std::nullopt;
        }
        return data_.frames[cursor_++];
    }

    if (mode_ == ReplayMode::TakeoverP1) {
        const u16 rec_p2 = (cursor_ < data_.frames.size()) ? data_.frames[cursor_].p2_bits : 0u;
        ++cursor_;
        return FrameInput{live_local_input.p1_bits, rec_p2};
    }

    if (mode_ == ReplayMode::TakeoverP2) {
        const u16 rec_p1 = (cursor_ < data_.frames.size()) ? data_.frames[cursor_].p1_bits : 0u;
        // Player controlling P2 in Takeover uses their primary P1 controller/keyboard!
        const u16 live_as_p2 = (live_local_input.p2_bits != 0u)
            ? live_local_input.p2_bits : live_local_input.p1_bits;
        ++cursor_;
        return FrameInput{rec_p1, live_as_p2};
    }

    if (mode_ == ReplayMode::TasRecord) {
        if (cursor_ >= kMaxReplayFrames) {
            paused_ = true;
            return std::nullopt;
        }
        FrameInput fi{};
        fi.p1_bits = ((tas_control_mask_ & 1u) != 0u) ? live_local_input.p1_bits : 0u;
        fi.p2_bits = ((tas_control_mask_ & 2u) != 0u) ? live_local_input.p2_bits : 0u;
        if (cursor_ < data_.frames.size()) {
            data_.frames[cursor_] = fi;
        } else {
            data_.frames.push_back(fi);
        }
        ++cursor_;
        return fi;
    }

    return std::nullopt;
}

void ReplayPlayer::render_overlay_rgba(
    int canvas_w,
    int canvas_h,
    std::vector<u8>& out_rgba,
    bool clear_canvas) const {
    if (!is_active() || canvas_w <= 0 || canvas_h <= 0) return;
    const std::size_t needed = static_cast<std::size_t>(canvas_w) * static_cast<std::size_t>(canvas_h) * 4u;
    if (clear_canvas || out_rgba.size() != needed) {
        out_rgba.assign(needed, 0u);
    }

    const int ox = (canvas_w - 384) / 2;

    // Toast banner near top-center if active
    if (toast_timer_ > 0) {
        --toast_timer_;
        const int tw = static_cast<int>(toast_msg_.size()) * 6;
        const int bw = tw + 16;
        const int bx = ox + 192 - bw / 2;
        fill_box(out_rgba, canvas_w, canvas_h, bx, 18, bw, 13, 12u, 20u, 42u, 225u);
        draw_border(out_rgba, canvas_w, canvas_h, bx, 18, bw, 13, 255u, 210u, 64u, 245u);
        draw_small_text(out_rgba, canvas_w, canvas_h, bx + 8, 21, toast_msg_, 255u, 240u, 140u);
    }

    if (!show_hud_bar_) return;

    // Compact bottom transport bar (y = 197..222)
    const int bx = ox + 6;
    const int by = 197;
    const int bw = 372;
    const int bh = 25;
    fill_box(out_rgba, canvas_w, canvas_h, bx, by, bw, bh, 8u, 12u, 26u, 215u);

    u8 br = 72u, bg = 200u, bb = 255u;
    const char* badge = "REPLAY";
    auto pal = hal::ArcadeTextPalette::ElectricCyan;
    if (mode_ == ReplayMode::TakeoverP1) {
        badge = "TAKEOVER P1";
        br = 255u; bg = 195u; bb = 50u;
        pal = hal::ArcadeTextPalette::GoldFire;
    } else if (mode_ == ReplayMode::TakeoverP2) {
        badge = "TAKEOVER P2";
        br = 255u; bg = 140u; bb = 60u;
        pal = hal::ArcadeTextPalette::GoldFire;
    } else if (mode_ == ReplayMode::TasRecord) {
        badge = "TAS REC";
        br = 255u; bg = 70u; bb = 70u;
        pal = hal::ArcadeTextPalette::GoldFire;
    }
    draw_border(out_rgba, canvas_w, canvas_h, bx, by, bw, bh, br, bg, bb, 235u);

    // Mode title (Spec 022 Arcade Typography)
    hal::draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, bx + 5, by + 2, badge, pal, 1, -1, 255u);

    // Progress bar (x = bx + 112 .. bx + 266)
    const int px = bx + 114;
    const int py = by + 4;
    const int pw = 144;
    const int ph = 6;
    fill_box(out_rgba, canvas_w, canvas_h, px, py, pw, ph, 24u, 32u, 52u, 235u);
    draw_border(out_rgba, canvas_w, canvas_h, px, py, pw, ph, 90u, 130u, 180u, 230u);
    const u32 tot = std::max<u32>(1u, static_cast<u32>(data_.frames.size()));
    const int fill_w = std::clamp<int>(
        static_cast<int>((static_cast<u64>(std::min(cursor_, tot)) * static_cast<u64>(pw - 2)) / tot),
        0, pw - 2);
    if (fill_w > 0) {
        fill_box(out_rgba, canvas_w, canvas_h, px + 1, py + 1, fill_w, ph - 2, br, bg, bb, 245u);
    }

    // Time + speed / rerecord counter on right
    const u32 cur_s = cursor_ / 60u;
    const u32 tot_s = tot / 60u;
    char rbuf[48]{};
    if (mode_ == ReplayMode::TasRecord) {
        std::snprintf(rbuf, sizeof(rbuf), "F%u RR:%u %s",
                      cursor_, data_.header.rerecord_count, paused_ ? "PAUSE" : speed_label(speed_));
    } else {
        std::snprintf(rbuf, sizeof(rbuf), "%02u:%02u/%02u:%02u %s",
                      cur_s / 60u, cur_s % 60u, tot_s / 60u, tot_s % 60u,
                      paused_ ? "PAUSE" : speed_label(speed_));
    }
    draw_small_text(out_rgba, canvas_w, canvas_h, bx + 264, by + 4, rbuf, 235u, 245u, 255u);

    // Compact controls help line
    const char* hint = (mode_ == ReplayMode::TakeoverP1 || mode_ == ReplayMode::TakeoverP2)
        ? "BKSP:RETRY  F3:RESUME REPLAY  H:HITBOX  ESC:EXIT"
        : (mode_ == ReplayMode::TasRecord)
            ? "SPC:PLAY  .:+1F  F5-F8:SAVE  1-4:LOAD  S:SAVE TAS"
            : "SPC:PAUSE .:+1F L/R:RW/SPD F1/F2:TAKEOVER R:TAS H:BOX";
    draw_small_text(out_rgba, canvas_w, canvas_h, bx + 6, by + 15, hint, 170u, 215u, 245u);
}

} // namespace xmvsf::net
