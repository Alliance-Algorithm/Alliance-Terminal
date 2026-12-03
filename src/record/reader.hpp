#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <zstd.h>

#include "core/error.hpp"
#include "record.pb.h"
#include "record/format.hpp"

namespace teleop::record {

struct ReadResult {
    std::vector<::teleop::record::Record> records;
    bool truncated{false};
};

// B4 的 reader 面向测试 / record-dump：整个文件解压到内存后再解析。
// M4 回放需要流式读取时再拆出迭代器接口。
inline core::Result<ReadResult> read_records(std::string_view path) {
    std::ifstream input{std::string{path}, std::ios::binary};
    if (!input) {
        return tl::make_unexpected(core::make_error(core::ErrorCode::Io, "record open failed"));
    }

    // zstd 帧 magic：0x28 B5 2F FD；用于区分“截断的合法文件”和完全不是 zstd 的文件。
    std::array<unsigned char, 4> magic{};
    input.read(reinterpret_cast<char*>(magic.data()), static_cast<std::streamsize>(magic.size()));
    const bool looks_like_zstd = input.gcount() == static_cast<std::streamsize>(magic.size())
                              && magic[0] == 0x28 && magic[1] == 0xB5 && magic[2] == 0x2F
                              && magic[3] == 0xFD;
    input.clear();
    input.seekg(0);

    ZSTD_DStream* stream = ZSTD_createDStream();
    if (stream == nullptr) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "zstd decompress init failed"));
    }
    const auto init_result = ZSTD_initDStream(stream);
    if (ZSTD_isError(init_result) != 0) {
        ZSTD_freeDStream(stream);
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "zstd decompress init failed"));
    }

    std::string decompressed;
    std::array<char, 64 * 1024> in_buffer{};
    std::array<char, 64 * 1024> out_buffer{};
    bool zstd_truncated = false;
    bool zstd_error = false;
    bool frame_complete = false;

    for (;;) {
        input.read(in_buffer.data(), static_cast<std::streamsize>(in_buffer.size()));
        const auto read = input.gcount();
        if (read <= 0) {
            break;
        }
        ZSTD_inBuffer in{in_buffer.data(), static_cast<std::size_t>(read), 0};
        for (;;) {
            ZSTD_outBuffer out{out_buffer.data(), out_buffer.size(), 0};
            const auto remaining = ZSTD_decompressStream(stream, &out, &in);
            if (ZSTD_isError(remaining) != 0) {
                // 崩溃写盘会留下截断的 zstd 尾；保留已解出的完整记录，标记 truncated。
                zstd_error = true;
                zstd_truncated = true;
                break;
            }
            decompressed.append(out_buffer.data(), out.pos);
            if (decompressed.size() > 512U * 1024U * 1024U) {
                ZSTD_freeDStream(stream);
                return tl::make_unexpected(
                    core::make_error(core::ErrorCode::TooLarge, "record too large"));
            }

            // remaining == 0 表示当前帧已在本次调用中完整结束。若输入已耗尽，
            // 不应再拿空输入去探测下一帧，否则会丢掉“帧已结束”的状态。
            frame_complete = remaining == 0;
            if (in.pos < in.size) {
                continue;
            }
            if (frame_complete) {
                break;
            }

            // 帧未结束且输出已满：继续取同一输入缓冲区中的已解码数据。
            // 输出未满但仍需输入时，回到外层读下一批，不能据此判截断。
            if (out.pos == out.size) {
                continue;
            }
            break;
        }
        if (zstd_error) {
            break;
        }
    }
    if (!zstd_error) {
        zstd_truncated = !frame_complete;
    }
    if (input.bad() && !zstd_error) {
        ZSTD_freeDStream(stream);
        return tl::make_unexpected(core::make_error(core::ErrorCode::Io, "record read failed"));
    }
    ZSTD_freeDStream(stream);

    const auto bytes = std::span<const std::byte>{
        reinterpret_cast<const std::byte*>(decompressed.data()), decompressed.size()};
    if (bytes.size() < kFileHeaderBytes) {
        if (looks_like_zstd) {
            ReadResult truncated_result{};
            truncated_result.truncated = true;
            return truncated_result;
        }
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Truncated, "record header truncated"));
    }
    if (!valid_file_header(bytes.first(kFileHeaderBytes))) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Protocol, "record header invalid"));
    }

    ReadResult result{};
    result.truncated = zstd_truncated;
    std::size_t offset = kFileHeaderBytes;
    while (offset + 4 <= bytes.size()) {
        const auto length = get_u32(bytes, offset);
        if (length > kMaxRecordBytes) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::TooLarge, "record length too large"));
        }
        if (offset + 4 + length > bytes.size()) {
            result.truncated = true;
            break;
        }
        ::teleop::record::Record record;
        if (!record.ParseFromArray(bytes.data() + offset + 4, static_cast<int>(length))) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Protocol, "record parse failed"));
        }
        result.records.push_back(std::move(record));
        offset += 4 + length;
    }
    if (offset < bytes.size()) {
        result.truncated = true;
    }
    return result;
}

} // namespace teleop::record
