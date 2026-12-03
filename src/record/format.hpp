#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace teleop::record {

// 文件头：8 B magic + u16 version + u16 header_bytes + u32 flags（小端）。
inline constexpr std::array<std::byte, 8> kFileMagic{std::byte{'T'}, std::byte{'L'}, std::byte{'R'},
                                                     std::byte{'E'}, std::byte{'C'}, std::byte{'0'},
                                                     std::byte{'0'}, std::byte{'1'}};
inline constexpr std::uint16_t kFormatVersion = 1;
inline constexpr std::size_t kFileHeaderBytes = 16;
inline constexpr std::uint32_t kMaxRecordBytes = 4 * 1024 * 1024;

inline void put_u16(std::span<std::byte> out, std::size_t offset, std::uint16_t value) {
    out[offset] = static_cast<std::byte>(value & 0xFFU);
    out[offset + 1] = static_cast<std::byte>((value >> 8U) & 0xFFU);
}

inline void put_u32(std::span<std::byte> out, std::size_t offset, std::uint32_t value) {
    for (std::size_t i = 0; i < 4; ++i) {
        out[offset + i] = static_cast<std::byte>((value >> (8U * i)) & 0xFFU);
    }
}

inline std::uint16_t get_u16(std::span<const std::byte> in, std::size_t offset) {
    return static_cast<std::uint16_t>(
        std::to_integer<std::uint8_t>(in[offset])
        | (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(in[offset + 1])) << 8U));
}

inline std::uint32_t get_u32(std::span<const std::byte> in, std::size_t offset) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        value |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(in[offset + i]))
              << (8U * i);
    }
    return value;
}

inline std::array<std::byte, kFileHeaderBytes> encode_file_header() {
    std::array<std::byte, kFileHeaderBytes> out{};
    for (std::size_t i = 0; i < kFileMagic.size(); ++i) {
        out[i] = kFileMagic[i];
    }
    put_u16(out, 8, kFormatVersion);
    put_u16(out, 10, static_cast<std::uint16_t>(kFileHeaderBytes));
    put_u32(out, 12, 0);
    return out;
}

inline bool valid_file_header(std::span<const std::byte> header) {
    if (header.size() < kFileHeaderBytes) {
        return false;
    }
    for (std::size_t i = 0; i < kFileMagic.size(); ++i) {
        if (header[i] != kFileMagic[i]) {
            return false;
        }
    }
    return get_u16(header, 8) == kFormatVersion && get_u16(header, 10) == kFileHeaderBytes;
}

} // namespace teleop::record
