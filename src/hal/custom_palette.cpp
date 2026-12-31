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
// Hardware-Exact Per-Index Clothing Mask + Dual-Region Remapper (Clean-Room C++20)
//
// Each fighter's 15-color CPS-2 Body palette has exact clothing bitmasks
// (primary_mask, secondary_mask). Any index outside both masks (skin, eyes,
// teeth, hair, claws, outlines, iconic red accents) is 100% UNTOUCHED!
// ============================================================================
struct CharClothMasks {
    u16 primary_mask;   // Bits 0..14: primary clothing/gi/suit indices
    u16 secondary_mask; // Bits 0..14: secondary boots/gloves/armor/bodysuit indices
    float base_v_boost; // >1.0 for dark base gis (Akuma) so Brown/Violet/Silver pop vividly
};

constexpr std::array<CharClothMasks, CustomPaletteSystem::kMaxCharSlots> kCharClothMasks = {{
    {0x003Cu, 0x0780u, 1.0f}, // 0x00 Wolverine:  [2..5] suit,       [7..10] boots/gloves/mask (skin 11..14 untouched!)
    {0x03E0u, 0x001Fu, 1.0f}, // 0x02 Cyclops:    [5..9] trim,       [0..4] bodysuit           (skin 10..12 untouched!)
    {0x00FCu, 0x0000u, 1.0f}, // 0x04 Storm:      [2..7] white suit                            (skin 11..14 untouched!)
    {0x07C0u, 0x3800u, 1.0f}, // 0x06 Rogue:      [6..10] suit,      [11..13] boots/gloves     (skin 1..2 untouched!)
    {0x007Cu, 0x3E00u, 1.0f}, // 0x08 Gambit:     [2..6] coat,       [9..13] armor             (skin 0..1 untouched!)
    {0x07E0u, 0x3800u, 1.0f}, // 0x0A Sabretooth: [5..10] suit,      [11..13] stripes          (skin 3..4 untouched!)
    {0x07C0u, 0x7800u, 1.0f}, // 0x0C Juggernaut: [6..10] armor,     [11..14] crimson armor    (skin 2..5 untouched!)
    {0x003Cu, 0x7C00u, 1.0f}, // 0x0E Magneto:    [2..5] armor,      [10..14] cape/helmet      (skin 6..9 untouched!)
    {0x7FFCu, 0x0000u, 1.0f}, // 0x10 Apocalypse: (unused boss)
    {0x1F00u, 0x0000u, 1.0f}, // 0x12 Ryu:        [8..12] white gi                             (skin 1..5, band 13..14 untouched!)
    {0x1F00u, 0x0000u, 1.0f}, // 0x14 Ken:        [8..12] red gi                               (skin 1..5, hair 13..14 untouched!)
    {0x0000u, 0x1F80u, 1.0f}, // 0x16 Chun-Li:                       [7..12] blue dress        (skin 1..6, gold 13..14 untouched!)
    {0x0F80u, 0x0000u, 1.0f}, // 0x18 Dhalsim:    [7..11] shorts                               (skin 1..5, skulls 12..14 untouched!)
    {0x0780u, 0x0000u, 1.0f}, // 0x1A Zangief:    [7..10] trunks/boots                         (skin 1..6, gold 13..14 untouched!)
    {0x003Eu, 0x03C0u, 1.0f}, // 0x1C M. Bison:   [1..5] uniform,    [6..9] armor              (skin 11..14 untouched!)
    {0x1F00u, 0x0000u, 2.4f}, // 0x1E Akuma:      [8..12] dark gi                              (skin 1..5, hair 6..7 untouched!)
    {0x0000u, 0x7C00u, 1.0f}, // 0x20 Charlie:                       [10..14] pants            (skin 1..5, hair 6..9 untouched!)
    {0x0000u, 0x0F80u, 1.0f}, // 0x22 Cammy:                         [7..11] leotard           (skin 1..6, beret 12 untouched!)
    {0x0000u, 0x1FC0u, 1.0f}, // 0x24 Zero Chun:                     [6..12] jumpsuit          (skin 1..5, gold 13..14 untouched!)
}};

struct RegionTarget {
    float hue_deg;   // Target hue in degrees (0..360)
    float sat_val;   // Target saturation (0..1)
    float val_scale; // Brightness scale (dark themes < 0.65 automatically get specular highlight curve!)
};

struct ThemeSpec {
    const char*  name;
    RegionTarget primary;   // Applied to primary_mask indices
    RegionTarget secondary; // Applied to secondary_mask indices
};

// Unified 4 signature Hyper Reborn palettes (C3=BROWN, C4=NOIR, C5=VIOLET, C6=SILVER)
// across all 19 slots — skin, eyes, teeth, claws, and outlines are 100% UNTOUCHED!
constexpr std::array<std::array<ThemeSpec, 4>, CustomPaletteSystem::kMaxCharSlots> kCharThemes = {{
    // 0x00: Wolverine
    {{
        {"BROWN",  { 38.0f, 0.78f, 0.96f}, { 22.0f, 0.72f, 0.44f}},
        {"NOIR",   { -1.0f, 0.00f, 1.00f}, {220.0f, 0.14f, 0.34f}},
        {"VIOLET", { 38.0f, 0.78f, 0.96f}, {278.0f, 0.82f, 0.60f}},
        {"SILVER", { 38.0f, 0.78f, 0.96f}, {215.0f, 0.12f, 0.88f}},
    }},
    // 0x02: Cyclops
    {{
        {"BROWN",  { 38.0f, 0.82f, 0.98f}, { 22.0f, 0.72f, 0.46f}},
        {"NOIR",   { -1.0f, 0.00f, 1.00f}, {220.0f, 0.14f, 0.18f}},
        {"VIOLET", { 38.0f, 0.82f, 0.98f}, {278.0f, 0.82f, 0.60f}},
        {"SILVER", { 38.0f, 0.82f, 0.98f}, {215.0f, 0.12f, 0.88f}},
    }},
    // 0x04: Storm (lift NOIR to 0.66 linear so cape/legs [4..7] stay crisp charcoal instead of crushed black!)
    {{
        {"BROWN",  { 22.0f, 0.68f, 0.56f}, { 22.0f, 0.68f, 0.56f}},
        {"NOIR",   {220.0f, 0.14f, 0.66f}, {220.0f, 0.14f, 0.66f}},
        {"VIOLET", {278.0f, 0.72f, 0.66f}, {278.0f, 0.72f, 0.66f}},
        {"SILVER", {215.0f, 0.12f, 0.88f}, {215.0f, 0.12f, 0.88f}},
    }},
    // 0x06: Rogue (NOIR keeps original Capcom yellow suit & tan jacket [-1] with dark charcoal accents!)
    {{
        {"BROWN",  { 38.0f, 0.78f, 0.96f}, { 22.0f, 0.72f, 0.46f}},
        {"NOIR",   { -1.0f, 0.00f, 1.00f}, {220.0f, 0.14f, 0.52f}},
        {"VIOLET", { 38.0f, 0.78f, 0.96f}, {278.0f, 0.82f, 0.60f}},
        {"SILVER", { 38.0f, 0.78f, 0.96f}, {215.0f, 0.12f, 0.88f}},
    }},
    // 0x08: Gambit (lift NOIR coat/armor so folds & metallic highlights stay crisp)
    {{
        {"BROWN",  { 36.0f, 0.72f, 0.90f}, { 22.0f, 0.72f, 0.46f}},
        {"NOIR",   {220.0f, 0.14f, 0.56f}, {220.0f, 0.14f, 0.62f}},
        {"VIOLET", {278.0f, 0.72f, 0.62f}, {278.0f, 0.82f, 0.56f}},
        {"SILVER", {215.0f, 0.12f, 0.88f}, {215.0f, 0.14f, 0.68f}},
    }},
    // 0x0A: Sabretooth (NOIR keeps original yellow legs/arms [-1] and lifts dark charcoal chest/back-leg [11..13] to 0.78!)
    {{
        {"BROWN",  { 38.0f, 0.78f, 0.94f}, { 22.0f, 0.72f, 0.76f}},
        {"NOIR",   { -1.0f, 0.00f, 1.00f}, {220.0f, 0.12f, 0.78f}},
        {"VIOLET", {278.0f, 0.76f, 0.84f}, {278.0f, 0.80f, 0.78f}},
        {"SILVER", {215.0f, 0.12f, 0.90f}, {215.0f, 0.12f, 0.86f}},
    }},
    // 0x0C: Juggernaut (lift NOIR armor to 0.68 linear & tights to 0.54 so boots/back foot stay clearly defined!)
    {{
        {"BROWN",  { 26.0f, 0.76f, 0.66f}, { 20.0f, 0.78f, 0.46f}},
        {"NOIR",   {220.0f, 0.14f, 0.68f}, {220.0f, 0.14f, 0.54f}},
        {"VIOLET", {278.0f, 0.78f, 0.62f}, {278.0f, 0.85f, 0.48f}},
        {"SILVER", {215.0f, 0.12f, 0.88f}, {215.0f, 0.14f, 0.68f}},
    }},
    // 0x0E: Magneto (lift NOIR armor/cape for clean silhouette separation)
    {{
        {"BROWN",  { 38.0f, 0.78f, 0.94f}, { 22.0f, 0.72f, 0.46f}},
        {"NOIR",   {220.0f, 0.14f, 0.56f}, {220.0f, 0.16f, 0.64f}},
        {"VIOLET", {278.0f, 0.80f, 0.62f}, {278.0f, 0.70f, 0.76f}},
        {"SILVER", {215.0f, 0.12f, 0.88f}, {215.0f, 0.14f, 0.62f}},
    }},
    // 0x10: Apocalypse (unused)
    {{
        {"BROWN",  { 22.0f, 0.72f, 0.56f}, { 22.0f, 0.72f, 0.46f}},
        {"NOIR",   {220.0f, 0.14f, 0.34f}, {220.0f, 0.14f, 0.34f}},
        {"VIOLET", {278.0f, 0.78f, 0.62f}, {278.0f, 0.78f, 0.56f}},
        {"SILVER", {215.0f, 0.12f, 0.88f}, {215.0f, 0.12f, 0.88f}},
    }},
    // 0x12: Ryu (Gi [8..12] ONLY — skin [1..5] and red headband/gloves [13..14] 100% original!)
    {{
        {"BROWN",  { 24.0f, 0.64f, 0.62f}, { 24.0f, 0.64f, 0.62f}},
        {"NOIR",   {220.0f, 0.14f, 0.52f}, {220.0f, 0.14f, 0.52f}},
        {"VIOLET", {278.0f, 0.68f, 0.68f}, {278.0f, 0.68f, 0.68f}},
        {"SILVER", {215.0f, 0.12f, 0.82f}, {215.0f, 0.12f, 0.82f}},
    }},
    // 0x14: Ken (Gi [8..12] ONLY — skin [1..5] and blonde hair [13..14] 100% original!)
    {{
        {"BROWN",  { 22.0f, 0.72f, 0.56f}, { 22.0f, 0.72f, 0.56f}},
        {"NOIR",   {220.0f, 0.14f, 0.56f}, {220.0f, 0.14f, 0.56f}},
        {"VIOLET", {278.0f, 0.78f, 0.62f}, {278.0f, 0.78f, 0.62f}},
        {"SILVER", {215.0f, 0.12f, 0.88f}, {215.0f, 0.12f, 0.88f}},
    }},
    // 0x16: Chun-Li (Dress & boots [7..12] ONLY — skin [1..6] and gold trim [13..14] 100% original!)
    {{
        {"BROWN",  { 38.0f, 0.82f, 0.98f}, { 22.0f, 0.72f, 0.48f}},
        {"NOIR",   { 38.0f, 0.82f, 0.98f}, {220.0f, 0.14f, 0.38f}},
        {"VIOLET", { 38.0f, 0.82f, 0.98f}, {278.0f, 0.80f, 0.62f}},
        {"SILVER", { 38.0f, 0.82f, 0.98f}, {215.0f, 0.12f, 0.88f}},
    }},
    // 0x18: Dhalsim (Shorts [7..11] ONLY — skin [1..5] 100% original!)
    {{
        {"BROWN",  { 22.0f, 0.72f, 0.52f}, { 22.0f, 0.72f, 0.52f}},
        {"NOIR",   {220.0f, 0.14f, 0.58f}, {220.0f, 0.14f, 0.58f}},
        {"VIOLET", {278.0f, 0.80f, 0.62f}, {278.0f, 0.80f, 0.62f}},
        {"SILVER", {215.0f, 0.12f, 0.88f}, {215.0f, 0.12f, 0.88f}},
    }},
    // 0x1A: Zangief (Trunks/boots [7..10] ONLY — skin [1..6] and gold belt [13..14] 100% original!)
    {{
        {"BROWN",  { 22.0f, 0.72f, 0.52f}, { 22.0f, 0.72f, 0.52f}},
        {"NOIR",   {220.0f, 0.14f, 0.56f}, {220.0f, 0.14f, 0.56f}},
        {"VIOLET", {278.0f, 0.80f, 0.62f}, {278.0f, 0.80f, 0.62f}},
        {"SILVER", {215.0f, 0.12f, 0.88f}, {215.0f, 0.12f, 0.88f}},
    }},
    // 0x1C: M. Bison (Uniform [1..5] + Armor [6..9] — skin [11..14] 100% original!)
    {{
        {"BROWN",  { 22.0f, 0.72f, 0.54f}, { 38.0f, 0.78f, 0.94f}},
        {"NOIR",   {220.0f, 0.14f, 0.56f}, {215.0f, 0.12f, 0.84f}},
        {"VIOLET", {278.0f, 0.80f, 0.62f}, {278.0f, 0.55f, 0.78f}},
        {"SILVER", {215.0f, 0.12f, 0.88f}, {220.0f, 0.14f, 0.42f}},
    }},
    // 0x1E: Akuma (Gi [8..12] ONLY — skin [1..5] and red hair [6..7] 100% original!)
    {{
        {"BROWN",  { 24.0f, 0.68f, 0.60f}, { 24.0f, 0.68f, 0.60f}},
        {"NOIR",   {220.0f, 0.14f, 0.56f}, {220.0f, 0.14f, 0.56f}},
        {"VIOLET", {278.0f, 0.78f, 0.66f}, {278.0f, 0.78f, 0.66f}},
        {"SILVER", {215.0f, 0.12f, 0.84f}, {215.0f, 0.12f, 0.84f}},
    }},
    // 0x20: Charlie (Pants [10..14] have dark green base v=0.13..0.53 -> lift NOIR to 0.82 for crisp folds/pockets!)
    {{
        {"BROWN",  { 38.0f, 0.78f, 0.96f}, { 22.0f, 0.72f, 0.50f}},
        {"NOIR",   { 38.0f, 0.78f, 0.96f}, {220.0f, 0.12f, 0.82f}},
        {"VIOLET", { 38.0f, 0.78f, 0.96f}, {278.0f, 0.80f, 0.62f}},
        {"SILVER", { 38.0f, 0.78f, 0.96f}, {215.0f, 0.12f, 0.88f}},
    }},
    // 0x22: Cammy (Leotard [7..11] ONLY — skin [1..6], red beret [12], blonde hair [13..14] 100% original!)
    {{
        {"BROWN",  { 38.0f, 0.78f, 0.96f}, { 22.0f, 0.72f, 0.50f}},
        {"NOIR",   { 38.0f, 0.78f, 0.96f}, {220.0f, 0.14f, 0.58f}},
        {"VIOLET", { 38.0f, 0.78f, 0.96f}, {278.0f, 0.80f, 0.62f}},
        {"SILVER", { 38.0f, 0.78f, 0.96f}, {215.0f, 0.12f, 0.88f}},
    }},
    // 0x24: Zero Chun-Li (Jumpsuit [6..12] ONLY — skin [1..5] and gold trim [13..14] 100% original!)
    {{
        {"BROWN",  { 38.0f, 0.82f, 0.98f}, { 22.0f, 0.72f, 0.48f}},
        {"NOIR",   { 38.0f, 0.82f, 0.98f}, {220.0f, 0.14f, 0.58f}},
        {"VIOLET", { 38.0f, 0.82f, 0.98f}, {278.0f, 0.80f, 0.62f}},
        {"SILVER", { 38.0f, 0.82f, 0.98f}, {215.0f, 0.12f, 0.88f}},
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

// Preserve crisp Capcom specular highlights & cloth folds on dark/black themes:
// when val_scale < 0.65, keep dark shadows deep matte black while letting bright
// highlights (v > 0.68) pop cleanly as light charcoal/slate instead of flattening!
[[nodiscard]] inline float apply_theme_value(float v, float val_scale) noexcept {
    float nv = v * val_scale;
    if (val_scale < 0.65f) {
        const float hi = std::max(0.0f, (v - 0.68f) / 0.32f);
        nv = (v * v) * (val_scale * 0.90f) + 0.09f + hi * 0.22f;
    }
    return std::clamp(nv, 0.09f, 1.0f);
}

[[nodiscard]] Rgba8 remap_cloth_pixel(Rgba8 src, const RegionTarget& rt, float base_v_boost) noexcept {
    // Sentinel hue_deg < 0 preserves Capcom's exact original P1 ROM color bit-for-bit!
    if (rt.hue_deg < 0.0f) return src;
    const float r = static_cast<float>(src.r) / 255.0f;
    const float g = static_cast<float>(src.g) / 255.0f;
    const float b = static_cast<float>(src.b) / 255.0f;
    float h = 0.0f, s = 0.0f, v = 0.0f;
    rgb_to_hsv(r, g, b, h, s, v);

    if (v < 0.06f && base_v_boost <= 1.05f) return src;
    const float v_norm = std::clamp(v * base_v_boost, 0.0f, 1.0f);
    float nv = apply_theme_value(v_norm, rt.val_scale);
    float ns = rt.sat_val;
    // Preserve Capcom's desaturated pastel specular highlights (e.g. Chun-Li boots/dress [7],[8]
    // where v==1.0 and shading is encoded via lower saturation s<0.70) so highlights never collapse!
    if (v > 0.95f && s < 0.70f) {
        const float lift = (0.70f - s) / 0.70f;
        nv = std::min(0.96f, nv + lift * (0.94f - nv));
        ns = rt.sat_val * (s / 0.70f);
    }
    float nr = 0.0f, ng = 0.0f, nb = 0.0f;
    hsv_to_rgb(rt.hue_deg, ns, nv, nr, ng, nb);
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

    auto apply_color_to_pal = [&](u32 body_pal, u16 char_id, u8 color_idx) noexcept {
        if (color_idx < 2u || color_idx >= kColorCount) return; // C1/C2 are native Capcom palettes!
        const std::size_t cslot = char_id_to_slot(char_id);
        const std::size_t extra_idx = static_cast<std::size_t>(color_idx - 2u); // 0..3 -> C3..C6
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
        const CharClothMasks& cm = kCharClothMasks[cslot];
        // Read Capcom's official P1 body palette from ROM (table @ 0x001145A8, verified 04B73E)
        // so that BOTH skin/eyes/hair/outlines AND remapped clothing ALWAYS derive from the exact
        // original P1 sprite colors — even on P2 side or in mirror matches where Capcom loads P2's
        // alternate skin tones (e.g. Zangief/Charlie/Dhalsim/ZeroChun/Juggernaut/Sabretooth)!
        constexpr u32 kRomPalPtrTable = 0x001145A8u;
        constexpr u32 kRomLimit       = 0x00380000u;
        const u32 p1_rom_base = bus.read32(kRomPalPtrTable + static_cast<u32>(char_id) * 2u);
        const bool has_rom_p1 = (p1_rom_base >= 0x00010000u && p1_rom_base < kRomLimit - 30u);

        for (u32 c = 0u; c < 15u; ++c) {
            const u16 bit = static_cast<u16>(1u << c);
            const bool is_pri = (cm.primary_mask & bit) != 0u;
            const bool is_sec = (cm.secondary_mask & bit) != 0u;

            u16 brightness = 0xF000u;
            bool vram_blackout = false;
            const Rgba8 cur_live = live_pal[color_base + c];
            const bool live_is_black = (cur_live.r == 0u && cur_live.g == 0u && cur_live.b == 0u);
            if (has_rom_p1) {
                const u32 voff = pal_base + (body_pal * 16u + c) * 2u;
                if (voff + 1u < vram.size()) {
                    const u16 orig = static_cast<u16>((static_cast<u16>(vram[voff]) << 8u) | vram[voff + 1u]);
                    if (orig != 0u) {
                        brightness = static_cast<u16>(orig & 0xF000u);
                    } else if (live_is_black) {
                        vram_blackout = true;
                    }
                }
            }

            if (!is_pri && !is_sec) {
                // Non-clothing (skin, eyes, hair, claws, outlines): guarantee 100% original P1 sprite color!
                if (has_rom_p1) {
                    if (vram_blackout) {
                        live_pal[color_base + c] = Rgba8{0, 0, 0, 255};
                    } else {
                        const u16 p1_rgb12 = static_cast<u16>(bus.read16(p1_rom_base + c * 2u) & 0x0FFFu);
                        live_pal[color_base + c] = decode_cps2_color(static_cast<u16>(brightness | p1_rgb12), false);
                    }
                }
                continue;
            }

            if (vram_blackout) {
                live_pal[color_base + c] = Rgba8{0, 0, 0, 255};
                continue;
            }

            const Rgba8 src = has_rom_p1
                ? decode_cps2_color(static_cast<u16>(0xF000u | (bus.read16(p1_rom_base + c * 2u) & 0x0FFFu)), false)
                : live_pal[color_base + c];
            if (src.r == 0u && src.g == 0u && src.b == 0u && cm.base_v_boost <= 1.05f) {
                live_pal[color_base + c] = src;
                continue;
            }
            const Rgba8 remapped = remap_cloth_pixel(src, is_sec ? th.secondary : th.primary, cm.base_v_boost);
            if (has_rom_p1 && brightness != 0xF000u) {
                const u16 remapped_rgb12 = rgb8_to_cps2_rgb12(remapped.r, remapped.g, remapped.b);
                live_pal[color_base + c] = decode_cps2_color(static_cast<u16>(brightness | remapped_rgb12), false);
            } else {
                live_pal[color_base + c] = remapped;
            }
        }
    };

    // 1. Character Select (loop_phase == 0) & Stage Presentation Map (loop_phase == 2):
    //    Both screens render the standing fighters in the exact same OBJ palette slots (pal 12..17).
    //    On the VS / Loading screen (loop_phase >= 4), Capcom displays multi-palette VS portrait
    //    illustrations across pal 4..21 whose index layout is completely different from the 15-color
    //    battle sprite palette (0x001145A8) — leave VS portraits 100% untouched!
    if (mode == 0x0004u) {
        const u16 loop_phase = bus.read16(kAddrSelectLoop);
        if (loop_phase != 0u && loop_phase != 2u) return;

        const u8 active_players = bus.read8(kAddrActivePlayers);
        for (int p = 0; p < 2; ++p) {
            const std::size_t pi = static_cast<std::size_t>(p);
            if ((active_players & (1u << p)) == 0u) continue;
            const u16 c0 = bus.read16(kAddrFighterBase[pi] + kOffCharId2);
            const u16 c1 = bus.read16(kAddrFighterBase[pi + 2u] + kOffCharId2);

            // Hardware-verified Character Select / Stage Map OBJ palette layout (recomp_part_30.cpp 04B77A..04B7B2):
            //   P1: Fighter 1 = pal 12 (0x914180), Fighter 2 = pal 13 (or pal 14 if Fighter 1 is Wolverine 0x0000!)
            //   P2: Fighter 1 = pal 15 (0x9141E0), Fighter 2 = pal 16 (or pal 17 if Fighter 1 is Wolverine 0x0000!)
            // Palettes 18..26 belong to the Select Grid portraits (Sabretooth=18, Zangief=21) and MUST NOT be touched!
            const u32 pal0 = kFighterObjPalStart[pi];
            const u32 pal1 = pal0 + ((c0 == 0x0000u) ? 2u : 1u);
            const u8 locked_count = bus.read8(kAddrCursorBase[pi] + 0x03u);
            if (loop_phase == 0u && locked_count == 0u) {
                const u8 col0 = (state_.preview_active[pi] != 0u)
                    ? state_.preview_color[pi]
                    : state_.team_char_color[pi][char_id_to_slot(c0)];
                apply_color_to_pal(pal0, c0, col0);
            } else {
                apply_color_to_pal(pal0, c0, state_.team_char_color[pi][char_id_to_slot(c0)]);
                const u8 col1 = (loop_phase == 0u && state_.preview_active[pi] != 0u)
                    ? state_.preview_color[pi]
                    : state_.team_char_color[pi][char_id_to_slot(c1)];
                apply_color_to_pal(pal1, c1, col1);
            }
        }
        return;
    }

    // 2. Live Battle (mode == 0x0008) & Post-Match Win Pose Screen (mode == 0x000C):
    //    Follow every active fighter slot (Point & Partner/Assist/3v3).
    //    On mode == 0x000C (yellow "X-MEN vs STREET FIGHTER" win pose), Capcom renders the
    //    winning fighter's exact battle sprite in pal 12 (P1) / pal 15 (P2) — keep custom color!
    if (mode == 0x0008u) {
        for (std::size_t fslot = 0u; fslot < 4u; ++fslot) {
            if (fslot >= 2u && bus.read8(kAddrFighterBase[fslot]) == 0u) continue;
            const std::size_t team = fslot & 1u;
            const u16 cid = bus.read16(kAddrFighterBase[fslot] + kOffCharId2);
            const u8 col = state_.team_char_color[team][char_id_to_slot(cid)];
            apply_color_to_pal(kFighterObjPalStart[fslot], cid, col);
        }
    } else if (mode == 0x000Cu) {
        for (std::size_t team = 0u; team < 2u; ++team) {
            if (bus.read8(kAddrFighterBase[team]) == 0u) continue;
            const u16 cid = bus.read16(kAddrFighterBase[team] + kOffCharId2);
            const u8 col = state_.team_char_color[team][char_id_to_slot(cid)];
            apply_color_to_pal(kFighterObjPalStart[team], cid, col);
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

void CustomPaletteSystem::apply_host_palette(
    const MemoryBus& bus,
    u32 host_pal_slot,
    u16 char_id,
    int team,
    u8 bright,
    std::span<Rgba8, kCps2PaletteColors> live_pal) const noexcept {
    if (!enabled_) return;
    const u8 color_idx = color_for(team, char_id);
    if (color_idx < 2u || color_idx >= kColorCount) return;

    const std::size_t cslot = char_id_to_slot(char_id);
    const std::size_t extra_idx = static_cast<std::size_t>(color_idx - 2u);
    const std::size_t color_base = static_cast<std::size_t>(host_pal_slot) * 16u;
    if (color_base + 16u > live_pal.size()) return;

    const u16 brightness = static_cast<u16>(static_cast<u16>(bright & 0x0Fu) << 12u);
    const auto& user_ov = user_overrides_[cslot][extra_idx];
    if (user_ov.valid) {
        for (u32 c = 0u; c < 15u; ++c) {
            live_pal[color_base + c] = decode_cps2_color(static_cast<u16>(brightness | user_ov.rgb12[c]), false);
        }
        return;
    }

    const ThemeSpec& th = kCharThemes[cslot][extra_idx];
    const CharClothMasks& cm = kCharClothMasks[cslot];
    constexpr u32 kRomPalPtrTable = 0x001145A8u;
    constexpr u32 kRomLimit       = 0x00380000u;
    const u32 p1_rom_base = bus.read32(kRomPalPtrTable + static_cast<u32>(char_id) * 2u);
    const bool has_rom_p1 = (p1_rom_base >= 0x00010000u && p1_rom_base < kRomLimit - 30u);

    for (u32 c = 0u; c < 15u; ++c) {
        const u16 bit = static_cast<u16>(1u << c);
        const bool is_pri = (cm.primary_mask & bit) != 0u;
        const bool is_sec = (cm.secondary_mask & bit) != 0u;
        if (!is_pri && !is_sec) {
            if (has_rom_p1) {
                const u16 p1_rgb12 = static_cast<u16>(bus.read16(p1_rom_base + c * 2u) & 0x0FFFu);
                live_pal[color_base + c] = decode_cps2_color(static_cast<u16>(brightness | p1_rgb12), false);
            }
            continue;
        }
        const Rgba8 src = has_rom_p1
            ? decode_cps2_color(static_cast<u16>(0xF000u | (bus.read16(p1_rom_base + c * 2u) & 0x0FFFu)), false)
            : live_pal[color_base + c];
        if (src.r == 0u && src.g == 0u && src.b == 0u && cm.base_v_boost <= 1.05f) {
            live_pal[color_base + c] = src;
            continue;
        }
        const Rgba8 remapped = remap_cloth_pixel(src, is_sec ? th.secondary : th.primary, cm.base_v_boost);
        if (brightness != 0xF000u) {
            const u16 remapped_rgb12 = rgb8_to_cps2_rgb12(remapped.r, remapped.g, remapped.b);
            live_pal[color_base + c] = decode_cps2_color(static_cast<u16>(brightness | remapped_rgb12), false);
        } else {
            live_pal[color_base + c] = remapped;
        }
    }
}

const char* CustomPaletteSystem::theme_name(u16 char_id, u8 color_idx) noexcept {
    if (color_idx == 0u) return "P1";
    if (color_idx == 1u) return "P2";
    if (color_idx >= kColorCount) return "";
    return kCharThemes[char_id_to_slot(char_id)][static_cast<std::size_t>(color_idx - 2u)].name;
}

} // namespace xmvsf::hal
