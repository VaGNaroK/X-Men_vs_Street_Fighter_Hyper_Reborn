#include "xmvsf/hal/memory_bus.hpp"

#include "xmvsf/core/rom_manifest.hpp"

#include <algorithm>
#include <cstring>

namespace xmvsf::hal {

namespace {

[[nodiscard]] u32 compute_state_checksum(const SaveState& s) noexcept {
    // Hash all deterministic mutable fields (everything before checksum_crc32)
    const auto* raw = reinterpret_cast<const u8*>(&s);
    const std::size_t len = offsetof(SaveState, checksum_crc32);
    return core::compute_crc32(std::span<const u8>(raw, len));
}

} // namespace

MemoryBus::MemoryBus() {
    reset();
}

void MemoryBus::reset() noexcept {
    work_ram_.fill(0);
    vram_.fill(0);
    obj_ram_[0].fill(0);
    obj_ram_[1].fill(0);
    qsound_shared_ram_.fill(0);
    addon_ram_.fill(0);
    ext_fighter_ram_.fill(0);
    ppu_.reset();
    eeprom_.reset();
    input_.eeprom_do = eeprom_.read_do();
    obj_ram_bank_ = 0;
    qsound_volume_ = 0x0027u;
    eeprom_port_ = 0;
    if (qsound_stub_enabled_) {
        // Default Z80/QSound ready handshake bytes so boot does not stall without Z80 audio core
        qsound_shared_ram_[0x00Fu] = 0xFFu; // 0x61801F: command queue ready
        qsound_shared_ram_[0xFFFu] = 0x77u; // 0x619FFF: Z80 initialized
    }
}

void MemoryBus::load_program_rom(std::span<const u8> rom_data_be, std::span<const u8> rom_opcodes_be) {
    rom_data_.assign(rom_data_be.begin(), rom_data_be.end());
    if (!rom_opcodes_be.empty()) {
        rom_opcodes_.assign(rom_opcodes_be.begin(), rom_opcodes_be.end());
    } else {
        rom_opcodes_.clear();
    }
}

bool MemoryBus::patch_rom_data_u8(u32 addr, u8 expected_orig, u8 new_val) noexcept {
    const u32 a = addr & 0x00FFFFFFu;
    if (a >= rom_data_.size() || rom_data_[a] != expected_orig) {
        return false;
    }
    rom_data_[a] = new_val;
    return true;
}

u8 MemoryBus::fetch_opcode8(u32 addr) const noexcept {
    const u32 a = addr & 0x00FFFFFFu;
    if (a < kM68kRomMaxBytes) {
        const auto& src = rom_opcodes_.empty() ? rom_data_ : rom_opcodes_;
        return (a < src.size()) ? src[a] : 0xFFu;
    }
    return read8(a);
}

u16 MemoryBus::fetch_opcode16(u32 addr) const noexcept {
    const u32 a = addr & 0x00FFFFFFu;
    if (a < kM68kRomMaxBytes) {
        const auto& src = rom_opcodes_.empty() ? rom_data_ : rom_opcodes_;
        if (a + 1u < src.size()) {
            return read_be16(src.data() + a);
        }
        return 0xFFFFu;
    }
    return read16(a);
}

u32 MemoryBus::fetch_opcode32(u32 addr) const noexcept {
    const u32 hi = fetch_opcode16(addr);
    const u32 lo = fetch_opcode16(addr + 2u);
    return (hi << 16) | lo;
}

u8 MemoryBus::read8(u32 addr) const noexcept {
    const u32 a = addr & 0x00FFFFFFu;

    // 0x000000 - 0x3FFFFF: Program ROM (Data View)
    if (a < kM68kRomMaxBytes) {
        return (a < rom_data_.size()) ? rom_data_[a] : 0xFFu;
    }

    // 0xFF0000 - 0xFFFFFF: Main Work RAM (64 KB)
    if (a >= 0xFF0000u) {
        return work_ram_[a & 0xFFFFu];
    }

    // 0xFE0000 - 0xFE07FF: MvC2 3v3 Virtual Partner 2 Fighter RAM (2 KB)
    if (a >= 0xFE0000u && a < 0xFE0800u) {
        return ext_fighter_ram_[a - 0xFE0000u];
    }

    // 0x900000 - 0x92FFFF: VRAM / GFX RAM (192 KB)
    if (a >= 0x900000u && a < 0x930000u) {
        return vram_[a - 0x900000u];
    }

    // 0x708000 - 0x70FFFF: Active Object RAM bank (8 KB mirrored via 0x006000)
    if (a >= 0x708000u && a <= 0x70FFFFu) {
        return obj_ram_[obj_ram_bank_ & 1u][a & 0x1FFFu];
    }

    // 0x618000 - 0x619FFF: QSound shared RAM (mapped on odd bytes of 16-bit bus)
    if (a >= 0x618000u && a <= 0x619FFFu) {
        if ((a & 1u) != 0) {
            return qsound_shared_ram_[(a - 0x618000u) >> 1];
        }
        return 0xFFu;
    }

    // 0x660000 - 0x663FFF: Addon RAM
    if (a >= 0x660000u && a <= 0x663FFFu) {
        return addon_ram_[a - 0x660000u];
    }

    // Word-oriented MMIO registers fallback
    const u16 w = read16(a & ~1u);
    return (a & 1u) ? static_cast<u8>(w & 0xFFu) : static_cast<u8>((w >> 8) & 0xFFu);
}

u16 MemoryBus::read16(u32 addr) const noexcept {
    const u32 a = addr & 0x00FFFFFFu;

    // 0x000000 - 0x3FFFFF: Program ROM (Data View)
    if (a < kM68kRomMaxBytes) {
        return (a + 1u < rom_data_.size()) ? read_be16(rom_data_.data() + a) : 0xFFFFu;
    }

    // 0xFF0000 - 0xFFFFFF: Main Work RAM (64 KB)
    if (a >= 0xFF0000u) {
        return read_be16(work_ram_.data() + (a & 0xFFFEu));
    }

    // 0xFE0000 - 0xFE07FF: MvC2 3v3 Virtual Partner 2 Fighter RAM (2 KB)
    if (a >= 0xFE0000u && a < 0xFE0800u) {
        return read_be16(ext_fighter_ram_.data() + ((a - 0xFE0000u) & ~1u));
    }

    // 0x900000 - 0x92FFFF: VRAM / GFX RAM (192 KB)
    if (a >= 0x900000u && a < 0x930000u) {
        return read_be16(vram_.data() + ((a - 0x900000u) & ~1u));
    }

    // 0x708000 - 0x70FFFF: Active Object RAM bank (8 KB mirrored)
    if (a >= 0x708000u && a <= 0x70FFFFu) {
        return read_be16(obj_ram_[obj_ram_bank_ & 1u].data() + (a & 0x1FFEu));
    }

    // 0x400000 - 0x40000B: CPS-2 Object Output registers
    if (a >= 0x400000u && a <= 0x40000Bu) {
        return ppu_.read_obj_out16(a - 0x400000u);
    }

    // 0x618000 - 0x619FFF: QSound shared RAM (lower byte active)
    if (a >= 0x618000u && a <= 0x619FFFu) {
        return static_cast<u16>(0xFF00u | qsound_shared_ram_[(a - 0x618000u) >> 1]);
    }

    // 0x660000 - 0x663FFF: Addon RAM
    if (a >= 0x660000u && a <= 0x663FFFu) {
        return read_be16(addon_ram_.data() + ((a - 0x660000u) & ~1u));
    }

    // CPS-A registers (0x800100..0x80013F and 0x804100..0x80413F)
    if ((a >= 0x800100u && a <= 0x80013Fu) || (a >= 0x804100u && a <= 0x80413Fu)) {
        return ppu_.read_cps_a16(a & 0x3Fu);
    }

    // CPS-B registers (0x800140..0x80017F and 0x804140..0x80417F)
    if ((a >= 0x800140u && a <= 0x80017Fu) || (a >= 0x804140u && a <= 0x80417Fu)) {
        return ppu_.read_cps_b16((a - 0x40u) & 0x3Fu);
    }

    // 0x804000 - 0x80403F: CPS-2 I/O Ports
    if (a == 0x804000u) return input_.read_in0();
    if (a == 0x804010u) return input_.read_in1();
    if (a == 0x804020u) return input_.read_in2();
    if (a == 0x804030u) {
        // Bit 14 = 1 (no addon RAM), Bit 15 = 1 (no comm network adapter)
        return static_cast<u16>(0xC000u | (qsound_volume_ & 0x003Fu));
    }

    return 0xFFFFu;
}

u32 MemoryBus::read32(u32 addr) const noexcept {
    const u32 hi = read16(addr);
    const u32 lo = read16(addr + 2u);
    return (hi << 16) | lo;
}

void MemoryBus::write8(u32 addr, u8 value) noexcept {
    const u32 a = addr & 0x00FFFFFFu;

    if (a >= 0xFF0000u) {
        work_ram_[a & 0xFFFFu] = value;
        return;
    }

    if (a >= 0xFE0000u && a < 0xFE0800u) {
        ext_fighter_ram_[a - 0xFE0000u] = value;
        return;
    }

    if (a >= 0x900000u && a < 0x930000u) {
        vram_[a - 0x900000u] = value;
        return;
    }

    if (a >= 0x700000u && a <= 0x701FFFu) {
        obj_ram_[0][a & 0x1FFFu] = value;
        return;
    }

    if (a >= 0x708000u && a <= 0x70FFFFu) {
        obj_ram_[obj_ram_bank_ & 1u][a & 0x1FFFu] = value;
        return;
    }

    if (a >= 0x618000u && a <= 0x619FFFu) {
        if ((a & 1u) != 0) {
            const u32 idx = (a - 0x618000u) >> 1;
            qsound_shared_ram_[idx] = value;
            if (idx == 0xFFDu && value == 0x00u) {
                // M68k wrote 0x00 to 0x619FFB (Z80 RAM-test / warm-reset handshake at 0x085994):
                // always ack 0x77 at 0x619FFF so M68k never deadlocks at 0x0859A2 if Z80 is already past boot!
                qsound_shared_ram_[0xFFFu] = 0x77u;
            } else if (qsound_stub_enabled_ && idx == 0x00Fu && qsound_shared_ram_[0xFFDu] == 0x88u && value != 0xFFu) {
                // Z80 stub mode (0x619FFB == 0x88): acknowledge QSound command immediately
                qsound_shared_ram_[0x00Fu] = 0xFFu;
            }
        }
        return;
    }

    if (a >= 0x660000u && a <= 0x663FFFu) {
        addon_ram_[a - 0x660000u] = value;
        return;
    }

    // 8-bit write to 16-bit register (preserve other byte or replicate M68k bus lane)
    const u32 aligned = a & ~1u;
    u16 cur = read16(aligned);
    if (a & 1u) {
        cur = static_cast<u16>((cur & 0xFF00u) | value);
    } else {
        cur = static_cast<u16>((cur & 0x00FFu) | (static_cast<u16>(value) << 8));
    }
    write16(aligned, cur);
}

void MemoryBus::write16(u32 addr, u16 value) noexcept {
    const u32 a = addr & 0x00FFFFFFu;

    if (a >= 0xFF0000u) {
        write_be16(work_ram_.data() + (a & 0xFFFEu), value);
        return;
    }

    if (a >= 0xFE0000u && a < 0xFE0800u) {
        write_be16(ext_fighter_ram_.data() + ((a - 0xFE0000u) & ~1u), value);
        return;
    }

    if (a >= 0x900000u && a < 0x930000u) {
        write_be16(vram_.data() + ((a - 0x900000u) & ~1u), value);
        return;
    }

    if (a >= 0x700000u && a <= 0x701FFFu) {
        write_be16(obj_ram_[0].data() + (a & 0x1FFEu), value);
        return;
    }

    if (a >= 0x708000u && a <= 0x70FFFFu) {
        write_be16(obj_ram_[obj_ram_bank_ & 1u].data() + (a & 0x1FFEu), value);
        return;
    }

    if (a >= 0x400000u && a <= 0x40000Bu) {
        ppu_.write_obj_out16(a - 0x400000u, value);
        return;
    }

    if (a >= 0x618000u && a <= 0x619FFFu) {
        const u32 idx = (a - 0x618000u) >> 1;
        qsound_shared_ram_[idx] = static_cast<u8>(value & 0xFFu);
        if (idx == 0xFFDu && (value & 0xFFu) == 0x00u) {
            qsound_shared_ram_[0xFFFu] = 0x77u;
        } else if (qsound_stub_enabled_ && idx == 0x00Fu && qsound_shared_ram_[0xFFDu] == 0x88u && (value & 0xFFu) != 0xFFu) {
            qsound_shared_ram_[0x00Fu] = 0xFFu;
        }
        return;
    }

    if (a >= 0x660000u && a <= 0x663FFFu) {
        write_be16(addon_ram_.data() + ((a - 0x660000u) & ~1u), value);
        return;
    }

    // CPS-A registers (0x800100..0x80013F and 0x804100..0x80413F)
    if ((a >= 0x800100u && a <= 0x80013Fu) || (a >= 0x804100u && a <= 0x80413Fu)) {
        ppu_.write_cps_a16(a & 0x3Fu, value);
        return;
    }

    // CPS-B registers (0x800140..0x80017F and 0x804140..0x80417F)
    if ((a >= 0x800140u && a <= 0x80017Fu) || (a >= 0x804140u && a <= 0x80417Fu)) {
        ppu_.write_cps_b16((a - 0x40u) & 0x3Fu, value);
        return;
    }

    // 0x804040: EEPROM serial port (93C46: bit 14=CS, bit 13=CLK, bit 12=DI)
    if (a == 0x804040u) {
        eeprom_port_ = value;
        eeprom_.write_lines((value & 0x4000u) != 0, (value & 0x2000u) != 0, (value & 0x1000u) != 0);
        input_.eeprom_do = eeprom_.read_do();
        return;
    }

    // 0x8040E0: Object RAM bank swap (bit 0)
    if (a == 0x8040E0u) {
        obj_ram_bank_ = static_cast<u8>(value & 1u);
        return;
    }
}

void MemoryBus::write32(u32 addr, u32 value) noexcept {
    write16(addr, static_cast<u16>((value >> 16) & 0xFFFFu));
    write16(addr + 2u, static_cast<u16>(value & 0xFFFFu));
}

SaveState MemoryBus::capture_state(u64 frame_number) const noexcept {
    SaveState s{};
    s.frame_number = frame_number;
    s.work_ram = work_ram_;
    s.vram = vram_;
    s.obj_ram = obj_ram_;
    s.qsound_shared_ram = qsound_shared_ram_;
    s.addon_ram = addon_ram_;
    s.ext_fighter_ram = ext_fighter_ram_;
    s.cps_a = ppu_.cps_a_raw();
    s.cps_b = ppu_.cps_b_raw();
    s.obj_out = ppu_.obj_out_raw();
    s.obj_ram_bank = obj_ram_bank_;
    s.qsound_volume = qsound_volume_;
    s.eeprom_port = eeprom_port_;
    s.checksum_crc32 = compute_state_checksum(s);
    return s;
}

bool MemoryBus::restore_state(const SaveState& state) noexcept {
    if (state.magic != 0x58565346u || state.version != 1u) {
        return false;
    }
    if (compute_state_checksum(state) != state.checksum_crc32) {
        return false;
    }

    work_ram_ = state.work_ram;
    vram_ = state.vram;
    obj_ram_ = state.obj_ram;
    qsound_shared_ram_ = state.qsound_shared_ram;
    addon_ram_ = state.addon_ram;
    ext_fighter_ram_ = state.ext_fighter_ram;
    ppu_.cps_a_mut() = state.cps_a;
    ppu_.cps_b_mut() = state.cps_b;
    ppu_.obj_out_mut() = state.obj_out;
    obj_ram_bank_ = state.obj_ram_bank & 1u;
    qsound_volume_ = state.qsound_volume;
    eeprom_port_ = state.eeprom_port;
    return true;
}

} // namespace xmvsf::hal
