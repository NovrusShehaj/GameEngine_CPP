// tests/consumer/consumer.hpp
// Public-API surface exercised by the consumer test (PR-02 V2).
#pragma once

#include <cstddef>

namespace consumer_demo {
// Creates 3 entities in a fresh ECS registry and returns the live count.
std::size_t createAndCountEntities();
} // namespace consumer_demo
