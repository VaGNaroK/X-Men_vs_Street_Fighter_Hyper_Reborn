#include "xmvsf/debug/machine_trace.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace xmvsf;

namespace {

const char* kind_name(u8 kind) noexcept {
    switch (static_cast<debug::TraceKind>(kind)) {
        case debug::TraceKind::Frame:    return "FRAME";
        case debug::TraceKind::Input:    return "INPUT";
        case debug::TraceKind::Dispatch: return "DISP";
        case debug::TraceKind::Fighter:  return "FIGHT";
        case debug::TraceKind::Team:     return "TEAM";
        case debug::TraceKind::Hook:     return "HOOK";
        case debug::TraceKind::Sprite:   return "SPRITE";
        case debug::TraceKind::Damage:   return "DAMAGE";
        case debug::TraceKind::Stall:    return "STALL";
        case debug::TraceKind::None:
        default:                         return "?????";
    }
}

void print_usage(const char* argv0) {
    std::cout << "Usage: " << argv0 << " <trace.bin> [options]\n"
              << "Options:\n"
              << "  --frame N        Only records at frame N\n"
              << "  --from N         Only frames >= N\n"
              << "  --to N           Only frames <= N\n"
              << "  --filter NAME    FRAME|INPUT|DISP|FIGHT|TEAM|HOOK|SPRITE|DAMAGE|STALL\n"
              << "  --stalls         Only STALL records + summary\n"
              << "  --csv            CSV output instead of human readable\n"
              << "  --limit N        Print at most N records (default 200)\n";
}

u32 word4(u64 v, int shift) noexcept {
    return static_cast<u32>((v >> shift) & 0xFFFFu);
}

void print_record(const debug::TraceRecord& r, bool csv) noexcept {
    const char* name = kind_name(r.kind);
    if (csv) {
        std::printf("%u,%llu", r.kind, static_cast<unsigned long long>(r.frame));
        for (u64 v : r.v) std::printf(",%llu", static_cast<unsigned long long>(v));
        std::printf("\n");
        return;
    }

    switch (static_cast<debug::TraceKind>(r.kind)) {
        case debug::TraceKind::Frame:
            std::printf("FRAME f=%llu p1=%u p2=%u crc=%u cycles=%llu native=%llu fallback=%llu mode=%u/%u team=%u\n",
                static_cast<unsigned long long>(r.frame), static_cast<unsigned>(r.v[0]),
                static_cast<unsigned>(r.v[1]), static_cast<unsigned>(r.v[2]),
                static_cast<unsigned long long>(r.v[3]), static_cast<unsigned long long>(r.v[4]),
                static_cast<unsigned long long>(r.v[5]), static_cast<unsigned>(r.v[6] >> 8u),
                static_cast<unsigned>(r.v[6] & 0xFFu), static_cast<unsigned>(r.v[7]));
            break;
        case debug::TraceKind::Input:
            std::printf("INPUT f=%llu raw=%04X/%04X effective=%04X/%04X\n",
                static_cast<unsigned long long>(r.frame), static_cast<unsigned>(r.v[0]),
                static_cast<unsigned>(r.v[2]), static_cast<unsigned>(r.v[1]),
                static_cast<unsigned>(r.v[3]));
            break;
        case debug::TraceKind::Dispatch:
            std::printf("DISP  f=%llu pc=%06X spent=%llu d0..3=%04X/%04X/%04X/%04X a6=%04X a7=%04X sr=%04X %s\n",
                static_cast<unsigned long long>(r.frame), static_cast<unsigned>(r.v[0]),
                static_cast<unsigned long long>(r.v[1]), word4(r.v[2], 0), word4(r.v[2], 16),
                word4(r.v[2], 32), word4(r.v[2], 48), word4(r.v[5], 32), word4(r.v[5], 48),
                static_cast<unsigned>(r.v[6]), r.v[7] != 0u ? "INTERP" : "NATIVE");
            break;
        case debug::TraceKind::Fighter:
            std::printf("FIGHT f=%llu slot=%06X active=%u cid=%04X $4=%04X a0=%02X prev=%02X d6=%02X 259=%02X inv=%02X hp=%04X pos=%d,%d anim=%06X frm=%02X pal=%02X/%02X\n",
                static_cast<unsigned long long>(r.frame), static_cast<unsigned>(r.v[0]),
                static_cast<unsigned>(r.v[1] & 0xFFu), static_cast<unsigned>(r.v[2] & 0xFFFFu),
                static_cast<unsigned>(word4(r.v[7], 32)) | (static_cast<unsigned>(word4(r.v[7], 48)) << 16u),
                static_cast<unsigned>((r.v[1] >> 16u) & 0xFFu), static_cast<unsigned>((r.v[1] >> 24u) & 0xFFu),
                static_cast<unsigned>((r.v[1] >> 32u) & 0xFFu), static_cast<unsigned>((r.v[1] >> 40u) & 0xFFu),
                static_cast<unsigned>((r.v[1] >> 48u) & 0xFFu), static_cast<unsigned>((r.v[2] >> 16u) & 0xFFFFu),
                static_cast<int>(static_cast<i16>(static_cast<u16>(r.v[3] & 0xFFFFu))),
                static_cast<int>(static_cast<i16>(static_cast<u16>(r.v[3] >> 16u))),
                static_cast<unsigned>(r.v[4]), static_cast<unsigned>(r.v[1] >> 56u),
                static_cast<unsigned>(r.v[7] & 0xFFu), static_cast<unsigned>((r.v[7] >> 8u) & 0xFFu));
            break;
        case debug::TraceKind::Team:
            std::printf("TEAM  f=%llu t=%u active=%u flash=%u parts=%u p2=%u hits=%u exit=%u point=%u a1=%u slots=%u/%u roles=%u/%u/%u hp=%u/%u/%u mask=%u\n",
                static_cast<unsigned long long>(r.frame), static_cast<unsigned>(r.v[0]),
                static_cast<unsigned>(r.v[1] & 0xFFu), static_cast<unsigned>((r.v[1] >> 8u) & 0xFFu),
                static_cast<unsigned>((r.v[1] >> 16u) & 0xFFu), static_cast<unsigned>((r.v[1] >> 24u) & 0xFFu),
                static_cast<unsigned>((r.v[1] >> 32u) & 0xFFu), static_cast<unsigned>((r.v[1] >> 48u) & 0xFFu),
                static_cast<unsigned>(r.v[2] & 0xFFu), static_cast<unsigned>((r.v[2] >> 8u) & 0xFFu),
                static_cast<unsigned>((r.v[2] >> 16u) & 0xFFu), static_cast<unsigned>((r.v[2] >> 24u) & 0xFFu),
                static_cast<unsigned>((r.v[2] >> 32u) & 0xFFu), static_cast<unsigned>((r.v[2] >> 40u) & 0xFFu),
                static_cast<unsigned>((r.v[2] >> 48u) & 0xFFu),
                static_cast<unsigned>(r.v[3] & 0xFFFFu), static_cast<unsigned>((r.v[3] >> 16u) & 0xFFFFu),
                static_cast<unsigned>((r.v[3] >> 32u) & 0xFFFFu), static_cast<unsigned>(r.v[5]));
            break;
        case debug::TraceKind::Hook:
            std::printf("HOOK  f=%llu %s mask=%u slot=%06X target=%06X cycles=%llu spent=%llu yield=%u active=%u\n",
                static_cast<unsigned long long>(r.frame), r.v[0] != 0u ? "draw" : "tick",
                static_cast<unsigned>(r.v[1]), static_cast<unsigned>(r.v[2]), static_cast<unsigned>(r.v[3]),
                static_cast<unsigned long long>(r.v[4]), static_cast<unsigned long long>(r.v[5]),
                static_cast<unsigned>(r.v[6]), static_cast<unsigned>(r.v[7]));
            break;
        case debug::TraceKind::Sprite:
            std::printf("SPRITE f=%llu slot=%06X anim=%06X frm=%02X sort=%04X queue=%08X cram=%06X pal=%04X\n",
                static_cast<unsigned long long>(r.frame), static_cast<unsigned>(r.v[0]),
                static_cast<unsigned>(r.v[1]), static_cast<unsigned>(r.v[2]),
                static_cast<unsigned>(r.v[3]), static_cast<unsigned>(r.v[4]),
                static_cast<unsigned>(r.v[6]), static_cast<unsigned>(r.v[7]));
            break;
        case debug::TraceKind::Damage:
            std::printf("DAMAGE f=%llu team=%u target=%06X raw=%llu refund=%llu final=%llu hitstun=%llu hits=%llu\n",
                static_cast<unsigned long long>(r.frame), static_cast<unsigned>(r.v[0]),
                static_cast<unsigned>(r.v[1]), static_cast<unsigned long long>(r.v[2]),
                static_cast<unsigned long long>(r.v[3]), static_cast<unsigned long long>(r.v[4]),
                static_cast<unsigned long long>(r.v[5]), static_cast<unsigned long long>(r.v[6]));
            break;
        case debug::TraceKind::Stall:
            std::printf("STALL f=%llu pc=%06X spent=%llu recent=%06X/%06X/%06X/%06X/%06X/%06X\n",
                static_cast<unsigned long long>(r.frame), static_cast<unsigned>(r.v[0]),
                static_cast<unsigned long long>(r.v[1]), static_cast<unsigned>(r.v[2]),
                static_cast<unsigned>(r.v[3]), static_cast<unsigned>(r.v[4]),
                static_cast<unsigned>(r.v[5]), static_cast<unsigned>(r.v[6]),
                static_cast<unsigned>(r.v[7]));
            break;
        default:
            std::printf("%s f=%llu (unknown kind)\n", name, static_cast<unsigned long long>(r.frame));
            break;
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }
    std::string path = argv[1];
    bool only_frame = false, csv = false, stalls_only = false;
    u64 frame = 0u, from = 0u, to = ~0ull;
    std::string filter;
    std::size_t limit = 200u;

    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--frame" && i + 1 < argc) { frame = std::stoull(argv[++i]); only_frame = true; }
        else if (a == "--from" && i + 1 < argc) from = std::stoull(argv[++i]);
        else if (a == "--to" && i + 1 < argc) to = std::stoull(argv[++i]);
        else if (a == "--filter" && i + 1 < argc) filter = argv[++i];
        else if (a == "--limit" && i + 1 < argc) limit = static_cast<std::size_t>(std::stoull(argv[++i]));
        else if (a == "--stalls") stalls_only = true;
        else if (a == "--csv") csv = true;
        else { print_usage(argv[0]); return 1; }
    }

    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::fprintf(stderr, "Cannot open trace: %s\n", path.c_str());
        return 1;
    }
    std::vector<debug::TraceRecord> records;
    debug::TraceRecord r{};
    while (file.read(reinterpret_cast<char*>(&r), sizeof(debug::TraceRecord))) {
        records.push_back(r);
    }
    std::printf("Trace records: %zu (file %s)\n", records.size(), path.c_str());

    std::size_t printed = 0u;
    std::size_t stall_count = 0u;
    for (const auto& rec : records) {
        const char* n = kind_name(rec.kind);
        if (!filter.empty() && filter != n) continue;
        if (only_frame && rec.frame != frame) continue;
        if (rec.frame < from || rec.frame > to) continue;
        if (stalls_only && rec.kind != static_cast<u8>(debug::TraceKind::Stall)) continue;
        if (rec.kind == static_cast<u8>(debug::TraceKind::Stall)) ++stall_count;
        if (printed < limit) {
            print_record(rec, csv);
            ++printed;
        }
    }
    if (stalls_only) std::printf("STALL total: %zu\n", stall_count);
    if (printed >= limit) std::printf("... truncated at --limit %zu\n", limit);
    return 0;
}
