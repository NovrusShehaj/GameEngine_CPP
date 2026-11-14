// engine/include/net/demo.h
// Match recording and deterministic playback, format version 3 (M6-07).
//
// A recording is the ordered list of everything that changed the
// authoritative match: roster changes, the start, and every tick's applied
// purchases and commands (bots included), each tick followed by the
// resulting state hash. Playback re-runs the real match code from the same
// map and checks the hash after every tick, so a demo is also the netcode
// regression harness: any change that alters simulation results fails the
// replay at the first divergent tick.
//
// The writer streams; memory does not grow with match length. The player
// keeps a checkpoint every few seconds, so seeking backwards restores the
// nearest checkpoint and re-simulates at most that far.
#pragma once

#include "gameplay/competitive_match.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ge::net
{

inline constexpr std::uint32_t demoVersion = 3;

class DemoWriter
{
public:
    // `mapPath` is the logical path the server loaded; the header also stores
    // the map's content hash, which playback must match.
    DemoWriter(const std::filesystem::path& path, const gameplay::CompetitiveMatch& match,
               std::string mapPath);
    ~DemoWriter();
    DemoWriter(const DemoWriter&) = delete;
    DemoWriter& operator=(const DemoWriter&) = delete;
    DemoWriter(DemoWriter&&) = delete;
    DemoWriter& operator=(DemoWriter&&) = delete;

    void join(std::uint32_t id, bool bot, std::uint8_t team);
    void leave(std::uint32_t id);
    void start();
    void tick(const gameplay::TickInputs& inputs, std::uint64_t resultingHash);
    void finish();
    bool finished() const noexcept
    {
        return m_finished;
    }

private:
    void frame(const Bytes& bytes);
    std::ofstream m_file;
    bool m_finished = false;
};

struct DemoHeader {
    gameplay::MatchConfig config;
    std::string mapPath;
    std::uint64_t mapHash = 0;
};

using MapLoader = std::function<std::shared_ptr<const gameplay::MapData>(std::string_view path)>;

// Interactive playback: advance tick by tick, seek, inspect the match.
class DemoPlayer
{
public:
    // Reads the header and loads the map. Throws std::runtime_error on an
    // unsupported, truncated or mismatched recording.
    DemoPlayer(const std::filesystem::path& path, const MapLoader& loadMap);
    ~DemoPlayer();
    DemoPlayer(const DemoPlayer&) = delete;
    DemoPlayer& operator=(const DemoPlayer&) = delete;
    DemoPlayer(DemoPlayer&&) = delete;
    DemoPlayer& operator=(DemoPlayer&&) = delete;

    const DemoHeader& header() const noexcept
    {
        return m_header;
    }
    // Applies records up to and including the next tick. Returns false at the
    // footer. Throws on a hash mismatch or a malformed record.
    bool advance();
    // Restores the nearest checkpoint at or before `tick` and advances to it.
    void seek(std::uint32_t tick);
    bool atEnd() const noexcept
    {
        return m_end;
    }
    std::uint32_t tick() const;
    // The last tick of the recording (known after the first full pass or a
    // seek past the end).
    std::uint32_t lastTick() const noexcept
    {
        return m_lastTick;
    }
    const gameplay::CompetitiveMatch& match() const;
    // Events the last advance() produced.
    const std::vector<gameplay::MatchEvent>& events() const noexcept
    {
        return m_events;
    }
    std::uint64_t framesVerified() const noexcept
    {
        return m_verified;
    }

private:
    void rewind();
    void checkpointIfDue();

    std::filesystem::path m_path;
    MapLoader m_loader;
    std::ifstream m_file;
    std::streamoff m_bodyOffset = 0;
    DemoHeader m_header;
    std::shared_ptr<const gameplay::MapData> m_map;
    std::unique_ptr<gameplay::CompetitiveMatch> m_match;
    struct Checkpoint {
        std::uint32_t tick = 0;
        std::streamoff offset = 0;
        std::uint64_t verified = 0;
        gameplay::MatchCheckpoint state;
    };
    std::vector<Checkpoint> m_checkpoints;
    std::vector<gameplay::MatchEvent> m_events;
    std::uint64_t m_verified = 0;
    std::uint32_t m_lastTick = 0;
    bool m_started = false;
    bool m_end = false;
};

struct PlaybackResult {
    std::uint64_t frames = 0;
    std::uint64_t finalHash = 0;
    bool finished = false; // the match reached MatchPhase::Finished
};

// Plays a whole recording, verifying every tick.
PlaybackResult playDemo(const std::filesystem::path& path, const MapLoader& loadMap);

} // namespace ge::net
