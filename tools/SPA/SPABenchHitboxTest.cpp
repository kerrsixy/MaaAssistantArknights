#include "Task/MiniGame/SPA/SPABenchHitbox.h"
#include <cassert>
#include <iostream>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

int main()
{
    using namespace asst::spa;
    // Unmodified batch2 R9 source-discovery failure; not a successful retry.
    const auto failed = cv::imread("bench_sale_head_occluded_live.png");
    const auto selected = cv::imread("selected_panel_title_live.png");
    assert(failed.size() == cv::Size(1280, 720));
    assert(selected.size() == failed.size());
    const cv::Point source(964, 450);
    const cv::Point exposed(964, 420);
    assert(bench_inspection_panel_absent(failed));
    assert(!bench_inspection_panel_absent(selected));
    assert(exposed_bench_head(failed, source) == exposed);
    const cv::Point inventory_contact(947, 474);
    assert(bench_inventory_inspection_point(failed, source) == inventory_contact);
    assert(!overlaps_expanded_shop_controls(inventory_contact + cv::Point(2, 0)));
    assert(bench_inventory_inspection_point(failed, cv::Point(883, 450)) == cv::Point(883, 480));
    assert(!bench_inventory_inspection_point(failed, cv::Point(1040, 450)));
    // Identical-frame replay proves the geometry and unchanged-panel gates,
    // not that the live game has accepted any click or sold this operator.
    assert(bench_head_retry_target(failed, failed, source, false) == exposed);
    assert(!bench_head_retry_target(failed, failed, source, true));
    assert(!bench_head_retry_target(failed, selected, source, false));
    assert(!bench_head_retry_target(selected, failed, source, false));

    // A correct or unreadable open panel must never be clicked through.
    auto unreadable_panel = failed.clone();
    selected(cv::Rect(0, 170, 180, 180)).copyTo(unreadable_panel(cv::Rect(0, 170, 180, 180)));
    assert(!bench_head_retry_target(failed, unreadable_panel, source, false));

    // Neighboring operators, a freeze control itself, and non-bench points do
    // not inherit the final slot's visible head or badge.
    for (const auto other : { cv::Point(883, 450),
                              cv::Point(943, 450),
                              cv::Point(970, 450),
                              cv::Point(1040, 450),
                              cv::Point(964, 420),
                              cv::Point(964, 395) }) {
        assert(!bench_head_retry_target(failed, failed, other, false));
    }
    auto no_badge = failed.clone();
    no_badge(cv::Rect(918, 378, 34, 36)).setTo(cv::Scalar(150, 165, 180));
    assert(!bench_head_retry_target(failed, no_badge, source, false));
    auto no_head = failed.clone();
    no_head(cv::Rect(954, 412, 21, 15)).setTo(cv::Scalar(100, 140, 180));
    assert(!bench_head_retry_target(failed, no_head, source, false));

    // Synthetic occlusion uses real freeze-button pixels from the same frame;
    // texture alone cannot make that control an operator's exposed head.
    auto frozen_head = failed.clone();
    failed(cv::Rect(986, 447, 21, 15)).copyTo(frozen_head(cv::Rect(954, 412, 21, 15)));
    assert(!bench_head_retry_target(failed, frozen_head, source, false));

    auto changed_page = failed.clone();
    changed_page(cv::Rect(0, 170, 180, 180)) += cv::Scalar(8, 8, 8);
    assert(!bench_head_retry_target(failed, changed_page, source, false));
    assert(!bench_head_retry_target(cv::Mat(), failed, source, false));
    assert(!bench_head_retry_target(failed, cv::Mat(720, 1280, CV_8UC1), source, false));

    // D4 R14. The old head probe left the panel closed and the normal foot
    // coordinate falls inside the freeze button. The exposed shoulder is
    // eligible for inspection, but no fixture certifies input or identity.
    const auto elite = cv::imread("bench_elite_rightmost_occluded_live.png");
    assert(elite.size() == failed.size());
    const cv::Point elite_slot(963, 450);
    const cv::Point shoulder(947, 446);
    assert(exposed_bench_head(elite, elite_slot) == cv::Point(963, 420));
    assert(exposed_bench_shoulder(elite, elite_slot) == shoulder);
    assert(!overlaps_expanded_shop_controls(shoulder + cv::Point(2, 0)));
    assert(bench_shoulder_retry_target(elite, elite, elite_slot, false) == shoulder);
    assert(!bench_shoulder_retry_target(elite, elite, elite_slot, true));
    assert(!bench_shoulder_retry_target(elite, selected, elite_slot, false));
    assert(!bench_shoulder_retry_target(elite, failed, elite_slot, false));
    assert(!bench_shoulder_retry_target(failed, failed, source, false));
    assert(!verified_bench_grab_point(elite, elite_slot, elite_slot, {}));
    assert(!verified_bench_grab_point(elite, elite_slot, elite_slot, cv::Point(963, 480)));
    assert(verified_bench_grab_point(elite, elite_slot, elite_slot, shoulder) == shoulder);
    assert(verified_bench_grab_point(elite, cv::Point(883, 450), elite_slot, shoulder) == cv::Point(883, 480));
    auto shoulder_hidden = elite.clone();
    elite(cv::Rect(982, 447, 7, 15)).copyTo(shoulder_hidden(cv::Rect(943, 441, 7, 15)));
    assert(!bench_shoulder_retry_target(elite, shoulder_hidden, elite_slot, false));
    assert(!verified_bench_grab_point(shoulder_hidden, elite_slot, elite_slot, shoulder));

    // Christine is a purchasable operator with a low model. The genuine
    // R5/R6 frames reproduce source discovery with and without other units.
    const cv::Point christine(761, 450);
    for (const auto* file : { "bench_christine_with_operators_live.png", "bench_christine_alone_live.png" }) {
        const auto frame = cv::imread(file);
        assert(frame.size() == failed.size());
        const auto old = bench_source_centres(frame);
        const auto revised = bench_source_centres(frame, true);
        assert(std::find(old.begin(), old.end(), christine) == old.end());
        assert(std::count(revised.begin(), revised.end(), christine) == 1);
        assert(revised.size() == old.size() + 1);
        assert(!bench_christine_sprite_visible(frame, cv::Point(842, 450)));
        auto badge_only = frame.clone();
        badge_only(cv::Rect(741, 456, 50, 35)).setTo(cv::Scalar(30, 30, 30));
        const auto no_sprite = bench_source_centres(badge_only, true);
        assert(std::find(no_sprite.begin(), no_sprite.end(), christine) == no_sprite.end());
    }
    assert(bench_source_centres(failed, true) == bench_source_centres(failed));

    // The real round-9 III badge has a bright numeral over 41% of its
    // inner area. The old scan probed only the other three occupied slots.
    const auto tier_three = cv::imread("bench_tier_three_glyph_live.png");
    assert(tier_three.size() == failed.size());
    const cv::Point missing_slot(681, 450);
    const std::vector<cv::Point> other_slots { { 761, 450 }, { 842, 450 }, { 923, 450 } };
    auto expected_slots = other_slots;
    expected_slots.insert(expected_slots.begin(), missing_slot);
    assert(bench_source_centres(tier_three) == expected_slots);

    auto neutral_glyph = tier_three.clone();
    auto glyph = neutral_glyph(cv::Rect(642, 389, 18, 18));
    cv::Mat hsv, turquoise;
    cv::cvtColor(glyph, hsv, cv::COLOR_BGR2HSV);
    cv::inRange(hsv, cv::Scalar(73, 120, 125), cv::Scalar(111, 255, 255), turquoise);
    glyph.setTo(cv::Scalar(180, 180, 180), turquoise);
    assert(bench_source_centres(neutral_glyph) == other_slots);

    auto absent_sprite = tier_three.clone();
    absent_sprite(cv::Rect(647, 412, 68, 54)).setTo(cv::Scalar(105, 141, 173));
    assert(bench_source_centres(absent_sprite) == other_slots);

    // N12 round 6: Meteor's badge is joined to the returned operator's sprite.
    // Only one intact badge remains, so there is no spacing measurement.
    const auto exchanged = cv::imread("bench_displaced_tier_badge_merged_live.png");
    assert(exchanged.size() == failed.size());
    const std::vector<cv::Point> exchanged_slots { { 761, 450 }, { 923, 450 } };
    assert(bench_source_centres(exchanged) == exchanged_slots);
    auto without_displaced_numeral = exchanged.clone();
    without_displaced_numeral(cv::Rect(728, 390, 8, 16)).setTo(cv::Scalar(58, 58, 58));
    assert((bench_source_centres(without_displaced_numeral) == std::vector<cv::Point> { { 923, 450 } }));

    // D7 round 7: the leftmost tier I badge merges with the adjacent ice
    // and sprite silhouette. The other three badges still establish the row.
    const auto bench_strip = cv::imread("bench_leading_badge_merged_live.png");
    assert(bench_strip.size() == cv::Size(460, 140));
    cv::Mat leftmost(failed.size(), CV_8UC3, cv::Scalar::all(0));
    bench_strip.copyTo(leftmost(cv::Rect(510, 360, bench_strip.cols, bench_strip.rows)));
    auto expected_leading_slots = other_slots;
    expected_leading_slots.insert(expected_leading_slots.begin(), { 680, 450 });
    assert(bench_source_centres(leftmost) == expected_leading_slots);
    auto missing_badge = leftmost.clone();
    missing_badge(cv::Rect(645, 389, 7, 17)).setTo(cv::Scalar::all(55));
    assert(bench_source_centres(missing_badge) == other_slots);
    auto missing_body = leftmost.clone();
    missing_body(cv::Rect(647, 412, 68, 54)).setTo(cv::Scalar::all(100));
    assert(bench_source_centres(missing_body) == other_slots);

    // D7 round 9: both outgoing operators are in the first two slots.
    // The row remains empty further left and a missing numeral stops recovery.
    const auto two_badges = cv::imread("bench_two_leading_badges_merged_live.png");
    assert(two_badges.size() == cv::Size(470, 140));
    cv::Mat two_leftmost(failed.size(), CV_8UC3, cv::Scalar::all(0));
    two_badges.copyTo(two_leftmost(cv::Rect(500, 360, two_badges.cols, two_badges.rows)));
    expected_leading_slots.insert(expected_leading_slots.begin(), { 599, 450 });
    assert(bench_source_centres(two_leftmost) == expected_leading_slots);
    two_leftmost(cv::Rect(645, 389, 7, 17)).setTo(cv::Scalar::all(55));
    assert(bench_source_centres(two_leftmost) == other_slots);

    // N12 R14, before the failed sale attempt. Both rightmost tier I badges
    // are joined to the map shadow, and the other eight anchor their row.
    const auto full_strip = cv::imread("bench_two_trailing_badges_merged_live.png");
    assert(full_strip.size() == cv::Size(900, 140));
    cv::Mat full_bench(failed.size(), CV_8UC3, cv::Scalar::all(0));
    full_strip.copyTo(full_bench(cv::Rect(140, 360, full_strip.cols, full_strip.rows)));
    const std::vector<cv::Point> full_slots { { 236, 450 }, { 317, 450 }, { 398, 450 }, { 478, 450 }, { 559, 450 },
                                              { 640, 450 }, { 721, 450 }, { 802, 450 }, { 883, 450 }, { 964, 450 } };
    assert(bench_source_centres(full_bench) == full_slots);
    assert(!exposed_bench_head(full_bench, source));
    assert(exposed_bench_source_side(full_bench, source) == inventory_contact);
    assert(!exposed_bench_source_side(full_bench, full_slots[8]));
    auto hidden_trailing_sprite = full_bench.clone();
    hidden_trailing_sprite(cv::Rect(934, 436, 16, 50)).setTo(cv::Scalar::all(100));
    assert(!exposed_bench_source_side(hidden_trailing_sprite, source));
    auto blank_trailing_badge = full_bench.clone();
    blank_trailing_badge(cv::Rect(847, 388, 15, 21)).setTo(cv::Scalar::all(55));
    const std::vector<cv::Point> eight_slots(full_slots.begin(), full_slots.begin() + 8);
    assert(bench_source_centres(blank_trailing_badge) == eight_slots);

    // N12 R14 after a beacon reward. Plants and the bench trim occupy the
    // recovered badge/body regions of the empty slot between Meteor and Pallas.
    const auto reward_strip = cv::imread("bench_gap_after_beacon_live.png");
    assert(reward_strip.size() == cv::Size(900, 140));
    cv::Mat reward_bench(failed.size(), CV_8UC3, cv::Scalar::all(0));
    reward_strip.copyTo(reward_bench(cv::Rect(140, 360, reward_strip.cols, reward_strip.rows)));
    const auto reward_slots = bench_source_centres(reward_bench, true);
    const std::vector<cv::Point> occupied_after_reward {
        { 317, 450 }, { 479, 450 }, { 559, 450 }, { 640, 450 }, { 721, 450 }, { 802, 450 }, { 882, 450 }, { 963, 450 },
    };
    assert(reward_slots == occupied_after_reward);

    const auto right_edge_strip = cv::imread("bench_beacon_right_edge_live.png");
    assert(right_edge_strip.size() == cv::Size(290, 143));
    cv::Mat right_edge = cv::Mat::zeros(failed.size(), CV_8UC3);
    right_edge_strip.copyTo(right_edge(cv::Rect(720, 360, right_edge_strip.cols, right_edge_strip.rows)));
    const auto ordinary_slots = bench_source_centres(right_edge, true);
    assert(std::ranges::find(ordinary_slots, source) == ordinary_slots.end());
    auto with_edge = ordinary_slots;
    with_edge.push_back(source);
    assert(bench_source_centres(right_edge, true, true) == with_edge);
    assert(bench_inventory_inspection_point(right_edge, source, true) == inventory_contact);
    assert(!bench_inventory_inspection_point(right_edge, source));
    auto hidden_body = right_edge.clone();
    hidden_body(cv::Rect(934, 436, 16, 50)).setTo(cv::Scalar::all(100));
    const auto slots_with_hidden_body = bench_source_centres(hidden_body, true, true);
    assert(std::ranges::find(slots_with_hidden_body, source) == slots_with_hidden_body.end());
    right_edge(cv::Rect(920, 384, 28, 28)).setTo(cv::Scalar::all(100));
    const auto slots_without_badge = bench_source_centres(right_edge, true, true);
    assert(std::ranges::find(slots_without_badge, source) == slots_without_badge.end());

    std::cout << "bench sale hitbox and compact operator source frames passed; no live input\n";
}
