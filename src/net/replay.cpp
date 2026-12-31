#include "xmvsf/net/replay.hpp"

#include "xmvsf/net/player_identity.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <type_traits>

namespace xmvsf::net {

static_assert(std::is_trivially_copyable_v<FullMachineState>,
              "FullMachineState must remain trivially copyable for deterministic replay snapshots.");

namespace {

void write_u8(std::vector<u8>& buf, u8 v) { buf.push_back(v); }

void write_u16_le(std::vector<u8>& buf, u16 v) {
    buf.push_back(static_cast<u8>(v & 0xFFu));
    buf.push_back(static_cast<u8>((v >> 8) & 0xFFu));
}

void write_u32_le(std::vector<u8>& buf, u32 v) {
    buf.push_back(static_cast<u8>(v & 0xFFu));
    buf.push_back(static_cast<u8>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<u8>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<u8>((v >> 24) & 0xFFu));
}

void write_u64_le(std::vector<u8>& buf, u64 v) {
    write_u32_le(buf, static_cast<u32>(v & 0xFFFFFFFFu));
    write_u32_le(buf, static_cast<u32>((v >> 32) & 0xFFFFFFFFu));
}

void write_fixed_str(std::vector<u8>& buf, const std::string& s, std::size_t len) {
    for (std::size_t i = 0u; i < len; ++i) {
        buf.push_back(i < s.size() ? static_cast<u8>(s[i]) : 0u);
    }
}

struct ByteReader {
    const u8* ptr = nullptr;
    std::size_t size = 0u;
    std::size_t pos = 0u;

    [[nodiscard]] bool has(std::size_t n) const noexcept { return n <= (size - pos); }

    bool read_u8(u8& out) noexcept {
        if (!has(1u)) return false;
        out = ptr[pos++];
        return true;
    }

    bool read_u16_le(u16& out) noexcept {
        if (!has(2u)) return false;
        out = static_cast<u16>(ptr[pos]) | static_cast<u16>(static_cast<u16>(ptr[pos + 1u]) << 8);
        pos += 2u;
        return true;
    }

    bool read_u32_le(u32& out) noexcept {
        if (!has(4u)) return false;
        out = static_cast<u32>(ptr[pos]) |
              (static_cast<u32>(ptr[pos + 1u]) << 8) |
              (static_cast<u32>(ptr[pos + 2u]) << 16) |
              (static_cast<u32>(ptr[pos + 3u]) << 24);
        pos += 4u;
        return true;
    }

    bool read_u64_le(u64& out) noexcept {
        u32 lo = 0u, hi = 0u;
        if (!read_u32_le(lo) || !read_u32_le(hi)) return false;
        out = static_cast<u64>(lo) | (static_cast<u64>(hi) << 32);
        return true;
    }

    bool read_fixed_str(std::string& out, std::size_t len) {
        if (!has(len)) return false;
        std::size_t n = 0u;
        while (n < len && ptr[pos + n] != 0u) ++n;
        out.assign(reinterpret_cast<const char*>(ptr + pos), n);
        pos += len;
        return true;
    }
};

/// Simple zero-run-length compression for `FullMachineState`:
///   - `0x00, count (1..255)` -> `count` zero bytes
///   - any non-zero byte `b` -> literal `b`
void compress_zero_rle(const u8* src, std::size_t len, std::vector<u8>& dst) {
    std::size_t i = 0u;
    while (i < len) {
        if (src[i] == 0u) {
            std::size_t run = 1u;
            while (i + run < len && src[i + run] == 0u && run < 255u) {
                ++run;
            }
            dst.push_back(0u);
            dst.push_back(static_cast<u8>(run));
            i += run;
        } else {
            dst.push_back(src[i]);
            ++i;
        }
    }
}

[[nodiscard]] bool decompress_zero_rle(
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

[[nodiscard]] std::string sanitize_file_token(const std::string& raw, const char* fallback) {
    std::string out;
    out.reserve(12u);
    for (char ch : raw) {
        const unsigned char uc = static_cast<unsigned char>(ch);
        if (std::isalnum(uc) || ch == '_' || ch == '-') {
            out.push_back(static_cast<char>(std::toupper(uc)));
            if (out.size() >= 12u) break;
        }
    }
    return out.empty() ? std::string(fallback) : out;
}

bool serialize_header(std::vector<u8>& buf, const ReplayHeader& h) {
    write_u32_le(buf, kReplayMagic);
    write_u16_le(buf, kReplayVersion);
    write_u8(buf, static_cast<u8>(h.kind));
    write_u8(buf, h.has_initial_state);
    write_u64_le(buf, h.created_unix_ts);

    write_u32_le(buf, h.rules.rules_hash);
    write_u8(buf, h.rules.team_mode);
    write_u8(buf, h.rules.secret_roster);
    write_u8(buf, h.rules.secret_boost);
    write_u8(buf, h.rules.parry_mode);
    write_u8(buf, h.rules.air_dash_mode);
    write_u8(buf, h.rules.roll_mode);
    write_u8(buf, h.rules.combo_breaker_mode);
    write_u8(buf, h.rules.free_play);
    write_u8(buf, static_cast<u8>(h.rules.stage_select));
    write_u8(buf, 0u); // reserved alignment byte
    write_u16_le(buf, 0u);

    write_fixed_str(buf, h.p1_nick, 16u);
    write_fixed_str(buf, h.p1_country, 4u);
    write_fixed_str(buf, h.p2_nick, 16u);
    write_fixed_str(buf, h.p2_country, 4u);

    for (u16 c : h.p1_chars) write_u16_le(buf, c);
    for (u16 c : h.p2_chars) write_u16_le(buf, c);

    write_u32_le(buf, h.total_frames);
    write_u32_le(buf, h.rerecord_count);
    write_u32_le(buf, h.final_crc32);
    return true;
}

bool deserialize_header(ByteReader& r, ReplayHeader& h, std::string* error_out) {
    u32 magic = 0u;
    u16 ver = 0u;
    u8 kind_raw = 0u;
    if (!r.read_u32_le(magic) || !r.read_u16_le(ver) ||
        !r.read_u8(kind_raw) || !r.read_u8(h.has_initial_state) ||
        !r.read_u64_le(h.created_unix_ts)) {
        if (error_out) *error_out = "Replay header truncated";
        return false;
    }
    if (magic != kReplayMagic) {
        if (error_out) *error_out = "Invalid .xvsrep magic";
        return false;
    }
    if (ver != kReplayVersion) {
        if (error_out) *error_out = "Unsupported .xvsrep version";
        return false;
    }
    h.magic = magic;
    h.version = ver;
    h.kind = (kind_raw <= static_cast<u8>(ReplayKind::TasMovie))
        ? static_cast<ReplayKind>(kind_raw)
        : ReplayKind::AutoArcade;

    u8 stage_u8 = 0xFFu;
    u8 res8 = 0u;
    u16 res16 = 0u;
    if (!r.read_u32_le(h.rules.rules_hash) ||
        !r.read_u8(h.rules.team_mode) ||
        !r.read_u8(h.rules.secret_roster) ||
        !r.read_u8(h.rules.secret_boost) ||
        !r.read_u8(h.rules.parry_mode) ||
        !r.read_u8(h.rules.air_dash_mode) ||
        !r.read_u8(h.rules.roll_mode) ||
        !r.read_u8(h.rules.combo_breaker_mode) ||
        !r.read_u8(h.rules.free_play) ||
        !r.read_u8(stage_u8) ||
        !r.read_u8(res8) ||
        !r.read_u16_le(res16)) {
        if (error_out) *error_out = "Replay rules truncated";
        return false;
    }
    h.rules.stage_select = static_cast<i8>(stage_u8);

    if (!r.read_fixed_str(h.p1_nick, 16u) ||
        !r.read_fixed_str(h.p1_country, 4u) ||
        !r.read_fixed_str(h.p2_nick, 16u) ||
        !r.read_fixed_str(h.p2_country, 4u)) {
        if (error_out) *error_out = "Replay player info truncated";
        return false;
    }
    for (u16& c : h.p1_chars) {
        if (!r.read_u16_le(c)) return false;
    }
    for (u16& c : h.p2_chars) {
        if (!r.read_u16_le(c)) return false;
    }
    if (!r.read_u32_le(h.total_frames) ||
        !r.read_u32_le(h.rerecord_count) ||
        !r.read_u32_le(h.final_crc32)) {
        if (error_out) *error_out = "Replay counts truncated";
        return false;
    }
    if (h.total_frames > kMaxReplayFrames) {
        if (error_out) *error_out = "Replay frame count exceeds safety cap";
        return false;
    }
    return true;
}

} // namespace

std::filesystem::path resolve_replays_dir(const std::filesystem::path& fallback_dir) {
    const std::filesystem::path base = resolve_user_profile_dir(fallback_dir);
    return base.empty() ? std::filesystem::path("replays") : (base / "replays");
}

std::string make_replay_filename(const ReplayHeader& hdr) {
    const std::time_t tt = (hdr.created_unix_ts > 0u)
        ? static_cast<std::time_t>(hdr.created_unix_ts)
        : std::time(nullptr);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &tt);
#else
    localtime_r(&tt, &tm_buf);
#endif
    char ts[32]{};
    std::snprintf(ts, sizeof(ts), "%04d%02d%02d_%02d%02d%02d",
                  tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday,
                  tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec);

    const std::string p1 = sanitize_file_token(hdr.p1_nick, "P1");
    const std::string p2 = sanitize_file_token(hdr.p2_nick, "CPU");
    const char* mode_tag = (hdr.rules.team_mode != 0u) ? "3v3" : "2v2";
    const char* prefix = (hdr.kind == ReplayKind::TasMovie) ? "tas_"
                       : (hdr.kind == ReplayKind::Manual)   ? "fav_"
                                                            : "";
    return std::string(prefix) + ts + "_" + p1 + "_vs_" + p2 + "_" + mode_tag + ".xvsrep";
}

bool save_replay_file(
    const std::filesystem::path& path,
    const ReplayData& data,
    std::string* error_out) {
    if (data.frames.size() > kMaxReplayFrames) {
        if (error_out) *error_out = "Replay exceeds max frame limit";
        return false;
    }

    ReplayHeader hdr = data.header;
    hdr.magic = kReplayMagic;
    hdr.version = kReplayVersion;
    hdr.has_initial_state = data.initial_state.has_value() ? 1u : 0u;
    hdr.total_frames = static_cast<u32>(data.frames.size());
    if (hdr.created_unix_ts == 0u) {
        hdr.created_unix_ts = static_cast<u64>(std::time(nullptr));
    }

    std::vector<u8> out;
    out.reserve(4096u);
    serialize_header(out, hdr);

    // Optional initial FullMachineState (zero-RLE compressed)
    if (data.initial_state.has_value()) {
        std::vector<u8> comp;
        comp.reserve(65536u);
        const auto* raw = reinterpret_cast<const u8*>(&(*data.initial_state));
        compress_zero_rle(raw, sizeof(FullMachineState), comp);
        write_u32_le(out, static_cast<u32>(sizeof(FullMachineState)));
        write_u32_le(out, static_cast<u32>(comp.size()));
        out.insert(out.end(), comp.begin(), comp.end());
    }

    // RLE-compressed FrameInput runs: (u16 p1_bits, u16 p2_bits, u16 run_len)
    std::vector<u8> rle;
    rle.reserve(data.frames.size());
    u32 run_count = 0u;
    std::size_t i = 0u;
    while (i < data.frames.size()) {
        const FrameInput cur = data.frames[i];
        std::size_t run = 1u;
        while (i + run < data.frames.size() &&
               data.frames[i + run] == cur &&
               run < 65535u) {
            ++run;
        }
        write_u16_le(rle, cur.p1_bits);
        write_u16_le(rle, cur.p2_bits);
        write_u16_le(rle, static_cast<u16>(run));
        ++run_count;
        i += run;
    }
    write_u32_le(out, run_count);
    out.insert(out.end(), rle.begin(), rle.end());

    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            if (error_out) *error_out = "Failed to open replay temp file for writing";
            return false;
        }
        ofs.write(reinterpret_cast<const char*>(out.data()),
                  static_cast<std::streamsize>(out.size()));
        if (!ofs.good()) {
            if (error_out) *error_out = "Failed to write replay bytes";
            return false;
        }
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        if (error_out) *error_out = "Failed to finalize replay file";
        return false;
    }
    return true;
}

bool load_replay_header(
    const std::filesystem::path& path,
    ReplayHeader& out,
    std::string* error_out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        if (error_out) *error_out = "Failed to open replay file";
        return false;
    }
    std::array<u8, 128> buf{};
    ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    const std::size_t got = static_cast<std::size_t>(ifs.gcount());
    ByteReader r{buf.data(), got, 0u};
    out = ReplayHeader{};
    return deserialize_header(r, out, error_out);
}

bool load_replay_file(
    const std::filesystem::path& path,
    ReplayData& out,
    std::string* error_out) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        if (error_out) *error_out = "Failed to open replay file";
        return false;
    }
    const std::streamoff fsize = ifs.tellg();
    if (fsize < 64 || fsize > 16 * 1024 * 1024) {
        if (error_out) *error_out = "Replay file size out of valid range";
        return false;
    }
    ifs.seekg(0, std::ios::beg);
    std::vector<u8> raw(static_cast<std::size_t>(fsize));
    ifs.read(reinterpret_cast<char*>(raw.data()), fsize);
    if (ifs.gcount() != fsize) {
        if (error_out) *error_out = "Failed to read replay file";
        return false;
    }

    out = ReplayData{};
    ByteReader r{raw.data(), raw.size(), 0u};
    if (!deserialize_header(r, out.header, error_out)) {
        return false;
    }

    if (out.header.has_initial_state != 0u) {
        u32 raw_sz = 0u;
        u32 comp_sz = 0u;
        if (!r.read_u32_le(raw_sz) || !r.read_u32_le(comp_sz) || !r.has(comp_sz)) {
            if (error_out) *error_out = "Replay initial snapshot truncated";
            return false;
        }
        if (raw_sz != static_cast<u32>(sizeof(FullMachineState))) {
            if (error_out) *error_out = "Replay snapshot struct size mismatch (different engine build)";
            return false;
        }
        FullMachineState st{};
        if (!decompress_zero_rle(r.ptr + r.pos, comp_sz,
                                 reinterpret_cast<u8*>(&st), sizeof(FullMachineState))) {
            if (error_out) *error_out = "Replay initial snapshot RLE corrupt";
            return false;
        }
        r.pos += comp_sz;
        if (compute_full_state_crc32(st) != st.checksum_crc32) {
            if (error_out) *error_out = "Replay initial snapshot CRC-32 mismatch";
            return false;
        }
        out.initial_state = st;
    }

    u32 run_count = 0u;
    if (!r.read_u32_le(run_count)) {
        if (error_out) *error_out = "Replay input stream missing run count";
        return false;
    }
    out.frames.clear();
    out.frames.reserve(out.header.total_frames);
    for (u32 ri = 0u; ri < run_count; ++ri) {
        u16 p1 = 0u, p2 = 0u, cnt = 0u;
        if (!r.read_u16_le(p1) || !r.read_u16_le(p2) || !r.read_u16_le(cnt)) {
            if (error_out) *error_out = "Replay input stream truncated";
            return false;
        }
        if (out.frames.size() + static_cast<std::size_t>(cnt) > kMaxReplayFrames) {
            if (error_out) *error_out = "Replay expanded frame count exceeds limit";
            return false;
        }
        for (u16 k = 0u; k < cnt; ++k) {
            out.frames.push_back(FrameInput{p1, p2});
        }
    }
    if (out.frames.size() != out.header.total_frames) {
        if (error_out) *error_out = "Replay frame count mismatch";
        return false;
    }
    return true;
}

std::vector<ReplayListEntry> list_replays(
    const std::filesystem::path& dir,
    std::size_t max_entries) {
    std::vector<ReplayListEntry> out;
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return out;

    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (entry.path().extension() != ".xvsrep") continue;
        ReplayHeader hdr{};
        if (load_replay_header(entry.path(), hdr)) {
            out.push_back(ReplayListEntry{entry.path(), std::move(hdr)});
        }
    }

    std::sort(out.begin(), out.end(), [](const ReplayListEntry& a, const ReplayListEntry& b) {
        if (a.header.created_unix_ts != b.header.created_unix_ts) {
            return a.header.created_unix_ts > b.header.created_unix_ts;
        }
        return a.path.filename().string() > b.path.filename().string();
    });

    if (out.size() > max_entries) {
        out.resize(max_entries);
    }
    return out;
}

std::size_t prune_auto_replays(
    const std::filesystem::path& dir,
    std::size_t max_auto_keep) {
    const auto all = list_replays(dir, 10000u);
    std::size_t auto_seen = 0u;
    std::size_t deleted = 0u;
    std::error_code ec;
    for (const auto& entry : all) {
        const bool is_auto = (entry.header.kind == ReplayKind::AutoArcade ||
                              entry.header.kind == ReplayKind::AutoOnline);
        if (!is_auto) continue; // Permanently protect Manual & TasMovie replays!
        ++auto_seen;
        if (auto_seen > max_auto_keep) {
            if (std::filesystem::remove(entry.path, ec)) {
                ++deleted;
            }
        }
    }
    return deleted;
}

void ReplayRecorder::start(const ReplayHeader& hdr, const FullMachineState* initial_state) {
    data_ = ReplayData{};
    data_.header = hdr;
    data_.header.magic = kReplayMagic;
    data_.header.version = kReplayVersion;
    if (data_.header.created_unix_ts == 0u) {
        data_.header.created_unix_ts = static_cast<u64>(std::time(nullptr));
    }
    if (initial_state != nullptr) {
        data_.initial_state = *initial_state;
        data_.header.has_initial_state = 1u;
    } else {
        data_.initial_state.reset();
        data_.header.has_initial_state = 0u;
    }
    data_.frames.reserve(7200u);
    recording_ = true;
}

void ReplayRecorder::record_frame(FrameInput fi) {
    if (!recording_) return;
    if (data_.frames.size() >= kMaxReplayFrames) return;
    data_.frames.push_back(fi);
}

void ReplayRecorder::update_teams(
    const std::array<u16, 3>& p1_chars,
    const std::array<u16, 3>& p2_chars) noexcept {
    if (!recording_) return;
    data_.header.p1_chars = p1_chars;
    data_.header.p2_chars = p2_chars;
}

bool ReplayRecorder::finish_and_save(
    const std::filesystem::path& dir,
    u32 final_crc32,
    std::size_t max_auto_keep,
    u32 min_frames,
    std::filesystem::path* saved_path_out) {
    if (!recording_) return false;
    recording_ = false;
    if (data_.frames.size() < static_cast<std::size_t>(min_frames)) {
        data_ = ReplayData{};
        return false;
    }
    data_.header.total_frames = static_cast<u32>(data_.frames.size());
    data_.header.final_crc32 = final_crc32;
    const std::filesystem::path full_path = dir / make_replay_filename(data_.header);
    const bool ok = save_replay_file(full_path, data_);
    if (ok) {
        if (data_.header.kind == ReplayKind::AutoArcade ||
            data_.header.kind == ReplayKind::AutoOnline) {
            (void)prune_auto_replays(dir, max_auto_keep);
        }
        if (saved_path_out) *saved_path_out = full_path;
    }
    data_ = ReplayData{};
    return ok;
}

void ReplayRecorder::discard() noexcept {
    recording_ = false;
    data_ = ReplayData{};
}

} // namespace xmvsf::net
