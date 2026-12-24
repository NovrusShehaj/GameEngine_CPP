// engine/include/world/terrain_tool.h
// M7-03 editor sculpt/paint tool with stroke coalescing and undo/redo.
//
// The editor UI calls beginStroke() on mouse down, stroke() for each brush dab,
// and endStroke() on mouse up. One stroke becomes one undo entry, which is what
// a sculptor expects: a drag of a hundred dabs should not require a hundred
// Ctrl+Z presses.
#pragma once

#include "world/terrain.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ge::world
{

class TerrainEditorTool
{
public:
    explicit TerrainEditorTool(std::size_t undoLimit = 32);

    void beginStroke(const TerrainData& terrain);
    // Applies one dab. Returns the number of changed samples.
    std::size_t stroke(TerrainData& terrain, const TerrainBrush& brush);
    // Commits the stroke. A stroke that changed nothing is discarded.
    bool endStroke(TerrainData& terrain);
    void cancelStroke(TerrainData& terrain);

    bool canUndo() const noexcept
    {
        return !m_undo.empty();
    }
    bool canRedo() const noexcept
    {
        return !m_redo.empty();
    }
    bool undo(TerrainData& terrain);
    bool redo(TerrainData& terrain);
    void clearHistory();

    std::size_t undoDepth() const noexcept
    {
        return m_undo.size();
    }
    std::size_t redoDepth() const noexcept
    {
        return m_redo.size();
    }
    bool strokeActive() const noexcept
    {
        return m_active;
    }

private:
    struct Snapshot {
        std::vector<float> heights;
        std::vector<glm::vec4> splat;
    };
    static Snapshot capture(const TerrainData& terrain);
    static void restore(TerrainData& terrain, const Snapshot& snapshot);

    std::size_t m_undoLimit;
    bool m_active = false;
    bool m_strokeChanged = false;
    Snapshot m_before;
    std::vector<Snapshot> m_undo;
    std::vector<Snapshot> m_redo;
};

} // namespace ge::world
