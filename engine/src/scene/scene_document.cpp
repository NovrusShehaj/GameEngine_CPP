// engine/src/scene/scene_document.cpp (M4-04)
#include "scene/scene_document.h"

#include "core/Transform.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <system_error>
#include <unordered_map>
#include <unordered_set>

namespace ge::scene
{

namespace
{

void setError(std::string* outError, std::string message)
{
    if (outError != nullptr) {
        *outError = std::move(message);
    }
}

std::string_view trim(std::string_view s) noexcept
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

std::string toLower(std::string_view s)
{
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::vector<std::string_view> split(std::string_view s, char sep)
{
    std::vector<std::string_view> out;
    std::size_t start = 0;
    while (start <= s.size()) {
        const std::size_t pos = s.find(sep, start);
        const std::string_view tok =
            trim(pos == std::string_view::npos ? s.substr(start) : s.substr(start, pos - start));
        if (!tok.empty()) {
            out.push_back(tok);
        }
        if (pos == std::string_view::npos) {
            break;
        }
        start = pos + 1;
    }
    return out;
}

template <typename T>
bool parseNumbers(std::string_view text, std::size_t count, T* out)
{
    const auto parts = split(text, ',');
    if (parts.size() != count) {
        return false;
    }
    for (std::size_t i = 0; i < count; ++i) {
        T v{};
        const auto res = std::from_chars(parts[i].data(), parts[i].data() + parts[i].size(), v);
        if (res.ec != std::errc{} || res.ptr != parts[i].data() + parts[i].size()) {
            return false;
        }
        out[i] = v;
    }
    return true;
}

bool parseLegacyBool(std::string_view v, bool& out)
{
    const std::string s = toLower(v);
    if (s == "true" || s == "1" || s == "yes" || s == "on") {
        out = true;
        return true;
    }
    if (s == "false" || s == "0" || s == "no" || s == "off") {
        out = false;
        return true;
    }
    return false;
}

const ComponentTypeInfo& requireType(const ComponentRegistry& registry, std::string_view name)
{
    const ComponentTypeInfo* info = registry.find(name);
    if (info == nullptr) {
        throw std::logic_error("built-in component missing from registry: " + std::string(name));
    }
    return *info;
}

// Builds ComponentData for a C++ component value through the registry.
template <typename T>
ComponentData makeComponentData(const ComponentRegistry& registry, std::string_view name,
                                const T& value)
{
    const ComponentTypeInfo& info = requireType(registry, name);
    ComponentData data;
    data.type = info.name;
    data.version = info.version;
    data.properties = componentToJson(info, &value);
    return data;
}

// ---------------------------------------------------------------------------
// Legacy v1 (`.scene` declarative text) reader
// ---------------------------------------------------------------------------

struct LegacyNode {
    std::string name;
    std::string parentRef;
    glm::dvec3 position{0.0};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
    std::string meshRef;
    std::vector<std::string> materialRefs;
    std::string audioRef;
    std::int32_t lightIndex = -1;
    bool castsShadows = true;
    bool visible = true;
};

bool readLegacyDocument(std::string_view text, SceneDocument& out,
                        const DocumentReadOptions& options, std::string* outError,
                        DocumentLoadReport& report)
{
    if (options.registry == nullptr) {
        setError(outError, "legacy v1 scene documents require a component registry to upgrade");
        return false;
    }
    const ComponentRegistry& registry = *options.registry;

    std::string docName;
    std::vector<LegacyNode> nodes;
    std::vector<LightComponent> lights;

    enum class Section : std::uint8_t { Header, Node, Light };
    Section section = Section::Header;
    std::size_t lineNo = 0;
    std::size_t start = 0;
    while (start <= text.size()) {
        ++lineNo;
        const std::size_t end = text.find('\n', start);
        std::string_view line = trim(
            end == std::string_view::npos ? text.substr(start) : text.substr(start, end - start));
        const auto lineErr = [&](const std::string& what) {
            setError(outError, "legacy scene line " + std::to_string(lineNo) + ": " + what);
            return false;
        };
        if (!line.empty() && line.front() != '#') {
            if (line == "[node]") {
                section = Section::Node;
                nodes.emplace_back();
            } else if (line == "[light]") {
                section = Section::Light;
                lights.emplace_back();
            } else {
                const std::size_t eq = line.find('=');
                if (eq == std::string_view::npos) {
                    return lineErr("expected 'key = value'");
                }
                const std::string key = toLower(trim(line.substr(0, eq)));
                const std::string_view val = trim(line.substr(eq + 1));
                if (section == Section::Header) {
                    if (key == "name") {
                        docName = std::string(val);
                    }
                } else if (section == Section::Node) {
                    LegacyNode& n = nodes.back();
                    if (key == "name") {
                        n.name = std::string(val);
                    } else if (key == "parent") {
                        n.parentRef = std::string(val);
                    } else if (key == "position") {
                        double p[3]{};
                        if (!parseNumbers(val, 3, p)) {
                            return lineErr("position expects 3 numbers");
                        }
                        n.position = glm::dvec3(p[0], p[1], p[2]);
                    } else if (key == "rotation") {
                        float q[4]{};
                        if (!parseNumbers(val, 4, q)) {
                            return lineErr("rotation expects w, x, y, z");
                        }
                        n.rotation = glm::quat(q[0], q[1], q[2], q[3]);
                    } else if (key == "euler_deg") {
                        float e[3]{};
                        if (!parseNumbers(val, 3, e)) {
                            return lineErr("euler_deg expects 3 numbers");
                        }
                        // Same conversion the M4-02 cooker used.
                        n.rotation = glm::quat(glm::radians(glm::vec3(e[0], e[1], e[2])));
                    } else if (key == "scale") {
                        float s[3]{};
                        if (!parseNumbers(val, 3, s)) {
                            return lineErr("scale expects 3 numbers");
                        }
                        n.scale = glm::vec3(s[0], s[1], s[2]);
                    } else if (key == "mesh") {
                        n.meshRef = std::string(val);
                    } else if (key == "materials" || key == "material") {
                        for (const auto tok : split(val, ',')) {
                            n.materialRefs.emplace_back(tok);
                        }
                    } else if (key == "audio") {
                        n.audioRef = std::string(val);
                    } else if (key == "light_index") {
                        std::int32_t idx = -1;
                        const auto res = std::from_chars(val.data(), val.data() + val.size(), idx);
                        if (res.ec != std::errc{}) {
                            return lineErr("light_index expects an integer");
                        }
                        n.lightIndex = idx;
                    } else if (key == "casts_shadows") {
                        if (!parseLegacyBool(val, n.castsShadows)) {
                            return lineErr("casts_shadows expects a boolean");
                        }
                    } else if (key == "visible") {
                        if (!parseLegacyBool(val, n.visible)) {
                            return lineErr("visible expects a boolean");
                        }
                    } else {
                        report.warnings.push_back("legacy scene line " + std::to_string(lineNo) +
                                                  ": ignored unknown node key '" + key + "'");
                    }
                } else {
                    LightComponent& l = lights.back();
                    if (key == "type") {
                        const std::string t = toLower(val);
                        l.type = (t == "directional") ? LightType::Directional
                                 : (t == "spot")      ? LightType::Spot
                                                      : LightType::Point;
                    } else if (key == "color") {
                        float c[3]{};
                        if (!parseNumbers(val, 3, c)) {
                            return lineErr("color expects 3 numbers");
                        }
                        l.color = glm::vec3(c[0], c[1], c[2]);
                    } else if (key == "intensity") {
                        if (!parseNumbers(val, 1, &l.intensity)) {
                            return lineErr("intensity expects a number");
                        }
                    } else if (key == "range") {
                        if (!parseNumbers(val, 1, &l.range)) {
                            return lineErr("range expects a number");
                        }
                    } else if (key == "inner_cone_deg") {
                        float d = 20.0f;
                        if (!parseNumbers(val, 1, &d)) {
                            return lineErr("inner_cone_deg expects a number");
                        }
                        l.innerConeRadians = glm::radians(d);
                    } else if (key == "outer_cone_deg") {
                        float d = 35.0f;
                        if (!parseNumbers(val, 1, &d)) {
                            return lineErr("outer_cone_deg expects a number");
                        }
                        l.outerConeRadians = glm::radians(d);
                    } else if (key == "direction") {
                        float d[3]{};
                        if (!parseNumbers(val, 3, d)) {
                            return lineErr("direction expects 3 numbers");
                        }
                        l.direction = glm::vec3(d[0], d[1], d[2]);
                    } else if (key == "casts_shadows") {
                        if (!parseLegacyBool(val, l.castsShadows)) {
                            return lineErr("casts_shadows expects a boolean");
                        }
                    } else {
                        report.warnings.push_back("legacy scene line " + std::to_string(lineNo) +
                                                  ": ignored unknown light key '" + key + "'");
                    }
                }
            }
        }
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }

    const auto resolve = [&](const std::string& ref) -> assets::AssetGuid {
        if (ref.empty()) {
            return assets::AssetGuid::nil();
        }
        if (options.resolveReference) {
            const assets::AssetGuid g = options.resolveReference(ref);
            if (g.valid()) {
                return g;
            }
        }
        const assets::AssetGuid parsed = assets::AssetGuid::parse(ref);
        if (!parsed.valid()) {
            report.warnings.push_back("legacy reference '" + ref + "' could not be resolved");
        }
        return parsed;
    };

    // Names map to the first node that declared them, like the M4-02 cooker.
    std::unordered_map<std::string, std::size_t> byName;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (!nodes[i].name.empty()) {
            byName.emplace(nodes[i].name, i);
        }
    }

    out = SceneDocument{};
    out.kind = DocumentKind::Level;
    out.name = docName;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const LegacyNode& n = nodes[i];
        EntityRecord rec;
        rec.id = static_cast<std::uint64_t>(i) + 1u;

        if (!n.parentRef.empty()) {
            std::int64_t parentIdx = -1;
            if (const auto it = byName.find(n.parentRef); it != byName.end()) {
                parentIdx = static_cast<std::int64_t>(it->second);
            } else {
                std::int64_t v = -1;
                const auto res =
                    std::from_chars(n.parentRef.data(), n.parentRef.data() + n.parentRef.size(), v);
                if (res.ec == std::errc{}) {
                    parentIdx = v;
                }
            }
            if (parentIdx >= 0 && static_cast<std::size_t>(parentIdx) < nodes.size() &&
                static_cast<std::size_t>(parentIdx) != i) {
                rec.parent = {static_cast<std::uint64_t>(parentIdx) + 1u};
            } else {
                report.warnings.push_back("node '" + n.name + "': unresolved parent '" +
                                          n.parentRef + "', made a root");
            }
        }

        if (!n.name.empty()) {
            rec.components.push_back(makeComponentData(registry, "Name", Name{n.name}));
        }
        Transform t;
        t.setPosition(n.position);
        t.setRotation(n.rotation);
        t.setScale(n.scale);
        rec.components.push_back(makeComponentData(registry, "Transform", t));

        if (!n.meshRef.empty()) {
            MeshRendererComponent mr;
            mr.mesh = resolve(n.meshRef);
            for (const std::string& m : n.materialRefs) {
                mr.materials.push_back(resolve(m));
            }
            mr.castsShadows = n.castsShadows;
            mr.visible = n.visible;
            rec.components.push_back(makeComponentData(registry, "MeshRenderer", mr));
        }
        if (!n.audioRef.empty()) {
            AudioEmitterComponent ae;
            ae.clip = resolve(n.audioRef);
            rec.components.push_back(makeComponentData(registry, "AudioEmitter", ae));
        }
        if (n.lightIndex >= 0) {
            if (static_cast<std::size_t>(n.lightIndex) < lights.size()) {
                rec.components.push_back(makeComponentData(
                    registry, "Light", lights[static_cast<std::size_t>(n.lightIndex)]));
            } else {
                report.warnings.push_back("node '" + n.name + "': light_index " +
                                          std::to_string(n.lightIndex) + " out of range");
            }
        }
        out.entities.push_back(std::move(rec));
    }

    report.formatUpgraded = true;
    report.notes.push_back("upgraded document format v1 (declarative .scene) to v" +
                           std::to_string(kSceneDocumentFormatVersion) + ": " +
                           std::to_string(nodes.size()) + " nodes, " +
                           std::to_string(lights.size()) + " lights");
    return true;
}

// ---------------------------------------------------------------------------
// v2 JSON reader
// ---------------------------------------------------------------------------

bool readComponentData(const std::string& type, const json::Value& obj, ComponentData& out,
                       std::string* outError)
{
    if (!obj.isObject()) {
        setError(outError, "component '" + type + "' must be an object");
        return false;
    }
    out.type = type;
    out.version = 1;
    out.properties = json::Value::object();
    for (const auto& [key, value] : obj.members()) {
        if (key == "$version") {
            if (!value.getUInt32(out.version) || out.version == 0u) {
                setError(outError, "component '" + type + "': invalid $version");
                return false;
            }
            continue;
        }
        if (!key.empty() && key.front() == '$') {
            std::string message = "component '";
            message.append(type).append("': unknown metadata key '").append(key).append("'");
            setError(outError, message);
            return false;
        }
        out.properties.set(key, value);
    }
    return true;
}

bool readTarget(const json::Value& obj, IdPath& out, std::string* outError, const char* what)
{
    const json::Value* t = obj.find("target");
    if (t == nullptr || !idPathFromJson(*t, out) || out.empty()) {
        setError(outError, std::string(what) + ": missing or invalid 'target'");
        return false;
    }
    return true;
}

bool readEntityRecord(const json::Value& obj, EntityRecord& rec, std::string* outError)
{
    if (!obj.isObject()) {
        setError(outError, "entity record must be an object");
        return false;
    }
    static const std::set<std::string> kKnown = {
        "id",        "parent",           "components",         "prefab",
        "overrides", "added_components", "removed_components", "removed_entities"};
    for (const auto& member : obj.members()) {
        if (kKnown.count(member.first) == 0u) {
            setError(outError, "entity record has unknown key '" + member.first + "'");
            return false;
        }
    }
    const json::Value* id = obj.find("id");
    if (id == nullptr || !id->getUInt64(rec.id) || rec.id == 0u) {
        setError(outError, "entity record needs a positive integer 'id'");
        return false;
    }
    const std::string where = "entity " + std::to_string(rec.id);
    if (const json::Value* p = obj.find("parent")) {
        if (!idPathFromJson(*p, rec.parent)) {
            setError(outError, where + ": invalid 'parent'");
            return false;
        }
    }
    if (const json::Value* c = obj.find("components")) {
        if (!c->isObject()) {
            setError(outError, where + ": 'components' must be an object");
            return false;
        }
        for (const auto& [type, data] : c->members()) {
            ComponentData cd;
            if (!readComponentData(type, data, cd, outError)) {
                return false;
            }
            rec.components.push_back(std::move(cd));
        }
    }
    if (const json::Value* p = obj.find("prefab")) {
        rec.prefab = p->isString() ? assets::AssetGuid::parse(p->asString()) : assets::AssetGuid{};
        if (!rec.prefab.valid()) {
            setError(outError, where + ": 'prefab' must be a GUID string");
            return false;
        }
    }
    const bool instance = rec.prefab.valid();
    if (instance && !rec.components.empty()) {
        setError(outError, where + ": a prefab instance cannot also list 'components'");
        return false;
    }
    const auto requireInstance = [&](const char* key) {
        if (!instance) {
            setError(outError, where + ": '" + key + "' is only valid on prefab instances");
            return false;
        }
        return true;
    };
    if (const json::Value* o = obj.find("overrides")) {
        if (!requireInstance("overrides") || !o->isArray()) {
            if (instance) {
                setError(outError, where + ": 'overrides' must be an array");
            }
            return false;
        }
        for (const json::Value& item : o->items()) {
            PropertyOverride po;
            if (!item.isObject() || !readTarget(item, po.target, outError, "override")) {
                if (!item.isObject()) {
                    setError(outError, where + ": override must be an object");
                }
                return false;
            }
            const json::Value* comp = item.find("component");
            const json::Value* prop = item.find("property");
            const json::Value* val = item.find("value");
            if (comp == nullptr || !comp->isString() || prop == nullptr || !prop->isString() ||
                val == nullptr) {
                setError(outError, where + ": override needs 'component', 'property', 'value'");
                return false;
            }
            po.component = comp->asString();
            po.property = prop->asString();
            po.value = *val;
            if (const json::Value* cv = item.find("component_version")) {
                if (!cv->getUInt32(po.componentVersion) || po.componentVersion == 0u) {
                    setError(outError, where + ": invalid override component_version");
                    return false;
                }
            }
            rec.overrides.push_back(std::move(po));
        }
    }
    if (const json::Value* a = obj.find("added_components")) {
        if (!requireInstance("added_components") || !a->isArray()) {
            if (instance) {
                setError(outError, where + ": 'added_components' must be an array");
            }
            return false;
        }
        for (const json::Value& item : a->items()) {
            ComponentAddition ca;
            if (!item.isObject() || !readTarget(item, ca.target, outError, "added component")) {
                return false;
            }
            const json::Value* type = item.find("type");
            const json::Value* data = item.find("data");
            if (type == nullptr || !type->isString() || data == nullptr) {
                setError(outError, where + ": added component needs 'type' and 'data'");
                return false;
            }
            if (!readComponentData(type->asString(), *data, ca.component, outError)) {
                return false;
            }
            rec.addedComponents.push_back(std::move(ca));
        }
    }
    if (const json::Value* r = obj.find("removed_components")) {
        if (!requireInstance("removed_components") || !r->isArray()) {
            if (instance) {
                setError(outError, where + ": 'removed_components' must be an array");
            }
            return false;
        }
        for (const json::Value& item : r->items()) {
            ComponentRemoval cr;
            if (!item.isObject() || !readTarget(item, cr.target, outError, "removed component")) {
                return false;
            }
            const json::Value* type = item.find("type");
            if (type == nullptr || !type->isString()) {
                setError(outError, where + ": removed component needs 'type'");
                return false;
            }
            cr.component = type->asString();
            rec.removedComponents.push_back(std::move(cr));
        }
    }
    if (const json::Value* r = obj.find("removed_entities")) {
        if (!requireInstance("removed_entities") || !r->isArray()) {
            if (instance) {
                setError(outError, where + ": 'removed_entities' must be an array");
            }
            return false;
        }
        for (const json::Value& item : r->items()) {
            IdPath p;
            if (!idPathFromJson(item, p) || p.empty()) {
                setError(outError, where + ": invalid removed entity path");
                return false;
            }
            rec.removedEntities.push_back(std::move(p));
        }
    }
    return true;
}

bool readJsonDocument(std::string_view text, SceneDocument& out, const DocumentReadOptions& options,
                      std::string* outError, DocumentLoadReport& report)
{
    json::Value root;
    std::string err;
    if (!json::parse(text, root, &err, options.json)) {
        setError(outError, "scene document JSON: " + err);
        return false;
    }
    if (!root.isObject()) {
        setError(outError, "scene document must be a JSON object");
        return false;
    }
    const json::Value* format = root.find("format");
    if (format == nullptr || !format->isString()) {
        setError(outError, "scene document is missing 'format'");
        return false;
    }
    if (format->asString() == "ge.level") {
        out.kind = DocumentKind::Level;
    } else if (format->asString() == "ge.prefab") {
        out.kind = DocumentKind::Prefab;
    } else {
        setError(outError, "unknown scene document format '" + format->asString() + "'");
        return false;
    }
    std::uint32_t version = 0;
    const json::Value* fv = root.find("format_version");
    if (fv == nullptr || !fv->getUInt32(version)) {
        setError(outError, "scene document is missing 'format_version'");
        return false;
    }
    report.sourceFormatVersion = version;
    if (version > kSceneDocumentFormatVersion) {
        setError(outError, "scene document format_version " + std::to_string(version) +
                               " is newer than this build supports (" +
                               std::to_string(kSceneDocumentFormatVersion) + ")");
        return false;
    }
    if (version < 2u) {
        setError(outError, "JSON scene documents start at format_version 2 (v1 was the "
                           "declarative .scene text format)");
        return false;
    }
    if (const json::Value* n = root.find("name")) {
        if (!n->isString()) {
            setError(outError, "'name' must be a string");
            return false;
        }
        out.name = n->asString();
    }
    const json::Value* ents = root.find("entities");
    if (ents == nullptr || !ents->isArray()) {
        setError(outError, "scene document needs an 'entities' array");
        return false;
    }
    if (ents->size() > kMaxDocumentEntities) {
        setError(outError, "scene document has too many entities");
        return false;
    }
    out.entities.clear();
    out.entities.reserve(ents->size());
    for (const json::Value& e : ents->items()) {
        EntityRecord rec;
        if (!readEntityRecord(e, rec, outError)) {
            return false;
        }
        out.entities.push_back(std::move(rec));
    }
    return true;
}

// Upgrades components and overrides to the registry's current versions.
bool upgradeDocumentComponents(SceneDocument& doc, const DocumentReadOptions& options,
                               std::string* outError, DocumentLoadReport& report)
{
    const ComponentRegistry& registry = *options.registry;
    const auto upgradeData = [&](ComponentData& cd, const std::string& where) -> bool {
        const ComponentTypeInfo* info = registry.find(cd.type);
        if (info == nullptr) {
            if (options.allowUnknownComponents) {
                report.warnings.push_back(where + ": unknown component '" + cd.type + "' kept");
                return true;
            }
            setError(outError, where + ": unknown component '" + cd.type + "'");
            return false;
        }
        if (!info->serializable) {
            setError(outError, where + ": component '" + cd.type + "' is not serializable");
            return false;
        }
        if (cd.version != info->version) {
            std::string err;
            if (!upgradeComponentJson(*info, cd.version, cd.properties, &err)) {
                setError(outError, where + ": " + err);
                return false;
            }
            report.notes.push_back(where + ": upgraded component '" + cd.type + "' v" +
                                   std::to_string(cd.version) + " -> v" +
                                   std::to_string(info->version));
            cd.version = info->version;
            ++report.componentUpgrades;
        }
        // Validate property names and types now, so bad data fails at load time
        // rather than during instantiation.
        for (const auto& [key, value] : cd.properties.members()) {
            const PropertyInfo* p = info->findProperty(key);
            if (p == nullptr) {
                std::string message = where;
                message.append(": component '").append(cd.type).append("' has no property '");
                message.append(key).append("'");
                setError(outError, message);
                return false;
            }
            PropertyValue v;
            std::string err;
            if (!propertyFromJson(*p, value, v, &err)) {
                std::string message = where;
                message.append(": component '").append(cd.type).append("': ").append(err);
                setError(outError, message);
                return false;
            }
        }
        return true;
    };

    for (EntityRecord& rec : doc.entities) {
        const std::string where = "entity " + std::to_string(rec.id);
        for (ComponentData& cd : rec.components) {
            if (!upgradeData(cd, where)) {
                return false;
            }
        }
        for (ComponentAddition& ca : rec.addedComponents) {
            if (!upgradeData(ca.component, where + " added component")) {
                return false;
            }
        }
        for (ComponentRemoval& cr : rec.removedComponents) {
            if (registry.find(cr.component) == nullptr && !options.allowUnknownComponents) {
                setError(outError, where + ": removed unknown component '" + cr.component + "'");
                return false;
            }
        }
        std::vector<PropertyOverride> kept;
        kept.reserve(rec.overrides.size());
        for (PropertyOverride& po : rec.overrides) {
            const ComponentTypeInfo* info = registry.find(po.component);
            if (info == nullptr) {
                if (options.allowUnknownComponents) {
                    kept.push_back(std::move(po));
                    continue;
                }
                setError(outError,
                         where + ": override on unknown component '" + po.component + "'");
                return false;
            }
            if (po.componentVersion != info->version) {
                // Run the component upgrade on a one-property object; the
                // upgrade may rename the property or convert its value.
                json::Value wrapper = json::Value::object();
                wrapper.set(po.property, po.value);
                std::string err;
                if (!upgradeComponentJson(*info, po.componentVersion, wrapper, &err)) {
                    setError(outError, std::string(where).append(": override ").append(err));
                    return false;
                }
                if (wrapper.size() != 1u) {
                    report.warnings.push_back(where + ": override " + po.component + "." +
                                              po.property +
                                              " no longer maps to one property "
                                              "after upgrade; dropped");
                    ++report.droppedOverrides;
                    continue;
                }
                po.property = wrapper.members().front().first;
                po.value = wrapper.members().front().second;
                po.componentVersion = info->version;
                ++report.componentUpgrades;
            }
            const PropertyInfo* p = info->findProperty(po.property);
            PropertyValue v;
            std::string err;
            if (p == nullptr || !propertyFromJson(*p, po.value, v, &err)) {
                setError(outError, where + ": override " + po.component + "." + po.property +
                                       (p == nullptr ? " names no property" : ": " + err));
                return false;
            }
            kept.push_back(std::move(po));
        }
        rec.overrides = std::move(kept);
    }
    return true;
}

json::Value componentDataToJson(const ComponentData& cd)
{
    json::Value obj = json::Value::object();
    obj.set("$version", json::Value::fromUInt(cd.version));
    for (const auto& [key, value] : cd.properties.members()) {
        obj.set(key, value);
    }
    return obj;
}

std::size_t propertyOrder(const ComponentRegistry* registry, const std::string& component,
                          const std::string& property)
{
    if (registry != nullptr) {
        if (const ComponentTypeInfo* info = registry->find(component)) {
            const std::size_t idx = info->propertyIndex(property);
            if (idx != static_cast<std::size_t>(-1)) {
                return idx;
            }
        }
    }
    return static_cast<std::size_t>(-1);
}

// Orders component properties by declaration (when the type is known) so the
// writer output does not depend on how the JSON object was built.
void canonicalizeProperties(ComponentData& cd, const ComponentRegistry* registry)
{
    auto& members = cd.properties.members();
    const ComponentTypeInfo* info = registry != nullptr ? registry->find(cd.type) : nullptr;
    std::stable_sort(members.begin(), members.end(),
                     [info](const json::Value::Member& a, const json::Value::Member& b) {
                         if (info != nullptr) {
                             const std::size_t ia = info->propertyIndex(a.first);
                             const std::size_t ib = info->propertyIndex(b.first);
                             if (ia != ib) {
                                 return ia < ib;
                             }
                         }
                         return a.first < b.first;
                     });
}

} // namespace

std::string_view documentKindFormatName(DocumentKind kind) noexcept
{
    return kind == DocumentKind::Prefab ? "ge.prefab" : "ge.level";
}

const ComponentData* EntityRecord::findComponent(std::string_view type) const noexcept
{
    for (const ComponentData& cd : components) {
        if (cd.type == type) {
            return &cd;
        }
    }
    return nullptr;
}

ComponentData* EntityRecord::findComponent(std::string_view type) noexcept
{
    for (ComponentData& cd : components) {
        if (cd.type == type) {
            return &cd;
        }
    }
    return nullptr;
}

const EntityRecord* SceneDocument::findEntity(std::uint64_t id) const noexcept
{
    for (const EntityRecord& rec : entities) {
        if (rec.id == id) {
            return &rec;
        }
    }
    return nullptr;
}

std::uint64_t SceneDocument::maxEntityId() const noexcept
{
    std::uint64_t maxId = 0;
    for (const EntityRecord& rec : entities) {
        maxId = std::max(maxId, rec.id);
    }
    return maxId;
}

std::uint64_t SceneDocument::rootId() const noexcept
{
    std::uint64_t root = 0;
    for (const EntityRecord& rec : entities) {
        if (rec.parent.empty()) {
            if (root != 0u) {
                return 0;
            }
            root = rec.id;
        }
    }
    return root;
}

std::vector<assets::AssetGuid>
SceneDocument::referencedAssets(const ComponentRegistry* registry) const
{
    std::set<assets::AssetGuid> out;
    const auto scanData = [&](const ComponentData& cd) {
        const ComponentTypeInfo* info = registry != nullptr ? registry->find(cd.type) : nullptr;
        for (const auto& [key, value] : cd.properties.members()) {
            const PropertyInfo* p = info != nullptr ? info->findProperty(key) : nullptr;
            if (p != nullptr && p->type != PropertyType::AssetRef &&
                p->type != PropertyType::AssetRefList) {
                continue;
            }
            const auto take = [&out](const json::Value& v) {
                if (v.isString()) {
                    const assets::AssetGuid g = assets::AssetGuid::parse(v.asString());
                    if (g.valid()) {
                        out.insert(g);
                    }
                }
            };
            if (value.isArray()) {
                for (const json::Value& item : value.items()) {
                    take(item);
                }
            } else if (p != nullptr) {
                take(value);
            }
        }
    };
    for (const EntityRecord& rec : entities) {
        if (rec.prefab.valid()) {
            out.insert(rec.prefab);
        }
        for (const ComponentData& cd : rec.components) {
            scanData(cd);
        }
        for (const ComponentAddition& ca : rec.addedComponents) {
            scanData(ca.component);
        }
        for (const PropertyOverride& po : rec.overrides) {
            ComponentData tmp;
            tmp.type = po.component;
            tmp.properties.set(po.property, po.value);
            scanData(tmp);
        }
    }
    return {out.begin(), out.end()};
}

bool isLegacySceneDocument(std::string_view text) noexcept
{
    for (const char c : text) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            continue;
        }
        return c != '{';
    }
    return true; // empty text is a valid (empty) legacy document
}

bool readSceneDocument(std::string_view text, SceneDocument& outDocument,
                       const DocumentReadOptions& options, std::string* outError,
                       DocumentLoadReport* outReport)
{
    DocumentLoadReport report;
    SceneDocument doc;
    if (isLegacySceneDocument(text)) {
        report.sourceFormatVersion = kLegacySceneDocumentFormatVersion;
        if (!readLegacyDocument(text, doc, options, outError, report)) {
            return false;
        }
    } else if (!readJsonDocument(text, doc, options, outError, report)) {
        return false;
    }
    if (options.registry != nullptr && !upgradeDocumentComponents(doc, options, outError, report)) {
        return false;
    }
    canonicalizeSceneDocument(doc, options.registry);
    if (!validateSceneDocument(doc, options.allowUnknownComponents ? nullptr : options.registry,
                               outError)) {
        return false;
    }
    outDocument = std::move(doc);
    if (outReport != nullptr) {
        *outReport = std::move(report);
    }
    return true;
}

void canonicalizeSceneDocument(SceneDocument& document, const ComponentRegistry* registry)
{
    std::stable_sort(document.entities.begin(), document.entities.end(),
                     [](const EntityRecord& a, const EntityRecord& b) { return a.id < b.id; });
    for (EntityRecord& rec : document.entities) {
        std::stable_sort(
            rec.components.begin(), rec.components.end(),
            [](const ComponentData& a, const ComponentData& b) { return a.type < b.type; });
        for (ComponentData& cd : rec.components) {
            canonicalizeProperties(cd, registry);
        }
        std::stable_sort(rec.overrides.begin(), rec.overrides.end(),
                         [registry](const PropertyOverride& a, const PropertyOverride& b) {
                             if (a.target != b.target) {
                                 return a.target < b.target;
                             }
                             if (a.component != b.component) {
                                 return a.component < b.component;
                             }
                             const std::size_t ia =
                                 propertyOrder(registry, a.component, a.property);
                             const std::size_t ib =
                                 propertyOrder(registry, b.component, b.property);
                             if (ia != ib) {
                                 return ia < ib;
                             }
                             return a.property < b.property;
                         });
        std::stable_sort(rec.addedComponents.begin(), rec.addedComponents.end(),
                         [](const ComponentAddition& a, const ComponentAddition& b) {
                             if (a.target != b.target) {
                                 return a.target < b.target;
                             }
                             return a.component.type < b.component.type;
                         });
        for (ComponentAddition& ca : rec.addedComponents) {
            canonicalizeProperties(ca.component, registry);
        }
        std::stable_sort(rec.removedComponents.begin(), rec.removedComponents.end(),
                         [](const ComponentRemoval& a, const ComponentRemoval& b) {
                             if (a.target != b.target) {
                                 return a.target < b.target;
                             }
                             return a.component < b.component;
                         });
        std::sort(rec.removedEntities.begin(), rec.removedEntities.end());
        rec.removedEntities.erase(
            std::unique(rec.removedEntities.begin(), rec.removedEntities.end()),
            rec.removedEntities.end());
    }
}

bool validateSceneDocument(const SceneDocument& document, const ComponentRegistry* registry,
                           std::string* outError)
{
    std::unordered_set<std::uint64_t> ids;
    for (const EntityRecord& rec : document.entities) {
        if (rec.id == 0u) {
            setError(outError, "entity id 0 is reserved");
            return false;
        }
        if (!ids.insert(rec.id).second) {
            setError(outError, "duplicate entity id " + std::to_string(rec.id));
            return false;
        }
    }
    const auto validPath = [](const IdPath& p) {
        return p.size() <= kMaxIdPathLength &&
               std::none_of(p.begin(), p.end(), [](std::uint64_t v) { return v == 0u; });
    };
    std::unordered_map<std::uint64_t, std::uint64_t> plainParent;
    for (const EntityRecord& rec : document.entities) {
        const std::string where = "entity " + std::to_string(rec.id);
        if (!validPath(rec.parent)) {
            setError(outError, where + ": invalid parent path");
            return false;
        }
        if (!rec.parent.empty()) {
            if (ids.count(rec.parent.front()) == 0u) {
                setError(outError, where + ": parent " + idPathToString(rec.parent) +
                                       " does not exist in this document");
                return false;
            }
            if (rec.parent.front() == rec.id) {
                setError(outError, where + ": entity is its own parent");
                return false;
            }
            if (rec.parent.size() == 1u) {
                plainParent[rec.id] = rec.parent.front();
            } else {
                const EntityRecord* owner = document.findEntity(rec.parent.front());
                if (owner == nullptr || !owner->isPrefabInstance()) {
                    setError(outError, where + ": parent path " + idPathToString(rec.parent) +
                                           " goes through an entity that is not a prefab "
                                           "instance");
                    return false;
                }
            }
        }
        for (const auto& po : rec.overrides) {
            if (po.target.empty() || !validPath(po.target)) {
                setError(outError, where + ": invalid override target");
                return false;
            }
        }
        for (const auto& p : rec.removedEntities) {
            if (!validPath(p)) {
                setError(outError, where + ": invalid removed entity path");
                return false;
            }
        }
        std::set<std::string> seen;
        for (const ComponentData& cd : rec.components) {
            if (!seen.insert(cd.type).second) {
                setError(outError, where + ": duplicate component '" + cd.type + "'");
                return false;
            }
            if (registry != nullptr && registry->find(cd.type) == nullptr) {
                setError(outError, where + ": unknown component '" + cd.type + "'");
                return false;
            }
        }
    }
    // Cycles through plain parent links (a parent chain that loops forever).
    for (const auto& [child, parent] : plainParent) {
        std::uint64_t cur = parent;
        std::size_t guard = 0;
        while (guard++ <= plainParent.size()) {
            if (cur == child) {
                setError(outError, "entity " + std::to_string(child) + " is its own ancestor");
                return false;
            }
            const auto it = plainParent.find(cur);
            if (it == plainParent.end()) {
                break;
            }
            cur = it->second;
        }
    }
    if (document.kind == DocumentKind::Prefab && !document.entities.empty() &&
        document.rootId() == 0u) {
        setError(outError, "a prefab document must have exactly one root entity");
        return false;
    }
    return true;
}

std::string writeSceneDocument(const SceneDocument& document, const ComponentRegistry* registry)
{
    SceneDocument doc = document;
    canonicalizeSceneDocument(doc, registry);

    json::Value root = json::Value::object();
    root.set("format", json::Value::string(std::string(documentKindFormatName(doc.kind))));
    root.set("format_version", json::Value::fromUInt(kSceneDocumentFormatVersion));
    root.set("name", json::Value::string(doc.name));
    json::Value ents = json::Value::array();
    for (const EntityRecord& rec : doc.entities) {
        json::Value e = json::Value::object();
        e.set("id", json::Value::fromUInt(rec.id));
        e.set("parent", idPathToJson(rec.parent));
        if (rec.isPrefabInstance()) {
            e.set("prefab", json::Value::string(rec.prefab.toString()));
            if (!rec.overrides.empty()) {
                json::Value arr = json::Value::array();
                for (const PropertyOverride& po : rec.overrides) {
                    json::Value o = json::Value::object();
                    o.set("target", idPathToJson(po.target));
                    o.set("component", json::Value::string(po.component));
                    o.set("component_version", json::Value::fromUInt(po.componentVersion));
                    o.set("property", json::Value::string(po.property));
                    o.set("value", po.value);
                    arr.push(std::move(o));
                }
                e.set("overrides", std::move(arr));
            }
            if (!rec.addedComponents.empty()) {
                json::Value arr = json::Value::array();
                for (const ComponentAddition& ca : rec.addedComponents) {
                    json::Value o = json::Value::object();
                    o.set("target", idPathToJson(ca.target));
                    o.set("type", json::Value::string(ca.component.type));
                    o.set("data", componentDataToJson(ca.component));
                    arr.push(std::move(o));
                }
                e.set("added_components", std::move(arr));
            }
            if (!rec.removedComponents.empty()) {
                json::Value arr = json::Value::array();
                for (const ComponentRemoval& cr : rec.removedComponents) {
                    json::Value o = json::Value::object();
                    o.set("target", idPathToJson(cr.target));
                    o.set("type", json::Value::string(cr.component));
                    arr.push(std::move(o));
                }
                e.set("removed_components", std::move(arr));
            }
            if (!rec.removedEntities.empty()) {
                json::Value arr = json::Value::array();
                for (const IdPath& p : rec.removedEntities) {
                    arr.push(idPathToJson(p));
                }
                e.set("removed_entities", std::move(arr));
            }
        } else {
            json::Value comps = json::Value::object();
            for (const ComponentData& cd : rec.components) {
                comps.set(cd.type, componentDataToJson(cd));
            }
            e.set("components", std::move(comps));
        }
        ents.push(std::move(e));
    }
    root.set("entities", std::move(ents));
    return json::write(root);
}

bool loadSceneDocumentFile(const std::filesystem::path& path, SceneDocument& outDocument,
                           const DocumentReadOptions& options, std::string* outError,
                           DocumentLoadReport* outReport)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        setError(outError, "cannot open scene document: " + path.string());
        return false;
    }
    const std::streamoff size = file.tellg();
    if (size < 0 || static_cast<std::uintmax_t>(size) > options.json.maxInputBytes) {
        setError(outError, "scene document too large or unreadable: " + path.string());
        return false;
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    file.seekg(0, std::ios::beg);
    if (size > 0 && !file.read(text.data(), size)) {
        setError(outError, "short read: " + path.string());
        return false;
    }
    std::string err;
    if (!readSceneDocument(text, outDocument, options, &err, outReport)) {
        setError(outError, path.filename().string() + ": " + err);
        return false;
    }
    return true;
}

bool saveSceneDocumentFile(const std::filesystem::path& path, const SceneDocument& document,
                           const ComponentRegistry* registry, std::string* outError)
{
    const std::string text = writeSceneDocument(document, registry);
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
        if (!file) {
            setError(outError, "cannot write: " + tmp.string());
            return false;
        }
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!file) {
            setError(outError, "write failed: " + tmp.string());
            return false;
        }
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        setError(outError, "rename failed for " + path.string() + ": " + ec.message());
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

json::Value idPathToJson(const IdPath& path)
{
    json::Value arr = json::Value::array();
    for (const std::uint64_t id : path) {
        arr.push(json::Value::fromUInt(id));
    }
    return arr;
}

bool idPathFromJson(const json::Value& value, IdPath& outPath)
{
    if (!value.isArray() || value.size() > kMaxIdPathLength) {
        return false;
    }
    IdPath path;
    path.reserve(value.size());
    for (const json::Value& item : value.items()) {
        std::uint64_t id = 0;
        if (!item.getUInt64(id) || id == 0u) {
            return false;
        }
        path.push_back(id);
    }
    outPath = std::move(path);
    return true;
}

std::string idPathToString(const IdPath& path)
{
    std::string out;
    for (std::size_t i = 0; i < path.size(); ++i) {
        if (i != 0u) {
            out.push_back('/');
        }
        out += std::to_string(path[i]);
    }
    return out;
}

bool idPathFromString(std::string_view text, IdPath& outPath)
{
    IdPath path;
    for (const auto part : split(text, '/')) {
        std::uint64_t id = 0;
        const auto res = std::from_chars(part.data(), part.data() + part.size(), id);
        if (res.ec != std::errc{} || res.ptr != part.data() + part.size() || id == 0u) {
            return false;
        }
        path.push_back(id);
    }
    if (path.empty() || path.size() > kMaxIdPathLength) {
        return false;
    }
    outPath = std::move(path);
    return true;
}

} // namespace ge::scene
