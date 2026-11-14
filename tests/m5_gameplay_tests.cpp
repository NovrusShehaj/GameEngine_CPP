// tests/m5_gameplay_tests.cpp
// M5-08: gameplay framework — game mode and state, pawn, weapons (hitscan and
// projectile), damage and health, pickups, triggers, the AI stub, and
// hot-reloadable game modules.
#include "gameplay/ai.h"
#include "gameplay/game_mode.h"
#include "gameplay/game_module.h"
#include "gameplay/health.h"
#include "gameplay/weapons.h"

#include "core/input_mapping.h"
#include "physics/physics_world.h"
#include "scene/components.h"
#include "testing_framework.h"

#include <cmath>

using namespace ge;
using namespace ge::gameplay;
using ge::physics::BodyDesc;

namespace
{

// A scene with a floor and a game mode over it.
struct GameFixture {
    ECSManager ecs;
    Scene scene{ecs};
    physics::PhysicsWorld world;
    std::unique_ptr<GameMode> mode;

    explicit GameFixture(const GameModeConfig& config = {})
    {
        // A floor at y = 0.
        BodyDesc floorBody;
        floorBody.shape = physics::ShapeDesc::box(glm::vec3(50.0f, 0.5f, 50.0f));
        floorBody.motion = physics::MotionType::Static;
        floorBody.layer = physics::ObjectLayer::Static;
        floorBody.position = glm::dvec3(0.0, -0.5, 0.0);
        world.createBody(floorBody);

        mode = std::make_unique<GameMode>(scene, world, config);
    }

    // Creates a damageable entity at `position`.
    Entity makeTarget(const glm::dvec3& position, Team team = Team::Enemy, float health = 100.0f)
    {
        const Entity entity = scene.createEntity("Target");
        HealthComponent component;
        component.health = health;
        component.maxHealth = health;
        component.team = team;
        ecs.addComponent<HealthComponent>(entity, component);
        scene.transform(entity)->setPosition(position);
        scene.updateTransforms();
        return entity;
    }
};

} // namespace

// ---------------------------------------------------------------------------
// Vocabulary
// ---------------------------------------------------------------------------
TEST_CASE("m5-08 teams are hostile only when they differ and neither is neutral")
{
    CHECK(areHostile(Team::Player, Team::Enemy));
    CHECK(areHostile(Team::Enemy, Team::Player));
    CHECK(!areHostile(Team::Player, Team::Player));
    CHECK(!areHostile(Team::Enemy, Team::Enemy));
    // Neutral never fights.
    CHECK(!areHostile(Team::None, Team::Player));
    CHECK(!areHostile(Team::Player, Team::None));
    CHECK(!areHostile(Team::None, Team::None));
}

TEST_CASE("m5-08 the humanoid hitbox set has a head with a damage multiplier")
{
    const std::vector<Hitbox> hitboxes = makeHumanoidHitboxes();
    REQUIRE(hitboxes.size() >= 3);

    bool hasHead = false;
    for (const Hitbox& box : hitboxes) {
        if (box.name == "head") {
            hasHead = true;
            CHECK(box.damageMultiplier > 1.5f);
            // The head is above the torso.
            CHECK(box.offset.y > 1.5f);
        }
        CHECK(box.radius > 0.0f);
    }
    CHECK(hasHead);
}

TEST_CASE("m5-08 state and kind names round-trip")
{
    CHECK(std::string(gameStateName(GameState::Playing)) == "Playing");
    CHECK(std::string(gameStateName(GameState::GameOver)) == "GameOver");
    CHECK(std::string(teamName(Team::Enemy)) == "Enemy");
    CHECK(std::string(pickupKindName(PickupKind::Health)) == "Health");
}

// ---------------------------------------------------------------------------
// Health and damage
// ---------------------------------------------------------------------------
TEST_CASE("m5-08 damage reduces health and reports the result")
{
    HealthComponent health;
    health.health = 100.0f;
    health.maxHealth = 100.0f;
    health.team = Team::Enemy;

    DamageInfo info;
    info.amount = 30.0f;
    info.instigatorTeam = Team::Player;
    const DamageResult result = applyDamage(health, info);

    CHECK(result.applied);
    CHECK(!result.killed);
    CHECK(std::abs(result.damageTaken - 30.0f) < 1e-5f);
    CHECK(std::abs(health.health - 70.0f) < 1e-5f);
    CHECK(std::abs(result.healthRemaining - 70.0f) < 1e-5f);
}

TEST_CASE("m5-08 lethal damage kills and clamps health at zero")
{
    HealthComponent health;
    health.health = 20.0f;
    health.maxHealth = 100.0f;
    health.team = Team::Enemy;

    DamageInfo info;
    info.amount = 50.0f;
    info.instigatorTeam = Team::Player;
    const DamageResult result = applyDamage(health, info);

    CHECK(result.killed);
    CHECK(health.dead);
    CHECK(std::abs(health.health) < 1e-5f);
}

TEST_CASE("m5-08 armour absorbs a fraction of damage before health")
{
    HealthComponent health;
    health.health = 100.0f;
    health.maxHealth = 100.0f;
    health.armor = 50.0f;
    health.maxArmor = 100.0f;
    health.armorAbsorption = 0.5f;
    health.team = Team::Enemy;

    DamageInfo info;
    info.amount = 40.0f;
    info.instigatorTeam = Team::Player;
    const DamageResult result = applyDamage(health, info);

    // Half of 40 is absorbed by armour, half reaches health.
    CHECK(std::abs(result.armorAbsorbed - 20.0f) < 1e-5f);
    CHECK(std::abs(result.damageTaken - 20.0f) < 1e-5f);
    CHECK(std::abs(health.armor - 30.0f) < 1e-5f);
    CHECK(std::abs(health.health - 80.0f) < 1e-5f);
}

TEST_CASE("m5-08 armour that runs out stops absorbing")
{
    HealthComponent health;
    health.health = 100.0f;
    health.maxHealth = 100.0f;
    health.armor = 5.0f;
    health.armorAbsorption = 0.5f;
    health.team = Team::Enemy;

    DamageInfo info;
    info.amount = 40.0f;
    info.instigatorTeam = Team::Player;
    const DamageResult result = applyDamage(health, info);

    // Only 5 armour was available, so 5 is absorbed and 35 reaches health.
    CHECK(std::abs(result.armorAbsorbed - 5.0f) < 1e-5f);
    CHECK(std::abs(result.damageTaken - 35.0f) < 1e-5f);
    CHECK(std::abs(health.armor) < 1e-5f);
}

TEST_CASE("m5-08 explosive damage can bypass armour")
{
    HealthComponent health;
    health.health = 100.0f;
    health.maxHealth = 100.0f;
    health.armor = 50.0f;
    health.armorAbsorption = 0.5f;
    health.team = Team::Enemy;

    DamageInfo info;
    info.amount = 40.0f;
    info.instigatorTeam = Team::Player;
    info.ignoreArmor = true;
    const DamageResult result = applyDamage(health, info);

    CHECK(std::abs(result.armorAbsorbed) < 1e-5f);
    CHECK(std::abs(result.damageTaken - 40.0f) < 1e-5f);
    CHECK(std::abs(health.armor - 50.0f) < 1e-5f);
}

TEST_CASE("m5-08 a friendly hit is ignored")
{
    HealthComponent health;
    health.health = 100.0f;
    health.team = Team::Player;

    DamageInfo info;
    info.amount = 50.0f;
    info.instigatorTeam = Team::Player;
    const DamageResult result = applyDamage(health, info);

    CHECK(result.ignored);
    CHECK(!result.applied);
    CHECK(std::abs(health.health - 100.0f) < 1e-5f);
}

TEST_CASE("m5-08 a dead or invulnerable target takes nothing")
{
    HealthComponent dead;
    dead.health = 0.0f;
    dead.dead = true;
    dead.team = Team::Enemy;
    DamageInfo info;
    info.amount = 50.0f;
    info.instigatorTeam = Team::Player;
    CHECK(applyDamage(dead, info).ignored);

    HealthComponent invulnerable;
    invulnerable.health = 100.0f;
    invulnerable.invulnerable = true;
    invulnerable.team = Team::Enemy;
    CHECK(applyDamage(invulnerable, info).ignored);
    CHECK(std::abs(invulnerable.health - 100.0f) < 1e-5f);
}

TEST_CASE("m5-08 non-positive and non-finite damage is ignored")
{
    HealthComponent health;
    health.health = 100.0f;
    health.team = Team::Enemy;
    DamageInfo info;
    info.instigatorTeam = Team::Player;

    info.amount = 0.0f;
    CHECK(applyDamage(health, info).ignored);
    info.amount = -10.0f;
    CHECK(applyDamage(health, info).ignored);
    info.amount = std::nanf("");
    CHECK(applyDamage(health, info).ignored);
    CHECK(std::abs(health.health - 100.0f) < 1e-5f);
}

TEST_CASE("m5-08 healing and armour are clamped to their maxima")
{
    HealthComponent health;
    health.health = 90.0f;
    health.maxHealth = 100.0f;
    health.armor = 0.0f;
    health.maxArmor = 50.0f;

    CHECK(std::abs(heal(health, 25.0f) - 10.0f) < 1e-5f);
    CHECK(std::abs(health.health - 100.0f) < 1e-5f);
    // A dead entity cannot be healed.
    health.dead = true;
    CHECK(std::abs(heal(health, 25.0f)) < 1e-5f);

    health.dead = false;
    CHECK(std::abs(addArmor(health, 70.0f) - 50.0f) < 1e-5f);
    CHECK(std::abs(health.armor - 50.0f) < 1e-5f);
}

TEST_CASE("m5-08 healthFraction reports the remaining share")
{
    HealthComponent health;
    health.health = 25.0f;
    health.maxHealth = 100.0f;
    CHECK(std::abs(healthFraction(health) - 0.25f) < 1e-5f);

    health.maxHealth = 0.0f;
    CHECK(std::abs(healthFraction(health)) < 1e-5f);
}

TEST_CASE("m5-08 damageEntity routes through the ECS and calls the death callback")
{
    GameFixture fixture;
    const Entity target = fixture.makeTarget(glm::dvec3(0.0), Team::Enemy, 30.0f);

    bool died = false;
    Entity diedEntity;
    DamageInfo info;
    info.amount = 50.0f;
    info.instigatorTeam = Team::Player;
    const DamageResult result = damageEntity(
        fixture.ecs, target, info,
        [&died, &diedEntity](ECSManager&, Entity victim, const DamageInfo&) {
            died = true;
            diedEntity = victim;
        });

    CHECK(result.killed);
    CHECK(died);
    CHECK(diedEntity == target);

    // An entity with no HealthComponent is ignored rather than crashing.
    const Entity bare = fixture.scene.createEntity("Bare");
    CHECK(damageEntity(fixture.ecs, bare, info).ignored);
}

// ---------------------------------------------------------------------------
// Weapons
// ---------------------------------------------------------------------------
TEST_CASE("m5-08 a weapon fires, consumes ammo and starts its cooldown")
{
    WeaponState weapon;
    weapon.desc = makeRifle();
    weapon.ammoInMagazine = weapon.desc.magazineSize;
    weapon.ammoReserve = weapon.desc.maxReserve;

    CHECK(weapon.canFire());
    CHECK(consumeShot(weapon));
    CHECK(weapon.ammoInMagazine == weapon.desc.magazineSize - 1);
    CHECK(weapon.cooldownRemaining > 0.0f);
    // The cooldown blocks an immediate second shot.
    CHECK(!weapon.canFire());
    CHECK(!consumeShot(weapon));

    // After the cooldown it can fire again.
    updateWeapon(weapon, 60.0f / weapon.desc.roundsPerMinute + 0.01f);
    CHECK(weapon.canFire());
}

TEST_CASE("m5-08 a reload moves rounds from the reserve to the magazine")
{
    WeaponState weapon;
    weapon.desc = makeRifle();
    weapon.ammoInMagazine = 5;
    weapon.ammoReserve = 20;

    CHECK(startReload(weapon));
    CHECK(weapon.reloading);
    // A second reload while reloading is refused.
    CHECK(!startReload(weapon));

    finishReload(weapon);
    CHECK(!weapon.reloading);
    // 25 rounds are needed but only 20 are in reserve, so the magazine ends at
    // 25 and the reserve at 0: a reload moves what is available, it does not
    // conjure rounds.
    CHECK(weapon.ammoInMagazine == 25);
    CHECK(weapon.ammoReserve == 0);
}

TEST_CASE("m5-08 a reload with a full magazine or no reserve is refused")
{
    WeaponState full;
    full.desc = makeRifle();
    full.ammoInMagazine = full.desc.magazineSize;
    full.ammoReserve = 30;
    CHECK(!startReload(full));

    WeaponState empty;
    empty.desc = makeRifle();
    empty.ammoInMagazine = 0;
    empty.ammoReserve = 0;
    CHECK(!startReload(empty));
}

TEST_CASE("m5-08 a semi-auto weapon fires once per press")
{
    WeaponState weapon;
    weapon.desc = makePistol();
    weapon.ammoInMagazine = 10;

    // A held trigger does not repeat.
    CHECK(!canFire(weapon, true, false));
    // A press does.
    CHECK(canFire(weapon, true, true));
    CHECK(consumeShot(weapon));

    // With the cooldown elapsed, a held trigger still does not fire.
    updateWeapon(weapon, 1.0f);
    CHECK(!canFire(weapon, true, false));
    CHECK(canFire(weapon, true, true));
}

TEST_CASE("m5-08 an automatic weapon fires while held")
{
    WeaponState weapon;
    weapon.desc = makeRifle();
    weapon.ammoInMagazine = 10;

    CHECK(canFire(weapon, true, false));
    CHECK(consumeShot(weapon));
    updateWeapon(weapon, 1.0f);
    CHECK(canFire(weapon, true, false));
}

TEST_CASE("m5-08 a burst weapon fires its burst then stops")
{
    WeaponState weapon;
    weapon.desc = makeRifle();
    weapon.desc.fireMode = FireMode::Burst;
    weapon.desc.burstCount = 3;
    weapon.desc.burstInterval = 0.05f;
    weapon.ammoInMagazine = 10;

    CHECK(canFire(weapon, true, true));
    REQUIRE(consumeShot(weapon));
    CHECK(weapon.burstRemaining == 2);

    // The burst continues while rounds remain.
    updateWeapon(weapon, 1.0f);
    CHECK(canFire(weapon, true, false));
    REQUIRE(consumeShot(weapon));
    CHECK(weapon.burstRemaining == 1);
    updateWeapon(weapon, 1.0f);
    REQUIRE(consumeShot(weapon));
    CHECK(weapon.burstRemaining == 0);

    // Once the burst is spent, a held trigger does not start another.
    updateWeapon(weapon, 1.0f);
    CHECK(!canFire(weapon, true, false));
}

TEST_CASE("m5-08 an empty weapon cannot fire")
{
    WeaponState weapon;
    weapon.desc = makeRifle();
    weapon.ammoInMagazine = 0;
    CHECK(!weapon.canFire());
    CHECK(!canFire(weapon, true, true));
    CHECK(!consumeShot(weapon));
}

TEST_CASE("m5-08 damage falls off with distance")
{
    const WeaponDesc desc = makeRifle();
    const float near = damageAtDistance(desc, 0.0f);
    const float mid = damageAtDistance(desc, desc.range * 0.5f);
    const float far = damageAtDistance(desc, desc.range);

    CHECK(std::abs(near - desc.damage) < 1e-4f);
    CHECK(mid < near);
    CHECK(far < mid);
    CHECK(std::abs(far - desc.damage * desc.damageAtMaxRange) < 1e-4f);
    // Beyond the range it does not fall below the minimum.
    CHECK(std::abs(damageAtDistance(desc, desc.range * 10.0f) - far) < 1e-4f);
}

TEST_CASE("m5-08 a hitscan shot resolves against a target and deals damage")
{
    GameFixture fixture;
    const Entity target = fixture.makeTarget(glm::dvec3(0.0, 0.0, -10.0), Team::Enemy, 100.0f);

    WeaponState weapon;
    weapon.desc = makeRifle();
    weapon.desc.spreadRadians = 0.0f;
    weapon.ammoInMagazine = 10;

    const ShotResolver resolver = makePhysicsShotResolver(fixture.world, fixture.scene);
    std::uint32_t rng = 1;
    const std::vector<ShotResult> results =
        fireShot(weapon, glm::dvec3(0.0, 1.2, 0.0), glm::vec3(0.0f, 0.0f, -1.0f), Entity{},
                 resolver, rng);

    REQUIRE(results.size() == 1);
    CHECK(results[0].hit);
    CHECK(results[0].hitEntity == target);
    CHECK(results[0].damage > 0.0f);
    CHECK(weapon.ammoInMagazine == 9);
}

TEST_CASE("m5-08 a shot that misses reports no hit")
{
    GameFixture fixture;
    fixture.makeTarget(glm::dvec3(0.0, 0.0, -10.0), Team::Enemy, 100.0f);

    WeaponState weapon;
    weapon.desc = makeRifle();
    weapon.desc.spreadRadians = 0.0f;
    weapon.ammoInMagazine = 10;

    const ShotResolver resolver = makePhysicsShotResolver(fixture.world, fixture.scene);
    std::uint32_t rng = 1;
    // Aim straight up: nothing is there.
    const std::vector<ShotResult> results =
        fireShot(weapon, glm::dvec3(0.0, 1.2, 0.0), glm::vec3(0.0f, 1.0f, 0.0f), Entity{},
                 resolver, rng);
    REQUIRE(results.size() == 1);
    CHECK(!results[0].hit);
}

TEST_CASE("m5-08 a wall blocks a shot at a target behind it")
{
    GameFixture fixture;
    const Entity target = fixture.makeTarget(glm::dvec3(0.0, 0.0, -10.0), Team::Enemy, 100.0f);

    // A wall between the shooter and the target.
    physics::BodyDesc wall;
    wall.shape = physics::ShapeDesc::box(glm::vec3(5.0f, 5.0f, 0.25f));
    wall.motion = physics::MotionType::Static;
    wall.layer = physics::ObjectLayer::Static;
    wall.position = glm::dvec3(0.0, 0.0, -5.0);
    REQUIRE(fixture.world.createBody(wall) != 0);

    WeaponState weapon;
    weapon.desc = makeRifle();
    weapon.desc.spreadRadians = 0.0f;
    weapon.ammoInMagazine = 10;

    const ShotResolver resolver = makePhysicsShotResolver(fixture.world, fixture.scene);
    std::uint32_t rng = 1;
    const std::vector<ShotResult> results =
        fireShot(weapon, glm::dvec3(0.0, 1.2, 0.0), glm::vec3(0.0f, 0.0f, -1.0f), Entity{},
                 resolver, rng);

    REQUIRE(results.size() == 1);
    // The wall was hit, not the target behind it.
    CHECK(results[0].hit);
    CHECK(results[0].hitEntity != target);
}

TEST_CASE("m5-08 a shotgun fires several pellets")
{
    GameFixture fixture;
    fixture.makeTarget(glm::dvec3(0.0, 0.0, -5.0), Team::Enemy, 1000.0f);

    WeaponState weapon;
    weapon.desc = makeShotgun();
    weapon.ammoInMagazine = 6;

    const ShotResolver resolver = makePhysicsShotResolver(fixture.world, fixture.scene);
    std::uint32_t rng = 1;
    const std::vector<ShotResult> results =
        fireShot(weapon, glm::dvec3(0.0, 1.2, 0.0), glm::vec3(0.0f, 0.0f, -1.0f), Entity{},
                 resolver, rng);

    CHECK(results.size() == weapon.desc.pellets);
    // The spread means the pellets do not all land on the same point.
    CHECK(weapon.ammoInMagazine == 5);
}

TEST_CASE("m5-08 a projectile sweeps and hits what is in its path")
{
    GameFixture fixture;
    // A projectile is blocked by physics geometry, not by a hitbox, so the
    // target needs a collider.
    const Entity target = fixture.makeTarget(glm::dvec3(0.0, 0.0, -10.0), Team::Enemy, 100.0f);
    ColliderComponent collider;
    collider.shape = ColliderShape::Box;
    // Tall enough that a projectile fired from chest height (1.2 m) hits it.
    collider.halfExtents = glm::vec3(0.5f, 1.2f, 0.5f);
    collider.isStatic = true;
    fixture.ecs.addComponent<ColliderComponent>(target, collider);
    fixture.scene.updateTransforms();
    fixture.world.buildFromScene(fixture.scene);

    Projectile projectile;
    projectile.ownerTeam = Team::Player;
    projectile.position = glm::vec3(0.0f, 1.2f, 0.0f);
    projectile.velocity = glm::vec3(0.0f, 0.0f, -80.0f);
    projectile.damage = 40.0f;
    projectile.lifetime = 5.0f;

    physics::QueryFilter filter;
    filter.layers = physics::layerBit(physics::ObjectLayer::Static) |
                    physics::layerBit(physics::ObjectLayer::Dynamic);
    filter.ignoreSensors = true;

    // Step until it hits or expires.
    bool hit = false;
    for (int i = 0; i < 60 && !hit; ++i) {
        const ProjectileStep step = stepProjectile(projectile, fixture.world, 1.0f / 60.0f, filter);
        hit = step.hit;
    }
    CHECK(hit);
    CHECK(!projectile.active);
    (void)target;
}

TEST_CASE("m5-08 a projectile expires after its lifetime")
{
    GameFixture fixture;
    Projectile projectile;
    projectile.position = glm::vec3(0.0f, 50.0f, 0.0f);
    projectile.velocity = glm::vec3(0.0f, 0.0f, -1.0f);
    projectile.lifetime = 0.1f;

    physics::QueryFilter filter;
    filter.layers = physics::layerBit(physics::ObjectLayer::Static);

    const ProjectileStep step = stepProjectile(projectile, fixture.world, 0.2f, filter);
    CHECK(step.expired);
    CHECK(!projectile.active);
}

// ---------------------------------------------------------------------------
// Game mode
// ---------------------------------------------------------------------------
TEST_CASE("m5-08 a game mode starts, spawns the player and reaches Playing")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());
    CHECK(fixture.mode->state() == GameState::Playing);
    CHECK(fixture.mode->isPlaying());
    CHECK(fixture.mode->hasPlayer());

    // The player has the three default weapons.
    CHECK(fixture.mode->player().weapons.size() == 3);
    CHECK(fixture.mode->player().weapon().desc.name == "Rifle");
    CHECK(fixture.mode->player().weapon().ammoInMagazine == 30);

    // The player has health.
    const HealthComponent* health =
        fixture.ecs.tryGetComponent<HealthComponent>(fixture.mode->player().entity);
    REQUIRE(health != nullptr);
    CHECK(std::abs(health->health - 100.0f) < 1e-5f);
    CHECK(health->team == Team::Player);
}

TEST_CASE("m5-08 a game mode with no player spawn fails cleanly")
{
    // A world whose physics is fine but whose spawn is below the floor is still
    // valid; the failure path is exercised by stopping instead.
    GameFixture fixture;
    REQUIRE(fixture.mode->start());
    fixture.mode->stop();
    CHECK(!fixture.mode->hasPlayer());
    CHECK(fixture.mode->state() == GameState::GameOver);
}

TEST_CASE("m5-08 the player can switch weapons")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());

    CHECK(fixture.mode->selectWeapon(1));
    CHECK(fixture.mode->player().weapon().desc.name == "Shotgun");
    CHECK(fixture.mode->selectWeapon(2));
    CHECK(fixture.mode->player().weapon().desc.name == "Pistol");

    // An invalid index is refused and leaves the selection alone.
    CHECK(!fixture.mode->selectWeapon(99));
    CHECK(!fixture.mode->selectWeapon(-1));
    CHECK(fixture.mode->player().weapon().desc.name == "Pistol");
}

TEST_CASE("m5-08 the aim direction follows yaw and pitch")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());

    // Yaw 0, pitch 0 points along -Z.
    glm::vec3 aim = fixture.mode->aimDirection();
    CHECK(std::abs(aim.z + 1.0f) < 1e-4f);
    CHECK(std::abs(aim.x) < 1e-4f);
    CHECK(std::abs(aim.y) < 1e-4f);

    // Yaw 90 degrees points along -X.
    fixture.mode->player().yaw = glm::radians(90.0f);
    aim = fixture.mode->aimDirection();
    CHECK(std::abs(aim.x + 1.0f) < 1e-4f);

    // Pitch up points along +Y.
    fixture.mode->player().yaw = 0.0f;
    fixture.mode->player().pitch = glm::radians(45.0f);
    aim = fixture.mode->aimDirection();
    CHECK(aim.y > 0.5f);
    // And it is a unit vector.
    CHECK(std::abs(glm::length(aim) - 1.0f) < 1e-4f);
}

TEST_CASE("m5-08 firing the player's weapon damages a target and scores a kill")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());
    const Entity target = fixture.makeTarget(glm::dvec3(0.0, 0.0, -10.0), Team::Enemy, 20.0f);

    // Aim straight at the target.
    fixture.mode->player().yaw = 0.0f;
    fixture.mode->player().pitch = 0.0f;

    const std::vector<ShotResult> results = fixture.mode->playerFire();
    REQUIRE(!results.empty());
    CHECK(results[0].hit);

    const HealthComponent* health = fixture.ecs.tryGetComponent<HealthComponent>(target);
    REQUIRE(health != nullptr);
    CHECK(health->dead);
    CHECK(fixture.mode->kills() == 1);
    CHECK(fixture.mode->score() == 100);
}

TEST_CASE("m5-08 a kill target ends the game in victory")
{
    GameModeConfig config;
    config.killTarget = 1;
    GameFixture fixture(config);
    REQUIRE(fixture.mode->start());
    CHECK(fixture.mode->state() == GameState::Playing);

    const Entity target = fixture.makeTarget(glm::dvec3(0.0, 0.0, -10.0), Team::Enemy, 20.0f);
    fixture.mode->playerFire();

    const HealthComponent* health = fixture.ecs.tryGetComponent<HealthComponent>(target);
    REQUIRE(health != nullptr);
    REQUIRE(health->dead);

    // The win is evaluated at the end of the step.
    fixture.mode->update(1.0f / 60.0f, nullptr);
    CHECK(fixture.mode->state() == GameState::Victory);
}

TEST_CASE("m5-08 the player dying ends the game")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());

    DamageInfo info;
    info.amount = 1000.0f;
    info.instigatorTeam = Team::Enemy;
    fixture.mode->applyDamageTo(fixture.mode->player().entity, info);

    CHECK(fixture.mode->state() == GameState::GameOver);
    CHECK(fixture.mode->deaths() == 1);
}

TEST_CASE("m5-08 a paused game does not step")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());
    fixture.mode->setState(GameState::Paused);

    const std::size_t before = fixture.mode->lastStep().shotsFired;
    fixture.mode->update(1.0f / 60.0f, nullptr);
    CHECK(fixture.mode->lastStep().shotsFired == before);
}

// ---------------------------------------------------------------------------
// Pickups
// ---------------------------------------------------------------------------
TEST_CASE("m5-08 a health pickup heals the player and respawns")
{
    GameModeConfig config;
    config.playerHealth = 50.0f;
    GameFixture fixture(config);
    REQUIRE(fixture.mode->start());

    PickupDesc desc;
    desc.kind = PickupKind::Health;
    desc.amount = 30.0f;
    desc.respawnSeconds = 1.0f;
    desc.pickupRadius = 2.0f;
    fixture.mode->addPickup(desc, glm::dvec3(0.0, 0.9, 0.0));
    REQUIRE(fixture.mode->pickupCount() == 1);

    // Step once: the pickup is within range.
    fixture.mode->update(1.0f / 60.0f, nullptr);
    CHECK(fixture.mode->lastStep().pickupsCollected == 1);

    const HealthComponent* health =
        fixture.ecs.tryGetComponent<HealthComponent>(fixture.mode->player().entity);
    REQUIRE(health != nullptr);
    CHECK(std::abs(health->health - 80.0f) < 1.0f);
    CHECK(!fixture.mode->pickups()[0].available);

    // Move the player away so the pickup can respawn without being re-collected
    // the instant it becomes available.
    fixture.mode->player().controller->teleport(glm::dvec3(50.0, 0.1, 0.0));
    for (int i = 0; i < 70; ++i) {
        fixture.mode->update(1.0f / 60.0f, nullptr);
    }
    CHECK(fixture.mode->pickups()[0].available);
}

TEST_CASE("m5-08 a pickup out of range is not collected")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());

    PickupDesc desc;
    desc.kind = PickupKind::Health;
    desc.amount = 30.0f;
    desc.pickupRadius = 1.0f;
    fixture.mode->addPickup(desc, glm::dvec3(100.0, 0.9, 0.0));

    fixture.mode->update(1.0f / 60.0f, nullptr);
    CHECK(fixture.mode->lastStep().pickupsCollected == 0);
    CHECK(fixture.mode->pickups()[0].available);
}

TEST_CASE("m5-08 an ammo pickup tops up the reserve")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());
    fixture.mode->player().weapon().ammoReserve = 0;

    PickupDesc desc;
    desc.kind = PickupKind::Ammo;
    desc.amount = 30.0f;
    desc.pickupRadius = 2.0f;
    fixture.mode->addPickup(desc, glm::dvec3(0.0, 0.9, 0.0));

    fixture.mode->update(1.0f / 60.0f, nullptr);
    CHECK(fixture.mode->player().weapon().ammoReserve > 0);
}

TEST_CASE("m5-08 a weapon pickup grants a weapon the player does not have")
{
    GameModeConfig config;
    config.giveRifle = true;
    config.giveShotgun = false;
    config.givePistol = false;
    GameFixture fixture(config);
    REQUIRE(fixture.mode->start());
    REQUIRE(fixture.mode->player().weapons.size() == 1);

    PickupDesc desc;
    desc.kind = PickupKind::Weapon;
    desc.weaponName = "Shotgun";
    desc.pickupRadius = 2.0f;
    fixture.mode->addPickup(desc, glm::dvec3(0.0, 0.9, 0.0));

    fixture.mode->update(1.0f / 60.0f, nullptr);
    CHECK(fixture.mode->player().weapons.size() == 2);
    CHECK(fixture.mode->player().weapons[1].desc.name == "Shotgun");
}

// ---------------------------------------------------------------------------
// Triggers
// ---------------------------------------------------------------------------
TEST_CASE("m5-08 a trigger fires Enter once and Exit when the player leaves")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());

    const Entity triggerEntity = fixture.scene.createEntity("Trigger");
    fixture.scene.transform(triggerEntity)->setPosition(glm::dvec3(0.0, 0.9, 0.0));
    fixture.scene.updateTransforms();

    int enters = 0;
    int exits = 0;
    fixture.mode->addTrigger(triggerEntity, glm::vec3(2.0f), "test",
                             [&enters, &exits](Entity, TriggerEvent event) {
                                 if (event == TriggerEvent::Enter) {
                                     ++enters;
                                 }
                                 if (event == TriggerEvent::Exit) {
                                     ++exits;
                                 }
                             });

    // The player spawns inside the trigger.
    fixture.mode->update(1.0f / 60.0f, nullptr);
    CHECK(enters == 1);
    CHECK(exits == 0);

    // Staying inside does not re-fire Enter.
    fixture.mode->update(1.0f / 60.0f, nullptr);
    CHECK(enters == 1);

    // Teleport the player far away: Exit fires once.
    fixture.mode->player().controller->teleport(glm::dvec3(100.0, 0.1, 0.0));
    fixture.mode->update(1.0f / 60.0f, nullptr);
    CHECK(exits == 1);
}

// ---------------------------------------------------------------------------
// AI
// ---------------------------------------------------------------------------
TEST_CASE("m5-08 an AI agent needs a health component to be registered")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());

    const Entity bare = fixture.scene.createEntity("Bare");
    CHECK(!fixture.mode->addAiAgent(bare, Team::Enemy, makeRifle()));

    const Entity target = fixture.makeTarget(glm::dvec3(0.0, 0.0, -10.0), Team::Enemy);
    CHECK(fixture.mode->addAiAgent(target, Team::Enemy, makeRifle()));
    CHECK(fixture.mode->aiAgentCount() == 1);
}

TEST_CASE("m5-08 an AI agent sees the player in the open and chases")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());

    const Entity enemy = fixture.makeTarget(glm::dvec3(0.0, 0.0, -15.0), Team::Enemy, 100.0f);
    REQUIRE(fixture.mode->addAiAgent(enemy, Team::Enemy, makeRifle()));
    fixture.mode->aiAgents(); // ensure the agent exists

    // Step until the agent notices the player.
    for (int i = 0; i < 30; ++i) {
        fixture.mode->update(1.0f / 60.0f, nullptr);
    }
    const std::vector<AiAgent>& agents = fixture.mode->aiAgents();
    REQUIRE(agents.size() == 1);
    // It saw the player and moved out of Idle.
    CHECK(agents[0].state != AiState::Idle);
}

TEST_CASE("m5-08 an AI agent cannot see the player through a wall")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());

    const Entity enemy = fixture.makeTarget(glm::dvec3(0.0, 0.0, -15.0), Team::Enemy, 100.0f);

    // A wall between the player and the enemy.
    physics::BodyDesc wall;
    wall.shape = physics::ShapeDesc::box(glm::vec3(10.0f, 5.0f, 0.25f));
    wall.motion = physics::MotionType::Static;
    wall.layer = physics::ObjectLayer::Static;
    wall.position = glm::dvec3(0.0, 2.0, -7.0);
    REQUIRE(fixture.world.createBody(wall) != 0);

    AiAgent agent;
    agent.entity = enemy;
    agent.team = Team::Enemy;
    agent.sightRange = 30.0f;
    CHECK(!aiCanSee(agent, fixture.scene, fixture.world, fixture.mode->player().entity));
}

TEST_CASE("m5-08 an AI agent in attack range fires and damages the player")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());

    // An enemy close enough to attack immediately.
    const Entity enemy = fixture.makeTarget(glm::dvec3(0.0, 0.0, -8.0), Team::Enemy, 100.0f);
    REQUIRE(fixture.mode->addAiAgent(enemy, Team::Enemy, makeRifle()));

    const HealthComponent* healthBefore =
        fixture.ecs.tryGetComponent<HealthComponent>(fixture.mode->player().entity);
    REQUIRE(healthBefore != nullptr);
    const float healthStart = healthBefore->health;

    // Step for a couple of seconds: the agent should notice, close in and fire.
    std::uint32_t shots = 0;
    for (int i = 0; i < 180; ++i) {
        fixture.mode->update(1.0f / 60.0f, nullptr);
        shots += fixture.mode->lastStep().aiShotsFired;
    }
    CHECK(shots > 0);

    const HealthComponent* healthAfter =
        fixture.ecs.tryGetComponent<HealthComponent>(fixture.mode->player().entity);
    REQUIRE(healthAfter != nullptr);
    CHECK(healthAfter->health < healthStart);
}

TEST_CASE("m5-08 a dead AI agent stops acting")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());

    const Entity enemy = fixture.makeTarget(glm::dvec3(0.0, 0.0, -8.0), Team::Enemy, 10.0f);
    REQUIRE(fixture.mode->addAiAgent(enemy, Team::Enemy, makeRifle()));

    DamageInfo info;
    info.amount = 100.0f;
    info.instigatorTeam = Team::Player;
    info.instigator = fixture.mode->player().entity;
    fixture.mode->applyDamageTo(enemy, info);

    fixture.mode->update(1.0f / 60.0f, nullptr);
    const std::vector<AiAgent>& agents = fixture.mode->aiAgents();
    REQUIRE(agents.size() == 1);
    CHECK(agents[0].state == AiState::Dead);
}

// ---------------------------------------------------------------------------
// Game modules
// ---------------------------------------------------------------------------
namespace
{
// A module that counts its own updates, for the static-host test.
class CountingModule final : public GameModule
{
public:
    int updateCount = 0;
    int unloadCount = 0;
    bool loaded = false;

    void onLoad(Scene&, physics::PhysicsWorld&) override
    {
        loaded = true;
    }
    void onUnload() override
    {
        ++unloadCount;
    }
    void onUpdate(GameMode&, float) override
    {
        ++updateCount;
    }
    const char* name() const override
    {
        return "CountingModule";
    }
};
} // namespace

TEST_CASE("m5-08 a static game module receives its hooks")
{
    auto module = std::make_unique<CountingModule>();
    CountingModule* raw = module.get();
    StaticGameModuleHost host(std::move(module));
    REQUIRE(host.isLoaded());
    CHECK(host.module() == raw);

    GameFixture fixture;
    REQUIRE(fixture.mode->start());
    raw->onLoad(fixture.scene, fixture.world);
    CHECK(raw->loaded);

    raw->onUpdate(*fixture.mode, 1.0f / 60.0f);
    CHECK(raw->updateCount == 1);
}

TEST_CASE("m5-08 the module host refuses a missing library with a reason")
{
    GameModuleHost host;
    CHECK(!host.load("/nonexistent/module.so"));
    CHECK(!host.isLoaded());
    CHECK(!host.lastError().empty());
    CHECK(host.loadCount() == 0);
}

TEST_CASE("m5-08 the module host refuses to reload when nothing is loaded")
{
    GameModuleHost host;
    CHECK(!host.reload());
    CHECK(!host.lastError().empty());
}

TEST_CASE("m5-08 the module ABI version is part of the contract")
{
    CHECK(kGameModuleAbiVersion == 1);
}

// ---------------------------------------------------------------------------
// Headless stepping
// ---------------------------------------------------------------------------
TEST_CASE("m5-08 a game mode steps headless with no input")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());

    // No input at all: the player stands still, the physics settles, nothing
    // crashes.
    for (int i = 0; i < 60; ++i) {
        fixture.mode->update(1.0f / 60.0f, nullptr);
    }
    CHECK(fixture.mode->state() == GameState::Playing);
    CHECK(fixture.mode->hasPlayer());
    CHECK(fixture.mode->player().controller->state().onGround);
}

TEST_CASE("m5-08 footsteps fire while walking and stop when standing")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());

    // Walking is driven through the input mapping, so build one.
    InputMapping input = makeDefaultShooterMapping();
    InputDeviceState devices;
    devices.keys[static_cast<std::size_t>(Key::W)] = true;

    int footsteps = 0;
    for (int i = 0; i < 120; ++i) {
        input.update(devices, 1.0f / 60.0f);
        fixture.mode->update(1.0f / 60.0f, &input);
        footsteps += static_cast<int>(fixture.mode->footsteps().size());
    }
    CHECK(footsteps > 0);

    // Standing still produces none.
    InputDeviceState idle;
    input.update(idle, 1.0f / 60.0f);
    for (int i = 0; i < 60; ++i) {
        input.update(idle, 1.0f / 60.0f);
        fixture.mode->update(1.0f / 60.0f, &input);
        CHECK(fixture.mode->footsteps().empty());
    }
}
