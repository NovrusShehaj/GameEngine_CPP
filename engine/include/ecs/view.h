// engine/include/ecs/view.h
// ECS v2 (M2-05): iteration over every entity that has all of a set of
// component types, straight from the pools' dense arrays.
//
//   ecs.view<Position, const Velocity>().each(
//       [](Position& p, const Velocity& v) { p.value += v.value; });
//   ecs.view<Health>().each([](Entity e, Health& h) { ... });
//
// The smallest pool drives the loop; the others are checked with one paged
// sparse lookup each. A view holds pool pointers, so it is cheap to make and
// must not outlive the registry. Do not add or remove the viewed component
// types, or create or destroy entities, inside each(): record those in a
// CommandBuffer (ecs/command_buffer.h) and play it back afterwards.
#pragma once

#include "ecs/Entity.h"
#include "ecs/component_pool.h"

#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>

namespace ge
{

template <typename... Ts>
class View
{
public:
    View(const ECSManager* registry, ComponentPool<std::remove_const_t<Ts>>*... pools)
        : m_registry(registry), m_pools(pools...)
    {
    }

    // An upper bound on the number of matches: the smallest pool's size.
    std::size_t sizeHint() const
    {
        return leader().second;
    }

    // Calls fn(Ts&...) or fn(Entity, Ts&...) for every matching entity.
    template <typename Fn>
    void each(Fn&& fn) const
    {
        const auto [index, count] = leader();
        if (count == 0) {
            return;
        }
        dispatch(index, fn, std::index_sequence_for<Ts...>{});
    }

private:
    template <std::size_t I>
    using Element = std::tuple_element_t<I, std::tuple<Ts...>>;

    // Index and size of the smallest pool; size 0 when any pool is missing.
    std::pair<std::size_t, std::size_t> leader() const
    {
        std::size_t best = 0;
        std::size_t bestSize = static_cast<std::size_t>(-1);
        std::size_t i = 0;
        bool missing = false;
        std::apply(
            [&](auto*... pool) {
                ((pool == nullptr
                      ? void(missing = true)
                      : void(pool->size() < bestSize ? (bestSize = pool->size(), best = i) : 0),
                  ++i),
                 ...);
            },
            m_pools);
        return {best, missing ? 0 : bestSize};
    }

    template <typename Fn, std::size_t... Is>
    void dispatch(std::size_t leaderIndex, Fn& fn, std::index_sequence<Is...> all) const
    {
        // One loop is instantiated per possible leader, so the inner loop has
        // no per-element branch on which pool leads.
        ((leaderIndex == Is ? eachLedBy<Is>(fn, all) : void()), ...);
    }

    template <std::size_t Leader, typename Fn, std::size_t... Is>
    void eachLedBy(Fn& fn, std::index_sequence<Is...>) const
    {
        auto* lead = std::get<Leader>(m_pools);
        const std::size_t count = lead->size();
        for (std::size_t slot = 0; slot < count; ++slot) {
            const EntityIndex entity = lead->entityAt(slot);
            std::tuple<std::remove_const_t<Ts>*...> found{
                (Is == Leader ? pointerAt<Is>(slot)
                              : std::get<Is>(m_pools)->findByIndex(entity, slot))...};
            if ((... && (std::get<Is>(found) != nullptr))) {
                if constexpr (std::is_invocable_v<Fn&, Entity, Ts&...>) {
                    fn(Entity(m_registry, entity, lead->generationAt(slot)),
                       static_cast<Element<Is>&>(*std::get<Is>(found))...);
                } else {
                    fn(static_cast<Element<Is>&>(*std::get<Is>(found))...);
                }
            }
        }
    }

    template <std::size_t I>
    std::remove_const_t<Element<I>>* pointerAt(std::size_t slot) const
    {
        return &std::get<I>(m_pools)->at(slot);
    }

    const ECSManager* m_registry;
    std::tuple<ComponentPool<std::remove_const_t<Ts>>*...> m_pools;
};

} // namespace ge
