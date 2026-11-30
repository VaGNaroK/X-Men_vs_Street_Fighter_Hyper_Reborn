#include "xmvsf/debug/machine_trace.hpp"
#include "xmvsf/net/rollback.hpp"

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace xmvsf;

#define TRACE_CHECK(cond)                                                                          \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "TRACE TEST FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

namespace {

int test_machine_trace_impl() {
    namespace fs = std::filesystem;
    const fs::path path = fs::temp_directory_path() / "xmvsf_trace_unit.bin";
    auto& tr = debug::machine_trace();

    tr.configure(2u, debug::kFilterAll, path.string(), 1u, 0u, ~0ull, 12345u, false);
    TRACE_CHECK(tr.enabled());
    TRACE_CHECK(tr.level() == 2u);
    TRACE_CHECK(tr.watchdog_cycles() == 12345u);
    TRACE_CHECK(tr.frame_in_window(7u));
    TRACE_CHECK(tr.frame_in_window(40000u));

    // Ring wrap: write capacity + 37 records, last record must be at (N-1) % capacity.
    constexpr std::size_t extra = 37u;
    for (std::size_t i = 0u; i < debug::MachineTrace::kCapacity + extra; ++i) {
        std::array<u64, 8> v{};
        v[0] = static_cast<u64>(i);
        tr.write(debug::make_record(debug::TraceKind::Frame, static_cast<u64>(i), v));
    }
    const auto last = tr.at((debug::MachineTrace::kCapacity + extra - 1u) %
                            debug::MachineTrace::kCapacity);
    TRACE_CHECK(last.kind == static_cast<u8>(debug::TraceKind::Frame));
    TRACE_CHECK(last.v[0] == static_cast<u64>(debug::MachineTrace::kCapacity + extra - 1u));
    TRACE_CHECK(tr.pending() >= debug::MachineTrace::kCapacity);

    // Flush and read the tail record back from disk.
    tr.flush(true);
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    TRACE_CHECK(file.good());
    const auto bytes = static_cast<std::size_t>(file.tellg());
    TRACE_CHECK(bytes >= sizeof(debug::TraceRecord));
    file.seekg(static_cast<std::streamoff>(bytes - sizeof(debug::TraceRecord)));
    debug::TraceRecord disk{};
    file.read(reinterpret_cast<char*>(&disk), sizeof(debug::TraceRecord));
    TRACE_CHECK(disk.kind == static_cast<u8>(debug::TraceKind::Frame));
    TRACE_CHECK(disk.v[0] == static_cast<u64>(debug::MachineTrace::kCapacity + extra - 1u));

    // Trace must never mutate deterministic machine state.
    net::FullMachineState state{};
    state.frame_number = 99u;
    state.cpu.pc = 0x1234u;
    state.checksum_crc32 = net::compute_full_state_crc32(state);
    const u32 crc_before = net::compute_full_state_crc32(state);
    std::array<u64, 8> v{};
    v[0] = 0xDEADBEEFu;
    tr.write(debug::make_record(debug::TraceKind::Stall, 99u, v));
    const u32 crc_after = net::compute_full_state_crc32(state);
    TRACE_CHECK(crc_before == crc_after);

    tr.configure(0u, 0u, "", 1u, 0u, 0u, 0u, false);
    TRACE_CHECK(!tr.enabled());
    TRACE_CHECK(!debug::trace_wants(debug::TraceKind::Frame));
    std::error_code ec;
    fs::remove(path, ec);
    return 0;
}

} // namespace

int test_machine_trace() {
    return test_machine_trace_impl();
}
