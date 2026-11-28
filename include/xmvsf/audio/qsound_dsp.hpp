#pragma once

#include "xmvsf/core/types.hpp"

#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace xmvsf::audio {

/// Capcom QSound DL-1425 native DSP sample rate (60 MHz / 2 / 1248).
inline constexpr double kQSoundNativeRateHz = 60000000.0 / 2.0 / 1248.0; // ~24038.46 Hz
inline constexpr int kOutputSampleRateHz = 48000;

struct QSoundStats {
    u64 register_writes = 0;
    u64 high_addr_writes = 0;
    u64 cross_8000_voices = 0;
    u64 cross_0000_voices = 0;
    u64 adpcm_writes = 0;
    u64 dsp_samples_generated = 0;
    u32 active_voices_peak = 0;
    i16 peak_abs_sample = 0;
};

/// High-Level Capcom QSound 16-Channel Stereo PCM + Echo DSP.
///
/// Exact register layout matching MAME's BSD-3-Clause `qsoundhle.cpp`
/// (including the `(i + 1) % 16` bank quirk and 4.12 fixed-point phase stepping).
class QSoundDsp {
public:
    void reset() noexcept;
    void load_sample_rom(std::span<const u8> pcm_rom_swapped);

    /// Z80 port writes at 0xD000 (offset 0 = data_hi), 0xD001 (offset 1 = data_lo),
    /// and 0xD002 (offset 2 = command/address commit).
    void write_port(u8 offset, u8 value) noexcept;

    /// Z80 status read at 0xD007 (0x80 = DSP ready).
    [[nodiscard]] u8 read_status() const noexcept { return 0x80u; }

    /// Generates `frame_count` interleaved stereo i16 samples at `kOutputSampleRateHz` (48 kHz),
    /// appending `frame_count * 2` values to `out_stereo_i16`.
    void render_stereo_48k(std::size_t frame_count, std::vector<i16>& out_stereo_i16);

    [[nodiscard]] const QSoundStats& stats() const noexcept { return stats_; }

    struct VoiceSnapshot {
        u16 bank = 0x8000u;
        i16 addr = 0;
        u16 phase = 0;
        u16 rate = 0;
        u16 loop_len = 0;
        i16 end_addr = 0;
        i16 volume = 0;
        u16 echo = 0;
        u16 pan = 0x0120u;
    };

    struct Snapshot {
        std::array<VoiceSnapshot, 16> voices{};
        u16 data_latch = 0;
        std::array<i16, 1024> echo_buf{};
        u16 echo_end_pos = 0;
        i16 echo_feedback = 0;
        u32 echo_pos = 0;
        i32 echo_last = 0;
        double resample_frac = 0.0;
        i16 prev_l = 0, prev_r = 0;
        i16 cur_l = 0, cur_r = 0;
    };

    [[nodiscard]] Snapshot capture() const noexcept;
    void restore(const Snapshot& s) noexcept;

    /// Writes interleaved stereo i16 PCM samples to a standard RIFF WAVE (.wav) file.
    static bool write_wav_stereo_i16(
        const std::filesystem::path& out_path,
        std::span<const i16> interleaved_stereo,
        u32 sample_rate,
        std::string& error_out);

private:
    struct Voice {
        u16 bank = 0x8000u;
        i16 addr = 0;
        u16 phase = 0;
        u16 rate = 0;
        u16 loop_len = 0;
        i16 end_addr = 0;
        i16 volume = 0;
        u16 echo = 0;
        u16 pan = 0x0120u; // Center (range 0x110..0x130)
    };

    void commit_register(u8 reg, u16 val) noexcept;
    [[nodiscard]] i16 read_pcm_sample(u16 bank, u16 addr) const noexcept;
    void step_native_sample(i16& out_l, i16& out_r) noexcept;

    std::vector<u8> pcm_rom_;
    std::array<Voice, 16> voices_{};
    u16 data_latch_ = 0;

    // Moving-average echo delay line
    std::array<i16, 1024> echo_buf_{};
    u16 echo_end_pos_ = 0;
    i16 echo_feedback_ = 0;
    u32 echo_pos_ = 0;
    i32 echo_last_ = 0;

    // Linear resampler state (24038.46 Hz -> 48000 Hz)
    double resample_frac_ = 0.0;
    i16 prev_l_ = 0, prev_r_ = 0;
    i16 cur_l_ = 0, cur_r_ = 0;

    QSoundStats stats_{};
};

} // namespace xmvsf::audio
