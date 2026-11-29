#include "Task/MiniGame/SPA/SPASpatialActionDeadline.h"
#include "Task/MiniGame/SPA/SPAPreparationDeadline.h"
#include <cassert>
#include <chrono>
#include <iostream>

int main()
{
    using namespace asst::spa;
    using Action = SpatialPreparationAction;
    using Phase = SpatialPreparationPhase;
    for (const auto action : { Action::Move, Action::Face, Action::Swap }) {
        const int admission = action == Action::Swap ? 45 : 35;
        const int before_hold = action == Action::Swap ? 35 : 30;
        assert(spatial_action_minimum_seconds(action, Phase::Admission) == admission);
        assert(spatial_action_minimum_seconds(action, Phase::BeforeHold) == before_hold);
        assert(spatial_action_fits_preparation(admission, action, Phase::Admission));
        assert(!spatial_action_fits_preparation(admission - 1, action, Phase::Admission));
        assert(spatial_action_fits_preparation(before_hold, action, Phase::BeforeHold));
        assert(!spatial_action_fits_preparation(before_hold - 1, action, Phase::BeforeHold));
        assert(!spatial_action_fits_preparation(0, action, Phase::Admission));
        assert(!spatial_action_fits_preparation(-1, action, Phase::BeforeHold));
        assert(spatial_action_fits_preparation(std::nullopt, action, Phase::Admission));
        assert(spatial_action_fits_preparation(std::nullopt, action, Phase::BeforeHold));
        for (const auto remaining : { -1, 0, 1, 180 }) {
            assert(spatial_action_fits_preparation(remaining, action, Phase::Cleanup));
        }
        assert(spatial_action_fits_preparation(std::nullopt, action, Phase::Cleanup));
    }

    // Official Risk R9: the 35-second quote fit, but the next refresh at
    // 16 seconds consumed the rest of preparation before Ready.
    assert(joint_shop_refresh_fits(35));
    assert(joint_shop_refresh_fits(28));
    assert(!joint_shop_refresh_fits(27));
    assert(!joint_shop_refresh_fits(16));
    assert(joint_shop_refresh_fits(std::nullopt));

    // Official Risk R13 sold a unit at 33 seconds and reached Ready with
    // the sale proceeds still in the wallet. Budget the whole transaction.
    assert(!joint_funded_purchase_fits(33, 1, false));
    assert(!joint_funded_purchase_fits(44, 1, false));
    assert(joint_funded_purchase_fits(45, 1, false));
    assert(!joint_funded_purchase_fits(59, 2, false));
    assert(joint_funded_purchase_fits(60, 2, false));
    assert(!joint_funded_purchase_fits(29, 0, false));
    assert(joint_funded_purchase_fits(30, 0, false));
    assert(!joint_funded_purchase_fits(70, 1, true));
    assert(joint_funded_purchase_fits(71, 1, true));
    assert(!joint_funded_purchase_fits(std::nullopt, 1, false));

    assert(!joint_grid_scan_fits(32));
    assert(!joint_grid_scan_fits(44));
    assert(!joint_grid_scan_fits(47));
    assert(!joint_grid_scan_fits(55));
    assert(joint_grid_scan_fits(56));
    assert(!joint_grid_scan_fits(std::nullopt));
    assert(!joint_field_replacement_fits(28));
    assert(!joint_field_replacement_fits(39));
    assert(joint_field_replacement_fits(40));
    assert(!joint_field_replacement_fits(std::nullopt));
    assert(!joint_direct_promotion_fits(32));
    assert(!joint_direct_promotion_fits(41));
    assert(joint_direct_promotion_fits(42));
    assert(!joint_direct_promotion_fits(std::nullopt));

    assert(joint_ready_reserves_remaining_time(8, 7));
    assert(joint_ready_reserves_remaining_time(8, 0));
    // Official risk R2 still had 5 gold and 23 seconds after deploying.
    assert(!joint_ready_reserves_remaining_time(23, 6));
    assert(joint_ready_reserves_remaining_time(9, 7));
    // Official Risk R3 retained 11 seconds after deployment but a shop upgrade consumed the next read.
    assert(joint_ready_reserves_remaining_time(11, 6));
    assert(joint_ready_reserves_remaining_time(14, 0));
    assert(!joint_ready_reserves_remaining_time(15, 7));
    assert(!joint_promotion_purchase_fits(25));
    assert(!joint_promotion_purchase_fits(47));
    assert(joint_promotion_purchase_fits(48));
    assert(!joint_equipment_assignment_fits(28));
    assert(!joint_equipment_assignment_fits(39));
    assert(joint_equipment_assignment_fits(40));
    assert(!joint_ready_reserves_remaining_time(0, 7));
    assert(!joint_ready_reserves_remaining_time(15, 8));
    assert(!joint_ready_reserves_remaining_time(15, -1));
    assert(!joint_ready_reserves_remaining_time(std::nullopt, 7));
    assert(joint_ready_without_round_number(8, 2));
    assert(joint_ready_without_round_number(2, 0));
    assert(joint_ready_without_round_number(9, 0));
    assert(joint_ready_without_round_number(14, 7));
    assert(!joint_ready_without_round_number(15, 0));
    assert(!joint_ready_without_round_number(1, 0));
    assert(!joint_ready_without_round_number(5, 8));
    assert(!joint_ready_without_round_number(std::nullopt, 2));
    // The R14 shop opened with 167 seconds, then its promotion left 48.
    assert(joint_early_boss_layout_window(167, 0));
    assert(joint_early_boss_layout_window(50, 6));
    assert(!joint_early_boss_layout_window(48, 0));
    assert(!joint_early_boss_layout_window(167, 8));
    assert(!joint_early_boss_layout_window(167, -1));
    assert(!joint_early_boss_layout_window(std::nullopt, 0));

    assert(replacement_window_before_shop_refresh(60, false));
    assert(replacement_window_before_shop_refresh(48, false));
    assert(!replacement_window_before_shop_refresh(61, false));
    assert(!replacement_window_before_shop_refresh(41, false));
    assert(!replacement_window_before_shop_refresh(54, true));
    assert(replacement_window_before_shop_refresh(60, true));
    assert(!replacement_window_before_shop_refresh(71, true));
    assert(!replacement_window_before_shop_refresh(std::nullopt, false));

    const auto now = PreparationDeadline::Clock::time_point {} + std::chrono::hours(24);
    PreparationDeadline clock;
    const auto admission_snapshot = clock.observe(4, 45, now);
    assert(spatial_action_fits_preparation(admission_snapshot, Action::Swap, Phase::Admission));
    // OCR/identity work consumed time. A missing fresh digit preserves the
    // verified clock, not the old number and not an unlimited unknown budget.
    auto remaining = clock.observe(4, std::nullopt, now + std::chrono::seconds(10));
    assert(remaining == 35);
    assert(spatial_action_fits_preparation(remaining, Action::Swap, Phase::BeforeHold));
    remaining = clock.observe(4, std::nullopt, now + std::chrono::seconds(11));
    assert(remaining == 34);
    assert(!spatial_action_fits_preparation(remaining, Action::Swap, Phase::BeforeHold));
    assert(spatial_action_fits_preparation(admission_snapshot, Action::Swap, Phase::BeforeHold));
    // This contrast catches a caller incorrectly reusing its initial snapshot.
    remaining = clock.observe(4, 45, now + std::chrono::seconds(12));
    assert(remaining == 33); // Repeated stale OCR cannot extend the deadline.
    assert(!spatial_action_fits_preparation(remaining, Action::Swap, Phase::BeforeHold));
    remaining = clock.observe(4, std::nullopt, now + std::chrono::seconds(46));
    assert(remaining == 0);
    assert(!spatial_action_fits_preparation(remaining, Action::Face, Phase::BeforeHold));
    assert(spatial_action_fits_preparation(remaining, Action::Swap, Phase::Cleanup));

    // A round with no verified timer is genuinely unknown. It must neither
    // inherit the expired prior round nor block ordinary solo/joint planning.
    remaining = clock.observe(5, std::nullopt, now + std::chrono::seconds(47));
    assert(!remaining);
    assert(spatial_action_fits_preparation(remaining, Action::Move, Phase::Admission));
    assert(spatial_action_fits_preparation(remaining, Action::Swap, Phase::BeforeHold));

    // A complete census can finish just after its cutoff. Registration
    // must still read the same clock, and so must its later held input.
    PreparationDeadline roster_clock;
    assert(joint_grid_scan_fits(roster_clock.observe(14, 65, now)));
    assert(!joint_grid_scan_fits(roster_clock.observe(14, std::nullopt, now + std::chrono::seconds(10))));
    PreparationDeadline grid_clock;
    assert(joint_grid_scan_fits(grid_clock.observe(14, 68, now)));
    assert(joint_grid_scan_fits(grid_clock.observe(14, std::nullopt, now + std::chrono::seconds(12))));
    assert(!joint_grid_scan_fits(grid_clock.observe(14, std::nullopt, now + std::chrono::seconds(13))));

    PreparationDeadline move_clock;
    assert(spatial_action_fits_preparation(move_clock.observe(1, 35, now), Action::Move, Phase::Admission));
    remaining = move_clock.observe(1, std::nullopt, now + std::chrono::seconds(5));
    assert(remaining == 30 && spatial_action_fits_preparation(remaining, Action::Move, Phase::BeforeHold));
    remaining = move_clock.observe(1, std::nullopt, now + std::chrono::seconds(6));
    assert(remaining == 29 && !spatial_action_fits_preparation(remaining, Action::Move, Phase::BeforeHold));
    assert(spatial_action_fits_preparation(remaining, Action::Move, Phase::Cleanup));

    // A 45-second frame taking six seconds to capture/recognize leaves 39,
    // not a new 45-second window at the observer's return boundary.
    PreparationDeadline frame_clock;
    remaining = frame_clock.observe_frame(4, 45, now, now + std::chrono::seconds(6));
    assert(remaining == 39);
    assert(!spatial_action_fits_preparation(remaining, Action::Swap, Phase::Admission));
    assert(spatial_action_fits_preparation(remaining, Action::Move, Phase::Admission));
    // Cached digits are not a fresh clock source, including when they claim
    // much more time than the live deadline or arrive after its expiry.
    remaining = frame_clock.observe_frame(4, 180, std::nullopt, now + std::chrono::seconds(30));
    assert(remaining == 15);
    remaining = frame_clock.observe_frame(4, 180, std::nullopt, now + std::chrono::seconds(46));
    assert(remaining == 0);
    assert(!spatial_action_fits_preparation(remaining, Action::Face, Phase::BeforeHold));
    assert(spatial_action_fits_preparation(remaining, Action::Face, Phase::Cleanup));
    // A cached frame in a new round must clear stale digits without turning
    // an expired same-round clock into an unlimited unknown clock above.
    assert(!frame_clock.observe_frame(5, 180, std::nullopt, now + std::chrono::seconds(47)));
    using namespace std::chrono_literals;
    PreparationDeadline joint_round_twelve;
    assert(joint_round_twelve.observe(12, 114, now) == 114);
    assert(joint_round_twelve.observe(12, 110, now + 4s) == 110);
    assert(joint_round_twelve.observe(12, 6, now + 8s) == 6);
    assert(joint_round_twelve.correction_requires_confirmation());
    assert(joint_round_twelve.observe(12, 104, now + 10s) == 104);
    assert(!joint_round_twelve.correction_requires_confirmation());
    assert(joint_round_twelve.observe(12, 5, now + 11s) == 5);
    assert(joint_round_twelve.observe(12, 5, now + 11s) == 5);
    assert(joint_round_twelve.correction_requires_confirmation());
    assert(joint_round_twelve.observe(12, 4, now + 12s) == 4);
    assert(!joint_round_twelve.correction_requires_confirmation());
    PreparationDeadline missing_after_shortening;
    assert(missing_after_shortening.observe(12, 110, now) == 110);
    assert(missing_after_shortening.observe(12, 6, now + 4s) == 6);
    assert(missing_after_shortening.correction_requires_confirmation());
    assert(missing_after_shortening.observe(12, std::nullopt, now + 11s) == 99);
    assert(!missing_after_shortening.correction_requires_confirmation());
    PreparationDeadline joint_boss_round;
    assert(joint_boss_round.observe(14, 78, now) == 78);
    assert(joint_boss_round.observe(14, 168, now + 9s) == 69);
    assert(joint_boss_round.correction_requires_confirmation());
    assert(joint_boss_round.observe(14, 168, now + 9s) == 69);
    assert(joint_boss_round.correction_requires_confirmation());
    assert(joint_boss_round.observe(14, 165, now + 12s) == 165);
    assert(!joint_boss_round.correction_requires_confirmation());
    remaining = frame_clock.observe_frame(5, 40, now + std::chrono::seconds(48), now + std::chrono::seconds(55));
    assert(remaining == 33);
    // Floor fractional elapsed time conservatively, and reject a future
    // timestamp rather than creating a deadline beyond the current frame.
    PreparationDeadline subsecond_clock;
    assert(subsecond_clock.observe_frame(1, 35, now, now + std::chrono::milliseconds(1)) == 34);
    assert(subsecond_clock.observe_frame(1, 180, now + std::chrono::hours(1), now + std::chrono::seconds(36)) == 0);
    PreparationDeadline cached_only_clock;
    assert(!cached_only_clock.observe_frame(1, 90, std::nullopt, now));

    assert(!spatial_action_fits_preparation(std::nullopt, static_cast<Action>(99), Phase::Admission));
    assert(!spatial_action_fits_preparation(std::nullopt, Action::Move, static_cast<Phase>(99)));
    assert(!joint_promotion_capacity_fits(std::nullopt, true));
    assert(!joint_promotion_capacity_fits(75, true));
    assert(joint_promotion_capacity_fits(76, true));
    assert(!joint_promotion_capacity_fits(38, false));
    assert(joint_promotion_capacity_fits(39, false));
    std::cout
        << "Spatial action deadline boundaries passed; thresholds are sample margins and joint use is unverified\n";
}
