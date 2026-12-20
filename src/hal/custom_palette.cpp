#include "xmvsf/hal/custom_palette.hpp"

#include "xmvsf/hal/arcade_text.hpp"
#include "xmvsf/hal/xmvsf_ram_map.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace xmvsf::hal {

namespace {

// Verified XMVSF (Euro 961004) Work RAM addresses (shared with SecretRoster / Mvc2TeamSystem)
constexpr u32 kAddrGameMode       = 0xFF5104u; // 0x00=Title, 0x04=CharSelect, 0x08=Battle
constexpr u32 kAddrActivePlayers  = 0xFF5101u; // bit 0=P1 joined, bit 1=P2 joined
constexpr u32 kAddrSelectSubPhase = 0xFF5144u; // 2=active select loop
constexpr u32 kAddrSelectLoop     = 0xFF5146u; // 0=picking teams, 2/4=VS transition
constexpr u32 kAddrSelectDoneMask = 0xFF5150u; // bit 0=P1 finished, bit 1=P2 finished
constexpr std::array<u32, 2> kAddrCursorBase = {0xFF5180u, 0xFF51A0u};
constexpr std::array<u32, 4> kAddrFighterBase = {0xFF4000u, 0xFF4400u, 0xFF4800u, 0xFF4C00u};
constexpr u32 kOffCharId2 = 0x0052u;
constexpr std::array<u32, 4> kFighterObjPalStart = {12u, 15u, 18u, 21u};

[[nodiscard]] inline std::size_t char_id_to_slot(u16 char_id) noexcept {
    const std::size_t idx = static_cast<std::size_t>(char_id >> 1u);
    return (idx < CustomPaletteSystem::kMaxCharSlots) ? idx : 0u;
}

[[nodiscard]] inline u16 get_select_char(const MemoryBus& bus, int player, int pick_idx) noexcept {
    const std::size_t fslot = static_cast<std::size_t>((pick_idx == 0 ? 0 : 2) + (player & 1));
    return bus.read16(kAddrFighterBase[fslot] + kOffCharId2);
}

// ============================================================================
// Perceptual HSV Color-Theme Remapper (100% Clean-Room C++20)
// Preserves dark outlines, white eye glints, natural skin tones (unless themed),
// and smooth CPS-2 shading ramps!
// ============================================================================
struct ThemeSpec {
    const char* name;
    float hue_shift_deg;   // Additive hue shift for costume pixels (if target_hue < 0)
    float target_hue_deg;  // >= 0: pull primary costume pixels toward this hue
    float sat_scale;       // Saturation multiplier for costume pixels
    float val_scale;       // Value/brightness multiplier for costume pixels
    bool  recolor_neutral; // Also tint white/gray gi/armor (e.g. Ryu/Ken/Storm/Juggernaut)
    bool  dark_skin;       // Slight tan/obsidian tint for Evil/Shin/Obsidian themes
};

// 4 curated extra themes (C3, C4, C5, C6) per character (all 19 slots 0x00..0x24)
constexpr std::array<std::array<ThemeSpec, 4>, CustomPaletteSystem::kMaxCharSlots> kCharThemes = {{
    // 0x00: Wolverine
    {{
        {"BROWN",   -24.0f,  26.0f, 0.92f, 0.88f, false, false}, // C3: Classic Brown & Tan
        {"X-FORCE",   0.0f, 215.0f, 0.22f, 0.72f, true,  false}, // C4: X-Force Stealth Gray/Black
        {"CRIMSON", 150.0f,   4.0f, 1.15f, 0.96f, false, false}, // C5: Crimson Rage
        {"HYPER",    75.0f,  48.0f, 1.25f, 1.08f, false, false}, // C6: Hyper Gold
    }},
    // 0x02: Cyclops
    {{
        {"X-FACTOR",165.0f, 210.0f, 0.85f, 0.95f, true,  false}, // C3: X-Factor White/Blue
        {"DARK",    -20.0f, 255.0f, 0.55f, 0.68f, false, false}, // C4: Phoenix Five Obsidian
        {"CRIMSON", 145.0f,   2.0f, 1.15f, 0.95f, false, false}, // C5: Ruby Quartz Red
        {"EMERALD", -95.0f, 145.0f, 1.05f, 0.96f, false, false}, // C6: Emerald Visor
    }},
    // 0x04: Storm
    {{
        {"CLASSIC",   0.0f, 235.0f, 0.35f, 0.52f, true,  false}, // C3: Classic Black Suit
        {"GOLD",      0.0f,  44.0f, 1.15f, 1.02f, true,  false}, // C4: Golden Goddess
        {"CRIMSON",   0.0f, 352.0f, 1.10f, 0.92f, true,  false}, // C5: Blood Moon
        {"SAPPHIRE",  0.0f, 205.0f, 1.15f, 0.98f, true,  false}, // C6: Electric Sapphire
    }},
    // 0x06: Rogue
    {{
        {"X-TREME",   0.0f, 355.0f, 1.15f, 0.94f, false, false}, // C3: Crimson & Black
        {"SAPPHIRE", 95.0f, 208.0f, 1.12f, 0.98f, false, false}, // C4: Ice Blue
        {"VIOLET",  175.0f, 278.0f, 1.10f, 0.94f, false, false}, // C5: Royal Violet
        {"STEALTH",   0.0f, 220.0f, 0.28f, 0.68f, false, false}, // C6: Stealth Obsidian
    }},
    // 0x08: Gambit
    {{
        {"SILVER",    0.0f, 205.0f, 0.45f, 1.04f, false, false}, // C3: Silver Trenchcoat
        {"CRIMSON", -95.0f, 352.0f, 1.15f, 0.95f, false, false}, // C4: Red Ace
        {"DEATH",     0.0f, 240.0f, 0.25f, 0.56f, true,  true }, // C5: Horseman of Death
        {"EMERALD",  70.0f, 142.0f, 1.10f, 0.95f, false, false}, // C6: Emerald Cajun
    }},
    // 0x0A: Sabretooth
    {{
        {"SNOW",      0.0f, 205.0f, 0.22f, 1.10f, true,  false}, // C3: Arctic White Fur
        {"BLOOD",   -22.0f,   2.0f, 1.20f, 0.92f, false, false}, // C4: Crimson Feral
        {"SHADOW",    0.0f, 245.0f, 0.42f, 0.60f, false, false}, // C5: Night Stalker
        {"EMERALD", 105.0f, 138.0f, 1.05f, 0.94f, false, false}, // C6: Wild Jungle
    }},
    // 0x0C: Juggernaut
    {{
        {"STEEL",     0.0f, 210.0f, 0.20f, 0.92f, true,  false}, // C3: Colossus Steel
        {"GOLD",     28.0f,  44.0f, 1.18f, 1.04f, false, false}, // C4: Kuurth Gold
        {"OBSIDIAN",  0.0f, 255.0f, 0.40f, 0.54f, false, false}, // C5: Cyttorak Obsidian
        {"EMERALD", 120.0f, 136.0f, 1.08f, 0.92f, false, false}, // C6: Gamma Titan
    }},
    // 0x0E: Magneto
    {{
        {"BLACK",     0.0f, 245.0f, 0.30f, 0.56f, true,  false}, // C3: Marvel NOW Black
        {"WHITE",     0.0f, 205.0f, 0.16f, 1.14f, true,  false}, // C4: Krakoa White
        {"ROYAL",   -95.0f, 212.0f, 1.15f, 0.98f, false, false}, // C5: Electric Sapphire
        {"GOLD",     55.0f,  46.0f, 1.20f, 1.04f, false, false}, // C6: Master of Magnetism Gold
    }},
    // 0x10: Apocalypse (unused slot)
    {{
        {"SILVER",    0.0f, 210.0f, 0.25f, 0.96f, true,  false},
        {"GOLD",      0.0f,  45.0f, 1.15f, 1.02f, false, false},
        {"CRIMSON",   0.0f,   2.0f, 1.15f, 0.95f, false, false},
        {"OBSIDIAN",  0.0f, 250.0f, 0.35f, 0.55f, false, false},
    }},
    // 0x12: Ryu
    {{
        {"EVIL",      0.0f, 260.0f, 0.45f, 0.50f, true,  true }, // C3: Evil Ryu (Dark Charcoal Gi)
        {"SF3 BLUE",  0.0f, 208.0f, 0.82f, 0.96f, true,  false}, // C4: Cyan/Blue Gi
        {"CRIMSON",   0.0f, 355.0f, 0.95f, 0.92f, true,  false}, // C5: Crimson Gi
        {"GOLD",      0.0f,  46.0f, 0.88f, 1.02f, true,  false}, // C6: Golden Gi
    }},
    // 0x14: Ken
    {{
        {"BLACK",     0.0f, 235.0f, 0.22f, 0.48f, false, false}, // C3: Violent/Black Gi
        {"WHITE",     0.0f, 205.0f, 0.10f, 1.12f, false, false}, // C4: Classic White Gi
        {"SAPPHIRE",210.0f, 215.0f, 1.12f, 0.96f, false, false}, // C5: Electric Blue Gi
        {"EMERALD", 135.0f, 142.0f, 1.08f, 0.94f, false, false}, // C6: Emerald Gi
    }},
    // 0x16: Chun-Li
    {{
        {"CRIMSON", 145.0f, 354.0f, 1.15f, 0.96f, false, false}, // C3: Crimson Dragon
        {"GOLD",   -165.0f,  44.0f, 1.15f, 1.02f, false, false}, // C4: Imperial Gold
        {"SHADOW",    0.0f, 250.0f, 0.35f, 0.52f, false, false}, // C5: Shadow Lady Black
        {"EMERALD", -75.0f, 148.0f, 1.10f, 0.96f, false, false}, // C6: Jade Empress
    }},
    // 0x18: Dhalsim
    {{
        {"BLUE",      0.0f, 212.0f, 1.12f, 0.96f, false, false}, // C3: Mystic Blue
        {"GOLD",      0.0f,  46.0f, 1.18f, 1.04f, false, false}, // C4: Golden Yoga
        {"VIOLET",    0.0f, 278.0f, 1.10f, 0.94f, false, false}, // C5: Astral Violet
        {"OBSIDIAN",  0.0f, 240.0f, 0.32f, 0.58f, false, true }, // C6: Dark Ash
    }},
    // 0x1A: Zangief
    {{
        {"MECH",      0.0f, 210.0f, 0.18f, 0.88f, true,  true }, // C3: Mech Zangief Steel
        {"GOLD",     44.0f,  44.0f, 1.18f, 1.04f, false, false}, // C4: Golden Cyclone
        {"SAPPHIRE",210.0f, 214.0f, 1.12f, 0.96f, false, false}, // C5: Blue Bear
        {"EMERALD", 135.0f, 142.0f, 1.08f, 0.94f, false, false}, // C6: Emerald Muscle
    }},
    // 0x1C: M. Bison
    {{
        {"WHITE",     0.0f, 210.0f, 0.12f, 1.14f, true,  false}, // C3: Dictator White/Gold
        {"OBSIDIAN",  0.0f, 255.0f, 0.32f, 0.50f, false, false}, // C4: Psycho Black
        {"SAPPHIRE",215.0f, 218.0f, 1.15f, 0.96f, false, false}, // C5: Shadaloo Blue
        {"EMERALD", 135.0f, 144.0f, 1.10f, 0.94f, false, false}, // C6: Venom Green
    }},
    // 0x1E: Akuma
    {{
        {"SHIN",      0.0f, 258.0f, 0.95f, 0.92f, true,  false}, // C3: Shin Akuma Purple
        {"WHITE",     0.0f, 205.0f, 0.14f, 1.14f, true,  false}, // C4: Cyber/White Gi
        {"CRIMSON",   0.0f, 355.0f, 1.15f, 0.92f, true,  false}, // C5: Satsui Crimson
        {"GOLD",      0.0f,  44.0f, 1.15f, 1.02f, true,  false}, // C6: Oni Gold
    }},
    // 0x20: Charlie
    {{
        {"STEALTH",   0.0f, 225.0f, 0.26f, 0.54f, false, false}, // C3: Spec-Ops Black
        {"CRIMSON", -50.0f, 354.0f, 1.15f, 0.96f, false, false}, // C4: Red Beret
        {"SAPPHIRE",165.0f, 212.0f, 1.12f, 0.98f, false, false}, // C5: Air Force Blue
        {"WHITE",     0.0f, 205.0f, 0.14f, 1.12f, true,  false}, // C6: Arctic Commando
    }},
    // 0x22: Cammy
    {{
        {"KILLER",    0.0f, 214.0f, 1.12f, 0.96f, false, false}, // C3: Shadaloo Killer Bee Blue
        {"CRIMSON", 195.0f, 354.0f, 1.15f, 0.95f, false, false}, // C4: Crimson Delta
        {"STEALTH",   0.0f, 240.0f, 0.25f, 0.54f, false, false}, // C5: Night Ops Black
        {"GOLD",    -95.0f,  46.0f, 1.15f, 1.02f, false, false}, // C6: Golden Wasp
    }},
    // 0x24: Zero Chun-Li
    {{
        {"CRIMSON", 145.0f, 354.0f, 1.15f, 0.96f, false, false}, // C3: Alpha Red
        {"WHITE",     0.0f, 205.0f, 0.12f, 1.14f, true,  false}, // C4: Alpha White
        {"GOLD",   -165.0f,  44.0f, 1.15f, 1.02f, false, false}, // C5: Alpha Gold
        {"OBSIDIAN",  0.0f, 250.0f, 0.32f, 0.54f, false, false}, // C6: Alpha Shadow
    }},
}};

void rgb_to_hsv(float r, float g, float b, float& h, float& s, float& v) noexcept {
    const float mx = std::max({r, g, b});
    const float mn = std::min({r, g, b});
    const float d = mx - mn;
    v = mx;
    s = (mx > 1e-5f) ? (d / mx) : 0.0f;
    if (d < 1e-5f) {
        h = 0.0f;
    } else if (mx == r) {
        h = 60.0f * std::fmod(((g - b) / d), 6.0f);
    } else if (mx == g) {
        h = 60.0f * (((b - r) / d) + 2.0f);
    } else {
        h = 60.0f * (((r - g) / d) + 4.0f);
    }
    if (h < 0.0f) h += 360.0f;
}

void hsv_to_rgb(float h, float s, float v, float& r, float& g, float& b) noexcept {
    h = std::fmod(h, 360.0f);
    if (h < 0.0f) h += 360.0f;
    const float c = v * s;
    const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    const float m = v - c;
    if (h < 60.0f)       { r = c; g = x; b = 0.0f; }
    else if (h < 120.0f) { r = x; g = c; b = 0.0f; }
    else if (h < 180.0f) { r = 0.0f; g = c; b = x; }
    else if (h < 240.0f) { r = 0.0f; g = x; b = c; }
    else if (h < 300.0f) { r = x; g = 0.0f; b = c; }
    else                 { r = c; g = 0.0f; b = x; }
    r += m; g += m; b += m;
}

[[nodiscard]] Rgba8 remap_pixel_for_theme(Rgba8 src, const ThemeSpec& th) noexcept {
    const float r = static_cast<float>(src.r) / 255.0f;
    const float g = static_cast<float>(src.g) / 255.0f;
    const float b = static_cast<float>(src.b) / 255.0f;
    float h = 0.0f, s = 0.0f, v = 0.0f;
    rgb_to_hsv(r, g, b, h, s, v);

    // Preserve pitch-black outlines & pure white eye glints
    if (v < 0.14f) return src;
    if (!th.recolor_neutral && s < 0.12f && v > 0.86f) return src;

    // Detect natural warm skin tones
    const bool is_skin = (h >= 10.0f && h <= 42.0f && s >= 0.22f && s <= 0.72f && v >= 0.34f && v <= 0.96f);
    if (is_skin) {
        if (!th.dark_skin) return src;
        // Subtle darker/metallic tint for Evil Ryu / Horseman Death / Mech Zangief
        s = std::clamp(s * 0.72f, 0.0f, 1.0f);
        v = std::clamp(v * 0.82f, 0.0f, 1.0f);
        float nr = 0.0f, ng = 0.0f, nb = 0.0f;
        hsv_to_rgb(h, s, v, nr, ng, nb);
        return Rgba8{
            static_cast<u8>(std::clamp(static_cast<int>(nr * 255.0f + 0.5f), 0, 255)),
            static_cast<u8>(std::clamp(static_cast<int>(ng * 255.0f + 0.5f), 0, 255)),
            static_cast<u8>(std::clamp(static_cast<int>(nb * 255.0f + 0.5f), 0, 255)),
            255u
        };
    }

    // Neutral grays/whites (e.g. Ryu's white gi, Storm's white suit, Akuma's dark gi)
    if (s < 0.16f) {
        if (!th.recolor_neutral) return src;
        const float nh = (th.target_hue_deg >= 0.0f) ? th.target_hue_deg : h;
        const float ns = std::clamp(th.sat_scale * 0.65f, 0.0f, 0.95f);
        const float nv = std::clamp(v * th.val_scale, 0.10f, 1.0f);
        float nr = 0.0f, ng = 0.0f, nb = 0.0f;
        hsv_to_rgb(nh, ns, nv, nr, ng, nb);
        return Rgba8{
            static_cast<u8>(std::clamp(static_cast<int>(nr * 255.0f + 0.5f), 0, 255)),
            static_cast<u8>(std::clamp(static_cast<int>(ng * 255.0f + 0.5f), 0, 255)),
            static_cast<u8>(std::clamp(static_cast<int>(nb * 255.0f + 0.5f), 0, 255)),
            255u
        };
    }

    // Chromatic costume pixels: remap cleanly toward target theme hue while preserving shading ramp
    float nh = h;
    if (th.target_hue_deg >= 0.0f) {
        // Blend 85% toward target_hue (preserves subtle secondary accent variation!)
        float diff = th.target_hue_deg - h;
        while (diff > 180.0f) diff -= 360.0f;
        while (diff < -180.0f) diff += 360.0f;
        nh = h + diff * 0.85f;
    } else {
        nh = h + th.hue_shift_deg;
    }
    const float ns = std::clamp(s * th.sat_scale, 0.0f, 1.0f);
    const float nv = std::clamp(v * th.val_scale, 0.12f, 1.0f);
    float nr = 0.0f, ng = 0.0f, nb = 0.0f;
    hsv_to_rgb(nh, ns, nv, nr, ng, nb);
    return Rgba8{
        static_cast<u8>(std::clamp(static_cast<int>(nr * 255.0f + 0.5f), 0, 255)),
        static_cast<u8>(std::clamp(static_cast<int>(ng * 255.0f + 0.5f), 0, 255)),
        static_cast<u8>(std::clamp(static_cast<int>(nb * 255.0f + 0.5f), 0, 255)),
        255u
    };
}

// Detect full-white / elemental hit-flash frames in VRAM so we never overwrite hit/shock/fire flashes
[[nodiscard]] bool is_flash_palette(std::span<const Rgba8> pal16) noexcept {
    int bright_cnt = 0;
    for (std::size_t c = 0u; c < 15u; ++c) {
        if (pal16[c].r >= 235u && pal16[c].g >= 235u && pal16[c].b >= 235u) {
            ++bright_cnt;
        }
    }
    return bright_cnt >= 10;
}

[[nodiscard]] u16 rgb8_to_cps2_rgb12(u8 r, u8 g, u8 b) noexcept {
    const u16 r4 = static_cast<u16>((r >> 4u) & 0x0Fu);
    const u16 g4 = static_cast<u16>((g >> 4u) & 0x0Fu);
    const u16 b4 = static_cast<u16>((b >> 4u) & 0x0Fu);
    return static_cast<u16>((r4 << 8u) | (g4 << 4u) | b4);
}

[[nodiscard]] std::string trim_str(std::string s) {
    auto not_ws = [](unsigned char ch) { return !std::isspace(ch); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), not_ws));
    s.erase(std::find_if(s.rbegin(), s.rend(), not_ws).base(), s.end());
    return s;
}

} // namespace

void CustomPaletteSystem::reset() noexcept {
    state_ = Snapshot{};
}

std::size_t CustomPaletteSystem::load_user_palettes(const std::filesystem::path& ini_path) noexcept {
    user_overrides_ = {};
    std::ifstream ifs(ini_path);
    if (!ifs.is_open()) return 0u;

    std::size_t loaded = 0u;
    int cur_char_slot = -1;
    int cur_extra_idx = -1; // 0..3 -> C3..C6

    std::string line;
    while (std::getline(ifs, line)) {
        const auto semi = line.find(';');
        if (semi != std::string::npos) line.resize(semi);
        line = trim_str(line);
        if (line.empty()) continue;

        if (line.front() == '[' && line.back() == ']') {
            std::string sec = line.substr(1, line.size() - 2);
            for (char& ch : sec) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            cur_char_slot = -1;
            cur_extra_idx = -1;
            unsigned int cid_hex = 0u;
            unsigned int cnum = 0u;
            if (std::sscanf(sec.c_str(), "char_%x_c%u", &cid_hex, &cnum) == 2 &&
                (cid_hex & 1u) == 0u && (cid_hex >> 1u) < kMaxCharSlots &&
                cnum >= 3u && cnum <= 6u) {
                cur_char_slot = static_cast<int>(cid_hex >> 1u);
                cur_extra_idx = static_cast<int>(cnum - 3u);
            }
            continue;
        }

        if (cur_char_slot < 0 || cur_extra_idx < 0) continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim_str(line.substr(0, eq));
        if (key != "colors") continue;

        std::string vals = trim_str(line.substr(eq + 1));
        std::stringstream ss(vals);
        std::string tok;
        std::size_t ci = 0u;
        UserPaletteOverride ov{};
        while (std::getline(ss, tok, ',') && ci < 15u) {
            tok = trim_str(tok);
            if (!tok.empty() && tok.front() == '#') tok.erase(tok.begin());
            unsigned int rgb = 0u;
            if (tok.size() == 6u && std::sscanf(tok.c_str(), "%x", &rgb) == 1) {
                ov.rgb12[ci] = rgb8_to_cps2_rgb12(
                    static_cast<u8>((rgb >> 16u) & 0xFFu),
                    static_cast<u8>((rgb >> 8u) & 0xFFu),
                    static_cast<u8>(rgb & 0xFFu));
                ++ci;
            }
        }
        if (ci == 15u) {
            ov.valid = true;
            user_overrides_[static_cast<std::size_t>(cur_char_slot)][static_cast<std::size_t>(cur_extra_idx)] = ov;
            ++loaded;
        }
    }
    return loaded;
}

void CustomPaletteSystem::pre_frame(MemoryBus& bus) noexcept {
    if (!enabled_) {
        state_.in_char_select = 0u;
        return;
    }

    const u16 mode = bus.read16(kAddrGameMode);
    if (mode == 0x0000u) {
        // Title / Attract: clear previous match's color selections
        state_ = Snapshot{};
        return;
    }

    const u16 sub_phase  = bus.read16(kAddrSelectSubPhase);
    const u16 loop_phase = bus.read16(kAddrSelectLoop);
    const bool in_select = (mode == 0x0004u && sub_phase == 0x0002u && loop_phase == 0x0000u);
    state_.in_char_select = in_select ? 1u : 0u;

    if (!in_select) {
        state_.preview_active = {};
        state_.prev_assist1 = {};
        state_.prev_assist2 = {};
        state_.prev_hover_char = {0xFFFFu, 0xFFFFu};
        return;
    }

    const u8 active_players = bus.read8(kAddrActivePlayers);
    const u8 done_mask      = bus.read8(kAddrSelectDoneMask);

    for (int p = 0; p < 2; ++p) {
        const std::size_t pi = static_cast<std::size_t>(p);
        const u8 pbit = static_cast<u8>(1u << p);
        const bool joined   = (active_players & pbit) != 0u;
        const bool finished = (done_mask & pbit) != 0u;

        if (!joined) {
            state_.team_char_color[pi].fill(0u);
            state_.preview_color[pi] = 0u;
            state_.preview_active[pi] = 0u;
            state_.prev_hover_char[pi] = 0xFFFFu;
            state_.prev_picking_first[pi] = 0u;
            continue;
        }
        if (finished) {
            state_.preview_active[pi] = 0u;
            continue;
        }

        const u32 cur_base     = kAddrCursorBase[pi];
        const u8  locked_count = bus.read8(cur_base + 0x03u);
        const u16 state_word   = bus.read16(cur_base + 0x04u);

        const bool picking_first = (locked_count == 0u && state_word == 0u);
        if (picking_first && state_.prev_picking_first[pi] == 0u) {
            state_.team_char_color[pi].fill(0u);
            state_.preview_color[pi] = 0u;
            state_.preview_active[pi] = 0u;
        }
        state_.prev_picking_first[pi] = picking_first ? 1u : 0u;

        const bool actively_picking = (state_word == 0u || state_word == 4u);
        state_.prev_state_word[pi] = static_cast<u8>(state_word & 0xFFu);

        PlayerInput& pinp = (p == 0) ? bus.input().p1 : bus.input().p2;
        const bool is_3p_chord = (pinp.lp && pinp.mp && pinp.hp);
        const bool is_3k_chord = (pinp.lk && pinp.mk && pinp.hk);
        const bool cur_a1 = pinp.assist1 || is_3p_chord;
        const bool cur_a2 = pinp.assist2 || is_3k_chord;
        const bool edge_a1 = cur_a1 && (state_.prev_assist1[pi] == 0u);
        const bool edge_a2 = cur_a2 && (state_.prev_assist2[pi] == 0u);
        state_.prev_assist1[pi] = cur_a1 ? 1u : 0u;
        state_.prev_assist2[pi] = cur_a2 ? 1u : 0u;

        if (!actively_picking) continue;

        // If LB/LT (or 3P/3K chord in 2v2) is held on Character Select, use it exclusively
        // for live color cycling so it never accidentally locks in a character!
        if (cur_a1 || cur_a2) {
            pinp.lp = pinp.mp = pinp.hp = pinp.lk = pinp.mk = pinp.hk = false;
        }

        const int pick_idx = (locked_count == 0u) ? 0 : 1;
        const u16 cur_char = get_select_char(bus, p, pick_idx);

        if (cur_char != state_.prev_hover_char[pi]) {
            state_.prev_hover_char[pi] = cur_char;
            state_.preview_color[pi] = 0u;
            state_.preview_active[pi] = 0u;
        }

        // Live color preview cycling via LB (Assist1 = prev) / LT (Assist2 = next)
        if (edge_a1) {
            state_.preview_color[pi] = static_cast<u8>((state_.preview_color[pi] + kColorCount - 1u) % kColorCount);
            state_.preview_active[pi] = 1u;
        } else if (edge_a2) {
            state_.preview_color[pi] = static_cast<u8>((state_.preview_color[pi] + 1u) % kColorCount);
            state_.preview_active[pi] = 1u;
        }

        // 6-Button color confirmation: LP=C1, MP=C2, HP=C3, LK=C4, MK=C5, HK=C6
        int btn_color = -1;
        if (pinp.lp)      btn_color = 0;
        else if (pinp.mp) btn_color = 1;
        else if (pinp.hp) btn_color = 2;
        else if (pinp.lk) btn_color = 3;
        else if (pinp.mk) btn_color = 4;
        else if (pinp.hk) btn_color = 5;

        if (btn_color >= 0) {
            const u8 chosen = (state_.preview_active[pi] != 0u)
                ? state_.preview_color[pi]
                : static_cast<u8>(btn_color);

            const std::size_t cslot = char_id_to_slot(cur_char);
            state_.team_char_color[pi][cslot] = chosen;
            state_.preview_color[pi] = chosen;
            state_.preview_active[pi] = 0u;

            // Normalize the button seen by Capcom's M68k select handler so:
            //   - C2 (index 1) triggers native Arcade P2 palette (Kick confirm)
            //   - C1 & C3..C6 trigger clean native Arcade P1 base palette (Punch confirm)
            pinp.lp = pinp.mp = pinp.hp = pinp.lk = pinp.mk = pinp.hk = false;
            if (chosen == 1u) {
                pinp.lk = true;
            } else {
                pinp.lp = true;
            }
        }
    }
}

void CustomPaletteSystem::post_frame(MemoryBus& bus) noexcept {
    if (!enabled_) return;
    const u16 mode = bus.read16(kAddrGameMode);
    if (mode == 0x0000u) {
        state_.in_char_select = 0u;
    }
}

void CustomPaletteSystem::apply_palette_overrides(
    const MemoryBus& bus,
    std::span<Rgba8, kCps2PaletteColors> live_pal) const noexcept {
    if (!enabled_) return;

    const u16 mode = bus.read16(kAddrGameMode);
    if (mode == 0x0000u) return;

    const auto vram = bus.vram();
    const u32 pal_base = bus.ppu().palette_vram_offset();

    auto apply_color_to_slot = [&](std::size_t fslot, u16 char_id, u8 color_idx) noexcept {
        if (color_idx < 2u || color_idx >= kColorCount) return; // C1/C2 are native Capcom palettes!
        const std::size_t cslot = char_id_to_slot(char_id);
        const std::size_t extra_idx = static_cast<std::size_t>(color_idx - 2u); // 0..3 -> C3..C6
        const u32 body_pal = kFighterObjPalStart[fslot];
        const std::size_t color_base = static_cast<std::size_t>(body_pal) * 16u;
        if (color_base + 16u > live_pal.size()) return;

        // Skip hit-flash / elemental white-out frames so impact feedback stays 100% authentic
        if (is_flash_palette(live_pal.subspan(color_base, 16u))) return;

        const auto& user_ov = user_overrides_[cslot][extra_idx];
        if (user_ov.valid) {
            for (u32 c = 0u; c < 15u; ++c) {
                const u32 voff = pal_base + (body_pal * 16u + c) * 2u;
                u16 brightness = 0xF000u;
                if (voff + 1u < vram.size()) {
                    const u16 orig = static_cast<u16>((static_cast<u16>(vram[voff]) << 8u) | vram[voff + 1u]);
                    brightness = static_cast<u16>(orig & 0xF000u);
                    if ((orig & 0x0FFFu) == 0u && brightness == 0u) {
                        live_pal[color_base + c] = Rgba8{0, 0, 0, 255};
                        continue;
                    }
                }
                live_pal[color_base + c] = decode_cps2_color(static_cast<u16>(brightness | user_ov.rgb12[c]), false);
            }
            return;
        }

        const ThemeSpec& th = kCharThemes[cslot][extra_idx];
        for (u32 c = 0u; c < 15u; ++c) {
            const Rgba8 src = live_pal[color_base + c];
            if (src.r == 0u && src.g == 0u && src.b == 0u) continue;
            live_pal[color_base + c] = remap_pixel_for_theme(src, th);
        }
    };

    // 1. Character Select & VS Screen previews
    if (mode == 0x0004u) {
        const u16 loop_phase = bus.read16(kAddrSelectLoop);
        const u8 active_players = bus.read8(kAddrActivePlayers);
        for (int p = 0; p < 2; ++p) {
            const std::size_t pi = static_cast<std::size_t>(p);
            if ((active_players & (1u << p)) == 0u) continue;
            const u16 c0 = bus.read16(kAddrFighterBase[pi] + kOffCharId2);
            const u16 c1 = bus.read16(kAddrFighterBase[pi + 2u] + kOffCharId2);

            if (loop_phase == 0u) {
                const u8 locked_count = bus.read8(kAddrCursorBase[pi] + 0x03u);
                if (locked_count == 0u) {
                    const u8 col0 = (state_.preview_active[pi] != 0u)
                        ? state_.preview_color[pi]
                        : state_.team_char_color[pi][char_id_to_slot(c0)];
                    apply_color_to_slot(pi, c0, col0);
                } else {
                    apply_color_to_slot(pi, c0, state_.team_char_color[pi][char_id_to_slot(c0)]);
                    const u8 col1 = (state_.preview_active[pi] != 0u)
                        ? state_.preview_color[pi]
                        : state_.team_char_color[pi][char_id_to_slot(c1)];
                    apply_color_to_slot(pi + 2u, c1, col1);
                }
            } else {
                // VS transition: apply locked colors to both slots
                apply_color_to_slot(pi, c0, state_.team_char_color[pi][char_id_to_slot(c0)]);
                apply_color_to_slot(pi + 2u, c1, state_.team_char_color[pi][char_id_to_slot(c1)]);
            }
        }
        return;
    }

    // 2. Live Battle & Victory Screen: follow every active fighter slot (Point & Partner/Assist/3v3)
    if (mode >= 0x0008u) {
        for (std::size_t fslot = 0u; fslot < 4u; ++fslot) {
            const std::size_t team = fslot & 1u;
            const u16 cid = bus.read16(kAddrFighterBase[fslot] + kOffCharId2);
            const u8 col = state_.team_char_color[team][char_id_to_slot(cid)];
            apply_color_to_slot(fslot, cid, col);
        }
    }
}

bool CustomPaletteSystem::needs_overlay() const noexcept {
    if (!enabled_ || state_.in_char_select == 0u) return false;
    return (state_.preview_active[0] != 0u) || (state_.preview_active[1] != 0u);
}

void CustomPaletteSystem::render_overlay_rgba(
    const MemoryBus& bus,
    int canvas_w,
    int canvas_h,
    std::vector<u8>& out_rgba,
    bool clear_canvas) const {
    if (canvas_w <= 0 || canvas_h <= 0) return;
    const std::size_t needed = static_cast<std::size_t>(canvas_w) * static_cast<std::size_t>(canvas_h) * 4u;
    if (clear_canvas || out_rgba.size() != needed) {
        out_rgba.assign(needed, 0u);
    }
    if (!needs_overlay()) return;

    const int ox = (canvas_w - kCps2NativeWidth) / 2;
    const u8 active_players = bus.read8(kAddrActivePlayers);

    for (int p = 0; p < 2; ++p) {
        const std::size_t pi = static_cast<std::size_t>(p);
        if ((active_players & (1u << p)) == 0u || state_.preview_active[pi] == 0u) continue;

        const u8 locked_count = bus.read8(kAddrCursorBase[pi] + 0x03u);
        const u16 cid = get_select_char(bus, p, (locked_count == 0u) ? 0 : 1);
        const u8 col_idx = state_.preview_color[pi];
        char label[32];
        std::snprintf(label, sizeof(label), "C%u %s", static_cast<unsigned>(col_idx + 1u), theme_name(cid, col_idx));

        const int tw = measure_xmvsf_arcade_text_w(label, 1);
        const int bx = (p == 0) ? (ox + 12) : (ox + kCps2NativeWidth - 12 - tw);
        const int by = 86;
        const ArcadeTextPalette pal = (col_idx >= 2u) ? ArcadeTextPalette::GoldFire : ArcadeTextPalette::ElectricCyan;
        draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, bx, by, label, pal, 1, -1, 255u);
    }
}

u8 CustomPaletteSystem::color_for(int team, u16 char_id) const noexcept {
    return state_.team_char_color[static_cast<std::size_t>(team & 1)][char_id_to_slot(char_id)];
}

const char* CustomPaletteSystem::theme_name(u16 char_id, u8 color_idx) noexcept {
    if (color_idx == 0u) return "P1";
    if (color_idx == 1u) return "P2";
    if (color_idx >= kColorCount) return "";
    return kCharThemes[char_id_to_slot(char_id)][static_cast<std::size_t>(color_idx - 2u)].name;
}

} // namespace xmvsf::hal
