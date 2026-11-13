// tests/test_main.cpp
// Single main() for the whole test suite (PR-16).
#include "testing_framework.h"

int main()
{
    return testfw::runAll();
}
