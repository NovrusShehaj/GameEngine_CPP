// tests/gl_context_main.cpp
// Entry point for the real-context test binary (M1-14).
//
// Creates a window library session and a hidden window with a real GL context,
// then runs the suite. When no display is reachable the binary exits with
// code 77 so CTest records SKIPPED instead of a false pass: rule 3 of the plan
// forbids silently-skipped steps.
#include "core/input.h"
#include "gl_context_support.h"
#include "graphics/gl_loader.h"

#include <cstdio>
#include <exception>

int main()
{
    if (!ge_test::createContext()) {
        std::fprintf(stderr, "[gl] no display or GL context available; skipping "
                             "(exit 77)\n");
        return 77;
    }

    const int result = ge_test::runAll();

    ge_test::destroyContext();
    return result;
}
