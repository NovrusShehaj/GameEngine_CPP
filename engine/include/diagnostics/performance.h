#pragma once

#include <array>
#include <cstdint>
#include <filesystem>

namespace ge::diagnostics
{
// Local-only aggregate telemetry. Consent defaults off. Revocation erases all
// buffered samples. No identifiers, input, chat, paths or network endpoints.
class PerformanceTelemetry
{
public:
    void setConsent(bool enabled) noexcept;
    bool consent() const noexcept
    {
        return m_enabled;
    }
    void record(double frameMilliseconds) noexcept;
    std::uint64_t samples() const noexcept
    {
        return m_samples;
    }
    // Writes nothing when disabled. Throws on I/O failure. Explicit caller path.
    bool write(const std::filesystem::path& destination) const;

private:
    bool m_enabled = false;
    std::uint64_t m_samples = 0;
    double m_sum = 0.0;
    double m_max = 0.0;
    // Fixed memory: 1 ms buckets, last bucket >= 199 ms.
    std::array<std::uint64_t, 200> m_histogram{};
};
} // namespace ge::diagnostics
