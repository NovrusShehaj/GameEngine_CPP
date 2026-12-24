#include <cstdlib>
int main(int argc, char** argv)
{
    const int value = argc > 1 ? std::atoi(argv[1]) : 0;
#ifdef GE_PROBE_STALE
    // Changes the control flow after training, so the profile is stale.
    volatile int steps = 0;
    for (int i = 0; i < value; ++i)
        if (i % 3 == 0)
            steps = steps + 1;
#endif
    volatile int result = value > 0 ? value * 2 : value - 1;
    return result == (value > 0 ? value * 2 : value - 1) ? 0 : 1;
}
