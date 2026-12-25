#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "capture_format.hpp"
#include "core/error.hpp"

namespace terminal::tools::udp_capture {

inline constexpr std::size_t kVideoHeaderBytes = 8;
inline constexpr std::size_t kOfficialMaxDatagramBytes = 1400;
inline constexpr std::size_t kOfficialMaxPayloadBytes =
    kOfficialMaxDatagramBytes - kVideoHeaderBytes;
inline constexpr std::size_t kProjectMaxFrameBytes = 4U * 1024U * 1024U;

struct VideoDatagramHeader {
    std::uint16_t frame_id = 0;
    std::uint16_t frag_index = 0;
    std::uint32_t frame_bytes = 0;
};

inline core::Result<VideoDatagramHeader>
    parse_video_header(std::span<const std::byte> datagram) noexcept {
    if (datagram.size() < kVideoHeaderBytes) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Truncated, "datagram shorter than 8B"));
    }
    VideoDatagramHeader header{};
    header.frame_id = detail::read_be16(datagram.data());
    header.frag_index = detail::read_be16(datagram.data() + 2);
    header.frame_bytes = detail::read_be32(datagram.data() + 4);
    return header;
}

inline std::int16_t frame_id_diff(std::uint16_t newer, std::uint16_t older) noexcept {
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(newer - older));
}

inline std::string_view hevc_nal_type_name(std::uint8_t nal_type) noexcept {
    switch (nal_type) {
    case 0: return "TRAIL_N";
    case 1: return "TRAIL_R";
    case 2: return "TSA_N";
    case 3: return "TSA_R";
    case 4: return "STSA_N";
    case 5: return "STSA_R";
    case 6: return "RADL_N";
    case 7: return "RADL_R";
    case 8: return "RASL_N";
    case 9: return "RASL_R";
    case 16: return "BLA_W_LP";
    case 17: return "BLA_W_RADL";
    case 18: return "BLA_N_LP";
    case 19: return "IDR_W_RADL";
    case 20: return "IDR_N_LP";
    case 21: return "CRA_NUT";
    case 32: return "VPS";
    case 33: return "SPS";
    case 34: return "PPS";
    case 35: return "AUD";
    case 36: return "EOS";
    case 37: return "EOB";
    case 38: return "FD";
    case 39: return "SEI_PREFIX";
    case 40: return "SEI_SUFFIX";
    default: return (nal_type <= 31) ? "VCL_OTHER" : "NON_VCL_OTHER";
    }
}

struct NalSpan {
    std::size_t start_code_offset = 0;
    std::size_t start_code_bytes = 0; // 3 或 4
    std::size_t nal_offset = 0;
    std::size_t nal_bytes = 0;
    std::uint8_t nal_type = 0;
    std::uint8_t temporal_id_plus1 = 0;
    bool forbidden_zero_bit = false;
    std::optional<bool> first_slice_segment_in_pic{};
};

struct FrameNalSummary {
    bool starts_with_annexb = false;
    bool has_vps = false;
    bool has_sps = false;
    bool has_pps = false;
    bool is_irap = false;
    bool is_idr = false;
    bool is_cra = false;
    bool is_bla = false;
    bool bad_forbidden_bit = false;
    std::size_t vcl_nal_count = 0;
    std::optional<bool> first_vcl_first_slice_flag{};
    std::vector<NalSpan> nals;
};

// 轻量 Annex-B 扫描器：定位所有 00 00 01 / 00 00 00 01 起始码并解析 2 字节 HEVC NAL 头。
inline FrameNalSummary scan_hevc_annexb(std::span<const std::byte> frame) {
    FrameNalSummary summary{};
    if (frame.size() < 4) {
        return summary;
    }

    auto byte_at = [&](std::size_t index) noexcept -> std::uint8_t {
        return std::to_integer<std::uint8_t>(frame[index]);
    };

    struct StartCodeHit {
        std::size_t offset = 0;
        std::size_t len = 0;
    };
    std::vector<StartCodeHit> hits;

    std::size_t pos = 0;
    while (pos + 3 <= frame.size()) {
        if (byte_at(pos) == 0x00 && byte_at(pos + 1) == 0x00) {
            if (byte_at(pos + 2) == 0x01) {
                hits.push_back(StartCodeHit{pos, 3});
                pos += 3;
                continue;
            }
            if (pos + 4 <= frame.size() && byte_at(pos + 2) == 0x00 && byte_at(pos + 3) == 0x01) {
                hits.push_back(StartCodeHit{pos, 4});
                pos += 4;
                continue;
            }
        }
        ++pos;
    }

    if (hits.empty()) {
        return summary;
    }
    summary.starts_with_annexb = (hits.front().offset == 0);

    for (std::size_t i = 0; i < hits.size(); ++i) {
        const std::size_t nal_start = hits[i].offset + hits[i].len;
        const std::size_t nal_end = (i + 1 < hits.size()) ? hits[i + 1].offset : frame.size();
        if (nal_end < nal_start + 2) {
            continue;
        }
        const std::uint8_t hdr0 = byte_at(nal_start);
        const std::uint8_t hdr1 = byte_at(nal_start + 1);

        NalSpan span{};
        span.start_code_offset = hits[i].offset;
        span.start_code_bytes = hits[i].len;
        span.nal_offset = nal_start;
        span.nal_bytes = nal_end - nal_start;
        span.forbidden_zero_bit = ((hdr0 & 0x80U) != 0);
        span.nal_type = static_cast<std::uint8_t>((hdr0 >> 1U) & 0x3FU);
        span.temporal_id_plus1 = static_cast<std::uint8_t>(hdr1 & 0x07U);

        if (span.forbidden_zero_bit) {
            summary.bad_forbidden_bit = true;
        }
        if (span.nal_type == 32) {
            summary.has_vps = true;
        } else if (span.nal_type == 33) {
            summary.has_sps = true;
        } else if (span.nal_type == 34) {
            summary.has_pps = true;
        } else if (span.nal_type <= 31) {
            ++summary.vcl_nal_count;
            if (span.nal_bytes >= 3) {
                const bool first_slice = ((byte_at(nal_start + 2) & 0x80U) != 0);
                span.first_slice_segment_in_pic = first_slice;
                if (!summary.first_vcl_first_slice_flag.has_value()) {
                    summary.first_vcl_first_slice_flag = first_slice;
                }
            }
            if (span.nal_type >= 16 && span.nal_type <= 21) {
                summary.is_irap = true;
                if (span.nal_type == 19 || span.nal_type == 20) {
                    summary.is_idr = true;
                } else if (span.nal_type == 21) {
                    summary.is_cra = true;
                } else {
                    summary.is_bla = true;
                }
            }
        }
        summary.nals.push_back(span);
    }
    return summary;
}

struct Percentiles {
    std::uint64_t count = 0;
    double min_val = 0.0;
    double avg_val = 0.0;
    double p50_val = 0.0;
    double p95_val = 0.0;
    double p99_val = 0.0;
    double max_val = 0.0;
};

inline Percentiles compute_percentiles(std::vector<double> values) {
    Percentiles result{};
    if (values.empty()) {
        return result;
    }
    std::sort(values.begin(), values.end());
    double sum = 0.0;
    for (double value : values) {
        sum += value;
    }
    auto pick = [&](double pct) -> double {
        const double raw_idx = pct * static_cast<double>(values.size() - 1);
        const auto idx = static_cast<std::size_t>(raw_idx + 0.5);
        return values[std::min(idx, values.size() - 1)];
    };
    result.count = values.size();
    result.min_val = values.front();
    result.avg_val = sum / static_cast<double>(values.size());
    result.p50_val = pick(0.50);
    result.p95_val = pick(0.95);
    result.p99_val = pick(0.99);
    result.max_val = values.back();
    return result;
}

struct FrameTrace {
    std::uint64_t seq_index = 0;
    std::uint16_t frame_id = 0;
    std::uint32_t frame_bytes = 0;
    std::size_t frag_count = 0;
    double t_rel_ms = 0.0;
    double assemble_span_ms = 0.0;
    bool starts_with_annexb = false;
    bool is_irap = false;
    std::vector<std::uint8_t> nal_types;
};

struct RawPacketPreview {
    std::uint64_t packet_index = 0;
    double t_rel_ms = 0.0;
    std::string src_endpoint;
    std::uint16_t payload_bytes = 0;
    bool has_video_header = false;
    VideoDatagramHeader video_header{};
    std::vector<std::byte> head_bytes;
};

struct InspectOptions {
    std::int64_t reassembly_timeout_ms = 500;
    std::uint16_t max_frame_lead = 32;
    std::size_t trace_frames = 10;
    std::size_t preview_packets = 0;
    std::string export_h265_path;
    bool export_all_frames = false;
};

struct InspectionReport {
    FileHeader file_header{};
    bool truncated_tail = false;
    std::size_t truncated_tail_bytes = 0;

    // UDP 层
    std::uint64_t total_packets = 0;
    std::uint64_t total_udp_payload_bytes = 0;
    std::int64_t first_pkt_mono_ns = 0;
    std::int64_t last_pkt_mono_ns = 0;
    double duration_s = 0.0;
    double avg_pps = 0.0;
    double avg_mbps = 0.0;
    std::uint32_t max_kernel_drops = 0;
    std::map<std::string, std::uint64_t> sources;
    Percentiles datagram_bytes_stats{};
    Percentiles pkt_gap_us_stats{};
    std::uint64_t packets_lt_8_bytes = 0;
    std::uint64_t packets_eq_8_bytes = 0;
    std::uint64_t packets_gt_1400_bytes = 0;

    // 8 字节协议头与分片重组层
    bool has_frame_id = false;
    std::uint16_t first_frame_id = 0;
    std::uint16_t last_frame_id = 0;
    std::uint64_t frame_id_wraps = 0;
    std::uint64_t frame_id_gaps = 0;
    std::uint64_t frame_bytes_zero_packets = 0;
    std::uint64_t frame_bytes_gt_4mib_packets = 0;
    std::uint64_t frame_bytes_mismatch_packets = 0;
    std::uint64_t excess_bytes_packets = 0;
    std::uint64_t duplicate_fragments = 0;
    std::uint64_t out_of_order_fragments = 0;
    std::uint64_t late_fragments = 0;
    std::uint64_t non_last_frag_count = 0;
    std::uint64_t non_last_frag_not_1392 = 0;
    std::size_t non_last_frag_min_bytes = 0;
    std::size_t non_last_frag_max_bytes = 0;

    std::uint64_t completed_frames = 0;
    std::uint64_t incomplete_evicted_timeout = 0;
    std::uint64_t incomplete_evicted_lead = 0;
    std::uint64_t incomplete_at_eof = 0;
    std::uint64_t incomplete_non_zero_start_frag = 0;
    std::uint64_t incomplete_length_mismatch = 0;
    Percentiles frame_bytes_stats{};
    Percentiles frame_frags_stats{};
    Percentiles frame_interval_ms_stats{};
    Percentiles frame_assemble_ms_stats{};
    double completed_fps = 0.0;

    // HEVC Annex-B 码流层
    std::uint64_t starts_with_annexb_frames = 0;
    std::uint64_t missing_annexb_frames = 0;
    std::uint64_t bad_forbidden_bit_frames = 0;
    std::uint64_t frames_with_vps = 0;
    std::uint64_t frames_with_sps = 0;
    std::uint64_t frames_with_pps = 0;
    std::uint64_t irap_frames = 0;
    std::uint64_t idr_frames = 0;
    std::uint64_t cra_frames = 0;
    std::uint64_t bla_frames = 0;
    std::uint64_t irap_with_full_ps = 0;
    std::uint64_t multi_vcl_frames = 0;
    std::uint64_t vcl_first_slice_true = 0;
    std::uint64_t vcl_first_slice_false = 0;
    std::optional<std::uint64_t> first_irap_frame_index{};
    std::array<std::uint64_t, 64> nal_type_counts{};
    Percentiles irap_gop_frames_stats{};
    Percentiles irap_gop_ms_stats{};

    // 导出与样例追踪
    std::uint64_t exported_h265_frames = 0;
    std::uint64_t exported_h265_bytes = 0;
    std::vector<FrameTrace> frame_traces;
    std::vector<RawPacketPreview> packet_previews;
};

// 离线分析器：消费任意 UDP 抓包序列，完整核验 8B 头、重组语义与 HEVC Annex-B 特征。
class StreamInspector {
public:
    explicit StreamInspector(InspectOptions options = {})
        : options_{std::move(options)} {}

    core::Result<void> open_export_if_needed() {
        if (options_.export_h265_path.empty()) {
            return {};
        }
        detail::UniqueFile file{std::fopen(options_.export_h265_path.c_str(), "wb")};
        if (!file) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "fopen export h265 failed", errno));
        }
        export_file_ = std::move(file);
        return {};
    }

    void set_file_header(const FileHeader& header) noexcept { report_.file_header = header; }

    void set_truncated_tail(bool truncated, std::size_t bytes) noexcept {
        report_.truncated_tail = truncated;
        report_.truncated_tail_bytes = bytes;
    }

    core::Result<void>
        feed_packet(const PacketHeader& pkt_hdr, std::span<const std::byte> payload) {
        ++report_.total_packets;
        report_.total_udp_payload_bytes += payload.size();
        if (report_.total_packets == 1) {
            report_.first_pkt_mono_ns = pkt_hdr.t_mono_ns;
        } else if (pkt_hdr.t_mono_ns >= report_.last_pkt_mono_ns) {
            pkt_gaps_us_.push_back(
                static_cast<double>(pkt_hdr.t_mono_ns - report_.last_pkt_mono_ns) / 1000.0);
        }
        report_.last_pkt_mono_ns = pkt_hdr.t_mono_ns;
        report_.max_kernel_drops = std::max(report_.max_kernel_drops, pkt_hdr.kernel_drops);

        const std::string endpoint =
            format_ipv4(pkt_hdr.src_ipv4) + ":" + std::to_string(pkt_hdr.src_port);
        ++report_.sources[endpoint];
        datagram_sizes_.push_back(static_cast<double>(payload.size()));

        if (payload.size() > kOfficialMaxDatagramBytes) {
            ++report_.packets_gt_1400_bytes;
        }

        if (report_.packet_previews.size() < options_.preview_packets) {
            RawPacketPreview preview{};
            preview.packet_index = report_.total_packets - 1;
            preview.t_rel_ms =
                static_cast<double>(pkt_hdr.t_mono_ns - report_.first_pkt_mono_ns) / 1'000'000.0;
            preview.src_endpoint = endpoint;
            preview.payload_bytes = static_cast<std::uint16_t>(payload.size());
            const std::size_t copy_len = std::min<std::size_t>(payload.size(), 32);
            preview.head_bytes.assign(
                payload.begin(), payload.begin() + static_cast<std::ptrdiff_t>(copy_len));
            if (auto parsed = parse_video_header(payload); parsed) {
                preview.has_video_header = true;
                preview.video_header = *parsed;
            }
            report_.packet_previews.push_back(std::move(preview));
        }

        if (payload.size() < kVideoHeaderBytes) {
            ++report_.packets_lt_8_bytes;
            return {};
        }
        if (payload.size() == kVideoHeaderBytes) {
            ++report_.packets_eq_8_bytes;
            return {};
        }

        const auto parsed = parse_video_header(payload);
        if (!parsed) {
            ++report_.packets_lt_8_bytes;
            return {};
        }
        const VideoDatagramHeader hdr = *parsed;
        const auto frag_body = payload.subspan(kVideoHeaderBytes);

        if (hdr.frame_bytes == 0) {
            ++report_.frame_bytes_zero_packets;
            return {};
        }
        if (hdr.frame_bytes > kProjectMaxFrameBytes) {
            ++report_.frame_bytes_gt_4mib_packets;
        }

        // 先按时间与帧号推进淘汰过期残帧
        evict_stale_slots(pkt_hdr.t_mono_ns, hdr.frame_id);

        if (is_recently_completed(hdr.frame_id)) {
            ++report_.late_fragments;
            return {};
        }

        auto [it, inserted] = pending_.try_emplace(hdr.frame_id);
        PendingFrame& slot = it->second;
        if (inserted) {
            slot.frame_id = hdr.frame_id;
            slot.frame_bytes = hdr.frame_bytes;
            slot.first_seen_ns = pkt_hdr.t_mono_ns;
            slot.last_seen_ns = pkt_hdr.t_mono_ns;
        } else {
            if (slot.frame_bytes != hdr.frame_bytes) {
                ++report_.frame_bytes_mismatch_packets;
                return {};
            }
            slot.last_seen_ns = pkt_hdr.t_mono_ns;
        }

        if (slot.frags.contains(hdr.frag_index)) {
            ++report_.duplicate_fragments;
            return {};
        }
        if (slot.has_last_frag_index && hdr.frag_index < slot.last_frag_index) {
            ++report_.out_of_order_fragments;
        }
        slot.has_last_frag_index = true;
        slot.last_frag_index = hdr.frag_index;

        if (slot.received_bytes + frag_body.size() > slot.frame_bytes) {
            ++report_.excess_bytes_packets;
            return {};
        }

        slot.frags.emplace(
            hdr.frag_index, std::vector<std::byte>(frag_body.begin(), frag_body.end()));
        slot.received_bytes += frag_body.size();
        slot.max_frag_index = std::max(slot.max_frag_index, hdr.frag_index);

        if (slot.received_bytes == slot.frame_bytes) {
            const bool contiguous =
                (slot.frags.size() == static_cast<std::size_t>(slot.max_frag_index) + 1U)
                && slot.frags.contains(0);
            if (!contiguous) {
                ++report_.incomplete_non_zero_start_frag;
                pending_.erase(it);
                return {};
            }
            if (auto completed = finalize_frame(slot); !completed) {
                return completed;
            }
            pending_.erase(it);
        }
        return {};
    }

    core::Result<InspectionReport> finish() {
        report_.incomplete_at_eof = pending_.size();
        pending_.clear();

        if (export_file_) {
            if (std::fflush(export_file_.get()) != 0) {
                return tl::make_unexpected(
                    core::make_error(core::ErrorCode::Io, "fflush export h265 failed", errno));
            }
            std::FILE* raw = export_file_.release();
            if (std::fclose(raw) != 0) {
                return tl::make_unexpected(
                    core::make_error(core::ErrorCode::Io, "fclose export h265 failed", errno));
            }
        }

        if (report_.total_packets >= 2 && report_.last_pkt_mono_ns > report_.first_pkt_mono_ns) {
            report_.duration_s =
                static_cast<double>(report_.last_pkt_mono_ns - report_.first_pkt_mono_ns) / 1e9;
            report_.avg_pps = static_cast<double>(report_.total_packets) / report_.duration_s;
            report_.avg_mbps = (static_cast<double>(report_.total_udp_payload_bytes) * 8.0)
                             / (report_.duration_s * 1e6);
        }
        if (report_.completed_frames >= 2 && last_completed_ns_ > first_completed_ns_) {
            const double span_s =
                static_cast<double>(last_completed_ns_ - first_completed_ns_) / 1e9;
            report_.completed_fps = static_cast<double>(report_.completed_frames - 1) / span_s;
        }

        report_.datagram_bytes_stats = compute_percentiles(std::move(datagram_sizes_));
        report_.pkt_gap_us_stats = compute_percentiles(std::move(pkt_gaps_us_));
        report_.frame_bytes_stats = compute_percentiles(std::move(frame_sizes_));
        report_.frame_frags_stats = compute_percentiles(std::move(frame_frags_));
        report_.frame_interval_ms_stats = compute_percentiles(std::move(frame_intervals_ms_));
        report_.frame_assemble_ms_stats = compute_percentiles(std::move(frame_assemble_ms_));
        report_.irap_gop_frames_stats = compute_percentiles(std::move(irap_gop_frames_));
        report_.irap_gop_ms_stats = compute_percentiles(std::move(irap_gop_ms_));
        return report_;
    }

private:
    struct PendingFrame {
        std::uint16_t frame_id = 0;
        std::uint32_t frame_bytes = 0;
        std::int64_t first_seen_ns = 0;
        std::int64_t last_seen_ns = 0;
        std::size_t received_bytes = 0;
        std::uint16_t max_frag_index = 0;
        std::uint16_t last_frag_index = 0;
        bool has_last_frag_index = false;
        std::map<std::uint16_t, std::vector<std::byte>> frags;
    };

    static constexpr std::size_t kCompletedWindowSize = 256;

    bool is_recently_completed(std::uint16_t frame_id) const noexcept {
        return std::find(completed_window_.begin(), completed_window_.end(), frame_id)
            != completed_window_.end();
    }

    void mark_completed(std::uint16_t frame_id) {
        if (completed_window_.size() >= kCompletedWindowSize) {
            completed_window_.pop_front();
        }
        completed_window_.push_back(frame_id);
    }

    void evict_stale_slots(std::int64_t now_ns, std::uint16_t latest_frame_id) {
        const std::int64_t timeout_ns = options_.reassembly_timeout_ms * 1'000'000;
        for (auto it = pending_.begin(); it != pending_.end();) {
            const PendingFrame& slot = it->second;
            const bool timed_out = timeout_ns > 0 && (now_ns - slot.first_seen_ns) > timeout_ns;
            const std::int16_t lead = frame_id_diff(latest_frame_id, slot.frame_id);
            const bool too_old = lead > static_cast<std::int16_t>(options_.max_frame_lead);
            if (timed_out || too_old) {
                if (timed_out) {
                    ++report_.incomplete_evicted_timeout;
                } else {
                    ++report_.incomplete_evicted_lead;
                }
                it = pending_.erase(it);
            } else {
                ++it;
            }
        }
    }

    core::Result<void> finalize_frame(const PendingFrame& slot) {
        std::vector<std::byte> assembled;
        assembled.reserve(slot.frame_bytes);

        const std::size_t frag_count = slot.frags.size();
        std::size_t idx = 0;
        for (const auto& [frag_index, frag_data] : slot.frags) {
            (void)frag_index;
            if (idx + 1 < frag_count) {
                ++report_.non_last_frag_count;
                if (report_.non_last_frag_count == 1) {
                    report_.non_last_frag_min_bytes = frag_data.size();
                    report_.non_last_frag_max_bytes = frag_data.size();
                } else {
                    report_.non_last_frag_min_bytes =
                        std::min(report_.non_last_frag_min_bytes, frag_data.size());
                    report_.non_last_frag_max_bytes =
                        std::max(report_.non_last_frag_max_bytes, frag_data.size());
                }
                if (frag_data.size() != kOfficialMaxPayloadBytes) {
                    ++report_.non_last_frag_not_1392;
                }
            }
            assembled.insert(assembled.end(), frag_data.begin(), frag_data.end());
            ++idx;
        }

        if (assembled.size() != slot.frame_bytes) {
            ++report_.incomplete_length_mismatch;
            return {};
        }

        const std::uint64_t frame_seq = report_.completed_frames;
        ++report_.completed_frames;
        mark_completed(slot.frame_id);

        if (!report_.has_frame_id) {
            report_.has_frame_id = true;
            report_.first_frame_id = slot.frame_id;
            first_completed_ns_ = slot.last_seen_ns;
        } else {
            const std::int16_t delta = frame_id_diff(slot.frame_id, report_.last_frame_id);
            if (slot.frame_id < report_.last_frame_id && delta > 0) {
                ++report_.frame_id_wraps;
            }
            if (delta > 1) {
                report_.frame_id_gaps += static_cast<std::uint64_t>(delta - 1);
            }
            if (slot.last_seen_ns >= last_completed_ns_) {
                frame_intervals_ms_.push_back(
                    static_cast<double>(slot.last_seen_ns - last_completed_ns_) / 1'000'000.0);
            }
        }
        report_.last_frame_id = slot.frame_id;
        last_completed_ns_ = slot.last_seen_ns;

        frame_sizes_.push_back(static_cast<double>(assembled.size()));
        frame_frags_.push_back(static_cast<double>(frag_count));
        const double assemble_ms =
            static_cast<double>(slot.last_seen_ns - slot.first_seen_ns) / 1'000'000.0;
        frame_assemble_ms_.push_back(assemble_ms);

        const FrameNalSummary nal = scan_hevc_annexb(assembled);
        if (nal.starts_with_annexb) {
            ++report_.starts_with_annexb_frames;
        } else {
            ++report_.missing_annexb_frames;
        }
        if (nal.bad_forbidden_bit) {
            ++report_.bad_forbidden_bit_frames;
        }
        if (nal.has_vps) {
            ++report_.frames_with_vps;
        }
        if (nal.has_sps) {
            ++report_.frames_with_sps;
        }
        if (nal.has_pps) {
            ++report_.frames_with_pps;
        }
        if (nal.vcl_nal_count > 1) {
            ++report_.multi_vcl_frames;
        }
        if (nal.first_vcl_first_slice_flag.has_value()) {
            if (*nal.first_vcl_first_slice_flag) {
                ++report_.vcl_first_slice_true;
            } else {
                ++report_.vcl_first_slice_false;
            }
        }

        for (const NalSpan& item : nal.nals) {
            if (item.nal_type < report_.nal_type_counts.size()) {
                ++report_.nal_type_counts[item.nal_type];
            }
            const auto full_nal = std::span<const std::byte>{assembled}.subspan(
                item.start_code_offset, item.start_code_bytes + item.nal_bytes);
            if (item.nal_type == 32) {
                cached_vps_.assign(full_nal.begin(), full_nal.end());
            } else if (item.nal_type == 33) {
                cached_sps_.assign(full_nal.begin(), full_nal.end());
            } else if (item.nal_type == 34) {
                cached_pps_.assign(full_nal.begin(), full_nal.end());
            }
        }

        if (nal.is_irap) {
            ++report_.irap_frames;
            if (nal.is_idr) {
                ++report_.idr_frames;
            }
            if (nal.is_cra) {
                ++report_.cra_frames;
            }
            if (nal.is_bla) {
                ++report_.bla_frames;
            }
            if (nal.has_vps && nal.has_sps && nal.has_pps) {
                ++report_.irap_with_full_ps;
            }
            if (!report_.first_irap_frame_index.has_value()) {
                report_.first_irap_frame_index = frame_seq;
            } else {
                irap_gop_frames_.push_back(static_cast<double>(frame_seq - last_irap_frame_seq_));
                if (slot.last_seen_ns >= last_irap_ns_) {
                    irap_gop_ms_.push_back(
                        static_cast<double>(slot.last_seen_ns - last_irap_ns_) / 1'000'000.0);
                }
            }
            last_irap_frame_seq_ = frame_seq;
            last_irap_ns_ = slot.last_seen_ns;
        }

        if (report_.frame_traces.size() < options_.trace_frames) {
            FrameTrace trace{};
            trace.seq_index = frame_seq;
            trace.frame_id = slot.frame_id;
            trace.frame_bytes = slot.frame_bytes;
            trace.frag_count = frag_count;
            trace.t_rel_ms =
                static_cast<double>(slot.last_seen_ns - report_.first_pkt_mono_ns) / 1'000'000.0;
            trace.assemble_span_ms = assemble_ms;
            trace.starts_with_annexb = nal.starts_with_annexb;
            trace.is_irap = nal.is_irap;
            for (const NalSpan& item : nal.nals) {
                trace.nal_types.push_back(item.nal_type);
            }
            report_.frame_traces.push_back(std::move(trace));
        }

        if (export_file_) {
            if (auto written = write_export_frame(assembled, nal); !written) {
                return written;
            }
        }
        return {};
    }

    core::Result<void>
        write_export_frame(std::span<const std::byte> frame, const FrameNalSummary& nal) {
        if (!options_.export_all_frames && !export_started_) {
            const bool have_ps =
                !cached_vps_.empty() && !cached_sps_.empty() && !cached_pps_.empty();
            if (!nal.is_irap || !have_ps) {
                return {};
            }
            export_started_ = true;
            if (!nal.has_vps && !cached_vps_.empty()) {
                if (auto res = write_raw_export(cached_vps_); !res) {
                    return res;
                }
            }
            if (!nal.has_sps && !cached_sps_.empty()) {
                if (auto res = write_raw_export(cached_sps_); !res) {
                    return res;
                }
            }
            if (!nal.has_pps && !cached_pps_.empty()) {
                if (auto res = write_raw_export(cached_pps_); !res) {
                    return res;
                }
            }
        }
        if (auto res = write_raw_export(frame); !res) {
            return res;
        }
        ++report_.exported_h265_frames;
        return {};
    }

    core::Result<void> write_raw_export(std::span<const std::byte> bytes) {
        if (bytes.empty()) {
            return {};
        }
        if (std::fwrite(bytes.data(), 1, bytes.size(), export_file_.get()) != bytes.size()) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "fwrite export h265 failed", errno));
        }
        report_.exported_h265_bytes += bytes.size();
        return {};
    }

    InspectOptions options_{};
    InspectionReport report_{};
    detail::UniqueFile export_file_;
    bool export_started_ = false;
    std::vector<std::byte> cached_vps_;
    std::vector<std::byte> cached_sps_;
    std::vector<std::byte> cached_pps_;

    std::unordered_map<std::uint16_t, PendingFrame> pending_;
    std::deque<std::uint16_t> completed_window_;

    std::int64_t first_completed_ns_ = 0;
    std::int64_t last_completed_ns_ = 0;
    std::uint64_t last_irap_frame_seq_ = 0;
    std::int64_t last_irap_ns_ = 0;

    std::vector<double> datagram_sizes_;
    std::vector<double> pkt_gaps_us_;
    std::vector<double> frame_sizes_;
    std::vector<double> frame_frags_;
    std::vector<double> frame_intervals_ms_;
    std::vector<double> frame_assemble_ms_;
    std::vector<double> irap_gop_frames_;
    std::vector<double> irap_gop_ms_;
};

inline void print_inspection_report(const InspectionReport& r, std::FILE* out = stdout) {
    std::fprintf(out, "================ UDP Video Capture Report ================\n");
    std::fprintf(
        out, "Capture file : v%u, listen_port=%u, rcvbuf=%u B%s\n", r.file_header.version,
        r.file_header.listen_port, r.file_header.rcvbuf_bytes,
        r.truncated_tail ? " [TRUNCATED TAIL RECOVERED]" : "");
    if (r.truncated_tail) {
        std::fprintf(
            out, "  note       : discarded %zu trailing partial bytes\n", r.truncated_tail_bytes);
    }

    std::fprintf(out, "\n[1] UDP Layer\n");
    std::fprintf(
        out, "  packets    : %llu (%.2f s, %.1f pps, %.2f Mbps, %llu bytes)\n",
        static_cast<unsigned long long>(r.total_packets), r.duration_s, r.avg_pps, r.avg_mbps,
        static_cast<unsigned long long>(r.total_udp_payload_bytes));
    std::fprintf(
        out, "  kernel drop: %u%s\n", r.max_kernel_drops,
        r.max_kernel_drops == 0 ? " (clean, zero local UDP queue overflow)"
                                : " (WARNING: local UDP drops!)");
    for (const auto& [endpoint, count] : r.sources) {
        std::fprintf(
            out, "  source     : %s (%llu pkts)\n", endpoint.c_str(),
            static_cast<unsigned long long>(count));
    }
    if (r.datagram_bytes_stats.count > 0) {
        std::fprintf(
            out, "  pkt bytes  : min=%.0f avg=%.1f p50=%.0f p95=%.0f p99=%.0f max=%.0f\n",
            r.datagram_bytes_stats.min_val, r.datagram_bytes_stats.avg_val,
            r.datagram_bytes_stats.p50_val, r.datagram_bytes_stats.p95_val,
            r.datagram_bytes_stats.p99_val, r.datagram_bytes_stats.max_val);
    }
    if (r.pkt_gap_us_stats.count > 0) {
        std::fprintf(
            out, "  pkt gap us : min=%.0f avg=%.1f p50=%.0f p95=%.0f p99=%.0f max=%.0f\n",
            r.pkt_gap_us_stats.min_val, r.pkt_gap_us_stats.avg_val, r.pkt_gap_us_stats.p50_val,
            r.pkt_gap_us_stats.p95_val, r.pkt_gap_us_stats.p99_val, r.pkt_gap_us_stats.max_val);
    }
    std::fprintf(
        out, "  anomalies  : <8B=%llu, ==8B=%llu, >1400B=%llu\n",
        static_cast<unsigned long long>(r.packets_lt_8_bytes),
        static_cast<unsigned long long>(r.packets_eq_8_bytes),
        static_cast<unsigned long long>(r.packets_gt_1400_bytes));

    std::fprintf(out, "\n[2] 8-Byte Protocol Header & Reassembly\n");
    if (r.has_frame_id) {
        std::fprintf(
            out, "  frame_id   : first=%u last=%u wraps=%llu gaps=%llu\n", r.first_frame_id,
            r.last_frame_id, static_cast<unsigned long long>(r.frame_id_wraps),
            static_cast<unsigned long long>(r.frame_id_gaps));
    }
    std::fprintf(
        out,
        "  frames     : completed=%llu (%.2f fps), incomplete(timeout=%llu lead=%llu eof=%llu "
        "non0=%llu "
        "len_mismatch=%llu)\n",
        static_cast<unsigned long long>(r.completed_frames), r.completed_fps,
        static_cast<unsigned long long>(r.incomplete_evicted_timeout),
        static_cast<unsigned long long>(r.incomplete_evicted_lead),
        static_cast<unsigned long long>(r.incomplete_at_eof),
        static_cast<unsigned long long>(r.incomplete_non_zero_start_frag),
        static_cast<unsigned long long>(r.incomplete_length_mismatch));
    std::fprintf(
        out,
        "  frag checks: dup=%llu ooo=%llu late=%llu fb_zero=%llu fb_gt_4MiB=%llu fb_mismatch=%llu "
        "excess=%llu\n",
        static_cast<unsigned long long>(r.duplicate_fragments),
        static_cast<unsigned long long>(r.out_of_order_fragments),
        static_cast<unsigned long long>(r.late_fragments),
        static_cast<unsigned long long>(r.frame_bytes_zero_packets),
        static_cast<unsigned long long>(r.frame_bytes_gt_4mib_packets),
        static_cast<unsigned long long>(r.frame_bytes_mismatch_packets),
        static_cast<unsigned long long>(r.excess_bytes_packets));
    if (r.non_last_frag_count > 0) {
        std::fprintf(
            out, "  non-last   : count=%llu payload_bytes=[%zu..%zu] not_1392B=%llu\n",
            static_cast<unsigned long long>(r.non_last_frag_count), r.non_last_frag_min_bytes,
            r.non_last_frag_max_bytes, static_cast<unsigned long long>(r.non_last_frag_not_1392));
    }
    if (r.frame_bytes_stats.count > 0) {
        std::fprintf(
            out, "  frame bytes: min=%.0f avg=%.1f p50=%.0f p95=%.0f p99=%.0f max=%.0f\n",
            r.frame_bytes_stats.min_val, r.frame_bytes_stats.avg_val, r.frame_bytes_stats.p50_val,
            r.frame_bytes_stats.p95_val, r.frame_bytes_stats.p99_val, r.frame_bytes_stats.max_val);
        std::fprintf(
            out, "  frags/frame: min=%.0f avg=%.1f p50=%.0f p95=%.0f p99=%.0f max=%.0f\n",
            r.frame_frags_stats.min_val, r.frame_frags_stats.avg_val, r.frame_frags_stats.p50_val,
            r.frame_frags_stats.p95_val, r.frame_frags_stats.p99_val, r.frame_frags_stats.max_val);
    }
    if (r.frame_interval_ms_stats.count > 0) {
        std::fprintf(
            out, "  frame dt ms: min=%.2f avg=%.2f p50=%.2f p95=%.2f p99=%.2f max=%.2f\n",
            r.frame_interval_ms_stats.min_val, r.frame_interval_ms_stats.avg_val,
            r.frame_interval_ms_stats.p50_val, r.frame_interval_ms_stats.p95_val,
            r.frame_interval_ms_stats.p99_val, r.frame_interval_ms_stats.max_val);
    }
    if (r.frame_assemble_ms_stats.count > 0) {
        std::fprintf(
            out, "  assemble ms: min=%.2f avg=%.2f p50=%.2f p95=%.2f p99=%.2f max=%.2f\n",
            r.frame_assemble_ms_stats.min_val, r.frame_assemble_ms_stats.avg_val,
            r.frame_assemble_ms_stats.p50_val, r.frame_assemble_ms_stats.p95_val,
            r.frame_assemble_ms_stats.p99_val, r.frame_assemble_ms_stats.max_val);
    }

    std::fprintf(out, "\n[3] HEVC Annex-B Bitstream\n");
    std::fprintf(
        out, "  annex-b    : ok=%llu missing_start_code=%llu bad_forbidden_bit=%llu\n",
        static_cast<unsigned long long>(r.starts_with_annexb_frames),
        static_cast<unsigned long long>(r.missing_annexb_frames),
        static_cast<unsigned long long>(r.bad_forbidden_bit_frames));
    std::fprintf(
        out, "  param sets : VPS=%llu SPS=%llu PPS=%llu frames\n",
        static_cast<unsigned long long>(r.frames_with_vps),
        static_cast<unsigned long long>(r.frames_with_sps),
        static_cast<unsigned long long>(r.frames_with_pps));
    std::fprintf(
        out,
        "  IRAP/GOP   : irap=%llu (idr=%llu cra=%llu bla=%llu), irap_with_vps_sps_pps=%llu/%llu",
        static_cast<unsigned long long>(r.irap_frames),
        static_cast<unsigned long long>(r.idr_frames),
        static_cast<unsigned long long>(r.cra_frames),
        static_cast<unsigned long long>(r.bla_frames),
        static_cast<unsigned long long>(r.irap_with_full_ps),
        static_cast<unsigned long long>(r.irap_frames));
    if (r.first_irap_frame_index.has_value()) {
        std::fprintf(
            out, ", first_irap_idx=%llu",
            static_cast<unsigned long long>(*r.first_irap_frame_index));
    }
    std::fprintf(out, "\n");
    if (r.irap_gop_frames_stats.count > 0) {
        std::fprintf(
            out, "  GOP frames : min=%.0f avg=%.1f max=%.0f (%.1f..%.1f ms)\n",
            r.irap_gop_frames_stats.min_val, r.irap_gop_frames_stats.avg_val,
            r.irap_gop_frames_stats.max_val, r.irap_gop_ms_stats.min_val,
            r.irap_gop_ms_stats.max_val);
    }
    std::fprintf(
        out, "  VCL slices : multi_vcl_frames=%llu, first_slice_flag(true=%llu false=%llu)\n",
        static_cast<unsigned long long>(r.multi_vcl_frames),
        static_cast<unsigned long long>(r.vcl_first_slice_true),
        static_cast<unsigned long long>(r.vcl_first_slice_false));
    std::fprintf(out, "  NAL hist   :");
    bool any_nal = false;
    for (std::size_t t = 0; t < r.nal_type_counts.size(); ++t) {
        if (r.nal_type_counts[t] > 0) {
            any_nal = true;
            const auto name = hevc_nal_type_name(static_cast<std::uint8_t>(t));
            std::fprintf(
                out, " %.*s(%zu)=%llu", static_cast<int>(name.size()), name.data(), t,
                static_cast<unsigned long long>(r.nal_type_counts[t]));
        }
    }
    if (!any_nal) {
        std::fprintf(out, " (none)");
    }
    std::fprintf(out, "\n");

    if (!r.packet_previews.empty()) {
        std::fprintf(out, "\n[4] First %zu Raw Packets\n", r.packet_previews.size());
        for (const auto& pkt : r.packet_previews) {
            std::fprintf(
                out, "  #%llu t=%.3fms src=%s len=%u",
                static_cast<unsigned long long>(pkt.packet_index), pkt.t_rel_ms,
                pkt.src_endpoint.c_str(), pkt.payload_bytes);
            if (pkt.has_video_header) {
                std::fprintf(
                    out, " [fid=%u frag=%u fb=%u]", pkt.video_header.frame_id,
                    pkt.video_header.frag_index, pkt.video_header.frame_bytes);
            }
            std::fprintf(out, " hex=");
            for (std::byte b : pkt.head_bytes) {
                std::fprintf(out, "%02x", std::to_integer<unsigned>(b));
            }
            std::fprintf(out, "\n");
        }
    }

    if (!r.frame_traces.empty()) {
        std::fprintf(out, "\n[5] First %zu Completed Frames\n", r.frame_traces.size());
        for (const auto& tr : r.frame_traces) {
            std::fprintf(
                out,
                "  #%llu fid=%u bytes=%u frags=%zu t=%.2fms span=%.2fms annexb=%s irap=%s nals=[",
                static_cast<unsigned long long>(tr.seq_index), tr.frame_id, tr.frame_bytes,
                tr.frag_count, tr.t_rel_ms, tr.assemble_span_ms,
                tr.starts_with_annexb ? "yes" : "no", tr.is_irap ? "YES" : "no");
            for (std::size_t i = 0; i < tr.nal_types.size(); ++i) {
                const auto name = hevc_nal_type_name(tr.nal_types[i]);
                std::fprintf(
                    out, "%s%.*s(%u)", i == 0 ? "" : ",", static_cast<int>(name.size()),
                    name.data(), tr.nal_types[i]);
            }
            std::fprintf(out, "]\n");
        }
    }

    if (r.exported_h265_frames > 0 || r.exported_h265_bytes > 0) {
        std::fprintf(
            out, "\n[6] Exported HEVC Annex-B: %llu frames, %llu bytes\n",
            static_cast<unsigned long long>(r.exported_h265_frames),
            static_cast<unsigned long long>(r.exported_h265_bytes));
    }
    std::fprintf(out, "==========================================================\n");
}

inline core::Result<void>
    write_inspection_json(const InspectionReport& r, const std::string& path) {
    detail::UniqueFile file{std::fopen(path.c_str(), "wb")};
    if (!file) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "fopen json report failed", errno));
    }
    std::FILE* out = file.get();
    std::fprintf(out, "{\n");
    std::fprintf(out, "  \"capture_version\": %u,\n", r.file_header.version);
    std::fprintf(out, "  \"listen_port\": %u,\n", r.file_header.listen_port);
    std::fprintf(out, "  \"rcvbuf_bytes\": %u,\n", r.file_header.rcvbuf_bytes);
    std::fprintf(out, "  \"truncated_tail\": %s,\n", r.truncated_tail ? "true" : "false");
    std::fprintf(
        out, "  \"total_packets\": %llu,\n", static_cast<unsigned long long>(r.total_packets));
    std::fprintf(
        out, "  \"total_udp_payload_bytes\": %llu,\n",
        static_cast<unsigned long long>(r.total_udp_payload_bytes));
    std::fprintf(out, "  \"duration_s\": %.6f,\n", r.duration_s);
    std::fprintf(out, "  \"avg_pps\": %.3f,\n", r.avg_pps);
    std::fprintf(out, "  \"avg_mbps\": %.3f,\n", r.avg_mbps);
    std::fprintf(out, "  \"max_kernel_drops\": %u,\n", r.max_kernel_drops);
    std::fprintf(
        out, "  \"packets_lt_8_bytes\": %llu,\n",
        static_cast<unsigned long long>(r.packets_lt_8_bytes));
    std::fprintf(
        out, "  \"packets_eq_8_bytes\": %llu,\n",
        static_cast<unsigned long long>(r.packets_eq_8_bytes));
    std::fprintf(
        out, "  \"packets_gt_1400_bytes\": %llu,\n",
        static_cast<unsigned long long>(r.packets_gt_1400_bytes));
    std::fprintf(
        out, "  \"completed_frames\": %llu,\n",
        static_cast<unsigned long long>(r.completed_frames));
    std::fprintf(out, "  \"completed_fps\": %.3f,\n", r.completed_fps);
    std::fprintf(
        out, "  \"frame_id_wraps\": %llu,\n", static_cast<unsigned long long>(r.frame_id_wraps));
    std::fprintf(
        out, "  \"frame_id_gaps\": %llu,\n", static_cast<unsigned long long>(r.frame_id_gaps));
    std::fprintf(
        out, "  \"duplicate_fragments\": %llu,\n",
        static_cast<unsigned long long>(r.duplicate_fragments));
    std::fprintf(
        out, "  \"out_of_order_fragments\": %llu,\n",
        static_cast<unsigned long long>(r.out_of_order_fragments));
    std::fprintf(
        out, "  \"late_fragments\": %llu,\n", static_cast<unsigned long long>(r.late_fragments));
    std::fprintf(out, "  \"non_last_frag_min_bytes\": %zu,\n", r.non_last_frag_min_bytes);
    std::fprintf(out, "  \"non_last_frag_max_bytes\": %zu,\n", r.non_last_frag_max_bytes);
    std::fprintf(
        out, "  \"non_last_frag_not_1392\": %llu,\n",
        static_cast<unsigned long long>(r.non_last_frag_not_1392));
    std::fprintf(
        out, "  \"starts_with_annexb_frames\": %llu,\n",
        static_cast<unsigned long long>(r.starts_with_annexb_frames));
    std::fprintf(
        out, "  \"missing_annexb_frames\": %llu,\n",
        static_cast<unsigned long long>(r.missing_annexb_frames));
    std::fprintf(
        out, "  \"frames_with_vps\": %llu,\n", static_cast<unsigned long long>(r.frames_with_vps));
    std::fprintf(
        out, "  \"frames_with_sps\": %llu,\n", static_cast<unsigned long long>(r.frames_with_sps));
    std::fprintf(
        out, "  \"frames_with_pps\": %llu,\n", static_cast<unsigned long long>(r.frames_with_pps));
    std::fprintf(out, "  \"irap_frames\": %llu,\n", static_cast<unsigned long long>(r.irap_frames));
    std::fprintf(out, "  \"idr_frames\": %llu,\n", static_cast<unsigned long long>(r.idr_frames));
    std::fprintf(out, "  \"cra_frames\": %llu,\n", static_cast<unsigned long long>(r.cra_frames));
    std::fprintf(
        out, "  \"irap_with_full_ps\": %llu,\n",
        static_cast<unsigned long long>(r.irap_with_full_ps));
    std::fprintf(
        out, "  \"multi_vcl_frames\": %llu,\n",
        static_cast<unsigned long long>(r.multi_vcl_frames));
    std::fprintf(
        out, "  \"exported_h265_frames\": %llu,\n",
        static_cast<unsigned long long>(r.exported_h265_frames));
    std::fprintf(
        out, "  \"exported_h265_bytes\": %llu,\n",
        static_cast<unsigned long long>(r.exported_h265_bytes));
    std::fprintf(out, "  \"nal_type_counts\": {");
    bool first_nal = true;
    for (std::size_t t = 0; t < r.nal_type_counts.size(); ++t) {
        if (r.nal_type_counts[t] == 0) {
            continue;
        }
        std::fprintf(
            out, "%s\"%zu\": %llu", first_nal ? "" : ", ", t,
            static_cast<unsigned long long>(r.nal_type_counts[t]));
        first_nal = false;
    }
    std::fprintf(out, "}\n}\n");
    if (std::fflush(out) != 0) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "fflush json report failed", errno));
    }
    return {};
}

} // namespace terminal::tools::udp_capture
