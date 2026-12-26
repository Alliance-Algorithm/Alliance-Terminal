#include <filesystem>
#include <gtest/gtest.h>
#include <string>
#include <unistd.h>

#include <QCoreApplication>
#include <QEventLoop>
#include <QTimer>

#include "ui/shell/single_instance.hpp"

namespace {

using namespace terminal::ui;

TEST(SingleInstance, SecondInstanceWakesPrimary) {
    const auto dir =
        std::filesystem::temp_directory_path() / ("at_single_inst_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    const QString lock_path = QString::fromStdString((dir / "terminal-client.lock").string());
    const QString sock_path =
        QString::fromStdString((dir / "run" / "terminal-client.sock").string());

    SingleInstance first(lock_path, sock_path);
    QString err1;
    ASSERT_EQ(first.acquire(err1), SingleInstance::AcquireResult::Primary) << err1.toStdString();
    EXPECT_TRUE(first.primary());

    bool woke = false;
    QObject::connect(&first, &SingleInstance::showRequested, [&woke]() { woke = true; });

    SingleInstance second(lock_path, sock_path);
    QString err2;
    ASSERT_EQ(second.acquire(err2), SingleInstance::AcquireResult::AlreadyRunning)
        << err2.toStdString();
    EXPECT_FALSE(second.primary());

    // 处理 QLocalServer 回调事件，验证主实例收到 showRequested。
    QEventLoop loop;
    QTimer::singleShot(150, &loop, &QEventLoop::quit);
    QObject::connect(&first, &SingleInstance::showRequested, &loop, &QEventLoop::quit);
    loop.exec();

    EXPECT_TRUE(woke);
    std::filesystem::remove_all(dir);
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
