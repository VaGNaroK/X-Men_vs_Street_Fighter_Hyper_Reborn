#pragma once

#include "xmvsf/core/types.hpp"

#include <array>
#include <string_view>
#include <vector>

namespace xmvsf::hal {

/// Supported country entries for Online Lobby flag selection.
struct CountryEntry {
    const char* code; // 2-letter ISO-3166-1 alpha-2 (e.g. "BR")
    const char* name; // Short uppercase display name
};

inline constexpr std::array<CountryEntry, 24> kSupportedCountries = {{
    {"BR", "BRAZIL"},
    {"AR", "ARGENTINA"},
    {"CL", "CHILE"},
    {"CO", "COLOMBIA"},
    {"PE", "PERU"},
    {"UY", "URUGUAY"},
    {"MX", "MEXICO"},
    {"US", "USA"},
    {"CA", "CANADA"},
    {"PT", "PORTUGAL"},
    {"ES", "SPAIN"},
    {"FR", "FRANCE"},
    {"UK", "UK"},
    {"DE", "GERMANY"},
    {"IT", "ITALY"},
    {"JP", "JAPAN"},
    {"KR", "KOREA"},
    {"CN", "CHINA"},
    {"AU", "AUSTRALIA"},
    {"NL", "NETHERLANDS"},
    {"SE", "SWEDEN"},
    {"PL", "POLAND"},
    {"RU", "RUSSIA"},
    {"XX", "WORLD"},
}};

/// Pixel-art flag dimensions (including 1px crisp dark border).
inline constexpr int kFlagWidth  = 16;
inline constexpr int kFlagHeight = 11;

/// Returns index in `kSupportedCountries` for `code` (fallback = `"XX"` index 23).
[[nodiscard]] int find_country_index(std::string_view code) noexcept;

/// Draws a crisp 16x11 pixel-art country flag with a 1px dark border onto an RGBA8 canvas.
void draw_country_flag_rgba(
    std::vector<u8>& rgba,
    int canvas_w,
    int canvas_h,
    int x0,
    int y0,
    std::string_view country_code) noexcept;

} // namespace xmvsf::hal
