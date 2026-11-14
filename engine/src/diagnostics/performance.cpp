#include "diagnostics/performance.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <locale>
#include <stdexcept>

namespace ge::diagnostics
{
void PerformanceTelemetry::setConsent(bool enabled) noexcept
{
    if (!enabled) {
        m_samples = 0;
        m_sum = 0.0;
        m_max = 0.0;
        m_histogram.fill(0);
    }
    m_enabled = enabled;
}

void PerformanceTelemetry::record(double ms) noexcept
{
    if (!m_enabled || !std::isfinite(ms) || ms < 0.0 || ms > 60000.0 ||
        m_samples == std::numeric_limits<std::uint64_t>::max()) {
        return;
    }
    ++m_samples;
    m_sum += ms;
    m_max = std::max(m_max, ms);
    ++m_histogram[static_cast<std::size_t>(std::min(ms, 199.0))];
}

bool PerformanceTelemetry::write(const std::filesystem::path& path) const
{
    if (!m_enabled) {
        return false;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.imbue(std::locale::classic());
    out << "{\"schema\":1,\"consent\":true,\"samples\":" << m_samples
        << ",\"mean_frame_ms\":" << (m_samples ? m_sum / static_cast<double>(m_samples) : 0.0)
        << ",\"max_frame_ms\":" << m_max << ",\"histogram_1ms\":[";
    for (std::size_t i = 0; i < m_histogram.size(); ++i) {
        if (i != 0) {
            out << ',';
        }
        out << m_histogram[i];
    }
    out << "]}\n";
    out.close();
    if (!out) {
        throw std::runtime_error("cannot write performance telemetry");
    }
    return true;
}
} // namespace ge::diagnostics
