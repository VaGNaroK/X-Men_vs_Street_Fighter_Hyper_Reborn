#include "xmvsf/net/udp_transport.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace xmvsf::net {

namespace {

inline void put_be16(u8* p, u16 v) noexcept {
    p[0] = static_cast<u8>((v >> 8u) & 0xFFu);
    p[1] = static_cast<u8>(v & 0xFFu);
}

inline void put_be32(u8* p, u32 v) noexcept {
    p[0] = static_cast<u8>((v >> 24u) & 0xFFu);
    p[1] = static_cast<u8>((v >> 16u) & 0xFFu);
    p[2] = static_cast<u8>((v >> 8u) & 0xFFu);
    p[3] = static_cast<u8>(v & 0xFFu);
}

inline void put_be64(u8* p, u64 v) noexcept {
    put_be32(p, static_cast<u32>((v >> 32u) & 0xFFFFFFFFu));
    put_be32(p + 4, static_cast<u32>(v & 0xFFFFFFFFu));
}

[[nodiscard]] inline u16 get_be16(const u8* p) noexcept {
    return static_cast<u16>((static_cast<u16>(p[0]) << 8u) | static_cast<u16>(p[1]));
}

[[nodiscard]] inline u32 get_be32(const u8* p) noexcept {
    return (static_cast<u32>(p[0]) << 24u) |
           (static_cast<u32>(p[1]) << 16u) |
           (static_cast<u32>(p[2]) << 8u) |
           static_cast<u32>(p[3]);
}

[[nodiscard]] inline u64 get_be64(const u8* p) noexcept {
    return (static_cast<u64>(get_be32(p)) << 32u) | static_cast<u64>(get_be32(p + 4));
}

[[nodiscard]] u32 fnv1a_step(u32 h, u32 val) noexcept {
    for (int i = 0; i < 4; ++i) {
        h ^= (val >> (i * 8)) & 0xFFu;
        h *= 16777619u;
    }
    return h;
}

} // namespace

std::optional<NetAddress> parse_net_address(std::string_view text) {
    const std::size_t colon = text.rfind(':');
    if (colon == std::string_view::npos || colon == 0u || colon + 1u >= text.size()) {
        return std::nullopt;
    }
    const std::string_view host = text.substr(0u, colon);
    const std::string_view port_sv = text.substr(colon + 1u);
    u32 port_val = 0u;
    for (char ch : port_sv) {
        if (ch < '0' || ch > '9') return std::nullopt;
        port_val = port_val * 10u + static_cast<u32>(ch - '0');
        if (port_val > 65535u) return std::nullopt;
    }
    if (port_val == 0u) return std::nullopt;

    std::string ip_str(host);
    if (ip_str == "localhost") {
        ip_str = "127.0.0.1";
    } else {
        // Resolve domain names (e.g. mylobby.ddns.net) to IPv4 via getaddrinfo
        in_addr test_addr{};
        if (::inet_pton(AF_INET, ip_str.c_str(), &test_addr) != 1) {
            addrinfo hints{};
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_DGRAM;
            addrinfo* res = nullptr;
            if (::getaddrinfo(ip_str.c_str(), nullptr, &hints, &res) == 0 && res != nullptr) {
                char resolved[INET_ADDRSTRLEN]{};
                const auto* sin = reinterpret_cast<const sockaddr_in*>(res->ai_addr);
                if (::inet_ntop(AF_INET, &sin->sin_addr, resolved, sizeof(resolved)) != nullptr) {
                    ip_str = resolved;
                }
                ::freeaddrinfo(res);
            } else {
                if (res != nullptr) ::freeaddrinfo(res);
                return std::nullopt;
            }
        }
    }
    return NetAddress{std::move(ip_str), static_cast<u16>(port_val)};
}

std::size_t encode_net_packet(const NetPacket& pkt, std::span<u8> out) noexcept {
    // Common header: magic(4) + version(1) + type(1) + session_id(4) = 10 bytes
    constexpr std::size_t kHdrSize = 10u;
    if (out.size() < kHdrSize) return 0u;

    put_be32(out.data() + 0u, kNetPacketMagic);
    out[4u] = kNetProtoVersion;
    out[5u] = static_cast<u8>(pkt.type);
    put_be32(out.data() + 6u, pkt.session_id);

    std::size_t pos = kHdrSize;
    switch (pkt.type) {
        case NetPacketType::HandshakeReq:
        case NetPacketType::HandshakeAck: {
            // rom_crc32(4) + rules_hash(4) + input_delay(1) + role_hint(1) + player_id(8) + nick(16) + country(4) = 38 bytes
            if (out.size() < pos + 38u) return 0u;
            put_be32(out.data() + pos, pkt.handshake.rom_crc32); pos += 4u;
            put_be32(out.data() + pos, pkt.handshake.rules_hash); pos += 4u;
            out[pos++] = pkt.handshake.input_delay;
            out[pos++] = pkt.handshake.role_hint;
            put_be64(out.data() + pos, pkt.handshake.player_id); pos += 8u;
            std::memcpy(out.data() + pos, pkt.handshake.nickname.data(), 16u); pos += 16u;
            std::memcpy(out.data() + pos, pkt.handshake.country.data(), 4u); pos += 4u;
            return pos;
        }
        case NetPacketType::InputFrame: {
            const u8 cnt = std::min<u8>(pkt.input.input_count, static_cast<u8>(kMaxRedundantInputs));
            const std::size_t body = 21u + static_cast<std::size_t>(cnt) * 2u;
            if (out.size() < pos + body) return 0u;
            put_be32(out.data() + pos, pkt.input.latest_frame); pos += 4u;
            put_be32(out.data() + pos, pkt.input.ack_frame); pos += 4u;
            put_be32(out.data() + pos, pkt.input.send_time_ms); pos += 4u;
            put_be32(out.data() + pos, pkt.input.crc_frame); pos += 4u;
            put_be32(out.data() + pos, pkt.input.state_crc32); pos += 4u;
            out[pos++] = cnt;
            for (u8 i = 0u; i < cnt; ++i) {
                put_be16(out.data() + pos, pkt.input.inputs[i]);
                pos += 2u;
            }
            return pos;
        }
        case NetPacketType::Ping:
        case NetPacketType::Pong: {
            if (out.size() < pos + 4u) return 0u;
            put_be32(out.data() + pos, pkt.ping_time_ms);
            pos += 4u;
            return pos;
        }
        case NetPacketType::Disconnect: {
            if (out.size() < pos + 1u) return 0u;
            out[pos++] = pkt.disconnect_reason;
            return pos;
        }
        case NetPacketType::Punch:
            return pos;
    }
    return 0u;
}

bool decode_net_packet(std::span<const u8> data, NetPacket& out_pkt) noexcept {
    constexpr std::size_t kHdrSize = 10u;
    if (data.size() < kHdrSize) return false;
    if (get_be32(data.data()) != kNetPacketMagic) return false;
    if (data[4u] != kNetProtoVersion) return false;

    out_pkt = NetPacket{};
    out_pkt.type = static_cast<NetPacketType>(data[5u]);
    out_pkt.session_id = get_be32(data.data() + 6u);

    std::size_t pos = kHdrSize;
    switch (out_pkt.type) {
        case NetPacketType::HandshakeReq:
        case NetPacketType::HandshakeAck: {
            if (data.size() < pos + 38u) return false;
            out_pkt.handshake.rom_crc32   = get_be32(data.data() + pos); pos += 4u;
            out_pkt.handshake.rules_hash  = get_be32(data.data() + pos); pos += 4u;
            out_pkt.handshake.input_delay = data[pos++];
            out_pkt.handshake.role_hint   = data[pos++];
            out_pkt.handshake.player_id   = get_be64(data.data() + pos); pos += 8u;
            std::memcpy(out_pkt.handshake.nickname.data(), data.data() + pos, 16u); pos += 16u;
            out_pkt.handshake.nickname[15u] = '\0';
            std::memcpy(out_pkt.handshake.country.data(), data.data() + pos, 4u); pos += 4u;
            out_pkt.handshake.country[3u] = '\0';
            return true;
        }
        case NetPacketType::InputFrame: {
            if (data.size() < pos + 21u) return false;
            out_pkt.input.latest_frame = get_be32(data.data() + pos); pos += 4u;
            out_pkt.input.ack_frame    = get_be32(data.data() + pos); pos += 4u;
            out_pkt.input.send_time_ms = get_be32(data.data() + pos); pos += 4u;
            out_pkt.input.crc_frame    = get_be32(data.data() + pos); pos += 4u;
            out_pkt.input.state_crc32  = get_be32(data.data() + pos); pos += 4u;
            const u8 cnt = data[pos++];
            if (cnt > kMaxRedundantInputs || data.size() < pos + static_cast<std::size_t>(cnt) * 2u) {
                return false;
            }
            out_pkt.input.input_count = cnt;
            for (u8 i = 0u; i < cnt; ++i) {
                out_pkt.input.inputs[i] = get_be16(data.data() + pos);
                pos += 2u;
            }
            return true;
        }
        case NetPacketType::Ping:
        case NetPacketType::Pong: {
            if (data.size() < pos + 4u) return false;
            out_pkt.ping_time_ms = get_be32(data.data() + pos);
            return true;
        }
        case NetPacketType::Disconnect: {
            if (data.size() < pos + 1u) return false;
            out_pkt.disconnect_reason = data[pos];
            return true;
        }
        case NetPacketType::Punch:
            return true;
    }
    return false;
}

u32 compute_rules_hash(
    u8 team_mode,
    bool secret_roster,
    bool secret_boost,
    u8 parry_mode,
    u8 air_dash_mode,
    u8 roll_mode,
    u8 combo_breaker_mode,
    u32 patch_hash) noexcept {
    u32 h = 2166136261u;
    const u32 packed = static_cast<u32>(team_mode) |
                       (static_cast<u32>(secret_roster ? 1u : 0u) << 4u) |
                       (static_cast<u32>(secret_boost ? 1u : 0u) << 5u) |
                       (static_cast<u32>(parry_mode) << 8u) |
                       (static_cast<u32>(air_dash_mode) << 12u) |
                       (static_cast<u32>(roll_mode) << 16u) |
                       (static_cast<u32>(combo_breaker_mode) << 20u);
    h = fnv1a_step(h, packed);
    h = fnv1a_step(h, patch_hash);
    return h;
}

u8 recommend_input_delay_for_rtt(u32 rtt_ms) noexcept {
    if (rtt_ms <= 25u)  return 0u; // LAN / same city -> pure 0-frame delay GGPO
    if (rtt_ms <= 55u)  return 1u;
    if (rtt_ms <= 105u) return 2u;
    if (rtt_ms <= 155u) return 3u;
    return 4u;
}

UdpSocket::~UdpSocket() {
    close();
}

UdpSocket::UdpSocket(UdpSocket&& other) noexcept
    : fd_(other.fd_),
      local_port_(other.local_port_),
      sim_one_way_ms_(other.sim_one_way_ms_),
      sim_loss_pct_(other.sim_loss_pct_),
      sim_rng_(other.sim_rng_),
      delayed_queue_(std::move(other.delayed_queue_)) {
    other.fd_ = -1;
    other.local_port_ = 0u;
}

UdpSocket& UdpSocket::operator=(UdpSocket&& other) noexcept {
    if (this != &other) {
        close();
        fd_ = other.fd_;
        local_port_ = other.local_port_;
        sim_one_way_ms_ = other.sim_one_way_ms_;
        sim_loss_pct_ = other.sim_loss_pct_;
        sim_rng_ = other.sim_rng_;
        delayed_queue_ = std::move(other.delayed_queue_);
        other.fd_ = -1;
        other.local_port_ = 0u;
    }
    return *this;
}

bool UdpSocket::bind(u16 port) {
    close();
#ifdef _WIN32
    static bool wsa_init = []() {
        WSADATA wsa{};
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    (void)wsa_init;
    const SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return false;
    u_long nb = 1u;
    if (ioctlsocket(s, FIONBIO, &nb) != 0) {
        closesocket(s);
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        closesocket(s);
        return false;
    }
    int len = sizeof(addr);
    if (getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
        local_port_ = ntohs(addr.sin_port);
    }
    fd_ = static_cast<int>(s);
    return true;
#else
    const int s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return false;

    const int reuse = 1;
    (void)::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    const int flags = ::fcntl(s, F_GETFL, 0);
    if (flags < 0 || ::fcntl(s, F_SETFL, flags | O_NONBLOCK) < 0) {
        ::close(s);
        return false;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(s);
        return false;
    }

    socklen_t len = sizeof(addr);
    if (::getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
        local_port_ = ntohs(addr.sin_port);
    }
    fd_ = s;
    return true;
#endif
}

void UdpSocket::close() noexcept {
    if (fd_ >= 0) {
#ifdef _WIN32
        closesocket(static_cast<SOCKET>(fd_));
#else
        ::close(fd_);
#endif
        fd_ = -1;
    }
    local_port_ = 0u;
    delayed_queue_.clear();
}

void UdpSocket::set_network_sim(u32 rtt_ms, u32 loss_pct, u32 rng_seed) noexcept {
    sim_one_way_ms_ = rtt_ms / 2u;
    sim_loss_pct_ = std::min<u32>(loss_pct, 100u);
    sim_rng_ = (rng_seed != 0u) ? rng_seed : 0x58565346u;
}

bool UdpSocket::send_immediate(const NetAddress& dst, std::span<const u8> data) const noexcept {
    if (fd_ < 0 || !dst.valid() || data.empty() || data.size() > kMaxUdpPayloadBytes) {
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(dst.port);
    if (::inet_pton(AF_INET, dst.ip.c_str(), &addr.sin_addr) != 1) {
        return false;
    }
#ifdef _WIN32
    const int sent = ::sendto(
        static_cast<SOCKET>(fd_),
        reinterpret_cast<const char*>(data.data()),
        static_cast<int>(data.size()),
        0,
        reinterpret_cast<const sockaddr*>(&addr),
        sizeof(addr));
    return sent == static_cast<int>(data.size());
#else
    const ssize_t sent = ::sendto(
        fd_,
        data.data(),
        data.size(),
        0,
        reinterpret_cast<const sockaddr*>(&addr),
        sizeof(addr));
    return sent == static_cast<ssize_t>(data.size());
#endif
}

bool UdpSocket::send_to(const NetAddress& dst, std::span<const u8> data, u64 now_ms) {
    if (fd_ < 0 || !dst.valid() || data.empty()) return false;

    if (sim_loss_pct_ > 0u) {
        // Deterministic xorshift32 for reproducible packet-loss simulation
        sim_rng_ ^= sim_rng_ << 13u;
        sim_rng_ ^= sim_rng_ >> 17u;
        sim_rng_ ^= sim_rng_ << 5u;
        if ((sim_rng_ % 100u) < sim_loss_pct_) {
            return true; // Intentionally dropped
        }
    }

    if (sim_one_way_ms_ > 0u) {
        const u64 t = (now_ms != 0u) ? now_ms : monotonic_time_ms();
        DelayedPacket dp;
        dp.deliver_at_ms = t + sim_one_way_ms_;
        dp.dst = dst;
        dp.bytes.assign(data.begin(), data.end());
        delayed_queue_.push_back(std::move(dp));
        return true;
    }

    return send_immediate(dst, data);
}

void UdpSocket::flush_delayed(u64 now_ms) {
    if (delayed_queue_.empty()) return;
    const u64 t = (now_ms != 0u) ? now_ms : monotonic_time_ms();
    std::size_t write_idx = 0u;
    for (std::size_t i = 0u; i < delayed_queue_.size(); ++i) {
        if (delayed_queue_[i].deliver_at_ms <= t) {
            (void)send_immediate(delayed_queue_[i].dst, delayed_queue_[i].bytes);
        } else {
            if (write_idx != i) {
                delayed_queue_[write_idx] = std::move(delayed_queue_[i]);
            }
            ++write_idx;
        }
    }
    delayed_queue_.resize(write_idx);
}

std::size_t UdpSocket::recv_from(std::span<u8> buf, NetAddress& out_src) {
    if (fd_ < 0 || buf.empty()) return 0u;
    sockaddr_in src{};
#ifdef _WIN32
    int slen = sizeof(src);
    const int n = ::recvfrom(
        static_cast<SOCKET>(fd_),
        reinterpret_cast<char*>(buf.data()),
        static_cast<int>(buf.size()),
        0,
        reinterpret_cast<sockaddr*>(&src),
        &slen);
    if (n <= 0) return 0u;
#else
    socklen_t slen = sizeof(src);
    const ssize_t n = ::recvfrom(
        fd_,
        buf.data(),
        buf.size(),
        0,
        reinterpret_cast<sockaddr*>(&src),
        &slen);
    if (n <= 0) return 0u;
#endif
    char ip_buf[INET_ADDRSTRLEN]{};
    if (::inet_ntop(AF_INET, &src.sin_addr, ip_buf, sizeof(ip_buf)) == nullptr) {
        return 0u;
    }
    out_src.ip = ip_buf;
    out_src.port = ntohs(src.sin_port);
    return static_cast<std::size_t>(n);
}

u64 monotonic_time_ms() noexcept {
    using namespace std::chrono;
    return static_cast<u64>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

} // namespace xmvsf::net
