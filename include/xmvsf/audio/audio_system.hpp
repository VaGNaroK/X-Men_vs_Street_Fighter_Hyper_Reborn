#pragma once

#include "xmvsf/audio/qsound_dsp.hpp"
#include "xmvsf/audio/z80_cpu.hpp"
#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/memory_bus.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace xmvsf::audio {

/// Complete Capcom CPS-2 Audio Subsystem (Zilog Z80 @ 8 MHz + Capcom QSound 16-ch Stereo DSP + SDL2 Output).
///
/// Directly binds to `hal::MemoryBus::qsound_shared_ram_mut()` (Z80 0xC000..0xCFFF == M68k 0x618000..0x619FFF),
/// replacing the boot handshake stub with the real Capcom Z80 sound driver from `z80_prog.bin`!
class AudioSystem {
public:
    AudioSystem() = default;
    ~AudioSystem();

    AudioSystem(const AudioSystem&) = delete;
    AudioSystem& operator=(const AudioSystem&) = delete;

    /// Loads Z80 banked ROM (`z80_prog.bin`) and QSound PCM ROM (`qsound_pcm.bin`) and binds to `bus`.
    void init(
        hal::MemoryBus& bus,
        std::span<const u8> z80_rom,
        std::span<const u8> qsound_pcm);

    /// Resets Z80 CPU, bank register, private RAM, and QSound DSP.
    void reset();

    /// Opens SDL2 stereo 48 kHz audio playback device (optional; omit for headless WAV rendering).
    [[nodiscard]] bool init_sdl_audio(std::string& error_out);
    void shutdown_sdl_audio() noexcept;
    void set_sdl_paused(bool paused) noexcept;
    void set_muted(bool muted) noexcept { muted_ = muted; }
    [[nodiscard]] bool is_muted() const noexcept { return muted_; }

    /// Triggers a crisp SF3: 3rd Strike metallic Parry chime mixed into live SDL output
    /// (purely host-side presentation SFX — never alters deterministic Z80/QSound state).
    void trigger_parry_sfx(u8 chain_count = 1u) noexcept;

    /// Advances Z80 (~134,144 T-states + 4 periodic 250 Hz IRQs) and synthesizes 1 CPS-2 frame (~805 stereo samples).
    /// Set `emit_sdl_audio = false` during silent GGPO rollback resimulation frames!
    void step_frame(std::vector<i16>* capture_out = nullptr, bool emit_sdl_audio = true);

    struct Snapshot {
        u8 a = 0, f = 0, b = 0, c = 0, d = 0, e = 0, h = 0, l = 0;
        u8 a2 = 0, f2 = 0, b2 = 0, c2 = 0, d2 = 0, e2 = 0, h2 = 0, l2 = 0;
        u16 ix = 0, iy = 0, sp = 0xFFFFu, pc = 0;
        u8 i_reg = 0, r_reg = 0, im = 0, flags = 0; // bit0=iff1, bit1=iff2, bit2=halted, bit3=ei_delay
        u64 z80_cycles = 0;
        u8 rom_bank = 0;
        double sample_accum = 0.0;
        std::array<u8, 0x1000u> z80_ram{};
        QSoundDsp::Snapshot dsp{};
    };

    [[nodiscard]] Snapshot capture() const noexcept;
    void restore(const Snapshot& s) noexcept;

    [[nodiscard]] bool is_initialized() const noexcept { return !z80_rom_.empty(); }
    [[nodiscard]] const Z80Cpu& z80() const noexcept { return z80_; }
    [[nodiscard]] const QSoundDsp& dsp() const noexcept { return dsp_; }
    [[nodiscard]] u64 z80_irqs_taken() const noexcept { return z80_irqs_; }
    [[nodiscard]] u8 current_bank() const noexcept { return rom_bank_; }

private:
    u8 z80_mem_read(u16 addr) const noexcept;
    void z80_mem_write(u16 addr, u8 val) noexcept;

    hal::MemoryBus* bus_ = nullptr;
    std::vector<u8> z80_rom_;
    std::array<u8, 0x1000u> z80_ram_{}; // 0xF000..0xFFFF Z80 private Work RAM (4 KB)
    u8 rom_bank_ = 0;

    Z80Cpu z80_{};
    QSoundDsp dsp_{};
    u64 z80_irqs_ = 0;
    bool irq_pending_ = false;

    u32 sdl_audio_dev_ = 0;
    bool muted_ = false;
    std::vector<i16> frame_buf_;
    std::vector<i16> drc_buf_;
    double sample_accum_ = 0.0;

    // Host-side SF3 Parry chime synthesizer state (purely cosmetic, outside rollback snapshot)
    u32 parry_sfx_pos_ = 0;
    u32 parry_sfx_len_ = 0;
    double parry_sfx_pitch_ = 1.0;
};

} // namespace xmvsf::audio
