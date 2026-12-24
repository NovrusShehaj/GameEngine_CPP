// engine/src/ui/localization.cpp
// Localization tables (M5-07).
#include "ui/localization.h"

#include <algorithm>
#include <sstream>

namespace ge::ui
{
namespace
{

std::string_view trim(std::string_view text) noexcept
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    return text;
}

} // namespace

void Localization::set(std::string_view locale, std::string key, std::string value)
{
    if (locale.empty() || key.empty()) {
        return;
    }
    m_tables[std::string(locale)][std::move(key)] = std::move(value);
}

const std::string& Localization::get(std::string_view locale, const std::string& key) const
{
    // The active locale first.
    const auto localeIt = m_tables.find(std::string(locale));
    if (localeIt != m_tables.end()) {
        const auto entryIt = localeIt->second.find(key);
        if (entryIt != localeIt->second.end()) {
            return entryIt->second;
        }
    }
    // Then the default locale.
    if (locale != m_defaultLocale) {
        const auto defaultIt = m_tables.find(m_defaultLocale);
        if (defaultIt != m_tables.end()) {
            const auto entryIt = defaultIt->second.find(key);
            if (entryIt != defaultIt->second.end()) {
                return entryIt->second;
            }
        }
    }
    // Then the key itself: a missing translation shows something greppable
    // rather than an empty label.
    m_missing = key;
    return m_missing;
}

bool Localization::has(std::string_view locale, std::string_view key) const
{
    const auto localeIt = m_tables.find(std::string(locale));
    return localeIt != m_tables.end() &&
           localeIt->second.find(std::string(key)) != localeIt->second.end();
}

void Localization::setLocale(std::string locale)
{
    if (!locale.empty()) {
        m_currentLocale = std::move(locale);
    }
}

void Localization::setDefaultLocale(std::string locale)
{
    if (!locale.empty()) {
        m_defaultLocale = std::move(locale);
    }
}

std::vector<std::string> Localization::locales() const
{
    std::vector<std::string> names;
    names.reserve(m_tables.size());
    for (const auto& [locale, table] : m_tables) {
        (void)table;
        names.push_back(locale);
    }
    return names;
}

std::vector<std::string> Localization::keys(std::string_view locale) const
{
    std::vector<std::string> result;
    const auto it = m_tables.find(std::string(locale));
    if (it == m_tables.end()) {
        return result;
    }
    result.reserve(it->second.size());
    for (const auto& [key, value] : it->second) {
        (void)value;
        result.push_back(key);
    }
    return result;
}

std::size_t Localization::entryCount(std::string_view locale) const
{
    const auto it = m_tables.find(std::string(locale));
    return it != m_tables.end() ? it->second.size() : 0;
}

bool Localization::parse(std::string_view text, std::string* outError)
{
    std::istringstream in{std::string(text)};
    std::string line;
    std::string currentLocale = m_defaultLocale;
    std::size_t lineNumber = 0;

    while (std::getline(in, line)) {
        ++lineNumber;
        const std::string_view trimmed = trim(line);
        if (trimmed.empty() || trimmed.front() == '#') {
            continue;
        }
        if (trimmed.rfind("locale ", 0) == 0) {
            currentLocale = std::string(trim(trimmed.substr(7)));
            if (currentLocale.empty()) {
                if (outError != nullptr) {
                    *outError = "empty locale name at line " + std::to_string(lineNumber);
                }
                return false;
            }
            continue;
        }
        const std::size_t equals = trimmed.find('=');
        if (equals == std::string_view::npos) {
            if (outError != nullptr) {
                *outError = "missing '=' at line " + std::to_string(lineNumber);
            }
            return false;
        }
        const std::string_view key = trim(trimmed.substr(0, equals));
        const std::string_view value = trim(trimmed.substr(equals + 1));
        if (key.empty()) {
            if (outError != nullptr) {
                *outError = "empty key at line " + std::to_string(lineNumber);
            }
            return false;
        }
        m_tables[currentLocale][std::string(key)] = std::string(value);
    }
    return true;
}

std::string Localization::serialize() const
{
    std::ostringstream out;
    out << "# GameEngine localization table\n";
    for (const auto& [locale, table] : m_tables) {
        out << "locale " << locale << '\n';
        for (const auto& [key, value] : table) {
            out << key << " = " << value << '\n';
        }
    }
    return out.str();
}

} // namespace ge::ui
