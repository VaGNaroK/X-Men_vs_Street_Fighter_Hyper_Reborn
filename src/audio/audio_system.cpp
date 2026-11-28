#include "xmvsf/audio/audio_system.hpp"

#include "xmvsf/hal/ppu_regs.hpp"

#include <SDL2/SDL.h>

#include <algorithm>
#include <cmath>

namespace xmvsf::audio {

namespace {
// CPS-2 Z80 clock = 8.0 MHz -> ~134,144 T-states per 59.637405 Hz video frame.
// Periodic IRQ fires at ~252 Hz (~4 ticks per 59.64 Hz frame, every ~31,744 T-states).
constexpr u32 kZ80SlicesPerFrame = 4u;
constexpr u32 kZ80CyclesPerSlice = 33536u;
} // namespace

AudioSystem::~AudioSystem() {
    shutdown_sdl_audio();
}

void AudioSystem::init(
    hal::MemoryBus& bus,
    std::span<const u8> z80_rom,
    std::span<const u8> qsound_pcm) {
    bus_ = &bus;
    // Hand over real QSound Shared RAM ownership to the live Z80 sound driver!
    bus_->set_qsound_stub_enabled(false);

    z80_rom_.assign(z80_rom.begin(), z80_rom.end());
    dsp_.load_sample_rom(qsound_pcm);

    z80_.mem_read = [this](u16 addr) { return z80_mem_read(addr); };
    z80_.mem_write = [this](u16 addr, u8 val) { z80_mem_write(addr, val); };
    z80_.io_read = [](u16) -> u8 { return 0xFFu; };
    z80_.io_write = [](u16, u8) {};

    reset();
}

void AudioSystem::reset() {
    z80_ram_.fill(0);
    rom_bank_ = 0;
    z80_irqs_ = 0;
    irq_pending_ = false;
    sample_accum_ = 0.0;
    z80_.reset();
    dsp_.reset();
}

u8 AudioSystem::z80_mem_read(u16 addr) const noexcept {
    // 0x0000 - 0x7FFF: Fixed 32 KB Z80 Program ROM
    if (addr < 0x8000u) {
        return (addr < z80_rom_.size()) ? z80_rom_[addr] : 0xFFu;
    }

    // 0x8000 - 0xBFFF: Banked 16 KB Z80 Program ROM (base 0x10000 + bank * 0x4000)
    if (addr < 0xC000u) {
        const std::size_t off = 0x10000u + static_cast<std::size_t>(rom_bank_ & 0x0Fu) * 0x4000u + (addr - 0x8000u);
        return (off < z80_rom_.size()) ? z80_rom_[off] : 0xFFu;
    }

    // 0xC000 - 0xCFFF: 4 KB QSound Shared RAM (M68k 0x618000..0x619FFF odd bytes)
    if (addr < 0xD000u) {
        return bus_ ? bus_->qsound_shared_ram()[addr - 0xC000u] : 0xFFu;
    }

    // 0xD007: QSound DSP Ready Status (0x80 = Ready)
    if (addr == 0xD007u) {
        return dsp_.read_status();
    }

    // 0xF000 - 0xFFFF: 4 KB Z80 Private Work RAM
    if (addr >= 0xF000u) {
        return z80_ram_[addr - 0xF000u];
    }

    return 0xFFu;
}

void AudioSystem::z80_mem_write(u16 addr, u8 val) noexcept {
    // 0xC000 - 0xCFFF: 4 KB QSound Shared RAM
    if (addr >= 0xC000u && addr < 0xD000u) {
        if (bus_) {
            bus_->qsound_shared_ram_mut()[addr - 0xC000u] = val;
        }
        return;
    }

    // 0xD000 - 0xD002: QSound DSP Data Hi / Data Lo / Command Commit
    if (addr >= 0xD000u && addr <= 0xD002u) {
        dsp_.write_port(static_cast<u8>(addr - 0xD000u), val);
        return;
    }

    // 0xD003: Z80 ROM Bank Switch (16 KB banks at 0x8000..0xBFFF)
    if (addr == 0xD003u) {
        rom_bank_ = val & 0x0Fu;
        return;
    }

    // 0xF000 - 0xFFFF: 4 KB Z80 Private Work RAM
    if (addr >= 0xF000u) {
        z80_ram_[addr - 0xF000u] = val;
        return;
    }
}

bool AudioSystem::init_sdl_audio(std::string& error_out) {
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        error_out = std::string("SDL_InitSubSystem(AUDIO) failed: ") + SDL_GetError();
        return false;
    }

    SDL_AudioSpec want{};
    want.freq = kOutputSampleRateHz;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512; // ~10.6 ms low-latency hardware buffer
    want.callback = nullptr; // Push model via SDL_QueueAudio

    SDL_AudioSpec have{};
    const SDL_AudioDeviceID dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (dev == 0) {
        error_out = std::string("SDL_OpenAudioDevice failed: ") + SDL_GetError();
        return false;
    }

    // Pre-buffer ~40 ms of silence jitter cushion so playback starts smoothly without initial underrun clicks
    std::vector<i16> silence(static_cast<std::size_t>(kOutputSampleRateHz / 25) * 2u, 0);
    SDL_QueueAudio(dev, silence.data(), static_cast<u32>(silence.size() * sizeof(i16)));

    sdl_audio_dev_ = static_cast<u32>(dev);
    SDL_PauseAudioDevice(dev, 0);
    return true;
}

void AudioSystem::shutdown_sdl_audio() noexcept {
    if (sdl_audio_dev_ != 0) {
        SDL_CloseAudioDevice(static_cast<SDL_AudioDeviceID>(sdl_audio_dev_));
        sdl_audio_dev_ = 0;
    }
}

void AudioSystem::trigger_parry_sfx(u8 chain_count) noexcept {
    // 180 ms crisp crystalline metallic chime @ 48 kHz; rises gently in pitch on chain parries!
    parry_sfx_pos_ = 0u;
    parry_sfx_len_ = static_cast<u32>((kOutputSampleRateHz * 180) / 1000);
    const int step = std::min(12, std::max(0, static_cast<int>(chain_count) - 1));
    parry_sfx_pitch_ = 1.0 + static_cast<double>(step) * 0.055;
}

void AudioSystem::set_sdl_paused(bool paused) noexcept {
    if (sdl_audio_dev_ != 0) {
        SDL_PauseAudioDevice(static_cast<SDL_AudioDeviceID>(sdl_audio_dev_), paused ? 1 : 0);
    }
}

void AudioSystem::step_frame(std::vector<i16>* capture_out, bool emit_sdl_audio) {
    if (z80_rom_.empty()) return;

    // Step Z80 + QSound in 4 interleaved slices per video frame (~250 Hz timer IRQs!)
    const double samples_per_frame = static_cast<double>(kOutputSampleRateHz) / hal::kCps2RefreshHz;
    const double samples_per_slice = samples_per_frame / static_cast<double>(kZ80SlicesPerFrame);

    frame_buf_.clear();
    for (u32 s = 0; s < kZ80SlicesPerFrame; ++s) {
        u64 spent = 0;
        while (spent < kZ80CyclesPerSlice) {
            if (irq_pending_ && z80_.trigger_irq(0xFFu)) {
                irq_pending_ = false;
                z80_irqs_++;
            }
            spent += z80_.step();
        }
        // Assert periodic ~250 Hz timer IRQ (latched if Z80 is inside brief DI..EI critical section)
        if (z80_.trigger_irq(0xFFu)) {
            irq_pending_ = false;
            z80_irqs_++;
        } else {
            irq_pending_ = true;
        }

        sample_accum_ += samples_per_slice;
        const std::size_t n_samples = static_cast<std::size_t>(std::floor(sample_accum_));
        sample_accum_ -= static_cast<double>(n_samples);
        if (n_samples > 0) {
            dsp_.render_stereo_48k(n_samples, frame_buf_);
        }
    }

    if (capture_out && !frame_buf_.empty()) {
        capture_out->insert(capture_out->end(), frame_buf_.begin(), frame_buf_.end());
    }

    if (emit_sdl_audio && !muted_ && sdl_audio_dev_ != 0 && !frame_buf_.empty()) {
        // Mix optional host-side SF3 Parry metallic chime directly into the live output buffer
        if (parry_sfx_pos_ < parry_sfx_len_) {
            constexpr double kTwoPi = 6.283185307179586;
            const double sr = static_cast<double>(kOutputSampleRateHz);
            const std::size_t nframes = frame_buf_.size() / 2u;
            for (std::size_t i = 0; i < nframes && parry_sfx_pos_ < parry_sfx_len_; ++i, ++parry_sfx_pos_) {
                const double t = static_cast<double>(parry_sfx_pos_) / sr;
                const double env_body  = std::exp(-t * 28.0);
                const double env_click = std::exp(-t * 160.0);
                const double p = parry_sfx_pitch_;
                // Crisp metallic ring (inharmonic partials) + sharp transient attack click
                const double s =
                    (0.50 * std::sin(kTwoPi * 1180.0 * p * t) +
                     0.32 * std::sin(kTwoPi * 2490.0 * p * t) +
                     0.18 * std::sin(kTwoPi * 3920.0 * p * t)) * env_body +
                    0.35 * std::sin(kTwoPi * 5200.0 * p * t) * env_click;
                const i32 add = static_cast<i32>(s * 12500.0);
                frame_buf_[i * 2u + 0u] = static_cast<i16>(std::clamp(static_cast<i32>(frame_buf_[i * 2u + 0u]) + add, -32768, 32767));
                frame_buf_[i * 2u + 1u] = static_cast<i16>(std::clamp(static_cast<i32>(frame_buf_[i * 2u + 1u]) + add, -32768, 32767));
            }
        }

        const auto dev = static_cast<SDL_AudioDeviceID>(sdl_audio_dev_);
        const u32 queued_bytes = SDL_GetQueuedAudioSize(dev);
        // Target ~48 ms queue depth (~9,216 bytes @ 48kHz stereo S16) for zero-stutter playback across 59.64/60/144Hz monitors
        constexpr u32 kTargetBytes = static_cast<u32>((kOutputSampleRateHz * 4 * 48) / 1000);
        constexpr u32 kHardDropBytes = static_cast<u32>((kOutputSampleRateHz * 4 * 240) / 1000);

        if (queued_bytes > kHardDropBytes) {
            // Host stalled heavily (e.g. window drag): reset cleanly back to target cushion
            SDL_ClearQueuedAudio(dev);
        }

        // Dynamic Rate Control (DRC): smoothly nudge output length by up to +/-1.2% (inaudible)
        // without touching the deterministic QSound DSP state (preserves 100% GGPO rollback bit-exactness!)
        const std::size_t in_frames = frame_buf_.size() / 2u;
        const double err_ratio =
            (static_cast<double>(kTargetBytes) - static_cast<double>(queued_bytes)) /
            static_cast<double>(kTargetBytes);
        const double scale = 1.0 + std::clamp(err_ratio * 0.015, -0.012, 0.012);
        const std::size_t out_frames = std::max<std::size_t>(
            1u, static_cast<std::size_t>(std::lround(static_cast<double>(in_frames) * scale)));

        if (out_frames == in_frames || in_frames < 2u) {
            SDL_QueueAudio(dev, frame_buf_.data(), static_cast<u32>(frame_buf_.size() * sizeof(i16)));
        } else {
            drc_buf_.resize(out_frames * 2u);
            const double inv = static_cast<double>(in_frames - 1u) / static_cast<double>(out_frames - 1u);
            for (std::size_t i = 0; i < out_frames; ++i) {
                const double pos = static_cast<double>(i) * inv;
                const std::size_t i0 = static_cast<std::size_t>(pos);
                const std::size_t i1 = std::min(i0 + 1u, in_frames - 1u);
                const double t = pos - static_cast<double>(i0);
                const double l0 = static_cast<double>(frame_buf_[i0 * 2u + 0u]);
                const double r0 = static_cast<double>(frame_buf_[i0 * 2u + 1u]);
                const double l1 = static_cast<double>(frame_buf_[i1 * 2u + 0u]);
                const double r1 = static_cast<double>(frame_buf_[i1 * 2u + 1u]);
                drc_buf_[i * 2u + 0u] = static_cast<i16>(l0 + (l1 - l0) * t);
                drc_buf_[i * 2u + 1u] = static_cast<i16>(r0 + (r1 - r0) * t);
            }
            SDL_QueueAudio(dev, drc_buf_.data(), static_cast<u32>(drc_buf_.size() * sizeof(i16)));
        }
    }
}

AudioSystem::Snapshot AudioSystem::capture() const noexcept {
    Snapshot s{};
    s.a = z80_.a; s.f = z80_.f;
    s.b = z80_.b; s.c = z80_.c;
    s.d = z80_.d; s.e = z80_.e;
    s.h = z80_.h; s.l = z80_.l;
    s.a2 = z80_.a2; s.f2 = z80_.f2;
    s.b2 = z80_.b2; s.c2 = z80_.c2;
    s.d2 = z80_.d2; s.e2 = z80_.e2;
    s.h2 = z80_.h2; s.l2 = z80_.l2;
    s.ix = z80_.ix; s.iy = z80_.iy;
    s.sp = z80_.sp; s.pc = z80_.pc;
    s.i_reg = z80_.i_reg; s.r_reg = z80_.r_reg; s.im = z80_.im;
    s.flags = static_cast<u8>(
        (z80_.iff1 ? 1u : 0u) |
        (z80_.iff2 ? 2u : 0u) |
        (z80_.halted ? 4u : 0u) |
        (z80_.ei_delay ? 8u : 0u) |
        (irq_pending_ ? 16u : 0u));
    s.z80_cycles = z80_.cycles;
    s.rom_bank = rom_bank_;
    s.sample_accum = sample_accum_;
    s.z80_ram = z80_ram_;
    s.dsp = dsp_.capture();
    return s;
}

void AudioSystem::restore(const Snapshot& s) noexcept {
    z80_.a = s.a; z80_.f = s.f;
    z80_.b = s.b; z80_.c = s.c;
    z80_.d = s.d; z80_.e = s.e;
    z80_.h = s.h; z80_.l = s.l;
    z80_.a2 = s.a2; z80_.f2 = s.f2;
    z80_.b2 = s.b2; z80_.c2 = s.c2;
    z80_.d2 = s.d2; z80_.e2 = s.e2;
    z80_.h2 = s.h2; z80_.l2 = s.l2;
    z80_.ix = s.ix; z80_.iy = s.iy;
    z80_.sp = s.sp; z80_.pc = s.pc;
    z80_.i_reg = s.i_reg; z80_.r_reg = s.r_reg; z80_.im = s.im;
    z80_.iff1     = (s.flags & 1u) != 0;
    z80_.iff2     = (s.flags & 2u) != 0;
    z80_.halted   = (s.flags & 4u) != 0;
    z80_.ei_delay = (s.flags & 8u) != 0;
    irq_pending_  = (s.flags & 16u) != 0;
    z80_.cycles   = s.z80_cycles;
    rom_bank_     = s.rom_bank;
    sample_accum_ = s.sample_accum;
    z80_ram_      = s.z80_ram;
    dsp_.restore(s.dsp);
}

} // namespace xmvsf::audio
