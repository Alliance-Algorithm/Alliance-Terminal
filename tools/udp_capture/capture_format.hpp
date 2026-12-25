#pragma once

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <unistd.h>

#include "core/error.hpp"

namespace terminal::tools::udp_capture {

inline constexpr std::array<std::byte, 4> kCaptureMagic{
    std::byte{'A'},
    std::byte{'T'},
    std::byte{'U'},
    std::byte{'C'},
};
inline constexpr std::uint16_t kCaptureVersion = 1;
inline constexpr std::size_t kFileHeaderBytes = 32;
inline constexpr std::size_t kPacketHeaderBytes = 20;
inline constexpr std::size_t kMaxUdpPayloadBytes = 65535;
inline constexpr std::size_t kFileBufferBytes = 256U * 1024U;

struct FileHeader {
    std::uint16_t version = kCaptureVersion;
    std::uint16_t listen_port = 3334;
    std::int64_t start_mono_ns = 0;
    std::int64_t start_realtime_ns = 0;
    std::uint32_t flags = 0;
    std::uint32_t rcvbuf_bytes = 0;
};

struct PacketHeader {
    std::int64_t t_mono_ns = 0;
    std::uint32_t src_ipv4 = 0; // 大端数值，例如 192.168.1.10 -> 0xC0A8010A
    std::uint16_t src_port = 0;
    std::uint16_t payload_bytes = 0;
    std::uint32_t kernel_drops = 0;
};

struct PacketRecord {
    PacketHeader header{};
    std::vector<std::byte> payload;
};

namespace detail {

inline std::uint16_t read_be16(const std::byte* data) noexcept {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(data[0])) << 8U)
        | static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(data[1])));
}

inline std::uint32_t read_be32(const std::byte* data) noexcept {
    return (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[0])) << 24U)
         | (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[1])) << 16U)
         | (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[2])) << 8U)
         | static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[3]));
}

inline std::uint64_t read_be64(const std::byte* data) noexcept {
    return (static_cast<std::uint64_t>(read_be32(data)) << 32U)
         | static_cast<std::uint64_t>(read_be32(data + 4));
}

inline void write_be16(std::byte* out, std::uint16_t value) noexcept {
    out[0] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    out[1] = static_cast<std::byte>(value & 0xFFU);
}

inline void write_be32(std::byte* out, std::uint32_t value) noexcept {
    out[0] = static_cast<std::byte>((value >> 24U) & 0xFFU);
    out[1] = static_cast<std::byte>((value >> 16U) & 0xFFU);
    out[2] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    out[3] = static_cast<std::byte>(value & 0xFFU);
}

inline void write_be64(std::byte* out, std::uint64_t value) noexcept {
    write_be32(out, static_cast<std::uint32_t>(value >> 32U));
    write_be32(out + 4, static_cast<std::uint32_t>(value & 0xFFFFFFFFULL));
}

struct FileCloser {
    void operator()(std::FILE* file) const noexcept {
        if (file != nullptr) {
            std::fclose(file);
        }
    }
};

using UniqueFile = std::unique_ptr<std::FILE, FileCloser>;

} // namespace detail

inline std::string format_ipv4(std::uint32_t ipv4) {
    char buf[32]{};
    std::snprintf(
        buf, sizeof(buf), "%u.%u.%u.%u", (ipv4 >> 24U) & 0xFFU, (ipv4 >> 16U) & 0xFFU,
        (ipv4 >> 8U) & 0xFFU, ipv4 & 0xFFU);
    return std::string{buf};
}

inline std::array<std::byte, kFileHeaderBytes>
    encode_file_header(const FileHeader& header) noexcept {
    std::array<std::byte, kFileHeaderBytes> raw{};
    std::memcpy(raw.data(), kCaptureMagic.data(), kCaptureMagic.size());
    detail::write_be16(raw.data() + 4, header.version);
    detail::write_be16(raw.data() + 6, header.listen_port);
    detail::write_be64(raw.data() + 8, static_cast<std::uint64_t>(header.start_mono_ns));
    detail::write_be64(raw.data() + 16, static_cast<std::uint64_t>(header.start_realtime_ns));
    detail::write_be32(raw.data() + 24, header.flags);
    detail::write_be32(raw.data() + 28, header.rcvbuf_bytes);
    return raw;
}

inline core::Result<FileHeader> decode_file_header(std::span<const std::byte> raw) noexcept {
    if (raw.size() < kFileHeaderBytes) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Truncated, "capture file header truncated"));
    }
    if (std::memcmp(raw.data(), kCaptureMagic.data(), kCaptureMagic.size()) != 0) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Protocol, "invalid capture file magic"));
    }
    FileHeader header{};
    header.version = detail::read_be16(raw.data() + 4);
    if (header.version != kCaptureVersion) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Unsupported, "unsupported capture version"));
    }
    header.listen_port = detail::read_be16(raw.data() + 6);
    header.start_mono_ns = static_cast<std::int64_t>(detail::read_be64(raw.data() + 8));
    header.start_realtime_ns = static_cast<std::int64_t>(detail::read_be64(raw.data() + 16));
    header.flags = detail::read_be32(raw.data() + 24);
    header.rcvbuf_bytes = detail::read_be32(raw.data() + 28);
    return header;
}

inline std::array<std::byte, kPacketHeaderBytes>
    encode_packet_header(const PacketHeader& header) noexcept {
    std::array<std::byte, kPacketHeaderBytes> raw{};
    detail::write_be64(raw.data(), static_cast<std::uint64_t>(header.t_mono_ns));
    detail::write_be32(raw.data() + 8, header.src_ipv4);
    detail::write_be16(raw.data() + 12, header.src_port);
    detail::write_be16(raw.data() + 14, header.payload_bytes);
    detail::write_be32(raw.data() + 16, header.kernel_drops);
    return raw;
}

inline core::Result<PacketHeader> decode_packet_header(std::span<const std::byte> raw) noexcept {
    if (raw.size() < kPacketHeaderBytes) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Truncated, "packet header truncated"));
    }
    PacketHeader header{};
    header.t_mono_ns = static_cast<std::int64_t>(detail::read_be64(raw.data()));
    header.src_ipv4 = detail::read_be32(raw.data() + 8);
    header.src_port = detail::read_be16(raw.data() + 12);
    header.payload_bytes = detail::read_be16(raw.data() + 14);
    header.kernel_drops = detail::read_be32(raw.data() + 16);
    return header;
}

// 流式顺序写入器：单线程使用，支持周期 flush 与正常退出 fsync。
class CaptureWriter {
public:
    CaptureWriter() = default;

    CaptureWriter(const CaptureWriter&) = delete;
    CaptureWriter& operator=(const CaptureWriter&) = delete;
    CaptureWriter(CaptureWriter&&) noexcept = default;
    CaptureWriter& operator=(CaptureWriter&&) noexcept = default;

    static core::Result<CaptureWriter> open(const std::string& path, const FileHeader& header) {
        if (path.empty()) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::InvalidArgument, "empty output path"));
        }
        detail::UniqueFile file{std::fopen(path.c_str(), "wb")};
        if (!file) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "fopen capture file failed", errno));
        }

        CaptureWriter writer{};
        writer.io_buffer_.resize(kFileBufferBytes);
        std::setvbuf(file.get(), writer.io_buffer_.data(), _IOFBF, writer.io_buffer_.size());
        writer.file_ = std::move(file);

        const auto raw_header = encode_file_header(header);
        if (std::fwrite(raw_header.data(), 1, raw_header.size(), writer.file_.get())
            != raw_header.size()) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "write capture header failed", errno));
        }
        writer.bytes_written_ = raw_header.size();
        if (auto flushed = writer.flush(); !flushed) {
            return tl::make_unexpected(flushed.error());
        }
        return writer;
    }

    core::Result<void>
        write_packet(const PacketHeader& header, std::span<const std::byte> payload) {
        if (!file_) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Closed, "capture writer closed"));
        }
        if (payload.size() > kMaxUdpPayloadBytes) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::TooLarge, "udp payload exceeds 65535 bytes"));
        }
        PacketHeader checked = header;
        checked.payload_bytes = static_cast<std::uint16_t>(payload.size());
        const auto raw_hdr = encode_packet_header(checked);
        if (std::fwrite(raw_hdr.data(), 1, raw_hdr.size(), file_.get()) != raw_hdr.size()) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "write packet header failed", errno));
        }
        if (!payload.empty()
            && std::fwrite(payload.data(), 1, payload.size(), file_.get()) != payload.size()) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "write packet payload failed", errno));
        }
        ++packets_written_;
        bytes_written_ += raw_hdr.size() + payload.size();
        return {};
    }

    core::Result<void> flush() {
        if (!file_) {
            return {};
        }
        if (std::fflush(file_.get()) != 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "fflush capture file failed", errno));
        }
        return {};
    }

    core::Result<void> close(bool sync_disk = true) {
        if (!file_) {
            return {};
        }
        if (auto flushed = flush(); !flushed) {
            file_.reset();
            return flushed;
        }
        if (sync_disk) {
            const int fd = ::fileno(file_.get());
            if (fd >= 0 && ::fsync(fd) != 0) {
                const int saved = errno;
                file_.reset();
                return tl::make_unexpected(
                    core::make_error(core::ErrorCode::Io, "fsync capture file failed", saved));
            }
        }
        std::FILE* raw = file_.release();
        if (std::fclose(raw) != 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "fclose capture file failed", errno));
        }
        return {};
    }

    [[nodiscard]] std::uint64_t packets_written() const noexcept { return packets_written_; }
    [[nodiscard]] std::uint64_t bytes_written() const noexcept { return bytes_written_; }

private:
    detail::UniqueFile file_;
    std::vector<char> io_buffer_;
    std::uint64_t packets_written_ = 0;
    std::uint64_t bytes_written_ = 0;
};

// 容错顺序读取器：遇到崩溃截断的尾部残缺记录时返回 false 并置
// truncated_tail()，保留之前所有完整包。
class CaptureReader {
public:
    CaptureReader() = default;

    CaptureReader(const CaptureReader&) = delete;
    CaptureReader& operator=(const CaptureReader&) = delete;
    CaptureReader(CaptureReader&&) noexcept = default;
    CaptureReader& operator=(CaptureReader&&) noexcept = default;

    static core::Result<CaptureReader> open(const std::string& path) {
        if (path.empty()) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::InvalidArgument, "empty input path"));
        }
        detail::UniqueFile file{std::fopen(path.c_str(), "rb")};
        if (!file) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "fopen capture file failed", errno));
        }

        CaptureReader reader{};
        reader.io_buffer_.resize(kFileBufferBytes);
        std::setvbuf(file.get(), reader.io_buffer_.data(), _IOFBF, reader.io_buffer_.size());

        std::array<std::byte, kFileHeaderBytes> raw_header{};
        const std::size_t got = std::fread(raw_header.data(), 1, raw_header.size(), file.get());
        if (got != raw_header.size()) {
            if (std::ferror(file.get()) != 0) {
                return tl::make_unexpected(
                    core::make_error(core::ErrorCode::Io, "read capture header failed", errno));
            }
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Truncated, "capture file shorter than 32B"));
        }
        auto decoded = decode_file_header(raw_header);
        if (!decoded) {
            return tl::make_unexpected(decoded.error());
        }
        reader.header_ = *decoded;
        reader.file_ = std::move(file);
        return reader;
    }

    // 返回 true 表示成功读出一条完整记录；返回 false 表示到达 EOF（或尾部截断，见
    // truncated_tail()）。
    core::Result<bool> read_next(PacketRecord& out) {
        if (!file_) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Closed, "capture reader closed"));
        }
        std::array<std::byte, kPacketHeaderBytes> raw_hdr{};
        const std::size_t got_hdr = std::fread(raw_hdr.data(), 1, raw_hdr.size(), file_.get());
        if (got_hdr == 0) {
            if (std::ferror(file_.get()) != 0) {
                return tl::make_unexpected(
                    core::make_error(core::ErrorCode::Io, "read packet header failed", errno));
            }
            return false;
        }
        if (got_hdr < raw_hdr.size()) {
            if (std::ferror(file_.get()) != 0) {
                return tl::make_unexpected(
                    core::make_error(core::ErrorCode::Io, "read packet header failed", errno));
            }
            truncated_tail_ = true;
            truncated_tail_bytes_ = got_hdr;
            return false;
        }

        auto decoded = decode_packet_header(raw_hdr);
        if (!decoded) {
            return tl::make_unexpected(decoded.error());
        }
        out.header = *decoded;
        out.payload.resize(out.header.payload_bytes);
        if (out.header.payload_bytes > 0) {
            const std::size_t got_body =
                std::fread(out.payload.data(), 1, out.payload.size(), file_.get());
            if (got_body < out.payload.size()) {
                if (std::ferror(file_.get()) != 0) {
                    return tl::make_unexpected(
                        core::make_error(core::ErrorCode::Io, "read packet payload failed", errno));
                }
                out.payload.clear();
                truncated_tail_ = true;
                truncated_tail_bytes_ = got_hdr + got_body;
                return false;
            }
        }
        ++packets_read_;
        return true;
    }

    core::Result<void> rewind() {
        if (!file_) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Closed, "capture reader closed"));
        }
        if (std::fseek(file_.get(), static_cast<long>(kFileHeaderBytes), SEEK_SET) != 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "rewind capture file failed", errno));
        }
        std::clearerr(file_.get());
        truncated_tail_ = false;
        truncated_tail_bytes_ = 0;
        packets_read_ = 0;
        return {};
    }

    [[nodiscard]] const FileHeader& file_header() const noexcept { return header_; }
    [[nodiscard]] bool truncated_tail() const noexcept { return truncated_tail_; }
    [[nodiscard]] std::size_t truncated_tail_bytes() const noexcept {
        return truncated_tail_bytes_;
    }
    [[nodiscard]] std::uint64_t packets_read() const noexcept { return packets_read_; }

private:
    detail::UniqueFile file_;
    std::vector<char> io_buffer_;
    FileHeader header_{};
    bool truncated_tail_ = false;
    std::size_t truncated_tail_bytes_ = 0;
    std::uint64_t packets_read_ = 0;
};

} // namespace terminal::tools::udp_capture
