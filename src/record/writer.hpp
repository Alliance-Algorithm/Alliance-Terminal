#pragma once

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <utility>

#include <fcntl.h>
#include <unistd.h>
#include <zstd.h>

#include "core/error.hpp"
#include "record.pb.h"
#include "record/format.hpp"

namespace terminal::record {

// 单文件写入器：16B 文件头 + 重复 [u32 LE 长度 + Record]，zstd 流式压缩。
// 非线程安全；由 Recorder 写盘线程独占。
class Writer {
public:
    explicit Writer(std::string path)
        : path_{std::move(path)} {}

    ~Writer() { (void)close(); }

    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;
    Writer(Writer&&) = delete;
    Writer& operator=(Writer&&) = delete;

    core::Result<void> open() {
        if (open_) {
            return {};
        }
        fd_ = ::open(path_.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (fd_ < 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "record open failed", errno));
        }
        cctx_ = ZSTD_createCCtx();
        if (cctx_ == nullptr) {
            ::close(fd_);
            fd_ = -1;
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "zstd create cctx failed"));
        }
        if (ZSTD_isError(ZSTD_CCtx_setParameter(cctx_, ZSTD_c_compressionLevel, 3)) != 0) {
            ZSTD_freeCCtx(cctx_);
            cctx_ = nullptr;
            ::close(fd_);
            fd_ = -1;
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "zstd set compression level failed"));
        }

        // 文件头放入 zstd 流内：文件本身是标准 zstd，可用 zstd -dc 直接解压。
        const auto header = encode_file_header();
        auto res = compress(header.data(), header.size(), ZSTD_e_continue);
        if (!res) {
            ZSTD_freeCCtx(cctx_);
            cctx_ = nullptr;
            ::close(fd_);
            fd_ = -1;
            return res;
        }
        open_ = true;
        return {};
    }

    [[nodiscard]] bool is_open() const noexcept { return open_; }
    [[nodiscard]] std::uint64_t records() const noexcept { return records_; }
    [[nodiscard]] std::uint64_t bytes() const noexcept { return bytes_; }

    core::Result<void> write(const ::terminal::record::Record& record) {
        if (!open_) {
            return tl::make_unexpected(core::make_error(core::ErrorCode::Closed, "writer closed"));
        }
        std::string encoded;
        if (!record.SerializeToString(&encoded)) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Protocol, "record serialize failed"));
        }
        if (encoded.size() > kMaxRecordBytes) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::TooLarge, "record too large"));
        }

        std::string frame;
        frame.resize(4 + encoded.size());
        std::array<std::byte, 4> length{};
        put_u32(length, 0, static_cast<std::uint32_t>(encoded.size()));
        std::memcpy(frame.data(), length.data(), length.size());
        if (!encoded.empty()) {
            std::memcpy(frame.data() + 4, encoded.data(), encoded.size());
        }

        auto result = compress(frame.data(), frame.size(), ZSTD_e_continue);
        if (!result) {
            return result;
        }
        bytes_ += frame.size();
        ++records_;
        ++since_flush_;
        if (since_flush_ >= 64) {
            return flush();
        }
        return {};
    }

    core::Result<void> flush() {
        if (!open_) {
            return tl::make_unexpected(core::make_error(core::ErrorCode::Closed, "writer closed"));
        }
        auto result = compress(nullptr, 0, ZSTD_e_flush);
        if (result) {
            since_flush_ = 0;
            ++flushes_;
        }
        return result;
    }

    core::Result<void> close() {
        if (!open_) {
            if (fd_ >= 0) {
                ::close(fd_);
                fd_ = -1;
            }
            if (cctx_ != nullptr) {
                ZSTD_freeCCtx(cctx_);
                cctx_ = nullptr;
            }
            return {};
        }
        core::Error first_error{};
        auto result = compress(nullptr, 0, ZSTD_e_end);
        if (!result) {
            first_error = result.error();
        }
        if (fd_ >= 0) {
            if (::fsync(fd_) != 0 && first_error.code == core::ErrorCode::None) {
                first_error = core::make_error(core::ErrorCode::Io, "record fsync failed", errno);
            }
            if (::close(fd_) != 0 && first_error.code == core::ErrorCode::None) {
                first_error = core::make_error(core::ErrorCode::Io, "record close failed", errno);
            }
            fd_ = -1;
        }
        if (cctx_ != nullptr) {
            ZSTD_freeCCtx(cctx_);
            cctx_ = nullptr;
        }
        open_ = false;
        if (first_error.code != core::ErrorCode::None) {
            return tl::make_unexpected(first_error);
        }
        return {};
    }

private:
    core::Result<void> write_all(std::span<const std::byte> data) {
        std::size_t written = 0;
        while (written < data.size()) {
            const auto result = ::write(fd_, data.data() + written, data.size() - written);
            if (result < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return tl::make_unexpected(
                    core::make_error(core::ErrorCode::Io, "record write failed", errno));
            }
            if (result == 0) {
                return tl::make_unexpected(
                    core::make_error(core::ErrorCode::Io, "record write returned zero"));
            }
            written += static_cast<std::size_t>(result);
        }
        return {};
    }

    core::Result<void> compress(const void* data, std::size_t size, ZSTD_EndDirective mode) {
        ZSTD_inBuffer input{data, size, 0};
        for (;;) {
            ZSTD_outBuffer output{out_.data(), out_.size(), 0};
            const auto remaining = ZSTD_compressStream2(cctx_, &output, &input, mode);
            if (ZSTD_isError(remaining) != 0) {
                return tl::make_unexpected(
                    core::make_error(core::ErrorCode::Io, "zstd compress failed"));
            }
            if (output.pos > 0) {
                auto result = write_all(std::span<const std::byte>{
                    reinterpret_cast<const std::byte*>(out_.data()), output.pos});
                if (!result) {
                    return result;
                }
            }
            if (mode == ZSTD_e_continue && input.pos == input.size) {
                return {};
            }
            if (remaining == 0) {
                return {};
            }
        }
    }

    std::string path_;
    int fd_{-1};
    ZSTD_CCtx* cctx_{nullptr};
    std::array<char, 64 * 1024> out_{};
    std::uint64_t records_{0};
    std::uint64_t bytes_{0};
    std::uint64_t flushes_{0};
    std::size_t since_flush_{0};
    bool open_{false};
};

} // namespace terminal::record
