#include <gtest/gtest.h>

#include "core/version.hpp"

namespace {

TEST(SkeletonTest, ProjectMetadata) {
    EXPECT_EQ(terminal::core::kProjectName, "Alliance-Terminal");
    EXPECT_EQ(terminal::core::kAppId, "alliance-terminal");
    EXPECT_FALSE(terminal::core::kVersion.empty());
}

} // namespace
