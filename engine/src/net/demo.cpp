// engine/src/net/demo.cpp
// Demo recording and verified playback, format version 3 (M6-07).
#include "net/demo.h"

#include "core/log.h"

#include "wire.h"

#include <array>
#include <bit>
#include <stdexcept>

namespace ge::net
{
namespace
{

constexpr std::uint32_t kMagic = 0x44364547; // "GE6D"
constexpr std::uint32_t kMaxFrame = 8192;

enum Record : std::uint8_t { Footer = 0, Join = 1, Leave = 2, Start = 3, Tick = 4 };

// FNV-1a over a frame. Hash checks after each tick catch most damage, but a
// flipped bit in a field that does not change state (a dead player's look
// direction) would replay "successfully"; the checksum catches every one.
std::uint32_t checksum(std::span<const std::uint8_t> bytes)
{
    std::uint32_t h = 2166136261u;
    for (std::uint8_t b : bytes) {
        h ^= b;
        h *= 16777619u;
    }
    return h;
}

Bytes readFrame(std::ifstream& in)
{
    std::array<std::uint8_t, 4> raw{};
    if (!in.read(reinterpret_cast<char*>(raw.data()), 4)) {
        throw std::runtime_error("truncated demo");
    }
    wire::Reader r{raw};
    const std::uint32_t size = r.u32();
    if (size == 0 || size > kMaxFrame) {
        throw std::runtime_error("invalid demo frame size");
    }
    Bytes bytes(size);
    std::array<std::uint8_t, 4> sum{};
    if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)) ||
        !in.read(reinterpret_cast<char*>(sum.data()), 4)) {
        throw std::runtime_error("truncated demo frame");
    }
    wire::Reader sr{sum};
    if (sr.u32() != checksum(bytes)) {
        throw std::runtime_error("corrupted demo frame");
    }
    return bytes;
}

} // namespace

DemoWriter::DemoWriter(const std::filesystem::path& path, const gameplay::CompetitiveMatch& match,
                       std::string mapPath)
    : m_file(path, std::ios::binary | std::ios::trunc)
{
    if (!m_file) {
        throw std::runtime_error("cannot open demo file " + path.string());
    }
    if (match.phase() != gameplay::MatchPhase::Warmup || !match.state().players.empty()) {
        throw std::invalid_argument("recording starts with an empty warmup match");
    }
    if (mapPath.size() > 200) {
        throw std::invalid_argument("map path too long");
    }
    const gameplay::MatchConfig& c = match.config();
    wire::Writer w;
    w.u32(kMagic);
    w.u32(demoVersion);
    for (std::uint32_t v : {c.tickRate, c.roundsToWin, c.buyTicks, c.buyWindowTicks, c.roundTicks,
                            c.bombTicks, c.roundEndTicks, c.plantTicks, c.defuseTicks}) {
        w.u32(v);
    }
    for (std::int32_t v : {c.startMoney, c.winReward, c.objectiveWinReward, c.lossReward,
                           c.lossBonus, c.plantReward}) {
        w.i32(v);
    }
    w.u64(std::bit_cast<std::uint64_t>(c.rewindSeconds));
    w.u8(static_cast<std::uint8_t>(mapPath.size()));
    w.bytes.insert(w.bytes.end(), mapPath.begin(), mapPath.end());
    w.u64(match.map().contentHash);
    frame(w.bytes);
}

DemoWriter::~DemoWriter()
{
    try {
        finish();
    } catch (const std::exception& e) {
        // An unfinished file fails playback; the destructor can only log.
        GE_LOG_ERROR("demo: could not finish recording: " << e.what());
    }
}

void DemoWriter::frame(const Bytes& bytes)
{
    if (m_finished) {
        throw std::logic_error("demo already finished");
    }
    if (bytes.empty() || bytes.size() > kMaxFrame) {
        throw std::invalid_argument("demo frame size");
    }
    wire::Writer size;
    size.u32(static_cast<std::uint32_t>(bytes.size()));
    wire::Writer sum;
    sum.u32(checksum(bytes));
    m_file.write(reinterpret_cast<const char*>(size.bytes.data()), 4);
    m_file.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    m_file.write(reinterpret_cast<const char*>(sum.bytes.data()), 4);
    if (!m_file) {
        throw std::runtime_error("demo write failed");
    }
}

void DemoWriter::join(std::uint32_t id, bool bot, std::uint8_t team)
{
    wire::Writer w;
    w.u8(Join);
    w.u32(id);
    w.u8(bot ? 1 : 0);
    w.u8(team);
    frame(w.bytes);
}

void DemoWriter::leave(std::uint32_t id)
{
    wire::Writer w;
    w.u8(Leave);
    w.u32(id);
    frame(w.bytes);
}

void DemoWriter::start()
{
    frame(Bytes{Start});
}

void DemoWriter::tick(const gameplay::TickInputs& in, std::uint64_t hash)
{
    if (in.purchases.size() > 64 || in.commands.size() > 64 || in.overrides.size() > 16) {
        throw std::invalid_argument("too many tick inputs");
    }
    wire::Writer w;
    w.u8(Tick);
    w.u8(static_cast<std::uint8_t>(in.overrides.size()));
    for (std::uint32_t id : in.overrides) {
        w.u32(id);
    }
    w.u8(static_cast<std::uint8_t>(in.purchases.size()));
    for (const auto& [id, item] : in.purchases) {
        if (item.size() > 32) {
            throw std::invalid_argument("purchase name too long");
        }
        w.u32(id);
        w.u8(static_cast<std::uint8_t>(item.size()));
        w.bytes.insert(w.bytes.end(), item.begin(), item.end());
    }
    w.u8(static_cast<std::uint8_t>(in.commands.size()));
    for (const auto& [id, command] : in.commands) {
        w.u32(id);
        appendInput(w.bytes, command);
    }
    w.u64(hash);
    frame(w.bytes);
}

void DemoWriter::finish()
{
    if (m_finished) {
        return;
    }
    frame(Bytes{Footer});
    m_finished = true;
    m_file.flush();
    if (!m_file) {
        throw std::runtime_error("demo flush failed");
    }
    // The recording is complete and nothing more is written to it (frame()
    // throws once finished). Release the file now rather than when the writer
    // is destroyed: a server keeps its writer until the next match, and on
    // Windows an open file cannot be deleted or replaced.
    m_file.close();
    if (!m_file) {
        throw std::runtime_error("demo close failed");
    }
}

DemoPlayer::DemoPlayer(const std::filesystem::path& path, const MapLoader& loadMap)
    : m_path(path), m_loader(loadMap), m_file(path, std::ios::binary)
{
    if (!m_file) {
        throw std::runtime_error("cannot open demo " + path.string());
    }
    const Bytes header = readFrame(m_file);
    wire::Reader r{header};
    if (r.u32() != kMagic || r.u32() != demoVersion) {
        throw std::runtime_error("unsupported demo version");
    }
    gameplay::MatchConfig& c = m_header.config;
    for (unsigned* v : {&c.tickRate, &c.roundsToWin, &c.buyTicks, &c.buyWindowTicks, &c.roundTicks,
                        &c.bombTicks, &c.roundEndTicks, &c.plantTicks, &c.defuseTicks}) {
        *v = r.u32();
    }
    for (std::int32_t* v : {&c.startMoney, &c.winReward, &c.objectiveWinReward, &c.lossReward,
                            &c.lossBonus, &c.plantReward}) {
        *v = r.i32();
    }
    c.rewindSeconds = std::bit_cast<double>(r.u64());
    const std::uint8_t n = r.u8();
    for (unsigned i = 0; i < n; ++i) {
        m_header.mapPath.push_back(static_cast<char>(r.u8()));
    }
    m_header.mapHash = r.u64();
    if (!r.done() || !c.valid()) {
        throw std::runtime_error("invalid demo header");
    }
    m_map = m_loader ? m_loader(m_header.mapPath) : nullptr;
    if (!m_map) {
        throw std::runtime_error("demo map unavailable: " + m_header.mapPath);
    }
    if (m_map->contentHash != m_header.mapHash) {
        throw std::runtime_error("demo was recorded on different map data");
    }
    m_bodyOffset = m_file.tellg();
    m_match = std::make_unique<gameplay::CompetitiveMatch>(m_map, c);
}

DemoPlayer::~DemoPlayer() = default;

std::uint32_t DemoPlayer::tick() const
{
    return m_match->tick();
}

const gameplay::CompetitiveMatch& DemoPlayer::match() const
{
    return *m_match;
}

void DemoPlayer::checkpointIfDue()
{
    const std::uint32_t interval = m_header.config.tickRate * 5;
    const std::uint32_t t = m_match->tick();
    // Only after the start record: a restored checkpoint resumes a started match.
    if (!m_started || t % interval != 0 ||
        (!m_checkpoints.empty() && m_checkpoints.back().tick >= t)) {
        return;
    }
    m_checkpoints.push_back(
        {t, static_cast<std::streamoff>(m_file.tellg()), m_verified, m_match->checkpoint()});
}

bool DemoPlayer::advance()
{
    m_events.clear();
    if (m_end) {
        return false;
    }
    for (;;) {
        const Bytes bytes = readFrame(m_file);
        wire::Reader r{bytes};
        const std::uint8_t kind = r.u8();
        switch (kind) {
        case Footer:
            if (!r.done() || m_file.peek() != std::char_traits<char>::eof()) {
                throw std::runtime_error("trailing demo data");
            }
            m_end = true;
            m_lastTick = std::max(m_lastTick, m_match->tick());
            return false;
        case Join: {
            const std::uint32_t id = r.u32();
            const std::uint8_t bot = r.u8();
            const std::uint8_t team = r.u8();
            if (!r.done() || bot > 1 || team < 1 || team > 2 ||
                !m_match->join(id, bot == 1, team)) {
                throw std::runtime_error("invalid demo join");
            }
            break;
        }
        case Leave: {
            const std::uint32_t id = r.u32();
            if (!r.done() || m_match->player(id) == nullptr) {
                throw std::runtime_error("invalid demo leave");
            }
            m_match->leave(id);
            break;
        }
        case Start:
            if (!r.done() || m_started) {
                throw std::runtime_error("invalid demo start");
            }
            m_match->start();
            m_started = true;
            break;
        case Tick: {
            gameplay::TickInputs in;
            const std::uint8_t overrides = r.u8();
            if (overrides > 16) {
                throw std::runtime_error("invalid demo overrides");
            }
            for (unsigned i = 0; i < overrides; ++i) {
                in.overrides.push_back(r.u32());
            }
            const std::uint8_t purchases = r.u8();
            for (unsigned i = 0; i < purchases; ++i) {
                const std::uint32_t id = r.u32();
                const std::uint8_t len = r.u8();
                if (len > 32) {
                    throw std::runtime_error("invalid demo purchase");
                }
                std::string item;
                for (unsigned k = 0; k < len; ++k) {
                    item.push_back(static_cast<char>(r.u8()));
                }
                in.purchases.emplace_back(id, std::move(item));
            }
            const std::uint8_t commands = r.u8();
            for (unsigned i = 0; i < commands; ++i) {
                const std::uint32_t id = r.u32();
                if (r.offset + kInputBytes > bytes.size()) {
                    throw std::runtime_error("truncated demo command");
                }
                const auto command = decodeInput(std::span(bytes).subspan(r.offset, kInputBytes));
                r.offset += kInputBytes;
                if (!command || m_match->player(id) == nullptr) {
                    throw std::runtime_error("invalid demo command");
                }
                in.commands.emplace_back(id, *command);
            }
            const std::uint64_t hash = r.u64();
            // Warmup ticks (before the start record) are recorded too: they
            // carry the commands of players who joined early.
            if (!r.done()) {
                throw std::runtime_error("invalid demo tick");
            }
            m_match->applyTick(in);
            if (m_match->stateHash() != hash) {
                throw std::runtime_error("demo state hash mismatch at tick " +
                                         std::to_string(m_match->tick()));
            }
            ++m_verified;
            m_events = m_match->takeEvents();
            m_lastTick = std::max(m_lastTick, m_match->tick());
            checkpointIfDue();
            return true;
        }
        default:
            throw std::runtime_error("invalid demo record");
        }
    }
}

void DemoPlayer::rewind()
{
    m_file.clear();
    m_file.seekg(m_bodyOffset);
    m_match = std::make_unique<gameplay::CompetitiveMatch>(m_map, m_header.config);
    m_started = false;
    m_end = false;
    m_verified = 0;
}

void DemoPlayer::seek(std::uint32_t target)
{
    if (target < m_match->tick() || m_end) {
        const Checkpoint* best = nullptr;
        for (const Checkpoint& c : m_checkpoints) {
            if (c.tick <= target) {
                best = &c;
            }
        }
        if (best != nullptr) {
            m_file.clear();
            m_file.seekg(best->offset);
            m_match->restore(best->state);
            m_started = true;
            m_end = false;
            m_verified = best->verified;
        } else {
            rewind();
        }
    }
    while (m_match->tick() < target && advance()) {
    }
}

PlaybackResult playDemo(const std::filesystem::path& path, const MapLoader& loadMap)
{
    DemoPlayer player(path, loadMap);
    while (player.advance()) {
    }
    PlaybackResult result;
    result.frames = player.framesVerified();
    result.finalHash = player.match().stateHash();
    result.finished = player.match().phase() == gameplay::MatchPhase::Finished;
    return result;
}

} // namespace ge::net
