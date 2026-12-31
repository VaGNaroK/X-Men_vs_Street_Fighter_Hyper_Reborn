#include "xmvsf/net/spectator.hpp"

#include <algorithm>
#include <cstring>

namespace xmvsf::net {

namespace {

void write_u32_be(std::vector<u8>& dst, u32 v) {
    dst.push_back(static_cast<u8>((v >> 24u) & 0xFFu));
    dst.push_back(static_cast<u8>((v >> 16u) & 0xFFu));
    dst.push_back(static_cast<u8>((v >> 8u) & 0xFFu));
    dst.push_back(static_cast<u8>(v & 0xFFu));
}

void write_u16_be(std::vector<u8>& dst, u16 v) {
    dst.push_back(static_cast<u8>((v >> 8u) & 0xFFu));
    dst.push_back(static_cast<u8>(v & 0xFFu));
}

void write_u16_le(std::vector<u8>& dst, u16 v) {
    dst.push_back(static_cast<u8>(v & 0xFFu));
    dst.push_back(static_cast<u8>((v >> 8u) & 0xFFu));
}

[[nodiscard]] u32 read_u32_be(const u8* p) noexcept {
    return (static_cast<u32>(p[0]) << 24u) |
           (static_cast<u32>(p[1]) << 16u) |
           (static_cast<u32>(p[2]) << 8u) |
           static_cast<u32>(p[3]);
}

[[nodiscard]] u16 read_u16_be(const u8* p) noexcept {
    return static_cast<u16>((static_cast<u16>(p[0]) << 8u) | static_cast<u16>(p[1]));
}

[[nodiscard]] u16 read_u16_le(const u8* p) noexcept {
    return static_cast<u16>(static_cast<u16>(p[0]) | (static_cast<u16>(p[1]) << 8u));
}

void zero_rle_compress(const u8* src, std::size_t len, std::vector<u8>& dst) {
    dst.clear();
    dst.reserve(len / 3u);
    std::size_t i = 0u;
    while (i < len) {
        if (src[i] == 0u) {
            std::size_t run = 1u;
            while (i + run < len && src[i + run] == 0u && run < 255u) ++run;
            dst.push_back(0u);
            dst.push_back(static_cast<u8>(run));
            i += run;
        } else {
            dst.push_back(src[i]);
            ++i;
        }
    }
}

[[nodiscard]] bool zero_rle_decompress(
    const u8* src, std::size_t src_len, u8* dst, std::size_t expected_len) noexcept {
    std::size_t si = 0u;
    std::size_t di = 0u;
    while (si < src_len && di < expected_len) {
        const u8 b = src[si++];
        if (b == 0u) {
            if (si >= src_len) return false;
            const std::size_t run = static_cast<std::size_t>(src[si++]);
            if (run == 0u || di + run > expected_len) return false;
            std::memset(dst + di, 0, run);
            di += run;
        } else {
            dst[di++] = b;
        }
    }
    return (si == src_len && di == expected_len);
}

} // namespace

// ============================================================================
// SpectatorBroadcaster (Host side)
// ============================================================================
void SpectatorBroadcaster::start_match(u32 match_id) noexcept {
    stop();
    match_id_ = match_id;
}

void SpectatorBroadcaster::stop() noexcept {
    match_id_ = 0u;
    spectator_count_ = 0u;
    batch_start_frame_ = 0u;
    batch_.clear();
    snap_frame_ = 0u;
    snap_compressed_.clear();
    snap_total_chunks_ = 0u;
    snap_send_cursor_ = 0u;
}

std::vector<u8> SpectatorBroadcaster::build_xvsp_packet(
    u32 match_id, u32 start_frame, std::span<const FrameInput> inputs) {
    std::vector<u8> pkt;
    pkt.reserve(13u + inputs.size() * 4u);
    pkt.push_back('X'); pkt.push_back('V'); pkt.push_back('S'); pkt.push_back('P');
    write_u32_be(pkt, match_id);
    write_u32_be(pkt, start_frame);
    pkt.push_back(static_cast<u8>(std::min<std::size_t>(inputs.size(), 255u)));
    for (std::size_t i = 0u; i < std::min<std::size_t>(inputs.size(), 255u); ++i) {
        write_u16_le(pkt, inputs[i].p1_bits);
        write_u16_le(pkt, inputs[i].p2_bits);
    }
    return pkt;
}

void SpectatorBroadcaster::on_confirmed_frame(
    u32 frame, FrameInput fi, LobbyClient& lobby, u64 now_ms) {
    if (!has_spectators()) {
        batch_.clear();
        return;
    }
    if (batch_.empty()) {
        batch_start_frame_ = frame;
    }
    batch_.push_back(fi);
    if (batch_.size() >= kInputBatchSize) {
        const auto pkt = build_xvsp_packet(match_id_, batch_start_frame_, batch_);
        lobby.send_raw_binary(pkt, now_ms);
        batch_.clear();
    }
}

void SpectatorBroadcaster::begin_snapshot_broadcast(const FullMachineState& state) {
    if (match_id_ == 0u) return;
    snap_frame_ = static_cast<u32>(state.frame_number);
    const auto* raw = reinterpret_cast<const u8*>(&state);
    zero_rle_compress(raw, sizeof(FullMachineState), snap_compressed_);
    const std::size_t total = (snap_compressed_.size() + kSnapChunkBytes - 1u) / kSnapChunkBytes;
    snap_total_chunks_ = static_cast<u16>(std::min<std::size_t>(total, 4096u));
    snap_send_cursor_ = 0u;
}

std::vector<u8> SpectatorBroadcaster::build_xvss_chunk(u16 chunk_idx) const {
    const std::size_t off = static_cast<std::size_t>(chunk_idx) * kSnapChunkBytes;
    const std::size_t len = (off < snap_compressed_.size())
        ? std::min(kSnapChunkBytes, snap_compressed_.size() - off)
        : 0u;
    std::vector<u8> pkt;
    pkt.reserve(20u + len);
    pkt.push_back('X'); pkt.push_back('V'); pkt.push_back('S'); pkt.push_back('S');
    write_u32_be(pkt, match_id_);
    write_u32_be(pkt, snap_frame_);
    write_u16_be(pkt, chunk_idx);
    write_u16_be(pkt, snap_total_chunks_);
    write_u32_be(pkt, static_cast<u32>(sizeof(FullMachineState)));
    if (len > 0u) {
        pkt.insert(pkt.end(), snap_compressed_.begin() + static_cast<std::ptrdiff_t>(off),
                   snap_compressed_.begin() + static_cast<std::ptrdiff_t>(off + len));
    }
    return pkt;
}

void SpectatorBroadcaster::pump_snapshot_chunks(
    LobbyClient& lobby, u64 now_ms, std::size_t max_chunks) {
    if (!has_spectators() || snap_send_cursor_ >= snap_total_chunks_) return;
    for (std::size_t i = 0u; i < max_chunks && snap_send_cursor_ < snap_total_chunks_; ++i) {
        const auto pkt = build_xvss_chunk(snap_send_cursor_++);
        lobby.send_raw_binary(pkt, now_ms);
    }
}

void SpectatorBroadcaster::handle_nack(
    const SpectatorNackEvent& nack, LobbyClient& lobby, u64 now_ms) {
    if (!has_spectators() || nack.match_id != match_id_ || nack.snap_frame != snap_frame_) return;
    std::size_t sent = 0u;
    for (u16 idx : nack.chunks) {
        if (idx < snap_total_chunks_ && sent < 16u) {
            const auto pkt = build_xvss_chunk(idx);
            lobby.send_raw_binary(pkt, now_ms);
            ++sent;
        }
    }
}

// ============================================================================
// SpectatorReceiver (Spectator side)
// ============================================================================
void SpectatorReceiver::start(const SpectatorMatchInfo& info) {
    stop();
    active_ = true;
    info_ = info;
}

void SpectatorReceiver::stop() noexcept {
    active_ = false;
    synced_ = false;
    playback_started_ = false;
    info_ = SpectatorMatchInfo{};
    cursor_ = 0u;
    input_queue_.clear();
    snap_frame_ = 0u;
    snap_total_chunks_ = 0u;
    snap_chunks_.clear();
    snap_received_.clear();
    snap_received_count_ = 0u;
    last_chunk_rx_ms_ = 0u;
    last_nack_tx_ms_ = 0u;
    ready_snapshot_.reset();
}

std::size_t SpectatorReceiver::buffered_frames() const noexcept {
    if (!active_ || !synced_) return 0u;
    std::size_t n = 0u;
    for (auto it = input_queue_.lower_bound(cursor_); it != input_queue_.end(); ++it) {
        if (it->first != cursor_ + static_cast<u32>(n)) break;
        ++n;
    }
    return n;
}

u32 SpectatorReceiver::snapshot_progress_pct() const noexcept {
    if (synced_) return 100u;
    if (snap_total_chunks_ == 0u) return 0u;
    return static_cast<u32>((static_cast<u32>(snap_received_count_) * 100u) /
                            static_cast<u32>(snap_total_chunks_));
}

void SpectatorReceiver::ingest_packet(std::span<const u8> pkt, u64 now_ms) {
    if (!active_ || pkt.size() < 12u) return;
    if (pkt[0] == 'X' && pkt[1] == 'V' && pkt[2] == 'S' && pkt[3] == 'P') {
        ingest_xvsp(pkt);
    } else if (pkt[0] == 'X' && pkt[1] == 'V' && pkt[2] == 'S' && pkt[3] == 'S') {
        ingest_xvss(pkt, now_ms);
    }
}

void SpectatorReceiver::ingest_xvsp(std::span<const u8> pkt) {
    if (pkt.size() < 13u) return;
    const u32 mid = read_u32_be(pkt.data() + 4u);
    if (mid != info_.match_id) return;
    const u32 start_f = read_u32_be(pkt.data() + 8u);
    const u8 cnt = pkt[12u];
    if (pkt.size() < 13u + static_cast<std::size_t>(cnt) * 4u) return;
    for (u8 i = 0u; i < cnt; ++i) {
        const std::size_t off = 13u + static_cast<std::size_t>(i) * 4u;
        const FrameInput fi{read_u16_le(pkt.data() + off), read_u16_le(pkt.data() + off + 2u)};
        const u32 f = start_f + static_cast<u32>(i);
        if (!synced_ || f >= cursor_) {
            input_queue_[f] = fi;
        }
    }
    // Trim overly old entries if queue grew large before sync
    while (input_queue_.size() > 1200u) {
        input_queue_.erase(input_queue_.begin());
    }
    // Frame-0 fast path: if match just started at Frame 0, no mid-match snapshot is needed!
    if (!synced_ && start_f == 0u && snap_total_chunks_ == 0u) {
        cursor_ = 0u;
        synced_ = true;
    }
}

void SpectatorReceiver::ingest_xvss(std::span<const u8> pkt, u64 now_ms) {
    if (pkt.size() < 20u) return;
    const u32 mid = read_u32_be(pkt.data() + 4u);
    if (mid != info_.match_id) return;
    const u32 sframe = read_u32_be(pkt.data() + 8u);
    const u16 cidx = read_u16_be(pkt.data() + 12u);
    const u16 total = read_u16_be(pkt.data() + 14u);
    const u32 raw_sz = read_u32_be(pkt.data() + 16u);
    if (total == 0u || total > 4096u || cidx >= total) return;
    if (raw_sz != static_cast<u32>(sizeof(FullMachineState))) return;
    if (synced_) return; // Already synced to this match

    if (snap_total_chunks_ != total || snap_frame_ != sframe) {
        snap_frame_ = sframe;
        snap_total_chunks_ = total;
        snap_chunks_.assign(total, {});
        snap_received_.assign(total, 0u);
        snap_received_count_ = 0u;
    }
    last_chunk_rx_ms_ = now_ms;
    if (snap_received_[cidx] == 0u) {
        snap_chunks_[cidx].assign(pkt.begin() + 20, pkt.end());
        snap_received_[cidx] = 1u;
        ++snap_received_count_;
    }

    if (snap_received_count_ == snap_total_chunks_) {
        std::vector<u8> comp;
        for (const auto& ch : snap_chunks_) {
            comp.insert(comp.end(), ch.begin(), ch.end());
        }
        FullMachineState st{};
        if (zero_rle_decompress(comp.data(), comp.size(),
                                reinterpret_cast<u8*>(&st), sizeof(FullMachineState)) &&
            compute_full_state_crc32(st) == st.checksum_crc32) {
            ready_snapshot_ = st;
            cursor_ = snap_frame_;
            synced_ = true;
            // Drop any inputs older than snap_frame_
            while (!input_queue_.empty() && input_queue_.begin()->first < cursor_) {
                input_queue_.erase(input_queue_.begin());
            }
        } else {
            // Corrupt assembly -> reset so NACK/retry can recover
            snap_total_chunks_ = 0u;
            snap_received_count_ = 0u;
        }
    }
}

void SpectatorReceiver::poll_nack(LobbyClient& lobby, u64 now_ms) {
    if (!active_ || synced_ || snap_total_chunks_ == 0u) return;
    if ((now_ms - last_chunk_rx_ms_) < kNackIntervalMs) return;
    if ((now_ms - last_nack_tx_ms_) < kNackIntervalMs) return;
    std::vector<u16> missing;
    missing.reserve(16u);
    for (u16 i = 0u; i < snap_total_chunks_ && missing.size() < 16u; ++i) {
        if (snap_received_[i] == 0u) missing.push_back(i);
    }
    if (!missing.empty()) {
        lobby.send_spec_nack(info_.match_id, snap_frame_, missing, now_ms);
        last_nack_tx_ms_ = now_ms;
    }
}

std::optional<FullMachineState> SpectatorReceiver::consume_ready_snapshot() {
    auto res = std::move(ready_snapshot_);
    ready_snapshot_.reset();
    return res;
}

int SpectatorReceiver::compute_steps_for_tick() noexcept {
    if (!active_ || !synced_) return 0;
    const std::size_t buf = buffered_frames();
    if (!playback_started_) {
        if (buf >= kTargetBufferFrames) {
            playback_started_ = true;
            return 1;
        }
        return 0;
    }
    if (buf == 0u) return 0;
    if (buf > kTargetBufferFrames * 2u) return 2; // Smooth catch-up if buffer grows > 2s
    return 1;
}

std::optional<FrameInput> SpectatorReceiver::pop_next_input() {
    if (!active_ || !synced_) return std::nullopt;
    auto it = input_queue_.find(cursor_);
    if (it == input_queue_.end()) return std::nullopt;
    const FrameInput fi = it->second;
    input_queue_.erase(it);
    ++cursor_;
    return fi;
}

} // namespace xmvsf::net
