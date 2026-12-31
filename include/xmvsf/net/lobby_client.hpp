#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/net/player_identity.hpp"
#include "xmvsf/net/udp_transport.hpp"

#include <array>
#include <filesystem>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace xmvsf::net {

enum class LobbyPlayerStatus : u8 {
    Free     = 0,
    Arcade   = 1,
    InMatch  = 2,
};

struct LobbyPlayerInfo {
    std::string pid_hex;
    std::string nickname;
    std::string country;
    u8 team_mode = 1u;   // 0 = 2v2, 1 = 3v3
    bool accept_challenges = true;
    LobbyPlayerStatus status = LobbyPlayerStatus::Free;
    u32 match_id = 0u;
    u32 ping_ms = 0u;
};

struct QuickChatEntry {
    std::string nick;
    std::string country;
    u8 phrase_id = 0u;
    u64 received_at_ms = 0u;
};

struct SpectatorMatchInfo {
    u32 match_id = 0u;
    std::string p1_nick;
    std::string p1_country;
    std::string p2_nick;
    std::string p2_country;
    u8 team_mode = 1u;
};

struct SpectatorSyncEvent {
    u32 match_id = 0u;
    u32 spectator_count = 0u;
    bool need_snapshot = false;
};

struct SpectatorNackEvent {
    u32 match_id = 0u;
    u32 snap_frame = 0u;
    std::vector<u16> chunks;
};

struct IncomingChallenge {
    std::string from_pid_hex;
    std::string from_nick;
    std::string from_country;
    u8 team_mode = 1u;
    u8 input_delay = 2u;
    u64 expires_at_ms = 0u;
};

struct LobbyMatchStart {
    bool is_host = false; // role == 0 -> Host (P1), role == 1 -> Guest (P2)
    u32 match_id = 0u;    // Relay room ID on `relay_addr` for CGNAT fallback
    NetAddress peer_addr;
    NetAddress relay_addr;
    std::string peer_pid_hex;
    std::string peer_nick;
    std::string peer_country;
    u8 input_delay = 2u;
};

/// Non-blocking UDP client for `tools/xmvsf_lobby_server.py`.
///
/// Handles:
/// - Identity registration & exclusive Nickname -> player_id reservation
/// - Periodic presence heartbeat & live player list with country flags
/// - Sending challenges & receiving Arcade "Here Comes a New Challenger!" alerts
/// - UDP Hole Punching handoff into `NetplaySession`
class LobbyClient {
public:
    static constexpr u64 kChallengeTimeoutMs = 10000u;
    static constexpr std::size_t kQuickChatCount = 6u;
    static constexpr std::array<const char*, kQuickChatCount> kQuickChatPhrases = {{
        "GGS!",
        "ONE MORE!",
        "WAIT 1 MIN",
        "NICE COMBO!",
        "BRB / AFK",
        "LETS PLAY!",
    }};

    LobbyClient() = default;

    /// Connects (binds ephemeral UDP socket) and registers `identity` with `server_addr`.
    [[nodiscard]] bool connect(
        const NetAddress& server_addr,
        const PlayerIdentity& identity,
        u8 team_mode,
        bool accept_challenges,
        LobbyPlayerStatus status,
        u16 p2p_port = 0u);

    void disconnect() noexcept;

    /// Updates local presence metadata (sent on next heartbeat).
    void set_presence(u8 team_mode, bool accept_challenges, LobbyPlayerStatus status, u16 p2p_port = 0u) noexcept;

    /// Re-registers if the user changed nickname or country.
    void update_identity(const PlayerIdentity& identity);

    /// Polls incoming UDP messages and sends periodic heartbeats (non-blocking).
    void poll(u64 now_ms);

    /// Sends a challenge to `target_pid_hex` with requested `input_delay`.
    void send_challenge(const std::string& target_pid_hex, u8 input_delay, u64 now_ms);

    /// Accepts the currently pending incoming challenge.
    void accept_challenge(u16 local_p2p_port, u64 now_ms);

    /// Declines the currently pending incoming challenge.
    void decline_challenge(u64 now_ms);

    // Spec 027: Quick Chat & Spectator Mode
    void send_quick_chat(u8 phrase_id, u64 now_ms);
    [[nodiscard]] const std::vector<QuickChatEntry>& chat_feed() const noexcept { return chat_feed_; }

    void request_spectate(const std::string& target_pid_hex, u64 now_ms);
    void leave_spectate(u32 match_id, u64 now_ms);
    void send_spec_nack(u32 match_id, u32 snap_frame, const std::vector<u16>& chunks, u64 now_ms);
    void send_raw_binary(std::span<const u8> data, u64 now_ms);

    [[nodiscard]] std::optional<SpectatorMatchInfo> consume_spec_start();
    [[nodiscard]] bool consume_spec_ended() noexcept;
    [[nodiscard]] std::optional<SpectatorSyncEvent> consume_spec_sync();
    [[nodiscard]] std::optional<SpectatorNackEvent> consume_spec_nack();
    [[nodiscard]] std::vector<std::vector<u8>> consume_spec_binary_packets();

    /// Consumes a ready `MATCH_START` event (once) when both peers accepted.
    [[nodiscard]] std::optional<LobbyMatchStart> consume_match_start();

    /// Transfers ownership of the NAT-probed P2P UDP socket for `NetplaySession::start_punched()`.
    [[nodiscard]] UdpSocket take_p2p_socket() noexcept;

    /// Ensures a fresh P2P socket is bound & NAT-probed (called after a P2P match ends).
    void ensure_p2p_socket(u64 now_ms);

    /// Loads persistent blocked `player_id` list from `<path>` (e.g. `extracted/xmvsf_blocked.ini`).
    void load_blocked_list(const std::filesystem::path& path);

    /// True if `pid_hex` is currently blocked from sending Arcade challenges.
    [[nodiscard]] bool is_blocked(const std::string& pid_hex) const noexcept;

    /// Toggles block status for `pid_hex` and persists to disk. Returns true if now blocked.
    bool toggle_block(const std::string& pid_hex, const std::string& nick = {});

    [[nodiscard]] bool is_connected() const noexcept { return sock_.is_open() && server_addr_.valid(); }
    [[nodiscard]] bool is_registered() const noexcept { return registered_; }
    [[nodiscard]] bool nick_in_use_error() const noexcept { return nick_in_use_; }
    [[nodiscard]] const std::string& status_message() const noexcept { return status_msg_; }
    [[nodiscard]] const std::vector<LobbyPlayerInfo>& players() const noexcept { return players_; }
    [[nodiscard]] const std::optional<IncomingChallenge>& incoming_challenge() const noexcept { return incoming_; }
    [[nodiscard]] u16 bound_port() const noexcept { return sock_.local_port(); }
    [[nodiscard]] u16 p2p_local_port() const noexcept { return p2p_sock_.local_port(); }

private:
    void send_json(const std::string& json, u64 now_ms);
    void send_register(u64 now_ms);
    void send_list(u64 now_ms);
    void send_p2p_probe(u64 now_ms);
    void handle_json(const std::string& msg, u64 now_ms);

    UdpSocket sock_;
    UdpSocket p2p_sock_;
    NetAddress server_addr_;
    PlayerIdentity identity_;
    u8 team_mode_ = 1u;
    bool accept_challenges_ = true;
    LobbyPlayerStatus status_ = LobbyPlayerStatus::Free;
    u16 p2p_port_ = 0u;

    bool registered_ = false;
    bool nick_in_use_ = false;
    u64 last_reg_tx_ms_ = 0u;
    u64 last_list_tx_ms_ = 0u;
    u64 last_p2p_probe_ms_ = 0u;
    u32 lobby_rtt_ms_ = 0u;
    std::string status_msg_;

    std::vector<LobbyPlayerInfo> players_;
    std::optional<IncomingChallenge> incoming_;
    std::optional<LobbyMatchStart> match_start_;
    std::vector<QuickChatEntry> chat_feed_;
    std::optional<SpectatorMatchInfo> spec_start_;
    bool spec_ended_ = false;
    std::optional<SpectatorSyncEvent> spec_sync_;
    std::optional<SpectatorNackEvent> spec_nack_;
    std::vector<std::vector<u8>> spec_bin_pkts_;
    std::filesystem::path blocked_path_;
    std::set<std::string> blocked_pids_;
};

} // namespace xmvsf::net
