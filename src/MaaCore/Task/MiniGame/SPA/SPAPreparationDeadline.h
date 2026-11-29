#pragma once

#include <algorithm>
#include <chrono>
#include <optional>

namespace asst::spa
{
inline constexpr int JointReadyReserveSeconds = 8;
inline constexpr int JointReadyObservationWindowSeconds = 14;

// Leave enough time for the next HUD read and Ready once the opening
// defender is present. An empty board still needs its first deployment.
inline bool deployment_fits_preparation(std::optional<int> remaining, bool unidentified_source, bool field_has_operator)
{
    if (!field_has_operator) {
        return !remaining || *remaining >= (unidentified_source ? 25 : 18);
    }
    // Official risk R5 took 23 seconds to deploy a named purchase, then
    // another five seconds to read the preparation HUD.
    const int deployment_and_hud_seconds = unidentified_source ? 36 : 29;
    return !remaining || *remaining >= deployment_and_hud_seconds + JointReadyReserveSeconds;
}

inline constexpr int JointEarlyBossLayoutMinimumSeconds = 50;

// Include the refresh, shop confirmation and the next HUD observation.
inline bool joint_shop_refresh_fits(std::optional<int> remaining)
{
    constexpr int reconciliation_seconds = 20;
    return !remaining || *remaining >= JointReadyReserveSeconds + reconciliation_seconds;
}

inline bool joint_equipment_assignment_fits(std::optional<int> remaining)
{
    // Official Risk R10 used 24 seconds to scan, equip and verify the
    // assignment. Leave time to observe the HUD and submit Ready.
    constexpr int assignment_and_hud_seconds = 32;
    return !remaining || *remaining >= assignment_and_hud_seconds + JointReadyReserveSeconds;
}

inline bool joint_promotion_purchase_fits(std::optional<int> remaining)
{
    // Official Risk R5 spent 33 seconds on buying the copy and the
    // promotion reward. Include a fresh HUD read and the Ready reserve.
    constexpr int promotion_and_hud_seconds = 40;
    return !remaining || *remaining >= promotion_and_hud_seconds + JointReadyReserveSeconds;
}

inline bool joint_funded_purchase_fits(std::optional<int> remaining, int sales_to_reconcile, bool promotion)
{
    // R13 took about 12 seconds to locate and sell one reserve, then another
    // seven to observe the wallet. Budget the sale, renewed offer matching,
    // the purchase (including any promotion), and the Ready observation.
    constexpr int sale_seconds = 15;
    constexpr int ordinary_purchase_and_ready_seconds = JointReadyObservationWindowSeconds + 16;
    constexpr int promotion_purchase_and_ready_seconds = 56;
    const int purchase_seconds = promotion ? promotion_purchase_and_ready_seconds : ordinary_purchase_and_ready_seconds;
    return remaining && *remaining >= sales_to_reconcile * sale_seconds + purchase_seconds;
}

inline bool joint_promotion_capacity_fits(std::optional<int> remaining, bool needs_bench_space)
{
    // Live solo recovery took 33 seconds to free a slot and another 24
    // seconds to restore the shop and confirm the physical bench forms.
    constexpr int bench_action_seconds = 37;
    constexpr int shop_and_census_seconds = 31;
    return remaining && *remaining >= JointReadyReserveSeconds + shop_and_census_seconds +
                                          (needs_bench_space ? bench_action_seconds : 0);
}

// Official risk R6 spent 33 seconds on grid probing and R7 spent 25
// seconds on a replacement. Allow for the following HUD read and Ready.
inline constexpr int JointGridScanMinimumSeconds = JointReadyReserveSeconds + 48;

inline bool joint_grid_scan_fits(std::optional<int> remaining)
{
    return remaining && *remaining >= JointGridScanMinimumSeconds;
}

inline bool joint_field_replacement_fits(std::optional<int> remaining)
{
    constexpr int replacement_and_hud_seconds = 32;
    return remaining && *remaining >= JointReadyReserveSeconds + replacement_and_hud_seconds;
}

inline bool joint_direct_promotion_fits(std::optional<int> remaining)
{
    // Official risk R10 spent 26 seconds finding the consumable and
    // verifying contact. Budget for the next observation and Ready too.
    constexpr int promotion_and_hud_seconds = 34;
    return remaining && *remaining >= JointReadyReserveSeconds + promotion_and_hud_seconds;
}

inline bool joint_early_boss_layout_window(std::optional<int> remaining, int free_field_slots)
{
    return remaining && *remaining >= JointEarlyBossLayoutMinimumSeconds && free_field_slots >= 0 &&
           free_field_slots < 8;
}

inline bool joint_ready_reserves_remaining_time(std::optional<int> remaining, int free_field_slots)
{
    return remaining && *remaining > 0 && *remaining <= JointReadyObservationWindowSeconds && free_field_slots >= 0 &&
           free_field_slots < 8;
}

inline bool joint_ready_without_round_number(std::optional<int> remaining, int free_field_slots)
{
    // A full observer pass can take five seconds, with another read
    // required if clicking Ready opens a confirmation dialog.
    return remaining && *remaining >= 2 && *remaining <= JointReadyObservationWindowSeconds &&
           free_field_slots >= 0 && free_field_slots < 8;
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
