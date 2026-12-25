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

namespace terminal::record {

struct ReadResult {
    std::vector<::terminal::record::Record> records;
    bool truncated{false};
};

// 支持完整文件和 SIGKILL 截断文件的流式 zstd 读回。
inline core::Result<ReadResult> read_records(std::string_view path) {
    std::ifstream input{std::string{path}, std::ios::binary};
    if (!input) {
        return tl::make_unexpected(core::make_error(core::ErrorCode::Io, "record open failed"));
    }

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
    if (ZSTD_isError(ZSTD_initDStream(stream)) != 0) {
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

            frame_complete = remaining == 0;
            if (in.pos < in.size) {
                continue;
            }
            if (frame_complete) {
                break;
            }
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
        ::terminal::record::Record record;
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

} // namespace terminal::record
