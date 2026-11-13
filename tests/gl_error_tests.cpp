// tests/gl_error_tests.cpp
// M1-09: runtime GL errors must be reported, not silently left for a later
// unrelated call to trip over.
#include "core/log.h"
#include "graphics/gl_enums.h"
#include "graphics/gl_loader.h"
#include "graphics/renderer.h"
#include "mock_gl.h"
#include "testing_framework.h"

using namespace ge;

namespace
{
// Counts how many error lines the logger emitted while a scope was active.
struct LogProbe {
    std::uint64_t errorsBefore = 0;
    LogProbe()
    {
        Logger::init(LogLevel::Info);
        Logger::resetCounters();
        errorsBefore = Logger::errorCount();
    }
    std::uint64_t newErrors() const
    {
        return Logger::errorCount() - errorsBefore;
    }
};
} // namespace

TEST_CASE("error checking is off by default and reports when enabled (M1-09)")
{
    mockgl::install();
    CHECK(!gl::errorCheckingEnabled());

    gl::setErrorChecking(true);
    CHECK(gl::errorCheckingEnabled());
    gl::setErrorChecking(false);
}

TEST_CASE("a GL error after a call is reported and counted (M1-09)")
{
    mockgl::install();
    LogProbe probe;

    gl::setErrorChecking(true);
    gl::resetErrorCount();
    mockgl::pendingError() = 0x0500; // GL_INVALID_ENUM

    RenderCommand::clear(); // must query the error afterwards

    CHECK(gl::errorCount() == 1);
    CHECK(probe.newErrors() >= 1);

    gl::setErrorChecking(false);
}

TEST_CASE("a clean call reports no error (M1-09)")
{
    mockgl::install();
    LogProbe probe;

    gl::setErrorChecking(true);
    gl::resetErrorCount();
    mockgl::pendingError() = 0;

    RenderCommand::setClearColor(glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
    CHECK(gl::errorCount() == 0);
    CHECK(probe.newErrors() == 0);

    gl::setErrorChecking(false);
}

TEST_CASE("unloadGL clears the loaded state (M1-03 lifecycle)")
{
    mockgl::install();
    CHECK(gl::isLoaded());
    gl::unloadGL();
    CHECK(!gl::isLoaded());
    // Load again so later tests in this binary are unaffected.
    mockgl::install();
}

// M1-11: initialization must treat a loader failure as fatal rather than
// logging and continuing, which is what the old Application did. This asserts
// the contract at the loader, where the decision is made.
TEST_CASE("a failed GL load reports false, not a silent continue (M1-11)")
{
    CHECK(!gl::loadGL(nullptr));
    mockgl::install(); // restore for later tests
}
