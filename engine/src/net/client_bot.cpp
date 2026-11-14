// engine/src/net/client_bot.cpp
#include "net/client_bot.h"

#include "physics/physics_world.h"

namespace ge::net
{

gameplay::BotPerception perceiveFromClient(const NetworkClient& client, double now)
{
    gameplay::BotPerception b;
    const WorldSnapshot& world = client.world();
    b.tick = static_cast<std::uint32_t>(client.viewTick(now));
    b.tickRate = client.welcome().tickRate;
    if (const auto m = client.match()) {
        b.phase = static_cast<gameplay::MatchPhase>(m->phase);
        b.planted = m->planted;
        b.bomb = m->bomb;
    }
    const std::uint32_t self = client.playerId();
    const auto own = world.entities.find(self);
    if (own == world.entities.end()) {
        return b;
    }
    b.team = own->second.team;
    const gameplay::PawnState& pawn = client.predicted();
    b.alive = pawn.alive;
    b.feet = gameplay::pawnFeet(pawn);
    b.eye = gameplay::pawnEye(pawn);
    b.yaw = pawn.yaw;
    b.pitch = pawn.pitch;
    b.weapon = pawn.weapon().id;
    b.hasPrimary = pawn.slots[0].id != gameplay::WeaponId::None;
    b.ammo = pawn.weapon().state.ammoInMagazine;
    b.reloading = pawn.weapon().state.reloading;
    if (const auto vitals = netVitals(own->second)) {
        b.money = vitals->money;
    }
    if (!b.alive) {
        return b;
    }
    for (std::uint32_t id : client.pawnIds()) {
        if (id == self) {
            continue;
        }
        const auto e = world.entities.find(id);
        if (e == world.entities.end() || e->second.team == b.team) {
            continue;
        }
        const auto remote = client.remotePawn(id, now);
        if (!remote || !remote->alive) {
            continue;
        }
        // The server only sends enemies the bot could see; still require a
        // clear line, since the server's test includes a short lookahead.
        const gameplay::HumanoidPose body = gameplay::poseHumanoid(poseInput(*remote));
        const glm::vec3 head = gameplay::humanoidHeadCenter(body);
        const glm::vec3 chest = (body.hitboxes[1].a + body.hitboxes[1].b) * 0.5f;
        if (client.physics() != nullptr &&
            !gameplay::lineOfSight(*client.physics(), b.eye, chest) &&
            !gameplay::lineOfSight(*client.physics(), b.eye, head)) {
            continue;
        }
        b.enemies.push_back({id, head, chest});
    }
    return b;
}

unsigned ClientBot::update(NetworkClient& client, double now)
{
    if (!client.inGame() || client.playerId() == 0 || client.map() == nullptr ||
        client.physics() == nullptr) {
        return 0;
    }
    const auto match = client.match();
    if (match && static_cast<gameplay::MatchPhase>(match->phase) == gameplay::MatchPhase::Buy &&
        match->round != m_boughtRound) {
        const gameplay::BotPerception p = perceiveFromClient(client, now);
        bool armor = false;
        if (const auto own = client.world().entities.find(client.playerId());
            own != client.world().entities.end()) {
            if (const auto v = netVitals(own->second)) {
                armor = v->armor > 0;
            }
        }
        if (p.alive) {
            for (const std::string& item : m_brain.wantBuy(p, armor)) {
                client.rpc("buy " + item);
            }
            m_boughtRound = match->round;
            m_brain.reset();
        }
    }
    const unsigned due = client.commandsDue(now);
    for (unsigned i = 0; i < due; ++i) {
        const gameplay::BotPerception p = perceiveFromClient(client, now);
        const InputCommand c =
            m_brain.think(p, *client.map(), *client.physics(), client.lastSequence() + 1);
        client.sendCommand(c, now);
    }
    return due;
}

} // namespace ge::net
