// 只做计数/时间范围检查，不解官方 payload。用于验收和排查录制文件。
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

#include "record/reader.hpp"

namespace {

namespace record = teleop::record;

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "Usage: %s FILE.pb.zst [FILE...]\n", argv[0]);
        return 2;
    }

    int failed = 0;
    for (int i = 1; i < argc; ++i) {
        auto result = record::read_records(argv[i]);
        if (!result) {
            std::fprintf(
                stderr, "%s: read failed (%s)\n", argv[i],
                std::string{teleop::core::error_code_name(result.error().code)}.c_str());
            failed = 1;
            continue;
        }
        std::uint64_t up = 0;
        std::uint64_t down = 0;
        std::uint64_t markers = 0;
        std::int64_t first_ns = 0;
        std::int64_t last_ns = 0;
        for (const auto& item : result->records) {
            if (item.direction() == record::DIRECTION_UP) {
                ++up;
            } else if (item.direction() == record::DIRECTION_DOWN) {
                ++down;
            } else {
                ++markers;
            }
            if (first_ns == 0 || item.t_mono_ns() < first_ns) {
                first_ns = item.t_mono_ns();
            }
            if (item.t_mono_ns() > last_ns) {
                last_ns = item.t_mono_ns();
            }
        }
        std::printf(
            "%s records=%zu up=%llu down=%llu markers=%llu truncated=%d span_ms=%lld\n", argv[i],
            result->records.size(), static_cast<unsigned long long>(up),
            static_cast<unsigned long long>(down), static_cast<unsigned long long>(markers),
            result->truncated ? 1 : 0, static_cast<long long>((last_ns - first_ns) / 1'000'000));
    }
    return failed;
}
