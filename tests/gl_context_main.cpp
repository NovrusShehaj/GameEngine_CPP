// tests/gl_context_main.cpp
#include "gl_context_support.h"

#include <cstdio>

int main()
{
    if (!ge_test::createContext()) {
        std::fprintf(stderr,
                     "[gl] no display or OpenGL 4.6 Core context available; skipping (exit 77)\n");
        return 77;
    }

    const int result = ge_test::runAll();
    ge_test::destroyContext();
    return result;
}
