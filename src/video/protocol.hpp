#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/error.hpp"

namespace terminal::video {

// 官方 UDP 图传 8 字节大端头与单包/单帧安全边界。
inline constexpr std::size_t kUdpHeaderBytes = 8;
inline constexpr std::size_t kOfficialMaxDatagramBytes = 1400;
inline constexpr std::size_t kOfficialMaxPayloadBytes = kOfficialMaxDatagramBytes - kUdpHeaderBytes;
inline constexpr std::size_t kMaxFrameBytes = 4U * 1024U * 1024U;

// 本地 video.sock（AF_UNIX + SOCK_STREAM）定长 48 字节小端帧头。
inline constexpr std::array<std::byte, 4> kStreamMagic{
    std::byte{'A'},
    std::byte{'V'},
    std::byte{'S'},
    std::byte{'T'},
};
inline constexpr std::uint16_t kStreamVersion = 1;
inline constexpr std::size_t kStreamHeaderBytes = 48;

inline constexpr std::uint16_t kFlagIrap = 1U << 0U;
inline constexpr std::uint16_t kFlagHasParamSets = 1U << 1U;
inline constexpr std::uint16_t kFlagDiscontinuity = 1U << 2U;
inline constexpr std::uint16_t kFlagInjectedParamSets = 1U << 3U;

struct UdpHeader {
    std::uint16_t frame_id{0};
    std::uint16_t frag_index{0};
    std::uint32_t frame_bytes{0};
};

struct StreamFrameHeader {
    std::uint16_t version{kStreamVersion};
    std::uint16_t flags{0};
    std::uint16_t frame_id{0};
    std::uint16_t reserved{0};
    std::uint32_t payload_bytes{0};
    std::int64_t first_pkt_mono_ns{0};
    std::int64_t assembled_mono_ns{0};
    std::int64_t sent_mono_ns{0};
    std::uint64_t seq{0};
};

struct VideoHealthStats {
    std::uint32_t udp_port{0};
    std::uint32_t fps_x10{0};
    std::uint32_t bitrate_kbps{0};
    std::uint64_t packets_received{0};
    std::uint64_t packets_rejected{0};
    std::uint64_t frames_assembled{0};
    std::uint64_t frames_dropped{0};
    std::uint32_t latency_p50_us{0};
    std::uint32_t latency_p99_us{0};
    std::uint32_t active_clients{0};
    std::uint32_t actual_rcvbuf_bytes{0};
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

inline std::uint16_t read_le16(const std::byte* data) noexcept {
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(data[0]))
        | (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(data[1])) << 8U));
}

inline std::uint32_t read_le32(const std::byte* data) noexcept {
    return static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[0]))
         | (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[1])) << 8U)
         | (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[2])) << 16U)
         | (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[3])) << 24U);
}

inline std::uint64_t read_le64(const std::byte* data) noexcept {
    return static_cast<std::uint64_t>(read_le32(data))
         | (static_cast<std::uint64_t>(read_le32(data + 4)) << 32U);
}

inline void write_le16(std::byte* out, std::uint16_t value) noexcept {
    out[0] = static_cast<std::byte>(value & 0xFFU);
    out[1] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

inline void write_le32(std::byte* out, std::uint32_t value) noexcept {
    out[0] = static_cast<std::byte>(value & 0xFFU);
    out[1] = static_cast<std::byte>((value >> 8U) & 0xFFU);
    out[2] = static_cast<std::byte>((value >> 16U) & 0xFFU);
    out[3] = static_cast<std::byte>((value >> 24U) & 0xFFU);
}

inline void write_le64(std::byte* out, std::uint64_t value) noexcept {
    write_le32(out, static_cast<std::uint32_t>(value & 0xFFFFFFFFULL));
    write_le32(out + 4, static_cast<std::uint32_t>(value >> 32U));
}

} // namespace detail

// 模 2^16 有符号差值：正数表示 newer 领先 older，负数表示迟到。
inline constexpr std::int16_t frame_id_diff(std::uint16_t newer, std::uint16_t older) noexcept {
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(newer - older));
}

inline void
    encode_udp_header(std::span<std::byte, kUdpHeaderBytes> out, const UdpHeader& header) noexcept {
    detail::write_be16(out.data(), header.frame_id);
    detail::write_be16(out.data() + 2, header.frag_index);
    detail::write_be32(out.data() + 4, header.frame_bytes);
}

inline core::Result<UdpHeader> decode_udp_header(std::span<const std::byte> datagram) noexcept {
    if (datagram.size() < kUdpHeaderBytes) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Truncated, "udp video datagram shorter than 8B"));
    }
    UdpHeader header{};
    header.frame_id = detail::read_be16(datagram.data());
    header.frag_index = detail::read_be16(datagram.data() + 2);
    header.frame_bytes = detail::read_be32(datagram.data() + 4);
    return header;
}

inline void encode_stream_header(
    std::span<std::byte, kStreamHeaderBytes> out, const StreamFrameHeader& header) noexcept {
    for (std::size_t i = 0; i < kStreamMagic.size(); ++i) {
        out[i] = kStreamMagic[i];
    }
    detail::write_le16(out.data() + 4, header.version);
    detail::write_le16(out.data() + 6, header.flags);
    detail::write_le16(out.data() + 8, header.frame_id);
    detail::write_le16(out.data() + 10, header.reserved);
    detail::write_le32(out.data() + 12, header.payload_bytes);
    detail::write_le64(out.data() + 16, static_cast<std::uint64_t>(header.first_pkt_mono_ns));
    detail::write_le64(out.data() + 24, static_cast<std::uint64_t>(header.assembled_mono_ns));
    detail::write_le64(out.data() + 32, static_cast<std::uint64_t>(header.sent_mono_ns));
    detail::write_le64(out.data() + 40, header.seq);
}

inline core::Result<StreamFrameHeader>
    decode_stream_header(std::span<const std::byte> bytes) noexcept {
    if (bytes.size() < kStreamHeaderBytes) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Truncated, "video stream header truncated"));
    }
    for (std::size_t i = 0; i < kStreamMagic.size(); ++i) {
        if (bytes[i] != kStreamMagic[i]) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Protocol, "video stream magic mismatch"));
        }
    }
    StreamFrameHeader header{};
    header.version = detail::read_le16(bytes.data() + 4);
    if (header.version != kStreamVersion) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Protocol, "video stream version unsupported"));
    }
    header.flags = detail::read_le16(bytes.data() + 6);
    header.frame_id = detail::read_le16(bytes.data() + 8);
    header.reserved = detail::read_le16(bytes.data() + 10);
    header.payload_bytes = detail::read_le32(bytes.data() + 12);
    if (header.payload_bytes == 0 || header.payload_bytes > kMaxFrameBytes) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::TooLarge, "video stream payload length invalid"));
    }
    header.first_pkt_mono_ns = static_cast<std::int64_t>(detail::read_le64(bytes.data() + 16));
    header.assembled_mono_ns = static_cast<std::int64_t>(detail::read_le64(bytes.data() + 24));
    header.sent_mono_ns = static_cast<std::int64_t>(detail::read_le64(bytes.data() + 32));
    header.seq = detail::read_le64(bytes.data() + 40);
    return header;
}

} // namespace terminal::video
