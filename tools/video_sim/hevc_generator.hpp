#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
}

#include "core/error.hpp"
#include "video/hevc_nal.hpp"

namespace terminal::tools::video_sim {

struct GeneratedFrame {
    std::vector<std::byte> annexb;
    bool is_irap{false};
};

struct SyntheticConfig {
    int width{1280};
    int height{720};
    int fps{30};
    int keyint{30};
    int bitrate_kbps{4000};
    int num_frames{60};
    std::string encoder{"auto"}; // auto | x265 | vaapi
    bool bitrate_wave{false};
};

namespace detail {

struct AvCodecCtxDeleter {
    void operator()(AVCodecContext* ctx) const noexcept { avcodec_free_context(&ctx); }
};
struct AvFrameDeleter {
    void operator()(AVFrame* frame) const noexcept { av_frame_free(&frame); }
};
struct AvPacketDeleter {
    void operator()(AVPacket* pkt) const noexcept { av_packet_free(&pkt); }
};
struct AvFormatCtxDeleter {
    void operator()(AVFormatContext* ctx) const noexcept { avformat_close_input(&ctx); }
};
struct AvBsfCtxDeleter {
    void operator()(AVBSFContext* ctx) const noexcept { av_bsf_free(&ctx); }
};
struct AvBufferRefDeleter {
    void operator()(AVBufferRef* ref) const noexcept { av_buffer_unref(&ref); }
};

using CodecCtxPtr = std::unique_ptr<AVCodecContext, AvCodecCtxDeleter>;
using FramePtr = std::unique_ptr<AVFrame, AvFrameDeleter>;
using PacketPtr = std::unique_ptr<AVPacket, AvPacketDeleter>;
using FormatCtxPtr = std::unique_ptr<AVFormatContext, AvFormatCtxDeleter>;
using BsfCtxPtr = std::unique_ptr<AVBSFContext, AvBsfCtxDeleter>;
using BufferRefPtr = std::unique_ptr<AVBufferRef, AvBufferRefDeleter>;

// 渲染带运动色块、帧序指示条和角落网格的动态 YUV420P 画面，方便肉眼检验流畅度与 180 度旋转。
inline void fill_pattern_yuv420p(AVFrame* frame, int frame_index, bool high_detail) noexcept {
    const int w = frame->width;
    const int h = frame->height;
    const int y_stride = frame->linesize[0];
    const int u_stride = frame->linesize[1];
    const int v_stride = frame->linesize[2];

    const int bar_w = std::max(32, w / 8);
    const int bar_x = (frame_index * 16) % std::max(1, w);
    const int box_size = std::max(48, std::min(w, h) / 6);
    const int box_x = (frame_index * 11) % std::max(1, w - box_size);
    const int box_y = (frame_index * 7) % std::max(1, h - box_size);

    for (int y = 0; y < h; ++y) {
        auto* row = frame->data[0] + static_cast<std::ptrdiff_t>(y) * y_stride;
        const bool top_band = y < std::max(24, h / 16);
        const bool in_box_y = (y >= box_y && y < box_y + box_size);
        for (int x = 0; x < w; ++x) {
            std::uint8_t luma = static_cast<std::uint8_t>(28 + ((x * 160) / std::max(1, w)));
            if (high_detail && (((x ^ y) + frame_index * 13) & 3) == 0) {
                luma = static_cast<std::uint8_t>(luma ^ 0x55U);
            }
            if (top_band) {
                // 顶部二进制帧号指示条（16 位）：便于肉眼确认非静止画面且方向正确。
                const int bit = (x * 16) / std::max(1, w);
                const bool bit_set = ((frame_index >> (15 - std::clamp(bit, 0, 15))) & 1) != 0;
                luma = bit_set ? 235 : 20;
            } else if (x >= bar_x && x < bar_x + bar_w) {
                luma = 215;
            }
            if (in_box_y && x >= box_x && x < box_x + box_size) {
                luma = (((x - box_x) / 8 + (y - box_y) / 8) % 2 == 0) ? 240 : 40;
            }
            row[x] = luma;
        }
    }

    const int cw = w / 2;
    const int ch = h / 2;
    for (int y = 0; y < ch; ++y) {
        auto* u_row = frame->data[1] + static_cast<std::ptrdiff_t>(y) * u_stride;
        auto* v_row = frame->data[2] + static_cast<std::ptrdiff_t>(y) * v_stride;
        for (int x = 0; x < cw; ++x) {
            // 左上红、右上青、左下蓝、右下黄，方便直观辨认 180° 画面旋转是否生效。
            const bool right = x >= cw / 2;
            const bool bottom = y >= ch / 2;
            std::uint8_t u = 128;
            std::uint8_t v = 128;
            if (!bottom && !right) {
                u = 90;
                v = 210;
            } else if (!bottom && right) {
                u = 180;
                v = 90;
            } else if (bottom && !right) {
                u = 210;
                v = 110;
            } else {
                u = 70;
                v = 160;
            }
            u_row[x] = u;
            v_row[x] = v;
        }
    }
}

inline void fill_pattern_nv12(AVFrame* frame, int frame_index, bool high_detail) noexcept {
    const int w = frame->width;
    const int h = frame->height;
    const int y_stride = frame->linesize[0];
    const int uv_stride = frame->linesize[1];

    const int bar_w = std::max(32, w / 8);
    const int bar_x = (frame_index * 16) % std::max(1, w);

    for (int y = 0; y < h; ++y) {
        auto* row = frame->data[0] + static_cast<std::ptrdiff_t>(y) * y_stride;
        const bool top_band = y < std::max(24, h / 16);
        for (int x = 0; x < w; ++x) {
            std::uint8_t luma = static_cast<std::uint8_t>(28 + ((x * 160) / std::max(1, w)));
            if (high_detail && (((x ^ y) + frame_index * 13) & 3) == 0) {
                luma = static_cast<std::uint8_t>(luma ^ 0x55U);
            }
            if (top_band) {
                const int bit = (x * 16) / std::max(1, w);
                const bool bit_set = ((frame_index >> (15 - std::clamp(bit, 0, 15))) & 1) != 0;
                luma = bit_set ? 235 : 20;
            } else if (x >= bar_x && x < bar_x + bar_w) {
                luma = 215;
            }
            row[x] = luma;
        }
    }

    const int cw = w / 2;
    const int ch = h / 2;
    for (int y = 0; y < ch; ++y) {
        auto* uv_row = frame->data[1] + static_cast<std::ptrdiff_t>(y) * uv_stride;
        for (int x = 0; x < cw; ++x) {
            const bool right = x >= cw / 2;
            const bool bottom = y >= ch / 2;
            std::uint8_t u = 128;
            std::uint8_t v = 128;
            if (!bottom && !right) {
                u = 90;
                v = 210;
            } else if (!bottom && right) {
                u = 180;
                v = 90;
            } else if (bottom && !right) {
                u = 210;
                v = 110;
            } else {
                u = 70;
                v = 160;
            }
            uv_row[x * 2] = u;
            uv_row[x * 2 + 1] = v;
        }
    }
}

inline core::Result<std::vector<GeneratedFrame>> generate_with_x265(const SyntheticConfig& config) {
    const AVCodec* codec = avcodec_find_encoder_by_name("libx265");
    if (codec == nullptr) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "libx265 encoder not found"));
    }

    CodecCtxPtr ctx{avcodec_alloc_context3(codec)};
    if (!ctx) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "avcodec_alloc_context3 failed"));
    }
    ctx->width = config.width;
    ctx->height = config.height;
    ctx->pix_fmt = AV_PIX_FMT_YUV420P;
    ctx->time_base = AVRational{1, std::max(1, config.fps)};
    ctx->framerate = AVRational{std::max(1, config.fps), 1};
    ctx->gop_size = std::max(1, config.keyint);
    ctx->max_b_frames = 0;
    ctx->bit_rate = static_cast<std::int64_t>(std::max(100, config.bitrate_kbps)) * 1000LL;
    ctx->thread_count = 4;

    (void)av_opt_set(ctx->priv_data, "preset", "ultrafast", 0);
    (void)av_opt_set(ctx->priv_data, "tune", "zerolatency", 0);
    const std::string x265_params =
        "repeat-headers=1:bframes=0:scenecut=0:keyint=" + std::to_string(std::max(1, config.keyint))
        + ":min-keyint=" + std::to_string(std::max(1, config.keyint)) + ":log-level=error";
    (void)av_opt_set(ctx->priv_data, "x265-params", x265_params.c_str(), 0);

    if (avcodec_open2(ctx.get(), codec, nullptr) < 0) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "libx265 avcodec_open2 failed"));
    }

    FramePtr frame{av_frame_alloc()};
    PacketPtr pkt{av_packet_alloc()};
    if (!frame || !pkt) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "av_frame/packet alloc failed"));
    }
    frame->format = ctx->pix_fmt;
    frame->width = ctx->width;
    frame->height = ctx->height;
    if (av_frame_get_buffer(frame.get(), 32) < 0) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "av_frame_get_buffer failed"));
    }

    std::vector<GeneratedFrame> out;
    out.reserve(static_cast<std::size_t>(std::max(1, config.num_frames)));

    auto drain_packets = [&]() -> core::Result<void> {
        for (;;) {
            const int rc = avcodec_receive_packet(ctx.get(), pkt.get());
            if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
                return {};
            }
            if (rc < 0) {
                return tl::make_unexpected(
                    core::make_error(core::ErrorCode::Io, "avcodec_receive_packet failed"));
            }
            if (pkt->size > 0) {
                GeneratedFrame gf{};
                gf.annexb.resize(static_cast<std::size_t>(pkt->size));
                std::memcpy(gf.annexb.data(), pkt->data, static_cast<std::size_t>(pkt->size));
                const auto info = video::inspect_hevc_access_unit(gf.annexb);
                gf.is_irap = info.is_irap;
                out.push_back(std::move(gf));
            }
            av_packet_unref(pkt.get());
        }
    };

    for (int i = 0; i < config.num_frames; ++i) {
        if (av_frame_make_writable(frame.get()) < 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "av_frame_make_writable failed"));
        }
        const bool high_detail = config.bitrate_wave && ((i / std::max(1, config.keyint)) % 2 == 1);
        fill_pattern_yuv420p(frame.get(), i, high_detail);
        frame->pts = i;
        if (avcodec_send_frame(ctx.get(), frame.get()) < 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "avcodec_send_frame failed"));
        }
        if (auto res = drain_packets(); !res) {
            return tl::make_unexpected(res.error());
        }
    }

    (void)avcodec_send_frame(ctx.get(), nullptr);
    if (auto res = drain_packets(); !res) {
        return tl::make_unexpected(res.error());
    }
    return out;
}

inline core::Result<std::vector<GeneratedFrame>>
    generate_with_vaapi(const SyntheticConfig& config) {
    const AVCodec* codec = avcodec_find_encoder_by_name("hevc_vaapi");
    if (codec == nullptr) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "hevc_vaapi encoder not found"));
    }

    AVBufferRef* raw_hw_dev = nullptr;
    if (av_hwdevice_ctx_create(
            &raw_hw_dev, AV_HWDEVICE_TYPE_VAAPI, "/dev/dri/renderD128", nullptr, 0)
        < 0) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "vaapi hwdevice init failed"));
    }
    BufferRefPtr hw_dev{raw_hw_dev};

    CodecCtxPtr ctx{avcodec_alloc_context3(codec)};
    if (!ctx) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "avcodec_alloc_context3 failed"));
    }
    ctx->width = config.width;
    ctx->height = config.height;
    ctx->pix_fmt = AV_PIX_FMT_VAAPI;
    ctx->time_base = AVRational{1, std::max(1, config.fps)};
    ctx->framerate = AVRational{std::max(1, config.fps), 1};
    ctx->gop_size = std::max(1, config.keyint);
    ctx->max_b_frames = 0;
    ctx->bit_rate = static_cast<std::int64_t>(std::max(100, config.bitrate_kbps)) * 1000LL;

    BufferRefPtr hw_frames_ref{av_hwframe_ctx_alloc(hw_dev.get())};
    if (!hw_frames_ref) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "av_hwframe_ctx_alloc failed"));
    }
    auto* frames_ctx = reinterpret_cast<AVHWFramesContext*>(hw_frames_ref->data);
    frames_ctx->format = AV_PIX_FMT_VAAPI;
    frames_ctx->sw_format = AV_PIX_FMT_NV12;
    frames_ctx->width = config.width;
    frames_ctx->height = config.height;
    frames_ctx->initial_pool_size = 16;
    if (av_hwframe_ctx_init(hw_frames_ref.get()) < 0) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "av_hwframe_ctx_init failed"));
    }
    ctx->hw_frames_ctx = av_buffer_ref(hw_frames_ref.get());

    if (avcodec_open2(ctx.get(), codec, nullptr) < 0) {
        return tl::make_unexpected(core::make_error(core::ErrorCode::Io, "hevc_vaapi open failed"));
    }

    FramePtr sw_frame{av_frame_alloc()};
    FramePtr hw_frame{av_frame_alloc()};
    PacketPtr pkt{av_packet_alloc()};
    if (!sw_frame || !hw_frame || !pkt) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "av_frame/packet alloc failed"));
    }
    sw_frame->format = AV_PIX_FMT_NV12;
    sw_frame->width = ctx->width;
    sw_frame->height = ctx->height;
    if (av_frame_get_buffer(sw_frame.get(), 32) < 0) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "sw_frame get_buffer failed"));
    }

    std::vector<GeneratedFrame> out;
    out.reserve(static_cast<std::size_t>(std::max(1, config.num_frames)));

    auto drain_packets = [&]() -> core::Result<void> {
        for (;;) {
            const int rc = avcodec_receive_packet(ctx.get(), pkt.get());
            if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
                return {};
            }
            if (rc < 0) {
                return tl::make_unexpected(
                    core::make_error(core::ErrorCode::Io, "vaapi receive_packet failed"));
            }
            if (pkt->size > 0) {
                GeneratedFrame gf{};
                gf.annexb.resize(static_cast<std::size_t>(pkt->size));
                std::memcpy(gf.annexb.data(), pkt->data, static_cast<std::size_t>(pkt->size));
                const auto info = video::inspect_hevc_access_unit(gf.annexb);
                gf.is_irap = info.is_irap;
                out.push_back(std::move(gf));
            }
            av_packet_unref(pkt.get());
        }
    };

    for (int i = 0; i < config.num_frames; ++i) {
        if (av_frame_make_writable(sw_frame.get()) < 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "sw_frame make_writable failed"));
        }
        const bool high_detail = config.bitrate_wave && ((i / std::max(1, config.keyint)) % 2 == 1);
        fill_pattern_nv12(sw_frame.get(), i, high_detail);

        av_frame_unref(hw_frame.get());
        if (av_hwframe_get_buffer(ctx->hw_frames_ctx, hw_frame.get(), 0) < 0
            || av_hwframe_transfer_data(hw_frame.get(), sw_frame.get(), 0) < 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "vaapi upload frame failed"));
        }
        hw_frame->pts = i;
        if (avcodec_send_frame(ctx.get(), hw_frame.get()) < 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "vaapi send_frame failed"));
        }
        if (auto res = drain_packets(); !res) {
            return tl::make_unexpected(res.error());
        }
    }

    (void)avcodec_send_frame(ctx.get(), nullptr);
    if (auto res = drain_packets(); !res) {
        return tl::make_unexpected(res.error());
    }
    return out;
}

} // namespace detail

// 从一个完整 Annex-B 访问单元中剥离 VPS/SPS/PPS（用于故障注入测试参数集缓存）。
inline std::vector<std::byte> strip_param_sets(std::span<const std::byte> au) {
    std::vector<std::byte> out;
    out.reserve(au.size());

    std::size_t sc_off = 0;
    std::size_t sc_len = 0;
    if (!video::detail::find_start_code(au, 0, sc_off, sc_len)) {
        out.assign(au.begin(), au.end());
        return out;
    }

    while (sc_off + sc_len < au.size()) {
        const std::size_t nal_off = sc_off + sc_len;
        std::size_t next_off = 0;
        std::size_t next_len = 0;
        const bool has_next = video::detail::find_start_code(au, nal_off, next_off, next_len);
        const std::size_t end_off = has_next ? next_off : au.size();

        bool drop = false;
        if (end_off >= nal_off + 2) {
            const auto b0 = std::to_integer<std::uint8_t>(au[nal_off]);
            const auto nal_type = static_cast<std::uint8_t>((b0 >> 1U) & 0x3FU);
            drop =
                (nal_type == video::kNalVps || nal_type == video::kNalSps
                 || nal_type == video::kNalPps);
        }
        if (!drop) {
            out.insert(
                out.end(), au.begin() + static_cast<std::ptrdiff_t>(sc_off),
                au.begin() + static_cast<std::ptrdiff_t>(end_off));
        }
        if (!has_next) {
            break;
        }
        sc_off = next_off;
        sc_len = next_len;
    }
    return out;
}

inline core::Result<std::vector<GeneratedFrame>>
    generate_synthetic_frames(const SyntheticConfig& config) {
    av_log_set_level(AV_LOG_ERROR);
    if (config.encoder == "vaapi") {
        return detail::generate_with_vaapi(config);
    }
    if (config.encoder == "x265") {
        return detail::generate_with_x265(config);
    }
    // auto：优先 x265 保证无 GPU 容器与 CI 100% 确定性；若找不到则尝试 VA-API。
    auto x265 = detail::generate_with_x265(config);
    if (x265) {
        return x265;
    }
    return detail::generate_with_vaapi(config);
}

// 从外部 .h265 / .mkv / .mp4 文件读取 HEVC 访问单元列表（必要时自动用 hevc_mp4toannexb 转换）。
inline core::Result<std::vector<GeneratedFrame>>
    load_hevc_frames_from_file(const std::string& path, std::size_t max_frames = 3600) {
    av_log_set_level(AV_LOG_ERROR);
    AVFormatContext* raw_fmt = nullptr;
    if (avformat_open_input(&raw_fmt, path.c_str(), nullptr, nullptr) < 0) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "avformat_open_input failed"));
    }
    detail::FormatCtxPtr fmt{raw_fmt};
    if (avformat_find_stream_info(fmt.get(), nullptr) < 0) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Io, "avformat_find_stream_info failed"));
    }

    int stream_idx = -1;
    for (unsigned int i = 0; i < fmt->nb_streams; ++i) {
        if (fmt->streams[i]->codecpar->codec_id == AV_CODEC_ID_HEVC) {
            stream_idx = static_cast<int>(i);
            break;
        }
    }
    if (stream_idx < 0) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Protocol, "no HEVC stream in input file"));
    }

    const AVCodecParameters* par = fmt->streams[stream_idx]->codecpar;
    const bool is_hvcc =
        (par->extradata != nullptr && par->extradata_size >= 23 && par->extradata[0] == 1);

    detail::BsfCtxPtr bsf;
    if (is_hvcc) {
        const AVBitStreamFilter* filter = av_bsf_get_by_name("hevc_mp4toannexb");
        if (filter == nullptr) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "hevc_mp4toannexb bsf missing"));
        }
        AVBSFContext* raw_bsf = nullptr;
        if (av_bsf_alloc(filter, &raw_bsf) < 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "av_bsf_alloc failed"));
        }
        bsf.reset(raw_bsf);
        if (avcodec_parameters_copy(bsf->par_in, par) < 0 || av_bsf_init(bsf.get()) < 0) {
            return tl::make_unexpected(core::make_error(core::ErrorCode::Io, "av_bsf_init failed"));
        }
    }

    detail::PacketPtr pkt{av_packet_alloc()};
    if (!pkt) {
        return tl::make_unexpected(core::make_error(core::ErrorCode::Io, "av_packet_alloc failed"));
    }

    std::vector<GeneratedFrame> out;
    while (out.size() < max_frames && av_read_frame(fmt.get(), pkt.get()) >= 0) {
        if (pkt->stream_index != stream_idx) {
            av_packet_unref(pkt.get());
            continue;
        }
        if (bsf) {
            if (av_bsf_send_packet(bsf.get(), pkt.get()) < 0) {
                av_packet_unref(pkt.get());
                continue;
            }
            while (av_bsf_receive_packet(bsf.get(), pkt.get()) == 0) {
                if (pkt->size > 0) {
                    GeneratedFrame gf{};
                    gf.annexb.resize(static_cast<std::size_t>(pkt->size));
                    std::memcpy(gf.annexb.data(), pkt->data, static_cast<std::size_t>(pkt->size));
                    gf.is_irap = video::inspect_hevc_access_unit(gf.annexb).is_irap;
                    out.push_back(std::move(gf));
                }
                av_packet_unref(pkt.get());
            }
        } else {
            if (pkt->size > 0) {
                GeneratedFrame gf{};
                gf.annexb.resize(static_cast<std::size_t>(pkt->size));
                std::memcpy(gf.annexb.data(), pkt->data, static_cast<std::size_t>(pkt->size));
                gf.is_irap = video::inspect_hevc_access_unit(gf.annexb).is_irap;
                out.push_back(std::move(gf));
            }
            av_packet_unref(pkt.get());
        }
    }

    if (out.empty()) {
        return tl::make_unexpected(
            core::make_error(core::ErrorCode::Protocol, "no HEVC frames decoded from input"));
    }
    return out;
}

// 实时逐帧 HEVC 编码器（用于 --realtime-encode 模式，直观观察动态帧序条与真实端到端延迟）。
class RealtimeHevcEncoder {
public:
    core::Result<void> open(const SyntheticConfig& config) {
        av_log_set_level(AV_LOG_ERROR);
        config_ = config;
        const AVCodec* codec = avcodec_find_encoder_by_name("libx265");
        if (codec == nullptr) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "libx265 encoder not found"));
        }
        ctx_.reset(avcodec_alloc_context3(codec));
        frame_.reset(av_frame_alloc());
        pkt_.reset(av_packet_alloc());
        if (!ctx_ || !frame_ || !pkt_) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "realtime encoder alloc failed"));
        }
        ctx_->width = config.width;
        ctx_->height = config.height;
        ctx_->pix_fmt = AV_PIX_FMT_YUV420P;
        ctx_->time_base = AVRational{1, std::max(1, config.fps)};
        ctx_->framerate = AVRational{std::max(1, config.fps), 1};
        ctx_->gop_size = std::max(1, config.keyint);
        ctx_->max_b_frames = 0;
        ctx_->bit_rate = static_cast<std::int64_t>(std::max(100, config.bitrate_kbps)) * 1000LL;
        ctx_->thread_count = 4;

        (void)av_opt_set(ctx_->priv_data, "preset", "ultrafast", 0);
        (void)av_opt_set(ctx_->priv_data, "tune", "zerolatency", 0);
        const std::string x265_params = "repeat-headers=1:bframes=0:scenecut=0:keyint="
                                      + std::to_string(std::max(1, config.keyint))
                                      + ":min-keyint=" + std::to_string(std::max(1, config.keyint))
                                      + ":log-level=error";
        (void)av_opt_set(ctx_->priv_data, "x265-params", x265_params.c_str(), 0);

        if (avcodec_open2(ctx_.get(), codec, nullptr) < 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "realtime libx265 open failed"));
        }
        frame_->format = ctx_->pix_fmt;
        frame_->width = ctx_->width;
        frame_->height = ctx_->height;
        if (av_frame_get_buffer(frame_.get(), 32) < 0) {
            return tl::make_unexpected(
                core::make_error(core::ErrorCode::Io, "realtime frame get_buffer failed"));
        }
        return {};
    }

    bool encode_next(GeneratedFrame& out) {
        if (!ctx_ || !frame_ || !pkt_ || av_frame_make_writable(frame_.get()) < 0) {
            return false;
        }
        const bool high_detail =
            config_.bitrate_wave && ((frame_index_ / std::max(1, config_.keyint)) % 2 == 1);
        detail::fill_pattern_yuv420p(frame_.get(), frame_index_, high_detail);
        frame_->pts = frame_index_++;
        if (avcodec_send_frame(ctx_.get(), frame_.get()) < 0) {
            return false;
        }
        const int rc = avcodec_receive_packet(ctx_.get(), pkt_.get());
        if (rc != 0 || pkt_->size <= 0) {
            return false;
        }
        out.annexb.resize(static_cast<std::size_t>(pkt_->size));
        std::memcpy(out.annexb.data(), pkt_->data, static_cast<std::size_t>(pkt_->size));
        out.is_irap = video::inspect_hevc_access_unit(out.annexb).is_irap;
        av_packet_unref(pkt_.get());
        return true;
    }

private:
    SyntheticConfig config_{};
    detail::CodecCtxPtr ctx_;
    detail::FramePtr frame_;
    detail::PacketPtr pkt_;
    int frame_index_{0};
};

} // namespace terminal::tools::video_sim
