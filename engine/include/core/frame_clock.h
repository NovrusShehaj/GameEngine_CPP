// engine/include/core/frame_clock.h
// FrameClock (PR-04): deterministic fixed-step accumulator with render
// interpolation, bounded catch-up, and injectable monotonic time so scheduling
// is testable without a real clock.
//
// Semantics (seconds, double precision):
//  - beginFrame(now): elapsed = now - lastNow, clamped to [0, maxElapsed].
//    Non-finite or negative `now` values are ignored (elapsed 0 for that
//    frame). While paused, elapsed is 0 but lastNow still advances, so no
//    backlog builds during a pause.
//  - endFrame(): runs up to maxStepsPerFrame fixed steps, then discards any
//    remaining backlog (counted in discardedSteps) so a stall can never cause
//    an endless catch-up loop. interpolation() is accumulate/fixedStep, always
//    in [0, 1).
#pragma once

#include <cmath>
#include <cstdint>

namespace ge
{

class FrameClock
{
public:
    using Seconds = double;

    struct FrameStep {
        int steps = 0;            // fixed updates to run this frame
        double interpolation = 0; // in [0, 1): partial step progress
    };

    FrameClock() = default;

    explicit FrameClock(Seconds fixedStep, Seconds maxElapsed = 0.25, int maxStepsPerFrame = 8)
        : m_fixedStep(fixedStep > 0.0 ? fixedStep : 1.0 / 60.0),
          m_maxElapsed(m_maxElapsedOf(fixedStep > 0.0 ? fixedStep : 1.0 / 60.0, maxElapsed)),
          m_maxSteps(maxStepsPerFrame >= 1 ? maxStepsPerFrame : 1)
    {
    }

    // Configuration. fixedStep must be > 0; maxElapsed is clamped to at least
    // one fixed step; maxStepsPerFrame is clamped to at least 1.
    void setFixedStep(Seconds fixedStep)
    {
        if (fixedStep > 0.0) {
            m_fixedStep = fixedStep;
            if (m_maxElapsed < m_fixedStep) {
                m_maxElapsed = m_fixedStep;
            }
        }
    }
    void setMaxElapsed(Seconds maxElapsed)
    {
        m_maxElapsed = m_maxElapsedOf(m_fixedStep, maxElapsed);
    }
    void setMaxStepsPerFrame(int maxSteps)
    {
        m_maxSteps = maxSteps >= 1 ? maxSteps : 1;
    }

    Seconds fixedStep() const
    {
        return m_fixedStep;
    }
    Seconds maxElapsed() const
    {
        return m_maxElapsed;
    }
    int maxStepsPerFrame() const
    {
        return m_maxSteps;
    }

    // Starts timing from `now`: the next beginFrame() measures from here, and
    // any banked time is dropped. Application::run() calls this before its
    // first frame. Without it the first frame measured from zero, which for a
    // steady clock is its epoch (system uptime on Linux), so it clamped to
    // maxElapsed and ran a full burst of fixed steps before anything was drawn.
    void restart(Seconds now)
    {
        m_lastNow = std::isfinite(now) ? now : 0.0;
        m_elapsed = 0.0;
        m_accumulator = 0.0;
    }

    // Call once at the top of the frame with the current monotonic time.
    void beginFrame(Seconds now)
    {
        if (!std::isfinite(now) || now < m_lastNow) {
            // Invalid or non-monotonic sample: treat this frame as having no
            // elapsed time but keep lastNow coherent for the next frame.
            m_lastNow = std::isfinite(now) ? now : m_lastNow;
            m_elapsed = 0.0;
        } else {
            m_elapsed = now - m_lastNow;
            m_lastNow = now;
            if (m_elapsed > m_maxElapsed) {
                m_elapsed = m_maxElapsed;
            }
        }
        if (m_paused) {
            m_elapsed = 0.0;
        }
        m_accumulator += m_elapsed;
    }

    // Call once per frame before rendering; returns how many fixed updates to
    // run and the interpolation alpha for rendering.
    FrameStep endFrame()
    {
        FrameStep step;
        while (m_accumulator >= m_fixedStep && step.steps < m_maxSteps) {
            m_accumulator -= m_fixedStep;
            ++step.steps;
            ++m_totalSteps;
        }
        if (m_accumulator >= m_fixedStep) {
            // Backlog beyond the per-frame cap: discard it so the simulation
            // never enters an unbounded catch-up loop (PR-04).
            const double excessSteps = std::floor(m_accumulator / m_fixedStep);
            m_discardedSteps += static_cast<std::uint64_t>(excessSteps);
            m_accumulator -= excessSteps * m_fixedStep;
        }
        step.interpolation = m_accumulator / m_fixedStep; // in [0, 1)
        return step;
    }

    // Pause/resume: while paused, no simulation time advances (rendering
    // continues). Resume does not replay time that passed during the pause.
    void pause()
    {
        m_paused = true;
    }
    void resume()
    {
        m_paused = false;
    }
    bool isPaused() const
    {
        return m_paused;
    }

    std::uint64_t totalSteps() const
    {
        return m_totalSteps;
    }
    std::uint64_t discardedSteps() const
    {
        return m_discardedSteps;
    }

private:
    static Seconds m_maxElapsedOf(Seconds fixedStep, Seconds requested)
    {
        if (!std::isfinite(requested) || requested < fixedStep) {
            return fixedStep;
        }
        return requested;
    }

    Seconds m_fixedStep = 1.0 / 60.0;
    Seconds m_maxElapsed = 0.25;
    int m_maxSteps = 8;

    Seconds m_lastNow = 0.0;
    Seconds m_elapsed = 0.0;
    Seconds m_accumulator = 0.0;

    bool m_paused = false;
    std::uint64_t m_totalSteps = 0;
    std::uint64_t m_discardedSteps = 0;
};

} // namespace ge
