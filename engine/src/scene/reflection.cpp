// engine/src/scene/reflection.cpp (M4-04)
#include "scene/reflection.h"

#include "core/Transform.h"
#include "scene/components.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <sstream>
#include <stdexcept>

namespace ge::scene
{

std::string_view propertyTypeName(PropertyType type) noexcept
{
    switch (type) {
    case PropertyType::Bool:
        return "bool";
    case PropertyType::Int32:
        return "int32";
    case PropertyType::UInt32:
        return "uint32";
    case PropertyType::UInt64:
        return "uint64";
    case PropertyType::Float:
        return "float";
    case PropertyType::Double:
        return "double";
    case PropertyType::Vec2:
        return "vec2";
    case PropertyType::Vec3:
        return "vec3";
    case PropertyType::Vec4:
        return "vec4";
    case PropertyType::DVec3:
        return "dvec3";
    case PropertyType::Quat:
        return "quat";
    case PropertyType::String:
        return "string";
    case PropertyType::AssetRef:
        return "asset";
    case PropertyType::AssetRefList:
        return "asset_list";
    case PropertyType::Enum:
        return "enum";
    }
    return "unknown";
}

namespace
{

// Bit-for-bit, deliberately: -0.0 and 0.0 differ, and a NaN equals itself,
// so an edit to either is seen as a change. Compared as byte arrays rather
// than with memcmp, which would also compare padding (these types have none).
template <typename T>
bool bitsEqual(const T& a, const T& b) noexcept
{
    static_assert(std::is_trivially_copyable_v<T>);
    using Bytes = std::array<unsigned char, sizeof(T)>;
    return std::bit_cast<Bytes>(a) == std::bit_cast<Bytes>(b);
}

} // namespace

// std::visit throws only for a valueless variant, which a PropertyValue becomes
// only if a throwing assignment is interrupted; the engine never keeps one.
// NOLINTNEXTLINE(bugprone-exception-escape)
bool valuesEqual(const PropertyValue& a, const PropertyValue& b) noexcept
{
    if (a.index() != b.index()) {
        return false;
    }
    return std::visit(
        [&b](const auto& lhs) -> bool {
            using T = std::decay_t<decltype(lhs)>;
            const T* rhs = std::get_if<T>(&b);
            if (rhs == nullptr) {
                return false; // not reached: a and b hold the same alternative
            }
            if constexpr (std::is_same_v<T, std::monostate>) {
                return true;
            } else if constexpr (std::is_same_v<T, float> || std::is_same_v<T, double> ||
                                 std::is_same_v<T, glm::vec2> || std::is_same_v<T, glm::vec3> ||
                                 std::is_same_v<T, glm::vec4> || std::is_same_v<T, glm::dvec3> ||
                                 std::is_same_v<T, glm::quat>) {
                return bitsEqual(lhs, *rhs);
            } else {
                return lhs == *rhs;
            }
        },
        a);
}

bool valueMatchesType(PropertyType type, const PropertyValue& value) noexcept
{
    switch (type) {
    case PropertyType::Bool:
        return std::holds_alternative<bool>(value);
    case PropertyType::Int32:
    case PropertyType::Enum:
        return std::holds_alternative<std::int32_t>(value);
    case PropertyType::UInt32:
        return std::holds_alternative<std::uint32_t>(value);
    case PropertyType::UInt64:
        return std::holds_alternative<std::uint64_t>(value);
    case PropertyType::Float:
        return std::holds_alternative<float>(value);
    case PropertyType::Double:
        return std::holds_alternative<double>(value);
    case PropertyType::Vec2:
        return std::holds_alternative<glm::vec2>(value);
    case PropertyType::Vec3:
        return std::holds_alternative<glm::vec3>(value);
    case PropertyType::Vec4:
        return std::holds_alternative<glm::vec4>(value);
    case PropertyType::DVec3:
        return std::holds_alternative<glm::dvec3>(value);
    case PropertyType::Quat:
        return std::holds_alternative<glm::quat>(value);
    case PropertyType::String:
        return std::holds_alternative<std::string>(value);
    case PropertyType::AssetRef:
        return std::holds_alternative<assets::AssetGuid>(value);
    case PropertyType::AssetRefList:
        return std::holds_alternative<std::vector<assets::AssetGuid>>(value);
    }
    return false;
}

const PropertyInfo* ComponentTypeInfo::findProperty(std::string_view propertyName) const noexcept
{
    for (const PropertyInfo& p : properties) {
        if (p.name == propertyName) {
            return &p;
        }
    }
    return nullptr;
}

std::size_t ComponentTypeInfo::propertyIndex(std::string_view propertyName) const noexcept
{
    for (std::size_t i = 0; i < properties.size(); ++i) {
        if (properties[i].name == propertyName) {
            return i;
        }
    }
    return static_cast<std::size_t>(-1);
}

bool isValidPropertyName(std::string_view name) noexcept
{
    if (name.empty() || name.size() > 64u) {
        return false;
    }
    const auto isAlpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    if (!isAlpha(name.front())) {
        return false;
    }
    return std::all_of(name.begin(), name.end(),
                       [&](char c) { return isAlpha(c) || (c >= '0' && c <= '9') || c == '_'; });
}

ComponentTypeInfo& ComponentRegistry::insert(std::unique_ptr<ComponentTypeInfo> info)
{
    if (!isValidPropertyName(info->name)) {
        throw std::invalid_argument("ComponentRegistry: invalid component name '" + info->name +
                                    "'");
    }
    if (m_byName.count(info->name) != 0u) {
        throw std::invalid_argument("ComponentRegistry: duplicate component name '" + info->name +
                                    "'");
    }
    if (m_byType.count(info->cppType) != 0u) {
        throw std::invalid_argument("ComponentRegistry: C++ type already registered as '" +
                                    m_byType[info->cppType]->name + "'");
    }
    if (info->version == 0u) {
        throw std::invalid_argument("ComponentRegistry: component version must be >= 1");
    }
    ComponentTypeInfo* raw = info.get();
    m_byName[raw->name] = raw;
    m_byType[raw->cppType] = raw;
    m_types.push_back(std::move(info));
    return *raw;
}

const ComponentTypeInfo* ComponentRegistry::find(std::string_view name) const noexcept
{
    const auto it = m_byName.find(std::string(name));
    return it != m_byName.end() ? it->second : nullptr;
}

const ComponentTypeInfo* ComponentRegistry::find(std::type_index cppType) const noexcept
{
    const auto it = m_byType.find(cppType);
    return it != m_byType.end() ? it->second : nullptr;
}

std::vector<const ComponentTypeInfo*> ComponentRegistry::sortedSerializableTypes() const
{
    std::vector<const ComponentTypeInfo*> out;
    for (const auto& t : m_types) {
        if (t->serializable) {
            out.push_back(t.get());
        }
    }
    std::sort(out.begin(), out.end(), [](const ComponentTypeInfo* a, const ComponentTypeInfo* b) {
        return a->name < b->name;
    });
    return out;
}

// ===========================================================================
// Built-in components
// ===========================================================================

void registerBuiltinComponents(ComponentRegistry& registry)
{
    {
        PropertyMeta nameMeta;
        nameMeta.displayName = "Name";
        registry.add<Name>("Name")
            .field("value", &Name::value, nameMeta)
            .category("Core")
            .userAddable(false);
    }
    {
        PropertyMeta pos;
        pos.displayName = "Position";
        pos.dragSpeed = 0.05f;
        PropertyMeta rot;
        rot.displayName = "Rotation";
        rot.eulerDegrees = true;
        rot.dragSpeed = 0.5f;
        PropertyMeta scl;
        scl.displayName = "Scale";
        scl.dragSpeed = 0.01f;
        registry.add<Transform>("Transform")
            .property<glm::dvec3>(
                "position", [](const Transform& t) { return t.position(); },
                [](Transform& t, const glm::dvec3& v) { t.setPosition(v); }, pos)
            .property<glm::quat>(
                "rotation", [](const Transform& t) { return t.rotation(); },
                [](Transform& t, const glm::quat& q) { t.setRotation(q); }, rot)
            .property<glm::vec3>(
                "scale", [](const Transform& t) { return t.scale(); },
                [](Transform& t, const glm::vec3& s) { t.setScale(s); }, scl)
            .category("Core")
            .userAddable(false)
            .removable(false);
    }
    {
        PropertyMeta mesh;
        mesh.assetType = assets::AssetType::Mesh;
        PropertyMeta mats;
        mats.assetType = assets::AssetType::Material;
        registry.add<MeshRendererComponent>("MeshRenderer")
            .field("mesh", &MeshRendererComponent::mesh, mesh)
            .field("materials", &MeshRendererComponent::materials, mats)
            .field("castsShadows", &MeshRendererComponent::castsShadows)
            .field("visible", &MeshRendererComponent::visible)
            .displayName("Mesh Renderer")
            .category("Rendering");
    }
    {
        PropertyMeta model;
        model.assetType = assets::AssetType::Scene;
        registry.add<ModelComponent>("Model")
            .field("model", &ModelComponent::model, model)
            .field("castsShadows", &ModelComponent::castsShadows)
            .field("visible", &ModelComponent::visible)
            .category("Rendering");
    }
    {
        PropertyMeta color;
        color.color = true;
        PropertyMeta cone;
        cone.angleDegrees = true;
        cone.minValue = 0.0f;
        cone.maxValue = 1.5707963f;
        PropertyMeta positive;
        positive.minValue = 0.0f;
        positive.maxValue = 100000.0f;
        registry.add<LightComponent>("Light")
            .enumField("type", &LightComponent::type, {"Directional", "Point", "Spot"})
            .field("color", &LightComponent::color, color)
            .field("intensity", &LightComponent::intensity, positive)
            .field("range", &LightComponent::range, positive)
            .field("innerCone", &LightComponent::innerConeRadians, cone)
            .field("outerCone", &LightComponent::outerConeRadians, cone)
            .field("direction", &LightComponent::direction)
            .field("castsShadows", &LightComponent::castsShadows)
            .category("Rendering");
    }
    {
        PropertyMeta fov;
        fov.minValue = 1.0f;
        fov.maxValue = 179.0f;
        registry.add<CameraComponent>("Camera")
            .field("fovDegrees", &CameraComponent::fovDegrees, fov)
            .field("nearPlane", &CameraComponent::nearPlane)
            .field("farPlane", &CameraComponent::farPlane)
            .field("primary", &CameraComponent::primary)
            .category("Rendering");
    }
    registry.add<RotatorComponent>("Rotator")
        .field("axis", &RotatorComponent::axis)
        .field("degreesPerSecond", &RotatorComponent::degreesPerSecond)
        .category("Behaviour");
    registry.add<SpawnPointComponent>("SpawnPoint")
        .field("team", &SpawnPointComponent::team)
        .field("tag", &SpawnPointComponent::tag)
        .displayName("Spawn Point")
        .category("Gameplay");
    registry.add<TriggerVolumeComponent>("TriggerVolume")
        .field("halfExtents", &TriggerVolumeComponent::halfExtents)
        .field("tag", &TriggerVolumeComponent::tag)
        .displayName("Trigger Volume")
        .category("Gameplay");
    {
        PropertyMeta clip;
        clip.assetType = assets::AssetType::Audio;
        PropertyMeta vol;
        vol.minValue = 0.0f;
        vol.maxValue = 4.0f;
        registry.add<AudioEmitterComponent>("AudioEmitter")
            .field("clip", &AudioEmitterComponent::clip, clip)
            .field("volume", &AudioEmitterComponent::volume, vol)
            .field("loop", &AudioEmitterComponent::loop)
            .field("playOnStart", &AudioEmitterComponent::playOnStart)
            .displayName("Audio Emitter")
            .category("Audio");
    }
    {
        PropertyMeta baked;
        baked.readOnly = true;
        PropertyMeta bakedSrc;
        bakedSrc.readOnly = true;
        bakedSrc.assetType = assets::AssetType::Scene;
        registry.add<ColliderComponent>("Collider")
            .enumField("shape", &ColliderComponent::shape,
                       {"Box", "Sphere", "Capsule", "ConvexHull", "TriangleMesh"})
            .field("center", &ColliderComponent::center)
            .field("halfExtents", &ColliderComponent::halfExtents)
            .field("radius", &ColliderComponent::radius)
            .field("halfHeight", &ColliderComponent::halfHeight)
            .field("layer", &ColliderComponent::layer)
            .field("isStatic", &ColliderComponent::isStatic)
            .field("isTrigger", &ColliderComponent::isTrigger)
            .field("bakedSource", &ColliderComponent::bakedSource, bakedSrc)
            .field("bakedShapeIndex", &ColliderComponent::bakedShapeIndex, baked)
            .category("Physics");
    }
    registry.add<NavAreaComponent>("NavArea")
        .enumField("kind", &NavAreaComponent::kind, {"Walkable", "Obstacle", "Ignore"})
        .field("areaId", &NavAreaComponent::areaId)
        .displayName("Nav Area")
        .category("Navigation");
}

ComponentRegistry& defaultComponentRegistry()
{
    static ComponentRegistry* s_registry = []() {
        // Intentionally immortal: never destroyed, so no static destruction order.
        auto* registry = new ComponentRegistry(); // NOLINT(cppcoreguidelines-owning-memory)
        registerBuiltinComponents(*registry);
        return registry;
    }();
    return *s_registry;
}

// ===========================================================================
// JSON conversion
// ===========================================================================

namespace
{

json::Value floatToJson(float v)
{
    if (std::isnan(v)) {
        return json::Value::string("NaN");
    }
    if (std::isinf(v)) {
        return json::Value::string(v > 0.0f ? "Infinity" : "-Infinity");
    }
    return json::Value::fromFloat(v);
}

json::Value doubleToJson(double v)
{
    if (std::isnan(v)) {
        return json::Value::string("NaN");
    }
    if (std::isinf(v)) {
        return json::Value::string(v > 0.0 ? "Infinity" : "-Infinity");
    }
    return json::Value::fromDouble(v);
}

template <typename T>
bool nonFiniteFromJson(const json::Value& j, T& out)
{
    if (!j.isString()) {
        return false;
    }
    const std::string& s = j.asString();
    if (s == "NaN") {
        out = std::numeric_limits<T>::quiet_NaN();
        return true;
    }
    if (s == "Infinity") {
        out = std::numeric_limits<T>::infinity();
        return true;
    }
    if (s == "-Infinity") {
        out = -std::numeric_limits<T>::infinity();
        return true;
    }
    return false;
}

bool floatFromJson(const json::Value& j, float& out)
{
    return j.getFloat(out) || nonFiniteFromJson(j, out);
}

bool doubleFromJson(const json::Value& j, double& out)
{
    return j.getDouble(out) || nonFiniteFromJson(j, out);
}

json::Value guidToJson(const assets::AssetGuid& g)
{
    return g.valid() ? json::Value::string(g.toString()) : json::Value::null();
}

bool guidFromJson(const json::Value& j, assets::AssetGuid& out)
{
    if (j.isNull()) {
        out = assets::AssetGuid::nil();
        return true;
    }
    if (!j.isString()) {
        return false;
    }
    const assets::AssetGuid g = assets::AssetGuid::parse(j.asString());
    if (!g.valid()) {
        return false;
    }
    out = g;
    return true;
}

template <std::size_t N>
bool floatsFromJson(const json::Value& j, float (&out)[N])
{
    if (!j.isArray() || j.size() != N) {
        return false;
    }
    for (std::size_t i = 0; i < N; ++i) {
        if (!floatFromJson(j.at(i), out[i])) {
            return false;
        }
    }
    return true;
}

void setError(std::string* outError, std::string message)
{
    if (outError != nullptr) {
        *outError = std::move(message);
    }
}

} // namespace

json::Value propertyToJson(const PropertyInfo& info, const PropertyValue& value)
{
    switch (info.type) {
    case PropertyType::Bool:
        return json::Value::boolean(std::get<bool>(value));
    case PropertyType::Int32:
        return json::Value::fromInt(std::get<std::int32_t>(value));
    case PropertyType::UInt32:
        return json::Value::fromUInt(std::get<std::uint32_t>(value));
    case PropertyType::UInt64:
        return json::Value::fromUInt(std::get<std::uint64_t>(value));
    case PropertyType::Float:
        return floatToJson(std::get<float>(value));
    case PropertyType::Double:
        return doubleToJson(std::get<double>(value));
    case PropertyType::Vec2: {
        const auto& v = std::get<glm::vec2>(value);
        json::Value a = json::Value::array();
        a.push(floatToJson(v.x));
        a.push(floatToJson(v.y));
        return a;
    }
    case PropertyType::Vec3: {
        const auto& v = std::get<glm::vec3>(value);
        json::Value a = json::Value::array();
        a.push(floatToJson(v.x));
        a.push(floatToJson(v.y));
        a.push(floatToJson(v.z));
        return a;
    }
    case PropertyType::Vec4: {
        const auto& v = std::get<glm::vec4>(value);
        json::Value a = json::Value::array();
        a.push(floatToJson(v.x));
        a.push(floatToJson(v.y));
        a.push(floatToJson(v.z));
        a.push(floatToJson(v.w));
        return a;
    }
    case PropertyType::DVec3: {
        const auto& v = std::get<glm::dvec3>(value);
        json::Value a = json::Value::array();
        a.push(doubleToJson(v.x));
        a.push(doubleToJson(v.y));
        a.push(doubleToJson(v.z));
        return a;
    }
    case PropertyType::Quat: {
        // glTF component order: [x, y, z, w].
        const auto& q = std::get<glm::quat>(value);
        json::Value a = json::Value::array();
        a.push(floatToJson(q.x));
        a.push(floatToJson(q.y));
        a.push(floatToJson(q.z));
        a.push(floatToJson(q.w));
        return a;
    }
    case PropertyType::String:
        return json::Value::string(std::get<std::string>(value));
    case PropertyType::AssetRef:
        return guidToJson(std::get<assets::AssetGuid>(value));
    case PropertyType::AssetRefList: {
        json::Value a = json::Value::array();
        for (const auto& g : std::get<std::vector<assets::AssetGuid>>(value)) {
            a.push(guidToJson(g));
        }
        return a;
    }
    case PropertyType::Enum: {
        const std::int32_t idx = std::get<std::int32_t>(value);
        if (idx >= 0 && static_cast<std::size_t>(idx) < info.meta.enumNames.size()) {
            return json::Value::string(info.meta.enumNames[static_cast<std::size_t>(idx)]);
        }
        return json::Value::fromInt(idx);
    }
    }
    return json::Value::null();
}

bool propertyFromJson(const PropertyInfo& info, const json::Value& j, PropertyValue& outValue,
                      std::string* outError)
{
    const auto bad = [&]() {
        setError(outError, "property '" + info.name + "' expects " +
                               std::string(propertyTypeName(info.type)));
        return false;
    };
    switch (info.type) {
    case PropertyType::Bool:
        if (!j.isBool()) {
            return bad();
        }
        outValue = j.asBool();
        return true;
    case PropertyType::Int32: {
        std::int32_t v = 0;
        if (!j.getInt32(v)) {
            return bad();
        }
        outValue = v;
        return true;
    }
    case PropertyType::UInt32: {
        std::uint32_t v = 0;
        if (!j.getUInt32(v)) {
            return bad();
        }
        outValue = v;
        return true;
    }
    case PropertyType::UInt64: {
        std::uint64_t v = 0;
        if (!j.getUInt64(v)) {
            return bad();
        }
        outValue = v;
        return true;
    }
    case PropertyType::Float: {
        float v = 0.0f;
        if (!floatFromJson(j, v)) {
            return bad();
        }
        outValue = v;
        return true;
    }
    case PropertyType::Double: {
        double v = 0.0;
        if (!doubleFromJson(j, v)) {
            return bad();
        }
        outValue = v;
        return true;
    }
    case PropertyType::Vec2: {
        float f[2]{};
        if (!floatsFromJson(j, f)) {
            return bad();
        }
        outValue = glm::vec2(f[0], f[1]);
        return true;
    }
    case PropertyType::Vec3: {
        float f[3]{};
        if (!floatsFromJson(j, f)) {
            return bad();
        }
        outValue = glm::vec3(f[0], f[1], f[2]);
        return true;
    }
    case PropertyType::Vec4: {
        float f[4]{};
        if (!floatsFromJson(j, f)) {
            return bad();
        }
        outValue = glm::vec4(f[0], f[1], f[2], f[3]);
        return true;
    }
    case PropertyType::DVec3: {
        if (!j.isArray() || j.size() != 3u) {
            return bad();
        }
        double d[3]{};
        for (std::size_t i = 0; i < 3u; ++i) {
            if (!doubleFromJson(j.at(i), d[i])) {
                return bad();
            }
        }
        outValue = glm::dvec3(d[0], d[1], d[2]);
        return true;
    }
    case PropertyType::Quat: {
        float f[4]{};
        if (!floatsFromJson(j, f)) {
            return bad();
        }
        glm::quat q;
        q.x = f[0];
        q.y = f[1];
        q.z = f[2];
        q.w = f[3];
        outValue = q;
        return true;
    }
    case PropertyType::String:
        if (!j.isString()) {
            return bad();
        }
        outValue = j.asString();
        return true;
    case PropertyType::AssetRef: {
        assets::AssetGuid g{};
        if (!guidFromJson(j, g)) {
            return bad();
        }
        outValue = g;
        return true;
    }
    case PropertyType::AssetRefList: {
        if (!j.isArray() || j.size() > kMaxBinaryAssetRefs) {
            return bad();
        }
        std::vector<assets::AssetGuid> list;
        list.reserve(j.size());
        for (const json::Value& item : j.items()) {
            assets::AssetGuid g{};
            if (!guidFromJson(item, g)) {
                return bad();
            }
            list.push_back(g);
        }
        outValue = std::move(list);
        return true;
    }
    case PropertyType::Enum: {
        if (j.isString()) {
            const auto& names = info.meta.enumNames;
            const auto it = std::find(names.begin(), names.end(), j.asString());
            if (it == names.end()) {
                setError(outError,
                         "property '" + info.name + "': unknown enum value '" + j.asString() + "'");
                return false;
            }
            outValue = static_cast<std::int32_t>(it - names.begin());
            return true;
        }
        std::int32_t v = 0;
        if (!j.getInt32(v) || v < 0 || static_cast<std::size_t>(v) >= info.meta.enumNames.size()) {
            return bad();
        }
        outValue = v;
        return true;
    }
    }
    return bad();
}

json::Value componentToJson(const ComponentTypeInfo& info, const void* component)
{
    json::Value obj = json::Value::object();
    for (const PropertyInfo& p : info.properties) {
        obj.set(p.name, propertyToJson(p, p.get(component)));
    }
    return obj;
}

bool componentFromJson(const ComponentTypeInfo& info, const json::Value& properties,
                       void* component, bool strict, std::string* outError, std::size_t* outIgnored)
{
    if (!properties.isObject()) {
        setError(outError, "component '" + info.name + "' data must be an object");
        return false;
    }
    std::size_t ignored = 0;
    for (const auto& [key, value] : properties.members()) {
        if (!key.empty() && key.front() == '$') {
            continue; // reserved metadata such as "$version"
        }
        const PropertyInfo* p = info.findProperty(key);
        if (p == nullptr) {
            if (strict) {
                setError(outError, "component '" + info.name + "' has no property '" + key + "'");
                return false;
            }
            ++ignored;
            continue;
        }
        PropertyValue v;
        std::string err;
        if (!propertyFromJson(*p, value, v, &err)) {
            setError(outError, "component '" + info.name + "': " + err);
            return false;
        }
        p->set(component, v);
    }
    if (outIgnored != nullptr) {
        *outIgnored = ignored;
    }
    return true;
}

bool upgradeComponentJson(const ComponentTypeInfo& info, std::uint32_t fromVersion,
                          json::Value& properties, std::string* outError)
{
    if (fromVersion == info.version) {
        return true;
    }
    if (fromVersion == 0u || fromVersion > info.version) {
        setError(outError, "component '" + info.name + "' version " + std::to_string(fromVersion) +
                               " is not supported (current " + std::to_string(info.version) + ")");
        return false;
    }
    for (std::uint32_t v = fromVersion; v < info.version; ++v) {
        const auto it = info.upgrades.find(v);
        if (it == info.upgrades.end()) {
            setError(outError, "component '" + info.name + "' has no upgrade from version " +
                                   std::to_string(v));
            return false;
        }
        std::string err;
        if (!it->second(properties, &err)) {
            setError(outError, "component '" + info.name + "' upgrade " + std::to_string(v) + "->" +
                                   std::to_string(v + 1u) + " failed: " + err);
            return false;
        }
    }
    return true;
}

// ===========================================================================
// Binary property stream
// ===========================================================================

namespace
{

class Writer
{
public:
    void u8(std::uint8_t v)
    {
        m_bytes.push_back(v);
    }
    void u16(std::uint16_t v)
    {
        raw(&v, sizeof(v));
    }
    void u32(std::uint32_t v)
    {
        raw(&v, sizeof(v));
    }
    void u64(std::uint64_t v)
    {
        raw(&v, sizeof(v));
    }
    void f32(float v)
    {
        u32(std::bit_cast<std::uint32_t>(v));
    }
    void f64(double v)
    {
        u64(std::bit_cast<std::uint64_t>(v));
    }
    void guid(const assets::AssetGuid& g)
    {
        u64(g.hi);
        u64(g.lo);
    }
    void str(const std::string& s)
    {
        u32(static_cast<std::uint32_t>(s.size()));
        m_bytes.insert(m_bytes.end(), s.begin(), s.end());
    }
    std::vector<std::uint8_t> take()
    {
        return std::move(m_bytes);
    }

private:
    void raw(const void* p, std::size_t n)
    {
        // Engine targets are little-endian x86-64 (section 1.3); the static
        // assert in cooked_formats.cpp guards the same assumption.
        const auto* b = static_cast<const std::uint8_t*>(p);
        m_bytes.insert(m_bytes.end(), b, b + n);
    }
    std::vector<std::uint8_t> m_bytes;
};

class Reader
{
public:
    explicit Reader(std::span<const std::uint8_t> b) : m_b(b) {}

    bool u8(std::uint8_t& v)
    {
        return raw(&v, 1);
    }
    bool u16(std::uint16_t& v)
    {
        return raw(&v, 2);
    }
    bool u32(std::uint32_t& v)
    {
        return raw(&v, 4);
    }
    bool u64(std::uint64_t& v)
    {
        return raw(&v, 8);
    }
    bool f32(float& v)
    {
        std::uint32_t u = 0;
        if (!u32(u)) {
            return false;
        }
        v = std::bit_cast<float>(u);
        return true;
    }
    bool f64(double& v)
    {
        std::uint64_t u = 0;
        if (!u64(u)) {
            return false;
        }
        v = std::bit_cast<double>(u);
        return true;
    }
    bool guid(assets::AssetGuid& g)
    {
        return u64(g.hi) && u64(g.lo);
    }
    bool str(std::string& s, std::size_t maxBytes)
    {
        std::uint32_t n = 0;
        if (!u32(n) || n > maxBytes || n > remaining()) {
            return false;
        }
        s.assign(reinterpret_cast<const char*>(m_b.data() + m_pos), n);
        m_pos += n;
        return true;
    }
    bool skip(std::size_t n)
    {
        if (n > remaining()) {
            return false;
        }
        m_pos += n;
        return true;
    }
    std::size_t remaining() const noexcept
    {
        return m_b.size() - m_pos;
    }

private:
    bool raw(void* p, std::size_t n)
    {
        if (n > remaining()) {
            return false;
        }
        std::memcpy(p, m_b.data() + m_pos, n);
        m_pos += n;
        return true;
    }
    std::span<const std::uint8_t> m_b;
    std::size_t m_pos = 0;
};

void writeValue(Writer& w, PropertyType type, const PropertyValue& v)
{
    switch (type) {
    case PropertyType::Bool:
        w.u8(std::get<bool>(v) ? 1u : 0u);
        break;
    case PropertyType::Int32:
    case PropertyType::Enum:
        w.u32(static_cast<std::uint32_t>(std::get<std::int32_t>(v)));
        break;
    case PropertyType::UInt32:
        w.u32(std::get<std::uint32_t>(v));
        break;
    case PropertyType::UInt64:
        w.u64(std::get<std::uint64_t>(v));
        break;
    case PropertyType::Float:
        w.f32(std::get<float>(v));
        break;
    case PropertyType::Double:
        w.f64(std::get<double>(v));
        break;
    case PropertyType::Vec2: {
        const auto& x = std::get<glm::vec2>(v);
        w.f32(x.x);
        w.f32(x.y);
        break;
    }
    case PropertyType::Vec3: {
        const auto& x = std::get<glm::vec3>(v);
        w.f32(x.x);
        w.f32(x.y);
        w.f32(x.z);
        break;
    }
    case PropertyType::Vec4: {
        const auto& x = std::get<glm::vec4>(v);
        w.f32(x.x);
        w.f32(x.y);
        w.f32(x.z);
        w.f32(x.w);
        break;
    }
    case PropertyType::DVec3: {
        const auto& x = std::get<glm::dvec3>(v);
        w.f64(x.x);
        w.f64(x.y);
        w.f64(x.z);
        break;
    }
    case PropertyType::Quat: {
        const auto& q = std::get<glm::quat>(v);
        w.f32(q.x);
        w.f32(q.y);
        w.f32(q.z);
        w.f32(q.w);
        break;
    }
    case PropertyType::String:
        w.str(std::get<std::string>(v));
        break;
    case PropertyType::AssetRef:
        w.guid(std::get<assets::AssetGuid>(v));
        break;
    case PropertyType::AssetRefList: {
        const auto& list = std::get<std::vector<assets::AssetGuid>>(v);
        w.u32(static_cast<std::uint32_t>(list.size()));
        for (const auto& g : list) {
            w.guid(g);
        }
        break;
    }
    }
}

// Reads one payload of `type`. `out` receives the value.
bool readValue(Reader& r, PropertyType type, PropertyValue& out)
{
    switch (type) {
    case PropertyType::Bool: {
        std::uint8_t b = 0;
        if (!r.u8(b) || b > 1u) {
            return false;
        }
        out = (b != 0u);
        return true;
    }
    case PropertyType::Int32:
    case PropertyType::Enum: {
        std::uint32_t u = 0;
        if (!r.u32(u)) {
            return false;
        }
        out = static_cast<std::int32_t>(u);
        return true;
    }
    case PropertyType::UInt32: {
        std::uint32_t u = 0;
        if (!r.u32(u)) {
            return false;
        }
        out = u;
        return true;
    }
    case PropertyType::UInt64: {
        std::uint64_t u = 0;
        if (!r.u64(u)) {
            return false;
        }
        out = u;
        return true;
    }
    case PropertyType::Float: {
        float f = 0.0f;
        if (!r.f32(f)) {
            return false;
        }
        out = f;
        return true;
    }
    case PropertyType::Double: {
        double d = 0.0;
        if (!r.f64(d)) {
            return false;
        }
        out = d;
        return true;
    }
    case PropertyType::Vec2: {
        glm::vec2 x{};
        if (!r.f32(x.x) || !r.f32(x.y)) {
            return false;
        }
        out = x;
        return true;
    }
    case PropertyType::Vec3: {
        glm::vec3 x{};
        if (!r.f32(x.x) || !r.f32(x.y) || !r.f32(x.z)) {
            return false;
        }
        out = x;
        return true;
    }
    case PropertyType::Vec4: {
        glm::vec4 x{};
        if (!r.f32(x.x) || !r.f32(x.y) || !r.f32(x.z) || !r.f32(x.w)) {
            return false;
        }
        out = x;
        return true;
    }
    case PropertyType::DVec3: {
        glm::dvec3 x{};
        if (!r.f64(x.x) || !r.f64(x.y) || !r.f64(x.z)) {
            return false;
        }
        out = x;
        return true;
    }
    case PropertyType::Quat: {
        glm::quat q;
        if (!r.f32(q.x) || !r.f32(q.y) || !r.f32(q.z) || !r.f32(q.w)) {
            return false;
        }
        out = q;
        return true;
    }
    case PropertyType::String: {
        std::string s;
        if (!r.str(s, kMaxBinaryStringBytes)) {
            return false;
        }
        out = std::move(s);
        return true;
    }
    case PropertyType::AssetRef: {
        assets::AssetGuid g{};
        if (!r.guid(g)) {
            return false;
        }
        out = g;
        return true;
    }
    case PropertyType::AssetRefList: {
        std::uint32_t n = 0;
        if (!r.u32(n) || n > kMaxBinaryAssetRefs || std::size_t{n} * 16u > r.remaining()) {
            return false;
        }
        std::vector<assets::AssetGuid> list(n);
        for (auto& g : list) {
            if (!r.guid(g)) {
                return false;
            }
        }
        out = std::move(list);
        return true;
    }
    }
    return false;
}

bool isKnownType(std::uint8_t tag) noexcept
{
    return tag >= static_cast<std::uint8_t>(PropertyType::Bool) &&
           tag <= static_cast<std::uint8_t>(PropertyType::Enum);
}

} // namespace

std::vector<std::uint8_t> encodeComponentBinary(const ComponentTypeInfo& info,
                                                const void* component)
{
    Writer w;
    w.u16(static_cast<std::uint16_t>(info.properties.size()));
    for (const PropertyInfo& p : info.properties) {
        w.u8(static_cast<std::uint8_t>(p.name.size()));
        for (const char c : p.name) {
            w.u8(static_cast<std::uint8_t>(c));
        }
        w.u8(static_cast<std::uint8_t>(p.type));
        writeValue(w, p.type, p.get(component));
    }
    return w.take();
}

bool decodeComponentBinary(const ComponentTypeInfo& info, std::span<const std::uint8_t> bytes,
                           void* component, std::string* outError, BinaryDecodeStats* outStats)
{
    Reader r(bytes);
    BinaryDecodeStats stats;
    std::uint16_t count = 0;
    if (!r.u16(count)) {
        setError(outError, "component '" + info.name + "': truncated property count");
        return false;
    }
    for (std::uint16_t i = 0; i < count; ++i) {
        std::uint8_t nameLen = 0;
        if (!r.u8(nameLen) || nameLen == 0u || nameLen > 64u || nameLen > r.remaining()) {
            setError(outError, "component '" + info.name + "': malformed property name");
            return false;
        }
        std::string name(nameLen, '\0');
        for (std::uint8_t k = 0; k < nameLen; ++k) {
            std::uint8_t c = 0;
            (void)r.u8(c);
            name[k] = static_cast<char>(c);
        }
        std::uint8_t tag = 0;
        if (!r.u8(tag) || !isKnownType(tag)) {
            setError(outError, "component '" + info.name + "': unknown property type tag");
            return false;
        }
        const auto type = static_cast<PropertyType>(tag);
        PropertyValue value;
        if (!readValue(r, type, value)) {
            setError(outError, "component '" + info.name + "': truncated value for '" + name + "'");
            return false;
        }
        const PropertyInfo* p = info.findProperty(name);
        if (p == nullptr) {
            ++stats.unknownProperties;
            continue;
        }
        if (p->type != type) {
            ++stats.typeMismatches;
            continue;
        }
        if (p->type == PropertyType::Enum) {
            const auto idx = std::get<std::int32_t>(value);
            if (idx < 0 || static_cast<std::size_t>(idx) >= p->meta.enumNames.size()) {
                setError(outError,
                         "component '" + info.name + "': enum '" + name + "' out of range");
                return false;
            }
        }
        p->set(component, value);
        ++stats.applied;
    }
    if (r.remaining() != 0u) {
        setError(outError, "component '" + info.name + "': trailing bytes after properties");
        return false;
    }
    if (outStats != nullptr) {
        *outStats = stats;
    }
    return true;
}

std::string propertyValueToString(const PropertyInfo& info, const PropertyValue& value)
{
    if (!valueMatchesType(info.type, value)) {
        return "<invalid>";
    }
    return json::write(propertyToJson(info, value), json::WriteOptions{0, false, 16});
}

} // namespace ge::scene
