// tests/m4_review_editor_tests.cpp
// Editor regressions found in review of the M3-M4 branch: duplicating a
// subtree whose root is newer than its children, and a structural edit that
// leaves a document that cannot be captured.
#include "editor/editor_context.h"
#include "testing_framework.h"

#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define GE_REVIEW_PID _getpid()
#else
#include <unistd.h>
#define GE_REVIEW_PID getpid()
#endif

using namespace ge;
using namespace ge::editor;

namespace
{

struct EmptyProject {
    std::filesystem::path root;
    explicit EmptyProject(const std::string& tag)
    {
        root = std::filesystem::temp_directory_path() /
               ("ge_m4_review_editor_" + tag + "_" + std::to_string(GE_REVIEW_PID));
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        std::filesystem::create_directories(root, ec);
    }
    ~EmptyProject()
    {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
    EmptyProject(const EmptyProject&) = delete;
    EmptyProject& operator=(const EmptyProject&) = delete;
    EmptyProject(EmptyProject&&) = delete;
    EmptyProject& operator=(EmptyProject&&) = delete;
};

std::unique_ptr<EditorContext> openProject(const EmptyProject& project)
{
    EditorConfig cfg;
    cfg.projectRoot = project.root;
    auto ctx = std::make_unique<EditorContext>(cfg);
    std::string err;
    REQUIRE(ctx->openProject(&err));
    return ctx;
}

} // namespace

TEST_CASE("duplicating a subtree returns the copy of its root, not of its oldest child")
{
    EmptyProject project("duplicate_root");
    auto ctx = openProject(project);
    ctx->newDocument(scene::DocumentKind::Level, "Dup");
    IdPath older;
    IdPath newer;
    REQUIRE(ctx->createEntity("Older", {}, {}, &older));
    REQUIRE(ctx->createEntity("Newer", {}, {}, &newer));
    // The older entity (smaller id) goes under the newer one, so the records of
    // the newer entity's subtree, in id order, start with its child.
    REQUIRE(ctx->reparentEntity(older, newer, true));

    std::vector<IdPath> copies;
    REQUIRE(ctx->duplicateEntities({newer}, &copies));
    REQUIRE(copies.size() == 1u);
    // The copy of the root has the copied child under it; the child has none.
    CHECK(ctx->childrenOf(copies.front()).size() == 1u);
    CHECK(ctx->isSelected(copies.front()));
}

TEST_CASE("a structural edit that leaves an uncapturable document is undone, not recorded")
{
    EmptyProject project("uncapturable");
    auto ctx = openProject(project);
    ctx->newDocument(scene::DocumentKind::Prefab, "Crate");
    IdPath root;
    REQUIRE(ctx->createEntity("Root", {}, {}, &root));
    const std::size_t history = ctx->commands().size();
    const std::string before = ctx->snapshot();
    REQUIRE(!before.empty());

    // A prefab has exactly one root, so a second root cannot be captured.
    IdPath second;
    std::string err;
    CHECK(!ctx->createEntity("Second", {}, {}, &second, &err));
    CHECK(!err.empty());
    CHECK(ctx->commands().size() == history);
    CHECK(ctx->snapshot() == before);

    // Later edits still work and undo to a real document.
    IdPath child;
    REQUIRE(ctx->createEntity("Child", root, {}, &child));
    REQUIRE(ctx->undo());
    CHECK(ctx->snapshot() == before);
}
