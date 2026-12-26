// 使用生产告警策略（ci 含 -Werror）编译全套非 Qt 公共头文件，防止头文件隐藏告警。

#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/error.hpp"
#include "core/latest_value_register.hpp"
#include "core/log.hpp"
#include "core/record_sink.hpp"
#include "core/version.hpp"
#include "ipc/ipc_client.hpp"
#include "mqtt/mqtt_client.hpp"
#include "mqtt/upstream_queue.hpp"
#include "node/node.hpp"
#include "record/format.hpp"
#include "record/manifest.hpp"
#include "record/match_trigger.hpp"
#include "record/mkv_writer.hpp"
#include "record/reader.hpp"
#include "record/recorder.hpp"
#include "record/writer.hpp"
#include "rm_proto/codec.hpp"
#include "rm_proto/topics.hpp"
#include "terminal_ipc/control_link.hpp"
#include "terminal_ipc/error.hpp"
#include "terminal_ipc/fd.hpp"
#include "terminal_ipc/frame.hpp"
#include "terminal_ipc/seqpacket.hpp"
#include "terminal_ipc/session.hpp"
#include "terminal_ipc/wire.hpp"
#include "ui/client_paths.hpp"
#include "ui/layout/card_catalog.hpp"
#include "ui/layout/grid_layout_engine.hpp"
#include "ui/layout/hud_layout_engine.hpp"
#include "ui/telemetry_store.hpp"
#include "ui/video/hevc_decoder.hpp"
#include "ui/video/video_client.hpp"
#include "uilink/ui_client.hpp"
#include "uilink/ui_link.hpp"
#include "uilink/ui_server.hpp"
#include "video/hevc_nal.hpp"
#include "video/protocol.hpp"
#include "video/reassembler.hpp"
#include "video/video_receiver.hpp"
#include "video/video_server.hpp"

int main() {
    static_assert(rm::proto::kTopicCount == 32);
    static_assert(terminal::link::kFrameVersion == 2);
    static_assert(terminal::link::kControlProtoVersion == 2);
    static_assert(terminal::ui::kProtoVersion == 2);
    static_assert(terminal::video::kStreamVersion == 1);
    static_assert(terminal::record::kManifestSchemaVersion == 2);
    static_assert(terminal::ui::layout::kGridCols == 24);
    static_assert(terminal::ui::layout::kGridRows == 14);
    return 0;
}
