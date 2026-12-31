#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <vector>

#include "xmvsf/core/types.hpp"

namespace xmvsf::hal {

/// Standard XMVSF Hyper Reborn arcade typography palettes (Spec 022).
enum class ArcadeTextPalette : u8 {
    GoldFire     = 0, ///< White-yellow highlight -> Gold -> Flame Orange -> Ruby Red
    ElectricCyan = 1, ///< Pure White -> Electric Cyan -> Arcade Blue -> Royal Sapphire
};

namespace detail {

struct ArcadeGlyph7x9 {
    char ch;
    std::array<u8, 9> rows; // 7-bit wide bitmaps (bit 6 = left, bit 0 = right)
};

inline constexpr std::array<ArcadeGlyph7x9, 44> kArcadeFont7x9 = {{
    {'A', {0x1C, 0x3E, 0x63, 0x63, 0x7F, 0x7F, 0x63, 0x63, 0x63}},
    {'B', {0x7E, 0x7F, 0x63, 0x7E, 0x7E, 0x63, 0x63, 0x7F, 0x7E}},
    {'C', {0x3E, 0x7F, 0x63, 0x60, 0x60, 0x60, 0x63, 0x7F, 0x3E}},
    {'D', {0x7C, 0x7E, 0x67, 0x63, 0x63, 0x63, 0x67, 0x7E, 0x7C}},
    {'E', {0x7F, 0x7F, 0x60, 0x7E, 0x7E, 0x60, 0x60, 0x7F, 0x7F}},
    {'F', {0x7F, 0x7F, 0x60, 0x7E, 0x7E, 0x60, 0x60, 0x60, 0x60}},
    {'G', {0x3E, 0x7F, 0x63, 0x60, 0x6F, 0x6F, 0x63, 0x7F, 0x3E}},
    {'H', {0x63, 0x63, 0x63, 0x7F, 0x7F, 0x63, 0x63, 0x63, 0x63}},
    {'I', {0x3E, 0x3E, 0x1C, 0x1C, 0x1C, 0x1C, 0x1C, 0x3E, 0x3E}},
    {'J', {0x1F, 0x1F, 0x06, 0x06, 0x06, 0x66, 0x66, 0x7E, 0x3C}},
    {'K', {0x63, 0x66, 0x6C, 0x78, 0x78, 0x6C, 0x66, 0x63, 0x63}},
    {'L', {0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0x7F, 0x7F}},
    {'M', {0x63, 0x77, 0x7F, 0x7F, 0x6B, 0x63, 0x63, 0x63, 0x63}},
    {'N', {0x63, 0x73, 0x7B, 0x7F, 0x6F, 0x67, 0x63, 0x63, 0x63}},
    {'O', {0x3E, 0x7F, 0x63, 0x63, 0x63, 0x63, 0x63, 0x7F, 0x3E}},
    {'P', {0x7E, 0x7F, 0x63, 0x7F, 0x7E, 0x60, 0x60, 0x60, 0x60}},
    {'Q', {0x3E, 0x7F, 0x63, 0x63, 0x63, 0x6B, 0x66, 0x7D, 0x3B}},
    {'R', {0x7E, 0x7F, 0x63, 0x63, 0x7E, 0x7C, 0x66, 0x63, 0x63}},
    {'S', {0x3F, 0x7F, 0x60, 0x7E, 0x3F, 0x03, 0x63, 0x7F, 0x3E}},
    {'T', {0x7F, 0x7F, 0x1C, 0x1C, 0x1C, 0x1C, 0x1C, 0x1C, 0x1C}},
    {'U', {0x63, 0x63, 0x63, 0x63, 0x63, 0x63, 0x63, 0x7F, 0x3E}},
    {'V', {0x63, 0x63, 0x63, 0x63, 0x63, 0x36, 0x36, 0x1C, 0x1C}},
    {'W', {0x63, 0x63, 0x63, 0x63, 0x6B, 0x7F, 0x7F, 0x77, 0x63}},
    {'X', {0x63, 0x63, 0x36, 0x1C, 0x1C, 0x1C, 0x36, 0x63, 0x63}},
    {'Y', {0x63, 0x63, 0x63, 0x36, 0x1C, 0x1C, 0x1C, 0x1C, 0x1C}},
    {'Z', {0x7F, 0x7F, 0x06, 0x0C, 0x18, 0x30, 0x60, 0x7F, 0x7F}},
    {'0', {0x3E, 0x7F, 0x63, 0x67, 0x6B, 0x73, 0x63, 0x7F, 0x3E}},
    {'1', {0x1C, 0x3C, 0x1C, 0x1C, 0x1C, 0x1C, 0x1C, 0x7F, 0x7F}},
    {'2', {0x3E, 0x7F, 0x63, 0x06, 0x1C, 0x30, 0x60, 0x7F, 0x7F}},
    {'3', {0x3E, 0x7F, 0x63, 0x06, 0x1E, 0x06, 0x63, 0x7F, 0x3E}},
    {'4', {0x0E, 0x1E, 0x36, 0x66, 0x7F, 0x7F, 0x06, 0x06, 0x06}},
    {'5', {0x7F, 0x7F, 0x60, 0x7E, 0x7F, 0x03, 0x63, 0x7F, 0x3E}},
    {'6', {0x3E, 0x7F, 0x60, 0x7E, 0x7F, 0x63, 0x63, 0x7F, 0x3E}},
    {'7', {0x7F, 0x7F, 0x03, 0x06, 0x0C, 0x18, 0x18, 0x18, 0x18}},
    {'8', {0x3E, 0x7F, 0x63, 0x7F, 0x3E, 0x63, 0x63, 0x7F, 0x3E}},
    {'9', {0x3E, 0x7F, 0x63, 0x63, 0x7F, 0x3F, 0x03, 0x7F, 0x3E}},
    {'!', {0x1C, 0x1C, 0x1C, 0x1C, 0x1C, 0x1C, 0x00, 0x1C, 0x1C}},
    {'?', {0x3E, 0x7F, 0x63, 0x06, 0x1C, 0x1C, 0x00, 0x1C, 0x1C}},
    {'-', {0x00, 0x00, 0x00, 0x7F, 0x7F, 0x00, 0x00, 0x00, 0x00}},
    {'+', {0x00, 0x1C, 0x1C, 0x7F, 0x7F, 0x1C, 0x1C, 0x00, 0x00}},
    {'/', {0x03, 0x06, 0x06, 0x0C, 0x18, 0x30, 0x30, 0x60, 0x60}},
    {':', {0x00, 0x1C, 0x1C, 0x00, 0x00, 0x00, 0x1C, 0x1C, 0x00}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1C, 0x1C}},
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
}};

[[nodiscard]] inline const ArcadeGlyph7x9* find_arcade_glyph(char raw) noexcept {
    const char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
    for (const auto& g : kArcadeFont7x9) {
        if (g.ch == ch) return &g;
    }
    return nullptr;
}

inline void blend_arcade_px(
    std::vector<u8>& buf, int w, int h, int x, int y, u8 r, u8 g, u8 b, u8 a) noexcept {
    if (x < 0 || y < 0 || x >= w || y >= h || a == 0u) return;
    const std::size_t off =
        (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4u;
    if (a == 255u || buf[off + 3u] == 0u) {
        buf[off + 0u] = r;
        buf[off + 1u] = g;
        buf[off + 2u] = b;
        buf[off + 3u] = a;
        return;
    }
    const u32 sa = a;
    const u32 inv = 255u - sa;
    buf[off + 0u] = static_cast<u8>((static_cast<u32>(r) * sa + static_cast<u32>(buf[off + 0u]) * inv) / 255u);
    buf[off + 1u] = static_cast<u8>((static_cast<u32>(g) * sa + static_cast<u32>(buf[off + 1u]) * inv) / 255u);
    buf[off + 2u] = static_cast<u8>((static_cast<u32>(b) * sa + static_cast<u32>(buf[off + 2u]) * inv) / 255u);
    buf[off + 3u] = static_cast<u8>(std::min<u32>(255u, sa + (static_cast<u32>(buf[off + 3u]) * inv) / 255u));
}

} // namespace detail

/// Pixel width of `text` rendered with `draw_xmvsf_arcade_text` at integer `scale` (1 or 2).
[[nodiscard]] inline int measure_xmvsf_arcade_text_w(const char* text, int scale = 2) noexcept {
    int len = 0;
    while (text && text[len] != '\0') ++len;
    if (len == 0) return 0;
    const int s = std::max(1, scale);
    const int adv = 8 * s;
    const int slant_max = (s >= 2) ? 4 : 2;
    return len * adv - s + slant_max;
}

/// Draw Capcom XMVSF-style italic bold arcade text (Spec 022) with 3D drop shadow,
/// thick black outline, vertical metallic gradient, and optional animated impact flash / sheen.
/// Set `age < 0` for static headers (no white flash or moving sheen).
inline void draw_xmvsf_arcade_text(
    std::vector<u8>& buf,
    int w,
    int h,
    int x0,
    int y0,
    const char* text,
    ArcadeTextPalette palette,
    int scale = 2,
    int age = -1,
    u8 alpha = 255u) noexcept {
    if (!text || alpha == 0u) return;
    constexpr int kGlyphW = 7;
    constexpr int kGlyphH = 9;
    const int s = std::max(1, scale);
    const int adv = (kGlyphW + 1) * s;
    const int sh_off = (s >= 2) ? 3 : 2;
    const bool animated = (age >= 0);
    const bool impact_flash = animated && (age < 4);
    const int sheen_pos = animated ? ((age - 4) * 5) : -9999;

    auto sample_bit = [&](int ci, int gx, int gy) noexcept -> bool {
        if (gx < 0 || gx >= kGlyphW || gy < 0 || gy >= kGlyphH) return false;
        const auto* gl = detail::find_arcade_glyph(text[ci]);
        if (!gl) return false;
        return ((gl->rows[static_cast<std::size_t>(gy)] >> (6 - gx)) & 1u) != 0u;
    };

    // Pass 1: 3D drop shadow + thick black arcade outline
    for (int ci = 0; text[ci] != '\0'; ++ci) {
        if (text[ci] == ' ') continue;
        const int cx = x0 + ci * adv;
        for (int gy = 0; gy < kGlyphH; ++gy) {
            const int slant = (s >= 2) ? ((kGlyphH - 1 - gy) / 2) : ((kGlyphH - 1 - gy) / 4);
            for (int gx = 0; gx < kGlyphW; ++gx) {
                if (!sample_bit(ci, gx, gy)) continue;
                const int px0 = cx + gx * s + slant;
                const int py0 = y0 + gy * s;
                const u8 sh_a = static_cast<u8>((static_cast<u32>(alpha) * 200u) / 255u);
                for (int dy = 0; dy < s; ++dy) {
                    for (int dx = 0; dx < s; ++dx) {
                        detail::blend_arcade_px(buf, w, h, px0 + dx + sh_off, py0 + dy + sh_off, 6u, 10u, 26u, sh_a);
                    }
                }
                for (int oy = -1; oy <= s; ++oy) {
                    for (int ox = -1; ox <= s; ++ox) {
                        detail::blend_arcade_px(buf, w, h, px0 + ox, py0 + oy, 8u, 8u, 16u, alpha);
                    }
                }
            }
        }
    }

    // Pass 2: Vibrant Capcom vertical metallic gradient + optional diagonal sheen
    for (int ci = 0; text[ci] != '\0'; ++ci) {
        if (text[ci] == ' ') continue;
        const int cx = x0 + ci * adv;
        for (int gy = 0; gy < kGlyphH; ++gy) {
            const int slant = (s >= 2) ? ((kGlyphH - 1 - gy) / 2) : ((kGlyphH - 1 - gy) / 4);
            for (int gx = 0; gx < kGlyphW; ++gx) {
                if (!sample_bit(ci, gx, gy)) continue;
                const int px0 = cx + gx * s + slant;
                const int py0 = y0 + gy * s;

                for (int dy = 0; dy < s; ++dy) {
                    const int row18 = ((gy * s + dy) * 18) / (kGlyphH * s); // normalized 0..17
                    u8 r = 255u, g = 255u, b = 255u;
                    if (impact_flash) {
                        r = 255u; g = 255u; b = 255u;
                    } else if (palette == ArcadeTextPalette::GoldFire) {
                        if (row18 <= 2) {
                            r = 255u; g = 255u; b = 220u;
                        } else if (row18 <= 7) {
                            r = 255u; g = static_cast<u8>(240 - (row18 - 3) * 8); b = 48u;
                        } else if (row18 <= 12) {
                            r = 255u; g = static_cast<u8>(185 - (row18 - 8) * 20); b = 20u;
                        } else {
                            r = static_cast<u8>(235 - (row18 - 13) * 14);
                            g = static_cast<u8>(80 - (row18 - 13) * 12);
                            b = 18u;
                        }
                    } else {
                        if (row18 <= 2) {
                            r = 245u; g = 255u; b = 255u;
                        } else if (row18 <= 7) {
                            r = static_cast<u8>(140 - (row18 - 3) * 22);
                            g = 248u;
                            b = 255u;
                        } else if (row18 <= 12) {
                            r = 28u;
                            g = static_cast<u8>(215 - (row18 - 8) * 22);
                            b = 255u;
                        } else {
                            r = 18u;
                            g = static_cast<u8>(115 - (row18 - 13) * 14);
                            b = static_cast<u8>(235 - (row18 - 13) * 12);
                        }
                    }

                    for (int dx = 0; dx < s; ++dx) {
                        u8 fr = r, fg = g, fb = b;
                        if (animated && !impact_flash) {
                            const int lx = (px0 + dx) - x0;
                            const int diag = lx + row18;
                            if (std::abs(diag - sheen_pos) <= 5) {
                                fr = static_cast<u8>(std::min(255, static_cast<int>(r) + 110));
                                fg = static_cast<u8>(std::min(255, static_cast<int>(g) + 110));
                                fb = static_cast<u8>(std::min(255, static_cast<int>(b) + 110));
                            }
                        }
                        detail::blend_arcade_px(buf, w, h, px0 + dx, py0 + dy, fr, fg, fb, alpha);
                    }
                }
            }
        }
    }
}

/// Draw angled Capcom arcade speed-lines behind a callout or header (Spec 022).
inline void draw_xmvsf_speed_bars(
    std::vector<u8>& buf,
    int w,
    int h,
    int x0,
    int y0,
    int bar_w,
    bool from_left,
    u8 alpha = 255u,
    bool symmetric = false) noexcept {
    if (bar_w <= 0 || alpha == 0u) return;
    const u8 bar_a = static_cast<u8>((static_cast<u32>(alpha) * 175u) / 255u);
    const int half = std::max(1, bar_w / 2);
    for (int row = 0; row < 3; ++row) {
        const int y = y0 + row;
        for (int i = 0; i < bar_w; ++i) {
            const int x = x0 + i + (2 - row);
            const int dist = symmetric
                ? (half - std::abs(i - half))
                : (from_left ? (bar_w - 1 - i) : i);
            const int denom = symmetric ? half : bar_w;
            const u8 taper_a = static_cast<u8>((static_cast<u32>(bar_a) * static_cast<u32>(std::max(0, dist))) /
                                               static_cast<u32>(std::max(1, denom)));
            const u8 r = (row == 1) ? 255u : 64u;
            const u8 g = (row == 1) ? 240u : 232u;
            const u8 b = (row == 1) ? 140u : 255u;
            detail::blend_arcade_px(buf, w, h, x, y, r, g, b, taper_a);
        }
    }
}

} // namespace xmvsf::hal
