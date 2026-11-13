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

int runAll();

std::uint32_t targetWidth();
std::uint32_t targetHeight();

} // namespace ge_test

#include "testing_framework.h"
