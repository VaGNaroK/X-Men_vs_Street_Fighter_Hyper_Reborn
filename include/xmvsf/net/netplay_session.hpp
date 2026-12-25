#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/net/rollback.hpp"
#include "xmvsf/net/udp_transport.hpp"

#include <array>
#include <deque>
#include <string>
#include <vector>

namespace xmvsf::net {

enum class NetplayState : u8 {
    Inactive = 0,
    WaitingForPeer,
    Handshaking,
    Running,
    Disconnected,
    Error,
};

struct NetplayConfig {
    u32 rom_crc32    = 0u;
    u32 rules_hash   = 0u;
    u8  input_delay  = 2u;   // 0..6 frames
    u64 player_id    = 0u;
    std::string nickname = "PLAYER";
    std::string country  = "BR";
    u32 sim_rtt_ms   = 0u;   // Artificial RTT for loopback testing
    u32 sim_loss_pct = 0u;   // Artificial packet loss % for loopback testing
    NetAddress relay_addr{}; // Optional Lobby UDP Relay for CGNAT / Symmetric NAT fallback
    u32 relay_match_id = 0u; // Non-zero match room ID on relay_addr
};

struct NetplayStats {
    NetplayState state = NetplayState::Inactive;
    bool is_host = false;
    bool using_relay = false;
    u64 current_frame = 0u;
    u32 rtt_ms = 0u;
    u32 avg_rtt_ms = 0u;
    u8  input_delay = 2u;
    u32 last_rollback_frames = 0u;
    u32 max_rollback_frames = 0u;
    u64 total_rollbacks = 0u;
    u64 total_resim_frames = 0u;
    bool desync_detected = false;
    u32 desync_count = 0u;
    u64 desync_frame = 0u;
    std::string local_nick;
    std::string local_country;
    std::string remote_nick;
    std::string remote_country;
    u64 remote_player_id = 0u;
    std::string status_text;

    /// Formats a compact one-line post-match telemetry summary for logs & flight recorder.
    [[nodiscard]] std::string format_summary() const;
};

/// Peer-to-peer UDP GGPO Rollback session driving `RollbackManager`.
///
/// - Supports direct `--host <port>` / `--connect <ip:port>` AND NAT-punched sockets
///   handed off by `LobbyClient` when accepting an Arcade "New Challenger!" match.
/// - Sends 8-frame redundant input windows + periodic FullMachineState CRC-32 checks.
class NetplaySession {
public:
    static constexpr u64 kCrcCheckIntervalFrames = 60u;
    static constexpr u64 kDisconnectTimeoutMs    = 8000u;
    static constexpr u64 kRelayFallbackDelayMs   = 3000u; // Auto-switch to UDP Relay if P2P blocked by CGNAT

    NetplaySession() = default;

    /// Starts listening as P1 (Host) on `local_port`.
    [[nodiscard]] bool start_host(u16 local_port, const NetplayConfig& cfg);

    /// Starts connecting as P2 (Guest) to `remote`.
    [[nodiscard]] bool start_connect(const NetAddress& remote, u16 local_port, const NetplayConfig& cfg);

    /// Starts a P2P session using an already-bound socket (e.g. after Lobby UDP Hole Punching).
    [[nodiscard]] bool start_punched(
        UdpSocket&& bound_sock,
        const NetAddress& remote,
        bool is_host,
        const NetplayConfig& cfg);

    /// Sends Disconnect packet and shuts down the session cleanly.
    void stop(u8 reason = 0u);

    /// Polls incoming UDP packets (non-blocking) and advances handshake / keepalive.
    void poll(u64 now_ms);

    /// Advances one simulation frame using `RollbackManager` when `state == Running`.
    /// Returns true if a frame was simulated; false if still handshaking or stalled at max rollback depth.
    [[nodiscard]] bool advance_frame(
        u64 now_ms,
        u16 local_input_bits,
        const RollbackManager::StepCallback& step_fn,
        const RollbackManager::SaveCallback& save_fn,
        const RollbackManager::LoadCallback& load_fn);

    /// True while a frame is being resimulated during rollback (suppress duplicate host SFX).
    [[nodiscard]] bool is_resimulating() const noexcept { return in_resimulation_; }

    /// Suggested pacing adjustment in microseconds (+slow down, -speed up) for peer time-sync.
    [[nodiscard]] i32 pacing_adjust_us() const noexcept;

    [[nodiscard]] bool is_active() const noexcept { return state_ != NetplayState::Inactive; }
    [[nodiscard]] bool is_running() const noexcept { return state_ == NetplayState::Running; }
    [[nodiscard]] bool is_ended() const noexcept {
        return state_ == NetplayState::Disconnected || state_ == NetplayState::Error;
    }
    [[nodiscard]] bool is_host() const noexcept { return is_host_; }
    [[nodiscard]] u16 local_port() const noexcept { return sock_.local_port(); }
    [[nodiscard]] NetplayStats stats() const;

private:
    static constexpr std::size_t kHistorySize = 128u;
    static constexpr std::size_t kCrcHistorySize = 32u;
    static constexpr u64 kMaxRollbackWindow = 8u;

    struct PendingRemoteInput {
        u64 frame = 0u;
        u16 bits = 0u;
    };

    struct CrcRecord {
        u64 frame = 0u;
        u32 crc32 = 0u;
        bool valid = false;
    };

    void reset_runtime_state(bool is_host, const NetplayConfig& cfg);
    void send_packet(const NetPacket& pkt, u64 now_ms);
    void send_handshake(NetPacketType type, u64 now_ms);
    void send_local_inputs(u64 latest_sent_frame, u64 now_ms);
    void handle_packet(const NetPacket& pkt, const NetAddress& src, u64 now_ms);
    void record_local_crc(u64 frame, u32 crc32) noexcept;
    void verify_remote_crc(u64 frame, u32 remote_crc32) noexcept;

    UdpSocket sock_;
    NetAddress peer_addr_;
    NetplayConfig cfg_;
    NetplayState state_ = NetplayState::Inactive;
    bool is_host_ = false;
    bool using_relay_ = false;
    u64 handshake_start_ms_ = 0u;
    u32 session_id_ = 0u;

    RollbackManager rollback_;
    bool in_resimulation_ = false;
    std::vector<PendingRemoteInput> pending_remote_inputs_;

    u64 current_frame_ = 0u;
    u64 highest_local_scheduled_frame_ = 0u;
    u64 highest_remote_frame_ = 0u;
    bool has_remote_frame_ = false;
    u64 last_rx_ms_ = 0u;
    u64 last_handshake_tx_ms_ = 0u;
    u64 last_ping_tx_ms_ = 0u;

    u32 rtt_ms_ = 0u;
    u64 rtt_sum_ms_ = 0u;
    u32 rtt_samples_ = 0u;
    u32 last_rb_frames_ = 0u;
    bool desync_detected_ = false;
    u32 desync_count_ = 0u;
    u64 desync_frame_ = 0u;
    u64 latest_local_crc_frame_ = 0u;
    u32 latest_local_crc32_ = 0u;

    std::string remote_nick_;
    std::string remote_country_;
    u64 remote_player_id_ = 0u;
    std::string status_text_;

    std::array<u16, kHistorySize> local_input_ring_{};
    std::array<u64, kHistorySize> local_frame_ring_{};
    std::array<bool, kHistorySize> local_valid_ring_{};

    std::array<CrcRecord, kCrcHistorySize> local_crc_ring_{};
    std::array<CrcRecord, kCrcHistorySize> remote_crc_ring_{};
};

} // namespace xmvsf::net
