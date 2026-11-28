#pragma once

#include <algorithm>
#include <chrono>
#include <optional>

namespace asst::spa
{
// Source search, held-map recognition and facing reconciliation outlast a
// simple shop click. Unknown clocks do not stop an otherwise usable round.
inline bool deployment_fits_preparation(std::optional<int> remaining, bool unidentified_source)
{
    return !remaining || *remaining >= (unidentified_source ? 25 : 18);
}

inline constexpr int JointReadyReserveSeconds = 8;
inline constexpr int JointEarlyBossLayoutMinimumSeconds = 50;

inline bool joint_early_boss_layout_window(std::optional<int> remaining, int free_field_slots)
{
    return remaining && *remaining >= JointEarlyBossLayoutMinimumSeconds && free_field_slots >= 0 &&
           free_field_slots < 8;
}

inline bool joint_ready_reserves_remaining_time(std::optional<int> remaining, int free_field_slots)
{
    return remaining && *remaining > 0 && *remaining <= JointReadyReserveSeconds && free_field_slots >= 0 &&
           free_field_slots < 8;
}

inline bool joint_ready_without_round_number(std::optional<int> remaining, int free_field_slots)
{
    return joint_ready_reserves_remaining_time(remaining, free_field_slots) && *remaining >= 2;
}

// Continue a verified countdown through short OCR gaps. Repeated stale
// digits cannot extend a round, and a new round never inherits its deadline.
class PreparationDeadline
{
public:
    using Clock = std::chrono::steady_clock;

    bool correction_requires_confirmation() const { return m_pending_shortening || m_pending_hundreds_recovery; }

    // The number belongs to the captured frame, not to the later OCR result.
    // A missing frame timestamp denotes a cached observation: its old digits
    // cannot seed or extend a deadline, even when they were once verified.
    std::optional<int> observe_frame(
        int round,
        std::optional<int> seconds,
        std::optional<Clock::time_point> frame_started,
        Clock::time_point now)
    {
        if (frame_started && *frame_started <= now) {
            observe(round, seconds, *frame_started);
        }
        return observe(round, std::nullopt, now);
    }

    std::optional<int> observe(int round, std::optional<int> seconds, Clock::time_point now)
    {
        if (round < 1) {
            return std::nullopt;
        }
        if (round != m_round) {
            m_round = round;
            m_deadline.reset();
            m_pending_shortening.reset();
            m_pending_hundreds_recovery.reset();
        }
        if (m_pending_shortening && now >= m_pending_shortening->sampled_at + std::chrono::seconds(7)) {
            m_pending_shortening.reset();
        }
        if (m_pending_hundreds_recovery && now >= m_pending_hundreds_recovery->sampled_at + std::chrono::seconds(7)) {
            m_pending_hundreds_recovery.reset();
        }
        if (seconds && *seconds >= 0 && *seconds <= 180) {
            const auto observed = now + std::chrono::seconds(*seconds);
            // An initial three-digit display can also lose its leading 1.
            // Only two consistent full reads can correct that specific seed.
            if (m_deadline && *seconds >= 100 && observed >= *m_deadline + std::chrono::seconds(95) &&
                observed <= *m_deadline + std::chrono::seconds(105)) {
                if (m_pending_hundreds_recovery && now > m_pending_hundreds_recovery->sampled_at &&
                    observed >= m_pending_hundreds_recovery->deadline - std::chrono::seconds(3) &&
                    observed <= m_pending_hundreds_recovery->deadline + std::chrono::seconds(3)) {
                    m_deadline = std::min(m_pending_hundreds_recovery->deadline, observed);
                    m_pending_hundreds_recovery.reset();
                    m_pending_shortening.reset();
                }
                else {
                    m_pending_hundreds_recovery = ClockCorrection { observed, now };
                }
                return effective_seconds(now);
            }
            m_pending_hundreds_recovery.reset();
            // A missing leading digit (86 -> 6) must not permanently consume
            // the rest of preparation. Pause new actions provisionally, then
            // require another consistent read before shortening substantially.
            if (m_deadline && observed + std::chrono::seconds(5) < *m_deadline) {
                if (m_pending_shortening && now > m_pending_shortening->sampled_at &&
                    observed >= m_pending_shortening->deadline - std::chrono::seconds(3) &&
                    observed <= m_pending_shortening->deadline + std::chrono::seconds(3)) {
                    m_deadline = std::min(m_pending_shortening->deadline, observed);
                    m_pending_shortening.reset();
                }
                else {
                    m_pending_shortening = ClockCorrection { observed, now };
                }
            }
            else {
                m_deadline = m_deadline ? std::min(*m_deadline, observed) : observed;
                m_pending_shortening.reset();
            }
        }
        return effective_seconds(now);
    }

private:
    std::optional<int> effective_seconds(Clock::time_point now) const
    {
        if (!m_deadline) {
            return std::nullopt;
        }
        const auto effective = m_pending_shortening ? std::min(*m_deadline, m_pending_shortening->deadline) : *m_deadline;
        return std::max(0, static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(effective - now).count()));
    }

    int m_round = -1;
    std::optional<Clock::time_point> m_deadline;
    struct ClockCorrection
    {
        Clock::time_point deadline;
        Clock::time_point sampled_at;
    };
    std::optional<ClockCorrection> m_pending_shortening;
    std::optional<ClockCorrection> m_pending_hundreds_recovery;
};
}
