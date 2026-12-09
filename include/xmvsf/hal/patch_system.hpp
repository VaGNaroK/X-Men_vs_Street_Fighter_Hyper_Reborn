#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/memory_bus.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace xmvsf::hal {

/// Width of a declarative RAM patch entry (`RF-01`).
enum class PatchValueType : u8 {
    U8  = 0,
    U16 = 1,
    U32 = 2
};

/// Application mode of a declarative RAM patch entry (`RF-02`).
enum class PatchMode : u8 {
    WriteOnce = 0,
    Freeze    = 1,
    When      = 2 ///< Conditional write when another RAM address satisfies `cond_op`
};

/// Comparison operator for `when` conditional patches (`RF-02`).
enum class PatchCondOp : u8 {
    Eq = 0, // ==
    Ne = 1, // !=
    Lt = 2, // <
    Le = 3, // <=
    Gt = 4, // >
    Ge = 5  // >=
};

/// One declarative memory patch entry parsed from `extracted/xmvsf_patches.ini`.
struct PatchEntry {
    u32 address = 0u;
    PatchValueType type = PatchValueType::U8;
    PatchMode mode = PatchMode::Freeze;
    u32 value = 0u;
    // Conditional `when` fields (used only when `mode == PatchMode::When`)
    u32 cond_address = 0u;
    PatchValueType cond_type = PatchValueType::U8;
    PatchCondOp cond_op = PatchCondOp::Eq;
    u32 cond_value = 0u;
    std::size_t line_number = 0u;
};

/// One declarative address watch entry parsed from `extracted/xmvsf_patches.ini` (`RF-04`/`RF-05`).
/// Watches are strictly read-only and never mutate simulation state.
struct WatchEntry {
    u32 address = 0u;
    PatchValueType type = PatchValueType::U8;
    std::string label;
    std::size_t line_number = 0u;
    // Host-only change tracking (never serialized into FullMachineState)
    bool initialized = false;
    u32 last_value = 0u;
    u32 last_write_pc = 0u;
    bool has_write_pc = false;
};

/// One recorded per-frame watch delta event (`RF-04`/`RF-05`).
struct WatchChangeEvent {
    u64 frame = 0u;
    u32 address = 0u;
    PatchValueType type = PatchValueType::U8;
    u32 old_value = 0u;
    u32 new_value = 0u;
    u32 write_pc = 0u;       ///< Writing M68k PC in interpreter mode; 0 in static recompiled mode
    bool has_write_pc = false;
    std::string label;
};

/// Named group (`[section]`) of patch and/or watch entries toggleable independently (`RF-03`).
struct PatchSection {
    std::string name;
    bool enabled = false; ///< Always off by default (preserves pure Arcade mode)
    std::vector<PatchEntry> entries;
    std::vector<WatchEntry> watches;
};

/// Result of parsing a patches INI file or string (`RF-01`).
/// Invalid lines are skipped with readable line-numbered diagnostics without crashing.
struct PatchParseResult {
    bool ok = true;
    std::vector<std::string> errors;
};

/// Clean-room, deterministic CPS-2 RAM Patch System (`Spec 013`).
class PatchSystem {
public:
    static constexpr std::size_t kMaxTrackedPatches = 256u;

    /// Deterministic POD snapshot of mutable runtime patch state (e.g. `write_once` latches).
    struct Snapshot {
        std::array<u8, kMaxTrackedPatches> applied_once{};
    };

    void clear() noexcept;
    void reset_runtime_state() noexcept;

    /// Parses declarative patches from INI text. Replaces any previously loaded sections.
    [[nodiscard]] PatchParseResult load_from_string(std::string_view ini_text);

    /// Parses declarative patches from disk (`extracted/xmvsf_patches.ini`).
    /// A missing file is treated as an empty (valid, inactive) patch set.
    [[nodiscard]] PatchParseResult load_from_file(const std::filesystem::path& path);

    /// Applies all enabled `write_once` and `freeze` patches to `bus` before stepping a frame.
    void apply_pre_frame(MemoryBus& bus) noexcept;

    /// Enables or disables a named `[section]`. Returns true if the section exists.
    bool set_section_enabled(std::string_view name, bool enabled) noexcept;
    [[nodiscard]] bool is_section_enabled(std::string_view name) const noexcept;

    /// Synchronizes section enabled flags from a persisted list of enabled section names.
    void sync_enabled_sections(const std::vector<std::string>& enabled_names) noexcept;
    [[nodiscard]] std::vector<std::string> enabled_section_names() const;
    [[nodiscard]] std::size_t active_section_count() const noexcept;

    /// True if at least one section is enabled and contains at least one simulation patch entry.
    [[nodiscard]] bool any_active() const noexcept;

    /// True if at least one section is enabled and contains at least one read-only watch entry (`RF-04`).
    [[nodiscard]] bool any_watch_active() const noexcept;

    /// Sets the output log file path for watch change events (e.g. `extracted/xmvsf_watches.log`).
    void set_watch_log_path(const std::filesystem::path& path);

    /// Records the writing M68k PC from `M68kInterpreter` for any active watch overlapping `[addr, addr + width_bytes)`.
    /// Note: only fires in interpreter mode; static recompiled code leaves `has_write_pc == false` (`RF-05`).
    void notify_interpreter_write(u32 pc, u32 addr, u8 width_bytes, u32 val) noexcept;

    /// Samples all enabled watches after a frame step, logging any value changes without mutating `bus` (`RF-04`).
    void sample_watches_post_frame(u64 frame, const MemoryBus& bus);

    [[nodiscard]] const std::vector<WatchChangeEvent>& recent_watch_events() const noexcept {
        return watch_events_;
    }
    void clear_watch_events() noexcept { watch_events_.clear(); }

    /// Output-only visual indicator badge (`PATCH:N`) rendered into an RGBA8 overlay buffer
    /// whenever at least one patch section is active (never touches VRAM/CRAM/Work RAM).
    void render_badge_rgba(
        int canvas_w,
        int canvas_h,
        std::vector<u8>& out_rgba,
        bool clear_canvas = true) const;

    [[nodiscard]] std::size_t section_count() const noexcept { return sections_.size(); }
    [[nodiscard]] const std::vector<PatchSection>& sections() const noexcept { return sections_; }

    /// Deterministic 32-bit hash of the currently enabled patch configuration (for netplay handshake).
    [[nodiscard]] u32 config_hash() const noexcept;

    [[nodiscard]] Snapshot capture() const noexcept { return state_; }
    void restore(const Snapshot& snap) noexcept { state_ = snap; }

private:
    std::vector<PatchSection> sections_;
    Snapshot state_{};
    std::filesystem::path watch_log_path_;
    std::vector<WatchChangeEvent> watch_events_;
};

} // namespace xmvsf::hal
