#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <span>
#include <vector>

#include "core/clock.hpp"
#include "video/protocol.hpp"

namespace terminal::video {

inline constexpr std::size_t kDefaultReassemblerSlots = 8;
inline constexpr std::size_t kMaxFragsPerFrame = 4096;
inline constexpr std::size_t kCompletedWindowSize = 64;
inline constexpr std::int64_t kDefaultFrameTimeoutNs = 60'000'000;
inline constexpr std::int64_t kStreamGapResetNs = 1'000'000'000;
inline constexpr std::int16_t kDefaultMaxFrameLead = 3;

struct ReassemblerConfig {
    std::size_t max_frame_bytes{kMaxFrameBytes};
    std::size_t max_datagram_bytes{kOfficialMaxDatagramBytes};
    bool strict_datagram_limit{true};
    std::int64_t frame_timeout_ns{kDefaultFrameTimeoutNs};
    std::int16_t max_frame_lead{kDefaultMaxFrameLead};
    std::size_t initial_slot_reserve_bytes{256U * 1024U};
};

struct ReassembledFrameView {
    std::uint16_t frame_id{0};
    std::int64_t first_pkt_mono_ns{0};
    std::int64_t assembled_mono_ns{0};
    std::span<const std::byte> payload;
};

struct ReassemblerStats {
    std::uint64_t packets_received{0};
    std::uint64_t packets_rejected{0};
    std::uint64_t duplicate_frags{0};
    std::uint64_t late_frags{0};
    std::uint64_t frames_assembled{0};
    std::uint64_t frames_timed_out{0};
    std::uint64_t frames_evicted_lead{0};
    std::uint64_t frames_evicted_pool{0};
    std::uint64_t stream_resets{0};

    [[nodiscard]] std::uint64_t frames_dropped() const noexcept {
        return frames_timed_out + frames_evicted_lead + frames_evicted_pool;
    }
};

// 单线程无锁固定槽位环形重组池：
// - 支持乱序分片、非等长分片（绝不按 frag_index * 1392 计算偏移）；
// - 严格校验 0..k 连续覆盖且精确等于 frame_bytes，残帧绝不流出；
// - 模 2^16 帧号滑窗滤除迟到分片，并自动识别发送端重启跳变。
class Reassembler {
public:
    using FrameCallback = std::function<void(const ReassembledFrameView&)>;

    explicit Reassembler(ReassemblerConfig config = {})
        : config_{config} {
        if (config_.max_frame_bytes == 0 || config_.max_frame_bytes > kMaxFrameBytes) {
            config_.max_frame_bytes = kMaxFrameBytes;
        }
        if (config_.frame_timeout_ns <= 0) {
            config_.frame_timeout_ns = kDefaultFrameTimeoutNs;
        }
        if (config_.max_frame_lead <= 0) {
            config_.max_frame_lead = kDefaultMaxFrameLead;
        }
        for (auto& slot : slots_) {
            slot.storage.reserve(config_.initial_slot_reserve_bytes);
            slot.frags.resize(kMaxFragsPerFrame);
        }
        assembled_scratch_.reserve(config_.initial_slot_reserve_bytes);
    }

    void reset() noexcept {
        for (auto& slot : slots_) {
            clear_slot(slot);
        }
        completed_count_ = 0;
        completed_pos_ = 0;
        has_latest_frame_ = false;
        latest_frame_id_ = 0;
        out_of_window_streak_ = 0;
    }

    // 喂入一包原始 UDP 数据报；若凑齐完整帧则立即同步回调 on_frame。
    void push_datagram(
        std::span<const std::byte> datagram, std::int64_t now_ns, const FrameCallback& on_frame) {
        ++stats_.packets_received;
        if (datagram.size() <= kUdpHeaderBytes) {
            ++stats_.packets_rejected;
            return;
        }
        if (config_.strict_datagram_limit && datagram.size() > config_.max_datagram_bytes) {
            ++stats_.packets_rejected;
            return;
        }

        const auto hdr_res = decode_udp_header(datagram);
        if (!hdr_res) {
            ++stats_.packets_rejected;
            return;
        }
        const UdpHeader hdr = *hdr_res;
        const auto payload = datagram.subspan(kUdpHeaderBytes);
        if (hdr.frame_bytes == 0 || hdr.frame_bytes > config_.max_frame_bytes
            || hdr.frag_index >= kMaxFragsPerFrame || payload.size() > hdr.frame_bytes) {
            ++stats_.packets_rejected;
            return;
        }

        // 长时间断流或连续大幅跳变（发送端重启）：重置滑窗基线。
        if (has_latest_frame_ && last_rx_ns_ > 0 && (now_ns - last_rx_ns_) >= kStreamGapResetNs) {
            const auto gap_diff = frame_id_diff(hdr.frame_id, latest_frame_id_);
            if (gap_diff < 0 || gap_diff > 64) {
                reset_for_sender_restart();
            }
        }
        last_rx_ns_ = now_ns;

        if (has_latest_frame_) {
            const std::int16_t diff = frame_id_diff(hdr.frame_id, latest_frame_id_);
            if (diff < -static_cast<std::int16_t>(kCompletedWindowSize) || diff > 1000) {
                ++out_of_window_streak_;
                if (out_of_window_streak_ >= 3) {
                    reset_for_sender_restart();
                } else {
                    ++stats_.late_frags;
                    return;
                }
            } else {
                out_of_window_streak_ = 0;
            }
        }

        if (is_completed_or_expired(hdr.frame_id)) {
            ++stats_.late_frags;
            return;
        }

        // 先淘汰已超时或落后最新帧号过多的残帧槽位。
        expire(now_ns);
        if (has_latest_frame_) {
            if (frame_id_diff(hdr.frame_id, latest_frame_id_) > 0) {
                latest_frame_id_ = hdr.frame_id;
                evict_lagging_slots(latest_frame_id_);
            }
        } else {
            has_latest_frame_ = true;
            latest_frame_id_ = hdr.frame_id;
        }

        Slot* slot = find_slot(hdr.frame_id);
        if (slot == nullptr) {
            slot = acquire_slot(hdr.frame_id, hdr.frame_bytes, now_ns);
        }

        // 同帧 frame_bytes 冲突：拒收该异常分片，保留已建立槽位等待合法分片或超时。
        if (slot->frame_bytes != hdr.frame_bytes) {
            ++stats_.packets_rejected;
            return;
        }

        auto& meta = slot->frags[hdr.frag_index];
        if (meta.present) {
            ++stats_.duplicate_frags;
            return;
        }

        if (slot->received_bytes + payload.size() > slot->frame_bytes) {
            ++stats_.packets_rejected;
            return;
        }

        const std::size_t write_offset = slot->storage.size();
        slot->storage.resize(write_offset + payload.size());
        std::memcpy(slot->storage.data() + write_offset, payload.data(), payload.size());

        meta.offset = static_cast<std::uint32_t>(write_offset);
        meta.length = static_cast<std::uint16_t>(payload.size());
        meta.present = true;

        if (hdr.frag_index != slot->frag_count) {
            slot->in_order = false;
        }
        ++slot->frag_count;
        slot->touched_indices.push_back(hdr.frag_index);
        if (hdr.frag_index > slot->max_frag_index) {
            slot->max_frag_index = hdr.frag_index;
        }
        slot->received_bytes += payload.size();
        slot->last_pkt_ns = now_ns;

        if (slot->received_bytes != slot->frame_bytes) {
            return;
        }

        // 严格连续覆盖校验：必须覆盖 0..max_frag_index 无任何空洞。
        if (slot->frag_count != static_cast<std::size_t>(slot->max_frag_index) + 1U) {
            ++stats_.packets_rejected;
            record_finished(slot->frame_id);
            clear_slot(*slot);
            return;
        }

        std::span<const std::byte> frame_span;
        if (slot->in_order) {
            frame_span = std::span<const std::byte>{slot->storage.data(), slot->storage.size()};
        } else {
            assembled_scratch_.clear();
            assembled_scratch_.reserve(slot->frame_bytes);
            for (std::uint32_t idx = 0; idx <= slot->max_frag_index; ++idx) {
                const auto& frag = slot->frags[idx];
                if (!frag.present) {
                    ++stats_.packets_rejected;
                    record_finished(slot->frame_id);
                    clear_slot(*slot);
                    return;
                }
                const auto* src = slot->storage.data() + frag.offset;
                assembled_scratch_.insert(assembled_scratch_.end(), src, src + frag.length);
            }
            if (assembled_scratch_.size() != slot->frame_bytes) {
                ++stats_.packets_rejected;
                record_finished(slot->frame_id);
                clear_slot(*slot);
                return;
            }
            frame_span =
                std::span<const std::byte>{assembled_scratch_.data(), assembled_scratch_.size()};
        }

        const ReassembledFrameView view{
            slot->frame_id,
            slot->first_pkt_ns,
            now_ns,
            frame_span,
        };
        ++stats_.frames_assembled;
        record_finished(slot->frame_id);
        clear_slot(*slot);

        if (on_frame) {
            on_frame(view);
        }
    }

    // 主动淘汰超时的残帧（可在无包到达时周期调用）。
    void expire(std::int64_t now_ns) noexcept {
        for (auto& slot : slots_) {
            if (!slot.active) {
                continue;
            }
            if (now_ns - slot.first_pkt_ns >= config_.frame_timeout_ns) {
                ++stats_.frames_timed_out;
                record_finished(slot.frame_id);
                clear_slot(slot);
            }
        }
    }

    [[nodiscard]] const ReassemblerStats& stats() const noexcept { return stats_; }

    [[nodiscard]] std::size_t active_slots() const noexcept {
        std::size_t count = 0;
        for (const auto& slot : slots_) {
            if (slot.active) {
                ++count;
            }
        }
        return count;
    }

private:
    struct FragMeta {
        std::uint32_t offset{0};
        std::uint16_t length{0};
        bool present{false};
    };

    struct Slot {
        bool active{false};
        bool in_order{true};
        std::uint16_t frame_id{0};
        std::uint32_t frame_bytes{0};
        std::size_t received_bytes{0};
        std::size_t frag_count{0};
        std::uint16_t max_frag_index{0};
        std::int64_t first_pkt_ns{0};
        std::int64_t last_pkt_ns{0};
        std::vector<std::byte> storage;
        std::vector<FragMeta> frags;
        std::vector<std::uint16_t> touched_indices;
    };

    void clear_slot(Slot& slot) noexcept {
        for (const std::uint16_t idx : slot.touched_indices) {
            slot.frags[idx] = FragMeta{};
        }
        slot.touched_indices.clear();
        slot.storage.clear();
        slot.active = false;
        slot.in_order = true;
        slot.frame_id = 0;
        slot.frame_bytes = 0;
        slot.received_bytes = 0;
        slot.frag_count = 0;
        slot.max_frag_index = 0;
        slot.first_pkt_ns = 0;
        slot.last_pkt_ns = 0;
    }

    Slot* find_slot(std::uint16_t frame_id) noexcept {
        for (auto& slot : slots_) {
            if (slot.active && slot.frame_id == frame_id) {
                return &slot;
            }
        }
        return nullptr;
    }

    Slot* acquire_slot(std::uint16_t frame_id, std::uint32_t frame_bytes, std::int64_t now_ns) {
        for (auto& slot : slots_) {
            if (!slot.active) {
                init_slot(slot, frame_id, frame_bytes, now_ns);
                return &slot;
            }
        }
        // 槽位全满：淘汰最老的残帧槽位。
        Slot* oldest = &slots_[0];
        for (std::size_t i = 1; i < slots_.size(); ++i) {
            if (frame_id_diff(slots_[i].frame_id, oldest->frame_id) < 0) {
                oldest = &slots_[i];
            }
        }
        ++stats_.frames_evicted_pool;
        record_finished(oldest->frame_id);
        clear_slot(*oldest);
        init_slot(*oldest, frame_id, frame_bytes, now_ns);
        return oldest;
    }

    static void init_slot(
        Slot& slot, std::uint16_t frame_id, std::uint32_t frame_bytes,
        std::int64_t now_ns) noexcept {
        slot.active = true;
        slot.in_order = true;
        slot.frame_id = frame_id;
        slot.frame_bytes = frame_bytes;
        slot.received_bytes = 0;
        slot.frag_count = 0;
        slot.max_frag_index = 0;
        slot.first_pkt_ns = now_ns;
        slot.last_pkt_ns = now_ns;
        slot.storage.clear();
        slot.touched_indices.clear();
    }

    void evict_lagging_slots(std::uint16_t newest_id) noexcept {
        for (auto& slot : slots_) {
            if (!slot.active) {
                continue;
            }
            if (frame_id_diff(newest_id, slot.frame_id) > config_.max_frame_lead) {
                ++stats_.frames_evicted_lead;
                record_finished(slot.frame_id);
                clear_slot(slot);
            }
        }
    }

    void record_finished(std::uint16_t frame_id) noexcept {
        completed_ring_[completed_pos_] = frame_id;
        completed_pos_ = (completed_pos_ + 1U) % kCompletedWindowSize;
        if (completed_count_ < kCompletedWindowSize) {
            ++completed_count_;
        }
    }

    [[nodiscard]] bool is_completed_or_expired(std::uint16_t frame_id) const noexcept {
        for (std::size_t i = 0; i < completed_count_; ++i) {
            if (completed_ring_[i] == frame_id) {
                return true;
            }
        }
        if (has_latest_frame_) {
            const std::int16_t diff = frame_id_diff(frame_id, latest_frame_id_);
            if (diff < -config_.max_frame_lead
                && diff >= -static_cast<std::int16_t>(kCompletedWindowSize)) {
                return true;
            }
        }
        return false;
    }

    void reset_for_sender_restart() noexcept {
        reset();
        ++stats_.stream_resets;
    }

    ReassemblerConfig config_{};
    std::array<Slot, kDefaultReassemblerSlots> slots_{};
    std::vector<std::byte> assembled_scratch_;
    std::array<std::uint16_t, kCompletedWindowSize> completed_ring_{};
    std::size_t completed_count_{0};
    std::size_t completed_pos_{0};
    bool has_latest_frame_{false};
    std::uint16_t latest_frame_id_{0};
    std::int64_t last_rx_ns_{0};
    std::uint32_t out_of_window_streak_{0};
    ReassemblerStats stats_{};
};

} // namespace terminal::video
