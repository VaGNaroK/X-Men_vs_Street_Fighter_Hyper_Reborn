#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/eeprom.hpp"
#include "xmvsf/hal/input.hpp"
#include "xmvsf/hal/ppu_regs.hpp"

#include <array>
#include <span>
#include <vector>

namespace xmvsf::hal {

/// Hardware memory sizes matching Capcom CPS-2 (`cps2_base_map` + Work RAM).
inline constexpr std::size_t kM68kRomMaxBytes    = 0x400000u; // 4 MB address window (xmvsf uses 3.5 MB)
inline constexpr std::size_t kWorkRamBytes       = 0x010000u; // 64 KB (0xFF0000..0xFFFFFF)
inline constexpr std::size_t kVramBytes          = 0x030000u; // 192 KB (0x900000..0x92FFFF)
inline constexpr std::size_t kObjRamBankBytes    = 0x002000u; // 8 KB per bank (2 banks)
inline constexpr std::size_t kQSoundSharedBytes  = 0x001000u; // 4 KB mapped at odd bytes of 0x618000..0x619FFF
inline constexpr std::size_t kAddonRamBytes      = 0x004000u; // 16 KB (0x660000..0x663FFF)
inline constexpr std::size_t kExtFighterRamBytes = 0x000800u; // 2 KB (0xFE0000..0xFE07FF): MvC2 3v3 virtual Partner 2 slots

/// Complete deterministic snapshot of CPS-2 mutable state for GGPO rollback netcode (~295 KB).
struct SaveState {
    u32 magic = 0x58565346u; // 'XVSF'
    u32 version = 1u;
    u64 frame_number = 0;

    std::array<u8, kWorkRamBytes> work_ram{};
    std::array<u8, kVramBytes> vram{};
    std::array<std::array<u8, kObjRamBankBytes>, 2> obj_ram{};
    std::array<u8, kQSoundSharedBytes> qsound_shared_ram{};
    std::array<u8, kAddonRamBytes> addon_ram{};
    std::array<u8, kExtFighterRamBytes> ext_fighter_ram{};

    std::array<u16, PpuRegisters::kCpsARegCount> cps_a{};
    std::array<u16, PpuRegisters::kCpsBRegCount> cps_b{};
    std::array<u16, PpuRegisters::kObjOutRegCount> obj_out{};

    u8 obj_ram_bank = 0;
    u16 qsound_volume = 0x0027u;
    u16 eeprom_port = 0;
    u32 checksum_crc32 = 0;
};

/// Big-Endian Motorola 68000 Memory Bus for Capcom CPS-2.
///
/// Implements Dual-View Program ROM:
/// - `fetch_opcode16/32` reads from `rom_opcodes` (decrypted Feistel opcodes)
/// - `read8/16/32` on 0x000000..0x3FFFFF reads from `rom_data` (unencrypted raw ROM data)
class MemoryBus {
public:
    MemoryBus();

    void reset() noexcept;

    /// Loads Big-Endian M68k program ROM views (data view + optional decrypted opcode view).
    void load_program_rom(std::span<const u8> rom_data_be, std::span<const u8> rom_opcodes_be = {});

    /// Applies a guarded in-memory byte patch to the loaded ROM data copy (never modifies files on disk).
    /// Returns true if `addr` was in bounds and matched `expected_orig`.
    bool patch_rom_data_u8(u32 addr, u8 expected_orig, u8 new_val) noexcept;

    // Instruction / PC-relative Program Space fetch path (decrypted CPS-2 opcode view, M68k FC=Program)
    [[nodiscard]] u8  fetch_opcode8(u32 addr) const noexcept;
    [[nodiscard]] u16 fetch_opcode16(u32 addr) const noexcept;
    [[nodiscard]] u32 fetch_opcode32(u32 addr) const noexcept;

    // Data access path (Big-Endian M68k semantics, masked to 24-bit address bus)
    [[nodiscard]] u8  read8(u32 addr) const noexcept;
    [[nodiscard]] u16 read16(u32 addr) const noexcept;
    [[nodiscard]] u32 read32(u32 addr) const noexcept;

    void write8(u32 addr, u8 value) noexcept;
    void write16(u32 addr, u16 value) noexcept;
    void write32(u32 addr, u32 value) noexcept;

    // Rollback netcode (GGPO) deterministic state management
    [[nodiscard]] SaveState capture_state(u64 frame_number) const noexcept;
    [[nodiscard]] bool restore_state(const SaveState& state) noexcept;

    // Subsystem accessors
    [[nodiscard]] InputState& input() noexcept { return input_; }
    [[nodiscard]] const InputState& input() const noexcept { return input_; }

    [[nodiscard]] PpuRegisters& ppu() noexcept { return ppu_; }
    [[nodiscard]] const PpuRegisters& ppu() const noexcept { return ppu_; }

    [[nodiscard]] std::span<const u8> vram() const noexcept { return vram_; }
    [[nodiscard]] std::span<u8> vram_mut() noexcept { return vram_; }

    [[nodiscard]] std::span<const u8> work_ram() const noexcept { return work_ram_; }
    [[nodiscard]] std::span<const u8> active_obj_ram() const noexcept { return obj_ram_[obj_ram_bank_ & 1u]; }
    [[nodiscard]] std::span<const u8> obj_ram_bank(u8 bank) const noexcept { return obj_ram_[bank & 1u]; }
    [[nodiscard]] std::span<const u8> qsound_shared_ram() const noexcept { return qsound_shared_ram_; }
    [[nodiscard]] std::span<u8> qsound_shared_ram_mut() noexcept { return qsound_shared_ram_; }

    [[nodiscard]] u8 active_obj_bank_index() const noexcept { return obj_ram_bank_ & 1u; }
    [[nodiscard]] bool has_decrypted_opcodes() const noexcept { return !rom_opcodes_.empty(); }

    void set_qsound_stub_enabled(bool enabled) noexcept { qsound_stub_enabled_ = enabled; }
    [[nodiscard]] Eeprom93C46& eeprom() noexcept { return eeprom_; }
    [[nodiscard]] const Eeprom93C46& eeprom() const noexcept { return eeprom_; }

private:
    std::vector<u8> rom_data_;
    std::vector<u8> rom_opcodes_;

    std::array<u8, kWorkRamBytes> work_ram_{};
    std::array<u8, kVramBytes> vram_{};
    std::array<std::array<u8, kObjRamBankBytes>, 2> obj_ram_{};
    std::array<u8, kQSoundSharedBytes> qsound_shared_ram_{};
    std::array<u8, kAddonRamBytes> addon_ram_{};
    std::array<u8, kExtFighterRamBytes> ext_fighter_ram_{};

    PpuRegisters ppu_{};
    InputState input_{};
    Eeprom93C46 eeprom_{};

    u8 obj_ram_bank_ = 0;
    u16 qsound_volume_ = 0x0027u; // Default audible level; bits 14-15 set = no addon RAM / no comm board
    u16 eeprom_port_ = 0;
    bool qsound_stub_enabled_ = true;
};

} // namespace xmvsf::hal
