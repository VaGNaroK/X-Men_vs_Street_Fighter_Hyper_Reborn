#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/net/lobby_client.hpp"
#include "xmvsf/net/rollback.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace xmvsf::net {

/// Host-side low-overhead Spectator broadcaster (zero impact on P2P GGPO rollback).
/// Sends confirmed `FrameInput` batches (`XVSP`) every 10 frames and streams zero-RLE
/// `FullMachineState` snapshots (`XVSS`) in paced 1024-byte UDP chunks for mid-match joins.
class SpectatorBroadcaster {
public:
    static constexpr std::size_t kInputBatchSize = 10u;
    static constexpr std::size_t kSnapChunkBytes = 1024u;

    SpectatorBroadcaster() = default;

    void start_match(u32 match_id) noexcept;
    void stop() noexcept;

    void set_spectator_count(u32 count) noexcept { spectator_count_ = count; }
    [[nodiscard]] u32 spectator_count() const noexcept { return spectator_count_; }
    [[nodiscard]] u32 match_id() const noexcept { return match_id_; }
    [[nodiscard]] bool has_spectators() const noexcept { return match_id_ != 0u && spectator_count_ > 0u; }

    /// Records a confirmed (non-resimulation) frame and flushes an `XVSP` batch every 10 frames.
    void on_confirmed_frame(u32 frame, FrameInput fi, LobbyClient& lobby, u64 now_ms);

    /// Captures and zero-RLE compresses `state` into chunked `XVSS` packets for mid-match spectators.
    void begin_snapshot_broadcast(const FullMachineState& state);

    /// Sends up to `max_chunks` paced `XVSS` chunks per frame so gameplay upload is never saturated.
    void pump_snapshot_chunks(LobbyClient& lobby, u64 now_ms, std::size_t max_chunks = 4u);

    /// Retransmits specific missing `XVSS` chunk indices requested via `SPEC_NACK`.
    void handle_nack(const SpectatorNackEvent& nack, LobbyClient& lobby, u64 now_ms);

    /// Helper exposed for unit testing & reuse.
    [[nodiscard]] static std::vector<u8> build_xvsp_packet(
        u32 match_id, u32 start_frame, std::span<const FrameInput> inputs);

private:
    [[nodiscard]] std::vector<u8> build_xvss_chunk(u16 chunk_idx) const;

    u32 match_id_ = 0u;
    u32 spectator_count_ = 0u;
    u32 batch_start_frame_ = 0u;
    std::vector<FrameInput> batch_;

    // Latest compressed snapshot cache (supports mid-match join & selective NACK resend)
    u32 snap_frame_ = 0u;
    std::vector<u8> snap_compressed_;
    u16 snap_total_chunks_ = 0u;
    u16 snap_send_cursor_ = 0u;
};

/// Spectator-side deterministic playback receiver with 60-frame (~1.0s) jitter buffer.
/// Supports both Frame-0 starts and mid-match joins via zero-RLE `XVSS` snapshot reassembly.
class SpectatorReceiver {
public:
    static constexpr std::size_t kTargetBufferFrames = 60u; // ~1.0s smooth playback buffer
    static constexpr u64 kNackIntervalMs = 250u;

    SpectatorReceiver() = default;

    void start(const SpectatorMatchInfo& info);
    void stop() noexcept;

    [[nodiscard]] bool is_active() const noexcept { return active_; }
    [[nodiscard]] bool is_synced() const noexcept { return synced_; }
    [[nodiscard]] bool is_buffering() const noexcept { return active_ && (!synced_ || !playback_started_); }
    [[nodiscard]] const SpectatorMatchInfo& info() const noexcept { return info_; }
    [[nodiscard]] u32 current_frame() const noexcept { return cursor_; }
    [[nodiscard]] std::size_t buffered_frames() const noexcept;
    [[nodiscard]] u32 snapshot_progress_pct() const noexcept;

    /// Feeds raw binary `XVSP` or `XVSS` packets received from `LobbyClient`.
    void ingest_packet(std::span<const u8> pkt, u64 now_ms);

    /// Periodically requests missing `XVSS` chunks via `SPEC_NACK` during mid-match snapshot sync.
    void poll_nack(LobbyClient& lobby, u64 now_ms);

    /// Consumes a validated mid-match `FullMachineState` once reassembly completes.
    [[nodiscard]] std::optional<FullMachineState> consume_ready_snapshot();

    /// Returns how many deterministic frames to step this tick (0 while buffering, 1 normal, 2 catch-up).
    [[nodiscard]] int compute_steps_for_tick() noexcept;

    /// Pops the next confirmed `FrameInput` at `cursor_` and advances `cursor_`.
    [[nodiscard]] std::optional<FrameInput> pop_next_input();

private:
    void ingest_xvsp(std::span<const u8> pkt);
    void ingest_xvss(std::span<const u8> pkt, u64 now_ms);

    bool active_ = false;
    bool synced_ = false;
    bool playback_started_ = false;
    SpectatorMatchInfo info_{};
    u32 cursor_ = 0u;
    std::map<u32, FrameInput> input_queue_;

    // Mid-match snapshot reassembly buffer
    u32 snap_frame_ = 0u;
    u16 snap_total_chunks_ = 0u;
    std::vector<std::vector<u8>> snap_chunks_;
    std::vector<u8> snap_received_;
    u16 snap_received_count_ = 0u;
    u64 last_chunk_rx_ms_ = 0u;
    u64 last_nack_tx_ms_ = 0u;
    std::optional<FullMachineState> ready_snapshot_;
};

} // namespace xmvsf::net
