// games/capstone_fps/common/content.h
// Capstone A content: the cooked pak and the map loader every program uses.
//
// gecook cooks games/capstone_fps/content into capstone.gepak at build time
// (D-12): the server, the bot clients, the demo player and the graphical
// client all read the same cooked levels, never the source .level files.
#pragma once

#include "assets/pak_archive.h"
#include "core/asset_path.h"
#include "gameplay/fps_map.h"
#include "net/demo.h"

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>

namespace capstone
{

// The default pak sits next to the executable; --content overrides it.
inline std::filesystem::path defaultContentPath(const char* argv0)
{
    std::error_code ec;
    std::filesystem::path exe = std::filesystem::canonical(argv0 != nullptr ? argv0 : "", ec);
    if (ec) {
        exe = std::filesystem::absolute(argv0 != nullptr ? argv0 : "");
    }
    return exe.parent_path() / "capstone.gepak";
}

class Content
{
public:
    explicit Content(const std::filesystem::path& pak)
    {
        std::string error;
        if (!m_pak.openFromFile(pak, &error)) {
            throw std::runtime_error("cannot open content " + pak.string() + ": " + error);
        }
    }

    const ge::assets::PakArchive& pak() const noexcept
    {
        return m_pak;
    }

    // Loads, links and caches a map by logical path ("maps/switchyard.level").
    std::shared_ptr<const ge::gameplay::MapData> map(std::string_view path)
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        const std::string key(path);
        if (const auto it = m_maps.find(key); it != m_maps.end()) {
            return it->second;
        }
        auto data = std::make_shared<ge::gameplay::MapData>();
        std::string error;
        if (!ge::gameplay::loadMapFromPak(m_pak, path, *data, &error)) {
            throw std::runtime_error(error);
        }
        ge::gameplay::prepareMap(*data);
        m_maps.emplace(key, data);
        return data;
    }

    ge::net::MapLoader loader()
    {
        return [this](std::string_view path) -> std::shared_ptr<const ge::gameplay::MapData> {
            try {
                return map(path);
            } catch (const std::exception&) {
                return nullptr;
            }
        };
    }

private:
    ge::assets::PakArchive m_pak;
    std::mutex m_mutex;
    std::map<std::string, std::shared_ptr<const ge::gameplay::MapData>> m_maps;
};

} // namespace capstone
