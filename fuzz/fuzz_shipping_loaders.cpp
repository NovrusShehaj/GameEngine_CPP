#include "ai/navmesh.h"
#include "gameplay/open_world_save.h"
#include "gameplay/save_system.h"
#include <cstddef>
#include <cstdint>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if (size == 0 || size > 1024 * 1024) {
        return 0;
    }
    if (data[0] % 3 == 0) {
        ge::ai::NavMesh nav;
        ge::ai::NavMeshTileData tile;
        tile.bytes.assign(data + 1, data + size);
        if (nav.addTile(tile)) {
            glm::dvec3 point{};
            (void)nav.closestPoint({1.0, 0.0, 1.0}, point);
            std::vector<glm::dvec3> path;
            (void)nav.findPath({1.0, 0.0, 1.0}, {3.0, 0.0, 3.0}, path);
        }
    } else {
        const std::string text(reinterpret_cast<const char*>(data + 1), size - 1);
        if (data[0] % 3 == 1) {
            ge::gameplay::SaveGame save;
            (void)ge::gameplay::SaveGame::fromJson(text, save);
        } else {
            ge::gameplay::OpenWorldSave save;
            (void)ge::gameplay::OpenWorldSave::fromJson(text, save);
        }
    }
    return 0;
}
