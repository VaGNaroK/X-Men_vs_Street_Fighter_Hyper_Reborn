#include "xmvsf/hal/country_flags.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace xmvsf::hal {

namespace {

struct Rgb {
    u8 r, g, b;
};

constexpr Rgb kBlack  { 12,  14,  18};
constexpr Rgb kWhite  {248, 248, 248};
constexpr Rgb kRed    {216,  32,  38};
constexpr Rgb kDarkRed{164,  20,  28};
constexpr Rgb kBlue   { 24,  72, 184};
constexpr Rgb kNavy   { 16,  38, 112};
constexpr Rgb kSky    { 96, 178, 242};
constexpr Rgb kGreen  { 18, 154,  58};
constexpr Rgb kDarkGrn{ 12, 108,  44};
constexpr Rgb kYellow {248, 212,  24};
constexpr Rgb kOrange {236, 128,  20};

inline void put_px(std::vector<u8>& rgba, int w, int h, int x, int y, Rgb c) noexcept {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                             static_cast<std::size_t>(x)) * 4u;
    if (off + 3u >= rgba.size()) return;
    rgba[off + 0u] = c.r;
    rgba[off + 1u] = c.g;
    rgba[off + 2u] = c.b;
    rgba[off + 3u] = 255u;
}

inline void fill_rect(std::vector<u8>& rgba, int w, int h, int x0, int y0, int rw, int rh, Rgb c) noexcept {
    for (int y = y0; y < y0 + rh; ++y) {
        for (int x = x0; x < x0 + rw; ++x) {
            put_px(rgba, w, h, x, y, c);
        }
    }
}

[[nodiscard]] bool eq_cc(std::string_view a, const char* b) noexcept {
    if (a.size() < 2u) return false;
    return std::toupper(static_cast<unsigned char>(a[0])) == b[0] &&
           std::toupper(static_cast<unsigned char>(a[1])) == b[1];
}

} // namespace

int find_country_index(std::string_view code) noexcept {
    for (std::size_t i = 0u; i < kSupportedCountries.size(); ++i) {
        if (eq_cc(code, kSupportedCountries[i].code)) {
            return static_cast<int>(i);
        }
    }
    return static_cast<int>(kSupportedCountries.size() - 1u);
}

void draw_country_flag_rgba(
    std::vector<u8>& rgba,
    int canvas_w,
    int canvas_h,
    int x0,
    int y0,
    std::string_view cc) noexcept {
    // 1px dark outer border around the 14x9 inner flag artwork
    fill_rect(rgba, canvas_w, canvas_h, x0, y0, kFlagWidth, kFlagHeight, kBlack);
    const int ix = x0 + 1;
    const int iy = y0 + 1;
    constexpr int iw = 14;
    constexpr int ih = 9;

    auto h3 = [&](Rgb t, Rgb m, Rgb b) noexcept {
        fill_rect(rgba, canvas_w, canvas_h, ix, iy + 0, iw, 3, t);
        fill_rect(rgba, canvas_w, canvas_h, ix, iy + 3, iw, 3, m);
        fill_rect(rgba, canvas_w, canvas_h, ix, iy + 6, iw, 3, b);
    };
    auto v3 = [&](Rgb l, Rgb m, Rgb r) noexcept {
        fill_rect(rgba, canvas_w, canvas_h, ix + 0, iy, 5, ih, l);
        fill_rect(rgba, canvas_w, canvas_h, ix + 5, iy, 4, ih, m);
        fill_rect(rgba, canvas_w, canvas_h, ix + 9, iy, 5, ih, r);
    };

    if (eq_cc(cc, "BR")) {
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, iw, ih, kGreen);
        // Yellow diamond
        for (int dy = -3; dy <= 3; ++dy) {
            const int half = 5 - std::abs(dy) * 3 / 2;
            fill_rect(rgba, canvas_w, canvas_h, ix + 7 - half, iy + 4 + dy, half * 2, 1, kYellow);
        }
        // Blue globe + white band
        fill_rect(rgba, canvas_w, canvas_h, ix + 5, iy + 3, 4, 3, kBlue);
        fill_rect(rgba, canvas_w, canvas_h, ix + 5, iy + 4, 4, 1, kWhite);
    } else if (eq_cc(cc, "AR")) {
        h3(kSky, kWhite, kSky);
        fill_rect(rgba, canvas_w, canvas_h, ix + 6, iy + 4, 2, 1, kYellow);
    } else if (eq_cc(cc, "CL")) {
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, iw, 4, kWhite);
        fill_rect(rgba, canvas_w, canvas_h, ix, iy + 4, iw, 5, kRed);
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, 5, 4, kBlue);
        put_px(rgba, canvas_w, canvas_h, ix + 2, iy + 2, kWhite);
    } else if (eq_cc(cc, "CO")) {
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, iw, 5, kYellow);
        fill_rect(rgba, canvas_w, canvas_h, ix, iy + 5, iw, 2, kBlue);
        fill_rect(rgba, canvas_w, canvas_h, ix, iy + 7, iw, 2, kRed);
    } else if (eq_cc(cc, "PE")) {
        v3(kRed, kWhite, kRed);
    } else if (eq_cc(cc, "UY")) {
        for (int r = 0; r < ih; ++r) {
            fill_rect(rgba, canvas_w, canvas_h, ix, iy + r, iw, 1, (r & 1) ? kBlue : kWhite);
        }
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, 5, 5, kWhite);
        fill_rect(rgba, canvas_w, canvas_h, ix + 2, iy + 2, 2, 2, kYellow);
    } else if (eq_cc(cc, "MX")) {
        v3(kDarkGrn, kWhite, kRed);
        fill_rect(rgba, canvas_w, canvas_h, ix + 6, iy + 4, 2, 2, Rgb{128, 80, 36});
    } else if (eq_cc(cc, "US")) {
        for (int r = 0; r < ih; ++r) {
            fill_rect(rgba, canvas_w, canvas_h, ix, iy + r, iw, 1, (r & 1) ? kWhite : kRed);
        }
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, 6, 5, kNavy);
        put_px(rgba, canvas_w, canvas_h, ix + 1, iy + 1, kWhite);
        put_px(rgba, canvas_w, canvas_h, ix + 4, iy + 1, kWhite);
        put_px(rgba, canvas_w, canvas_h, ix + 2, iy + 3, kWhite);
    } else if (eq_cc(cc, "CA")) {
        v3(kRed, kWhite, kRed);
        fill_rect(rgba, canvas_w, canvas_h, ix + 6, iy + 3, 2, 3, kRed);
    } else if (eq_cc(cc, "PT")) {
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, 5, ih, kDarkGrn);
        fill_rect(rgba, canvas_w, canvas_h, ix + 5, iy, 9, ih, kRed);
        fill_rect(rgba, canvas_w, canvas_h, ix + 4, iy + 3, 2, 3, kYellow);
    } else if (eq_cc(cc, "ES")) {
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, iw, 2, kRed);
        fill_rect(rgba, canvas_w, canvas_h, ix, iy + 2, iw, 5, kYellow);
        fill_rect(rgba, canvas_w, canvas_h, ix, iy + 7, iw, 2, kRed);
        fill_rect(rgba, canvas_w, canvas_h, ix + 3, iy + 3, 2, 3, kDarkRed);
    } else if (eq_cc(cc, "FR")) {
        v3(kBlue, kWhite, kRed);
    } else if (eq_cc(cc, "UK")) {
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, iw, ih, kNavy);
        // Diagonal white/red cross + central St George cross
        fill_rect(rgba, canvas_w, canvas_h, ix, iy + 3, iw, 3, kWhite);
        fill_rect(rgba, canvas_w, canvas_h, ix + 5, iy, 4, ih, kWhite);
        fill_rect(rgba, canvas_w, canvas_h, ix, iy + 4, iw, 1, kRed);
        fill_rect(rgba, canvas_w, canvas_h, ix + 6, iy, 2, ih, kRed);
    } else if (eq_cc(cc, "DE")) {
        h3(kBlack, kRed, kYellow);
    } else if (eq_cc(cc, "IT")) {
        v3(kGreen, kWhite, kRed);
    } else if (eq_cc(cc, "JP")) {
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, iw, ih, kWhite);
        fill_rect(rgba, canvas_w, canvas_h, ix + 5, iy + 2, 4, 5, kRed);
        fill_rect(rgba, canvas_w, canvas_h, ix + 4, iy + 3, 6, 3, kRed);
    } else if (eq_cc(cc, "KR")) {
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, iw, ih, kWhite);
        fill_rect(rgba, canvas_w, canvas_h, ix + 5, iy + 2, 4, 2, kRed);
        fill_rect(rgba, canvas_w, canvas_h, ix + 5, iy + 4, 4, 2, kBlue);
        put_px(rgba, canvas_w, canvas_h, ix + 2, iy + 1, kBlack);
        put_px(rgba, canvas_w, canvas_h, ix + 11, iy + 1, kBlack);
        put_px(rgba, canvas_w, canvas_h, ix + 2, iy + 7, kBlack);
        put_px(rgba, canvas_w, canvas_h, ix + 11, iy + 7, kBlack);
    } else if (eq_cc(cc, "CN")) {
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, iw, ih, kRed);
        fill_rect(rgba, canvas_w, canvas_h, ix + 2, iy + 2, 2, 2, kYellow);
        put_px(rgba, canvas_w, canvas_h, ix + 5, iy + 1, kYellow);
        put_px(rgba, canvas_w, canvas_h, ix + 5, iy + 3, kYellow);
    } else if (eq_cc(cc, "AU")) {
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, iw, ih, kNavy);
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, 6, 4, kRed);
        fill_rect(rgba, canvas_w, canvas_h, ix + 2, iy, 2, 4, kWhite);
        fill_rect(rgba, canvas_w, canvas_h, ix, iy + 1, 6, 2, kWhite);
        put_px(rgba, canvas_w, canvas_h, ix + 10, iy + 2, kWhite);
        put_px(rgba, canvas_w, canvas_h, ix + 11, iy + 6, kWhite);
        put_px(rgba, canvas_w, canvas_h, ix + 9, iy + 5, kWhite);
    } else if (eq_cc(cc, "NL")) {
        h3(kRed, kWhite, kBlue);
    } else if (eq_cc(cc, "SE")) {
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, iw, ih, kBlue);
        fill_rect(rgba, canvas_w, canvas_h, ix, iy + 4, iw, 2, kYellow);
        fill_rect(rgba, canvas_w, canvas_h, ix + 4, iy, 2, ih, kYellow);
    } else if (eq_cc(cc, "PL")) {
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, iw, 4, kWhite);
        fill_rect(rgba, canvas_w, canvas_h, ix, iy + 4, iw, 5, kRed);
    } else if (eq_cc(cc, "RU")) {
        h3(kWhite, kBlue, kRed);
    } else {
        // "XX" Generic World / Globe flag
        fill_rect(rgba, canvas_w, canvas_h, ix, iy, iw, ih, kNavy);
        fill_rect(rgba, canvas_w, canvas_h, ix + 4, iy + 2, 6, 5, kSky);
        fill_rect(rgba, canvas_w, canvas_h, ix + 5, iy + 3, 2, 2, kGreen);
        fill_rect(rgba, canvas_w, canvas_h, ix + 8, iy + 4, 2, 2, kGreen);
    }
}

} // namespace xmvsf::hal
