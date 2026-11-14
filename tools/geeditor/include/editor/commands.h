// tools/geeditor/include/editor/commands.h
// Undo/redo command stack (M4-05).
//
// Two kinds of commands cover every edit:
//  - SetPropertyCommand changes one reflected property, addressed by entity path
//    (not ECS handle), and merges consecutive changes with the same merge key so
//    a gizmo drag or a slider drag is one undo step.
//  - SnapshotCommand wraps any structural edit (create, delete, reparent, add or
//    remove a component, instantiate or create a prefab, place an asset). It
//    stores the canonical document text before and after; undo and redo restore
//    those texts. Because the document text is exactly what Save writes, undo is
//    correct by construction: after undo, Save produces the bytes it would have
//    produced before the edit.
// The stack keeps at most `maxCommands` entries and `maxBytes` of snapshot text,
// dropping the oldest entries first.
#pragma once

#include "scene/components.h"
#include "scene/reflection.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ge::editor
{

class EditorContext;

class Command
{
public:
    explicit Command(std::string name) : m_name(std::move(name)) {}
    virtual ~Command() = default;
    Command(const Command&) = delete;
    Command& operator=(const Command&) = delete;
    Command(Command&&) = delete;
    Command& operator=(Command&&) = delete;

    const std::string& name() const noexcept
    {
        return m_name;
    }
    std::uint64_t id() const noexcept
    {
        return m_id;
    }

    // First execution and redo.
    virtual bool apply(EditorContext& ctx, std::string* outError) = 0;
    virtual bool revert(EditorContext& ctx, std::string* outError) = 0;
    // Folds `next` (already applied) into this command. Return true to drop
    // `next` from the stack.
    virtual bool mergeWith(Command& next)
    {
        (void)next;
        return false;
    }
    virtual std::size_t memoryBytes() const noexcept
    {
        return sizeof(*this) + m_name.size();
    }

private:
    friend class CommandStack;
    std::string m_name;
    std::uint64_t m_id = 0;
};

class SetPropertyCommand final : public Command
{
public:
    SetPropertyCommand(IdPath path, std::string component, std::size_t propertyIndex,
                       scene::PropertyValue before, scene::PropertyValue after,
                       std::uint64_t mergeKey);
    bool apply(EditorContext& ctx, std::string* outError) override;
    bool revert(EditorContext& ctx, std::string* outError) override;
    bool mergeWith(Command& next) override;

    const IdPath& path() const noexcept
    {
        return m_path;
    }

private:
    bool assign(EditorContext& ctx, const scene::PropertyValue& value, std::string* outError);

    IdPath m_path;
    std::string m_component;
    std::size_t m_property = 0;
    scene::PropertyValue m_before;
    scene::PropertyValue m_after;
    std::uint64_t m_mergeKey = 0;
};

// Several property commands applied as one step (e.g. position + rotation from
// one gizmo frame). Merges with a following compound of the same key and shape.
class CompoundCommand final : public Command
{
public:
    CompoundCommand(std::string name, std::vector<std::unique_ptr<Command>> children,
                    std::uint64_t mergeKey);
    bool apply(EditorContext& ctx, std::string* outError) override;
    bool revert(EditorContext& ctx, std::string* outError) override;
    bool mergeWith(Command& next) override;
    std::size_t memoryBytes() const noexcept override;

private:
    std::vector<std::unique_ptr<Command>> m_children;
    std::uint64_t m_mergeKey = 0;
};

class SnapshotCommand final : public Command
{
public:
    using Operation = std::function<bool(EditorContext& ctx, std::string* outError)>;
    SnapshotCommand(std::string name, Operation op);
    bool apply(EditorContext& ctx, std::string* outError) override;
    bool revert(EditorContext& ctx, std::string* outError) override;
    std::size_t memoryBytes() const noexcept override;

private:
    Operation m_op;
    bool m_applied = false;
    std::string m_before;
    std::string m_after;
};

class CommandStack
{
public:
    explicit CommandStack(std::size_t maxCommands = 512,
                          std::size_t maxBytes = std::size_t{256} * 1024u * 1024u);

    // Applies `command`; on success pushes it (or merges it into the top entry)
    // and clears the redo history.
    bool execute(std::unique_ptr<Command> command, EditorContext& ctx, std::string* outError);
    bool undo(EditorContext& ctx, std::string* outError = nullptr);
    bool redo(EditorContext& ctx, std::string* outError = nullptr);
    void clear();
    // Ends the current merge window (mouse released), so the next property
    // change starts a new undo step even with the same merge key.
    void breakMerge() noexcept
    {
        m_mergeOpen = false;
    }

    bool canUndo() const noexcept
    {
        return m_cursor > 0;
    }
    bool canRedo() const noexcept
    {
        return m_cursor < m_commands.size();
    }
    // Id of the newest applied command (0 = initial state). Comparing it with the
    // id recorded at save time is the dirty check.
    std::uint64_t stateId() const noexcept;
    std::size_t size() const noexcept
    {
        return m_commands.size();
    }
    std::size_t cursor() const noexcept
    {
        return m_cursor;
    }
    std::size_t memoryBytes() const noexcept;
    std::vector<std::string> history() const; // names, oldest first
    const Command* at(std::size_t index) const noexcept
    {
        return index < m_commands.size() ? m_commands[index].get() : nullptr;
    }

private:
    void enforceBudget();

    std::vector<std::unique_ptr<Command>> m_commands;
    std::size_t m_cursor = 0; // commands [0, cursor) are applied
    std::size_t m_maxCommands;
    std::size_t m_maxBytes;
    std::uint64_t m_nextId = 1;
    std::uint64_t m_droppedTopId = 0; // id of the newest command dropped by the budget
    bool m_mergeOpen = false;
};

} // namespace ge::editor
