#include "xmvsf/hal/overlay_menu.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace xmvsf::hal {

namespace {

// Compact 8x8 monochrome ASCII bitmap font (32..95, uppercase + digits + punctuation)
// 1 byte per row, MSB = leftmost pixel.
struct Glyph8 {
    char ch;
    std::array<u8, 8> rows;
};

constexpr std::array<Glyph8, 56> kFont8x8 = {{
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
    {'!', {0x18,0x18,0x18,0x18,0x18,0x00,0x18,0x00}},
    {'%', {0x62,0x64,0x08,0x10,0x26,0x46,0x00,0x00}},
    {'(', {0x0C,0x18,0x30,0x30,0x30,0x18,0x0C,0x00}},
    {')', {0x30,0x18,0x0C,0x0C,0x0C,0x18,0x30,0x00}},
    {'+', {0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00}},
    {',', {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x30}},
    {'-', {0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00}},
    {'.', {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}},
    {'/', {0x02,0x04,0x08,0x10,0x20,0x40,0x00,0x00}},
    {'0', {0x3C,0x66,0x6E,0x76,0x66,0x66,0x3C,0x00}},
    {'1', {0x18,0x38,0x18,0x18,0x18,0x18,0x7E,0x00}},
    {'2', {0x3C,0x66,0x06,0x1C,0x30,0x60,0x7E,0x00}},
    {'3', {0x3C,0x66,0x06,0x1C,0x06,0x66,0x3C,0x00}},
    {'4', {0x0C,0x1C,0x3C,0x6C,0x7E,0x0C,0x0C,0x00}},
    {'5', {0x7E,0x60,0x7C,0x06,0x06,0x66,0x3C,0x00}},
    {'6', {0x3C,0x60,0x7C,0x66,0x66,0x66,0x3C,0x00}},
    {'7', {0x7E,0x66,0x0C,0x18,0x18,0x18,0x18,0x00}},
    {'8', {0x3C,0x66,0x66,0x3C,0x66,0x66,0x3C,0x00}},
    {'9', {0x3C,0x66,0x66,0x3E,0x06,0x0C,0x38,0x00}},
    {':', {0x00,0x18,0x18,0x00,0x18,0x18,0x00,0x00}},
    {'<', {0x0E,0x1C,0x38,0x70,0x38,0x1C,0x0E,0x00}},
    {'=', {0x00,0x00,0x7E,0x00,0x7E,0x00,0x00,0x00}},
    {'>', {0x70,0x38,0x1C,0x0E,0x1C,0x38,0x70,0x00}},
    {'[', {0x3C,0x30,0x30,0x30,0x30,0x30,0x3C,0x00}},
    {']', {0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00}},
    {'_', {0x00,0x00,0x00,0x00,0x00,0x00,0x7E,0x00}},
    {'|', {0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x00}},
    {'A', {0x3C,0x66,0x66,0x7E,0x66,0x66,0x66,0x00}},
    {'B', {0x7C,0x66,0x66,0x7C,0x66,0x66,0x7C,0x00}},
    {'C', {0x3C,0x66,0x60,0x60,0x60,0x66,0x3C,0x00}},
    {'D', {0x78,0x6C,0x66,0x66,0x66,0x6C,0x78,0x00}},
    {'E', {0x7E,0x60,0x60,0x78,0x60,0x60,0x7E,0x00}},
    {'F', {0x7E,0x60,0x60,0x78,0x60,0x60,0x60,0x00}},
    {'G', {0x3C,0x66,0x60,0x6E,0x66,0x66,0x3E,0x00}},
    {'H', {0x66,0x66,0x66,0x7E,0x66,0x66,0x66,0x00}},
    {'I', {0x3C,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}},
    {'J', {0x1E,0x0C,0x0C,0x0C,0x6C,0x6C,0x38,0x00}},
    {'K', {0x66,0x6C,0x78,0x70,0x78,0x6C,0x66,0x00}},
    {'L', {0x60,0x60,0x60,0x60,0x60,0x60,0x7E,0x00}},
    {'M', {0x63,0x77,0x7F,0x6B,0x63,0x63,0x63,0x00}},
    {'N', {0x66,0x76,0x7E,0x7E,0x6E,0x66,0x66,0x00}},
    {'O', {0x3C,0x66,0x66,0x66,0x66,0x66,0x3C,0x00}},
    {'P', {0x7C,0x66,0x66,0x7C,0x60,0x60,0x60,0x00}},
    {'Q', {0x3C,0x66,0x66,0x66,0x6A,0x6C,0x36,0x00}},
    {'R', {0x7C,0x66,0x66,0x7C,0x6C,0x66,0x66,0x00}},
    {'S', {0x3C,0x66,0x60,0x3C,0x06,0x66,0x3C,0x00}},
    {'T', {0x7E,0x18,0x18,0x18,0x18,0x18,0x18,0x00}},
    {'U', {0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00}},
    {'V', {0x66,0x66,0x66,0x66,0x66,0x3C,0x18,0x00}},
    {'W', {0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00}},
    {'X', {0x66,0x66,0x3C,0x18,0x3C,0x66,0x66,0x00}},
    {'Y', {0x66,0x66,0x66,0x3C,0x18,0x18,0x18,0x00}},
    {'Z', {0x7E,0x06,0x0C,0x18,0x30,0x60,0x7E,0x00}},
    {'#', {0x24,0x7E,0x24,0x24,0x7E,0x24,0x00,0x00}},
    {'*', {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}},
}};

const std::array<u8, 8>& find_glyph(char raw) noexcept {
    const char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
    for (const auto& g : kFont8x8) {
        if (g.ch == ch) return g.rows;
    }
    return kFont8x8[0].rows;
}

struct Color {
    u8 r, g, b, a;
};

void blend_pixel(std::vector<u8>& buf, int w, int h, int x, int y, Color c) noexcept {
    if (x < 0 || y < 0 || x >= w || y >= h || c.a == 0) return;
    const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4u;
    if (c.a == 255u || buf[off + 3u] == 0u) {
        buf[off + 0u] = c.r;
        buf[off + 1u] = c.g;
        buf[off + 2u] = c.b;
        buf[off + 3u] = c.a;
        return;
    }
    const u32 sa = c.a;
    const u32 inv = 255u - sa;
    buf[off + 0u] = static_cast<u8>((c.r * sa + buf[off + 0u] * inv) / 255u);
    buf[off + 1u] = static_cast<u8>((c.g * sa + buf[off + 1u] * inv) / 255u);
    buf[off + 2u] = static_cast<u8>((c.b * sa + buf[off + 2u] * inv) / 255u);
    buf[off + 3u] = static_cast<u8>(std::min<u32>(255u, sa + (buf[off + 3u] * inv) / 255u));
}

void fill_rect(std::vector<u8>& buf, int w, int h, int x0, int y0, int rw, int rh, Color c) noexcept {
    const int x1 = std::min(w, x0 + rw);
    const int y1 = std::min(h, y0 + rh);
    for (int y = std::max(0, y0); y < y1; ++y) {
        for (int x = std::max(0, x0); x < x1; ++x) {
            blend_pixel(buf, w, h, x, y, c);
        }
    }
}

void stroke_rect(std::vector<u8>& buf, int w, int h, int x0, int y0, int rw, int rh, Color c) noexcept {
    fill_rect(buf, w, h, x0, y0, rw, 1, c);
    fill_rect(buf, w, h, x0, y0 + rh - 1, rw, 1, c);
    fill_rect(buf, w, h, x0, y0, 1, rh, c);
    fill_rect(buf, w, h, x0 + rw - 1, y0, 1, rh, c);
}

void draw_text(
    std::vector<u8>& buf,
    int w,
    int h,
    int x,
    int y,
    const std::string& text,
    Color fg,
    bool shadow = true) noexcept {
    int cx = x;
    const Color sh{8, 10, 18, 220};
    for (char ch : text) {
        const auto& rows = find_glyph(ch);
        for (int ry = 0; ry < 8; ++ry) {
            const u8 bits = rows[static_cast<std::size_t>(ry)];
            for (int rx = 0; rx < 8; ++rx) {
                if ((bits & (0x80u >> rx)) != 0) {
                    if (shadow) blend_pixel(buf, w, h, cx + rx + 1, y + ry + 1, sh);
                    blend_pixel(buf, w, h, cx + rx, y + ry, fg);
                }
            }
        }
        cx += 8;
    }
}

std::string trim(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

} // namespace

bool load_runtime_config(const std::filesystem::path& path, RuntimeConfig& out) noexcept {
    try {
        std::ifstream ifs(path);
        if (!ifs) return false;
        std::string line;
        while (std::getline(ifs, line)) {
            const std::string t = trim(line);
            if (t.empty() || t[0] == '#' || t[0] == ';') continue;
            const auto eq = t.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = trim(t.substr(0, eq));
            const std::string v = trim(t.substr(eq + 1));

            if (k == "filter") {
                if (v == "bilinear") out.filter_mode = FilterMode::Bilinear;
                else if (v == "sharp") out.filter_mode = FilterMode::SharpBilinear;
                else out.filter_mode = FilterMode::Nearest;
            } else if (k == "crt") {
                if (v == "scanlines") out.crt_mode = CrtMode::Scanlines;
                else if (v == "cabinet") out.crt_mode = CrtMode::CrtCabinet;
                else out.crt_mode = CrtMode::Off;
            } else if (k == "aspect") {
                if (v == "4:3") out.aspect_mode = AspectMode::Arcade4x3;
                else if (v == "stretch") out.aspect_mode = AspectMode::Stretch;
                else out.aspect_mode = AspectMode::Native;
            } else if (k == "widescreen") {
                out.widescreen = (v == "1" || v == "true");
            } else if (k == "fullscreen") {
                out.fullscreen = (v == "1" || v == "true");
            } else if (k == "audio_muted") {
                out.audio_muted = (v == "1" || v == "true");
            } else if (k == "swap_pads") {
                out.swap_pads = (v == "1" || v == "true");
            } else if (k == "secret_roster") {
                out.secret_roster = (v == "1" || v == "true");
            } else if (k == "secret_boost") {
                out.secret_boost = (v == "1" || v == "true");
            } else if (k == "parry") {
                if (v == "off" || v == "0") out.parry_mode = ParryMode::Off;
                else if (v == "easy") out.parry_mode = ParryMode::Easy;
                else out.parry_mode = ParryMode::Classic;
            } else if (k == "training") {
                if (v == "p2" || v == "1" || v == "on") out.training_mode = TrainingMode::P2Infinite;
                else if (v == "full" || v == "2") out.training_mode = TrainingMode::Full;
                else out.training_mode = TrainingMode::Off;
            } else if (k == "training_hitboxes") {
                out.training_hitboxes = (v == "1" || v == "true");
            } else if (k == "training_inputs") {
                out.training_inputs = (v == "1" || v == "true");
            } else if (k == "training_framedata") {
                out.training_framedata = (v == "1" || v == "true");
            } else if (k == "team_mode") {
                if (v == "3v3" || v == "mvc2" || v == "1") out.team_mode = TeamMode::Mvc2_3v3;
                else out.team_mode = TeamMode::Arcade2v2;
            } else if (k.size() >= 4 && (k.rfind("p1_", 0) == 0 || k.rfind("p2_", 0) == 0)) {
                const std::size_t pidx = (k[1] == '1') ? 0u : 1u;
                const std::string_view suffix = std::string_view(k).substr(3);
                static constexpr std::array<std::pair<std::string_view, GameButtonAction>, GamepadButtonMap::kActionCount> kActionKeys = {{
                    {"lp",    GameButtonAction::Lp},
                    {"mp",    GameButtonAction::Mp},
                    {"hp",    GameButtonAction::Hp},
                    {"lk",    GameButtonAction::Lk},
                    {"mk",    GameButtonAction::Mk},
                    {"hk",    GameButtonAction::Hk},
                    {"a1",    GameButtonAction::Assist1},
                    {"a2",    GameButtonAction::Assist2},
                    {"start", GameButtonAction::Start},
                    {"coin",  GameButtonAction::Coin},
                }};
                for (const auto& [ak, act] : kActionKeys) {
                    if (suffix == ak) {
                        const PadControl def = out.pad_maps[pidx].get(act);
                        out.pad_maps[pidx].set(act, parse_pad_control(v, def));
                        break;
                    }
                }
            }
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool save_runtime_config(const std::filesystem::path& path, const RuntimeConfig& cfg) noexcept {
    try {
        if (path.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
        }
        auto tmp = path;
        tmp += ".tmp";
        {
            std::ofstream ofs(tmp, std::ios::trunc);
            if (!ofs) return false;
            const char* fl = (cfg.filter_mode == FilterMode::Bilinear) ? "bilinear"
                           : (cfg.filter_mode == FilterMode::SharpBilinear) ? "sharp"
                           : "nearest";
            const char* cr = (cfg.crt_mode == CrtMode::Scanlines) ? "scanlines"
                           : (cfg.crt_mode == CrtMode::CrtCabinet) ? "cabinet"
                           : "off";
            const char* as = (cfg.aspect_mode == AspectMode::Arcade4x3) ? "4:3"
                           : (cfg.aspect_mode == AspectMode::Stretch) ? "stretch"
                           : "native";
            const char* pr = (cfg.parry_mode == ParryMode::Off) ? "off"
                           : (cfg.parry_mode == ParryMode::Easy) ? "easy"
                           : "classic";
            const char* tr = (cfg.training_mode == TrainingMode::P2Infinite) ? "p2"
                           : (cfg.training_mode == TrainingMode::Full) ? "full"
                           : "off";
            const char* tm = (cfg.team_mode == TeamMode::Mvc2_3v3) ? "3v3" : "2v2";
            ofs << "# XMVSF Native Runtime User Settings\n"
                << "filter=" << fl << "\n"
                << "crt=" << cr << "\n"
                << "aspect=" << as << "\n"
                << "widescreen=" << (cfg.widescreen ? 1 : 0) << "\n"
                << "fullscreen=" << (cfg.fullscreen ? 1 : 0) << "\n"
                << "audio_muted=" << (cfg.audio_muted ? 1 : 0) << "\n"
                << "swap_pads=" << (cfg.swap_pads ? 1 : 0) << "\n"
                << "secret_roster=" << (cfg.secret_roster ? 1 : 0) << "\n"
                << "secret_boost=" << (cfg.secret_boost ? 1 : 0) << "\n"
                << "parry=" << pr << "\n"
                << "training=" << tr << "\n"
                << "training_hitboxes=" << (cfg.training_hitboxes ? 1 : 0) << "\n"
                << "training_inputs=" << (cfg.training_inputs ? 1 : 0) << "\n"
                << "training_framedata=" << (cfg.training_framedata ? 1 : 0) << "\n"
                << "team_mode=" << tm << "\n";
            static constexpr std::array<std::pair<const char*, GameButtonAction>, GamepadButtonMap::kActionCount> kActionKeys = {{
                {"lp",    GameButtonAction::Lp},
                {"mp",    GameButtonAction::Mp},
                {"hp",    GameButtonAction::Hp},
                {"lk",    GameButtonAction::Lk},
                {"mk",    GameButtonAction::Mk},
                {"hk",    GameButtonAction::Hk},
                {"a1",    GameButtonAction::Assist1},
                {"a2",    GameButtonAction::Assist2},
                {"start", GameButtonAction::Start},
                {"coin",  GameButtonAction::Coin},
            }};
            for (std::size_t p = 0; p < 2u; ++p) {
                for (const auto& [ak, act] : kActionKeys) {
                    ofs << "p" << (p + 1u) << "_" << ak << "="
                        << pad_control_name(cfg.pad_maps[p].get(act)) << "\n";
                }
            }
            if (!ofs) return false;
        }
        std::error_code ec;
        std::filesystem::rename(tmp, path, ec);
        if (ec) {
            std::filesystem::remove(tmp, ec);
            return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

void OverlayMenu::open() noexcept {
    open_ = true;
    in_btn_config_ = false;
    capturing_ = false;
    capture_timeout_ = 0;
    hold_frames_ = 0;
    wait_start_release_ = true;
    prev_up_ = prev_down_ = prev_left_ = prev_right_ = true;
    prev_confirm_ = prev_cancel_ = true;
    repeat_timer_ = 0;
}

void OverlayMenu::close() noexcept {
    open_ = false;
    in_btn_config_ = false;
    capturing_ = false;
    capture_timeout_ = 0;
    hold_frames_ = 0;
    wait_start_release_ = false;
}

void OverlayMenu::toggle() noexcept {
    if (open_) close();
    else open();
}

bool OverlayMenu::update_gameplay_hold(bool start_held) noexcept {
    if (open_) return false;
    if (start_held) {
        if (++hold_frames_ >= kHoldTriggerFrames) {
            open();
            return true;
        }
    } else {
        hold_frames_ = 0;
    }
    return false;
}

MenuAction OverlayMenu::activate_or_adjust(int item, int dir, RuntimeConfig& cfg) noexcept {
    auto step_mod = [](int val, int d, int n) noexcept -> int {
        int r = (val + d) % n;
        if (r < 0) r += n;
        return r;
    };

    switch (item) {
        case 0: // Resume
            if (dir == 0) {
                close();
                return MenuAction::Resume;
            }
            return MenuAction::None;

        case 1: // Video Filter
            cfg.filter_mode = static_cast<FilterMode>(
                step_mod(static_cast<int>(cfg.filter_mode), (dir == 0 ? 1 : dir), 3));
            return MenuAction::SettingsChanged;

        case 2: // CRT Shader
            cfg.crt_mode = static_cast<CrtMode>(
                step_mod(static_cast<int>(cfg.crt_mode), (dir == 0 ? 1 : dir), 3));
            return MenuAction::SettingsChanged;

        case 3: // Aspect Ratio
            cfg.aspect_mode = static_cast<AspectMode>(
                step_mod(static_cast<int>(cfg.aspect_mode), (dir == 0 ? 1 : dir), 3));
            return MenuAction::SettingsChanged;

        case 4: // Fullscreen
            cfg.fullscreen = !cfg.fullscreen;
            return MenuAction::SettingsChanged;

        case 5: // Logical Resolution (384x224 vs 480x224 Widescreen)
            cfg.widescreen = !cfg.widescreen;
            return MenuAction::SettingsChanged;

        case 6: // Audio QSound
            cfg.audio_muted = !cfg.audio_muted;
            return MenuAction::SettingsChanged;

        case 7: // Gamepad Assignment
            cfg.swap_pads = !cfg.swap_pads;
            return MenuAction::SettingsChanged;

        case 8: // Button Config Sub-Menu (P1 / P2)
            if (dir == 0) {
                in_btn_config_ = true;
                capturing_ = false;
                btn_selected_ = 0;
            }
            return MenuAction::None;

        case 9: // Secret Roster (Akuma Left=Zero Chun-Li, Right=Shadow)
            cfg.secret_roster = !cfg.secret_roster;
            return MenuAction::SettingsChanged;

        case 10: // Secret Character Boost (+DMG / +Super Meter)
            cfg.secret_boost = !cfg.secret_boost;
            return MenuAction::SettingsChanged;

        case 11: // SF3: 3rd Strike Parry Mode (Off / Classic 10f / Easy 15f)
            cfg.parry_mode = static_cast<ParryMode>(
                step_mod(static_cast<int>(cfg.parry_mode), (dir == 0 ? 1 : dir), 3));
            return MenuAction::SettingsChanged;

        case 12: // Training Mode (Off / P2 Infinite HP + Timer / Full HP + Super)
            cfg.training_mode = static_cast<TrainingMode>(
                step_mod(static_cast<int>(cfg.training_mode), (dir == 0 ? 1 : dir), 3));
            return MenuAction::SettingsChanged;

        case 13: { // Training Pro Display (INP+FD / ALL+BOXES / BOXES ONLY / OFF)
            int preset = 0;
            if (cfg.training_hitboxes && (cfg.training_inputs || cfg.training_framedata)) preset = 1;
            else if (cfg.training_hitboxes) preset = 2;
            else if (!cfg.training_inputs && !cfg.training_framedata) preset = 3;
            preset = step_mod(preset, (dir == 0 ? 1 : dir), 4);
            cfg.training_inputs    = (preset == 0 || preset == 1);
            cfg.training_framedata = (preset == 0 || preset == 1);
            cfg.training_hitboxes  = (preset == 1 || preset == 2);
            return MenuAction::SettingsChanged;
        }

        case 14: // Team Mode (2v2 Arcade / 3v3 MvC2)
            cfg.team_mode = (cfg.team_mode == TeamMode::Mvc2_3v3)
                ? TeamMode::Arcade2v2 : TeamMode::Mvc2_3v3;
            return MenuAction::SettingsChanged;

        case 15: // Save State
            if (dir == 0) return MenuAction::SaveState;
            return MenuAction::None;

        case 16: // Load State
            if (dir == 0) return MenuAction::LoadState;
            return MenuAction::None;

        case 17: // Screenshot
            if (dir == 0) return MenuAction::Screenshot;
            return MenuAction::None;

        case 18: // CPS-2 Test Menu
            if (dir == 0) {
                close();
                return MenuAction::EnterTestMenu;
            }
            return MenuAction::None;

        case 19: // Reset Game
            if (dir == 0) {
                close();
                return MenuAction::ResetGame;
            }
            return MenuAction::None;

        case 20: // Quit
            if (dir == 0) {
                close();
                return MenuAction::QuitGame;
            }
            return MenuAction::None;

        default:
            return MenuAction::None;
    }
}

MenuAction OverlayMenu::activate_or_adjust_btn_config(int item, int dir, RuntimeConfig& cfg) noexcept {
    if (item == 0) { // Player selector (P1 / P2)
        btn_player_ = 1 - (btn_player_ & 1);
        return MenuAction::None;
    }
    if (item >= 1 && item <= 10) {
        const auto act = static_cast<GameButtonAction>(item - 1);
        if (dir == 0) {
            capturing_ = true;
            capture_timeout_ = kCaptureTimeoutFrames;
            return MenuAction::None;
        }
        // Left/Right cycles physical PadControl manually (works even without controller plugged in)
        constexpr int kCtrlCount = static_cast<int>(PadControl::R3) + 1;
        const int cur = static_cast<int>(cfg.pad_maps[static_cast<std::size_t>(btn_player_)].get(act));
        int next = (cur + dir) % kCtrlCount;
        if (next < 0) next += kCtrlCount;
        cfg.pad_maps[static_cast<std::size_t>(btn_player_)].bind_with_swap(act, static_cast<PadControl>(next));
        return MenuAction::SettingsChanged;
    }
    if (item == 11) { // Reset Defaults
        if (dir == 0) {
            cfg.pad_maps[static_cast<std::size_t>(btn_player_)] = GamepadButtonMap::default_capcom();
            set_toast(btn_player_ == 0 ? "P1 BUTTONS RESET" : "P2 BUTTONS RESET");
            return MenuAction::SettingsChanged;
        }
        return MenuAction::None;
    }
    if (item == 12) { // Back to Main Menu
        if (dir == 0) {
            in_btn_config_ = false;
            capturing_ = false;
        }
        return MenuAction::None;
    }
    return MenuAction::None;
}

MenuAction OverlayMenu::update_menu_input(
    const InputState& inp,
    bool key_confirm,
    bool key_cancel,
    RuntimeConfig& cfg,
    PadControl captured_ctrl) noexcept {
    if (!open_) return MenuAction::None;

    const bool start_now = inp.p1.start || inp.p2.start;
    if (wait_start_release_) {
        if (!start_now) {
            wait_start_release_ = false;
        }
    }

    const bool up      = inp.p1.up || inp.p2.up;
    const bool down    = inp.p1.down || inp.p2.down;
    const bool left    = inp.p1.left || inp.p2.left;
    const bool right   = inp.p1.right || inp.p2.right;
    // Gamepad A(LK) / X(LP) / Start (after release) OR Keyboard Enter/J/Space = Confirm
    const bool confirm = key_confirm || inp.p1.lk || inp.p2.lk || inp.p1.lp || inp.p2.lp ||
                         (!wait_start_release_ && start_now);
    // Gamepad B(MK) / Back(Coin) OR Keyboard ESC = Cancel/Resume
    const bool cancel  = key_cancel || inp.p1.mk || inp.p2.mk;

    // Interactive Button Capture mode ("PRESS BUTTON...")
    if (in_btn_config_ && capturing_) {
        MenuAction action = MenuAction::None;
        if (key_cancel) {
            capturing_ = false;
            capture_timeout_ = 0;
            set_toast("CAPTURE CANCELLED");
        } else if (captured_ctrl != PadControl::None) {
            const auto act = static_cast<GameButtonAction>(std::clamp(btn_selected_ - 1, 0, 9));
            cfg.pad_maps[static_cast<std::size_t>(btn_player_)].bind_with_swap(act, captured_ctrl);
            capturing_ = false;
            capture_timeout_ = 0;
            set_toast(std::string("BOUND -> ") + pad_control_name(captured_ctrl));
            action = MenuAction::SettingsChanged;
        } else if (--capture_timeout_ <= 0) {
            capturing_ = false;
            set_toast("CAPTURE TIMEOUT");
        }
        prev_up_ = up;
        prev_down_ = down;
        prev_left_ = left;
        prev_right_ = right;
        prev_confirm_ = true;
        prev_cancel_ = true;
        return action;
    }

    auto edge = [](bool cur, bool prev) noexcept { return cur && !prev; };

    bool move_up = edge(up, prev_up_);
    bool move_down = edge(down, prev_down_);
    if (up || down) {
        if (++repeat_timer_ > 18 && (repeat_timer_ % 6) == 0) {
            if (up) move_up = true;
            if (down) move_down = true;
        }
    } else {
        repeat_timer_ = 0;
    }

    MenuAction action = MenuAction::None;
    if (in_btn_config_) {
        if (edge(cancel, prev_cancel_)) {
            in_btn_config_ = false;
            capturing_ = false;
        } else if (move_up) {
            btn_selected_ = (btn_selected_ + kBtnConfigItemCount - 1) % kBtnConfigItemCount;
        } else if (move_down) {
            btn_selected_ = (btn_selected_ + 1) % kBtnConfigItemCount;
        } else if (edge(left, prev_left_)) {
            action = activate_or_adjust_btn_config(btn_selected_, -1, cfg);
        } else if (edge(right, prev_right_)) {
            action = activate_or_adjust_btn_config(btn_selected_, +1, cfg);
        } else if (edge(confirm, prev_confirm_)) {
            action = activate_or_adjust_btn_config(btn_selected_, 0, cfg);
        }
    } else {
        if (edge(cancel, prev_cancel_)) {
            close();
            action = MenuAction::Resume;
        } else if (move_up) {
            selected_ = (selected_ + kItemCount - 1) % kItemCount;
        } else if (move_down) {
            selected_ = (selected_ + 1) % kItemCount;
        } else if (edge(left, prev_left_)) {
            action = activate_or_adjust(selected_, -1, cfg);
        } else if (edge(right, prev_right_)) {
            action = activate_or_adjust(selected_, +1, cfg);
        } else if (edge(confirm, prev_confirm_)) {
            action = activate_or_adjust(selected_, 0, cfg);
        }
    }

    prev_up_ = up;
    prev_down_ = down;
    prev_left_ = left;
    prev_right_ = right;
    prev_confirm_ = confirm;
    prev_cancel_ = cancel;
    return action;
}

void OverlayMenu::render_rgba(
    const RuntimeConfig& cfg,
    const MenuStatusInfo& status,
    std::vector<u8>& out_rgba) const {
    const int W = kCanvasWidth;
    const int H = kCanvasHeight;
    out_rgba.assign(static_cast<std::size_t>(W) * static_cast<std::size_t>(H) * 4u, 0u);

    // Case 1: Compact "HOLD START FOR MENU" progress pill during active gameplay (0.5s .. 3.0s)
    if (!open_) {
        if (hold_frames_ < kHoldShowBarFrames) return;
        const int bx = 104, by = 188, bw = 176, bh = 24;
        fill_rect(out_rgba, W, H, bx, by, bw, bh, Color{10, 16, 36, 210});
        stroke_rect(out_rgba, W, H, bx, by, bw, bh, Color{245, 200, 48, 255});
        draw_text(out_rgba, W, H, bx + 12, by + 4, "HOLD START: MENU", Color{255, 240, 140, 255});
        const float pct = std::clamp(
            static_cast<float>(hold_frames_) / static_cast<float>(kHoldTriggerFrames), 0.0f, 1.0f);
        const int bar_w = bw - 16;
        const int fill_w = static_cast<int>(pct * static_cast<float>(bar_w));
        fill_rect(out_rgba, W, H, bx + 8, by + 15, bar_w, 5, Color{30, 44, 78, 255});
        fill_rect(out_rgba, W, H, bx + 8, by + 15, fill_w, 5, Color{64, 224, 255, 255});
        return;
    }

    // Case 2: Full Pause / Quick Settings Modal Overlay
    // Subtle dark backdrop so user still sees live video filter/CRT/aspect changes behind the menu!
    fill_rect(out_rgba, W, H, 0, 0, W, H, Color{4, 8, 20, 132});

    const int px = 22, py = 1, pw = 340, ph = 222;
    fill_rect(out_rgba, W, H, px, py, pw, ph, Color{12, 20, 44, 226});
    stroke_rect(out_rgba, W, H, px, py, pw, ph, Color{245, 198, 42, 255});
    stroke_rect(out_rgba, W, H, px + 2, py + 2, pw - 4, ph - 4, Color{52, 168, 240, 220});

    // Header bar
    fill_rect(out_rgba, W, H, px + 3, py + 3, pw - 6, 11, Color{24, 46, 96, 240});
    if (in_btn_config_) {
        draw_text(out_rgba, W, H, px + 14, py + 5,
                  btn_player_ == 0 ? "BUTTON CONFIG - PLAYER 1" : "BUTTON CONFIG - PLAYER 2",
                  Color{255, 224, 72, 255});

        const auto& bmap = cfg.pad_maps[static_cast<std::size_t>(btn_player_)];
        struct BtnRow {
            const char* label;
            std::string value;
        };
        auto fmt_bind = [&](int row_idx, GameButtonAction act) -> std::string {
            if (capturing_ && btn_selected_ == row_idx) {
                return "[PRESS BTN...]";
            }
            return std::string("< ") + pad_control_name(bmap.get(act)) + " >";
        };
        const std::array<BtnRow, kBtnConfigItemCount> brows = {{
            {"EDIT PLAYER",     btn_player_ == 0 ? "< PLAYER 1 >" : "< PLAYER 2 >"},
            {"LIGHT PUNCH",     fmt_bind(1,  GameButtonAction::Lp)},
            {"MEDIUM PUNCH",    fmt_bind(2,  GameButtonAction::Mp)},
            {"HEAVY PUNCH",     fmt_bind(3,  GameButtonAction::Hp)},
            {"LIGHT KICK",      fmt_bind(4,  GameButtonAction::Lk)},
            {"MEDIUM KICK",     fmt_bind(5,  GameButtonAction::Mk)},
            {"HEAVY KICK",      fmt_bind(6,  GameButtonAction::Hk)},
            {"ASSIST 1 / 3P",   fmt_bind(7,  GameButtonAction::Assist1)},
            {"ASSIST 2 / 3K",   fmt_bind(8,  GameButtonAction::Assist2)},
            {"START",           fmt_bind(9,  GameButtonAction::Start)},
            {"COIN / SELECT",   fmt_bind(10, GameButtonAction::Coin)},
            {"RESET DEFAULTS",  "CAPCOM 6-BTN"},
            {"BACK TO MENU",    ""},
        }};

        const int list_y = py + 20;
        const int row_h = 13;
        for (int i = 0; i < kBtnConfigItemCount; ++i) {
            const int ry = list_y + i * row_h;
            const bool sel = (i == btn_selected_);
            const bool is_cap = (sel && capturing_);
            if (sel) {
                const Color bg = is_cap ? Color{148, 86, 18, 235} : Color{38, 92, 168, 225};
                const Color br = is_cap ? Color{255, 110, 64, 255} : Color{255, 224, 72, 230};
                fill_rect(out_rgba, W, H, px + 6, ry - 1, pw - 12, row_h - 1, bg);
                stroke_rect(out_rgba, W, H, px + 6, ry - 1, pw - 12, row_h - 1, br);
            }
            const Color lbl_col = sel ? Color{255, 240, 110, 255} : Color{216, 228, 248, 255};
            const Color val_col = is_cap ? Color{255, 255, 120, 255}
                                : (sel ? Color{120, 248, 255, 255} : Color{148, 192, 236, 255});
            if (sel) {
                draw_text(out_rgba, W, H, px + 10, ry + 2, ">", Color{255, 224, 72, 255});
            }
            draw_text(out_rgba, W, H, px + 20, ry + 2, brows[static_cast<std::size_t>(i)].label, lbl_col);
            if (!brows[static_cast<std::size_t>(i)].value.empty()) {
                const auto& val = brows[static_cast<std::size_t>(i)].value;
                const int vx = px + pw - 14 - static_cast<int>(val.size()) * 8;
                draw_text(out_rgba, W, H, vx, ry + 2, val, val_col);
            }
        }

        fill_rect(out_rgba, W, H, px + 3, py + ph - 17, pw - 6, 14, Color{10, 16, 32, 235});
        if (capturing_) {
            draw_text(out_rgba, W, H, px + 14, py + ph - 14,
                      "PRESS ANY PAD BUTTON (ESC: CANCEL)", Color{255, 224, 96, 255});
        } else if (toast_timer_ > 0 && !toast_msg_.empty()) {
            --toast_timer_;
            draw_text(out_rgba, W, H, px + 10, py + ph - 14, toast_msg_, Color{110, 255, 148, 255});
        } else {
            draw_text(out_rgba, W, H, px + 14, py + ph - 14,
                      "ENT/A:BIND LT/RT:CYCLE B/ESC:BACK", Color{170, 202, 238, 255});
        }
        return;
    }

    draw_text(out_rgba, W, H, px + 14, py + 5, "X-MEN VS. SF - QUICK MENU", Color{255, 224, 72, 255});

    // Build rows
    const char* filter_str = (cfg.filter_mode == FilterMode::Bilinear) ? "< BILINEAR >"
                           : (cfg.filter_mode == FilterMode::SharpBilinear) ? "< SHARP-BL >"
                           : "< NEAREST >";
    const char* crt_str = (cfg.crt_mode == CrtMode::Scanlines) ? "< SCANLINES >"
                        : (cfg.crt_mode == CrtMode::CrtCabinet) ? "< CRT CABINET >"
                        : "< OFF >";
    const char* aspect_str = (cfg.aspect_mode == AspectMode::Arcade4x3) ? "< ARCADE 4:3 >"
                           : (cfg.aspect_mode == AspectMode::Stretch) ? "< STRETCH >"
                           : "< NATIVE >";
    const char* fs_str = cfg.fullscreen ? "< FULLSCREEN >" : "< WINDOWED >";
    const char* res_str = cfg.widescreen ? "< 480X224 WIDE >" : "< 384X224 ORIG >";
    const char* aud_str = !status.audio_available ? "N/A"
                        : (cfg.audio_muted ? "< MUTED >" : "< ON (48KHZ) >");
    const char* pad_str = cfg.swap_pads ? "< SWAPPED P2/P1 >" : "< NORMAL P1/P2 >";
    const char* sec_str = cfg.secret_roster ? "< ON (AKUMA L/R) >" : "< OFF (ARCADE) >";
    const char* bst_str = !cfg.secret_roster ? "DISABLED"
                        : (cfg.secret_boost ? "< ON (+DMG/SPD) >" : "< OFF (NORMAL) >");
    const char* pry_str = (cfg.parry_mode == ParryMode::Off) ? "< OFF (ARCADE) >"
                        : (cfg.parry_mode == ParryMode::Easy) ? "< EASY (15F) >"
                        : "< CLASSIC (10F) >";
    const char* trn_str = (cfg.training_mode == TrainingMode::P2Infinite) ? "< P2 INF + TIME >"
                        : (cfg.training_mode == TrainingMode::Full) ? "< FULL HP+SUPER >"
                        : "< OFF (ARCADE) >";
    const char* tdsp_str = (cfg.training_mode == TrainingMode::Off) ? "TRAINING OFF"
                         : (cfg.training_hitboxes && (cfg.training_inputs || cfg.training_framedata)) ? "< ALL + HITBOX >"
                         : cfg.training_hitboxes ? "< HITBOX ONLY >"
                         : (cfg.training_inputs || cfg.training_framedata) ? "< INP + FRAMEDATA >"
                         : "< MINIMAL >";
    const char* team_str = (cfg.team_mode == TeamMode::Mvc2_3v3) ? "< 3V3 MVC2 >" : "< 2V2 ARCADE >";

    char load_val[32]{};
    if (status.has_savestate) {
        std::snprintf(load_val, sizeof(load_val), "FRAME %llu", static_cast<unsigned long long>(status.saved_frame));
    } else {
        std::snprintf(load_val, sizeof(load_val), "EMPTY");
    }

    struct Row {
        const char* label;
        std::string value;
    };
    const std::array<Row, kItemCount> rows = {{
        {"RESUME GAME",     ""},
        {"VIDEO FILTER",    filter_str},
        {"CRT SHADER",      crt_str},
        {"ASPECT RATIO",    aspect_str},
        {"DISPLAY MODE",    fs_str},
        {"RESOLUTION",      res_str},
        {"QSOUND AUDIO",    aud_str},
        {"USB GAMEPADS",    pad_str},
        {"BUTTON CONFIG",   "EDIT P1/P2 >"},
        {"SECRET ROSTER",   sec_str},
        {"SECRET BOOST",    bst_str},
        {"SF3 PARRY",       pry_str},
        {"TRAINING MODE",   trn_str},
        {"TRAIN DISPLAY",   tdsp_str},
        {"TEAM MODE",       team_str},
        {"SAVE STATE (F5)", "CAPTURE"},
        {"LOAD STATE (F7)", load_val},
        {"SCREENSHOT",      "SAVE PPM"},
        {"CPS-2 TEST MENU", "HARDWARE F2"},
        {"RESET GAME",      "REBOOT CPS-2"},
        {"QUIT TO DESKTOP", "EXIT"},
    }};

    const int list_y = py + 15;
    const int row_h = 9;
    for (int i = 0; i < kItemCount; ++i) {
        const int ry = list_y + i * row_h;
        const bool sel = (i == selected_);
        if (sel) {
            fill_rect(out_rgba, W, H, px + 6, ry - 1, pw - 12, row_h, Color{38, 92, 168, 225});
            stroke_rect(out_rgba, W, H, px + 6, ry - 1, pw - 12, row_h, Color{255, 224, 72, 230});
        }
        const Color lbl_col = sel ? Color{255, 240, 110, 255} : Color{216, 228, 248, 255};
        const Color val_col = sel ? Color{120, 248, 255, 255} : Color{148, 192, 236, 255};
        if (sel) {
            draw_text(out_rgba, W, H, px + 10, ry + 1, ">", Color{255, 224, 72, 255});
        }
        draw_text(out_rgba, W, H, px + 20, ry + 1, rows[static_cast<std::size_t>(i)].label, lbl_col);
        if (!rows[static_cast<std::size_t>(i)].value.empty()) {
            const auto& val = rows[static_cast<std::size_t>(i)].value;
            const int vx = px + pw - 14 - static_cast<int>(val.size()) * 8;
            draw_text(out_rgba, W, H, vx, ry + 1, val, val_col);
        }
    }

    // Footer / Toast status bar
    fill_rect(out_rgba, W, H, px + 3, py + ph - 17, pw - 6, 14, Color{10, 16, 32, 235});
    if (toast_timer_ > 0 && !toast_msg_.empty()) {
        --toast_timer_;
        draw_text(out_rgba, W, H, px + 10, py + ph - 14, toast_msg_, Color{110, 255, 148, 255});
    } else {
        draw_text(out_rgba, W, H, px + 14, py + ph - 14,
                  "UP/DN:NAV LT/RT:SET A/ENT:OK B/ESC:EXIT",
                  Color{164, 186, 218, 255});
    }
}

} // namespace xmvsf::hal
