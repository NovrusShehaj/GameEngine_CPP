// engine/include/ui/localization.h
// Localization tables (M5-07).
//
// Every user-visible string in the game UI goes through here. A table is a set of
// key -> string entries for one locale, and lookup falls back to the default
// locale and then to the key itself, so a missing translation shows the key
// rather than an empty label (which is the failure mode you actually want: it is
// visible and greppable).
//
// The format is deliberately simple line-oriented text so a translator can edit
// it without a tool:
//
//   # comment
//   locale en
//   menu.play = Play
//   menu.quit = Quit
//
// A `locale` line switches the table being filled, so one file can hold every
// language, which is what makes a diff of a translation change readable.
#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ge::ui
{

class Localization
{
public:
    Localization() = default;

    // Adds or replaces one entry in `locale`.
    void set(std::string_view locale, std::string key, std::string value);
    // The string for `key` in `locale`, falling back to the default locale and
    // then to the key itself. Never returns an empty string for a non-empty key.
    const std::string& get(std::string_view locale, const std::string& key) const;
    // The string in the current locale.
    const std::string& get(const std::string& key) const
    {
        return get(m_currentLocale, key);
    }
    bool has(std::string_view locale, std::string_view key) const;

    // The locale used by get(key). Changing it does not reload anything; the
    // tables are all in memory.
    void setLocale(std::string locale);
    const std::string& locale() const noexcept
    {
        return m_currentLocale;
    }
    void setDefaultLocale(std::string locale);
    const std::string& defaultLocale() const noexcept
    {
        return m_defaultLocale;
    }

    // Every locale that has at least one entry.
    std::vector<std::string> locales() const;
    // Every key in `locale`.
    std::vector<std::string> keys(std::string_view locale) const;
    std::size_t entryCount(std::string_view locale) const;

    // --- File format ------------------------------------------------------
    // Parses the line format described above. Returns false on a malformed line,
    // with the line number in `outError`.
    bool parse(std::string_view text, std::string* outError = nullptr);
    std::string serialize() const;

private:
    std::map<std::string, std::map<std::string, std::string>> m_tables;
    std::string m_currentLocale = "en";
    std::string m_defaultLocale = "en";
    // Returned for a missing key so get() can hand back a reference.
    mutable std::string m_missing;
};

} // namespace ge::ui
