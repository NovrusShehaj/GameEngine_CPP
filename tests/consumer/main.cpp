// tests/consumer/main.cpp (PR-01/PR-14)
// Two-translation-unit client proving the public API links from outside the
// engine target with no hand-added include paths.
#include "consumer.hpp"

#include <cstdio>

int main()
{
    const std::size_t alive = consumer_demo::createAndCountEntities();
    std::printf("consumer demo: %zu live entities\n", alive);
    return alive == 3 ? 0 : 1;
}
