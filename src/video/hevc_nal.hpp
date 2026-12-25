#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace terminal::video {

inline constexpr std::uint8_t kNalIrapMin = 16;
inline constexpr std::uint8_t kNalIrapMax = 21;
inline constexpr std::uint8_t kNalVps = 32;
inline constexpr std::uint8_t kNalSps = 33;
inline constexpr std::uint8_t kNalPps = 34;
inline constexpr std::uint8_t kNalAud = 35;
inline constexpr std::uint8_t kNalSeiPrefix = 39;

inline constexpr std::array<std::byte, 4> kAnnexBStartCode4{
    std::byte{0x00},
    std::byte{0x00},
    std::byte{0x00},
    std::byte{0x01},
};

inline constexpr bool is_vcl_nal(std::uint8_t nal_type) noexcept { return nal_type <= 31; }

inline constexpr bool is_irap_nal(std::uint8_t nal_type) noexcept {
    return nal_type >= kNalIrapMin && nal_type <= kNalIrapMax;
}

struct NalRange {
    std::size_t start_code_offset{0};
    std::size_t start_code_bytes{0};
    std::size_t nal_offset{0};
    std::size_t nal_bytes{0};
    std::uint8_t nal_type{0};

    [[nodiscard]] bool valid() const noexcept { return nal_bytes >= 2; }
};

struct FrameNalInfo {
    bool has_vps{false};
    bool has_sps{false};
    bool has_pps{false};
    bool is_irap{false};
    bool has_vcl{false};
    std::size_t nal_count{0};
    NalRange vps{};
    NalRange sps{};
    NalRange pps{};

    [[nodiscard]] bool has_all_param_sets() const noexcept { return has_vps && has_sps && has_pps; }
};

namespace detail {

// 查找从 from 开始的下一个 Annex-B 起始码（00 00 01 或 00 00 00 01）。
inline bool find_start_code(
    std::span<const std::byte> data, std::size_t from, std::size_t& out_offset,
    std::size_t& out_len) noexcept {
    const std::size_t size = data.size();
    if (from + 3 > size) {
        return false;
    }
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(data.data());
    for (std::size_t i = from; i + 2 < size; ++i) {
        if (ptr[i] != 0x00 || ptr[i + 1] != 0x00) {
            continue;
        }
        if (ptr[i + 2] == 0x01) {
            if (i > from && ptr[i - 1] == 0x00) {
                out_offset = i - 1;
                out_len = 4;
            } else {
                out_offset = i;
                out_len = 3;
            }
            return true;
        }
        if (i + 3 < size && ptr[i + 2] == 0x00 && ptr[i + 3] == 0x01) {
            out_offset = i;
            out_len = 4;
            return true;
        }
    }
    return false;
}

inline void
    append_nal_with_start_code(std::vector<std::byte>& out, std::span<const std::byte> nal_body) {
    out.insert(out.end(), kAnnexBStartCode4.begin(), kAnnexBStartCode4.end());
    out.insert(out.end(), nal_body.begin(), nal_body.end());
}

} // namespace detail

// 轻量扫描一个完整 HEVC Annex-B 访问单元中的所有 NAL 头，零堆分配。
inline FrameNalInfo inspect_hevc_access_unit(std::span<const std::byte> au) noexcept {
    FrameNalInfo info{};
    std::size_t sc_off = 0;
    std::size_t sc_len = 0;
    if (!detail::find_start_code(au, 0, sc_off, sc_len)) {
        return info;
    }

    while (sc_off + sc_len < au.size()) {
        const std::size_t nal_off = sc_off + sc_len;
        std::size_t next_off = 0;
        std::size_t next_len = 0;
        const bool has_next = detail::find_start_code(au, nal_off, next_off, next_len);
        std::size_t nal_end = has_next ? next_off : au.size();
        // 去掉 NAL 尾部可能紧跟下一 4 字节起始码前的多余零字节（仅在存在下一起始码时）。
        if (has_next) {
            while (nal_end > nal_off && std::to_integer<std::uint8_t>(au[nal_end - 1]) == 0x00U) {
                --nal_end;
            }
        }
        const std::size_t nal_bytes = nal_end > nal_off ? nal_end - nal_off : 0;
        if (nal_bytes >= 2) {
            const auto b0 = std::to_integer<std::uint8_t>(au[nal_off]);
            const auto nal_type = static_cast<std::uint8_t>((b0 >> 1U) & 0x3FU);
            ++info.nal_count;
            const NalRange range{sc_off, sc_len, nal_off, nal_bytes, nal_type};
            if (nal_type == kNalVps) {
                info.has_vps = true;
                info.vps = range;
            } else if (nal_type == kNalSps) {
                info.has_sps = true;
                info.sps = range;
            } else if (nal_type == kNalPps) {
                info.has_pps = true;
                info.pps = range;
            } else if (is_vcl_nal(nal_type)) {
                info.has_vcl = true;
                if (is_irap_nal(nal_type)) {
                    info.is_irap = true;
                }
            }
        }
        if (!has_next) {
            break;
        }
        sc_off = next_off;
        sc_len = next_len;
    }
    return info;
}

// 缓存最新一套完整 HEVC 参数集（VPS/SPS/PPS），支持重连或开录自动前置注入。
class ParamSetCache {
public:
    bool update(std::span<const std::byte> au, const FrameNalInfo& info) {
        bool changed = false;
        if (info.has_vps && info.vps.valid()) {
            changed |= assign_if_changed(vps_, au.subspan(info.vps.nal_offset, info.vps.nal_bytes));
        }
        if (info.has_sps && info.sps.valid()) {
            changed |= assign_if_changed(sps_, au.subspan(info.sps.nal_offset, info.sps.nal_bytes));
        }
        if (info.has_pps && info.pps.valid()) {
            changed |= assign_if_changed(pps_, au.subspan(info.pps.nal_offset, info.pps.nal_bytes));
        }
        if (changed) {
            ++generation_;
        }
        return changed;
    }

    [[nodiscard]] bool complete() const noexcept {
        return !vps_.empty() && !sps_.empty() && !pps_.empty();
    }

    [[nodiscard]] std::uint64_t generation() const noexcept { return generation_; }

    [[nodiscard]] std::span<const std::byte> vps() const noexcept { return vps_; }
    [[nodiscard]] std::span<const std::byte> sps() const noexcept { return sps_; }
    [[nodiscard]] std::span<const std::byte> pps() const noexcept { return pps_; }

    void clear() noexcept {
        vps_.clear();
        sps_.clear();
        pps_.clear();
    }

    // 拼接完整的 Annex-B 参数集（VPS + SPS + PPS）。
    [[nodiscard]] std::vector<std::byte> combined_annexb() const {
        std::vector<std::byte> out;
        if (!complete()) {
            return out;
        }
        out.reserve(vps_.size() + sps_.size() + pps_.size() + 12);
        detail::append_nal_with_start_code(out, vps_);
        detail::append_nal_with_start_code(out, sps_);
        detail::append_nal_with_start_code(out, pps_);
        return out;
    }

    // 若 au 缺少任一参数集且缓存完整，则在 au 前拼接缺失参数集写入 out 并返回 true。
    bool prepend_missing_into(
        std::span<const std::byte> au, const FrameNalInfo& info,
        std::vector<std::byte>& out) const {
        if (info.has_all_param_sets() || !complete()) {
            return false;
        }
        out.clear();
        const std::size_t extra = (info.has_vps ? 0U : (vps_.size() + 4U))
                                + (info.has_sps ? 0U : (sps_.size() + 4U))
                                + (info.has_pps ? 0U : (pps_.size() + 4U));
        out.reserve(extra + au.size());
        if (!info.has_vps) {
            detail::append_nal_with_start_code(out, vps_);
        }
        if (!info.has_sps) {
            detail::append_nal_with_start_code(out, sps_);
        }
        if (!info.has_pps) {
            detail::append_nal_with_start_code(out, pps_);
        }
        out.insert(out.end(), au.begin(), au.end());
        return true;
    }

private:
    static bool assign_if_changed(std::vector<std::byte>& dst, std::span<const std::byte> src) {
        if (dst.size() == src.size()
            && (src.empty() || std::memcmp(dst.data(), src.data(), src.size()) == 0)) {
            return false;
        }
        dst.assign(src.begin(), src.end());
        return true;
    }

    std::vector<std::byte> vps_;
    std::vector<std::byte> sps_;
    std::vector<std::byte> pps_;
    std::uint64_t generation_{0};
};

struct VideoDimensions {
    std::uint32_t width{0};
    std::uint32_t height{0};
};

namespace detail {

class BitReader {
public:
    explicit BitReader(std::span<const std::uint8_t> bytes) noexcept
        : bytes_{bytes} {}

    bool read_bits(std::size_t count, std::uint32_t& out) noexcept {
        if (count > 32 || bit_pos_ + count > bytes_.size() * 8U) {
            return false;
        }
        std::uint32_t value = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t byte_idx = bit_pos_ >> 3U;
            const std::size_t bit_shift = 7U - (bit_pos_ & 7U);
            value =
                (value << 1U) | static_cast<std::uint32_t>((bytes_[byte_idx] >> bit_shift) & 1U);
            ++bit_pos_;
        }
        out = value;
        return true;
    }

    bool skip_bits(std::size_t count) noexcept {
        if (bit_pos_ + count > bytes_.size() * 8U) {
            return false;
        }
        bit_pos_ += count;
        return true;
    }

    bool read_ue(std::uint32_t& out) noexcept {
        std::size_t leading_zeros = 0;
        std::uint32_t bit = 0;
        while (read_bits(1, bit) && bit == 0) {
            ++leading_zeros;
            if (leading_zeros > 31) {
                return false;
            }
        }
        if (bit != 1) {
            return false;
        }
        if (leading_zeros == 0) {
            out = 0;
            return true;
        }
        std::uint32_t suffix = 0;
        if (!read_bits(leading_zeros, suffix)) {
            return false;
        }
        out = ((1U << leading_zeros) - 1U) + suffix;
        return true;
    }

private:
    std::span<const std::uint8_t> bytes_;
    std::size_t bit_pos_{0};
};

} // namespace detail

// 从 HEVC SPS NAL（不含 Annex-B 起始码、含 2 字节 NAL 头）解析真实画面分辨率（含裁剪窗口）。
inline std::optional<VideoDimensions>
    parse_hevc_sps_dimensions(std::span<const std::byte> sps_nal) {
    if (sps_nal.size() < 16) {
        return std::nullopt;
    }
    const auto b0 = std::to_integer<std::uint8_t>(sps_nal[0]);
    if (static_cast<std::uint8_t>((b0 >> 1U) & 0x3FU) != kNalSps) {
        return std::nullopt;
    }

    // 去防竞争字节（00 00 03 -> 00 00），跳过 2 字节 NAL 头。
    std::vector<std::uint8_t> rbsp;
    rbsp.reserve(sps_nal.size() - 2);
    int zero_run = 0;
    for (std::size_t i = 2; i < sps_nal.size(); ++i) {
        const auto byte = std::to_integer<std::uint8_t>(sps_nal[i]);
        if (zero_run == 2 && byte == 0x03U) {
            zero_run = 0;
            continue;
        }
        rbsp.push_back(byte);
        zero_run = (byte == 0x00U) ? (zero_run + 1) : 0;
    }

    detail::BitReader br{rbsp};
    std::uint32_t vps_id = 0;
    std::uint32_t max_sub_layers_minus1 = 0;
    std::uint32_t temporal_nesting = 0;
    if (!br.read_bits(4, vps_id) || !br.read_bits(3, max_sub_layers_minus1)
        || !br.read_bits(1, temporal_nesting)) {
        return std::nullopt;
    }
    if (max_sub_layers_minus1 > 6) {
        return std::nullopt;
    }

    // profile_tier_level(1, max_sub_layers_minus1): 固定 96 位基础段。
    if (!br.skip_bits(96)) {
        return std::nullopt;
    }
    std::array<std::uint32_t, 8> sub_profile_present{};
    std::array<std::uint32_t, 8> sub_level_present{};
    for (std::uint32_t i = 0; i < max_sub_layers_minus1; ++i) {
        if (!br.read_bits(1, sub_profile_present[i]) || !br.read_bits(1, sub_level_present[i])) {
            return std::nullopt;
        }
    }
    if (max_sub_layers_minus1 > 0) {
        if (!br.skip_bits(static_cast<std::size_t>(8U - max_sub_layers_minus1) * 2U)) {
            return std::nullopt;
        }
    }
    for (std::uint32_t i = 0; i < max_sub_layers_minus1; ++i) {
        if (sub_profile_present[i] != 0 && !br.skip_bits(88)) {
            return std::nullopt;
        }
        if (sub_level_present[i] != 0 && !br.skip_bits(8)) {
            return std::nullopt;
        }
    }

    std::uint32_t sps_id = 0;
    std::uint32_t chroma_format_idc = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t conf_window_flag = 0;
    if (!br.read_ue(sps_id) || !br.read_ue(chroma_format_idc)) {
        return std::nullopt;
    }
    if (chroma_format_idc == 3 && !br.skip_bits(1)) {
        return std::nullopt;
    }
    if (!br.read_ue(width) || !br.read_ue(height) || !br.read_bits(1, conf_window_flag)) {
        return std::nullopt;
    }

    if (conf_window_flag != 0) {
        std::uint32_t left = 0;
        std::uint32_t right = 0;
        std::uint32_t top = 0;
        std::uint32_t bottom = 0;
        if (!br.read_ue(left) || !br.read_ue(right) || !br.read_ue(top) || !br.read_ue(bottom)) {
            return std::nullopt;
        }
        const std::uint32_t sub_w = (chroma_format_idc == 1 || chroma_format_idc == 2) ? 2U : 1U;
        const std::uint32_t sub_h = (chroma_format_idc == 1) ? 2U : 1U;
        const std::uint32_t crop_x = (left + right) * sub_w;
        const std::uint32_t crop_y = (top + bottom) * sub_h;
        if (crop_x < width && crop_y < height) {
            width -= crop_x;
            height -= crop_y;
        }
    }

    if (width == 0 || height == 0 || width > 16384 || height > 16384) {
        return std::nullopt;
    }
    return VideoDimensions{width, height};
}

} // namespace terminal::video
