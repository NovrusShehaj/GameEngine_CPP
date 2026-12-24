// tests/gl_context_support.h
// Test-only support for the real OpenGL 4.6 Core RHI context suite (M1-14, M3-01, M3-10).
#pragma once

#include "rhi/rhi_device.h"

#include <cstdint>

namespace ge_test
{

bool createContext();
void destroyContext();
bool hasContext();
ge::rhi::IDevice& device();
// The context's GL loader, for a test that needs a second device (and so a
// second, fresh RHI state cache) on the same context.
ge::rhi::ProcAddressFn procAddress();

int runAll();

std::uint32_t targetWidth();
std::uint32_t targetHeight();

} // namespace ge_test

#include "testing_framework.h"
