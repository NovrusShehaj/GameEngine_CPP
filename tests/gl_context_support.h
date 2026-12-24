// tests/gl_context_support.h
// Test-only support for the real-context suite (M1-14).
//
// Lives in tests/, not the engine: the engine's public surface must not grow a
// "help me write a test" API. It creates a hidden window with a real GL
// context, loads the engine's GL entry points through it, and tears both down.
#pragma once

#include <cstdint>

namespace ge_test
{

// Creates a window library session and a hidden window with a GL context.
// Returns false when no display is available (no X11/Wayland connection), in
// which case the caller should skip rather than fail.
bool createContext();

// Releases the window and the session. Safe to call when createContext() failed.
void destroyContext();

// True once createContext() succeeded.
bool hasContext();

// Runs every registered test case; returns 0 on success.
int runAll();

// Width/height of the offscreen target used by golden-image tests.
std::uint32_t targetWidth();
std::uint32_t targetHeight();

} // namespace ge_test

// The framework macros (TEST_CASE/CHECK) must be visible to test sources that
// include this header.
#include "testing_framework.h"
