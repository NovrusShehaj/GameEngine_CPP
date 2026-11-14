// engine/src/world/terrain_tool.cpp
#include "world/terrain_tool.h"

#include <utility>

namespace ge::world
{

TerrainEditorTool::TerrainEditorTool(std::size_t undoLimit)
    : m_undoLimit(std::max<std::size_t>(undoLimit, 1))
{
}

TerrainEditorTool::Snapshot TerrainEditorTool::capture(const TerrainData& terrain)
{
    return {terrain.heightStorage(), terrain.splatStorage()};
}

void TerrainEditorTool::restore(TerrainData& terrain, const Snapshot& snapshot)
{
    if (snapshot.heights.size() != terrain.heightStorage().size()) {
        return;
    }
    terrain.heightStorage() = snapshot.heights;
    if (snapshot.splat.size() == terrain.splatStorage().size()) {
        terrain.splatStorage() = snapshot.splat;
    }
}

void TerrainEditorTool::beginStroke(const TerrainData& terrain)
{
    m_before = capture(terrain);
    m_active = true;
    m_strokeChanged = false;
}

std::size_t TerrainEditorTool::stroke(TerrainData& terrain, const TerrainBrush& brush)
{
    if (!m_active) {
        beginStroke(terrain);
    }
    const std::size_t changed = applyTerrainBrush(terrain, brush);
    m_strokeChanged = m_strokeChanged || changed > 0;
    return changed;
}

bool TerrainEditorTool::endStroke(TerrainData& terrain)
{
    (void)terrain;
    if (!m_active) {
        return false;
    }
    m_active = false;
    if (!m_strokeChanged) {
        return false;
    }
    m_undo.push_back(std::move(m_before));
    if (m_undo.size() > m_undoLimit) {
        m_undo.erase(m_undo.begin());
    }
    m_redo.clear();
    m_before = {};
    m_strokeChanged = false;
    return true;
}

void TerrainEditorTool::cancelStroke(TerrainData& terrain)
{
    if (m_active && m_strokeChanged) {
        restore(terrain, m_before);
    }
    m_active = false;
    m_strokeChanged = false;
    m_before = {};
}

bool TerrainEditorTool::undo(TerrainData& terrain)
{
    if (m_undo.empty()) {
        return false;
    }
    Snapshot current = capture(terrain);
    Snapshot previous = std::move(m_undo.back());
    m_undo.pop_back();
    restore(terrain, previous);
    m_redo.push_back(std::move(current));
    return true;
}

bool TerrainEditorTool::redo(TerrainData& terrain)
{
    if (m_redo.empty()) {
        return false;
    }
    Snapshot current = capture(terrain);
    Snapshot next = std::move(m_redo.back());
    m_redo.pop_back();
    restore(terrain, next);
    m_undo.push_back(std::move(current));
    return true;
}

void TerrainEditorTool::clearHistory()
{
    m_undo.clear();
    m_redo.clear();
    m_active = false;
    m_strokeChanged = false;
    m_before = {};
}

} // namespace ge::world
