#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/net/rollback.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace xmvsf::net {

inline constexpr u32 kReplayMagic   = 0x52535658u; // "XVSR" (little-endian)
inline constexpr u16 kReplayVersion = 1u;
inline constexpr std::size_t kDefaultMaxAutoReplays = 50u;
inline constexpr u32 kMaxReplayFrames = 60u * 60u * 60u; // 60 minutes @ 60 Hz safety cap

/// Category of a saved `.xvsrep` replay. Only `AutoArcade` and `AutoOnline` are subject
/// to automatic 50-file disk rotation; `Manual` and `TasMovie` are permanently protected.
enum class ReplayKind : u8 {
    AutoArcade = 0,
    AutoOnline = 1,
    Manual     = 2,
    TasMovie   = 3,
};

/// Exact deterministic gameplay rules snapshot captured when the replay was recorded.
struct ReplayRules {
    u32 rules_hash        = 0u;
    u8 team_mode          = 1u; // 0 = 2v2, 1 = 3v3
    u8 secret_roster      = 1u;
    u8 secret_boost       = 0u;
    u8 parry_mode         = 2u; // 0=Off, 1=Easy, 2=Classic
    u8 air_dash_mode      = 2u; // 0=Off, 1=2Way, 2=8Way
    u8 roll_mode          = 2u; // 0=Off, 1=Classic, 2=KofGuard
    u8 combo_breaker_mode = 1u; // 0=Off, 1=On
    u8 free_play          = 0u;
    i8 stage_select       = -1; // -1 = auto, 0..10 = fixed stage
};

/// Metadata header stored at the beginning of every `.xvsrep` file.
struct ReplayHeader {
    u32 magic              = kReplayMagic;
    u16 version            = kReplayVersion;
    ReplayKind kind        = ReplayKind::AutoArcade;
    u8 has_initial_state   = 0u;
    u64 created_unix_ts    = 0u;
    ReplayRules rules{};
    std::string p1_nick    = "P1";
    std::string p1_country = "BR";
    std::string p2_nick    = "CPU";
    std::string p2_country = "XX";
    std::array<u16, 3> p1_chars = {0xFFFFu, 0xFFFFu, 0xFFFFu};
    std::array<u16, 3> p2_chars = {0xFFFFu, 0xFFFFu, 0xFFFFu};
    u32 total_frames       = 0u;
    u32 rerecord_count     = 0u;
    u32 final_crc32        = 0u;
};

/// Complete in-memory deterministic replay (header + optional initial snapshot + per-frame inputs).
struct ReplayData {
    ReplayHeader header{};
    std::optional<FullMachineState> initial_state;
    std::vector<FrameInput> frames;
};

/// Entry returned by `list_replays()` for fast in-game / launcher browsing.
struct ReplayListEntry {
    std::filesystem::path path;
    ReplayHeader header{};
};

/// Resolves `<user_profile_dir>/replays` (outside any versioned/ROM folder).
[[nodiscard]] std::filesystem::path resolve_replays_dir(const std::filesystem::path& fallback_dir = {});

/// Generates a clean, sortable filename (`YYYYMMDD_HHMMSS_P1_vs_P2_3v3.xvsrep` or `tas_...`).
[[nodiscard]] std::string make_replay_filename(const ReplayHeader& hdr);

/// Writes `data` to `path` atomically (RLE-compressed `FrameInput` + zero-RLE `FullMachineState`).
[[nodiscard]] bool save_replay_file(
    const std::filesystem::path& path,
    const ReplayData& data,
    std::string* error_out = nullptr);

/// Reads a full `.xvsrep` file from `path` into `out`.
[[nodiscard]] bool load_replay_file(
    const std::filesystem::path& path,
    ReplayData& out,
    std::string* error_out = nullptr);

/// Reads only the metadata header of `path` (fast scan for the in-game `REPLAYS` list).
[[nodiscard]] bool load_replay_header(
    const std::filesystem::path& path,
    ReplayHeader& out,
    std::string* error_out = nullptr);

/// Lists `.xvsrep` files in `dir`, sorted newest-first (`created_unix_ts` descending).
[[nodiscard]] std::vector<ReplayListEntry> list_replays(
    const std::filesystem::path& dir,
    std::size_t max_entries = 100u);

/// Deletes the oldest `AutoArcade` / `AutoOnline` replays when count exceeds `max_auto_keep`.
/// Never deletes `Manual` or `TasMovie` replays. Returns number of deleted files.
std::size_t prune_auto_replays(
    const std::filesystem::path& dir,
    std::size_t max_auto_keep = kDefaultMaxAutoReplays);

/// Strictly read-only host observer that records committed `FrameInput`s for Arcade & Online matches.
/// Has zero impact on GGPO rollback determinism (`FullMachineState` is never mutated).
class ReplayRecorder {
public:
    ReplayRecorder() = default;

    /// Begins recording a new match. Pass `initial_state != nullptr` for mid-session local matches;
    /// pass `nullptr` for Frame-0 deterministic matches (Online GGPO / full-boot TAS).
    void start(const ReplayHeader& hdr, const FullMachineState* initial_state = nullptr);

    /// Appends one committed (non-resimulation) frame input.
    void record_frame(FrameInput fi);

    /// Updates detected P1/P2 team character IDs once known in battle.
    void update_teams(const std::array<u16, 3>& p1_chars, const std::array<u16, 3>& p2_chars) noexcept;

    [[nodiscard]] bool is_recording() const noexcept { return recording_; }
    [[nodiscard]] u32 recorded_frames() const noexcept {
        return static_cast<u32>(data_.frames.size());
    }
    [[nodiscard]] const ReplayData& data() const noexcept { return data_; }

    /// Finalizes and saves the recorded replay into `dir` (if `recorded_frames >= min_frames`),
    /// running `prune_auto_replays()` for auto-recorded matches.
    [[nodiscard]] bool finish_and_save(
        const std::filesystem::path& dir,
        u32 final_crc32,
        std::size_t max_auto_keep = kDefaultMaxAutoReplays,
        u32 min_frames = 120u,
        std::filesystem::path* saved_path_out = nullptr);

    void discard() noexcept;

private:
    bool recording_ = false;
    ReplayData data_{};
};

} // namespace xmvsf::net
