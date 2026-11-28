#pragma once

#include "xmvsf/core/types.hpp"

#include <array>
#include <filesystem>
#include <string>

namespace xmvsf::hal {

/// Minimal 93C46 serial EEPROM (64 x 16-bit words = 128 bytes) for Capcom CPS-2.
/// Wired to 0x804040 (CS=bit14, CLK=bit13, DI=bit12) and 0x804020 (DO=bit0).
class Eeprom93C46 {
public:
    static constexpr std::size_t kWordCount = 64;
    static constexpr std::size_t kByteSize  = kWordCount * 2; // 128 bytes (Big-Endian words)

    Eeprom93C46() noexcept { reset(); }

    void reset() noexcept;

    /// Drives the CS, CLK, DI lines (called on writes to 0x804040).
    void write_lines(bool cs, bool clk, bool di) noexcept;

    /// Returns current DO pin state (bit 0 of 0x804020).
    [[nodiscard]] bool read_do() const noexcept { return do_bit_; }

    /// Loads 128-byte Big-Endian 93C46 EEPROM image from disk. Clears dirty flag on success.
    [[nodiscard]] bool load_from_file(const std::filesystem::path& path, std::string& error_out);

    /// Atomically saves 128-byte Big-Endian 93C46 EEPROM image to disk. Clears dirty flag on success.
    [[nodiscard]] bool save_to_file(const std::filesystem::path& path, std::string& error_out);

    /// True when the EEPROM contents have been modified since the last load/save/reset.
    [[nodiscard]] bool is_dirty() const noexcept { return dirty_; }
    void clear_dirty() noexcept { dirty_ = false; }
    [[nodiscard]] bool is_idle() const noexcept { return state_ == State::Idle; }

    [[nodiscard]] const std::array<u16, kWordCount>& words() const noexcept { return mem_; }
    std::array<u16, kWordCount>& words_mut() noexcept { return mem_; }

    struct Snapshot {
        std::array<u16, 64> mem{};
        u8 state = 0;
        u8 flags = 0; // bit0=prev_cs, bit1=prev_clk, bit2=do_bit, bit3=write_enabled
        u8 cur_addr = 0;
        i8 bits_remaining = 0;
        u32 shift_reg = 0;
    };

    [[nodiscard]] Snapshot capture() const noexcept;
    void restore(const Snapshot& s) noexcept;

private:
    enum class State : u8 {
        Idle,
        WaitStart,
        ReadCmd,
        ReadDataOut,
        WriteDataIn,
        WriteAllIn,
    };

    std::array<u16, kWordCount> mem_{};
    State state_ = State::Idle;
    bool prev_cs_ = false;
    bool prev_clk_ = false;
    bool do_bit_ = true;
    bool write_enabled_ = false;
    bool dirty_ = false;
    u32 shift_reg_ = 0;
    int bits_remaining_ = 0;
    u8 cur_addr_ = 0;
};

} // namespace xmvsf::hal
