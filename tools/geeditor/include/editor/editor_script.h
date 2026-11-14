// tools/geeditor/include/editor/editor_script.h
// Editor console and automation scripts (M4-05).
//
// One command per line; every command calls the same EditorContext methods the
// UI panels call, so a script is a faithful record of an editing session. The
// console panel runs these interactively; `geeditor --script file` runs a file
// while the full UI renders.
//
//   new_level <name> | new_prefab <name> | open <file> | save [<file>]
//   create <name> [parent=<path>] [with=<Component,...>]   -> prints the new path
//   delete <path>... | duplicate <path> | rename <path> <name>
//   parent <path> <parentPath|root> [keep_world=0|1]
//   add <path> <Component> | remove <path> <Component>
//   set <path> <Component>.<property> <json>
//   revert <path> <Component>.<property>
//   instantiate <prefab> [parent=<path>] [at=x,y,z]
//   place <asset> [at=x,y,z]
//   make_prefab <path> <prefab/logical/path.prefab>
//   select <path> | clear_selection | undo [n] | redo [n]
//   cook [force] | play | tick <seconds> | stop
//   print <path> | list | echo <text>
//   assert_eq <path> <Component>.<property> <json> | assert_count <n>
//   assert_dirty 0|1 | assert_file_eq <fileA> <fileB>
// Paths are "3" or "3/7/12"; `$last` is the path the last create/instantiate/
// place/duplicate/make_prefab produced. Lines starting with # are comments.
#pragma once

#include "editor/editor_context.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace ge::editor
{

class EditorScript
{
public:
    explicit EditorScript(EditorContext& ctx) : m_ctx(ctx) {}

    // Runs one line. Returns false on error; `output` receives the result or
    // the error message.
    bool executeLine(std::string_view line, std::string& output);
    // Runs a whole file, stopping at the first failing line.
    bool runFile(const std::filesystem::path& file, std::string& log);

    const IdPath& last() const noexcept
    {
        return m_last;
    }

private:
    bool parsePath(std::string_view text, IdPath& out) const;

    EditorContext& m_ctx;
    IdPath m_last;
};

} // namespace ge::editor
