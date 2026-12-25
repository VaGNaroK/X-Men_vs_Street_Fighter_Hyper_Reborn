#include "xmvsf/net/netplay_session.hpp"

#include <algorithm>
#include <cstring>

namespace xmvsf::net {

void NetplaySession::reset_runtime_state(bool is_host, const NetplayConfig& cfg) {
    cfg_ = cfg;
    cfg_.input_delay = std::min<u8>(cfg_.input_delay, 6u);
    is_host_ = is_host;
    using_relay_ = false;
    handshake_start_ms_ = monotonic_time_ms();
    session_id_ = static_cast<u32>((cfg.player_id ^ 0x58565346ULL) & 0xFFFFFFFFu);
    if (session_id_ == 0u) session_id_ = 0x13572468u;

    rollback_.reset();
    in_resimulation_ = false;
    pending_remote_inputs_.clear();
    current_frame_ = 0u;
    highest_local_scheduled_frame_ = 0u;
    highest_remote_frame_ = 0u;
    has_remote_frame_ = false;
    last_rx_ms_ = monotonic_time_ms();
    last_handshake_tx_ms_ = 0u;
    last_ping_tx_ms_ = 0u;
    rtt_ms_ = 0u;
    rtt_sum_ms_ = 0u;
    rtt_samples_ = 0u;
    last_rb_frames_ = 0u;
    desync_detected_ = false;
    desync_count_ = 0u;
    desync_frame_ = 0u;
    latest_local_crc_frame_ = 0u;
    latest_local_crc32_ = 0u;
    remote_nick_.clear();
    remote_country_.clear();
    remote_player_id_ = 0u;
    local_input_ring_.fill(0u);
    local_frame_ring_.fill(0u);
    local_valid_ring_.fill(false);
    local_crc_ring_.fill(CrcRecord{});
    remote_crc_ring_.fill(CrcRecord{});

    // Pre-populate delay frames [0 .. input_delay-1] with neutral input (0) on both sides
    for (u64 f = 0u; f < static_cast<u64>(cfg_.input_delay); ++f) {
        const std::size_t idx = static_cast<std::size_t>(f % kHistorySize);
        local_input_ring_[idx] = 0u;
        local_frame_ring_[idx] = f;
        local_valid_ring_[idx] = true;
        pending_remote_inputs_.push_back(PendingRemoteInput{f, 0u});
    }
}

bool NetplaySession::start_host(u16 local_port, const NetplayConfig& cfg) {
    stop();
    if (!sock_.bind(local_port)) {
        state_ = NetplayState::Error;
        status_text_ = "UDP BIND FAILED";
        return false;
    }
    sock_.set_network_sim(cfg.sim_rtt_ms, cfg.sim_loss_pct, 0x58565346u);
    reset_runtime_state(true, cfg);
    peer_addr_ = NetAddress{};
    state_ = NetplayState::WaitingForPeer;
    status_text_ = "HOSTING PORT " + std::to_string(sock_.local_port());
    return true;
}

bool NetplaySession::start_connect(const NetAddress& remote, u16 local_port, const NetplayConfig& cfg) {
    stop();
    if (!remote.valid() || !sock_.bind(local_port)) {
        state_ = NetplayState::Error;
        status_text_ = "UDP CONNECT INIT FAILED";
        return false;
    }
    sock_.set_network_sim(cfg.sim_rtt_ms, cfg.sim_loss_pct, 0xA5A55A5Au);
    reset_runtime_state(false, cfg);
    peer_addr_ = remote;
    state_ = NetplayState::Handshaking;
    status_text_ = "CONNECTING " + remote.to_string();
    send_handshake(NetPacketType::HandshakeReq, monotonic_time_ms());
    return true;
}

bool NetplaySession::start_punched(
    UdpSocket&& bound_sock,
    const NetAddress& remote,
    bool is_host,
    const NetplayConfig& cfg) {
    stop();
    if (!bound_sock.is_open() || !remote.valid()) {
        state_ = NetplayState::Error;
        status_text_ = "PUNCHED SOCKET INVALID";
        return false;
    }
    sock_ = std::move(bound_sock);
    sock_.set_network_sim(cfg.sim_rtt_ms, cfg.sim_loss_pct, is_host ? 0x58565346u : 0xA5A55A5Au);
    reset_runtime_state(is_host, cfg);
    peer_addr_ = remote;
    state_ = NetplayState::Handshaking;
    status_text_ = "SYNCING WITH PEER...";
    const u64 now = monotonic_time_ms();
    NetPacket punch;
    punch.type = NetPacketType::Punch;
    punch.session_id = session_id_;
    send_packet(punch, now);
    if (!is_host_) {
        send_handshake(NetPacketType::HandshakeReq, now);
    }
    return true;
}

void NetplaySession::stop(u8 reason) {
    if (sock_.is_open() && peer_addr_.valid() &&
        (state_ == NetplayState::Running || state_ == NetplayState::Handshaking)) {
        NetPacket disc;
        disc.type = NetPacketType::Disconnect;
        disc.session_id = session_id_;
        disc.disconnect_reason = reason;
        send_packet(disc, monotonic_time_ms());
        sock_.flush_delayed(monotonic_time_ms() + 10000u);
    }
    sock_.close();
    peer_addr_ = NetAddress{};
    state_ = NetplayState::Inactive;
    status_text_.clear();
}

void NetplaySession::send_packet(const NetPacket& pkt, u64 now_ms) {
    if (!sock_.is_open()) return;
    std::array<u8, 256> buf{};
    if (using_relay_ && cfg_.relay_addr.valid() && cfg_.relay_match_id != 0u) {
        // 9-byte binary relay header: "XVRL" + match_id(u32 BE) + sender_role(u8: 0=Host, 1=Guest)
        buf[0u] = 'X'; buf[1u] = 'V'; buf[2u] = 'R'; buf[3u] = 'L';
        buf[4u] = static_cast<u8>((cfg_.relay_match_id >> 24u) & 0xFFu);
        buf[5u] = static_cast<u8>((cfg_.relay_match_id >> 16u) & 0xFFu);
        buf[6u] = static_cast<u8>((cfg_.relay_match_id >> 8u) & 0xFFu);
        buf[7u] = static_cast<u8>(cfg_.relay_match_id & 0xFFu);
        buf[8u] = is_host_ ? 0u : 1u;
        const std::size_t n = encode_net_packet(pkt, std::span<u8>(buf.data() + 9u, buf.size() - 9u));
        if (n > 0u) {
            (void)sock_.send_to(cfg_.relay_addr, std::span<const u8>(buf.data(), 9u + n), now_ms);
        }
        return;
    }
    if (!peer_addr_.valid()) return;
    const std::size_t n = encode_net_packet(pkt, buf);
    if (n > 0u) {
        (void)sock_.send_to(peer_addr_, std::span<const u8>(buf.data(), n), now_ms);
    }
}

void NetplaySession::send_handshake(NetPacketType type, u64 now_ms) {
    NetPacket pkt;
    pkt.type = type;
    pkt.session_id = session_id_;
    pkt.handshake.rom_crc32 = cfg_.rom_crc32;
    pkt.handshake.rules_hash = cfg_.rules_hash;
    pkt.handshake.input_delay = cfg_.input_delay;
    pkt.handshake.role_hint = is_host_ ? 0u : 1u;
    pkt.handshake.player_id = cfg_.player_id;
    copy_fixed_ascii(pkt.handshake.nickname, cfg_.nickname);
    copy_fixed_ascii(pkt.handshake.country, cfg_.country);
    send_packet(pkt, now_ms);
    last_handshake_tx_ms_ = now_ms;
}

void NetplaySession::send_local_inputs(u64 latest_sent_frame, u64 now_ms) {
    NetPacket pkt;
    pkt.type = NetPacketType::InputFrame;
    pkt.session_id = session_id_;
    pkt.input.latest_frame = static_cast<u32>(latest_sent_frame);
    pkt.input.ack_frame = has_remote_frame_ ? static_cast<u32>(highest_remote_frame_) : 0u;
    pkt.input.send_time_ms = static_cast<u32>(now_ms & 0xFFFFFFFFu);
    pkt.input.crc_frame = static_cast<u32>(latest_local_crc_frame_);
    pkt.input.state_crc32 = latest_local_crc32_;

    u8 count = 0u;
    for (u64 i = 0u; i < kMaxRedundantInputs; ++i) {
        if (latest_sent_frame < i) break;
        const u64 f = latest_sent_frame - i;
        const std::size_t idx = static_cast<std::size_t>(f % kHistorySize);
        if (!local_valid_ring_[idx] || local_frame_ring_[idx] != f) break;
        pkt.input.inputs[count++] = local_input_ring_[idx];
    }
    pkt.input.input_count = count;
    send_packet(pkt, now_ms);
}

void NetplaySession::record_local_crc(u64 frame, u32 crc32) noexcept {
    latest_local_crc_frame_ = frame;
    latest_local_crc32_ = crc32;
    const std::size_t idx = static_cast<std::size_t>((frame / kCrcCheckIntervalFrames) % kCrcHistorySize);
    local_crc_ring_[idx] = CrcRecord{frame, crc32, true};

    if (remote_crc_ring_[idx].valid && remote_crc_ring_[idx].frame == frame) {
        if (remote_crc_ring_[idx].crc32 != crc32) {
            desync_detected_ = true;
            ++desync_count_;
            desync_frame_ = frame;
            status_text_ = "DESYNC AT F" + std::to_string(frame);
        }
    }
}

void NetplaySession::verify_remote_crc(u64 frame, u32 remote_crc32) noexcept {
    if (frame == 0u || (frame % kCrcCheckIntervalFrames) != 0u) return;
    const std::size_t idx = static_cast<std::size_t>((frame / kCrcCheckIntervalFrames) % kCrcHistorySize);
    remote_crc_ring_[idx] = CrcRecord{frame, remote_crc32, true};

    if (local_crc_ring_[idx].valid && local_crc_ring_[idx].frame == frame) {
        if (local_crc_ring_[idx].crc32 != remote_crc32) {
            desync_detected_ = true;
            ++desync_count_;
            desync_frame_ = frame;
            status_text_ = "DESYNC AT F" + std::to_string(frame);
        }
    }
}

void NetplaySession::handle_packet(const NetPacket& pkt, const NetAddress& src, u64 now_ms) {
    last_rx_ms_ = now_ms;
    switch (pkt.type) {
        case NetPacketType::Punch: {
            if (!peer_addr_.valid() && state_ == NetplayState::WaitingForPeer) {
                peer_addr_ = src;
            }
            break;
        }
        case NetPacketType::HandshakeReq: {
            if (!is_host_) break;
            if (state_ != NetplayState::WaitingForPeer && state_ != NetplayState::Handshaking &&
                state_ != NetplayState::Running) {
                break;
            }
            if (cfg_.rom_crc32 != 0u && pkt.handshake.rom_crc32 != 0u &&
                pkt.handshake.rom_crc32 != cfg_.rom_crc32) {
                state_ = NetplayState::Error;
                status_text_ = "ROM MISMATCH";
                return;
            }
            if (pkt.handshake.rules_hash != cfg_.rules_hash) {
                state_ = NetplayState::Error;
                status_text_ = "RULES MISMATCH";
                return;
            }
            if (!using_relay_) {
                peer_addr_ = src;
            }
            remote_nick_ = pkt.handshake.nickname.data();
            remote_country_ = pkt.handshake.country.data();
            remote_player_id_ = pkt.handshake.player_id;
            const u8 agreed = std::min<u8>(6u, std::max<u8>(cfg_.input_delay, pkt.handshake.input_delay));
            if (state_ != NetplayState::Running) {
                cfg_.input_delay = agreed;
                pending_remote_inputs_.clear();
                for (u64 f = 0u; f < static_cast<u64>(cfg_.input_delay); ++f) {
                    const std::size_t idx = static_cast<std::size_t>(f % kHistorySize);
                    local_input_ring_[idx] = 0u;
                    local_frame_ring_[idx] = f;
                    local_valid_ring_[idx] = true;
                    pending_remote_inputs_.push_back(PendingRemoteInput{f, 0u});
                }
                state_ = NetplayState::Running;
                status_text_ = "CONNECTED";
            }
            send_handshake(NetPacketType::HandshakeAck, now_ms);
            break;
        }
        case NetPacketType::HandshakeAck: {
            if (is_host_) break;
            if (state_ != NetplayState::Handshaking) break;
            if (cfg_.rom_crc32 != 0u && pkt.handshake.rom_crc32 != 0u &&
                pkt.handshake.rom_crc32 != cfg_.rom_crc32) {
                state_ = NetplayState::Error;
                status_text_ = "ROM MISMATCH";
                return;
            }
            if (pkt.handshake.rules_hash != cfg_.rules_hash) {
                state_ = NetplayState::Error;
                status_text_ = "RULES MISMATCH";
                return;
            }
            cfg_.input_delay = std::min<u8>(6u, pkt.handshake.input_delay);
            pending_remote_inputs_.clear();
            for (u64 f = 0u; f < static_cast<u64>(cfg_.input_delay); ++f) {
                const std::size_t idx = static_cast<std::size_t>(f % kHistorySize);
                local_input_ring_[idx] = 0u;
                local_frame_ring_[idx] = f;
                local_valid_ring_[idx] = true;
                pending_remote_inputs_.push_back(PendingRemoteInput{f, 0u});
            }
            remote_nick_ = pkt.handshake.nickname.data();
            remote_country_ = pkt.handshake.country.data();
            remote_player_id_ = pkt.handshake.player_id;
            state_ = NetplayState::Running;
            status_text_ = "CONNECTED";
            break;
        }
        case NetPacketType::InputFrame: {
            if (state_ != NetplayState::Running) break;
            // Enqueue oldest-to-newest so rollbacks process chronologically
            for (int i = static_cast<int>(pkt.input.input_count) - 1; i >= 0; --i) {
                if (pkt.input.latest_frame < static_cast<u32>(i)) continue;
                const u64 f = static_cast<u64>(pkt.input.latest_frame - static_cast<u32>(i));
                pending_remote_inputs_.push_back(PendingRemoteInput{f, pkt.input.inputs[static_cast<std::size_t>(i)]});
                if (!has_remote_frame_ || f > highest_remote_frame_) {
                    highest_remote_frame_ = f;
                    has_remote_frame_ = true;
                }
            }
            if (pkt.input.crc_frame != 0u) {
                verify_remote_crc(static_cast<u64>(pkt.input.crc_frame), pkt.input.state_crc32);
            }
            break;
        }
        case NetPacketType::Ping: {
            NetPacket pong;
            pong.type = NetPacketType::Pong;
            pong.session_id = session_id_;
            pong.ping_time_ms = pkt.ping_time_ms;
            send_packet(pong, now_ms);
            break;
        }
        case NetPacketType::Pong: {
            const u32 now32 = static_cast<u32>(now_ms & 0xFFFFFFFFu);
            const u32 sample = now32 - pkt.ping_time_ms;
            if (sample < 5000u) {
                rtt_ms_ = (rtt_ms_ == 0u) ? sample : ((rtt_ms_ * 3u + sample) / 4u);
                rtt_sum_ms_ += static_cast<u64>(sample);
                ++rtt_samples_;
            }
            break;
        }
        case NetPacketType::Disconnect: {
            state_ = NetplayState::Disconnected;
            status_text_ = "PEER DISCONNECTED";
            break;
        }
    }
}

void NetplaySession::poll(u64 now_ms) {
    if (!sock_.is_open()) return;
    sock_.flush_delayed(now_ms);

    std::array<u8, 512> buf{};
    NetAddress src;
    for (int guard = 0; guard < 64; ++guard) {
        const std::size_t n = sock_.recv_from(buf, src);
        if (n == 0u) break;
        NetPacket pkt;
        if (decode_net_packet(std::span<const u8>(buf.data(), n), pkt)) {
            handle_packet(pkt, src, now_ms);
        }
    }

    if (state_ == NetplayState::Handshaking) {
        if (!using_relay_ && cfg_.relay_addr.valid() && cfg_.relay_match_id != 0u &&
            now_ms >= handshake_start_ms_ + kRelayFallbackDelayMs) {
            using_relay_ = true;
            status_text_ = "CGNAT RELAY FALLBACK...";
        }
        if ((now_ms - last_handshake_tx_ms_) >= 120u) {
            // Both Host & Guest send periodic NAT Punch packets so symmetric/restricted NAT
            // pinholes open reliably even if peers receive MATCH_START at slightly different times.
            NetPacket punch;
            punch.type = NetPacketType::Punch;
            punch.session_id = session_id_;
            send_packet(punch, now_ms);
            if (!is_host_) {
                send_handshake(NetPacketType::HandshakeReq, now_ms);
            } else {
                last_handshake_tx_ms_ = now_ms;
            }
        }
    }

    if (state_ == NetplayState::Running) {
        if ((now_ms - last_ping_tx_ms_) >= 500u) {
            NetPacket ping;
            ping.type = NetPacketType::Ping;
            ping.session_id = session_id_;
            ping.ping_time_ms = static_cast<u32>(now_ms & 0xFFFFFFFFu);
            send_packet(ping, now_ms);
            last_ping_tx_ms_ = now_ms;
        }
        if ((now_ms - last_rx_ms_) >= kDisconnectTimeoutMs) {
            state_ = NetplayState::Disconnected;
            status_text_ = "CONNECTION TIMED OUT";
        }
    }
}

bool NetplaySession::advance_frame(
    u64 now_ms,
    u16 local_input_bits,
    const RollbackManager::StepCallback& step_fn,
    const RollbackManager::SaveCallback& save_fn,
    const RollbackManager::LoadCallback& load_fn) {
    poll(now_ms);
    if (state_ != NetplayState::Running) return false;

    // Normalize (local, remote) -> (P1, P2): Host = P1, Guest = P2
    const auto normalized_step = [&](FrameInput fi, bool is_resim) {
        in_resimulation_ = is_resim;
        if (!is_host_) {
            std::swap(fi.p1_bits, fi.p2_bits);
        }
        step_fn(fi, is_resim);
        in_resimulation_ = false;
    };

    // 1. Schedule local input at (current_frame_ + input_delay) and transmit redundant window
    const u64 target_frame = current_frame_ + static_cast<u64>(cfg_.input_delay);
    const std::size_t idx = static_cast<std::size_t>(target_frame % kHistorySize);
    local_input_ring_[idx] = local_input_bits;
    local_frame_ring_[idx] = target_frame;
    local_valid_ring_[idx] = true;
    highest_local_scheduled_frame_ = std::max(highest_local_scheduled_frame_, target_frame);
    send_local_inputs(highest_local_scheduled_frame_, now_ms);

    // 2. Apply all received remote inputs (triggers rollback + silent resimulation if mispredicted)
    const u64 prev_resim = rollback_.stats().total_resim_frames;
    if (!pending_remote_inputs_.empty()) {
        auto batch = std::move(pending_remote_inputs_);
        pending_remote_inputs_.clear();
        for (const auto& pri : batch) {
            (void)rollback_.receive_remote_input(pri.frame, pri.bits, normalized_step, save_fn, load_fn);
        }
    }
    last_rb_frames_ = static_cast<u32>(rollback_.stats().total_resim_frames - prev_resim);

    // 3. Respect 8-frame max rollback window so we never outrun our ring buffer
    if (current_frame_ >= kMaxRollbackWindow) {
        const u64 min_needed = current_frame_ - (kMaxRollbackWindow - 1u);
        if (!has_remote_frame_ || highest_remote_frame_ < min_needed) {
            return false;
        }
    }

    // 4. Advance live frame using the scheduled local input for `current_frame_`
    const std::size_t cur_idx = static_cast<std::size_t>(current_frame_ % kHistorySize);
    const u16 scheduled_local = (local_valid_ring_[cur_idx] && local_frame_ring_[cur_idx] == current_frame_)
        ? local_input_ring_[cur_idx]
        : 0u;
    rollback_.advance_local_frame(scheduled_local, normalized_step, save_fn);

    // 5. Periodic deterministic CRC-32 check on confirmed frames (safe from rollback churn)
    if (current_frame_ >= kMaxRollbackWindow) {
        const u64 check_f = current_frame_ - kMaxRollbackWindow;
        if (check_f > 0u && (check_f % kCrcCheckIntervalFrames) == 0u &&
            check_f > latest_local_crc_frame_) {
            if (const auto* st = rollback_.state_before(check_f); st != nullptr) {
                record_local_crc(check_f, st->checksum_crc32);
            }
        }
    }

    ++current_frame_;
    return true;
}

i32 NetplaySession::pacing_adjust_us() const noexcept {
    if (state_ != NetplayState::Running || !has_remote_frame_) return 0;
    const i64 advantage = static_cast<i64>(current_frame_) - static_cast<i64>(highest_remote_frame_);
    if (advantage > 2) return 1500;  // Slightly slow down (1.5 ms) so peer catches up
    if (advantage < -2) return -800; // Slightly speed up
    return 0;
}

NetplayStats NetplaySession::stats() const {
    NetplayStats s;
    s.state = state_;
    s.is_host = is_host_;
    s.using_relay = using_relay_;
    s.current_frame = current_frame_;
    s.rtt_ms = rtt_ms_;
    s.avg_rtt_ms = (rtt_samples_ > 0u)
        ? static_cast<u32>(rtt_sum_ms_ / static_cast<u64>(rtt_samples_))
        : rtt_ms_;
    s.input_delay = cfg_.input_delay;
    s.last_rollback_frames = last_rb_frames_;
    s.max_rollback_frames = static_cast<u32>(rollback_.stats().max_rollback_depth);
    s.total_rollbacks = rollback_.stats().rollbacks_triggered;
    s.total_resim_frames = rollback_.stats().total_resim_frames;
    s.desync_detected = desync_detected_;
    s.desync_count = desync_count_;
    s.desync_frame = desync_frame_;
    s.local_nick = cfg_.nickname;
    s.local_country = cfg_.country;
    s.remote_nick = remote_nick_;
    s.remote_country = remote_country_;
    s.remote_player_id = remote_player_id_;
    s.status_text = status_text_;
    return s;
}

std::string NetplayStats::format_summary() const {
    const std::string opp = remote_nick.empty() ? std::string("PEER") : remote_nick;
    const std::string cc = remote_country.empty() ? std::string("XX") : remote_country;
    return "Match summary vs " + opp + " [" + cc + "]: frames=" + std::to_string(current_frame) +
           " role=" + (is_host ? "P1/HOST" : "P2/GUEST") +
           " transport=" + (using_relay ? "UDP_RELAY" : "P2P") +
           " delay=" + std::to_string(static_cast<unsigned>(input_delay)) + "f" +
           " avg_rtt=" + std::to_string(avg_rtt_ms) + "ms" +
           " last_rtt=" + std::to_string(rtt_ms) + "ms" +
           " rollbacks=" + std::to_string(total_rollbacks) +
           " (max=" + std::to_string(max_rollback_frames) + "f, resim=" + std::to_string(total_resim_frames) + "f)" +
           " desyncs=" + std::to_string(desync_count);
}

} // namespace xmvsf::net
