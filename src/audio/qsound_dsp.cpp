#include "xmvsf/audio/qsound_dsp.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>

namespace xmvsf::audio {

namespace {

// 33-step equal-power stereo pan table (QSound pan values 0x110..0x130, 0x120 = center).
const std::array<u16, 33>& pan_gain_table() noexcept {
    static const auto tbl = []() {
        std::array<u16, 33> t{};
        for (std::size_t i = 0; i < 33u; ++i) {
            // Normalized 0..1 -> sqrt curve scaled to 0..256
            const double norm = static_cast<double>(i) / 32.0;
            t[i] = static_cast<u16>(std::lround(std::sqrt(norm) * 256.0));
        }
        return t;
    }();
    return tbl;
}

} // namespace

void QSoundDsp::reset() noexcept {
    for (auto& v : voices_) {
        v = Voice{};
    }
    data_latch_ = 0;
    echo_buf_.fill(0);
    echo_end_pos_ = 0;
    echo_feedback_ = 0;
    echo_pos_ = 0;
    echo_last_ = 0;
    resample_frac_ = 0.0;
    prev_l_ = prev_r_ = cur_l_ = cur_r_ = 0;
    stats_ = QSoundStats{};
}

void QSoundDsp::load_sample_rom(std::span<const u8> pcm_rom_swapped) {
    pcm_rom_.assign(pcm_rom_swapped.begin(), pcm_rom_swapped.end());
}

void QSoundDsp::write_port(u8 offset, u8 value) noexcept {
    switch (offset) {
        case 0:
            data_latch_ = static_cast<u16>((data_latch_ & 0x00FFu) | (static_cast<u16>(value) << 8));
            break;
        case 1:
            data_latch_ = static_cast<u16>((data_latch_ & 0xFF00u) | value);
            break;
        case 2:
            commit_register(value, data_latch_);
            break;
        default:
            break;
    }
}

void QSoundDsp::commit_register(u8 reg, u16 val) noexcept {
    stats_.register_writes++;

    if (reg < 0x80u) {
        const std::size_t ch = static_cast<std::size_t>(reg >> 3);
        const u8 param = reg & 7u;
        switch (param) {
            case 0: voices_[(ch + 1u) & 15u].bank = val; break; // CPS-2 QSound quirk: bank applies to NEXT channel!
            case 1:
                voices_[ch].addr = static_cast<i16>(val);
                if (val >= 0x8000u) stats_.high_addr_writes++;
                break;
            case 2: voices_[ch].rate = val; break;
            case 3: voices_[ch].phase = val; break;
            case 4: voices_[ch].loop_len = val; break;
            case 5:
                voices_[ch].end_addr = static_cast<i16>(val);
                if (static_cast<u16>(voices_[ch].addr) < 0x8000u && val >= 0x8000u) stats_.cross_8000_voices++;
                if (static_cast<u16>(voices_[ch].addr) >= 0x8000u && val < 0x8000u) stats_.cross_0000_voices++;
                break;
            case 6: voices_[ch].volume = static_cast<i16>(val); break;
            default: break;
        }
        return;
    }

    if (reg >= 0x80u && reg <= 0x8Fu) {
        voices_[static_cast<std::size_t>(reg - 0x80u)].pan = val;
        return;
    }

    if (reg >= 0xBAu && reg <= 0xC9u) {
        voices_[static_cast<std::size_t>(reg - 0xBAu)].echo = val;
        return;
    }

    if ((reg >= 0x90u && reg <= 0x92u) || (reg >= 0xCAu && reg <= 0xD8u)) {
        stats_.adpcm_writes++;
        return;
    }

    if (reg == 0x93u) {
        echo_feedback_ = static_cast<i16>(val);
    } else if (reg == 0xD9u) {
        echo_end_pos_ = val;
    }
}

i16 QSoundDsp::read_pcm_sample(u16 bank, u16 addr) const noexcept {
    if (pcm_rom_.empty()) return 0;
    const u32 rom_addr = ((static_cast<u32>(bank) & 0x7FFFu) << 16) | static_cast<u32>(addr);
    const std::size_t wrapped = static_cast<std::size_t>(rom_addr) % pcm_rom_.size();
    return static_cast<i16>(static_cast<u16>(pcm_rom_[wrapped]) << 8);
}

void QSoundDsp::step_native_sample(i16& out_l, i16& out_r) noexcept {
    const auto& pan_tbl = pan_gain_table();
    i32 mix_l = 0;
    i32 mix_r = 0;
    i32 echo_in = 0;
    u32 active = 0;

    for (auto& v : voices_) {
        if (v.volume != 0 && v.rate != 0) {
            ++active;
        }

        const i16 raw = read_pcm_sample(v.bank, static_cast<u16>(v.addr));
        const i16 sample = static_cast<i16>((static_cast<i32>(v.volume) * static_cast<i32>(raw)) >> 14);
        echo_in += (static_cast<i32>(sample) * static_cast<i32>(v.echo)) >> 14;

        // Exact MAME qsoundhle.cpp 16.12 signed phase advance & loop wrap:
        // AT&T DSP16A addresses [-32768..+32767] map 0x8000..0xFFFF to negative range so upper-half
        // bank samples (character voices & music instruments) advance without clamping at 0x7FFF!
        const i32 cur_phase = (static_cast<i32>(v.addr) * 4096) | static_cast<i32>(v.phase >> 4);
        i32 new_phase = static_cast<i32>(v.rate) + cur_phase;
        if ((new_phase >> 12) >= static_cast<i32>(v.end_addr)) {
            new_phase -= static_cast<i32>(v.loop_len) << 12;
        }
        new_phase = std::clamp<i32>(new_phase, -0x8000000, 0x7FFFFFF);
        v.addr = static_cast<i16>(new_phase >> 12);
        v.phase = static_cast<u16>((new_phase << 4) & 0xFFFF);

        // Stereo panning (0x110 = full left, 0x120 = center, 0x130 = full right)
        int p = static_cast<int>(v.pan) - 0x110;
        p = std::clamp(p, 0, 32);
        const i32 gain_r = pan_tbl[static_cast<std::size_t>(p)];
        const i32 gain_l = pan_tbl[static_cast<std::size_t>(32 - p)];

        mix_l += (static_cast<i32>(sample) * gain_l) >> 8;
        mix_r += (static_cast<i32>(sample) * gain_r) >> 8;
    }

    if (active > stats_.active_voices_peak) {
        stats_.active_voices_peak = active;
    }

    // Moving-average echo delay line
    const u32 echo_len = static_cast<u32>(std::clamp<int>(static_cast<int>(echo_end_pos_) - 0x554, 1, 1024));
    const i32 old_s = echo_buf_[echo_pos_ % echo_len];
    const i32 smoothed = (old_s + echo_last_) >> 1;
    echo_last_ = old_s;
    const i32 next_echo = std::clamp<i32>(echo_in + ((smoothed * static_cast<i32>(echo_feedback_)) >> 14), -32768, 32767);
    echo_buf_[echo_pos_ % echo_len] = static_cast<i16>(next_echo);
    echo_pos_ = (echo_pos_ + 1u) % echo_len;

    mix_l += smoothed >> 2;
    mix_r += smoothed >> 2;

    // Gentle headroom scaling for 16-voice sum -> crisp output without clipping
    out_l = static_cast<i16>(std::clamp<i32>(mix_l, -32767, 32767));
    out_r = static_cast<i16>(std::clamp<i32>(mix_r, -32767, 32767));

    const i16 abs_l = static_cast<i16>(out_l < 0 ? -out_l : out_l);
    const i16 abs_r = static_cast<i16>(out_r < 0 ? -out_r : out_r);
    if (abs_l > stats_.peak_abs_sample) stats_.peak_abs_sample = abs_l;
    if (abs_r > stats_.peak_abs_sample) stats_.peak_abs_sample = abs_r;
    stats_.dsp_samples_generated++;
}

void QSoundDsp::render_stereo_48k(std::size_t frame_count, std::vector<i16>& out_stereo_i16) {
    out_stereo_i16.reserve(out_stereo_i16.size() + frame_count * 2u);
    const double step = kQSoundNativeRateHz / static_cast<double>(kOutputSampleRateHz);

    for (std::size_t i = 0; i < frame_count; ++i) {
        resample_frac_ += step;
        while (resample_frac_ >= 1.0) {
            resample_frac_ -= 1.0;
            prev_l_ = cur_l_;
            prev_r_ = cur_r_;
            step_native_sample(cur_l_, cur_r_);
        }
        const double t = resample_frac_;
        const i16 sl = static_cast<i16>(static_cast<double>(prev_l_) + (static_cast<double>(cur_l_) - static_cast<double>(prev_l_)) * t);
        const i16 sr = static_cast<i16>(static_cast<double>(prev_r_) + (static_cast<double>(cur_r_) - static_cast<double>(prev_r_)) * t);
        out_stereo_i16.push_back(sl);
        out_stereo_i16.push_back(sr);
    }
}

bool QSoundDsp::write_wav_stereo_i16(
    const std::filesystem::path& out_path,
    std::span<const i16> interleaved_stereo,
    u32 sample_rate,
    std::string& error_out) {
    if (out_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(out_path.parent_path(), ec);
    }
    std::ofstream ofs(out_path, std::ios::binary);
    if (!ofs) {
        error_out = "cannot open WAV output: " + out_path.string();
        return false;
    }

    const u32 data_bytes = static_cast<u32>(interleaved_stereo.size() * sizeof(i16));
    const u32 riff_size = 36u + data_bytes;
    const u16 num_channels = 2u;
    const u16 bits_per_sample = 16u;
    const u32 byte_rate = sample_rate * num_channels * (bits_per_sample / 8u);
    const u16 block_align = static_cast<u16>(num_channels * (bits_per_sample / 8u));

    auto write_le16 = [&](u16 v) {
        const u8 b[2] = {static_cast<u8>(v & 0xFFu), static_cast<u8>((v >> 8) & 0xFFu)};
        ofs.write(reinterpret_cast<const char*>(b), 2);
    };
    auto write_le32 = [&](u32 v) {
        const u8 b[4] = {
            static_cast<u8>(v & 0xFFu), static_cast<u8>((v >> 8) & 0xFFu),
            static_cast<u8>((v >> 16) & 0xFFu), static_cast<u8>((v >> 24) & 0xFFu)
        };
        ofs.write(reinterpret_cast<const char*>(b), 4);
    };

    ofs.write("RIFF", 4);
    write_le32(riff_size);
    ofs.write("WAVE", 4);
    ofs.write("fmt ", 4);
    write_le32(16u);
    write_le16(1u); // PCM
    write_le16(num_channels);
    write_le32(sample_rate);
    write_le32(byte_rate);
    write_le16(block_align);
    write_le16(bits_per_sample);
    ofs.write("data", 4);
    write_le32(data_bytes);

    if (!interleaved_stereo.empty()) {
        ofs.write(reinterpret_cast<const char*>(interleaved_stereo.data()),
                  static_cast<std::streamsize>(data_bytes));
    }
    if (!ofs) {
        error_out = "failed writing WAV data: " + out_path.string();
        return false;
    }
    return true;
}

QSoundDsp::Snapshot QSoundDsp::capture() const noexcept {
    Snapshot s{};
    for (std::size_t i = 0; i < 16u; ++i) {
        s.voices[i] = {
            voices_[i].bank, voices_[i].addr, voices_[i].phase,
            voices_[i].rate, voices_[i].loop_len, voices_[i].end_addr,
            voices_[i].volume, voices_[i].echo, voices_[i].pan
        };
    }
    s.data_latch = data_latch_;
    s.echo_buf = echo_buf_;
    s.echo_end_pos = echo_end_pos_;
    s.echo_feedback = echo_feedback_;
    s.echo_pos = echo_pos_;
    s.echo_last = echo_last_;
    s.resample_frac = resample_frac_;
    s.prev_l = prev_l_;
    s.prev_r = prev_r_;
    s.cur_l = cur_l_;
    s.cur_r = cur_r_;
    return s;
}

void QSoundDsp::restore(const Snapshot& s) noexcept {
    for (std::size_t i = 0; i < 16u; ++i) {
        voices_[i].bank     = s.voices[i].bank;
        voices_[i].addr     = s.voices[i].addr;
        voices_[i].phase    = s.voices[i].phase;
        voices_[i].rate     = s.voices[i].rate;
        voices_[i].loop_len = s.voices[i].loop_len;
        voices_[i].end_addr = s.voices[i].end_addr;
        voices_[i].volume   = s.voices[i].volume;
        voices_[i].echo     = s.voices[i].echo;
        voices_[i].pan      = s.voices[i].pan;
    }
    data_latch_    = s.data_latch;
    echo_buf_      = s.echo_buf;
    echo_end_pos_  = s.echo_end_pos;
    echo_feedback_ = s.echo_feedback;
    echo_pos_      = s.echo_pos;
    echo_last_     = s.echo_last;
    resample_frac_ = s.resample_frac;
    prev_l_        = s.prev_l;
    prev_r_        = s.prev_r;
    cur_l_         = s.cur_l;
    cur_r_         = s.cur_r;
}

} // namespace xmvsf::audio
