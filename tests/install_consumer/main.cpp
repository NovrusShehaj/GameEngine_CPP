// Install-consumption smoke test (M1-16 gate 4).
//
// Built against an installed GameEngine package via find_package(), with no
// access to the source tree and no hand-added include paths. If the export
// config, include directory or dependency discovery is wrong, this fails to
// configure or link.
#include "assets/asset_guid.h"
#include "assets/cooked_formats.h"
#include "assets/sha256.h"
#include "core/frame_clock.h"
#include "core/log.h"
#include "ecs/ECSManager.h"
#include "net/security.h"
#include "net/transport.h"

#include <cstdio>

namespace
{

struct Position {
    float x = 0.0f;
    float y = 0.0f;
};

struct Velocity {
    float dx = 0.0f;
    float dy = 0.0f;
};

} // namespace

int main()
{
    ge::Logger::init(ge::LogLevel::Warn);

    ge::ECSManager ecs;
    const ge::Entity entity = ecs.createEntity();
    ecs.addComponent<Position>(entity, Position{1.0f, 2.0f});
    ecs.addComponent<Velocity>(entity, Velocity{0.5f, -0.5f});

    const Position* position = ecs.tryGetComponent<Position>(entity);
    if (position == nullptr || position->x != 1.0f) {
        std::printf("FAIL: component round-trip\n");
        return 1;
    }

    ge::FrameClock clock(1.0 / 60.0);
    clock.beginFrame(0.0);
    clock.beginFrame(1.0 / 60.0);
    if (clock.endFrame().steps != 1) {
        std::printf("FAIL: frame clock step count\n");
        return 1;
    }

    const auto guid = ge::assets::AssetGuid::fromPathDeterministic("meshes/crate.obj");
    if (!guid.valid() || ge::assets::AssetGuid::parse(guid.toString()) != guid) {
        std::printf("FAIL: AssetGuid round-trip\n");
        return 1;
    }
    // M6: an authenticated handshake and one sealed record, so the package's
    // OpenSSL dependency is linked and exercised, not just found.
    ge::net::AccountDirectory accounts;
    const ge::net::Secret accountKey = ge::net::randomSecret();
    accounts.add(7, accountKey);
    const ge::net::ServerIdentity identity = ge::net::ServerIdentity::generate();
    ge::net::SecureSession server(accounts, identity, 0.0);
    ge::net::SecureSession client(ge::net::ClientCredentials{7, accountKey, identity.publicKey},
                                  0.0);
    const auto challenge = server.handshake(client.hello(), 0.0);
    const auto proof = challenge ? client.handshake(*challenge, 0.0) : std::nullopt;
    if (!proof || !server.handshake(*proof, 0.0) || !server.established() ||
        !client.established() || server.account() != 7) {
        std::printf("FAIL: network handshake\n");
        return 1;
    }
    const ge::net::Bytes message{1, 2, 3};
    const auto opened =
        server.open(ge::net::Channel::Reliable, client.seal(ge::net::Channel::Reliable, message));
    if (!opened || *opened != message) {
        std::printf("FAIL: sealed record round-trip\n");
        return 1;
    }
    std::printf("installed package consumer: ok (%zu entities, account %u authenticated)\n",
                ecs.entityCount(), static_cast<unsigned>(server.account()));
    return 0;
}
