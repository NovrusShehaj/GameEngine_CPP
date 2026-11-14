// games/capstone_fps/client/fps_view.h
// The Capstone A world view: the cooked map through the M4 AssetSystem and
// SceneAssetBinder, players as their animated hitbox capsules, the first-person
// weapon, tracers, muzzle flashes and the bomb, all drawn by the M3
// SceneRenderer.
#pragma once

#include "common/content.h"
#include "core/job_system.h"
#include "gameplay/fps_pawn.h"
#include "gameplay/humanoid.h"
#include "render/render_world.h"
#include "render/scene_renderer.h"
#include "ui/shipping_settings.h"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ge::assets
{
class AssetSystem;
}
namespace ge::render
{
class SceneAssetBinder;
}
namespace ge::physics
{
class PhysicsWorld;
}

namespace capstone
{

using Quality = ge::ui::ShippingQuality;

struct PawnView {
    std::uint32_t id = 0;
    std::uint8_t team = 0;
    bool alive = false;
    bool self = false; // drawn from the inside: no body, a weapon instead
    ge::gameplay::HumanoidPoseInput pose;
    ge::gameplay::WeaponId weapon = ge::gameplay::WeaponId::None;
    std::uint32_t shots = 0;
    glm::vec3 eye{0.0f};
    int health = -1;
    bool bot = false;
};

struct CameraState {
    glm::vec3 eye{0.0f, 2.0f, 0.0f};
    float yaw = 0.0f;
    float pitch = 0.0f;
    float fovDegrees = 90.0f;
    bool firstPerson = false;
    ge::gameplay::WeaponId weapon = ge::gameplay::WeaponId::None;
    float recoil = 0.0f;
    std::uint32_t viewer = 0; // whose eyes these are (0: free camera)
};

class FpsView
{
public:
    FpsView(ge::rhi::IDevice& device, ge::JobSystem& jobs, Content& content, Quality quality,
            std::uint32_t width, std::uint32_t height);
    ~FpsView();
    FpsView(const FpsView&) = delete;
    FpsView& operator=(const FpsView&) = delete;
    FpsView(FpsView&&) = delete;
    FpsView& operator=(FpsView&&) = delete;

    bool loadMap(const std::string& path, std::string* error);
    const ge::gameplay::MapData* map() const noexcept
    {
        return m_map.get();
    }
    const ge::physics::PhysicsWorld* physics() const noexcept
    {
        return m_physics.get();
    }
    void setReduceFlashes(bool value) noexcept
    {
        m_reduceFlashes = value;
    }
    void resize(std::uint32_t width, std::uint32_t height);
    // Render the 3D scene at a fixed resolution (into an offscreen target that
    // is scaled onto the window), independent of the window's size. A 1080p
    // measurement then means exactly 1920x1080 of 3D work on any monitor.
    void setRenderSize(std::uint32_t width, std::uint32_t height);

    // A shot this client fired (its own prediction) or one inferred from a
    // remote pawn's shot counter: a tracer to the first wall and a flash.
    void shot(const glm::vec3& origin, const glm::vec3& direction, float range, bool local);
    void update(double dt);
    void render(const std::vector<PawnView>& pawns, const CameraState& camera,
                std::optional<glm::vec3> bomb, double t);

    ge::render::SceneRenderer& renderer() noexcept
    {
        return *m_renderer;
    }
    std::size_t pendingAssets() const;

private:
    void addCapsule(const ge::gameplay::HitCapsule& c,
                    const std::shared_ptr<ge::render::Material>& m);
    void addBox(const glm::vec3& centre, const glm::quat& rotation, const glm::vec3& size,
                const std::shared_ptr<ge::render::Material>& m, bool shadows = true);
    void addViewModel(const CameraState& camera);
    void inferRemoteShots(const std::vector<PawnView>& pawns);

    ge::rhi::IDevice& m_device;
    Content& m_content;
    std::unique_ptr<ge::assets::AssetSystem> m_assets;
    std::unique_ptr<ge::render::SceneRenderer> m_renderer;
    std::unique_ptr<ge::ECSManager> m_ecs;
    std::unique_ptr<ge::Scene> m_scene;
    std::unique_ptr<ge::render::SceneAssetBinder> m_binder;
    ge::render::RenderWorldExtractor m_extractor;
    ge::render::RenderWorld m_world;
    std::shared_ptr<const ge::gameplay::MapData> m_map;
    std::unique_ptr<ge::physics::PhysicsWorld> m_physics;

    std::shared_ptr<ge::render::Mesh> m_cube;
    std::shared_ptr<ge::render::Mesh> m_sphere;
    std::shared_ptr<ge::render::Material> m_attackers, m_defenders, m_dead, m_weaponMat, m_flashMat,
        m_tracerMat, m_bombMat, m_skin;

    struct Tracer {
        glm::vec3 from;
        glm::vec3 to;
        double age = 0.0;
    };
    struct Flash {
        glm::vec3 position;
        double age = 0.0;
    };
    std::vector<Tracer> m_tracers;
    std::vector<Flash> m_flashes;
    std::map<std::uint32_t, std::uint32_t> m_lastShots;
    double m_lastLocalShot = -1.0;
    double m_time = 0.0;
    bool m_reduceFlashes = false;
    std::uint32_t m_width;
    std::uint32_t m_height;
    std::uint32_t m_renderWidth = 0; // 0: render at the window size
    std::uint32_t m_renderHeight = 0;
    std::shared_ptr<ge::rhi::IFramebuffer> m_target;
};

} // namespace capstone
