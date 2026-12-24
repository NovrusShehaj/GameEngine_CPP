// tools/geeditor/src/editor_script.cpp (M4-05)
#include "editor/editor_script.h"

#include "core/json.h"

#include <charconv>
#include <cmath>
#include <fstream>
#include <functional>
#include <sstream>
#include <vector>

namespace ge::editor
{

namespace
{

std::vector<std::string> tokenize(std::string_view line)
{
    // Whitespace-separated; a token starting with [ { or " extends to the end of
    // the line so JSON values can contain spaces.
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
        }
        if (i >= line.size()) {
            break;
        }
        if (line[i] == '[' || line[i] == '{' || line[i] == '"') {
            std::string_view rest = line.substr(i);
            while (!rest.empty() && (rest.back() == ' ' || rest.back() == '\r')) {
                rest.remove_suffix(1);
            }
            out.emplace_back(rest);
            break;
        }
        std::size_t j = i;
        while (j < line.size() && line[j] != ' ' && line[j] != '\t') {
            ++j;
        }
        out.emplace_back(line.substr(i, j - i));
        i = j;
    }
    return out;
}

bool parseVec3(std::string_view text, glm::dvec3& out)
{
    double v[3]{};
    std::size_t start = 0;
    for (int k = 0; k < 3; ++k) {
        const std::size_t comma = text.find(',', start);
        const std::string_view part = comma == std::string_view::npos
                                          ? text.substr(start)
                                          : text.substr(start, comma - start);
        const auto res = std::from_chars(part.data(), part.data() + part.size(), v[k]);
        if (res.ec != std::errc{}) {
            return false;
        }
        if (comma == std::string_view::npos && k < 2) {
            return false;
        }
        start = comma + 1;
    }
    out = glm::dvec3(v[0], v[1], v[2]);
    return true;
}

bool splitProperty(std::string_view text, std::string& component, std::string& property)
{
    const std::size_t dot = text.find('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 >= text.size()) {
        return false;
    }
    component = std::string(text.substr(0, dot));
    property = std::string(text.substr(dot + 1));
    return true;
}

std::string option(const std::vector<std::string>& tokens, const std::string& key)
{
    for (const std::string& t : tokens) {
        if (t.size() > key.size() && t.compare(0, key.size() + 1, key + "=") == 0) {
            return t.substr(key.size() + 1);
        }
    }
    return {};
}

} // namespace

bool EditorScript::parsePath(std::string_view text, IdPath& out) const
{
    if (text == "$last") {
        out = m_last;
        return !out.empty();
    }
    return scene::idPathFromString(text, out);
}

bool EditorScript::executeLine(std::string_view line, std::string& output)
{
    output.clear();
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
        line.remove_prefix(1);
    }
    if (line.empty() || line.front() == '#') {
        return true;
    }
    const std::vector<std::string> t = tokenize(line);
    const std::string& cmd = t[0];
    std::string err;
    const auto fail = [&](std::string message) {
        output = cmd + ": " + std::move(message);
        return false;
    };
    const auto needArgs = [&](std::size_t n) { return t.size() >= n + 1u; };
    IdPath path;
    const auto pathArg = [&](std::size_t i) -> bool {
        return i < t.size() && parsePath(t[i], path);
    };

    if (cmd == "help") {
        output = "commands: new_level new_prefab open save create delete duplicate rename parent "
                 "add remove set revert instantiate place make_prefab select clear_selection "
                 "undo redo cook play tick stop print list echo assert_eq assert_count "
                 "assert_dirty assert_file_eq";
        return true;
    }
    if (cmd == "echo") {
        output = std::string(line.substr(std::min<std::size_t>(5, line.size())));
        return true;
    }
    if (cmd == "new_level" || cmd == "new_prefab") {
        m_ctx.newDocument(cmd == "new_level" ? scene::DocumentKind::Level
                                             : scene::DocumentKind::Prefab,
                          needArgs(1) ? t[1] : "Untitled");
        output = "new " + std::string(cmd == "new_level" ? "level" : "prefab");
        return true;
    }
    if (cmd == "open") {
        if (!needArgs(1) || !m_ctx.openDocument(t[1], &err)) {
            return fail(err.empty() ? "usage: open <file>" : err);
        }
        output = "opened " + m_ctx.documentPath().string();
        return true;
    }
    if (cmd == "save") {
        const bool ok = needArgs(1) ? m_ctx.saveDocumentAs(t[1], &err) : m_ctx.saveDocument(&err);
        if (!ok) {
            return fail(err);
        }
        output = "saved " + m_ctx.documentPath().string();
        return true;
    }
    if (cmd == "create") {
        if (!needArgs(1)) {
            return fail("usage: create <name> [parent=<path>] [with=<Component,...>]");
        }
        IdPath parent;
        if (const std::string p = option(t, "parent"); !p.empty() && !parsePath(p, parent)) {
            return fail("bad parent path");
        }
        std::vector<std::string> comps;
        if (std::string w = option(t, "with"); !w.empty()) {
            std::size_t s = 0;
            while (s <= w.size()) {
                const std::size_t c = w.find(',', s);
                comps.push_back(w.substr(s, c == std::string::npos ? std::string::npos : c - s));
                if (c == std::string::npos) {
                    break;
                }
                s = c + 1;
            }
        }
        if (!m_ctx.createEntity(t[1], parent, comps, &m_last, &err)) {
            return fail(err);
        }
        output = scene::idPathToString(m_last);
        return true;
    }
    if (cmd == "delete") {
        std::vector<IdPath> paths;
        for (std::size_t i = 1; i < t.size(); ++i) {
            if (!pathArg(i)) {
                return fail("bad path '" + t[i] + "'");
            }
            paths.push_back(path);
        }
        if (paths.empty() || !m_ctx.deleteEntities(paths, &err)) {
            return fail(err.empty() ? "usage: delete <path>..." : err);
        }
        output = "deleted " + std::to_string(paths.size());
        return true;
    }
    if (cmd == "duplicate") {
        std::vector<IdPath> copies;
        if (!pathArg(1) || !m_ctx.duplicateEntities({path}, &copies, &err)) {
            return fail(err.empty() ? "usage: duplicate <path>" : err);
        }
        m_last = copies.front();
        output = scene::idPathToString(m_last);
        return true;
    }
    if (cmd == "rename") {
        if (!pathArg(1) || !needArgs(2) || !m_ctx.renameEntity(path, t[2], &err)) {
            return fail(err.empty() ? "usage: rename <path> <name>" : err);
        }
        output = "renamed";
        return true;
    }
    if (cmd == "parent") {
        IdPath parent;
        if (!pathArg(1) || !needArgs(2) || (t[2] != "root" && !parsePath(t[2], parent))) {
            return fail("usage: parent <path> <parentPath|root> [keep_world=0|1]");
        }
        const bool keep = option(t, "keep_world") != "0";
        if (!m_ctx.reparentEntity(path, parent, keep, &err)) {
            return fail(err);
        }
        output = "reparented";
        return true;
    }
    if (cmd == "add" || cmd == "remove") {
        if (!pathArg(1) || !needArgs(2)) {
            return fail("usage: " + cmd + " <path> <Component>");
        }
        const bool ok = cmd == "add" ? m_ctx.addComponent(path, t[2], &err)
                                     : m_ctx.removeComponent(path, t[2], &err);
        if (!ok) {
            return fail(err);
        }
        output = cmd == "add" ? "added " + t[2] : "removed " + t[2];
        return true;
    }
    if (cmd == "set" || cmd == "assert_eq") {
        std::string comp;
        std::string prop;
        json::Value value;
        if (!pathArg(1) || !needArgs(3) || !splitProperty(t[2], comp, prop) ||
            !json::parse(t[3], value, &err)) {
            return fail(err.empty() ? "usage: " + cmd + " <path> <Component>.<property> <json>"
                                    : err);
        }
        if (cmd == "set") {
            if (!m_ctx.setPropertyJson(path, comp, prop, value, &err)) {
                return fail(err);
            }
            output = "set " + t[2];
            return true;
        }
        const scene::ComponentTypeInfo* info = m_ctx.registry().find(comp);
        const scene::PropertyInfo* p = info != nullptr ? info->findProperty(prop) : nullptr;
        scene::PropertyValue expected;
        scene::PropertyValue actual;
        if (p == nullptr || !scene::propertyFromJson(*p, value, expected, &err) ||
            !m_ctx.getProperty(path, comp, prop, actual, &err)) {
            return fail(err.empty() ? "unknown property" : err);
        }
        if (!scene::valuesEqual(expected, actual)) {
            return fail("expected " + scene::propertyValueToString(*p, expected) + ", got " +
                        scene::propertyValueToString(*p, actual));
        }
        output = "ok";
        return true;
    }
    if (cmd == "revert") {
        std::string comp;
        std::string prop;
        if (!pathArg(1) || !needArgs(2) || !splitProperty(t[2], comp, prop) ||
            !m_ctx.revertProperty(path, comp, prop, &err)) {
            return fail(err.empty() ? "usage: revert <path> <Component>.<property>" : err);
        }
        output = "reverted";
        return true;
    }
    if (cmd == "instantiate" || cmd == "place") {
        if (!needArgs(1)) {
            return fail("usage: " + cmd + " <asset> [at=x,y,z]");
        }
        const assets::AssetGuid asset = m_ctx.resolveAsset(t[1]);
        if (!asset.valid()) {
            return fail("unknown asset '" + t[1] + "'");
        }
        glm::dvec3 at(0.0);
        if (const std::string a = option(t, "at"); !a.empty() && !parseVec3(a, at)) {
            return fail("bad at=x,y,z");
        }
        IdPath parent;
        if (const std::string p = option(t, "parent"); !p.empty() && !parsePath(p, parent)) {
            return fail("bad parent path");
        }
        const bool ok = cmd == "place" ? m_ctx.placeAsset(asset, at, &m_last, &err)
                                       : m_ctx.instantiatePrefab(asset, parent, at, &m_last, &err);
        if (!ok) {
            return fail(err);
        }
        output = scene::idPathToString(m_last);
        return true;
    }
    if (cmd == "make_prefab") {
        if (!pathArg(1) || !needArgs(2) ||
            !m_ctx.createPrefabFromEntity(path, t[2], &m_last, &err)) {
            return fail(err.empty() ? "usage: make_prefab <path> <file.prefab>" : err);
        }
        output = scene::idPathToString(m_last);
        return true;
    }
    if (cmd == "select") {
        if (!pathArg(1) || !m_ctx.findEntity(path).isValid()) {
            return fail("no such entity");
        }
        m_ctx.select(path);
        output = "selected";
        return true;
    }
    if (cmd == "clear_selection") {
        m_ctx.clearSelection();
        return true;
    }
    if (cmd == "undo" || cmd == "redo") {
        int n = 1;
        if (needArgs(1)) {
            std::from_chars(t[1].data(), t[1].data() + t[1].size(), n);
        }
        for (int i = 0; i < n; ++i) {
            const bool ok = cmd == "undo" ? m_ctx.undo(&err) : m_ctx.redo(&err);
            if (!ok) {
                return fail(err.empty() ? "nothing to " + cmd : err);
            }
        }
        output = cmd + " x" + std::to_string(n);
        return true;
    }
    if (cmd == "cook") {
        const cook::CookSummary s = m_ctx.cook(needArgs(1) && t[1] == "force");
        if (!s.success) {
            return fail(s.errors.empty() ? "cook failed" : s.errors.front());
        }
        output = "cooked " + std::to_string(s.cookedAssets) + ", up to date " +
                 std::to_string(s.upToDateAssets);
        return true;
    }
    if (cmd == "play") {
        if (!m_ctx.beginPlay(&err)) {
            return fail(err);
        }
        output = "playing";
        return true;
    }
    if (cmd == "tick") {
        double seconds = 0.0;
        if (!needArgs(1) ||
            std::from_chars(t[1].data(), t[1].data() + t[1].size(), seconds).ec != std::errc{}) {
            return fail("usage: tick <seconds>");
        }
        // Fixed 60 Hz steps, like the runtime loop.
        const int steps = static_cast<int>(std::round(seconds * 60.0));
        for (int i = 0; i < steps; ++i) {
            m_ctx.tick(1.0 / 60.0);
        }
        output = "ticked " + std::to_string(steps);
        return true;
    }
    if (cmd == "stop") {
        m_ctx.endPlay();
        output = "stopped";
        return true;
    }
    if (cmd == "list") {
        std::ostringstream os;
        std::function<void(const IdPath&, int)> walk = [&](const IdPath& p, int depth) {
            os << std::string(static_cast<std::size_t>(depth) * 2u, ' ') << scene::idPathToString(p)
               << " " << m_ctx.displayName(p) << "\n";
            for (const IdPath& c : m_ctx.childrenOf(p)) {
                walk(c, depth + 1);
            }
        };
        for (const IdPath& r : m_ctx.rootEntities()) {
            walk(r, 0);
        }
        output = os.str();
        return true;
    }
    if (cmd == "print") {
        if (!pathArg(1)) {
            return fail("usage: print <path>");
        }
        const Entity e = m_ctx.findEntity(path);
        if (!e.isValid()) {
            return fail("no such entity");
        }
        json::Value obj = json::Value::object();
        for (const auto* info : m_ctx.registry().sortedSerializableTypes()) {
            if (const void* c = info->getConst(m_ctx.activeScene().ecs(), e)) {
                obj.set(info->name, scene::componentToJson(*info, c));
            }
        }
        output = json::write(obj);
        return true;
    }
    if (cmd == "assert_count") {
        std::size_t expected = 0;
        if (!needArgs(1) ||
            std::from_chars(t[1].data(), t[1].data() + t[1].size(), expected).ec != std::errc{}) {
            return fail("usage: assert_count <n>");
        }
        std::size_t count = 0;
        std::function<void(const IdPath&)> walk = [&](const IdPath& p) {
            ++count;
            for (const IdPath& c : m_ctx.childrenOf(p)) {
                walk(c);
            }
        };
        for (const IdPath& r : m_ctx.rootEntities()) {
            walk(r);
        }
        if (count != expected) {
            return fail("expected " + std::to_string(expected) + " entities, found " +
                        std::to_string(count));
        }
        output = "ok";
        return true;
    }
    if (cmd == "assert_dirty") {
        const bool want = needArgs(1) && t[1] == "1";
        if (m_ctx.isDirty() != want) {
            return fail(std::string("document is ") + (m_ctx.isDirty() ? "dirty" : "clean"));
        }
        output = "ok";
        return true;
    }
    if (cmd == "assert_file_eq") {
        if (!needArgs(2)) {
            return fail("usage: assert_file_eq <a> <b>");
        }
        const auto read = [this](const std::string& f) {
            const std::filesystem::path p = std::filesystem::path(f).is_absolute()
                                                ? std::filesystem::path(f)
                                                : m_ctx.config().projectRoot / f;
            std::ifstream in(p, std::ios::binary);
            std::stringstream ss;
            ss << in.rdbuf();
            return ss.str();
        };
        const std::string a = read(t[1]);
        const std::string b = read(t[2]);
        if (a.empty() || a != b) {
            return fail(a.empty() ? "cannot read " + t[1] : "files differ");
        }
        output = "identical (" + std::to_string(a.size()) + " bytes)";
        return true;
    }
    return fail("unknown command (try 'help')");
}

bool EditorScript::runFile(const std::filesystem::path& file, std::string& log)
{
    std::ifstream in(file);
    if (!in) {
        log += "cannot open script " + file.string() + "\n";
        return false;
    }
    std::string line;
    std::size_t lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        std::string out;
        const bool ok = executeLine(line, out);
        if (!out.empty()) {
            log += (ok ? "  " : "! ") + std::to_string(lineNo) + ": " + out + "\n";
        }
        if (!ok) {
            return false;
        }
    }
    return true;
}

} // namespace ge::editor
