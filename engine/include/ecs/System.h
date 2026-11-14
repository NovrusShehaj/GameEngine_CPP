// engine/include/ecs/System.h
// System (PR-05): systems declare which component combination they care about
// via a component signature; the manager keeps system membership in sync with
// component changes. Systems are owned exclusively by ECSManager (unique_ptr).
#pragma once

#include "ecs/Entity.h"

#include <bitset>
#include <cstdint>
#include <set>

namespace ge
{

using Signature = std::bitset<64>;

class System
{
public:
    virtual ~System() = default;

    // Called for each entity whose signature matches this system's signature
    // during ECSManager::updateSystems. Structural edits requested during
    // update are deferred until the pass completes.
    virtual void update(float deltaTime, const std::set<Entity>& entities) = 0;

    const Signature& signature() const
    {
        return m_signature;
    }

private:
    friend class ECSManager;

    template <typename... Components>
    void setSignatureRequirements();

    Signature m_signature;
};

} // namespace ge
