#pragma once

#include "xmvsf/audio/audio_system.hpp"
#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/air_dash.hpp"
#include "xmvsf/hal/combo_breaker.hpp"
#include "xmvsf/hal/custom_palette.hpp"
#include "xmvsf/hal/eeprom.hpp"
#include "xmvsf/hal/input.hpp"
#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/hal/mvc2_team_system.hpp"
#include "xmvsf/hal/parry_system.hpp"
#include "xmvsf/hal/patch_system.hpp"
#include "xmvsf/hal/roll_system.hpp"
#include "xmvsf/hal/secret_roster.hpp"
#include "xmvsf/hal/training_mode.hpp"
#include "xmvsf/m68k/hybrid_runner.hpp"

#include <array>
#include <functional>
#include <optional>
#include <vector>

namespace xmvsf::net {

/// Compact 32-bit network-ready frame input (16 bits P1 + 16 bits P2).
struct FrameInput {
    u16 p1_bits = 0;
    u16 p2_bits = 0;

    [[nodiscard]] bool operator==(const FrameInput&) const noexcept = default;
};

namespace input_bit {
inline constexpr u16 kRight = 1u << 0;
inline constexpr u16 kLeft  = 1u << 1;
inline constexpr u16 kDown  = 1u << 2;
inline constexpr u16 kUp    = 1u << 3;
inline constexpr u16 kLp    = 1u << 4;
inline constexpr u16 kMp    = 1u << 5;
inline constexpr u16 kHp    = 1u << 6;
inline constexpr u16 kLk    = 1u << 7;
inline constexpr u16 kMk    = 1u << 8;
inline constexpr u16 kHk    = 1u << 9;
inline constexpr u16 kStart   = 1u << 10;
inline constexpr u16 kCoin    = 1u << 11;
inline constexpr u16 kAssist1 = 1u << 12;
inline constexpr u16 kAssist2 = 1u << 13;
} // namespace input_bit

[[nodiscard]] u16 pack_player_input(const hal::PlayerInput& p) noexcept;
[[nodiscard]] hal::PlayerInput unpack_player_input(u16 bits) noexcept;
[[nodiscard]] FrameInput pack_frame_input(const hal::InputState& inp) noexcept;
void unpack_frame_input(FrameInput fi, hal::InputState& inp) noexcept;

/// Complete deterministic CPS-2 machine snapshot for bit-exact GGPO rollback (~290 KB).
/// Covers: Work RAM (64 KB), VRAM (192 KB), ObjRAM (2x8 KB), QSound Shared RAM (4 KB),
/// CPS-A/B/Obj regs, 93C46 EEPROM, M68k CPU state, and Z80 + QSound 16-ch DSP state.
struct FullMachineState {
    u32 magic = 0x58565242u; // 'XVRB'
    u32 version = 1u;
    u64 frame_number = 0;
    u8 has_audio = 0;
    u8 has_secret_roster = 0;
    u8 has_parry = 0;
    u8 has_training = 0;
    u8 has_mvc2_team = 0;
    u8 has_patches = 0;
    u8 has_air_dash = 0;
    u8 has_roll = 0;
    u8 has_combo_breaker = 0;
    u8 has_custom_palette = 0;

    hal::SaveState bus{};
    hal::Eeprom93C46::Snapshot eeprom{};
    m68k::HybridRunner::CpuSnapshot cpu{};
    audio::AudioSystem::Snapshot audio{};
    hal::SecretRoster::Snapshot secret_roster{};
    hal::ParrySystem::Snapshot parry{};
    hal::TrainingSystem::Snapshot training{};
    hal::Mvc2TeamSystem::Snapshot mvc2_team{};
    hal::PatchSystem::Snapshot patches{};
    hal::AirDashSystem::Snapshot air_dash{};
    hal::RollSystem::Snapshot roll{};
    hal::ComboBreakerSystem::Snapshot combo_breaker{};
    hal::CustomPaletteSystem::Snapshot custom_palette{};

    u32 checksum_crc32 = 0;
};

/// Captures a complete bit-exact machine snapshot (M68k + HAL + EEPROM + optional Z80/QSound + extensions).
[[nodiscard]] FullMachineState capture_full_state(
    u64 frame_number,
    const hal::MemoryBus& bus,
    const m68k::HybridRunner& runner,
    const audio::AudioSystem* audio_sys = nullptr,
    const hal::SecretRoster* secret_roster = nullptr,
    const hal::ParrySystem* parry_sys = nullptr,
    const hal::TrainingSystem* training_sys = nullptr,
    const hal::Mvc2TeamSystem* mvc2_team = nullptr,
    const hal::PatchSystem* patch_sys = nullptr,
    const hal::AirDashSystem* air_dash_sys = nullptr,
    const hal::RollSystem* roll_sys = nullptr,
    const hal::ComboBreakerSystem* combo_breaker_sys = nullptr,
    const hal::CustomPaletteSystem* custom_palette_sys = nullptr) noexcept;

/// Restores a complete bit-exact machine snapshot. Returns false if CRC-32 validation fails.
[[nodiscard]] bool restore_full_state(
    const FullMachineState& state,
    hal::MemoryBus& bus,
    m68k::HybridRunner& runner,
    audio::AudioSystem* audio_sys = nullptr,
    hal::SecretRoster* secret_roster = nullptr,
    hal::ParrySystem* parry_sys = nullptr,
    hal::TrainingSystem* training_sys = nullptr,
    hal::Mvc2TeamSystem* mvc2_team = nullptr,
    hal::PatchSystem* patch_sys = nullptr,
    hal::AirDashSystem* air_dash_sys = nullptr,
    hal::RollSystem* roll_sys = nullptr,
    hal::ComboBreakerSystem* combo_breaker_sys = nullptr,
    hal::CustomPaletteSystem* custom_palette_sys = nullptr) noexcept;

/// Computes deterministic CRC-32 across all mutable fields of `FullMachineState`.
[[nodiscard]] u32 compute_full_state_crc32(const FullMachineState& state) noexcept;

struct RollbackStats {
    u64 frames_advanced = 0;
    u64 rollbacks_triggered = 0;
    u64 total_resim_frames = 0;
    u64 max_rollback_depth = 0;
    double last_save_us = 0.0;
    double last_rollback_ms = 0.0;
};

/// GGPO-compatible Rollback Netcode Manager (circular state ring-buffer + input prediction
/// + silent resimulation on remote input misprediction).
class RollbackManager {
public:
    static constexpr std::size_t kDefaultMaxRollback = 16;

    using StepCallback = std::function<void(FrameInput input, bool is_resimulating)>;
    using SaveCallback = std::function<FullMachineState(u64 frame)>;
    using LoadCallback = std::function<bool(const FullMachineState& state)>;

    explicit RollbackManager(std::size_t max_rollback_frames = kDefaultMaxRollback);

    void reset() noexcept;

    /// Advances 1 local frame using local P1 input and predicted P2 input (or confirmed P2 input if already arrived).
    void advance_local_frame(
        u16 local_p1_bits,
        const StepCallback& step_cb,
        const SaveCallback& save_cb);

    /// Delivers a confirmed remote P2 input packet for `remote_frame`.
    /// If `remote_frame < current_frame` and the confirmed input differs from what was predicted,
    /// performs a bit-exact rollback to `remote_frame` and silently resimulates back to `current_frame`.
    /// Returns true if a rollback occurred.
    bool receive_remote_input(
        u64 remote_frame,
        u16 confirmed_p2_bits,
        const StepCallback& step_cb,
        const SaveCallback& save_cb,
        const LoadCallback& load_cb);

    [[nodiscard]] u64 current_frame() const noexcept { return current_frame_; }
    [[nodiscard]] const RollbackStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const FullMachineState* state_before(u64 frame) const noexcept {
        if (ring_.empty()) return nullptr;
        const auto& sl = ring_[static_cast<std::size_t>(frame % ring_.size())];
        return (sl.valid && sl.frame == frame) ? &sl.state_before : nullptr;
    }

private:
    struct Slot {
        bool valid = false;
        u64 frame = 0;
        FrameInput input{};
        bool remote_confirmed = false;
        FullMachineState state_before{}; // Exact snapshot BEFORE stepping `frame`!
    };

    [[nodiscard]] Slot& slot_for(u64 frame) noexcept {
        return ring_[static_cast<std::size_t>(frame % ring_.size())];
    }

    std::vector<Slot> ring_;
    u64 current_frame_ = 0;
    u16 last_confirmed_p2_ = 0;
    RollbackStats stats_{};
};

} // namespace xmvsf::net
