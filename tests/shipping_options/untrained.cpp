// Built with the same profile flags as profile_probe but never run while
// training, like engine code the training programs do not link (the Lua
// sandbox is only in geserver). Its missing profile must not fail the build.
#include <cstdio>
int main()
{
    std::puts("never trained");
    return 0;
}
