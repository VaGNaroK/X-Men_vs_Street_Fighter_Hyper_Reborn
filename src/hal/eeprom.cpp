#include "xmvsf/hal/eeprom.hpp"

#include <fstream>

namespace xmvsf::hal {

void Eeprom93C46::reset() noexcept {
    mem_.fill(0xFFFFu);
    state_ = State::Idle;
    prev_cs_ = false;
    prev_clk_ = false;
    do_bit_ = true;
    write_enabled_ = false;
    dirty_ = false;
    shift_reg_ = 0;
    bits_remaining_ = 0;
    cur_addr_ = 0;
}

bool Eeprom93C46::load_from_file(const std::filesystem::path& path, std::string& error_out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        error_out = "cannot open EEPROM file: " + path.string();
        return false;
    }

    std::array<u8, kByteSize> raw{};
    ifs.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
    if (ifs.gcount() != static_cast<std::streamsize>(kByteSize)) {
        error_out = "invalid EEPROM file size (expected 128 bytes): " + path.string();
        return false;
    }

    for (std::size_t i = 0; i < kWordCount; ++i) {
        mem_[i] = read_be16(raw.data() + i * 2u);
    }
    dirty_ = false;
    return true;
}

bool Eeprom93C46::save_to_file(const std::filesystem::path& path, std::string& error_out) {
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    std::array<u8, kByteSize> raw{};
    for (std::size_t i = 0; i < kWordCount; ++i) {
        write_be16(raw.data() + i * 2u, mem_[i]);
    }

    // Atomic write via temporary file + rename to avoid corrupting NVRAM on abrupt exit
    auto tmp_path = path;
    tmp_path += ".tmp";
    {
        std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            error_out = "cannot create temporary EEPROM file: " + tmp_path.string();
            return false;
        }
        ofs.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
        if (!ofs) {
            error_out = "failed writing EEPROM bytes: " + tmp_path.string();
            return false;
        }
    }

    std::error_code ec;
    std::filesystem::rename(tmp_path, path, ec);
    if (ec) {
        std::filesystem::remove(tmp_path, ec);
        error_out = "failed renaming EEPROM file into place: " + path.string();
        return false;
    }

    dirty_ = false;
    return true;
}

void Eeprom93C46::write_lines(bool cs, bool clk, bool di) noexcept {
    if (!cs) {
        state_ = State::Idle;
        do_bit_ = true; // Ready/High-Z pulled up
        prev_cs_ = false;
        prev_clk_ = clk;
        return;
    }

    if (!prev_cs_ && cs) {
        state_ = State::WaitStart;
        shift_reg_ = 0;
        bits_remaining_ = 0;
        do_bit_ = true;
    }

    const bool rising_edge = (!prev_clk_ && clk);
    if (rising_edge) {
        switch (state_) {
            case State::Idle:
                break;

            case State::WaitStart:
                if (di) {
                    // Start bit received -> next 8 bits = 2-bit opcode + 6-bit address
                    state_ = State::ReadCmd;
                    shift_reg_ = 0;
                    bits_remaining_ = 8;
                }
                break;

            case State::ReadCmd:
                shift_reg_ = (shift_reg_ << 1) | (di ? 1u : 0u);
                if (--bits_remaining_ == 0) {
                    const u8 op = static_cast<u8>((shift_reg_ >> 6) & 3u);
                    const u8 addr = static_cast<u8>(shift_reg_ & 0x3Fu);
                    cur_addr_ = addr;

                    if (op == 0b10u) {
                        // READ: dummy 0 bit followed by 16 data bits MSB-first
                        shift_reg_ = mem_[cur_addr_];
                        bits_remaining_ = 16;
                        do_bit_ = false; // Dummy zero before bit 15
                        state_ = State::ReadDataOut;
                    } else if (op == 0b01u) {
                        // WRITE: clock in 16 data bits
                        shift_reg_ = 0;
                        bits_remaining_ = 16;
                        state_ = State::WriteDataIn;
                    } else if (op == 0b11u) {
                        // ERASE
                        if (write_enabled_ && mem_[cur_addr_] != 0xFFFFu) {
                            mem_[cur_addr_] = 0xFFFFu;
                            dirty_ = true;
                        }
                        do_bit_ = true;
                        state_ = State::Idle;
                    } else {
                        // Extended ops (op == 0b00): EWEN (11xxxx), EWDS (00xxxx), ERAL (10xxxx), WRAL (01xxxx)
                        const u8 sub = static_cast<u8>((addr >> 4) & 3u);
                        if (sub == 0b11u) {
                            write_enabled_ = true;
                            do_bit_ = true;
                            state_ = State::Idle;
                        } else if (sub == 0b00u) {
                            write_enabled_ = false;
                            do_bit_ = true;
                            state_ = State::Idle;
                        } else if (sub == 0b10u) {
                            if (write_enabled_) {
                                mem_.fill(0xFFFFu);
                                dirty_ = true;
                            }
                            do_bit_ = true;
                            state_ = State::Idle;
                        } else {
                            // WRAL: clock in 16 data bits and write to all 64 words
                            shift_reg_ = 0;
                            bits_remaining_ = 16;
                            state_ = State::WriteAllIn;
                        }
                    }
                }
                break;

            case State::ReadDataOut:
                if (bits_remaining_ > 0) {
                    --bits_remaining_;
                    do_bit_ = ((shift_reg_ >> bits_remaining_) & 1u) != 0;
                } else {
                    do_bit_ = true;
                    state_ = State::Idle;
                }
                break;

            case State::WriteDataIn:
                shift_reg_ = (shift_reg_ << 1) | (di ? 1u : 0u);
                if (--bits_remaining_ == 0) {
                    if (write_enabled_) {
                        const u16 val = static_cast<u16>(shift_reg_ & 0xFFFFu);
                        if (mem_[cur_addr_] != val) {
                            mem_[cur_addr_] = val;
                            dirty_ = true;
                        }
                    }
                    do_bit_ = true;
                    state_ = State::Idle;
                }
                break;

            case State::WriteAllIn:
                shift_reg_ = (shift_reg_ << 1) | (di ? 1u : 0u);
                if (--bits_remaining_ == 0) {
                    if (write_enabled_) {
                        const u16 val = static_cast<u16>(shift_reg_ & 0xFFFFu);
                        mem_.fill(val);
                        dirty_ = true;
                    }
                    do_bit_ = true;
                    state_ = State::Idle;
                }
                break;
        }
    }

    prev_cs_ = cs;
    prev_clk_ = clk;
}

Eeprom93C46::Snapshot Eeprom93C46::capture() const noexcept {
    Snapshot s{};
    s.mem = mem_;
    s.state = static_cast<u8>(state_);
    s.flags = static_cast<u8>(
        (prev_cs_ ? 1u : 0u) |
        (prev_clk_ ? 2u : 0u) |
        (do_bit_ ? 4u : 0u) |
        (write_enabled_ ? 8u : 0u));
    s.cur_addr = cur_addr_;
    s.bits_remaining = static_cast<i8>(bits_remaining_);
    s.shift_reg = shift_reg_;
    return s;
}

void Eeprom93C46::restore(const Snapshot& s) noexcept {
    mem_ = s.mem;
    state_ = static_cast<State>(s.state);
    prev_cs_ = (s.flags & 1u) != 0;
    prev_clk_ = (s.flags & 2u) != 0;
    do_bit_ = (s.flags & 4u) != 0;
    write_enabled_ = (s.flags & 8u) != 0;
    cur_addr_ = s.cur_addr;
    bits_remaining_ = s.bits_remaining;
    shift_reg_ = s.shift_reg;
}

} // namespace xmvsf::hal
