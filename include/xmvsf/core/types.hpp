#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>

namespace xmvsf {

using u8  = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i8  = std::int8_t;
using i16 = std::int16_t;
using i32 = std::int32_t;
using i64 = std::int64_t;

[[nodiscard]] constexpr u16 bswap16(u16 v) noexcept {
    return static_cast<u16>((v >> 8) | (v << 8));
}

[[nodiscard]] constexpr u32 bswap32(u32 v) noexcept {
    return ((v & 0x000000FFu) << 24) |
           ((v & 0x0000FF00u) << 8)  |
           ((v & 0x00FF0000u) >> 8)  |
           ((v & 0xFF000000u) >> 24);
}

[[nodiscard]] constexpr u16 read_be16(const u8* ptr) noexcept {
    return static_cast<u16>((static_cast<u16>(ptr[0]) << 8) | ptr[1]);
}

[[nodiscard]] constexpr u32 read_be32(const u8* ptr) noexcept {
    return (static_cast<u32>(ptr[0]) << 24) |
           (static_cast<u32>(ptr[1]) << 16) |
           (static_cast<u32>(ptr[2]) << 8)  |
           static_cast<u32>(ptr[3]);
}

constexpr void write_be16(u8* ptr, u16 val) noexcept {
    ptr[0] = static_cast<u8>((val >> 8) & 0xFFu);
    ptr[1] = static_cast<u8>(val & 0xFFu);
}

constexpr void write_be32(u8* ptr, u32 val) noexcept {
    ptr[0] = static_cast<u8>((val >> 24) & 0xFFu);
    ptr[1] = static_cast<u8>((val >> 16) & 0xFFu);
    ptr[2] = static_cast<u8>((val >> 8) & 0xFFu);
    ptr[3] = static_cast<u8>(val & 0xFFu);
}

[[nodiscard]] constexpr u32 bit(u32 val, int pos) noexcept {
    return (val >> pos) & 1u;
}

} // namespace xmvsf
