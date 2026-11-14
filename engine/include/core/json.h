// engine/include/core/json.h
// Strict, deterministic JSON (RFC 8259) for source-side documents (M4-04, M2-09).
//
// Used by scene/prefab documents, the editor, and the cooker. The shipped
// runtime never parses JSON content (D-12); it reads cooked binaries.
//
// Design points that matter for bit-identical round trips:
//  - Numbers keep their source lexeme. Typed reads (`getFloat`, `getDouble`,
//    `getInt64`, ...) parse that lexeme with std::from_chars into the target
//    type directly, so a float written with its shortest round-trip form reads
//    back to the identical bit pattern (no double-rounding through `double`).
//  - Objects preserve member insertion order and reject duplicate keys.
//  - `write()` is canonical: fixed indentation, LF line endings, no trailing
//    whitespace, and a trailing newline at the end of the document.
//  - Parsing is bounded (depth, input bytes, element count) and never recurses
//    deeper than `maxDepth`, so hostile input cannot exhaust the stack.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ge::json
{

enum class Type : std::uint8_t { Null, Bool, Number, String, Array, Object };

class Value
{
public:
    using Member = std::pair<std::string, Value>;

    Value() = default;
    Value(const Value& other);
    Value& operator=(const Value& other);
    Value(Value&& other) noexcept = default;
    Value& operator=(Value&& other) noexcept = default;
    ~Value() = default;

    // --- Construction ---------------------------------------------------------
    static Value null();
    static Value boolean(bool value);
    static Value string(std::string value);
    static Value array();
    static Value object();
    // Shortest round-trip decimal forms (std::to_chars). Non-finite values are
    // not representable in JSON and produce null; callers that need them encode
    // them explicitly (see scene/reflection.cpp).
    static Value fromFloat(float value);
    static Value fromDouble(double value);
    static Value fromInt(std::int64_t value);
    static Value fromUInt(std::uint64_t value);
    // Takes an already-validated JSON number lexeme verbatim.
    static Value numberLexeme(std::string lexeme);

    // --- Inspection -----------------------------------------------------------
    Type type() const noexcept
    {
        return m_type;
    }
    bool isNull() const noexcept
    {
        return m_type == Type::Null;
    }
    bool isBool() const noexcept
    {
        return m_type == Type::Bool;
    }
    bool isNumber() const noexcept
    {
        return m_type == Type::Number;
    }
    bool isString() const noexcept
    {
        return m_type == Type::String;
    }
    bool isArray() const noexcept
    {
        return m_type == Type::Array;
    }
    bool isObject() const noexcept
    {
        return m_type == Type::Object;
    }

    bool asBool(bool fallback = false) const noexcept;
    // Empty string for non-strings.
    const std::string& asString() const noexcept;
    // Number lexeme (empty for non-numbers).
    const std::string& numberText() const noexcept;

    // Typed number reads. Return false for non-numbers, malformed lexemes, values
    // out of range for the target type, or (for integers) fractional/exponent forms.
    bool getFloat(float& out) const noexcept;
    bool getDouble(double& out) const noexcept;
    bool getInt64(std::int64_t& out) const noexcept;
    bool getUInt64(std::uint64_t& out) const noexcept;
    bool getInt32(std::int32_t& out) const noexcept;
    bool getUInt32(std::uint32_t& out) const noexcept;

    // --- Arrays ---------------------------------------------------------------
    std::size_t size() const noexcept;                 // array items or object members
    const Value& at(std::size_t index) const noexcept; // null Value when out of range
    Value& push(Value value);                          // converts null to array
    const std::vector<Value>& items() const noexcept;
    std::vector<Value>& items() noexcept;

    // --- Objects --------------------------------------------------------------
    const Value* find(std::string_view key) const noexcept;
    Value* find(std::string_view key) noexcept;
    // Replaces an existing member in place or appends a new one; converts null
    // to object.
    Value& set(std::string key, Value value);
    bool erase(std::string_view key);
    const std::vector<Member>& members() const noexcept;
    std::vector<Member>& members() noexcept;
    // Sorts members by key (byte order), recursively when `recursive`.
    void sortMembers(bool recursive);

    // Structural equality. Numbers compare by lexeme, so `1` and `1.0` differ;
    // the writer never produces both for the same value.
    bool operator==(const Value& other) const;
    bool operator!=(const Value& other) const
    {
        return !(*this == other);
    }

private:
    Type m_type = Type::Null;
    bool m_bool = false;
    std::string m_text; // string payload or number lexeme
    std::vector<Value> m_items;
    std::vector<Member> m_members;
};

struct ParseOptions {
    std::size_t maxDepth = 128;
    std::size_t maxInputBytes = std::size_t{64} * 1024u * 1024u;
    std::size_t maxElements = std::size_t{16} * 1024u * 1024u; // total values
    std::size_t maxStringBytes = std::size_t{16} * 1024u * 1024u;
};

// Parses exactly one JSON value (surrounding whitespace allowed). On failure
// returns false and writes "line:column: message" into `outError`.
bool parse(std::string_view text, Value& out, std::string* outError = nullptr,
           const ParseOptions& options = {});

struct WriteOptions {
    int indent = 2; // spaces per level; 0 writes compact single-line JSON
    bool trailingNewline = true;
    // Arrays whose items are all scalars (numbers/bools/null) are written on one
    // line when they have at most this many items, so vectors and quaternions
    // stay readable: `"position": [1, 2, 3]`.
    std::size_t inlineScalarArrayMax = 16;
};

std::string write(const Value& value, const WriteOptions& options = {});

// Escapes `text` as a JSON string literal (with surrounding quotes).
std::string quote(std::string_view text);

} // namespace ge::json
