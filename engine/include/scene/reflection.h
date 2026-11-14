// engine/include/scene/reflection.h
// Component reflection registry (M4-04, M4-05; the serialization half of M2-09).
//
// One description per component type drives everything that has to agree on
// what a component's data is:
//  - JSON documents (levels, prefabs) and their per-component version upgrades
//  - the cooked binary property stream that the runtime reads
//  - the editor inspector widgets, undo/redo property commands, and prefab
//    override diffing
//
// Properties are accessed through getter/setter pairs on a `PropertyValue`, so a
// component can keep invariants (Transform normalizes rotation, marks itself
// dirty) instead of exposing raw fields.
#pragma once

#include "assets/asset_guid.h"
#include "assets/asset_meta.h"
#include "core/json.h"
#include "ecs/ECSManager.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <variant>
#include <vector>

namespace ge::scene
{

enum class PropertyType : std::uint8_t {
    Bool = 1,
    Int32 = 2,
    UInt32 = 3,
    UInt64 = 4,
    Float = 5,
    Double = 6,
    Vec2 = 7,
    Vec3 = 8,
    Vec4 = 9,
    DVec3 = 10,
    Quat = 11,
    String = 12,
    AssetRef = 13,
    AssetRefList = 14,
    Enum = 15, // stored as int32 in PropertyValue, written by name in JSON
};

std::string_view propertyTypeName(PropertyType type) noexcept;

using PropertyValue =
    std::variant<std::monostate, bool, std::int32_t, std::uint32_t, std::uint64_t, float, double,
                 glm::vec2, glm::vec3, glm::vec4, glm::dvec3, glm::quat, std::string,
                 assets::AssetGuid, std::vector<assets::AssetGuid>>;

// Bitwise equality for floating-point members (so -0.0 != 0.0 and identical NaN
// payloads compare equal). Prefab override diffing relies on this: a value that
// survived a save/load round trip is bit-identical, so it never shows up as a
// spurious override.
bool valuesEqual(const PropertyValue& a, const PropertyValue& b) noexcept;

// True when `value` holds the alternative `type` is stored as.
bool valueMatchesType(PropertyType type, const PropertyValue& value) noexcept;

struct PropertyMeta {
    std::string displayName;
    std::string tooltip;
    float minValue = 0.0f; // min == max means unbounded
    float maxValue = 0.0f;
    float dragSpeed = 0.05f;
    bool color = false;        // vec3/vec4 shown as a colour picker
    bool angleDegrees = false; // float stored in radians, edited in degrees
    bool eulerDegrees = true;  // quaternions edited as Euler degrees
    bool readOnly = false;     // shown, not editable
    bool hidden = false;       // not shown in the inspector
    assets::AssetType assetType = assets::AssetType::Unknown; // AssetRef filter
    std::vector<std::string> enumNames;                       // Enum labels by value
};

struct PropertyInfo {
    std::string name;
    PropertyType type = PropertyType::Bool;
    PropertyMeta meta;
    std::function<PropertyValue(const void* component)> get;
    std::function<void(void* component, const PropertyValue& value)> set;
};

// Upgrades one component's JSON properties from `fromVersion` to fromVersion+1.
using ComponentUpgradeFn = std::function<bool(json::Value& properties, std::string* outError)>;

struct ComponentTypeInfo {
    std::string name; // stable serialized type name, e.g. "Transform"
    std::uint32_t version = 1;
    std::string displayName;
    std::string category;
    bool serializable = true; // saved in documents and cooked data
    bool userAddable = true;  // offered by the editor's "Add Component" menu
    bool removable = true;
    std::type_index cppType{typeid(void)};
    std::vector<PropertyInfo> properties;
    std::map<std::uint32_t, ComponentUpgradeFn> upgrades; // keyed by from-version

    // ECS operations, bound to the C++ type at registration.
    std::function<bool(const ECSManager&, Entity)> has;
    std::function<void*(ECSManager&, Entity)> add; // default-constructs (replacing)
    std::function<void(ECSManager&, Entity)> remove;
    std::function<void*(ECSManager&, Entity)> get;
    std::function<const void*(const ECSManager&, Entity)> getConst;

    const PropertyInfo* findProperty(std::string_view propertyName) const noexcept;
    std::size_t propertyIndex(std::string_view propertyName) const noexcept; // npos if absent
};

bool isValidPropertyName(std::string_view name) noexcept;

template <typename T>
struct PropertyTypeOf;
template <>
struct PropertyTypeOf<bool> {
    static constexpr PropertyType value = PropertyType::Bool;
};
template <>
struct PropertyTypeOf<std::int32_t> {
    static constexpr PropertyType value = PropertyType::Int32;
};
template <>
struct PropertyTypeOf<std::uint32_t> {
    static constexpr PropertyType value = PropertyType::UInt32;
};
template <>
struct PropertyTypeOf<std::uint64_t> {
    static constexpr PropertyType value = PropertyType::UInt64;
};
template <>
struct PropertyTypeOf<float> {
    static constexpr PropertyType value = PropertyType::Float;
};
template <>
struct PropertyTypeOf<double> {
    static constexpr PropertyType value = PropertyType::Double;
};
template <>
struct PropertyTypeOf<glm::vec2> {
    static constexpr PropertyType value = PropertyType::Vec2;
};
template <>
struct PropertyTypeOf<glm::vec3> {
    static constexpr PropertyType value = PropertyType::Vec3;
};
template <>
struct PropertyTypeOf<glm::vec4> {
    static constexpr PropertyType value = PropertyType::Vec4;
};
template <>
struct PropertyTypeOf<glm::dvec3> {
    static constexpr PropertyType value = PropertyType::DVec3;
};
template <>
struct PropertyTypeOf<glm::quat> {
    static constexpr PropertyType value = PropertyType::Quat;
};
template <>
struct PropertyTypeOf<std::string> {
    static constexpr PropertyType value = PropertyType::String;
};
template <>
struct PropertyTypeOf<assets::AssetGuid> {
    static constexpr PropertyType value = PropertyType::AssetRef;
};
template <>
struct PropertyTypeOf<std::vector<assets::AssetGuid>> {
    static constexpr PropertyType value = PropertyType::AssetRefList;
};

// Fluent registration helper returned by ComponentRegistry::add<T>().
template <typename T>
class ComponentBinding
{
public:
    explicit ComponentBinding(ComponentTypeInfo& info) : m_info(&info) {}

    template <typename F>
    ComponentBinding& field(std::string name, F T::* member, PropertyMeta meta = {})
    {
        PropertyInfo p;
        p.name = std::move(name);
        p.type = PropertyTypeOf<F>::value;
        p.meta = std::move(meta);
        p.get = [member](const void* c) -> PropertyValue {
            return PropertyValue(static_cast<const T*>(c)->*member);
        };
        p.set = [member](void* c, const PropertyValue& v) {
            if (const F* typed = std::get_if<F>(&v)) {
                static_cast<T*>(c)->*member = *typed;
            }
        };
        push(std::move(p));
        return *this;
    }

    template <typename E>
    ComponentBinding& enumField(std::string name, E T::* member, std::vector<std::string> names,
                                PropertyMeta meta = {})
    {
        static_assert(std::is_enum_v<E>, "enumField requires an enum member");
        PropertyInfo p;
        p.name = std::move(name);
        p.type = PropertyType::Enum;
        p.meta = std::move(meta);
        p.meta.enumNames = std::move(names);
        const auto count = static_cast<std::int32_t>(p.meta.enumNames.size());
        p.get = [member](const void* c) -> PropertyValue {
            return PropertyValue(static_cast<std::int32_t>(static_cast<const T*>(c)->*member));
        };
        p.set = [member, count](void* c, const PropertyValue& v) {
            if (const auto* typed = std::get_if<std::int32_t>(&v)) {
                if (*typed >= 0 && *typed < count) {
                    static_cast<T*>(c)->*member = static_cast<E>(*typed);
                }
            }
        };
        push(std::move(p));
        return *this;
    }

    // Accessor-backed property (for components with invariants).
    template <typename V, typename Getter, typename Setter>
    ComponentBinding& property(std::string name, Getter getter, Setter setter,
                               PropertyMeta meta = {})
    {
        PropertyInfo p;
        p.name = std::move(name);
        p.type = PropertyTypeOf<V>::value;
        p.meta = std::move(meta);
        p.get = [getter](const void* c) -> PropertyValue {
            return PropertyValue(V(getter(*static_cast<const T*>(c))));
        };
        p.set = [setter](void* c, const PropertyValue& v) {
            if (const V* typed = std::get_if<V>(&v)) {
                setter(*static_cast<T*>(c), *typed);
            }
        };
        push(std::move(p));
        return *this;
    }

    ComponentBinding& upgrade(std::uint32_t fromVersion, ComponentUpgradeFn fn)
    {
        m_info->upgrades[fromVersion] = std::move(fn);
        return *this;
    }

    ComponentBinding& displayName(std::string text)
    {
        m_info->displayName = std::move(text);
        return *this;
    }
    ComponentBinding& category(std::string text)
    {
        m_info->category = std::move(text);
        return *this;
    }
    ComponentBinding& userAddable(bool value)
    {
        m_info->userAddable = value;
        return *this;
    }
    ComponentBinding& removable(bool value)
    {
        m_info->removable = value;
        return *this;
    }

    ComponentTypeInfo& info() noexcept
    {
        return *m_info;
    }

private:
    void push(PropertyInfo p)
    {
        if (!isValidPropertyName(p.name)) {
            throw std::invalid_argument("ComponentRegistry: invalid property name '" + p.name +
                                        "' on component " + m_info->name);
        }
        if (m_info->findProperty(p.name) != nullptr) {
            throw std::invalid_argument("ComponentRegistry: duplicate property '" + p.name +
                                        "' on component " + m_info->name);
        }
        if (p.meta.displayName.empty()) {
            p.meta.displayName = p.name;
        }
        m_info->properties.push_back(std::move(p));
    }

    ComponentTypeInfo* m_info;
};

class ComponentRegistry
{
public:
    ComponentRegistry() = default;
    ComponentRegistry(const ComponentRegistry&) = delete;
    ComponentRegistry& operator=(const ComponentRegistry&) = delete;
    ComponentRegistry(ComponentRegistry&&) = delete;
    ComponentRegistry& operator=(ComponentRegistry&&) = delete;
    ~ComponentRegistry() = default;

    // Registers C++ type T under a stable serialized name. Throws
    // std::invalid_argument on an invalid or duplicate name or a duplicate type.
    template <typename T>
    ComponentBinding<T> add(std::string name, std::uint32_t version = 1, bool serializable = true)
    {
        auto info = std::make_unique<ComponentTypeInfo>();
        info->name = std::move(name);
        info->version = version;
        info->displayName = info->name;
        info->serializable = serializable;
        info->cppType = std::type_index(typeid(T));
        info->has = [](const ECSManager& ecs, Entity e) { return ecs.hasComponent<T>(e); };
        info->add = [](ECSManager& ecs, Entity e) -> void* { return &ecs.addComponent<T>(e); };
        info->remove = [](ECSManager& ecs, Entity e) { ecs.removeComponent<T>(e); };
        info->get = [](ECSManager& ecs, Entity e) -> void* { return ecs.tryGetComponent<T>(e); };
        info->getConst = [](const ECSManager& ecs, Entity e) -> const void* {
            return ecs.tryGetComponent<T>(e);
        };
        ComponentTypeInfo& stored = insert(std::move(info));
        return ComponentBinding<T>(stored);
    }

    const ComponentTypeInfo* find(std::string_view name) const noexcept;
    const ComponentTypeInfo* find(std::type_index cppType) const noexcept;
    template <typename T>
    const ComponentTypeInfo* find() const noexcept
    {
        return find(std::type_index(typeid(T)));
    }

    // Registration order (stable; the editor's "Add Component" menu and the
    // serializer's component order both use name order, see sortedTypes()).
    const std::vector<std::unique_ptr<ComponentTypeInfo>>& types() const noexcept
    {
        return m_types;
    }
    // Serializable types sorted by name: the canonical order components appear
    // in documents and cooked records.
    std::vector<const ComponentTypeInfo*> sortedSerializableTypes() const;

private:
    ComponentTypeInfo& insert(std::unique_ptr<ComponentTypeInfo> info);

    std::vector<std::unique_ptr<ComponentTypeInfo>> m_types;
    std::unordered_map<std::string, ComponentTypeInfo*> m_byName;
    std::unordered_map<std::type_index, ComponentTypeInfo*> m_byType;
};

// Registers Name, Transform, MeshRenderer, Model, Light, Camera, Rotator,
// SpawnPoint, TriggerVolume, AudioEmitter, Collider and NavArea.
void registerBuiltinComponents(ComponentRegistry& registry);

// Process-wide registry with the built-in components already registered. Game
// code may add its own components to it during startup (single-threaded).
ComponentRegistry& defaultComponentRegistry();

// --- JSON <-> PropertyValue ------------------------------------------------------
json::Value propertyToJson(const PropertyInfo& info, const PropertyValue& value);
bool propertyFromJson(const PropertyInfo& info, const json::Value& json, PropertyValue& outValue,
                      std::string* outError = nullptr);

// All properties of a live component as a JSON object (declaration order).
json::Value componentToJson(const ComponentTypeInfo& info, const void* component);
// Applies JSON properties onto a live component. Unknown keys are an error when
// `strict`; otherwise they are ignored (and counted in `outIgnored`).
bool componentFromJson(const ComponentTypeInfo& info, const json::Value& properties,
                       void* component, bool strict, std::string* outError = nullptr,
                       std::size_t* outIgnored = nullptr);

// Runs registered per-component upgrades from `fromVersion` to info.version.
bool upgradeComponentJson(const ComponentTypeInfo& info, std::uint32_t fromVersion,
                          json::Value& properties, std::string* outError = nullptr);

// --- Cooked binary property stream ---------------------------------------------
//
// Layout (little endian):
//   u16 propertyCount
//   repeat: u8 nameLength, name bytes, u8 PropertyType, typed payload
// Payload sizes are implied by the type tag, so readers skip unknown properties.
inline constexpr std::size_t kMaxBinaryStringBytes = std::size_t{1} << 20u;
inline constexpr std::uint32_t kMaxBinaryAssetRefs = 4096;

std::vector<std::uint8_t> encodeComponentBinary(const ComponentTypeInfo& info,
                                                const void* component);

struct BinaryDecodeStats {
    std::size_t applied = 0;
    std::size_t unknownProperties = 0;
    std::size_t typeMismatches = 0;
};

// Strictly bounds-checked; returns false on any malformed stream without
// touching memory outside `bytes`.
bool decodeComponentBinary(const ComponentTypeInfo& info, std::span<const std::uint8_t> bytes,
                           void* component, std::string* outError = nullptr,
                           BinaryDecodeStats* outStats = nullptr);

// Human-readable value (inspector tooltips, console, test diagnostics).
std::string propertyValueToString(const PropertyInfo& info, const PropertyValue& value);

} // namespace ge::scene
