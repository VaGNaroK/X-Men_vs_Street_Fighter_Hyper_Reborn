#include "xmvsf/net/lobby_client.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace xmvsf::net {

namespace {

[[nodiscard]] std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        if (ch == '"' || ch == '\\') out.push_back('\\');
        out.push_back(ch);
    }
    return out;
}

[[nodiscard]] std::string json_get_str(std::string_view obj, std::string_view key) {
    const std::string pat = "\"" + std::string(key) + "\":\"";
    const std::size_t pos = obj.find(pat);
    if (pos == std::string_view::npos) return {};
    const std::size_t start = pos + pat.size();
    const std::size_t end = obj.find('"', start);
    if (end == std::string_view::npos) return {};
    return std::string(obj.substr(start, end - start));
}

[[nodiscard]] u64 json_get_u64(std::string_view obj, std::string_view key, u64 def = 0u) noexcept {
    const std::string pat = "\"" + std::string(key) + "\":";
    const std::size_t pos = obj.find(pat);
    if (pos == std::string_view::npos) return def;
    std::size_t i = pos + pat.size();
    while (i < obj.size() && (obj[i] == ' ' || obj[i] == '"')) ++i;
    u64 v = 0u;
    bool any = false;
    while (i < obj.size() && obj[i] >= '0' && obj[i] <= '9') {
        v = v * 10u + static_cast<u64>(obj[i] - '0');
        any = true;
        ++i;
    }
    return any ? v : def;
}

} // namespace

bool LobbyClient::connect(
    const NetAddress& server_addr,
    const PlayerIdentity& identity,
    u8 team_mode,
    bool accept_challenges,
    LobbyPlayerStatus status,
    u16 p2p_port) {
    disconnect();
    if (!server_addr.valid() || !sock_.bind(0u)) {
        status_msg_ = "LOBBY SOCKET FAILED";
        return false;
    }
    server_addr_ = server_addr;
    identity_ = identity;
    team_mode_ = team_mode;
    accept_challenges_ = accept_challenges;
    status_ = status;
    (void)p2p_sock_.bind(p2p_port);
    p2p_port_ = p2p_sock_.local_port();
    registered_ = false;
    nick_in_use_ = false;
    last_p2p_probe_ms_ = 0u;
    status_msg_ = "CONNECTING LOBBY...";
    const u64 now = monotonic_time_ms();
    send_register(now);
    send_p2p_probe(now);
    return true;
}

void LobbyClient::disconnect() noexcept {
    sock_.close();
    p2p_sock_.close();
    server_addr_ = NetAddress{};
    registered_ = false;
    nick_in_use_ = false;
    players_.clear();
    incoming_.reset();
    match_start_.reset();
    chat_feed_.clear();
    spec_start_.reset();
    spec_ended_ = false;
    spec_sync_.reset();
    spec_nack_.reset();
    spec_bin_pkts_.clear();
    status_msg_.clear();
}

UdpSocket LobbyClient::take_p2p_socket() noexcept {
    return std::move(p2p_sock_);
}

void LobbyClient::ensure_p2p_socket(u64 now_ms) {
    if (!p2p_sock_.is_open() && is_connected()) {
        if (p2p_sock_.bind(0u)) {
            p2p_port_ = p2p_sock_.local_port();
            send_p2p_probe(now_ms);
        }
    }
}

void LobbyClient::send_p2p_probe(u64 now_ms) {
    if (!p2p_sock_.is_open() || !server_addr_.valid()) return;
    const std::string probe = "{\"t\":\"P2P_PROBE\",\"pid\":\"" + json_escape(identity_.player_id_hex) + "\"}";
    const auto bytes = std::span<const u8>(
        reinterpret_cast<const u8*>(probe.data()), probe.size());
    (void)p2p_sock_.send_to(server_addr_, bytes, now_ms);
    last_p2p_probe_ms_ = now_ms;
}

void LobbyClient::set_presence(u8 team_mode, bool accept_challenges, LobbyPlayerStatus status, u16 p2p_port) noexcept {
    team_mode_ = team_mode;
    accept_challenges_ = accept_challenges;
    status_ = status;
    if (p2p_port != 0u) p2p_port_ = p2p_port;
}

void LobbyClient::update_identity(const PlayerIdentity& identity) {
    identity_ = identity;
    registered_ = false;
    nick_in_use_ = false;
    if (is_connected()) {
        send_register(monotonic_time_ms());
    }
}

void LobbyClient::send_json(const std::string& json, u64 now_ms) {
    if (!sock_.is_open() || !server_addr_.valid()) return;
    const auto bytes = std::span<const u8>(
        reinterpret_cast<const u8*>(json.data()), json.size());
    (void)sock_.send_to(server_addr_, bytes, now_ms);
}

void LobbyClient::send_register(u64 now_ms) {
    std::ostringstream oss;
    oss << "{\"t\":\"REG\""
        << ",\"pid\":\"" << json_escape(identity_.player_id_hex) << "\""
        << ",\"tok\":\"" << json_escape(identity_.auth_token_hex) << "\""
        << ",\"nick\":\"" << json_escape(identity_.nickname) << "\""
        << ",\"cc\":\"" << json_escape(identity_.country) << "\""
        << ",\"mode\":" << static_cast<unsigned>(team_mode_)
        << ",\"accept\":" << (accept_challenges_ ? 1 : 0)
        << ",\"status\":" << static_cast<unsigned>(status_)
        << ",\"p2p_port\":" << static_cast<unsigned>(p2p_port_)
        << "}";
    send_json(oss.str(), now_ms);
    last_reg_tx_ms_ = now_ms;
}

void LobbyClient::send_list(u64 now_ms) {
    std::ostringstream oss;
    oss << "{\"t\":\"LIST\""
        << ",\"pid\":\"" << json_escape(identity_.player_id_hex) << "\""
        << ",\"mode\":" << static_cast<unsigned>(team_mode_)
        << ",\"accept\":" << (accept_challenges_ ? 1 : 0)
        << ",\"status\":" << static_cast<unsigned>(status_)
        << ",\"p2p_port\":" << static_cast<unsigned>(p2p_port_)
        << ",\"ts\":" << static_cast<unsigned long long>(now_ms & 0xFFFFFFFFu)
        << "}";
    send_json(oss.str(), now_ms);
    last_list_tx_ms_ = now_ms;
}

void LobbyClient::send_challenge(const std::string& target_pid_hex, u8 input_delay, u64 now_ms) {
    if (!registered_) return;
    std::ostringstream oss;
    oss << "{\"t\":\"CHAL\""
        << ",\"pid\":\"" << json_escape(identity_.player_id_hex) << "\""
        << ",\"target_pid\":\"" << json_escape(target_pid_hex) << "\""
        << ",\"delay\":" << static_cast<unsigned>(std::min<u8>(input_delay, 6u))
        << "}";
    send_json(oss.str(), now_ms);
    status_msg_ = "CHALLENGE SENT...";
}

void LobbyClient::accept_challenge(u16 local_p2p_port, u64 now_ms) {
    if (!incoming_.has_value()) return;
    p2p_port_ = local_p2p_port;
    std::ostringstream oss;
    oss << "{\"t\":\"ACC\""
        << ",\"pid\":\"" << json_escape(identity_.player_id_hex) << "\""
        << ",\"from_pid\":\"" << json_escape(incoming_->from_pid_hex) << "\""
        << ",\"p2p_port\":" << static_cast<unsigned>(local_p2p_port)
        << "}";
    send_json(oss.str(), now_ms);
    incoming_.reset();
    status_msg_ = "ACCEPTING CHALLENGE...";
}

void LobbyClient::decline_challenge(u64 now_ms) {
    if (!incoming_.has_value()) return;
    std::ostringstream oss;
    oss << "{\"t\":\"DEC\""
        << ",\"pid\":\"" << json_escape(identity_.player_id_hex) << "\""
        << ",\"from_pid\":\"" << json_escape(incoming_->from_pid_hex) << "\""
        << "}";
    send_json(oss.str(), now_ms);
    incoming_.reset();
    status_msg_ = "CHALLENGE DECLINED";
}

void LobbyClient::send_quick_chat(u8 phrase_id, u64 now_ms) {
    if (!registered_ || phrase_id >= kQuickChatCount) return;
    std::ostringstream oss;
    oss << "{\"t\":\"CHAT\""
        << ",\"pid\":\"" << json_escape(identity_.player_id_hex) << "\""
        << ",\"q\":" << static_cast<unsigned>(phrase_id)
        << "}";
    send_json(oss.str(), now_ms);
}

void LobbyClient::request_spectate(const std::string& target_pid_hex, u64 now_ms) {
    if (!registered_ || target_pid_hex.empty()) return;
    std::ostringstream oss;
    oss << "{\"t\":\"SPECTATE\""
        << ",\"pid\":\"" << json_escape(identity_.player_id_hex) << "\""
        << ",\"target_pid\":\"" << json_escape(target_pid_hex) << "\""
        << "}";
    send_json(oss.str(), now_ms);
    status_msg_ = "JOINING SPECTATOR...";
}

void LobbyClient::leave_spectate(u32 match_id, u64 now_ms) {
    if (!is_connected() || match_id == 0u) return;
    std::ostringstream oss;
    oss << "{\"t\":\"SPEC_LEAVE\""
        << ",\"pid\":\"" << json_escape(identity_.player_id_hex) << "\""
        << ",\"mid\":" << static_cast<unsigned>(match_id)
        << "}";
    send_json(oss.str(), now_ms);
}

void LobbyClient::send_spec_nack(
    u32 match_id, u32 snap_frame, const std::vector<u16>& chunks, u64 now_ms) {
    if (!is_connected() || match_id == 0u || chunks.empty()) return;
    std::ostringstream oss;
    oss << "{\"t\":\"SPEC_NACK\",\"pid\":\"" << json_escape(identity_.player_id_hex) << "\""
        << ",\"mid\":" << static_cast<unsigned>(match_id)
        << ",\"snap_frame\":" << static_cast<unsigned>(snap_frame)
        << ",\"chunks\":[";
    for (std::size_t i = 0u; i < chunks.size(); ++i) {
        if (i > 0u) oss << ",";
        oss << static_cast<unsigned>(chunks[i]);
    }
    oss << "]}";
    send_json(oss.str(), now_ms);
}

void LobbyClient::send_raw_binary(std::span<const u8> data, u64 now_ms) {
    if (!sock_.is_open() || !server_addr_.valid() || data.empty()) return;
    (void)sock_.send_to(server_addr_, data, now_ms);
}

std::optional<SpectatorMatchInfo> LobbyClient::consume_spec_start() {
    auto res = std::move(spec_start_);
    spec_start_.reset();
    return res;
}

bool LobbyClient::consume_spec_ended() noexcept {
    const bool v = spec_ended_;
    spec_ended_ = false;
    return v;
}

std::optional<SpectatorSyncEvent> LobbyClient::consume_spec_sync() {
    auto res = std::move(spec_sync_);
    spec_sync_.reset();
    return res;
}

std::optional<SpectatorNackEvent> LobbyClient::consume_spec_nack() {
    auto res = std::move(spec_nack_);
    spec_nack_.reset();
    return res;
}

std::vector<std::vector<u8>> LobbyClient::consume_spec_binary_packets() {
    auto res = std::move(spec_bin_pkts_);
    spec_bin_pkts_.clear();
    return res;
}

void LobbyClient::load_blocked_list(const std::filesystem::path& path) {
    blocked_path_ = path;
    blocked_pids_.clear();
    std::ifstream ifs(path);
    if (!ifs.is_open()) return;
    std::string line;
    while (std::getline(ifs, line)) {
        if (line.empty() || line[0] == '#') continue;
        const std::size_t eq = line.find('=');
        std::string pid = (eq == std::string::npos) ? line : line.substr(0u, eq);
        pid.erase(std::remove_if(pid.begin(), pid.end(), [](unsigned char c) { return std::isspace(c) != 0; }), pid.end());
        for (char& ch : pid) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        if (pid.size() == 16u) {
            blocked_pids_.insert(pid);
        }
    }
}

bool LobbyClient::is_blocked(const std::string& pid_hex) const noexcept {
    return blocked_pids_.find(pid_hex) != blocked_pids_.end();
}

bool LobbyClient::toggle_block(const std::string& pid_hex, const std::string& nick) {
    if (pid_hex.empty()) return false;
    bool now_blocked = false;
    if (auto it = blocked_pids_.find(pid_hex); it != blocked_pids_.end()) {
        blocked_pids_.erase(it);
        now_blocked = false;
        status_msg_ = "UNBLOCKED " + (nick.empty() ? pid_hex.substr(0u, 8u) : nick);
    } else {
        blocked_pids_.insert(pid_hex);
        now_blocked = true;
        status_msg_ = "BLOCKED " + (nick.empty() ? pid_hex.substr(0u, 8u) : nick);
        // Dismiss any active incoming challenge from this newly blocked player
        if (incoming_.has_value() && incoming_->from_pid_hex == pid_hex) {
            decline_challenge(monotonic_time_ms());
        }
    }
    if (!blocked_path_.empty()) {
        std::error_code ec;
        if (blocked_path_.has_parent_path()) {
            std::filesystem::create_directories(blocked_path_.parent_path(), ec);
        }
        if (std::ofstream ofs(blocked_path_, std::ios::trunc); ofs.is_open()) {
            ofs << "# XMVSF: Hyper Reborn - Blocked Online Player IDs (Anti-Spam)\n";
            for (const auto& pid : blocked_pids_) {
                ofs << pid << "\n";
            }
        }
    }
    return now_blocked;
}

std::optional<LobbyMatchStart> LobbyClient::consume_match_start() {
    auto res = std::move(match_start_);
    match_start_.reset();
    return res;
}

void LobbyClient::handle_json(const std::string& msg, u64 now_ms) {
    const std::string type = json_get_str(msg, "t");
    if (type == "OK") {
        registered_ = true;
        nick_in_use_ = false;
        status_msg_ = "ONLINE AS " + identity_.nickname + " [" + identity_.country + "]";
        send_p2p_probe(now_ms);
        send_list(now_ms);
        return;
    }
    if (type == "ERR") {
        const std::string code = json_get_str(msg, "code");
        if (code == "NICK_IN_USE") {
            registered_ = false;
            nick_in_use_ = true;
            status_msg_ = "NICKNAME IN USE! CHANGE NICK";
        } else if (code == "DEMO_BOT") {
            status_msg_ = "DEMO BOT (PREVIEW ONLY)";
        } else if (code == "TARGET_BUSY") {
            status_msg_ = "PLAYER BUSY / NOT ACCEPTING";
        } else {
            status_msg_ = "LOBBY ERR: " + code;
        }
        return;
    }
    if (type == "PLAYERS") {
        const u32 sent_ts = static_cast<u32>(json_get_u64(msg, "ts", 0u));
        if (sent_ts != 0u) {
            const u32 rtt = static_cast<u32>(now_ms & 0xFFFFFFFFu) - sent_ts;
            if (rtt < 5000u) lobby_rtt_ms_ = rtt;
        }
        players_.clear();
        const std::size_t lb = msg.find("\"list\":[");
        if (lb == std::string::npos) return;
        std::size_t cur = lb + 8u;
        while (cur < msg.size()) {
            const std::size_t ob = msg.find('{', cur);
            if (ob == std::string::npos) break;
            const std::size_t oe = msg.find('}', ob);
            if (oe == std::string::npos) break;
            const std::string_view item(msg.data() + ob, oe - ob + 1u);
            LobbyPlayerInfo info;
            info.pid_hex = json_get_str(item, "pid");
            info.nickname = json_get_str(item, "nick");
            info.country = json_get_str(item, "cc");
            info.team_mode = static_cast<u8>(json_get_u64(item, "mode", 1u));
            info.accept_challenges = (json_get_u64(item, "accept", 1u) != 0u);
            info.status = static_cast<LobbyPlayerStatus>(json_get_u64(item, "status", 0u));
            info.match_id = static_cast<u32>(json_get_u64(item, "mid", 0u));
            const u32 p = static_cast<u32>(json_get_u64(item, "ping", 0u));
            info.ping_ms = (p > 0u) ? p : std::max<u32>(1u, lobby_rtt_ms_);
            if (!info.pid_hex.empty() && !info.nickname.empty()) {
                players_.push_back(std::move(info));
            }
            cur = oe + 1u;
        }
        return;
    }
    if (type == "INCOMING") {
        const std::string from_pid = json_get_str(msg, "from_pid");
        if (is_blocked(from_pid)) {
            // Silently decline challenges from blocked player_ids without showing banner!
            std::ostringstream oss;
            oss << "{\"t\":\"DEC\""
                << ",\"pid\":\"" << json_escape(identity_.player_id_hex) << "\""
                << ",\"from_pid\":\"" << json_escape(from_pid) << "\""
                << "}";
            send_json(oss.str(), now_ms);
            return;
        }
        IncomingChallenge ic;
        ic.from_pid_hex = from_pid;
        ic.from_nick = json_get_str(msg, "from_nick");
        ic.from_country = json_get_str(msg, "from_cc");
        ic.team_mode = static_cast<u8>(json_get_u64(msg, "mode", 1u));
        ic.input_delay = static_cast<u8>(json_get_u64(msg, "delay", 2u));
        ic.expires_at_ms = now_ms + kChallengeTimeoutMs;
        incoming_ = std::move(ic);
        return;
    }
    if (type == "CHAL_SENT") {
        status_msg_ = "CHALLENGED " + json_get_str(msg, "target_nick") + "...";
        return;
    }
    if (type == "CHAL_DECLINED") {
        status_msg_ = json_get_str(msg, "by_nick") + " DECLINED";
        return;
    }
    if (type == "MATCH_START") {
        LobbyMatchStart ms;
        ms.is_host = (json_get_u64(msg, "role", 1u) == 0u);
        ms.match_id = static_cast<u32>(json_get_u64(msg, "match_id", 0u));
        ms.peer_addr.ip = json_get_str(msg, "peer_ip");
        ms.peer_addr.port = static_cast<u16>(json_get_u64(msg, "peer_port", 0u));
        ms.relay_addr = server_addr_;
        ms.peer_pid_hex = json_get_str(msg, "peer_pid");
        ms.peer_nick = json_get_str(msg, "peer_nick");
        ms.peer_country = json_get_str(msg, "peer_cc");
        ms.input_delay = static_cast<u8>(json_get_u64(msg, "delay", 2u));
        if (ms.peer_addr.valid()) {
            match_start_ = std::move(ms);
            status_msg_ = "MATCH STARTING!";
        }
        return;
    }
    if (type == "CHAT") {
        QuickChatEntry e;
        e.nick = json_get_str(msg, "nick");
        e.country = json_get_str(msg, "cc");
        e.phrase_id = static_cast<u8>(json_get_u64(msg, "q", 0u));
        e.received_at_ms = now_ms;
        if (!e.nick.empty() && e.phrase_id < kQuickChatCount) {
            chat_feed_.push_back(std::move(e));
            if (chat_feed_.size() > 3u) chat_feed_.erase(chat_feed_.begin());
        }
        return;
    }
    if (type == "SPEC_START") {
        SpectatorMatchInfo si;
        si.match_id = static_cast<u32>(json_get_u64(msg, "mid", 0u));
        si.p1_nick = json_get_str(msg, "p1_nick");
        si.p1_country = json_get_str(msg, "p1_cc");
        si.p2_nick = json_get_str(msg, "p2_nick");
        si.p2_country = json_get_str(msg, "p2_cc");
        si.team_mode = static_cast<u8>(json_get_u64(msg, "mode", 1u));
        if (si.match_id != 0u) {
            spec_start_ = std::move(si);
            spec_ended_ = false;
            status_msg_ = "SPECTATING MATCH...";
        }
        return;
    }
    if (type == "SPEC_END") {
        spec_ended_ = true;
        status_msg_ = "MATCH ENDED";
        return;
    }
    if (type == "SPEC_SYNC") {
        SpectatorSyncEvent ev;
        ev.match_id = static_cast<u32>(json_get_u64(msg, "mid", 0u));
        ev.spectator_count = static_cast<u32>(json_get_u64(msg, "count", 0u));
        ev.need_snapshot = (json_get_u64(msg, "need_snap", 0u) != 0u);
        spec_sync_ = ev;
        return;
    }
    if (type == "SPEC_NACK") {
        SpectatorNackEvent ev;
        ev.match_id = static_cast<u32>(json_get_u64(msg, "mid", 0u));
        ev.snap_frame = static_cast<u32>(json_get_u64(msg, "snap_frame", 0u));
        const std::size_t lb = msg.find("\"chunks\":[");
        if (lb != std::string::npos) {
            std::size_t cur = lb + 10u;
            while (cur < msg.size() && msg[cur] != ']') {
                while (cur < msg.size() && (msg[cur] == ' ' || msg[cur] == ',')) ++cur;
                if (cur >= msg.size() || msg[cur] == ']') break;
                u32 v = 0u;
                bool any = false;
                while (cur < msg.size() && msg[cur] >= '0' && msg[cur] <= '9') {
                    v = v * 10u + static_cast<u32>(msg[cur] - '0');
                    any = true;
                    ++cur;
                }
                if (any && v < 4096u) ev.chunks.push_back(static_cast<u16>(v));
            }
        }
        if (ev.match_id != 0u && !ev.chunks.empty()) spec_nack_ = std::move(ev);
    }
}

void LobbyClient::poll(u64 now_ms) {
    if (!sock_.is_open()) return;
    sock_.flush_delayed(now_ms);

    std::array<u8, 1400> buf{};
    NetAddress src;
    for (int guard = 0; guard < 64; ++guard) {
        const std::size_t n = sock_.recv_from(buf, src);
        if (n == 0u) break;
        if (n >= 12u && buf[0] == 'X' && buf[1] == 'V' && buf[2] == 'S' &&
            (buf[3] == 'P' || buf[3] == 'S')) {
            spec_bin_pkts_.emplace_back(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(n));
            continue;
        }
        std::string msg(reinterpret_cast<const char*>(buf.data()), n);
        handle_json(msg, now_ms);
    }
    // Expire Quick Chat entries after 20 seconds
    chat_feed_.erase(
        std::remove_if(chat_feed_.begin(), chat_feed_.end(),
                       [now_ms](const QuickChatEntry& e) { return now_ms > e.received_at_ms + 20000u; }),
        chat_feed_.end());

    // Drain any P2P_OK replies on the NAT-probed P2P socket
    if (p2p_sock_.is_open()) {
        for (int guard = 0; guard < 8; ++guard) {
            if (p2p_sock_.recv_from(buf, src) == 0u) break;
        }
        if (registered_ && (now_ms - last_p2p_probe_ms_) >= 15000u) {
            send_p2p_probe(now_ms);
        }
    }

    if (incoming_.has_value() && now_ms >= incoming_->expires_at_ms) {
        decline_challenge(now_ms);
    }

    if (!registered_ && !nick_in_use_ && (now_ms - last_reg_tx_ms_) >= 2000u) {
        send_register(now_ms);
    } else if (registered_ && (now_ms - last_list_tx_ms_) >= 2000u) {
        send_list(now_ms);
    }
}

} // namespace xmvsf::net
