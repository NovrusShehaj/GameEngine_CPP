// tools/geeditor/app/main.cpp (M4-05)
//
// The geeditor application: a windowed Dear ImGui shell over EditorContext.
//
// EditorUi owns the layout and all widget logic. This file owns only the process
// concerns: argument parsing, project opening, the Application subclass that
// ties the editor into the engine frame loop, and the exit codes CI relies on.
//
// Usage:
//   geeditor [--project <dir>] [--cache <dir>] [--open <doc>] [--script <file>]
//            [--frames <n>] [--headless]
//
// `--headless` never creates a window: it opens the project, cooks, optionally
// runs a script, and exits. That is the shape CI uses, because a hosted runner
// has no display.
#include "assets/asset_system.h"
#include "core/application.h"
#include "core/log.h"
#include "core/window.h"
#include "editor/editor_context.h"
#include "render/imgui_layer.h"
#include "render/shader_system.h"

#include "editor_ui.h" // app/ is an include dir of this target, not the editor/ namespace

#include <cstdio>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>

namespace
{

struct Options {
    std::filesystem::path projectRoot = ".";
    std::filesystem::path cacheRoot; // empty: <projectRoot>/.gecache
    std::filesystem::path script;    // empty: no automation
    std::filesystem::path open;      // document to open at startup
    long long frames = 0;            // > 0: quit after this many rendered frames
    bool headless = false;
    bool showHelp = false;
    std::string error;
};

Options parseArguments(int argc, char** argv)
{
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i] != nullptr ? argv[i] : "";
        const auto takeValue = [&](std::filesystem::path& target) {
            if (i + 1 >= argc) {
                options.error = "missing value for " + argument;
                return false;
            }
            target = argv[++i];
            return true;
        };

        if (argument == "--project") {
            if (!takeValue(options.projectRoot)) {
                return options;
            }
        } else if (argument == "--cache") {
            if (!takeValue(options.cacheRoot)) {
                return options;
            }
        } else if (argument == "--script") {
            if (!takeValue(options.script)) {
                return options;
            }
        } else if (argument == "--open") {
            if (!takeValue(options.open)) {
                return options;
            }
        } else if (argument == "--frames") {
            std::filesystem::path value;
            if (!takeValue(value)) {
                return options;
            }
            try {
                options.frames = std::stoll(value.string());
            } catch (const std::exception&) {
                options.error = "--frames needs a number";
                return options;
            }
        } else if (argument == "--headless") {
            options.headless = true;
        } else if (argument == "--help" || argument == "-h") {
            options.showHelp = true;
            return options;
        } else {
            options.error = "unknown argument: " + argument;
            return options;
        }
    }
    return options;
}

void printUsage()
{
    std::printf("geeditor - GameEngine editor (M4-05)\n\n"
                "  --project <dir>   project root scanned for source assets (default: .)\n"
                "  --cache <dir>     cook cache directory (default: <project>/.gecache)\n"
                "  --open <doc>      open a .level or .prefab document at startup\n"
                "  --script <file>   run an editor automation script (one line per frame);\n"
                "                    the editor exits when it ends (code 1 if a line failed)\n"
                "  --frames <n>      quit after n rendered frames (smoke tests)\n"
                "  --headless        no window; open, cook, run the script, exit\n"
                "  -h, --help        show this message\n");
}

// The windowed editor as an engine Application, so it gets the tested lifecycle
// (context creation, RHI device, job system, poll-before-update ordering) for
// free rather than reimplementing it.
class EditorApplication final : public ge::Application
{
public:
    EditorApplication(const Options& options, std::unique_ptr<ge::editor::EditorContext> context)
        : Application(makeConfig(options)), m_context(std::move(context)),
          m_frameLimit(options.frames)
    {
        // The ImGui pass only needs a shader system; the 3D view has its own
        // renderer inside EditorUi, sized to the viewport panel.
        m_shaders = std::make_unique<ge::render::ShaderSystem>(rhiDevice());

        ge::render::ImGuiLayerOptions imguiOptions;
        imguiOptions.docking = true;
        imguiOptions.keyboardNav = true;
        imguiOptions.iniFilename = (m_context->config().projectRoot / ".geeditor.ini").string();
        m_imgui = std::make_unique<ge::render::ImGuiLayer>(rhiDevice(), *m_shaders, &window(),
                                                           imguiOptions);

        m_assets = std::make_unique<ge::assets::AssetSystem>(rhiDevice(), &jobSystem());

        m_ui = std::make_unique<ge::editor::EditorUi>(*m_context, rhiDevice(), jobSystem(),
                                                      *m_imgui, *m_assets);

        if (!options.script.empty()) {
            m_ui->runScriptFile(options.script);
            m_exitAfterScript = true;
            GE_LOG_INFO("geeditor: running script " << options.script.string());
        }
    }

    // Teardown order: UI (viewport textures, renderer, binders), then the ImGui
    // layer, then shaders and assets. All of them must die while the RHI device
    // and its context are still alive, which they are: this body runs before
    // ~Application.
    ~EditorApplication() override
    {
        m_ui.reset();
        m_imgui.reset();
        m_shaders.reset();
        m_assets.reset();
    }

    EditorApplication(const EditorApplication&) = delete;
    EditorApplication& operator=(const EditorApplication&) = delete;
    EditorApplication(EditorApplication&&) = delete;
    EditorApplication& operator=(EditorApplication&&) = delete;

    bool scriptFailed() const noexcept
    {
        return m_ui != nullptr && m_ui->scriptFailed();
    }

    bool scriptFinished() const noexcept
    {
        return m_ui != nullptr && !m_ui->scriptRunning();
    }

protected:
    void update(double stepDelta) override
    {
        m_ui->update(stepDelta);
    }

    void render(double /*alpha*/) override
    {
        const std::uint32_t fbWidth = window().framebufferWidth();
        const std::uint32_t fbHeight = window().framebufferHeight();
        if (fbWidth == 0 || fbHeight == 0) {
            return;
        }

        // The 3D view renders into its own target first, then the ImGui pass
        // composites the panels over the window's default framebuffer.
        m_ui->renderViewport();
        m_imgui->beginFrame(window().width(), window().height(),
                            static_cast<float>(frameClock().fixedStep()));
        m_ui->drawFrame(static_cast<float>(frameClock().fixedStep()));
        m_imgui->endFrameAndRender(rhiDevice().immediateCommandList(), nullptr, fbWidth, fbHeight);

        if (m_ui->quitRequested()) {
            quit();
        }
        // Automation: once the script has run its last line, close the window so
        // a CI invocation terminates instead of waiting for a user.
        if (m_exitAfterScript && (scriptFinished() || scriptFailed())) {
            quit();
        }
        if (m_frameLimit > 0 && ++m_frames >= m_frameLimit) {
            quit();
        }
    }

    void onEvent(ge::Event& event) override
    {
        if (event.type() == ge::EventType::WindowClose) {
            quit();
        }
    }

private:
    static Config makeConfig(const Options& options)
    {
        Config config;
        config.title = "geeditor";
        config.width = 1600;
        config.height = 900;
        // Automation runs unthrottled. It needs no frame pacing, and with vsync
        // a compositor that is not presenting the window (another workspace)
        // may stall the swap; one unexplained 240 s timeout was seen locally.
        config.vsync = options.script.empty() && options.frames == 0;
        config.debugContext = true;
        return config;
    }

    std::unique_ptr<ge::editor::EditorContext> m_context;
    std::unique_ptr<ge::render::ShaderSystem> m_shaders;
    std::unique_ptr<ge::render::ImGuiLayer> m_imgui;
    std::unique_ptr<ge::assets::AssetSystem> m_assets;
    std::unique_ptr<ge::editor::EditorUi> m_ui;
    bool m_exitAfterScript = false;
    long long m_frameLimit = 0;
    long long m_frames = 0;
};

// Headless path: no window, no device. Cooks the project and optionally runs a
// script, which is exactly what the CI gate needs.
int runHeadless(const Options& options, ge::editor::EditorContext& context,
                const ge::cook::CookSummary& summary)
{
    std::printf("geeditor --headless: total=%zu cooked=%zu up-to-date=%zu errors=%zu\n",
                summary.totalAssets, summary.cookedAssets, summary.upToDateAssets,
                summary.errors.size());
    for (const std::string& error : summary.errors) {
        std::fprintf(stderr, "  cook error: %s\n", error.c_str());
    }

    if (!options.script.empty()) {
        ge::editor::EditorScript script(context);
        std::string log;
        const bool ok = script.runFile(options.script, log);
        std::printf("%s\n", log.c_str());
        if (!ok) {
            std::fprintf(stderr, "geeditor: automation script failed\n");
            return 1;
        }
    }
    return summary.success ? 0 : 1;
}

} // namespace

int main(int argc, char** argv)
{
    const Options options = parseArguments(argc, argv);
    if (!options.error.empty()) {
        std::fprintf(stderr, "geeditor: %s\n\n", options.error.c_str());
        printUsage();
        return 2;
    }
    if (options.showHelp) {
        printUsage();
        return 0;
    }

    ge::Logger::init(ge::LogLevel::Info);

    ge::editor::EditorConfig config;
    config.projectRoot = options.projectRoot;
    config.cacheRoot = options.cacheRoot;

    try {
        auto context = std::make_unique<ge::editor::EditorContext>(
            config, ge::scene::defaultComponentRegistry());

        std::string error;
        if (!context->openProject(&error)) {
            std::fprintf(stderr, "geeditor: cannot open project '%s': %s\n",
                         config.projectRoot.string().c_str(), error.c_str());
            return 1;
        }
        GE_LOG_INFO("geeditor: project opened at " << config.projectRoot.string());
        if (!options.open.empty() && !context->openDocument(options.open, &error)) {
            std::fprintf(stderr, "geeditor: cannot open '%s': %s\n", options.open.string().c_str(),
                         error.c_str());
            return 1;
        }

        // Both modes start from an up-to-date cook cache: the viewport and the
        // runtime load cooked data only (D-12).
        const ge::cook::CookSummary summary = context->cook(false);
        if (options.headless) {
            return runHeadless(options, *context, summary);
        }
        if (!summary.success) {
            for (const std::string& cookError : summary.errors) {
                GE_LOG_ERROR("geeditor: cook error: " << cookError);
            }
        }

        EditorApplication application(options, std::move(context));
        application.run();
        return application.scriptFailed() ? 1 : 0;
    } catch (const std::exception& error) {
        GE_LOG_ERROR("geeditor fatal: " << error.what());
        std::fprintf(stderr, "geeditor fatal: %s\n", error.what());
        return 1;
    }
}
