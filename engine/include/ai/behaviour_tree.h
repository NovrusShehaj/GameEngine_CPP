// engine/include/ai/behaviour_tree.h
// M7-08 behaviour trees for open-world agents.
//
// A tree is a small, allocation-light state machine: composites (sequence,
// selector, parallel), decorators (inverter, repeat, cooldown), and leaf
// conditions/actions over a typed blackboard. The tree is deterministic for a
// given tick order and delta, which is what lets the dedicated server and tests
// replay the same population behaviour.
#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace ge::ai
{

enum class NodeStatus : std::uint8_t { Success = 0, Failure = 1, Running = 2 };

const char* nodeStatusName(NodeStatus status) noexcept;

using BlackboardValue = std::variant<bool, std::int64_t, double, std::string, glm::dvec3>;
using Blackboard = std::unordered_map<std::string, BlackboardValue>;

class BehaviourNode
{
public:
    virtual ~BehaviourNode() = default;

    virtual NodeStatus tick(Blackboard& blackboard, float deltaSeconds) = 0;
    virtual void reset()
    {
    }
    virtual void children(std::vector<std::shared_ptr<BehaviourNode>>& out) const
    {
        (void)out;
    }
};

using NodePtr = std::shared_ptr<BehaviourNode>;

class SequenceNode final : public BehaviourNode
{
public:
    explicit SequenceNode(std::vector<NodePtr> children) : m_children(std::move(children)) {}
    NodeStatus tick(Blackboard& blackboard, float deltaSeconds) override;
    void reset() override;
    void children(std::vector<std::shared_ptr<BehaviourNode>>& out) const override
    {
        out = m_children;
    }

private:
    std::vector<NodePtr> m_children;
    std::size_t m_current = 0;
};

class SelectorNode final : public BehaviourNode
{
public:
    explicit SelectorNode(std::vector<NodePtr> children) : m_children(std::move(children)) {}
    NodeStatus tick(Blackboard& blackboard, float deltaSeconds) override;
    void reset() override;
    void children(std::vector<std::shared_ptr<BehaviourNode>>& out) const override
    {
        out = m_children;
    }

private:
    std::vector<NodePtr> m_children;
    std::size_t m_current = 0;
};

class ParallelNode final : public BehaviourNode
{
public:
    explicit ParallelNode(std::vector<NodePtr> children,
                          std::size_t successThreshold = 0,
                          std::size_t failureThreshold = 0)
        : m_children(std::move(children)), m_successThreshold(successThreshold),
          m_failureThreshold(failureThreshold == 0 ? m_children.size() : failureThreshold)
    {
    }
    NodeStatus tick(Blackboard& blackboard, float deltaSeconds) override;
    void reset() override;
    void children(std::vector<std::shared_ptr<BehaviourNode>>& out) const override
    {
        out = m_children;
    }

private:
    std::vector<NodePtr> m_children;
    std::size_t m_successThreshold = 0;
    std::size_t m_failureThreshold = 0;
};

class InverterNode final : public BehaviourNode
{
public:
    explicit InverterNode(NodePtr child) : m_child(std::move(child)) {}
    NodeStatus tick(Blackboard& blackboard, float deltaSeconds) override;
    void reset() override
    {
        if (m_child) {
            m_child->reset();
        }
    }
    void children(std::vector<std::shared_ptr<BehaviourNode>>& out) const override
    {
        if (m_child) {
            out.push_back(m_child);
        }
    }

private:
    NodePtr m_child;
};

class RepeatNode final : public BehaviourNode
{
public:
    RepeatNode(NodePtr child, std::uint32_t count) : m_child(std::move(child)), m_count(count) {}
    NodeStatus tick(Blackboard& blackboard, float deltaSeconds) override;
    void reset() override;

private:
    NodePtr m_child;
    std::uint32_t m_count = 0;
    std::uint32_t m_completed = 0;
    bool m_failed = false;
};

class CooldownNode final : public BehaviourNode
{
public:
    CooldownNode(NodePtr child, float cooldownSeconds)
        : m_child(std::move(child)), m_cooldown(std::max(cooldownSeconds, 0.0f))
    {
    }
    NodeStatus tick(Blackboard& blackboard, float deltaSeconds) override;
    void reset() override
    {
        m_remaining = 0.0f;
        if (m_child) {
            m_child->reset();
        }
    }

private:
    NodePtr m_child;
    float m_cooldown = 0.0f;
    float m_remaining = 0.0f;
};

class ConditionNode final : public BehaviourNode
{
public:
    using Predicate = std::function<bool(Blackboard&)>;
    explicit ConditionNode(Predicate predicate) : m_predicate(std::move(predicate)) {}
    NodeStatus tick(Blackboard& blackboard, float deltaSeconds) override;

private:
    Predicate m_predicate;
};

class ActionNode final : public BehaviourNode
{
public:
    using Action = std::function<NodeStatus(Blackboard&, float)>;
    explicit ActionNode(Action action) : m_action(std::move(action)) {}
    NodeStatus tick(Blackboard& blackboard, float deltaSeconds) override;

private:
    Action m_action;
};

class WaitNode final : public BehaviourNode
{
public:
    explicit WaitNode(float seconds) : m_seconds(std::max(seconds, 0.0f)) {}
    NodeStatus tick(Blackboard& blackboard, float deltaSeconds) override;
    void reset() override
    {
        m_elapsed = 0.0f;
    }

private:
    float m_seconds = 0.0f;
    float m_elapsed = 0.0f;
};

class BehaviourTree
{
public:
    BehaviourTree() = default;
    explicit BehaviourTree(NodePtr root) : m_root(std::move(root)) {}

    void setRoot(NodePtr root)
    {
        m_root = std::move(root);
        m_status = NodeStatus::Failure;
    }
    const NodePtr& root() const noexcept
    {
        return m_root;
    }

    Blackboard& blackboard() noexcept
    {
        return m_blackboard;
    }
    const Blackboard& blackboard() const noexcept
    {
        return m_blackboard;
    }

    NodeStatus tick(float deltaSeconds)
    {
        if (!m_root) {
            m_status = NodeStatus::Failure;
            return m_status;
        }
        m_status = m_root->tick(m_blackboard, deltaSeconds);
        return m_status;
    }
    void reset()
    {
        if (m_root) {
            m_root->reset();
        }
        m_status = NodeStatus::Failure;
    }
    NodeStatus status() const noexcept
    {
        return m_status;
    }

private:
    NodePtr m_root;
    Blackboard m_blackboard;
    NodeStatus m_status = NodeStatus::Failure;
};

// Small helpers for reading a blackboard without throwing.
template <typename T>
const T* blackboardGet(const Blackboard& blackboard, const std::string& key) noexcept
{
    const auto it = blackboard.find(key);
    if (it == blackboard.end()) {
        return nullptr;
    }
    return std::get_if<T>(&it->second);
}

} // namespace ge::ai
