// games/capstone_fps/client/fps_view.cpp
#include "fps_view.h"

#include "assets/asset_system.h"
#include "assets/cooked_formats.h"
#include "physics/physics_world.h"
#include "render/scene_asset_binder.h"
#include "scene/cooked_scene.h"
#include "scene/reflection.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace capstone
{
namespace
{

std::shared_ptr<ge::render::Material> material(const char* name, glm::vec3 color, float roughness,
                                               float metallic, bool unlit = false,
                                               glm::vec3 emissive = glm::vec3(0.0f))
{
    auto m = std::make_shared<ge::render::Material>(name);
    m->baseColorFactor = glm::vec4(color, 1.0f);
    m->roughnessFactor = roughness;
    m->metallicFactor = metallic;
    m->unlit = unlit;
    m->emissiveFactor = emissive;
    return m;
}

glm::vec3 forwardOf(float yaw, float pitch)
{
    return glm::vec3(-std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                     -std::cos(yaw) * std::cos(pitch));
}

// The shortest rotation taking unit vector `a` onto unit vector `b`.
glm::quat fromTo(const glm::vec3& a, const glm::vec3& b)
{
    const float d = glm::dot(a, b);
    if (d > 0.99999f) {
        return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    }
    if (d < -0.99999f) {
        const glm::vec3 axis = std::abs(a.x) < 0.9f ? glm::cross(a, glm::vec3(1, 0, 0))
                                                    : glm::cross(a, glm::vec3(0, 1, 0));
        return glm::angleAxis(3.14159265f, glm::normalize(axis));
    }
    const glm::vec3 c = glm::cross(a, b);
    return glm::normalize(glm::quat(1.0f + d, c.x, c.y, c.z));
}

glm::quat lookRotation(float yaw, float pitch)
{
    return glm::angleAxis(yaw, glm::vec3(0, 1, 0)) * glm::angleAxis(pitch, glm::vec3(1, 0, 0));
}

} // namespace

FpsView::FpsView(ge::rhi::IDevice& device, ge::JobSystem& jobs, Content& content, Quality quality,
                 std::uint32_t width, std::uint32_t height)
    : m_device(device), m_content(content), m_width(width), m_height(height)
{
    m_assets = std::make_unique<ge::assets::AssetSystem>(device, &jobs);
    std::string error;
    if (!m_assets->mountPak(content.pak().filePath(), &error)) {
        throw std::runtime_error("cannot mount content: " + error);
    }
    ge::render::SceneRendererConfig rc;
    rc.width = width;
    rc.height = height;
    if (quality == Quality::Competitive) {
        // What competitive players run: no screen-space effects between them
        // and the target, and the highest frame rate the GPU can give.
        rc.msaaSamples = 1;
        rc.post.enableSsao = false;
        rc.post.enableBloom = false;
        rc.post.enableFog = false;
        rc.post.antiAliasing = ge::render::AntiAliasingMode::None;
        rc.post.exposureEv100 = -1.0f;
    } else {
        rc.post.exposureEv100 = -1.0f;
        rc.msaaSamples = 4;
        rc.post.antiAliasing = ge::render::AntiAliasingMode::SMAA;
    }
    m_renderer = std::make_unique<ge::render::SceneRenderer>(device, jobs, rc);
    m_cube = ge::render::MeshBuilder::createCube(device, 0.5f);
    m_sphere = ge::render::MeshBuilder::createSphere(device, 0.5f, 16, 10, false);
    m_attackers = material("Attackers", {0.80f, 0.42f, 0.12f}, 0.7f, 0.0f);
    m_defenders = material("Defenders", {0.16f, 0.36f, 0.78f}, 0.7f, 0.0f);
    m_dead = material("Fallen", {0.25f, 0.25f, 0.25f}, 0.9f, 0.0f);
    m_skin = material("Skin", {0.78f, 0.62f, 0.50f}, 0.8f, 0.0f);
    m_weaponMat = material("Weapon", {0.08f, 0.08f, 0.09f}, 0.35f, 0.8f);
    m_flashMat =
        material("MuzzleFlash", {1.0f, 0.85f, 0.45f}, 1.0f, 0.0f, true, {6.0f, 4.5f, 2.0f});
    m_tracerMat = material("Tracer", {1.0f, 0.92f, 0.55f}, 1.0f, 0.0f, true, {3.0f, 2.6f, 1.2f});
    m_bombMat = material("Bomb", {0.75f, 0.08f, 0.06f}, 0.5f, 0.2f, false, {0.6f, 0.0f, 0.0f});
}

FpsView::~FpsView()
{
    if (m_binder && m_scene) {
        m_binder->clear(*m_scene);
    }
}

void FpsView::resize(std::uint32_t width, std::uint32_t height)
{
    if (width == 0 || height == 0 || (width == m_width && height == m_height)) {
        return;
    }
    m_width = width;
    m_height = height;
    if (m_renderWidth == 0) {
        m_renderer->resize(width, height);
    }
}

void FpsView::setRenderSize(std::uint32_t width, std::uint32_t height)
{
    m_renderWidth = width;
    m_renderHeight = height;
    m_target.reset();
    if (width == 0 || height == 0) {
        m_renderWidth = 0;
        m_renderHeight = 0;
        m_renderer->resize(m_width, m_height);
        return;
    }
    ge::rhi::TextureDesc color;
    color.dimension = ge::rhi::TextureDimension::Tex2D;
    color.format = ge::rhi::TextureFormat::RGBA8_UNORM;
    color.width = width;
    color.height = height;
    color.usage = ge::rhi::TextureUsage::ColorAttachment | ge::rhi::TextureUsage::Sampled |
                  ge::rhi::TextureUsage::TransferSrc;
    color.debugName = "Capstone:SceneColor";
    ge::rhi::TextureDesc depth;
    depth.dimension = ge::rhi::TextureDimension::Tex2D;
    depth.format = ge::rhi::TextureFormat::DEPTH32F;
    depth.width = width;
    depth.height = height;
    depth.usage = ge::rhi::TextureUsage::DepthStencilAttachment;
    depth.debugName = "Capstone:SceneDepth";
    ge::rhi::FramebufferDesc fb;
    fb.colorAttachments = {{m_device.createTexture(color), 0, 0, false}};
    fb.hasDepth = true;
    fb.depthAttachment = {m_device.createTexture(depth), 0, 0, false};
    fb.width = width;
    fb.height = height;
    fb.debugName = "Capstone:Scene";
    m_target = m_device.createFramebuffer(fb);
    m_renderer->resize(width, height);
}

std::size_t FpsView::pendingAssets() const
{
    return m_binder ? m_binder->pendingCount() : 0;
}

bool FpsView::loadMap(const std::string& path, std::string* error)
{
    try {
        m_map = m_content.map(path);
    } catch (const std::exception& e) {
        if (error != nullptr) {
            *error = e.what();
        }
        return false;
    }
    std::vector<std::uint8_t> bytes;
    std::string err;
    ge::assets::CookedLevelData level;
    if (!m_content.pak().readEntryBytesByPath(path, bytes, &err) ||
        !ge::assets::CookedLevelData::deserialize(bytes, level, &err)) {
        if (error != nullptr) {
            *error = err;
        }
        return false;
    }
    if (m_binder && m_scene) {
        m_binder->clear(*m_scene);
    }
    m_binder.reset();
    m_scene.reset();
    m_ecs = std::make_unique<ge::ECSManager>();
    m_scene = std::make_unique<ge::Scene>(*m_ecs);
    const auto result = ge::scene::instantiateCookedEntities(level.entities, *m_scene,
                                                             ge::scene::defaultComponentRegistry());
    if (!result.ok) {
        if (error != nullptr) {
            *error = result.error;
        }
        return false;
    }
    m_binder = std::make_unique<ge::render::SceneAssetBinder>(
        *m_assets, ge::scene::defaultComponentRegistry());
    ge::physics::PhysicsWorldConfig pc;
    pc.workerThreads = 1;
    pc.maxBodies = 4096;
    pc.maxBodyPairs = 4096;
    pc.maxContactConstraints = 1024;
    pc.tempAllocatorBytes = 1u << 20u;
    m_physics = std::make_unique<ge::physics::PhysicsWorld>(pc);
    ge::gameplay::buildMapPhysics(*m_map, *m_physics);
    m_tracers.clear();
    m_flashes.clear();
    m_lastShots.clear();
    return true;
}

void FpsView::shot(const glm::vec3& origin, const glm::vec3& direction, float range, bool local)
{
    if (!m_physics) {
        return;
    }
    ge::physics::QueryFilter filter;
    filter.layers = ge::physics::layerBit(ge::physics::ObjectLayer::Static);
    const ge::physics::RayHit hit =
        m_physics->rayCast(glm::dvec3(origin), direction, range, filter);
    const float distance = hit.hit ? hit.fraction * range : range;
    // Start the tracer a little ahead of the eye so it reads as leaving the muzzle.
    const glm::vec3 from = origin + direction * std::min(1.0f, distance * 0.5f);
    m_tracers.push_back({from, origin + direction * distance, 0.0});
    if (local) {
        m_lastLocalShot = m_time;
    } else {
        m_flashes.push_back({origin + direction * 0.6f, 0.0});
    }
    if (m_tracers.size() > 128) {
        m_tracers.erase(m_tracers.begin());
    }
}

void FpsView::update(double dt)
{
    m_time += dt;
    for (Tracer& t : m_tracers) {
        t.age += dt;
    }
    for (Flash& f : m_flashes) {
        f.age += dt;
    }
    std::erase_if(m_tracers, [](const Tracer& t) { return t.age > 0.07; });
    std::erase_if(m_flashes, [](const Flash& f) { return f.age > 0.05; });
}

void FpsView::addBox(const glm::vec3& centre, const glm::quat& rotation, const glm::vec3& size,
                     const std::shared_ptr<ge::render::Material>& m, bool shadows)
{
    const glm::mat4 rs = glm::mat4_cast(rotation) * glm::scale(glm::mat4(1.0f), size);
    m_world.addObject(m_cube, {m}, rs, glm::dvec3(centre), shadows);
}

void FpsView::addCapsule(const ge::gameplay::HitCapsule& c,
                         const std::shared_ptr<ge::render::Material>& m)
{
    const glm::vec3 axis = c.b - c.a;
    const float length = glm::length(axis);
    const glm::vec3 centre = (c.a + c.b) * 0.5f;
    if (length < 1.0e-4f) {
        const glm::mat4 rs = glm::scale(glm::mat4(1.0f), glm::vec3(c.radius * 2.0f));
        m_world.addObject(m_sphere, {m}, rs, glm::dvec3(centre), true);
        return;
    }
    const glm::quat q = fromTo(glm::vec3(0.0f, 1.0f, 0.0f), axis / length);
    addBox(centre, q, {c.radius * 2.0f, length + c.radius * 2.0f, c.radius * 2.0f}, m);
}

void FpsView::addViewModel(const CameraState& camera)
{
    if (camera.weapon == ge::gameplay::WeaponId::None) {
        return;
    }
    const glm::quat q = lookRotation(camera.yaw, camera.pitch);
    const glm::vec3 right = q * glm::vec3(1, 0, 0);
    const glm::vec3 up = q * glm::vec3(0, 1, 0);
    const glm::vec3 forward = q * glm::vec3(0, 0, -1);
    // Recoil kicks the weapon back and up; it recovers with the aim punch.
    const float kick = std::min(camera.recoil * 6.0f, 0.06f);
    const glm::vec3 base =
        camera.eye + right * 0.21f - up * (0.21f - kick * 0.5f) + forward * (0.58f - kick);
    const bool longGun = camera.weapon != ge::gameplay::WeaponId::Pistol;
    const float length = longGun ? 0.62f : 0.18f;
    addBox(base + forward * (length * 0.5f - 0.1f), q, {0.035f, 0.05f, length}, m_weaponMat, false);
    addBox(base - up * 0.055f, q * glm::angleAxis(0.3f, glm::vec3(1, 0, 0)), {0.03f, 0.08f, 0.04f},
           m_weaponMat, false);
    addBox(base - up * 0.08f - forward * 0.02f + right * 0.005f, q, {0.05f, 0.045f, 0.07f}, m_skin,
           false);
    if (m_time - m_lastLocalShot < 0.04) {
        const glm::vec3 muzzle = base + forward * (length - 0.08f);
        addBox(muzzle, q, {0.07f, 0.07f, 0.10f}, m_flashMat, false);
        ge::render::ExtractedLocalLight light;
        light.type = ge::LightType::Point;
        light.cameraRelativePos = glm::vec3(glm::dvec3(muzzle) - m_world.camera.worldPosition);
        light.color = {1.0f, 0.8f, 0.45f};
        light.intensity = 25.0f;
        light.range = 6.0f;
        m_world.localLights.push_back(light);
    }
}

void FpsView::inferRemoteShots(const std::vector<PawnView>& pawns)
{
    for (const PawnView& p : pawns) {
        auto [it, inserted] = m_lastShots.try_emplace(p.id, p.shots);
        if (inserted || p.self) {
            it->second = p.shots;
            continue;
        }
        const std::uint32_t fired = p.shots - it->second;
        it->second = p.shots;
        if (!p.alive || fired == 0 || fired > 8) {
            continue;
        }
        const glm::vec3 dir = forwardOf(p.pose.yaw, p.pose.pitch);
        for (std::uint32_t i = 0; i < std::min(fired, 2u); ++i) {
            shot(p.eye, dir, ge::gameplay::fpsWeapon(p.weapon).desc.range, false);
        }
    }
}

void FpsView::render(const std::vector<PawnView>& pawns, const CameraState& camera,
                     std::optional<glm::vec3> bomb, double t)
{
    if (!m_scene) {
        return;
    }
    m_assets->processMainThreadQueue();
    m_binder->update(*m_scene);
    inferRemoteShots(pawns);

    ge::Camera& cam = m_scene->camera();
    const std::uint32_t rw = m_renderWidth != 0 ? m_renderWidth : m_width;
    const std::uint32_t rh = m_renderHeight != 0 ? m_renderHeight : m_height;
    cam.setViewportSize(rw, rh);
    const float aspect = static_cast<float>(rw) / static_cast<float>(std::max(rh, 1u));
    // Horizontal field of view, as shooters specify it.
    cam.fovRadians = 2.0f * std::atan(std::tan(glm::radians(camera.fovDegrees) * 0.5f) / aspect);
    cam.nearPlane = 0.05f;
    cam.farPlane = 300.0f;
    cam.setPosition(glm::dvec3(camera.eye));
    cam.setTarget(glm::dvec3(camera.eye + forwardOf(camera.yaw, camera.pitch)));
    cam.setUp(glm::dvec3(0.0, 1.0, 0.0));
    m_scene->updateTransforms();
    m_extractor.extract(*m_scene, m_world);

    for (const PawnView& p : pawns) {
        // Whoever the camera is looking out of is not drawn (the local player,
        // a followed player in spectator or replay mode).
        if (!p.alive || (camera.firstPerson && camera.viewer == p.id)) {
            continue;
        }
        const ge::gameplay::HumanoidPose pose = ge::gameplay::poseHumanoid(p.pose);
        const auto& team = p.team == ge::gameplay::kAttackers ? m_attackers : m_defenders;
        for (std::size_t i = 0; i < pose.hitboxes.size(); ++i) {
            addCapsule(pose.hitboxes[i], i == 0 ? m_skin : team);
        }
        // The weapon in the right hand, pointing along the aim.
        const glm::quat q = lookRotation(p.pose.yaw, p.pose.pitch);
        const glm::vec3 hand = pose.hitboxes[6].b;
        addBox(hand + q * glm::vec3(0.0f, 0.0f, -0.18f), q, {0.05f, 0.07f, 0.5f}, m_weaponMat);
    }
    if (camera.firstPerson) {
        addViewModel(camera);
    }
    for (const Tracer& tr : m_tracers) {
        const glm::vec3 d = tr.to - tr.from;
        const float len = glm::length(d);
        if (len < 0.05f) {
            continue;
        }
        // A short bright streak travelling along the path.
        const float head = static_cast<float>(std::min(tr.age / 0.07, 1.0));
        const float streak = std::min(len, 3.0f);
        const glm::vec3 dir = d / len;
        const glm::vec3 centre = tr.from + dir * ((len - streak) * head + streak * 0.5f);
        const glm::quat q = fromTo(glm::vec3(0, 0, 1), dir);
        addBox(centre, q, {0.012f, 0.012f, streak}, m_tracerMat, false);
    }
    for (const Flash& f : m_flashes) {
        addBox(f.position, glm::quat(1, 0, 0, 0), glm::vec3(0.12f), m_flashMat, false);
        ge::render::ExtractedLocalLight light;
        light.type = ge::LightType::Point;
        light.cameraRelativePos = glm::vec3(glm::dvec3(f.position) - m_world.camera.worldPosition);
        light.color = {1.0f, 0.8f, 0.45f};
        light.intensity = 20.0f;
        light.range = 5.0f;
        m_world.localLights.push_back(light);
    }
    if (bomb) {
        addBox(*bomb + glm::vec3(0.0f, 0.1f, 0.0f), glm::quat(1, 0, 0, 0), {0.35f, 0.2f, 0.25f},
               m_bombMat);
        if (std::fmod(t, 1.0) < 0.15) {
            ge::render::ExtractedLocalLight light;
            light.type = ge::LightType::Point;
            light.cameraRelativePos =
                glm::vec3(glm::dvec3(*bomb + glm::vec3(0, 0.4f, 0)) - m_world.camera.worldPosition);
            light.color = {1.0f, 0.1f, 0.05f};
            light.intensity = 15.0f;
            light.range = 4.0f;
            m_world.localLights.push_back(light);
        }
    }
    m_renderer->debugDraw().clear();
    if (m_target) {
        m_renderer->renderFrame(m_world, m_target.get());
        m_device.immediateCommandList().blitFramebuffer(m_target.get(), nullptr, m_renderWidth,
                                                        m_renderHeight, m_width, m_height, true,
                                                        false, ge::rhi::FilterMode::Linear);
    } else {
        m_renderer->renderFrame(m_world, nullptr);
    }
}

} // namespace capstone
