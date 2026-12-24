// tests/consumer/consumer.cpp
// Second translation unit: exercises the ECS public API and forces template
// instantiation from a non-engine TU (PR-05 V2 requirement).
#include "consumer.hpp"
#include "core/frame_clock.h"
#include "ecs/ECSManager.h"

namespace consumer_demo
{

std::size_t createAndCountEntities()
{
    ge::ECSManager ecs;
    for (int i = 0; i < 3; ++i) {
        (void)ecs.createEntity();
    }

    // Also instantiate a frame clock to prove core headers are consumable.
    ge::FrameClock clock;
    clock.beginFrame(0.0);
    clock.beginFrame(1.0 / 60.0);
    const auto step = clock.endFrame();
    return step.steps == 1 ? ecs.entityCount() : 0;
}

} // namespace consumer_demo
