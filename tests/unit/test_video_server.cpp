#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include "video/hevc_nal.hpp"
#include "video/protocol.hpp"
#include "video/video_server.hpp"

namespace {

namespace video = terminal::video;

std::vector<std::byte>
    make_nal_frame(bool with_ps, std::uint8_t vcl_nal_type, std::size_t payload_pad) {
    std::vector<std::byte> out;
    auto add = [&](std::uint8_t type, std::size_t extra) {
        out.push_back(std::byte{0x00});
        out.push_back(std::byte{0x00});
        out.push_back(std::byte{0x00});
        out.push_back(std::byte{0x01});
        out.push_back(static_cast<std::byte>((type & 0x3FU) << 1U));
        out.push_back(std::byte{0x01});
        for (std::size_t i = 0; i < extra; ++i) {
            out.push_back(static_cast<std::byte>((i + type) & 0xFFU));
        }
    };
    if (with_ps) {
        add(video::kNalVps, 8);
        add(video::kNalSps, 16);
        add(video::kNalPps, 8);
    }
    add(vcl_nal_type, payload_pad);
    return out;
}

int connect_client(const std::string& path) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.data(), path.size());
    addr.sun_path[path.size()] = '\0';
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

bool read_exact(int fd, std::byte* dst, std::size_t len) {
    std::size_t got = 0;
    while (got < len) {
        const ssize_t n = ::recv(fd, dst + got, len - got, 0);
        if (n <= 0) {
            return false;
        }
        got += static_cast<std::size_t>(n);
    }
    return true;
}

bool recv_stream_frame(int fd, video::StreamFrameHeader& hdr, std::vector<std::byte>& payload) {
    std::array<std::byte, video::kStreamHeaderBytes> raw{};
    if (!read_exact(fd, raw.data(), raw.size())) {
        return false;
    }
    auto parsed = video::decode_stream_header(raw);
    if (!parsed) {
        return false;
    }
    hdr = *parsed;
    payload.resize(hdr.payload_bytes);
    return read_exact(fd, payload.data(), payload.size());
}

TEST(VideoServer, WaitsForIrapInjectsCachedParamSetsAndGuardsGopOnCongestion) {
    const auto sock = (std::filesystem::temp_directory_path()
                       / ("alliance_test_video_srv_" + std::to_string(::getpid()) + ".sock"))
                          .string();

    video::VideoServerConfig cfg{};
    cfg.socket_path = sock;
    cfg.max_pending_frames = 2;
    video::VideoServer server{cfg};
    ASSERT_TRUE(server.open().has_value());

    // 先喂入一帧含参数集的 IRAP 暖缓存（尚无客户端）。
    video::ParamSetCache cache;
    const auto init_irap = make_nal_frame(true, 19, 64);
    const auto init_info = video::inspect_hevc_access_unit(init_irap);
    ASSERT_TRUE(cache.update(init_irap, init_info));

    const int client_fd = connect_client(sock);
    ASSERT_GE(client_fd, 0);
    server.poll();
    EXPECT_EQ(server.active_clients(), 1U);

    // 1. 新客户端先收到 P 帧应被丢弃（awaiting_irap）。
    const auto p_frame = make_nal_frame(false, 1, 64);
    const auto p_info = video::inspect_hevc_access_unit(p_frame);
    server.push_frame(1, 1000, 1100, 1200, p_frame, p_info, cache);
    EXPECT_EQ(server.stats().frames_dropped_awaiting_irap, 1U);

    // 2. 不带参数集的 IRAP 到达：应自动前置注入缓存参数集并置 DISCONTINUITY。
    const auto bare_irap = make_nal_frame(false, 19, 64);
    const auto bare_info = video::inspect_hevc_access_unit(bare_irap);
    server.push_frame(2, 2000, 2100, 2200, bare_irap, bare_info, cache);
    server.push_frame(3, 3000, 3100, 3200, p_frame, p_info, cache);

    video::StreamFrameHeader h1{};
    std::vector<std::byte> b1;
    ASSERT_TRUE(recv_stream_frame(client_fd, h1, b1));
    EXPECT_EQ(h1.frame_id, 2U);
    EXPECT_NE(h1.flags & video::kFlagIrap, 0U);
    EXPECT_NE(h1.flags & video::kFlagHasParamSets, 0U);
    EXPECT_NE(h1.flags & video::kFlagInjectedParamSets, 0U);
    EXPECT_NE(h1.flags & video::kFlagDiscontinuity, 0U);
    EXPECT_TRUE(video::inspect_hevc_access_unit(b1).has_all_param_sets());

    video::StreamFrameHeader h2{};
    std::vector<std::byte> b2;
    ASSERT_TRUE(recv_stream_frame(client_fd, h2, b2));
    EXPECT_EQ(h2.frame_id, 3U);
    EXPECT_EQ(h2.flags & video::kFlagDiscontinuity, 0U);

    // 3. 制造拥塞：客户端不读取，连续灌入大 P 帧直至填满内核缓冲与 pending 队列。
    const auto big_p = make_nal_frame(false, 1, 200 * 1024);
    const auto big_p_info = video::inspect_hevc_access_unit(big_p);
    std::uint16_t fid = 10;
    for (int i = 0; i < 40 && server.stats().frames_dropped_congestion == 0; ++i) {
        server.push_frame(fid++, 4000, 4100, 4200, big_p, big_p_info, cache);
    }
    ASSERT_GT(server.stats().frames_dropped_congestion, 0U);

    // 拥塞后继续来 P 帧必须被丢弃（守卫 GOP，绝不发残缺 GOP 里的 P 帧）。
    const auto dropped_before = server.stats().frames_dropped_awaiting_irap;
    const std::uint16_t dropped_p_fid = fid++;
    server.push_frame(dropped_p_fid, 5000, 5100, 5200, p_frame, p_info, cache);
    EXPECT_GT(server.stats().frames_dropped_awaiting_irap, dropped_before);

    // 下一个 IRAP 到来才恢复入队，并置 DISCONTINUITY。
    const std::uint16_t recovery_fid = fid++;
    server.push_frame(recovery_fid, 6000, 6100, 6200, bare_irap, bare_info, cache);

    // 读干客户端所有帧，确认最后一个有效帧是 recovery_fid 且没有任何 dropped_p_fid 漏进来。
    bool saw_recovery = false;
    bool saw_dropped_p = false;
    for (int guard = 0; guard < 100 && !saw_recovery; ++guard) {
        server.poll();
        video::StreamFrameHeader h{};
        std::vector<std::byte> body;
        ASSERT_TRUE(recv_stream_frame(client_fd, h, body));
        if (h.frame_id == dropped_p_fid) {
            saw_dropped_p = true;
        }
        if (h.frame_id == recovery_fid) {
            saw_recovery = true;
            EXPECT_NE(h.flags & video::kFlagIrap, 0U);
            EXPECT_NE(h.flags & video::kFlagDiscontinuity, 0U);
            EXPECT_TRUE(video::inspect_hevc_access_unit(body).has_all_param_sets());
        }
    }
    EXPECT_TRUE(saw_recovery);
    EXPECT_FALSE(saw_dropped_p);

    ::close(client_fd);
    server.close();
}

} // namespace
