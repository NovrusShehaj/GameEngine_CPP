// engine/src/ai/behaviour_tree.cpp
#include "ai/behaviour_tree.h"

#include <algorithm>

namespace ge::ai
{

const char* nodeStatusName(NodeStatus status) noexcept
{
    switch (status) {
    case NodeStatus::Success:
        return "Success";
    case NodeStatus::Failure:
        return "Failure";
    case NodeStatus::Running:
        return "Running";
    default:
        return "Unknown";
    }
}

NodeStatus SequenceNode::tick(Blackboard& blackboard, float deltaSeconds)
{
    while (m_current < m_children.size()) {
        if (!m_children[m_current]) {
            ++m_current;
            continue;
        }
        const NodeStatus status = m_children[m_current]->tick(blackboard, deltaSeconds);
        if (status == NodeStatus::Running) {
            return NodeStatus::Running;
        }
        if (status == NodeStatus::Failure) {
            m_current = 0;
            return NodeStatus::Failure;
        }
        ++m_current;
    }
    m_current = 0;
    return NodeStatus::Success;
}

void SequenceNode::reset()
{
    m_current = 0;
    for (NodePtr& child : m_children) {
        if (child) {
            child->reset();
        }
    }
}

NodeStatus SelectorNode::tick(Blackboard& blackboard, float deltaSeconds)
{
    while (m_current < m_children.size()) {
        if (!m_children[m_current]) {
            ++m_current;
            continue;
        }
        const NodeStatus status = m_children[m_current]->tick(blackboard, deltaSeconds);
        if (status == NodeStatus::Running) {
            return NodeStatus::Running;
        }
        if (status == NodeStatus::Success) {
            m_current = 0;
            return NodeStatus::Success;
        }
        ++m_current;
    }
    m_current = 0;
    return NodeStatus::Failure;
}

void SelectorNode::reset()
{
    m_current = 0;
    for (NodePtr& child : m_children) {
        if (child) {
            child->reset();
        }
    }
}

NodeStatus ParallelNode::tick(Blackboard& blackboard, float deltaSeconds)
{
    std::size_t successes = 0;
    std::size_t failures = 0;
    for (NodePtr& child : m_children) {
        if (!child) {
            continue;
        }
        const NodeStatus status = child->tick(blackboard, deltaSeconds);
        if (status == NodeStatus::Success) {
            ++successes;
        } else if (status == NodeStatus::Failure) {
            ++failures;
        }
    }
    if (failures >= m_failureThreshold) {
        return NodeStatus::Failure;
    }
    if (successes >= m_successThreshold) {
        return NodeStatus::Success;
    }
    return NodeStatus::Running;
}

void ParallelNode::reset()
{
    for (NodePtr& child : m_children) {
        if (child) {
            child->reset();
        }
    }
}

NodeStatus InverterNode::tick(Blackboard& blackboard, float deltaSeconds)
{
    if (!m_child) {
        return NodeStatus::Failure;
    }
    const NodeStatus status = m_child->tick(blackboard, deltaSeconds);
    if (status == NodeStatus::Success) {
        return NodeStatus::Failure;
    }
    if (status == NodeStatus::Failure) {
        return NodeStatus::Success;
    }
    return NodeStatus::Running;
}

NodeStatus RepeatNode::tick(Blackboard& blackboard, float deltaSeconds)
{
    if (!m_child || m_count == 0) {
        return NodeStatus::Failure;
    }
    if (m_completed >= m_count) {
        return m_failed ? NodeStatus::Failure : NodeStatus::Success;
    }
    const NodeStatus status = m_child->tick(blackboard, deltaSeconds);
    if (status == NodeStatus::Failure) {
        m_failed = true;
        m_completed = 0;
        m_child->reset();
        return NodeStatus::Failure;
    }
    if (status == NodeStatus::Success) {
        ++m_completed;
        m_child->reset();
        return m_completed >= m_count ? NodeStatus::Success : NodeStatus::Running;
    }
    return NodeStatus::Running;
}

void RepeatNode::reset()
{
    m_completed = 0;
    m_failed = false;
    if (m_child) {
        m_child->reset();
    }
}

NodeStatus CooldownNode::tick(Blackboard& blackboard, float deltaSeconds)
{
    if (!m_child) {
        return NodeStatus::Failure;
    }
    if (m_remaining > 0.0f) {
        m_remaining = std::max(0.0f, m_remaining - deltaSeconds);
        if (m_remaining > 0.0f) {
            return NodeStatus::Failure;
        }
    }
    const NodeStatus status = m_child->tick(blackboard, deltaSeconds);
    if (status == NodeStatus::Success) {
        m_remaining = m_cooldown;
    }
    return status;
}

NodeStatus ConditionNode::tick(Blackboard& blackboard, float /*deltaSeconds*/)
{
    if (!m_predicate) {
        return NodeStatus::Failure;
    }
    return m_predicate(blackboard) ? NodeStatus::Success : NodeStatus::Failure;
}

NodeStatus ActionNode::tick(Blackboard& blackboard, float deltaSeconds)
{
    if (!m_action) {
        return NodeStatus::Failure;
    }
    return m_action(blackboard, deltaSeconds);
}

NodeStatus WaitNode::tick(Blackboard& /*blackboard*/, float deltaSeconds)
{
    m_elapsed += std::max(deltaSeconds, 0.0f);
    if (m_elapsed >= m_seconds) {
        m_elapsed = 0.0f;
        return NodeStatus::Success;
    }
    return NodeStatus::Running;
}

} // namespace ge::ai
