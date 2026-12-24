#pragma once

#include "xmvsf/core/types.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace xmvsf::net {

/// IPv4 UDP endpoint.
struct NetAddress {
    std::string ip;
    u16 port = 0;

    [[nodiscard]] bool valid() const noexcept { return !ip.empty() && port != 0u; }
    [[nodiscard]] bool operator==(const NetAddress&) const noexcept = default;
    [[nodiscard]] std::string to_string() const { return ip + ":" + std::to_string(port); }
};

/// Parses `"host:port"` (e.g. `"127.0.0.1:7000"`) into a `NetAddress`.
[[nodiscard]] std::optional<NetAddress> parse_net_address(std::string_view text);

/// Wire protocol constants for XMVSF UDP Rollback Netplay (Spec 005).
inline constexpr u32 kNetPacketMagic   = 0x58564E50u; // 'XVNP'
inline constexpr u8  kNetProtoVersion  = 1u;
inline constexpr std::size_t kMaxRedundantInputs = 8u;
inline constexpr std::size_t kMaxUdpPayloadBytes = 1200u;

enum class NetPacketType : u8 {
    HandshakeReq = 1,
    HandshakeAck = 2,
    InputFrame   = 3,
    Ping         = 4,
    Pong         = 5,
    Disconnect   = 6,
    Punch        = 7,
};

/// Compact rule-sync & identity payload exchanged during HandshakeReq / HandshakeAck.
struct HandshakePayload {
    u32 rom_crc32    = 0u;
    u32 rules_hash   = 0u;
    u8  input_delay  = 2u;
    u8  role_hint    = 0u; // 0 = P1 (Host), 1 = P2 (Guest)
    u64 player_id    = 0u;
    std::array<char, 16> nickname{}; // Null-terminated ASCII (max 14 chars)
    std::array<char, 4>  country{};  // 2-letter ISO code + '\0' (e.g. "BR")
};

/// Redundant input datagram carrying up to 8 frames of 16-bit CPS-2 input masks
/// plus periodic FullMachineState CRC-32 for instant desync detection.
struct InputPacketPayload {
    u32 latest_frame = 0u; // Frame number of inputs[0]; inputs[i] is latest_frame - i
    u32 ack_frame    = 0u; // Highest contiguous frame received from peer
    u32 send_time_ms = 0u; // Sender monotonic clock (low 32 bits) for RTT
    u32 crc_frame    = 0u; // Frame corresponding to state_crc32 (0 = none)
    u32 state_crc32  = 0u;
    u8  input_count  = 0u; // 1..kMaxRedundantInputs
    std::array<u16, kMaxRedundantInputs> inputs{};
};

/// Decoded netplay datagram.
struct NetPacket {
    NetPacketType type = NetPacketType::Ping;
    u32 session_id     = 0u;
    HandshakePayload handshake{};
    InputPacketPayload input{};
    u32 ping_time_ms = 0u;
    u8  disconnect_reason = 0u;
};

/// Serializes `pkt` into big-endian wire bytes (returns byte count, 0 on error).
[[nodiscard]] std::size_t encode_net_packet(const NetPacket& pkt, std::span<u8> out) noexcept;

/// Parses big-endian wire bytes into `out_pkt` (returns false if malformed / bad magic).
[[nodiscard]] bool decode_net_packet(std::span<const u8> data, NetPacket& out_pkt) noexcept;

/// Computes a deterministic 32-bit hash of the match rules so both peers agree 100%.
[[nodiscard]] u32 compute_rules_hash(
    u8 team_mode,
    bool secret_roster,
    bool secret_boost,
    u8 parry_mode,
    u8 air_dash_mode,
    u8 roll_mode,
    u8 combo_breaker_mode,
    u32 patch_hash) noexcept;

/// Recommends an optimal GGPO input delay (0..4 frames) for a measured round-trip time (ms).
[[nodiscard]] u8 recommend_input_delay_for_rtt(u32 rtt_ms) noexcept;

/// Helper to copy a string_view into a fixed null-terminated char array.
template <std::size_t N>
void copy_fixed_ascii(std::array<char, N>& dst, std::string_view src) noexcept {
    dst.fill('\0');
    const std::size_t lim = (N > 0u) ? (N - 1u) : 0u;
    const std::size_t n = (src.size() < lim) ? src.size() : lim;
    for (std::size_t i = 0u; i < n; ++i) {
        dst[i] = src[i];
    }
}

/// Non-blocking IPv4 UDP socket with optional artificial RTT & packet-loss simulator
/// for deterministic localhost loopback stress testing.
class UdpSocket {
public:
    UdpSocket() = default;
    ~UdpSocket();

    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;
    UdpSocket(UdpSocket&& other) noexcept;
    UdpSocket& operator=(UdpSocket&& other) noexcept;

    /// Binds an IPv4 non-blocking UDP socket to `port` (`0` = OS-assigned ephemeral port).
    [[nodiscard]] bool bind(u16 port = 0u);
    void close() noexcept;

    [[nodiscard]] bool is_open() const noexcept { return fd_ >= 0; }
    [[nodiscard]] u16 local_port() const noexcept { return local_port_; }

    /// Configures artificial one-way delay (`rtt_ms / 2`) and drop rate (`0..100`) for testing.
    void set_network_sim(u32 rtt_ms, u32 loss_pct, u32 rng_seed = 0x58565346u) noexcept;

    /// Sends raw bytes to `dst` (or enqueues them if artificial latency is enabled).
    [[nodiscard]] bool send_to(const NetAddress& dst, std::span<const u8> data, u64 now_ms = 0u);

    /// Flushes any delayed packets whose delivery timestamp `<= now_ms`.
    void flush_delayed(u64 now_ms);

    /// Non-blocking receive. Returns number of bytes received (0 if EWOULDBLOCK / nothing ready).
    [[nodiscard]] std::size_t recv_from(std::span<u8> buf, NetAddress& out_src);

private:
    struct DelayedPacket {
        u64 deliver_at_ms = 0u;
        NetAddress dst;
        std::vector<u8> bytes;
    };

    [[nodiscard]] bool send_immediate(const NetAddress& dst, std::span<const u8> data) const noexcept;

    int fd_ = -1;
    u16 local_port_ = 0u;
    u32 sim_one_way_ms_ = 0u;
    u32 sim_loss_pct_ = 0u;
    u32 sim_rng_ = 0x58565346u;
    std::vector<DelayedPacket> delayed_queue_;
};

/// Monotonic millisecond clock helper.
[[nodiscard]] u64 monotonic_time_ms() noexcept;

} // namespace xmvsf::net
