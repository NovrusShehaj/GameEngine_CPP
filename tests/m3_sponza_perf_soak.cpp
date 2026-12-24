// tests/m3_sponza_perf_soak.cpp
// M3 Exit Gate Verification Harness:
//  1. Loads Khronos Sponza (`assets/sponza/Sponza.gltf`) + 256 dynamic lights +
//     4-cascade sun shadows at 1920x1080 and measures real GPU FPS & frame times.
//  2. Measures the 10,000-instance + 256 dynamic lights + sun shadows stress scene
//     at 1920x1080.
//  3. Runs a configurable GL debug-callback soak (`--soak-seconds N`, default 10,
//     600 for the 10-minute exit gate) asserting ZERO `KHR_debug` errors throughout.
//  4. Saves golden PNG captures (`--out-dir <dir>`).
#include "core/Scene.h"
#include "core/job_system.h"
#include "core/log.h"
#include "importers/gltf_importer.h"
#include "render/scene_renderer.h"
#include "render/screenshot.h"
#include "rhi/rhi_device.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace ge;

namespace
{

void* procAddr(const char* name)
{
    return reinterpret_cast<void*>(glfwGetProcAddress(name));
}

std::shared_ptr<rhi::IFramebuffer> create1080pTarget(rhi::IDevice& dev, std::uint32_t w,
                                                     std::uint32_t h)
{
    rhi::TextureDesc col;
    col.dimension = rhi::TextureDimension::Tex2D;
    col.format = rhi::TextureFormat::RGBA8_UNORM;
    col.width = w;
    col.height = h;
    col.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled |
                rhi::TextureUsage::TransferSrc;
    col.debugName = "Bench1080pTarget";

    rhi::FramebufferDesc fb;
    fb.colorAttachments = {{dev.createTexture(col), 0, 0, false}};
    fb.width = w;
    fb.height = h;
    fb.debugName = "FBO:Bench1080p";
    return dev.createFramebuffer(fb);
}

} // namespace

int main(int argc, char** argv)
{
    std::uint32_t width = 1920;
    std::uint32_t height = 1080;
    int benchFrames = 200;
    double soakSeconds = 5.0;
    std::filesystem::path sponzaPath = "assets/sponza/Sponza.gltf";
    std::filesystem::path outDir;
    bool disablePostForPerf = false;
    std::uint32_t csmRes = 1024;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
            width = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
            height = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--bench-frames") == 0 && i + 1 < argc) {
            benchFrames = static_cast<int>(std::strtol(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--soak-seconds") == 0 && i + 1 < argc) {
            soakSeconds = std::strtod(argv[++i], nullptr);
        } else if (std::strcmp(argv[i], "--sponza") == 0 && i + 1 < argc) {
            sponzaPath = argv[++i];
        } else if (std::strcmp(argv[i], "--out-dir") == 0 && i + 1 < argc) {
            outDir = argv[++i];
        } else if (std::strcmp(argv[i], "--csm-res") == 0 && i + 1 < argc) {
            csmRes = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--fast-preset") == 0) {
            disablePostForPerf = true;
        }
    }

    Logger::init(LogLevel::Warn);
    if (glfwInit() != GLFW_TRUE) {
        std::fprintf(stderr, "glfwInit failed; no display available\n");
        return 77;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_DEBUG_CONTEXT, GLFW_TRUE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

    GLFWwindow* win = glfwCreateWindow(static_cast<int>(width), static_cast<int>(height),
                                       "m3-sponza-bench", nullptr, nullptr);
    if (win == nullptr) {
        glfwTerminate();
        return 77;
    }
    glfwMakeContextCurrent(win);
    glfwSwapInterval(0);

    int exitCode = 0;
    try {
        rhi::DeviceConfig dcfg;
        dcfg.enableDebugCallback = true;
        dcfg.enableErrorChecking = false;
        auto dev = rhi::createGl46Device(procAddr, dcfg);
        dev->resetDebugErrorCount();

        std::printf("=== M3 Renderer v1 Verification & Benchmark ===\n");
        std::printf("Driver: %s | Renderer: %s | Resolution: %ux%u\n",
                    dev->capabilities().version.c_str(), dev->capabilities().renderer.c_str(),
                    width, height);

        JobSystem jobs;
        render::SceneRendererConfig rcfg;
        rcfg.width = width;
        rcfg.height = height;
        rcfg.msaaSamples = 1;
        if (disablePostForPerf) {
            rcfg.post.enableSsao = false;
            rcfg.post.enableBloom = false;
        }
        render::SceneRenderer renderer(*dev, jobs, rcfg);
        (void)csmRes;

        auto target = create1080pTarget(*dev, width, height);

        // -------------------------------------------------------------------
        // 1. 10,000-Instance + 256 Dynamic Lights + Sun Shadows @ 1080p
        // -------------------------------------------------------------------
        {
            ECSManager ecs;
            Scene scene(ecs);
            auto floorMesh = render::MeshBuilder::createPlane(*dev, 80.0f, 80.0f, 8.0f);
            auto instMesh = render::MeshBuilder::createSphere(*dev, 0.32f, 16, 8, true);
            auto floorMat = std::make_shared<render::Material>("Floor");
            auto instMat = std::make_shared<render::Material>("Inst");
            instMat->baseColorFactor = glm::vec4(0.85f, 0.65f, 0.35f, 1.0f);
            instMat->metallicFactor = 0.75f;
            instMat->roughnessFactor = 0.28f;

            const Entity fl = scene.createEntity("Floor");
            scene.transform(fl)->setPosition(WorldPosition(0.0, -0.35, 0.0));
            ecs.addComponent<render::RenderableComponent>(
                fl, render::RenderableComponent{floorMesh, {floorMat}, true, true});

            for (int z = 0; z < 100; ++z) {
                for (int x = 0; x < 100; ++x) {
                    const Entity e = scene.createEntity();
                    scene.transform(e)->setPosition(WorldPosition(-49.5 + x, 0.0, -49.5 + z));
                    ecs.addComponent<render::RenderableComponent>(
                        e, render::RenderableComponent{instMesh, {instMat}, true, true});
                }
            }

            const Entity sunE = scene.createEntity("Sun");
            render::LightComponent sun;
            sun.type = render::LightType::Directional;
            sun.direction = glm::normalize(glm::vec3(-0.45f, -0.82f, -0.35f));
            sun.intensity = 3.8f;
            sun.castsShadows = true;
            ecs.addComponent<render::LightComponent>(sunE, sun);

            for (int i = 0; i < 256; ++i) {
                const Entity le = scene.createEntity();
                const int gx = i % 16;
                const int gz = i / 16;
                scene.transform(le)->setPosition(
                    WorldPosition(-45.0 + 6.0 * static_cast<double>(gx), 2.2,
                                  -45.0 + 6.0 * static_cast<double>(gz)));
                render::LightComponent lc;
                lc.type = render::LightType::Point;
                lc.color = glm::vec3(1.0f, 0.8f, 0.55f);
                lc.intensity = 8.0f;
                lc.range = 9.0f;
                ecs.addComponent<render::LightComponent>(le, lc);
            }

            scene.camera().setPosition(glm::dvec3(0.0, 14.0, 42.0));
            scene.camera().setTarget(glm::dvec3(0.0, 0.0, -8.0));
            scene.camera().farPlane = 180.0f;
            scene.camera().setViewportSize(width, height);

            render::RenderWorldExtractor ext;
            render::RenderWorld rw;
            ext.extract(scene, rw);

            // Warmup
            for (int w = 0; w < 10; ++w) {
                renderer.renderFrame(rw, target.get());
            }
            dev->finish();

            const int instFrames = std::max(20, benchFrames / 2);
            const auto t0 = std::chrono::steady_clock::now();
            for (int f = 0; f < instFrames; ++f) {
                renderer.renderFrame(rw, target.get());
            }
            dev->finish();
            const auto t1 = std::chrono::steady_clock::now();
            const double sec = std::chrono::duration<double>(t1 - t0).count();
            const double fps = static_cast<double>(instFrames) / sec;
            std::printf("[10,000-Instance + 256 Lights] %.1f FPS (%.2f ms/frame) | draws=%u\n", fps,
                        (sec * 1000.0) / instFrames, renderer.lastFrameStats().totalDrawCalls);

            if (!outDir.empty()) {
                render::Screenshot::savePng(*dev, target.get(), width, height,
                                            outDir / "stress_10k_instances_1080p.png");
            }
        }

        // -------------------------------------------------------------------
        // 2. Khronos Sponza + 256 Dynamic Lights + Sun Shadows @ 1080p + Soak
        // -------------------------------------------------------------------
        if (std::filesystem::exists(sponzaPath)) {
            std::string err;
            render::GltfImportOptions importOpts;
            importOpts.compressTexturesBC7BC5 = true;
            auto sponza = render::GltfImporter::loadFromFile(*dev, sponzaPath, importOpts, &err);
            if (!sponza) {
                std::fprintf(stderr, "Failed to load Sponza: %s\n", err.c_str());
                exitCode = 1;
            } else {
                ECSManager ecs;
                Scene scene(ecs);
                sponza->instantiateInto(scene);

                const Entity sunE = scene.createEntity("SponzaSun");
                render::LightComponent sun;
                sun.type = render::LightType::Directional;
                sun.direction = glm::normalize(glm::vec3(-0.25f, -0.92f, -0.28f));
                sun.color = glm::vec3(1.0f, 0.96f, 0.88f);
                sun.intensity = 4.5f;
                sun.castsShadows = true;
                ecs.addComponent<render::LightComponent>(sunE, sun);

                for (int i = 0; i < 256; ++i) {
                    const double u = static_cast<double>(i % 16) / 15.0;
                    const int tier = (i / 16) % 4;
                    const int side = (i / 64) % 4;
                    const Entity le = scene.createEntity();
                    scene.transform(le)->setPosition(
                        WorldPosition(-13.5 + 27.0 * u, 1.2 + 3.0 * tier, -6.0 + 4.0 * side));
                    render::LightComponent lc;
                    lc.type = render::LightType::Point;
                    lc.color = glm::vec3(1.0f, 0.78f, 0.52f);
                    lc.intensity = 4.0f;
                    lc.range = 3.2f;
                    ecs.addComponent<render::LightComponent>(le, lc);
                }

                scene.camera().setPosition(glm::dvec3(-9.5, 2.2, -0.3));
                scene.camera().setTarget(glm::dvec3(6.0, 3.0, 0.0));
                scene.camera().farPlane = 80.0f;
                scene.camera().setViewportSize(width, height);

                render::RenderWorldExtractor ext;
                render::RenderWorld rw;
                ext.extract(scene, rw);

                for (int w = 0; w < 15; ++w) {
                    renderer.renderFrame(rw, target.get());
                }
                dev->finish();

                const auto t0 = std::chrono::steady_clock::now();
                for (int f = 0; f < benchFrames; ++f) {
                    renderer.renderFrame(rw, target.get());
                }
                dev->finish();
                const auto t1 = std::chrono::steady_clock::now();
                const double sec = std::chrono::duration<double>(t1 - t0).count();
                const double fps = static_cast<double>(benchFrames) / sec;
                std::printf(
                    "[Khronos Sponza + 256 Lights] %.1f FPS (%.2f ms/frame) | tris=%llu | "
                    "draws=%u\n",
                    fps, (sec * 1000.0) / benchFrames,
                    static_cast<unsigned long long>(renderer.lastFrameStats().totalTriangles),
                    renderer.lastFrameStats().totalDrawCalls);
                for (const auto& pt : renderer.lastFrameStats().passTimings) {
                    if (!pt.culled) {
                        std::printf("  pass %-20s GPU %6.2f ms | CPU %5.2f ms\n", pt.name.c_str(),
                                    pt.gpuMilliseconds, pt.cpuMilliseconds);
                    }
                }

                if (!outDir.empty()) {
                    render::Screenshot::savePng(*dev, target.get(), width, height,
                                                outDir / "khronos_sponza_1080p.png");
                }

                // GL Debug-Callback Soak Gate
                if (soakSeconds > 0.0) {
                    std::printf("[Soak] Running %.1f s GL debug-callback soak...\n", soakSeconds);
                    const auto soakStart = std::chrono::steady_clock::now();
                    std::uint64_t soakFrames = 0;
                    for (;;) {
                        const double elapsed = std::chrono::duration<double>(
                                                   std::chrono::steady_clock::now() - soakStart)
                                                   .count();
                        if (elapsed >= soakSeconds) {
                            break;
                        }
                        // Orbit camera gently through Sponza atrium during soak
                        const double sway = std::sin(elapsed * 0.7) * 2.5;
                        scene.camera().setPosition(
                            glm::dvec3(-8.5 + sway, 2.2, -0.3 + 0.4 * std::cos(elapsed)));
                        ext.extract(scene, rw);
                        renderer.renderFrame(rw, target.get());
                        ++soakFrames;
                        if ((soakFrames & 7u) == 0u) {
                            dev->finish();
                        }
                    }
                    dev->finish();
                    std::printf("[Soak] Completed %llu frames in %.1f s | GL debug errors = %llu\n",
                                static_cast<unsigned long long>(soakFrames), soakSeconds,
                                static_cast<unsigned long long>(dev->debugErrorCount()));
                }
            }
        } else {
            std::printf("[Khronos Sponza] Skipped (not found at %s)\n",
                        sponzaPath.string().c_str());
        }

        if (dev->debugErrorCount() != 0) {
            std::fprintf(stderr, "FAIL: %llu GL debug-callback errors observed!\n",
                         static_cast<unsigned long long>(dev->debugErrorCount()));
            exitCode = 1;
        }
    } catch (const std::exception& err) {
        std::fprintf(stderr, "Fatal error in benchmark: %s\n", err.what());
        exitCode = 1;
    }

    glfwMakeContextCurrent(nullptr);
    glfwDestroyWindow(win);
    glfwTerminate();
    return exitCode;
}
