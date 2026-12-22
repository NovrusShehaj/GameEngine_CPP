// tools/geeditor/src/commands.cpp (M4-05)
#include "editor/commands.h"

#include "editor/editor_context.h"

#include <algorithm>

namespace ge::editor
{

// ===========================================================================
// SetPropertyCommand
// ===========================================================================

SetPropertyCommand::SetPropertyCommand(IdPath path, std::string component,
                                       std::size_t propertyIndex, scene::PropertyValue before,
                                       scene::PropertyValue after, std::uint64_t mergeKey)
    : Command("Set " + component + "." + std::to_string(propertyIndex)), m_path(std::move(path)),
      m_component(std::move(component)), m_property(propertyIndex), m_before(std::move(before)),
      m_after(std::move(after)), m_mergeKey(mergeKey)
{
}

bool SetPropertyCommand::assign(EditorContext& ctx, const scene::PropertyValue& value,
                                std::string* outError)
{
    return ctx.assignProperty(m_path, m_component, m_property, value, outError);
}

bool SetPropertyCommand::apply(EditorContext& ctx, std::string* outError)
{
    return assign(ctx, m_after, outError);
}

bool SetPropertyCommand::revert(EditorContext& ctx, std::string* outError)
{
    return assign(ctx, m_before, outError);
}

bool SetPropertyCommand::mergeWith(Command& next)
{
    auto* other = dynamic_cast<SetPropertyCommand*>(&next);
    if (other == nullptr || m_mergeKey == 0u || other->m_mergeKey != m_mergeKey ||
        other->m_path != m_path || other->m_component != m_component ||
        other->m_property != m_property) {
        return false;
    }
    m_after = other->m_after;
    return true;
}

// ===========================================================================
// CompoundCommand
// ===========================================================================

CompoundCommand::CompoundCommand(std::string name, std::vector<std::unique_ptr<Command>> children,
                                 std::uint64_t mergeKey)
    : Command(std::move(name)), m_children(std::move(children)), m_mergeKey(mergeKey)
{
}

bool CompoundCommand::apply(EditorContext& ctx, std::string* outError)
{
    for (std::size_t i = 0; i < m_children.size(); ++i) {
        if (!m_children[i]->apply(ctx, outError)) {
            for (std::size_t j = i; j-- > 0;) {
                m_children[j]->revert(ctx, nullptr);
            }
            return false;
        }
    }
    return true;
}

bool CompoundCommand::revert(EditorContext& ctx, std::string* outError)
{
    for (auto it = m_children.rbegin(); it != m_children.rend(); ++it) {
        if (!(*it)->revert(ctx, outError)) {
            return false;
        }
    }
    return true;
}

bool CompoundCommand::mergeWith(Command& next)
{
    auto* other = dynamic_cast<CompoundCommand*>(&next);
    if (other == nullptr || m_mergeKey == 0u || other->m_mergeKey != m_mergeKey ||
        other->m_children.size() != m_children.size()) {
        return false;
    }
    // Merge child-wise; all children must merge or the shapes differ.
    for (std::size_t i = 0; i < m_children.size(); ++i) {
        auto* a = dynamic_cast<SetPropertyCommand*>(m_children[i].get());
        auto* b = dynamic_cast<SetPropertyCommand*>(other->m_children[i].get());
        if (a == nullptr || b == nullptr || a->path() != b->path()) {
            return false;
        }
    }
    for (std::size_t i = 0; i < m_children.size(); ++i) {
        m_children[i]->mergeWith(*other->m_children[i]);
    }
    return true;
}

std::size_t CompoundCommand::memoryBytes() const noexcept
{
    std::size_t total = sizeof(*this);
    for (const auto& c : m_children) {
        total += c->memoryBytes();
    }
    return total;
}

// ===========================================================================
// SnapshotCommand
// ===========================================================================

SnapshotCommand::SnapshotCommand(std::string name, Operation op)
    : Command(std::move(name)), m_op(std::move(op))
{
}

bool SnapshotCommand::apply(EditorContext& ctx, std::string* outError)
{
    if (!m_applied) {
        m_before = ctx.snapshot();
        if (!m_op(ctx, outError)) {
            // Leave no partial edit behind.
            ctx.restore(m_before, nullptr);
            return false;
        }
        ctx.markStructureChanged();
        m_after = ctx.snapshot();
        if (m_after.empty()) {
            // The edit left a document that cannot be captured, for example a
            // prefab with a second root. Recording it would put a command in
            // the history that can never be redone, and the next structural
            // command would capture an empty "before" it could not undo to.
            // Undo the edit instead.
            ctx.restore(m_before, nullptr);
            ctx.markStructureChanged();
            if (outError != nullptr && outError->empty()) {
                *outError = "'" + name() + "' would leave a document that cannot be saved";
            }
            return false;
        }
        m_applied = true;
        return true;
    }
    return ctx.restore(m_after, outError);
}

bool SnapshotCommand::revert(EditorContext& ctx, std::string* outError)
{
    return ctx.restore(m_before, outError);
}

std::size_t SnapshotCommand::memoryBytes() const noexcept
{
    return sizeof(*this) + m_before.size() + m_after.size() + name().size();
}

// ===========================================================================
// CommandStack
// ===========================================================================

CommandStack::CommandStack(std::size_t maxCommands, std::size_t maxBytes)
    : m_maxCommands(std::max<std::size_t>(maxCommands, 1u)), m_maxBytes(maxBytes)
{
}

bool CommandStack::execute(std::unique_ptr<Command> command, EditorContext& ctx,
                           std::string* outError)
{
    if (!command) {
        return false;
    }
    if (!command->apply(ctx, outError)) {
        return false;
    }
    // A new edit discards the redo history.
    m_commands.erase(m_commands.begin() + static_cast<std::ptrdiff_t>(m_cursor), m_commands.end());
    if (m_mergeOpen && m_cursor > 0 && m_commands[m_cursor - 1]->mergeWith(*command)) {
        // Merged edits keep the top entry's id, but the state did change, so
        // the dirty check must see a new id.
        m_commands[m_cursor - 1]->m_id = m_nextId++;
        return true;
    }
    command->m_id = m_nextId++;
    m_commands.push_back(std::move(command));
    m_cursor = m_commands.size();
    m_mergeOpen = true;
    enforceBudget();
    return true;
}

bool CommandStack::undo(EditorContext& ctx, std::string* outError)
{
    if (m_cursor == 0) {
        return false;
    }
    if (!m_commands[m_cursor - 1]->revert(ctx, outError)) {
        return false;
    }
    --m_cursor;
    m_mergeOpen = false;
    return true;
}

bool CommandStack::redo(EditorContext& ctx, std::string* outError)
{
    if (m_cursor >= m_commands.size()) {
        return false;
    }
    if (!m_commands[m_cursor]->apply(ctx, outError)) {
        return false;
    }
    ++m_cursor;
    m_mergeOpen = false;
    return true;
}

void CommandStack::clear()
{
    m_commands.clear();
    m_cursor = 0;
    m_droppedTopId = 0;
    m_mergeOpen = false;
}

std::uint64_t CommandStack::stateId() const noexcept
{
    return m_cursor == 0 ? m_droppedTopId : m_commands[m_cursor - 1]->id();
}

std::size_t CommandStack::memoryBytes() const noexcept
{
    std::size_t total = 0;
    for (const auto& c : m_commands) {
        total += c->memoryBytes();
    }
    return total;
}

std::vector<std::string> CommandStack::history() const
{
    std::vector<std::string> out;
    out.reserve(m_commands.size());
    for (const auto& c : m_commands) {
        out.push_back(c->name());
    }
    return out;
}

void CommandStack::enforceBudget()
{
    while (m_commands.size() > 1u &&
           (m_commands.size() > m_maxCommands || memoryBytes() > m_maxBytes)) {
        // The state reached by undoing everything is now the oldest kept
        // command's "before", which equals the dropped command's "after".
        m_droppedTopId = m_commands.front()->id();
        m_commands.erase(m_commands.begin());
        --m_cursor;
    }
}

} // namespace ge::editor
