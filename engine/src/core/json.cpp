// engine/src/core/json.cpp (M4-04)
#include "core/json.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <system_error>

namespace ge::json
{

// ===========================================================================
// Value
// ===========================================================================

Value::Value(const Value& other)
    : m_type(other.m_type), m_bool(other.m_bool), m_text(other.m_text), m_items(other.m_items),
      m_members(other.m_members)
{
}

Value& Value::operator=(const Value& other)
{
    if (this != &other) {
        Value copy(other);
        *this = std::move(copy);
    }
    return *this;
}

Value Value::null()
{
    return Value{};
}

Value Value::boolean(bool value)
{
    Value v;
    v.m_type = Type::Bool;
    v.m_bool = value;
    return v;
}

Value Value::string(std::string value)
{
    Value v;
    v.m_type = Type::String;
    v.m_text = std::move(value);
    return v;
}

Value Value::array()
{
    Value v;
    v.m_type = Type::Array;
    return v;
}

Value Value::object()
{
    Value v;
    v.m_type = Type::Object;
    return v;
}

Value Value::numberLexeme(std::string lexeme)
{
    Value v;
    v.m_type = Type::Number;
    v.m_text = std::move(lexeme);
    return v;
}

Value Value::fromFloat(float value)
{
    if (!std::isfinite(value)) {
        return null();
    }
    std::array<char, 64> buf{};
    const auto res = std::to_chars(buf.data(), buf.data() + buf.size(), value);
    return numberLexeme(std::string(buf.data(), res.ptr));
}

Value Value::fromDouble(double value)
{
    if (!std::isfinite(value)) {
        return null();
    }
    std::array<char, 64> buf{};
    const auto res = std::to_chars(buf.data(), buf.data() + buf.size(), value);
    return numberLexeme(std::string(buf.data(), res.ptr));
}

Value Value::fromInt(std::int64_t value)
{
    std::array<char, 32> buf{};
    const auto res = std::to_chars(buf.data(), buf.data() + buf.size(), value);
    return numberLexeme(std::string(buf.data(), res.ptr));
}

Value Value::fromUInt(std::uint64_t value)
{
    std::array<char, 32> buf{};
    const auto res = std::to_chars(buf.data(), buf.data() + buf.size(), value);
    return numberLexeme(std::string(buf.data(), res.ptr));
}

bool Value::asBool(bool fallback) const noexcept
{
    return m_type == Type::Bool ? m_bool : fallback;
}

const std::string& Value::asString() const noexcept
{
    static const std::string kEmpty;
    return m_type == Type::String ? m_text : kEmpty;
}

const std::string& Value::numberText() const noexcept
{
    static const std::string kEmpty;
    return m_type == Type::Number ? m_text : kEmpty;
}

namespace
{

bool isIntegerLexeme(std::string_view text) noexcept
{
    return text.find_first_of(".eE") == std::string_view::npos;
}

template <typename T>
bool parseIntegral(std::string_view text, T& out) noexcept
{
    if (text.empty() || !isIntegerLexeme(text)) {
        return false;
    }
    T value{};
    const auto res = std::from_chars(text.data(), text.data() + text.size(), value);
    if (res.ec != std::errc{} || res.ptr != text.data() + text.size()) {
        return false;
    }
    out = value;
    return true;
}

template <typename T>
bool parseFloating(std::string_view text, T& out) noexcept
{
    if (text.empty()) {
        return false;
    }
    T value{};
    const auto res =
        std::from_chars(text.data(), text.data() + text.size(), value, std::chars_format::general);
    if (res.ec != std::errc{} || res.ptr != text.data() + text.size() || !std::isfinite(value)) {
        return false;
    }
    out = value;
    return true;
}

} // namespace

bool Value::getFloat(float& out) const noexcept
{
    return m_type == Type::Number && parseFloating(m_text, out);
}

bool Value::getDouble(double& out) const noexcept
{
    return m_type == Type::Number && parseFloating(m_text, out);
}

bool Value::getInt64(std::int64_t& out) const noexcept
{
    return m_type == Type::Number && parseIntegral(m_text, out);
}

bool Value::getUInt64(std::uint64_t& out) const noexcept
{
    if (m_type != Type::Number || (!m_text.empty() && m_text.front() == '-')) {
        return false;
    }
    return parseIntegral(m_text, out);
}

bool Value::getInt32(std::int32_t& out) const noexcept
{
    return m_type == Type::Number && parseIntegral(m_text, out);
}

bool Value::getUInt32(std::uint32_t& out) const noexcept
{
    if (m_type != Type::Number || (!m_text.empty() && m_text.front() == '-')) {
        return false;
    }
    return parseIntegral(m_text, out);
}

std::size_t Value::size() const noexcept
{
    if (m_type == Type::Array) {
        return m_items.size();
    }
    if (m_type == Type::Object) {
        return m_members.size();
    }
    return 0;
}

const Value& Value::at(std::size_t index) const noexcept
{
    static const Value kNull;
    if (m_type != Type::Array || index >= m_items.size()) {
        return kNull;
    }
    return m_items[index];
}

Value& Value::push(Value value)
{
    if (m_type == Type::Null) {
        m_type = Type::Array;
    }
    m_items.push_back(std::move(value));
    return m_items.back();
}

const std::vector<Value>& Value::items() const noexcept
{
    return m_items;
}

std::vector<Value>& Value::items() noexcept
{
    return m_items;
}

const Value* Value::find(std::string_view key) const noexcept
{
    if (m_type != Type::Object) {
        return nullptr;
    }
    for (const Member& member : m_members) {
        if (member.first == key) {
            return &member.second;
        }
    }
    return nullptr;
}

Value* Value::find(std::string_view key) noexcept
{
    if (m_type != Type::Object) {
        return nullptr;
    }
    for (Member& member : m_members) {
        if (member.first == key) {
            return &member.second;
        }
    }
    return nullptr;
}

Value& Value::set(std::string key, Value value)
{
    if (m_type == Type::Null) {
        m_type = Type::Object;
    }
    for (Member& member : m_members) {
        if (member.first == key) {
            member.second = std::move(value);
            return member.second;
        }
    }
    m_members.emplace_back(std::move(key), std::move(value));
    return m_members.back().second;
}

bool Value::erase(std::string_view key)
{
    if (m_type != Type::Object) {
        return false;
    }
    const auto it = std::find_if(m_members.begin(), m_members.end(),
                                 [key](const Member& m) { return m.first == key; });
    if (it == m_members.end()) {
        return false;
    }
    m_members.erase(it);
    return true;
}

const std::vector<Value::Member>& Value::members() const noexcept
{
    return m_members;
}

std::vector<Value::Member>& Value::members() noexcept
{
    return m_members;
}

void Value::sortMembers(bool recursive)
{
    if (m_type == Type::Object) {
        std::sort(m_members.begin(), m_members.end(),
                  [](const Member& a, const Member& b) { return a.first < b.first; });
    }
    if (recursive) {
        for (Value& item : m_items) {
            item.sortMembers(true);
        }
        for (Member& member : m_members) {
            member.second.sortMembers(true);
        }
    }
}

bool Value::operator==(const Value& other) const
{
    if (m_type != other.m_type) {
        return false;
    }
    switch (m_type) {
    case Type::Null:
        return true;
    case Type::Bool:
        return m_bool == other.m_bool;
    case Type::Number:
    case Type::String:
        return m_text == other.m_text;
    case Type::Array:
        return m_items == other.m_items;
    case Type::Object:
        return m_members == other.m_members;
    }
    return false;
}

// ===========================================================================
// Parser
// ===========================================================================

namespace
{

class Parser
{
public:
    Parser(std::string_view text, const ParseOptions& options) : m_text(text), m_options(options) {}

    bool parseDocument(Value& out, std::string* outError)
    {
        skipWhitespace();
        if (!parseValue(out, 0)) {
            report(outError);
            return false;
        }
        skipWhitespace();
        if (m_pos != m_text.size()) {
            fail("trailing characters after JSON value");
            report(outError);
            return false;
        }
        return true;
    }

private:
    void fail(const char* message)
    {
        if (m_error.empty()) {
            m_error = message;
            m_errorPos = m_pos;
        }
    }

    void report(std::string* outError) const
    {
        if (outError == nullptr) {
            return;
        }
        std::size_t line = 1;
        std::size_t col = 1;
        const std::size_t end = std::min(m_errorPos, m_text.size());
        for (std::size_t i = 0; i < end; ++i) {
            if (m_text[i] == '\n') {
                ++line;
                col = 1;
            } else {
                ++col;
            }
        }
        *outError = std::to_string(line) + ":" + std::to_string(col) + ": " + m_error;
    }

    void skipWhitespace() noexcept
    {
        while (m_pos < m_text.size()) {
            const char c = m_text[m_pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++m_pos;
            } else {
                break;
            }
        }
    }

    bool consumeElement()
    {
        if (++m_elements > m_options.maxElements) {
            fail("element count limit exceeded");
            return false;
        }
        return true;
    }

    bool parseValue(Value& out, std::size_t depth)
    {
        if (depth > m_options.maxDepth) {
            fail("nesting depth limit exceeded");
            return false;
        }
        if (!consumeElement()) {
            return false;
        }
        if (m_pos >= m_text.size()) {
            fail("unexpected end of input");
            return false;
        }
        const char c = m_text[m_pos];
        switch (c) {
        case '{':
            return parseObject(out, depth);
        case '[':
            return parseArray(out, depth);
        case '"': {
            std::string s;
            if (!parseString(s)) {
                return false;
            }
            out = Value::string(std::move(s));
            return true;
        }
        case 't':
            return parseLiteral("true", Value::boolean(true), out);
        case 'f':
            return parseLiteral("false", Value::boolean(false), out);
        case 'n':
            return parseLiteral("null", Value::null(), out);
        default:
            if (c == '-' || (c >= '0' && c <= '9')) {
                return parseNumber(out);
            }
            fail("unexpected character");
            return false;
        }
    }

    bool parseLiteral(std::string_view literal, Value value, Value& out)
    {
        if (m_text.substr(m_pos, literal.size()) != literal) {
            fail("invalid literal");
            return false;
        }
        m_pos += literal.size();
        out = std::move(value);
        return true;
    }

    static bool isDigit(char c) noexcept
    {
        return c >= '0' && c <= '9';
    }

    bool parseNumber(Value& out)
    {
        const std::size_t start = m_pos;
        if (m_text[m_pos] == '-') {
            ++m_pos;
        }
        if (m_pos >= m_text.size()) {
            fail("truncated number");
            return false;
        }
        if (m_text[m_pos] == '0') {
            ++m_pos;
        } else if (isDigit(m_text[m_pos])) {
            while (m_pos < m_text.size() && isDigit(m_text[m_pos])) {
                ++m_pos;
            }
        } else {
            fail("invalid number");
            return false;
        }
        if (m_pos < m_text.size() && m_text[m_pos] == '.') {
            ++m_pos;
            if (m_pos >= m_text.size() || !isDigit(m_text[m_pos])) {
                fail("digit expected after decimal point");
                return false;
            }
            while (m_pos < m_text.size() && isDigit(m_text[m_pos])) {
                ++m_pos;
            }
        }
        if (m_pos < m_text.size() && (m_text[m_pos] == 'e' || m_text[m_pos] == 'E')) {
            ++m_pos;
            if (m_pos < m_text.size() && (m_text[m_pos] == '+' || m_text[m_pos] == '-')) {
                ++m_pos;
            }
            if (m_pos >= m_text.size() || !isDigit(m_text[m_pos])) {
                fail("digit expected in exponent");
                return false;
            }
            while (m_pos < m_text.size() && isDigit(m_text[m_pos])) {
                ++m_pos;
            }
        }
        if (m_pos - start > 512u) {
            fail("number lexeme too long");
            return false;
        }
        out = Value::numberLexeme(std::string(m_text.substr(start, m_pos - start)));
        return true;
    }

    static int hexValue(char c) noexcept
    {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    }

    bool parseHex4(std::uint32_t& out)
    {
        if (m_pos + 4 > m_text.size()) {
            fail("truncated \\u escape");
            return false;
        }
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const int h = hexValue(m_text[m_pos + static_cast<std::size_t>(i)]);
            if (h < 0) {
                fail("invalid hex digit in \\u escape");
                return false;
            }
            value = (value << 4u) | static_cast<std::uint32_t>(h);
        }
        m_pos += 4;
        out = value;
        return true;
    }

    static void appendUtf8(std::string& s, std::uint32_t cp)
    {
        if (cp < 0x80u) {
            s.push_back(static_cast<char>(cp));
        } else if (cp < 0x800u) {
            s.push_back(static_cast<char>(0xC0u | (cp >> 6u)));
            s.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp < 0x10000u) {
            s.push_back(static_cast<char>(0xE0u | (cp >> 12u)));
            s.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
            s.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            s.push_back(static_cast<char>(0xF0u | (cp >> 18u)));
            s.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu)));
            s.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
            s.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    // Validates one UTF-8 sequence starting at m_pos and appends it.
    bool copyUtf8Sequence(std::string& s)
    {
        const auto lead = static_cast<unsigned char>(m_text[m_pos]);
        std::size_t length = 0;
        std::uint32_t cp = 0;
        if (lead >= 0xC2u && lead <= 0xDFu) {
            length = 2;
            cp = lead & 0x1Fu;
        } else if (lead >= 0xE0u && lead <= 0xEFu) {
            length = 3;
            cp = lead & 0x0Fu;
        } else if (lead >= 0xF0u && lead <= 0xF4u) {
            length = 4;
            cp = lead & 0x07u;
        } else {
            fail("invalid UTF-8 lead byte");
            return false;
        }
        if (m_pos + length > m_text.size()) {
            fail("truncated UTF-8 sequence");
            return false;
        }
        for (std::size_t i = 1; i < length; ++i) {
            const auto cont = static_cast<unsigned char>(m_text[m_pos + i]);
            if ((cont & 0xC0u) != 0x80u) {
                fail("invalid UTF-8 continuation byte");
                return false;
            }
            cp = (cp << 6u) | (cont & 0x3Fu);
        }
        const bool overlong = (length == 3 && cp < 0x800u) || (length == 4 && cp < 0x10000u);
        if (overlong || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
            fail("invalid UTF-8 code point");
            return false;
        }
        s.append(m_text.substr(m_pos, length));
        m_pos += length;
        return true;
    }

    bool parseString(std::string& out)
    {
        ++m_pos; // opening quote
        std::string s;
        while (true) {
            if (m_pos >= m_text.size()) {
                fail("unterminated string");
                return false;
            }
            if (s.size() > m_options.maxStringBytes) {
                fail("string length limit exceeded");
                return false;
            }
            const char c = m_text[m_pos];
            if (c == '"') {
                ++m_pos;
                break;
            }
            const auto uc = static_cast<unsigned char>(c);
            if (uc < 0x20u) {
                fail("unescaped control character in string");
                return false;
            }
            if (c == '\\') {
                ++m_pos;
                if (m_pos >= m_text.size()) {
                    fail("truncated escape");
                    return false;
                }
                const char e = m_text[m_pos++];
                switch (e) {
                case '"':
                    s.push_back('"');
                    break;
                case '\\':
                    s.push_back('\\');
                    break;
                case '/':
                    s.push_back('/');
                    break;
                case 'b':
                    s.push_back('\b');
                    break;
                case 'f':
                    s.push_back('\f');
                    break;
                case 'n':
                    s.push_back('\n');
                    break;
                case 'r':
                    s.push_back('\r');
                    break;
                case 't':
                    s.push_back('\t');
                    break;
                case 'u': {
                    std::uint32_t cp = 0;
                    if (!parseHex4(cp)) {
                        return false;
                    }
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (m_pos + 2 > m_text.size() || m_text[m_pos] != '\\' ||
                            m_text[m_pos + 1] != 'u') {
                            fail("unpaired high surrogate");
                            return false;
                        }
                        m_pos += 2;
                        std::uint32_t low = 0;
                        if (!parseHex4(low)) {
                            return false;
                        }
                        if (low < 0xDC00u || low > 0xDFFFu) {
                            fail("invalid low surrogate");
                            return false;
                        }
                        cp = 0x10000u + ((cp - 0xD800u) << 10u) + (low - 0xDC00u);
                    } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                        fail("unpaired low surrogate");
                        return false;
                    }
                    appendUtf8(s, cp);
                    break;
                }
                default:
                    fail("invalid escape sequence");
                    return false;
                }
                continue;
            }
            if (uc >= 0x80u) {
                if (!copyUtf8Sequence(s)) {
                    return false;
                }
                continue;
            }
            s.push_back(c);
            ++m_pos;
        }
        out = std::move(s);
        return true;
    }

    bool parseArray(Value& out, std::size_t depth)
    {
        ++m_pos; // '['
        out = Value::array();
        skipWhitespace();
        if (m_pos < m_text.size() && m_text[m_pos] == ']') {
            ++m_pos;
            return true;
        }
        while (true) {
            skipWhitespace();
            Value item;
            if (!parseValue(item, depth + 1)) {
                return false;
            }
            out.push(std::move(item));
            skipWhitespace();
            if (m_pos >= m_text.size()) {
                fail("unterminated array");
                return false;
            }
            if (m_text[m_pos] == ',') {
                ++m_pos;
                continue;
            }
            if (m_text[m_pos] == ']') {
                ++m_pos;
                return true;
            }
            fail("expected ',' or ']' in array");
            return false;
        }
    }

    bool parseObject(Value& out, std::size_t depth)
    {
        ++m_pos; // '{'
        out = Value::object();
        skipWhitespace();
        if (m_pos < m_text.size() && m_text[m_pos] == '}') {
            ++m_pos;
            return true;
        }
        while (true) {
            skipWhitespace();
            if (m_pos >= m_text.size() || m_text[m_pos] != '"') {
                fail("expected string key in object");
                return false;
            }
            std::string key;
            if (!parseString(key)) {
                return false;
            }
            if (out.find(key) != nullptr) {
                fail("duplicate object key");
                return false;
            }
            skipWhitespace();
            if (m_pos >= m_text.size() || m_text[m_pos] != ':') {
                fail("expected ':' after object key");
                return false;
            }
            ++m_pos;
            skipWhitespace();
            Value value;
            if (!parseValue(value, depth + 1)) {
                return false;
            }
            out.members().emplace_back(std::move(key), std::move(value));
            skipWhitespace();
            if (m_pos >= m_text.size()) {
                fail("unterminated object");
                return false;
            }
            if (m_text[m_pos] == ',') {
                ++m_pos;
                continue;
            }
            if (m_text[m_pos] == '}') {
                ++m_pos;
                return true;
            }
            fail("expected ',' or '}' in object");
            return false;
        }
    }

    std::string_view m_text;
    const ParseOptions& m_options;
    std::size_t m_pos = 0;
    std::size_t m_elements = 0;
    std::string m_error;
    std::size_t m_errorPos = 0;
};

// ===========================================================================
// Writer
// ===========================================================================

void appendQuoted(std::string& out, std::string_view text)
{
    static constexpr char kHex[] = "0123456789abcdef";
    out.push_back('"');
    for (const char c : text) {
        const auto uc = static_cast<unsigned char>(c);
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (uc < 0x20u) {
                out += "\\u00";
                out.push_back(kHex[(uc >> 4u) & 0xFu]);
                out.push_back(kHex[uc & 0xFu]);
            } else {
                out.push_back(c);
            }
            break;
        }
    }
    out.push_back('"');
}

bool isScalar(const Value& v) noexcept
{
    return v.isNull() || v.isBool() || v.isNumber() || v.isString();
}

void writeValue(std::string& out, const Value& v, const WriteOptions& opt, int depth);

void newline(std::string& out, const WriteOptions& opt, int depth)
{
    if (opt.indent <= 0) {
        return;
    }
    out.push_back('\n');
    out.append(static_cast<std::size_t>(opt.indent) * static_cast<std::size_t>(depth), ' ');
}

void writeScalar(std::string& out, const Value& v)
{
    switch (v.type()) {
    case Type::Null:
        out += "null";
        break;
    case Type::Bool:
        out += v.asBool() ? "true" : "false";
        break;
    case Type::Number:
        out += v.numberText();
        break;
    case Type::String:
        appendQuoted(out, v.asString());
        break;
    default:
        break;
    }
}

bool shouldInline(const Value& arr, const WriteOptions& opt)
{
    if (opt.indent <= 0 || arr.size() > opt.inlineScalarArrayMax) {
        return false;
    }
    std::size_t width = 0;
    for (const Value& item : arr.items()) {
        if (!isScalar(item)) {
            return false;
        }
        width += item.isString() ? item.asString().size() + 4u : item.numberText().size() + 2u;
    }
    return width <= 120u;
}

void writeValue(std::string& out, const Value& v, const WriteOptions& opt, int depth)
{
    if (v.isArray()) {
        if (v.size() == 0) {
            out += "[]";
            return;
        }
        if (opt.indent <= 0 || shouldInline(v, opt)) {
            out.push_back('[');
            bool first = true;
            for (const Value& item : v.items()) {
                if (!first) {
                    out += opt.indent > 0 ? ", " : ",";
                }
                first = false;
                writeValue(out, item, opt, depth + 1);
            }
            out.push_back(']');
            return;
        }
        out.push_back('[');
        bool first = true;
        for (const Value& item : v.items()) {
            if (!first) {
                out.push_back(',');
            }
            first = false;
            newline(out, opt, depth + 1);
            writeValue(out, item, opt, depth + 1);
        }
        newline(out, opt, depth);
        out.push_back(']');
        return;
    }
    if (v.isObject()) {
        if (v.size() == 0) {
            out += "{}";
            return;
        }
        out.push_back('{');
        bool first = true;
        for (const auto& [key, value] : v.members()) {
            if (!first) {
                out.push_back(',');
            }
            first = false;
            newline(out, opt, depth + 1);
            appendQuoted(out, key);
            out += opt.indent > 0 ? ": " : ":";
            writeValue(out, value, opt, depth + 1);
        }
        newline(out, opt, depth);
        out.push_back('}');
        return;
    }
    writeScalar(out, v);
}

} // namespace

bool parse(std::string_view text, Value& out, std::string* outError, const ParseOptions& options)
{
    if (text.size() > options.maxInputBytes) {
        if (outError != nullptr) {
            *outError = "1:1: input exceeds size limit";
        }
        return false;
    }
    Parser parser(text, options);
    Value parsed;
    if (!parser.parseDocument(parsed, outError)) {
        return false;
    }
    out = std::move(parsed);
    return true;
}

std::string write(const Value& value, const WriteOptions& options)
{
    std::string out;
    writeValue(out, value, options, 0);
    if (options.trailingNewline) {
        out.push_back('\n');
    }
    return out;
}

std::string quote(std::string_view text)
{
    std::string out;
    appendQuoted(out, text);
    return out;
}

} // namespace ge::json
