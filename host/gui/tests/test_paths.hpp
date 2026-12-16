#pragma once
// Where the GUI tests find the build's programs and the checkout. The paths
// are in one small generated source (test_paths.cpp in the build folder), not
// in compile definitions: the large test sources then compile alike in every
// worktree, so a new worktree takes them from ccache.
namespace drivelink::gui::test::paths {
extern const char *const vdev;
extern const char *const agent;        // empty where the agent is not built
extern const char *const repoRoot;     // the checkout this build came from
extern const char *const quickTests;   // the tst_*.qml folder
} // namespace drivelink::gui::test::paths
