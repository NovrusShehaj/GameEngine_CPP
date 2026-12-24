// tests/gl_error_tests.cpp (M1-09, M1-11, M3-01)
#include "core/log.h"
#include "rhi/rhi_device.h"
#include "testing_framework.h"

#include <stdexcept>

using namespace ge;

namespace
{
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

TEST_CASE("error checking is off by default and reports when enabled (M1-09, M3-01)")
{
    auto device = rhi::createMockDevice();
    CHECK(!device->errorCheckingEnabled());

    device->setErrorChecking(true);
    CHECK(device->errorCheckingEnabled());
    device->setErrorChecking(false);
}

TEST_CASE("an invalid backend API call is reported and counted when checking is enabled")
{
    auto device = rhi::createMockDevice();
    LogProbe probe;

    device->setErrorChecking(true);
    device->resetDebugErrorCount();

    device->injectInvalidApiCallForTesting();

    CHECK(device->debugErrorCount() == 1);
    CHECK(probe.newErrors() >= 1);

    device->setErrorChecking(false);
}

TEST_CASE("a clean RHI pass reports zero debug errors")
{
    auto device = rhi::createMockDevice();
    LogProbe probe;

    device->setErrorChecking(true);
    device->resetDebugErrorCount();

    rhi::RenderPassClearDesc rp;
    rp.width = 64;
    rp.height = 64;
    rp.clearColor = glm::vec4(0.1f, 0.2f, 0.3f, 1.0f);
    device->immediateCommandList().beginRenderPass(rp);
    device->immediateCommandList().endRenderPass();

    CHECK(device->debugErrorCount() == 0);
    CHECK(probe.newErrors() == 0);
}

TEST_CASE("a failed GL46 load throws deterministically, never silently continuing (M1-11, M3-01)")
{
    bool threw = false;
    try {
        (void)rhi::createGl46Device(nullptr);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}
