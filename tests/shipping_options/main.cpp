#include <cstdlib>
int main(int argc, char** argv)
{
    const int value = argc > 1 ? std::atoi(argv[1]) : 0;
    volatile int result = value > 0 ? value * 2 : value - 1;
    return result == (value > 0 ? value * 2 : value - 1) ? 0 : 1;
}
