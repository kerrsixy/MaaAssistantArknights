#include "SPAStrategyCardTaskPlugin.h"
#include "SPAGuideRoutes.h"
#include "SPAImageEvidence.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <tuple>

#include "Config/GeneralConfig.h"
#include "Config/TemplResource.h"
#include "Controller/Controller.h"
#include "MaaUtils/NoWarningCV.hpp"
#include "SPAObservation.h"
#include "SPAOpeningControls.h"
#include "SPAStrategyEligibility.h"
#include "Task/ProcessTask.h"
#include "Vision/Matcher.h"
#include "Vision/OCRer.h"
#include <opencv2/imgproc.hpp>

namespace
{
std::string compact(std::string value)
{
    std::erase(value, ' ');
    std::erase(value, '\t');
    return value;
}

std::vector<int> opening_strategy_rows(const cv::Mat& image, const cv::Mat& edge, bool details_open)
{
    if (image.size() != cv::Size(1280, 720) || image.type() != CV_8UC3 || edge.empty()) {
        return {};
    }
    constexpr int top = 108;
    constexpr int bottom = 640;
    const int left = details_open ? 390 : 654;
    std::array<cv::Mat, 4> matches;
    for (int col = 0; col < 4; ++col) {
        cv::Mat gray;
        cv::cvtColor(
            image(cv::Rect(left + col * 140 - 2, top, 13, bottom - top + edge.rows)),
            gray,
            cv::COLOR_BGR2GRAY);
        cv::matchTemplate(gray, edge, matches[col], cv::TM_CCOEFF_NORMED);
    }
    std::vector<int> rows;
    double previous_score = 0;
    for (int y = top; y <= bottom; ++y) {
        int supported = 0;
        double score = 0;
        for (const auto& match : matches) {
            double confidence = 0;
            cv::minMaxLoc(match.row(y - top), nullptr, &confidence);
            if (confidence >= .91) {
                ++supported;
                score += confidence;
            }
        }
        if (supported < 2) {
            continue;
        }
        if (rows.empty() || y - rows.back() > 22) {
            rows.push_back(y);
            previous_score = score;
        }
        else if (score > previous_score) {
            rows.back() = y;
            previous_score = score;
        }
    }
    return rows;
}

bool opening_strategy_cell_selected(const cv::Mat& image, const asst::Rect& card)
{
    return asst::spa::opening_strategy_tile_highlighted(image, { card.x, card.y, card.width, card.height });
}
}

bool asst::spa::StrategyCardTaskPlugin::configure(int strategy_index, bool prefer_unclaimed, std::string strategy_id)
{
    // -1 means choose any currently available strategy card.  It is an
    // availability mode only; it must never be interpreted as a faction lock.
    if (strategy_index < -1 || strategy_index >= 16) {
        return false;
    }
    m_strategy_index = strategy_index;
    m_selected_strategy_index = strategy_index >= 0 ? strategy_index : -1;
    m_auto_selected = false;
    m_prefer_unclaimed = prefer_unclaimed;
    m_requested_strategy = std::move(strategy_id);
    return true;
}

bool asst::spa::StrategyCardTaskPlugin::verify(AsstMsg msg, const json::value& details) const
{
    return msg == AsstMsg::SubTaskStart && details.get("subtask", std::string()) == "ProcessTask" &&
           details.get("details", "task", std::string()) == "MiniGame@SPA@SelectStrategy";
}

bool asst::spa::StrategyCardTaskPlugin::_run()
{
    const auto selection_started = std::chrono::steady_clock::now();
    if (auto* process = dynamic_cast<ProcessTask*>(m_task_ptr)) {
        process->set_task_delay(180);
    }
    auto image = ctrler()->get_image();
    if (image.empty() || image.size() != cv::Size(1280, 720)) {
        return false;
    }
    // The strategy grid, stage header and confirmation control all live in
    // the central/right portion of the setup page.  Keep the left map chrome
    // out of OCR; this cuts the expensive first pass without changing any
    // coordinate semantics (OCRer returns screen-space rectangles).
    OCRer ocr(image, Rect(400, 0, 880, 720));
    auto recognized = ocr.analyze();
    if (!recognized) {
        return false;
    }
    const auto block_setup_transition = [&](const std::string& reason, bool battle_started_unverified) {
        auto blocked = basic_info_with_what("SPARunSetupBlocked");
        blocked["details"] = json::object { { "reason", reason },
                                            { "formation_page_verified", false },
                                            { "reopen_required", true },
                                            { "ready_clicked", false },
                                            { "battle_authorized", false },
                                            { "battle_started_unverified", battle_started_unverified },
                                            { "run_victory_verified", false } };
        callback(AsstMsg::SubTaskExtraInfo, blocked);
    };
    const auto transition_state = [&](const auto& texts) {
        bool ready_button = false;
        bool round_marker = false;
        bool remaining_marker = false;
        bool battle_target_page = false;
        bool activation_warning = false;
        bool formation_page = false;
        for (const auto& text : texts) {
            const auto value = compact(text.text);
            ready_button = ready_button || value.find("准备就绪") != std::string::npos;
            round_marker = round_marker || value.find("回合") != std::string::npos;
            remaining_marker = remaining_marker || value.find("剩余可放置角色") != std::string::npos;
            battle_target_page = battle_target_page || value.find("全局作战目标") != std::string::npos ||
                                 value.find("消灭敌方领袖") != std::string::npos ||
                                 value.find("战斗目标") != std::string::npos;
            activation_warning = activation_warning || value.find("难以在模拟中激活") != std::string::npos ||
                                 value.find("盟约难以") != std::string::npos;
            formation_page = formation_page || value.find("3/3") != std::string::npos ||
                             value.find("自选编队") != std::string::npos ||
                             value.find("确定自选编队") != std::string::npos;
        }
        const bool preparation_hud = ready_button && (round_marker || remaining_marker);
        // The game renders this warning on the 3/3 formation page before the
        // operator choices are applied.  Let FormationSelectTaskPlugin handle
        // that page; only block when the warning appears outside a verified
        // formation context or remains after formation selection.
        if (activation_warning && !formation_page) {
            block_setup_transition("Game warns that the selected formation cannot reliably activate a pact", false);
            return true;
        }
        if (battle_target_page) {
            block_setup_transition("Battle objective page appeared before verified 3/3 formation", true);
            return true;
        }
        if (preparation_hud) {
            block_setup_transition("Preparation HUD appeared before verified 3/3 formation", false);
            return true;
        }
        return false;
    };
    bool stage_two = false;
    bool stage_three_already = false;
    for (const auto& text : *recognized) {
        const auto value = compact(text.text);
        if ((value.find("2/3") != std::string::npos || value == "请选择策略") && text.score >= 0.8) {
            stage_two = true;
        }
        if ((value.find("3/3") != std::string::npos || value.find("确定自选编队") != std::string::npos) &&
            text.score >= 0.8) {
            stage_three_already = true;
        }
    }
    if (stage_three_already) {
        if (transition_state(*recognized)) {
            return false;
        }
        if (auto* process = dynamic_cast<ProcessTask*>(m_task_ptr)) {
            process->override_next("MiniGame@SPA@SelectStrategy", { "MiniGame@SPA@SelectFormation" });
        }
        auto info = basic_info_with_what("SPAStrategyCardSelected");
        info["details"] = json::object { { "strategy_index", m_selected_strategy_index },
                                         { "stage_two_verified", false },
                                         { "stage_three_verified", true },
                                         { "selection_observed", false },
                                         { "advanced_before_task", true },
                                         { "auto_selected", false } };
        callback(AsstMsg::SubTaskExtraInfo, info);
        return true;
    }
    if (!stage_two) {
        LogError << "SPA strategy card task did not see the verified 2/3 page";
        return false;
    }
    const bool joint_mode = m_context_provider && m_context_provider().mode == "joint";
    const auto own_turn_verified = [](const auto& texts) {
        std::vector<TextObservation> observations;
        for (const auto& text : texts) {
            observations.push_back({ text.text, text.score, text.rect.x, text.rect.y });
        }
        return joint_strategy_own_turn(observations);
    };
    if (joint_mode && !own_turn_verified(*recognized)) {
        if (auto* process = dynamic_cast<ProcessTask*>(m_task_ptr)) {
            process->override_next("MiniGame@SPA@SelectStrategy", { "MiniGame@SPA@LifecycleWait" });
        }
        return true;
    }
    save_evidence(image, utils::path("debug/SPA/strategy_opening"), false);
    auto countdown_seconds = opening_strategy_display_countdown(image);
    for (const auto& text : *recognized) {
        if (text.score >= .9 && text.rect.x >= 1100 && text.rect.x < 1235 && text.rect.y < 72 &&
            text.rect.height >= 28) {
            if (const auto seconds = opening_strategy_countdown_seconds(compact(text.text))) {
                countdown_seconds = std::min(countdown_seconds.value_or(*seconds), *seconds);
            }
        }
    }
    // Use the conservative capture start and leave time to come back to the
    // winning viewport, read its details and confirm before the game assigns a card.
    const auto opening_context = m_context_provider ? m_context_provider() : OpeningStrategyContext {};
    const auto requested_pact = declared_strategy_pact(m_requested_strategy);
    const bool requested_pact_banned =
        !requested_pact.empty() &&
        std::ranges::find(opening_context.disabled_pacts, requested_pact) != opening_context.disabled_pacts.end();
    const bool requested_mode_available =
        !m_requested_strategy.empty() && strategy_available_in_mode(m_requested_strategy, opening_context.mode);
    const bool use_solo_countdown =
        opening_context.mode == "independent" && requested_mode_available && !requested_pact_banned;
    const int inspection_seconds = opening_strategy_inspection_seconds(countdown_seconds, use_solo_countdown);
    const auto inspection_deadline = selection_started + std::chrono::seconds(inspection_seconds);
    bool details_open = std::any_of(recognized->begin(), recognized->end(), [](const auto& text) {
        return text.score >= 0.8 && text.text.find("确认选择") != std::string::npos && text.rect.x >= 970;
    });
    const auto& tile_edge = TemplResource::get_instance().get_templ("MiniGame@SPA@OpeningStrategyTileEdge.png");
    cv::Mat edge;
    if (!tile_edge.empty()) {
        cv::cvtColor(tile_edge, edge, cv::COLOR_BGR2GRAY);
    }
    const auto slot_at = [&](int index, const std::vector<int>& rows, bool panel_open) {
        const auto [x, initial_y, width, height] = opening_strategy_card_rect(index, panel_open);
        if (rows.empty()) {
            return Rect(x, initial_y, width, height);
        }
        const int y = rows.at(index / 4);
        return Rect(x, y, width, std::min(128, 705 - y));
    };
    const auto selected_tile_matches = [&](const cv::Mat& frame, int index, const Rect& clicked_slot) {
        // Opening the details panel can move the entire grid. Verify the
        // highlight against the same column on the post-click frame.
        const auto rows = opening_strategy_rows(frame, edge, true);
        const int x = opening_strategy_card_rect(index % 4, true)[0];
        if (rows.empty()) {
            return opening_strategy_cell_selected(
                frame,
                Rect(x, clicked_slot.y, clicked_slot.width, clicked_slot.height));
        }
        return std::count_if(rows.begin(), rows.end(), [&](int y) {
                   return std::abs(y - clicked_slot.y) < 65 &&
                          opening_strategy_cell_selected(frame, Rect(x, y, 125, 128));
               }) == 1;
    };
    const auto scroll = [&](bool down, bool short_reverse = false) {
        const int x = details_open ? 865 : 1115;
        int duration = down ? 400 : 350;
        if (ctrler()->get_controller_type() == ControllerType::Adb) {
            const auto multiplier = Config.get_options().adb_swipe_duration_multiplier;
            if (multiplier > 0) {
                duration = std::max(1, static_cast<int>(duration / multiplier));
            }
        }
        const bool moved =
            down ? ctrler()->swipe(Point(x, 640), Point(x, 315), duration)
                 : ctrler()->swipe(Point(x, short_reverse ? 315 : 150), Point(x, short_reverse ? 640 : 675), duration);
        return moved && sleep(240);
    };
    const auto drag_scrollbar = [&](int from, int to) {
        const int x = opening_strategy_scrollbar_x(details_open);
        return ctrler()->swipe(Point(x, from), Point(x, to), 430) && sleep(420);
    };
    const auto viewport_marker = [&](const cv::Mat& frame) {
        cv::Mat marker;
        cv::resize(frame(cv::Rect(details_open ? 390 : 654, 108, 545, 580)), marker, cv::Size(24, 24));
        return marker;
    };
    int selected_strategy_index = m_strategy_index;
    std::optional<Rect> selected_card;
    cv::Mat verified_highlight_frame;
    bool specific_selected = false;
    std::string expected_default_identity;
    int inspected_strategy_cards = 0;
    std::vector<std::string> occupied_reported;
    const auto report_occupied = [&](const std::optional<StrategyIdentity>& identity, bool occupied) {
        if (!identity || !occupied ||
            std::find(occupied_reported.begin(), occupied_reported.end(), identity->band_id) !=
                occupied_reported.end()) {
            return;
        }
        occupied_reported.push_back(identity->band_id);
        const auto declared = declared_strategy_pact(identity->band_id);
        const auto inferred = declared.empty() ? std::vector<std::string> {}
                                               : std::vector<std::string> { std::string(declared) };
        auto info = basic_info_with_what("SPAStrategyOccupiedObserved");
        info["details"] = json::object { { "strategy_id", identity->band_id },
                                         { "strategy_name", identity->name },
                                         { "occupied_strategy_ids", occupied_reported },
                                         { "occupied_label_verified", true },
                                         { "inferred_primary_pacts", inferred },
                                         { "inference_source", declared.empty() ? "general_strategy" : "declared_pact" },
                                         { "teammate_faction_verified", false } };
        callback(AsstMsg::SubTaskExtraInfo, info);
    };
    std::map<int, std::pair<std::string, bool>> first_page_observations;
    bool requested_search_fell_back = false;
    std::string requested_fallback_identity;
    if (!m_requested_strategy.empty()) {
        const auto identities = strategy_identities();
        const auto wanted = std::find_if(identities.begin(), identities.end(), [&](const auto& identity) {
            return identity.band_id == m_requested_strategy;
        });
        const bool portrait_available = !m_requested_portrait.empty();
        const auto initial_scrollbar = opening_strategy_scrollbar_center(image, details_open);
        int requested_scrolls = 0;
        int requested_probes = 0;
        const int catalogue_hint =
            wanted == identities.end() ? -1 : static_cast<int>(std::distance(identities.begin(), wanted));
        // Keep enough time to restore the first viewport, inspect a fallback
        // card, and confirm it even when the requested strategy is absent.
        const auto deadline = inspection_deadline - std::chrono::seconds(12);
        const int max_viewports = portrait_available ? 12 : 7;
        cv::Mat last_marker;
        std::optional<int> scrollbar_before_scroll;
        bool reprobed_after_panel_open = false;
        bool requested_unavailable = false;
        for (int page = 0; wanted != identities.end() && requested_mode_available && !requested_pact_banned &&
                           page < max_viewports && !need_exit() && std::chrono::steady_clock::now() < deadline &&
                           !specific_selected && !requested_unavailable;
             ++page) {
            image = ctrler()->get_image();
            const auto marker = viewport_marker(image);
            const auto scrollbar = opening_strategy_scrollbar_center(image, details_open);
            const bool thumb_unchanged =
                scrollbar && scrollbar_before_scroll && std::abs(*scrollbar - *scrollbar_before_scroll) <= 2;
            if (thumb_unchanged ||
                (!last_marker.empty() && cv::norm(marker, last_marker, cv::NORM_L1) / (marker.total() * 3) < 3)) {
                break;
            }
            auto rows = opening_strategy_rows(image, edge, details_open);
            if (page > 0 && rows.empty()) {
                break;
            }
            const int slots = rows.empty() ? 16 : std::min(16, static_cast<int>(rows.size()) * 4);
            auto probes = opening_strategy_probe_order(slots, page == 0 ? catalogue_hint : -1);
            const bool panel_was_open = details_open;
            if (portrait_available) {
                std::vector<std::pair<double, int>> matches;
                double best_portrait_score = 0;
                for (const int index : probes) {
                    const auto slot = slot_at(index, rows, details_open);
                    if (slot.height < 116) {
                        continue;
                    }
                    const auto portrait = strategy_portrait(image, cv::Rect(slot.x - 1, slot.y, 128, 128));
                    const double score = strategy_portrait_similarity(m_requested_portrait, portrait);
                    best_portrait_score = std::max(best_portrait_score, score);
                    if (score >= StrategyPortraitHintThreshold) {
                        matches.emplace_back(score, index);
                    }
                }
                std::ranges::sort(matches, std::greater {});
                probes.clear();
                for (std::size_t i = 0; i < std::min<std::size_t>(2, matches.size()); ++i) {
                    probes.push_back(matches[i].second);
                }
                // Portraits can look different between the report and opening
                // grid. Give the first-page catalogue hint one OCR-verified
                // probe before scrolling past a requested card.
                if (probes.empty() && page == 0 && catalogue_hint >= 0 && catalogue_hint < slots) {
                    probes.push_back(catalogue_hint);
                }
                const bool frame_saved =
                    save_evidence(image, utils::path("debug/SPA/strategy_requested_viewport"), false);
                auto viewport = basic_info_with_what("SPAStrategyRequestedViewport");
                viewport["details"] =
                    json::object { { "requested_strategy", m_requested_strategy },
                                   { "viewport", page },
                                   { "scrollbar_center", scrollbar.value_or(-1) },
                                   { "reobserved_after_panel_open", reprobed_after_panel_open && last_marker.empty() },
                                   { "rows", rows },
                                   { "candidate_slots", probes },
                                   { "best_portrait_score", best_portrait_score },
                                   { "frame_saved", frame_saved } };
                callback(AsstMsg::SubTaskExtraInfo, viewport);
            }
            for (const int index : probes) {
                if (details_open != panel_was_open || need_exit() || std::chrono::steady_clock::now() >= deadline) {
                    break;
                }
                const auto slot = slot_at(index, rows, details_open);
                if (!ctrler()->click(Point(slot.x + slot.width / 2, slot.y + slot.height / 2)) || !sleep(150)) {
                    return false;
                }
                ++requested_probes;
                auto panel_image = ctrler()->get_image();
                OCRer panel(panel_image, Rect(970, 320, 310, 400));
                bool identity = false, unavailable = false, occupied = false;
                bool confirmation = false;
                std::optional<StrategyIdentity> observed_identity;
                if (const auto details = panel.analyze()) {
                    for (const auto& text : *details) {
                        const auto value = compact(text.text);
                        if (text.score < 0.8) {
                            continue;
                        }
                        details_open = details_open || value.find("确认选择") != std::string::npos;
                        confirmation = confirmation || value.find("确认选择") != std::string::npos;
                        unavailable = unavailable || strategy_unavailable_label(value);
                        occupied = occupied || (text.score >= .9 && value == "已被选择");
                        if (text.rect.y < 345 || text.rect.y >= 455) {
                            continue;
                        }
                        for (const auto& known : identities) {
                            if (value == known.name || value == known.leader) {
                                observed_identity = known;
                                identity = known.band_id == wanted->band_id;
                                break;
                            }
                        }
                    }
                }
                const auto selected_slot = slot_at(index, rows, details_open);
                if (portrait_available && observed_identity && !identity) {
                    auto mismatch = basic_info_with_what("SPAStrategyRequestedPortraitMismatch");
                    mismatch["details"] = json::object { { "requested_strategy", m_requested_strategy },
                                                         { "observed_strategy", observed_identity->band_id },
                                                         { "viewport", page },
                                                         { "slot", index },
                                                         { "panel_opened", !panel_was_open && details_open } };
                    callback(AsstMsg::SubTaskExtraInfo, mismatch);
                }
                bool highlighted = identity ? selected_tile_matches(panel_image, index, slot)
                                            : opening_strategy_cell_selected(panel_image, selected_slot);
                bool enabled = highlighted && strategy_confirmation_enabled_on_frame(panel_image);
                const bool selection_reobserved = identity && confirmation && !unavailable && !enabled && sleep(180);
                if (selection_reobserved) {
                    // The title can become readable before the grid finishes sliding.
                    // Let the original selection settle before considering another card.
                    panel_image = ctrler()->get_image();
                    highlighted = selected_tile_matches(panel_image, index, slot);
                    enabled = highlighted && strategy_confirmation_enabled_on_frame(panel_image);
                }
                if (!highlighted) {
                    if (identity && confirmation) {
                        save_evidence(
                            panel_image,
                            utils::path("debug/SPA/strategy_requested_highlight_unverified"),
                            false);
                    }
                    report_occupied(observed_identity, occupied);
                    continue;
                }
                unavailable = unavailable || !enabled;
                report_occupied(observed_identity, occupied);
                if (page == 0 && observed_identity) {
                    first_page_observations[index] = { observed_identity->band_id, confirmation && !unavailable };
                }
                if (identity && confirmation && unavailable) {
                    requested_unavailable = true;
                    break;
                }
                const auto context = m_context_provider ? m_context_provider() : OpeningStrategyContext {};
                if (identity && observed_identity && confirmation && !unavailable &&
                    assess_opening_strategy(m_requested_strategy, context).eligible) {
                    specific_selected = true;
                    selected_strategy_index = index;
                    m_selected_strategy_index = index;
                    selected_card = selected_slot;
                    auto match = basic_info_with_what("SPAStrategyRequestedMatch");
                    match["details"] = json::object { { "requested_strategy", m_requested_strategy },
                                                      { "catalogue_hint", catalogue_hint },
                                                      { "viewport", page },
                                                      { "slot", index },
                                                      { "probed_cards", requested_probes },
                                                      { "report_portrait_available", portrait_available },
                                                      { "countdown_seconds", countdown_seconds.value_or(-1) },
                                                      { "selection_reobserved", selection_reobserved },
                                                      { "confirmation_issued", false } };
                    callback(AsstMsg::SubTaskExtraInfo, match);
                    break;
                }
            }
            if (!specific_selected && !requested_unavailable && portrait_available && !panel_was_open && details_open &&
                !reprobed_after_panel_open) {
                // Selecting a tile reflows the grid. Retry the now-visible
                // portrait on the settled panel-open layout before scrolling.
                reprobed_after_panel_open = true;
                last_marker.release();
                scrollbar_before_scroll.reset();
                --page;
                continue;
            }
            if (!specific_selected && !requested_unavailable && page + 1 < max_viewports &&
                std::chrono::steady_clock::now() < deadline && !need_exit()) {
                const auto settled = ctrler()->get_image();
                last_marker = viewport_marker(settled);
                scrollbar_before_scroll = opening_strategy_scrollbar_center(settled, details_open);
                if (!scroll(true)) {
                    return false;
                }
                ++requested_scrolls;
            }
        }
        if (!specific_selected) {
            auto fallback = basic_info_with_what("SPAStrategyFallback");
            const auto unlock = strategy_unlock_rule(m_requested_strategy);
            std::string reason = "Could not verify a selectable requested card within the opening search";
            if (!requested_mode_available) {
                reason = "Requested strategy is unavailable in this simulation mode";
            }
            if (requested_pact_banned) {
                reason = "Requested strategy's core pact is banned for the current simulation";
            }
            fallback["details"] =
                json::object { { "requested_strategy", m_requested_strategy },
                               { "reason", std::move(reason) },
                               { "requested_mode", opening_context.mode },
                               { "requested_pact_banned", requested_pact_banned },
                               { "probed_cards", requested_probes },
                               { "report_portrait_available", portrait_available },
                               { "viewport_scrolls", requested_scrolls },
                               { "countdown_seconds", countdown_seconds.value_or(-1) },
                               { "requested_search_budget_seconds", std::max(0, inspection_seconds - 12) },
                               { "selection_elapsed_ms",
                                 std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - selection_started)
                                     .count() },
                               { "explicitly_unavailable", requested_unavailable },
                               { "search_time_exhausted", std::chrono::steady_clock::now() >= deadline },
                               { "unlock_requirement", unlock ? std::string(unlock->description) : std::string() },
                               { "fallback", "default" },
                               { "badge_priority", m_prefer_unclaimed },
                               { "run_abandoned", false } };
            callback(AsstMsg::SubTaskExtraInfo, fallback);
            if (wanted != identities.end() && requested_mode_available && !requested_pact_banned &&
                !requested_unavailable) {
                requested_fallback_identity = m_requested_strategy;
            }
            m_requested_strategy.clear();
            requested_search_fell_back = requested_probes > 0 || requested_scrolls > 0;
            // Restore by thumb position when available instead of replaying
            // every swipe from a deep viewport.
            if (requested_scrolls > 0) {
                image = ctrler()->get_image();
                const auto current = opening_strategy_scrollbar_center(image, details_open);
                if (initial_scrollbar && current && std::abs(*initial_scrollbar - *current) > 2) {
                    const int x = opening_strategy_scrollbar_x(details_open);
                    if (!ctrler()->swipe(Point(x, *current), Point(x, *initial_scrollbar), 430) || !sleep(420)) {
                        return false;
                    }
                }
                const auto landed = opening_strategy_scrollbar_center(ctrler()->get_image(), details_open);
                if (!initial_scrollbar || !landed || std::abs(*initial_scrollbar - *landed) > 2) {
                    first_page_observations.clear();
                    // Even when scrolling cannot be verified, the fallback
                    // may choose from the current screen after its own OCR.
                }
            }
            image = ctrler()->get_image();
            OCRer current(image, Rect(400, 0, 880, 720));
            recognized = current.analyze();
            if (!recognized) {
                return false;
            }
            selected_strategy_index = -1;
        }
    }
    bool selected_badge_known = false;
    bool selected_completed = false;
    bool selected_orange_only = false;
    bool recovered_requested_identity = false;
    if (selected_strategy_index < 0) {
        // Card colour is visibility evidence, not tactical value. Read each
        // inspected card's actual identity and availability before comparing
        // current-season effects against the run's pact bans.
        auto& templates = TemplResource::get_instance();
        const auto& orange_badge = templates.get_templ("MiniGame@SPA@StrategyCompletedMark.png");
        const auto& silver_badge = templates.get_templ("MiniGame@SPA@StrategySilverMark.png");
        const auto identities = strategy_identities();
        const auto inspection_started = std::chrono::steady_clock::now();
        const auto deadline = inspection_deadline;
        std::optional<StrategyIdentity> initially_highlighted;
        bool initial_identity_conflict = false;
        bool initial_unavailable = false;
        for (const auto& text : *recognized) {
            if (text.score < .85 || text.rect.x < 970) {
                continue;
            }
            const auto value = compact(text.text);
            initial_unavailable = initial_unavailable || strategy_unavailable_label(value);
            if (text.rect.y < 345 || text.rect.y >= 455) {
                continue;
            }
            for (const auto& identity : identities) {
                if (value == identity.name || value == identity.leader) {
                    initial_identity_conflict =
                        initial_identity_conflict ||
                        (initially_highlighted && initially_highlighted->band_id != identity.band_id);
                    initially_highlighted = identity;
                }
            }
        }
        const bool use_initial_highlight = details_open && initially_highlighted && !initial_identity_conflict &&
                                           !initial_unavailable && strategy_confirmation_enabled_on_frame(image) &&
                                           first_page_observations.empty();
        std::vector<OpeningStrategyCard> candidates;
        std::map<int, std::string> identified;
        std::vector<std::vector<int>> viewport_rows;
        std::vector<std::optional<int>> viewport_scrollbars;
        json::array card_evidence;
        cv::Mat last_marker;
        bool sampled_from_bottom = false;
        int lower_viewport_recoveries = 0;
        bool general_candidate_seen = false;
        bool faction_candidate_seen = false;
        const int max_viewports = m_prefer_unclaimed ? 7 : requested_search_fell_back ? 3 : 4;
        for (int page = 0; page < max_viewports && !need_exit(); ++page) {
            image = ctrler()->get_image();
            auto page_scrollbar = opening_strategy_scrollbar_center(image, details_open);
            auto rows = opening_strategy_rows(image, edge, details_open);
            const auto is_new_viewport = [&] {
                const auto marker = viewport_marker(image);
                return last_marker.empty() || cv::norm(marker, last_marker, cv::NORM_L1) / (marker.total() * 3) >= 3;
            };
            const auto readable_viewport = [&] {
                return is_new_viewport() &&
                       (page == 0 || (!rows.empty() && (!sampled_from_bottom || page_scrollbar.has_value())));
            };
            if (sampled_from_bottom && !readable_viewport() &&
                std::chrono::steady_clock::now() + std::chrono::seconds(3) < deadline) {
                // The scrollbar can settle before the grid underneath it.
                if (!sleep(180)) {
                    return false;
                }
                image = ctrler()->get_image();
                page_scrollbar = opening_strategy_scrollbar_center(image, details_open);
                rows = opening_strategy_rows(image, edge, details_open);
                if (!readable_viewport() && !faction_candidate_seen &&
                    std::chrono::steady_clock::now() + std::chrono::seconds(3) < deadline) {
                    // At the exact end of the list the remaining tiles can
                    // be clipped. Move toward the nearest complete lower rows.
                    ++lower_viewport_recoveries;
                    if (!scroll(false, true)) {
                        return false;
                    }
                    image = ctrler()->get_image();
                    page_scrollbar = opening_strategy_scrollbar_center(image, details_open);
                    rows = opening_strategy_rows(image, edge, details_open);
                }
            }
            if (sampled_from_bottom && !faction_candidate_seen) {
                save_evidence(image, utils::path("debug/SPA/strategy_lower_viewport"), false);
            }
            // A candidate needs a stable grid and a restorable bookmark.
            if (!readable_viewport()) {
                break;
            }
            if (rows.size() > 4) {
                rows.resize(4);
            }
            viewport_rows.push_back(rows);
            viewport_scrollbars.push_back(page_scrollbar);
            const int slots = rows.empty() ? 16 : static_cast<int>(rows.size()) * 4;
            int initially_selected = -1;
            std::vector<OpeningStrategyCard> visible;
            for (int index = 0; index < slots; ++index) {
                const auto slot = slot_at(index, rows, details_open);
                if (page == 0 && use_initial_highlight && opening_strategy_cell_selected(image, slot)) {
                    initially_selected = initially_selected == -1 ? index : -2;
                }
                const auto has_badge = [&](const cv::Mat& badge_template) {
                    if (badge_template.empty()) {
                        return false;
                    }
                    Matcher badge(image, Rect(slot.x + 85, slot.y, 40, 45));
                    badge.set_templ(badge_template);
                    badge.set_threshold(.80);
                    return badge.analyze().has_value();
                };
                const bool orange = has_badge(orange_badge);
                const bool silver = (!orange || m_prefer_unclaimed) && has_badge(silver_badge);
                const bool completed = orange || silver;
                const bool templates_known = !orange_badge.empty() && !silver_badge.empty();
                visible.push_back({ index, false, completed || templates_known, completed, 0,
                                    templates_known && orange && !silver && m_prefer_unclaimed });
            }
            std::stable_sort(visible.begin(), visible.end(), [&](const auto& a, const auto& b) {
                return std::pair(a.index == initially_selected, m_prefer_unclaimed ? a.badge_priority() : 0) >
                       std::pair(b.index == initially_selected, m_prefer_unclaimed ? b.badge_priority() : 0);
            });
            // A deeper viewport may require a reset to the top and a replay of the scrolls to the chosen card.
            const auto return_margin = std::chrono::seconds(2 * page + 1);
            const auto page_budget = std::chrono::seconds(page == 0 && page_scrollbar ? 4 : 7);
            const auto page_deadline =
                std::min(deadline - return_margin, std::chrono::steady_clock::now() + page_budget);
            for (auto& candidate : visible) {
                const bool reuse_highlight = page == 0 && candidate.index == initially_selected;
                if (need_exit() || (!reuse_highlight && std::chrono::steady_clock::now() >= page_deadline)) {
                    break;
                }
                std::string id;
                bool selectable = false;
                const auto cached = first_page_observations.find(candidate.index);
                if (reuse_highlight) {
                    id = initially_highlighted->band_id;
                    selectable = true;
                }
                else if (page == 0 && cached != first_page_observations.end()) {
                    std::tie(id, selectable) = cached->second;
                }
                else {
                    const auto slot = slot_at(candidate.index, rows, details_open);
                    if (!ctrler()->click(Point(slot.x + slot.width / 2, slot.y + slot.height / 2)) || !sleep(100)) {
                        return false;
                    }
                    ++inspected_strategy_cards;
                    const auto panel_image = ctrler()->get_image();
                    OCRer panel(panel_image, Rect(970, 320, 310, 400));
                    std::optional<StrategyIdentity> identity;
                    bool unavailable = false, confirmation = false, occupied = false;
                    if (const auto texts = panel.analyze()) {
                        for (const auto& text : *texts) {
                            if (text.score < .85) {
                                continue;
                            }
                            const auto value = compact(text.text);
                            confirmation = confirmation || value.find("确认选择") != std::string::npos;
                            unavailable = unavailable || strategy_unavailable_label(value);
                            occupied = occupied || (text.score >= .9 && value == "已被选择");
                            for (const auto& known : identities) {
                                if (value == known.name || value == known.leader) {
                                    identity = known;
                                    break;
                                }
                            }
                        }
                    }
                    details_open = details_open || confirmation || identity.has_value();
                    if (!identity || !selected_tile_matches(panel_image, candidate.index, slot)) {
                        continue;
                    }
                    report_occupied(identity, occupied);
                    id = identity->band_id;
                    selectable = confirmation && !unavailable && strategy_confirmation_enabled_on_frame(panel_image);
                }
                const auto context = m_context_provider ? m_context_provider() : OpeningStrategyContext {};
                const auto assessment = assess_opening_strategy(id, context);
                candidate.available = selectable && assessment.eligible;
                candidate.support_score = assessment.score;
                candidate.index += 16 * page;
                identified.emplace(candidate.index, id);
                candidates.push_back(candidate);
                const auto pact = declared_strategy_pact(id);
                general_candidate_seen = general_candidate_seen || pact.empty();
                faction_candidate_seen = faction_candidate_seen || !pact.empty();
                card_evidence.emplace_back(
                    json::object { { "strategy_index", candidate.index % 16 },
                                   { "viewport", page },
                                   { "strategy_id", id },
                                   { "declared_pact", std::string(pact) },
                                   { "identity_known", true },
                                   { "available", candidate.available },
                                   { "badge_known", candidate.badge_known },
                                   { "completed", candidate.completed },
                                   { "support_score", candidate.support_score },
                                   { "reason", assessment.reason } });
            }
            const bool selectable_in_view =
                std::ranges::any_of(candidates, [](const auto& card) { return card.available; });
            if (page + 1 == max_viewports ||
                (joint_mode && !m_prefer_unclaimed && general_candidate_seen && faction_candidate_seen &&
                 selectable_in_view) ||
                std::chrono::steady_clock::now() + return_margin + std::chrono::seconds(5) >= deadline) {
                break;
            }
            const auto settled = ctrler()->get_image();
            last_marker = viewport_marker(settled);
            const auto current_scrollbar = opening_strategy_scrollbar_center(settled, details_open);
            // Sample both ends before spending the remaining countdown on
            // adjacent viewports. Faction strategies follow the general list.
            const auto next_view = opening_strategy_next_view(
                page,
                sampled_from_bottom,
                page_scrollbar ? current_scrollbar : std::nullopt);
            if (next_view == OpeningStrategyView::Bottom) {
                if (!drag_scrollbar(*current_scrollbar, 690)) {
                    return false;
                }
                sampled_from_bottom = true;
            }
            else if (!scroll(next_view == OpeningStrategyView::Next, true)) {
                return false;
            }
        }
        // Later inspected occupied cards may change earlier candidates' route
        // pressure. Re-score all known identities without additional UI input.
        const auto final_context = m_context_provider ? m_context_provider() : OpeningStrategyContext {};
        int verified_requested_index = -1;
        for (auto& candidate : candidates) {
            if (const auto found = identified.find(candidate.index); found != identified.end()) {
                const auto assessment = assess_opening_strategy(found->second, final_context);
                candidate.support_score = assessment.score;
                if (candidate.available && assessment.eligible && found->second == requested_fallback_identity) {
                    verified_requested_index = candidate.index;
                }
            }
        }
        selected_strategy_index =
            choose_opening_strategy_card(candidates, m_prefer_unclaimed, verified_requested_index);
        if (selected_strategy_index < 0) {
            LogError << "SPA auto strategy mode found no card candidate";
            return false;
        }
        recovered_requested_identity = selected_strategy_index == verified_requested_index;
        expected_default_identity = identified.at(selected_strategy_index);
        m_auto_selected = true;
        const auto& selected = *std::find_if(candidates.begin(), candidates.end(), [&](const auto& candidate) {
            return candidate.index == selected_strategy_index;
        });
        const int selected_viewport = selected.index / 16;
        selected_strategy_index = selected.index % 16;
        m_selected_strategy_index = selected_strategy_index;
        // A retry can begin in a scrolled viewport. Return to the observed thumb
        // position before using the relative gestures reserved for unknown layouts.
        const int last_viewport = static_cast<int>(viewport_rows.size()) - 1;
        const auto expected_scrollbar = viewport_scrollbars.at(selected_viewport);
        auto landing = ctrler()->get_image();
        auto landed_scrollbar = opening_strategy_scrollbar_center(landing, details_open);
        const auto scrollbar_matched = [&] {
            return expected_scrollbar && landed_scrollbar && std::abs(*expected_scrollbar - *landed_scrollbar) <= 2;
        };
        bool scrollbar_dragged = false;
        if (expected_scrollbar && landed_scrollbar && !scrollbar_matched() &&
            std::chrono::steady_clock::now() + std::chrono::seconds(2) <
                inspection_deadline + std::chrono::seconds(8)) {
            scrollbar_dragged = drag_scrollbar(*landed_scrollbar, *expected_scrollbar);
            if (scrollbar_dragged) {
                landing = ctrler()->get_image();
                landed_scrollbar = opening_strategy_scrollbar_center(landing, details_open);
                if (!scrollbar_matched()) {
                    if (!sleep(180)) {
                        return false;
                    }
                    landing = ctrler()->get_image();
                    landed_scrollbar = opening_strategy_scrollbar_center(landing, details_open);
                }
            }
        }
        const bool restored_by_scrollbar = scrollbar_matched();
        if (sampled_from_bottom && selected_viewport > 0 && !restored_by_scrollbar) {
            LogWarn << "SPA could not restore the bookmarked lower strategy viewport";
            return false;
        }
        auto rows = opening_strategy_rows(landing, edge, details_open);
        if (!restored_by_scrollbar &&
            (selected_viewport != last_viewport || rows != viewport_rows.at(selected_viewport))) {
            for (int reset = 0; reset <= last_viewport; ++reset) {
                if (!scroll(false)) {
                    return false;
                }
            }
            for (int page = 0; page < selected_viewport; ++page) {
                if (!scroll(true)) {
                    return false;
                }
            }
            landing = ctrler()->get_image();
            landed_scrollbar = opening_strategy_scrollbar_center(landing, details_open);
            rows = opening_strategy_rows(landing, edge, details_open);
        }
        if ((selected_viewport > 0 && rows.empty()) ||
            (!rows.empty() && selected_strategy_index / 4 >= static_cast<int>(rows.size()))) {
            return false;
        }
        selected_card = slot_at(selected_strategy_index, rows, details_open);
        // A probe may have left the winning card open. Tapping that card
        // again can close its panel and waste the rest of the countdown.
        if (details_open && selected_tile_matches(landing, selected_strategy_index, *selected_card) &&
            strategy_confirmation_enabled_on_frame(landing)) {
            verified_highlight_frame = std::move(landing);
        }
        selected_badge_known = selected.badge_known;
        selected_completed = selected.completed;
        selected_orange_only = selected.orange_only;
        auto preference = basic_info_with_what("SPAStrategyCardPriority");
        preference["details"] =
            json::object { { "prefer_unclaimed_strategy", m_prefer_unclaimed },
                           { "strategy_index", selected_strategy_index },
                           { "badge_known", selected_badge_known },
                           { "completed", selected_completed },
                           { "unclaimed_priority", m_prefer_unclaimed && selected_badge_known && !selected_completed },
                           { "silver_progress_candidate", selected_orange_only },
                           { "requested_identity_recovered", recovered_requested_identity },
                           { "selection_basis", "verified_identity_effects_and_pact_bans" },
                           { "inspected_cards", inspected_strategy_cards },
                           { "inspection_ms",
                             std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - inspection_started)
                                 .count() },
                           { "countdown_seconds_at_opening", countdown_seconds.value_or(-1) },
                           { "identified_cards", identified.size() },
                           { "reused_requested_search_cards", first_page_observations.size() },
                           { "identified_slots", candidates.size() },
                           { "scanned_viewports", viewport_rows.size() },
                           { "lower_viewport_sample_requested", sampled_from_bottom },
                           { "lower_viewport_recoveries", lower_viewport_recoveries },
                           { "general_strategy_observed", general_candidate_seen },
                           { "faction_strategy_observed", faction_candidate_seen },
                           { "selected_viewport", selected_viewport },
                           { "expected_scrollbar_center", expected_scrollbar.value_or(-1) },
                           { "landed_scrollbar_center", landed_scrollbar.value_or(-1) },
                           { "scrollbar_dragged", scrollbar_dragged },
                           { "restored_by_scrollbar", restored_by_scrollbar },
                           { "selected_highlight_reused", !verified_highlight_frame.empty() },
                           { "pact_availability_known", final_context.pact_availability_known },
                           { "occupied_strategy_ids", final_context.occupied_strategy_ids },
                           { "route_contention_inferred", true },
                           { "all_catalogue_pages_scanned", false },
                           { "candidates", std::move(card_evidence) } };
        callback(AsstMsg::SubTaskExtraInfo, preference);
    }
    const auto [x, y, width, height] = opening_strategy_card_rect(selected_strategy_index, details_open);
    const Rect card = selected_card.value_or(Rect(x, y, width, height));
    // After scroll restoration the row estimate can differ from the actual tile position.
    // A center tap tolerates that offset; a random point near the bottom can hit the next row.
    // The post-tap title and highlight still have to match the planned strategy.
    const Point card_center(card.x + card.width / 2, card.y + card.height / 2);
    if (!specific_selected && verified_highlight_frame.empty() && (!ctrler()->click(card_center) || !sleep(180))) {
        return false;
    }
    // Selecting a strategy card only highlights it.  The game requires the
    // separate bottom-right confirmation before it advances to formation.
    const auto selected_image = verified_highlight_frame.empty() ? ctrler()->get_image() : verified_highlight_frame;
    save_evidence(selected_image, utils::path("debug/SPA/strategy_selected"), false);
    // Read the right-hand detail panel and its confirmation together. The
    // observed leader/title identifies the strategy without assuming that a
    // grid slot remains the same strategy after scrolling or account changes.
    OCRer selected_ocr(selected_image, Rect(900, 100, 380, 620));
    const auto selected_text = selected_ocr.analyze();
    if (!selected_text) {
        return false;
    }
    std::optional<Rect> confirm_rect;
    std::optional<StrategyIdentity> selected_identity;
    bool selected_unavailable = false;
    bool selected_identity_conflict = false;
    const auto identities = strategy_identities();
    for (const auto& text : *selected_text) {
        const auto value = compact(text.text);
        selected_unavailable = selected_unavailable || (text.rect.x >= 970 && strategy_unavailable_label(value));
        if (text.score >= 0.85 && text.rect.x >= 970 && text.rect.y >= 345 && text.rect.y < 455) {
            for (const auto& identity : identities) {
                if (value == identity.name || value == identity.leader) {
                    selected_identity_conflict = selected_identity_conflict ||
                                                 (selected_identity && selected_identity->band_id != identity.band_id);
                    if (!selected_identity) {
                        selected_identity = identity;
                    }
                    break;
                }
            }
        }
        if (text.score >= 0.8 && (value.find("确认选择") != std::string::npos || value == "确认")) {
            confirm_rect = text.rect;
        }
    }
    const auto& expected_identity = specific_selected ? m_requested_strategy : expected_default_identity;
    const bool selected_tile_verified =
        !expected_identity.empty() && selected_tile_matches(selected_image, selected_strategy_index, card);
    const bool confirmation_enabled =
        !selected_unavailable && confirm_rect && strategy_confirmation_enabled_on_frame(selected_image);
    if (selected_identity_conflict || (!expected_identity.empty() && (!selected_identity || !selected_tile_verified))) {
        LogError << "SPA strategy confirmation could not verify the selected slot and identity" << expected_identity
                 << (selected_identity ? selected_identity->band_id : "") << card << selected_tile_verified;
        return false;
    }
    bool scroll_fallback = false;
    if (!expected_identity.empty() && selected_identity->band_id != expected_identity) {
        const auto context = m_context_provider ? m_context_provider() : OpeningStrategyContext {};
        // An auto-selected viewport can return at a different scroll offset.
        // The visible highlight and panel still identify a usable card.
        // Recover there while time remains, without overriding an explicit choice.
        if (!m_auto_selected || specific_selected || recovered_requested_identity || !m_requested_strategy.empty() ||
            !confirmation_enabled || !assess_opening_strategy(selected_identity->band_id, context).eligible ||
            std::ranges::find(context.occupied_strategy_ids, selected_identity->band_id) !=
                context.occupied_strategy_ids.end()) {
            LogError << "SPA strategy confirmation did not match the planned identity" << expected_identity
                     << selected_identity->band_id << card;
            return false;
        }
        auto recovered = basic_info_with_what("SPAStrategyScrollFallback");
        recovered["details"] = json::object { { "planned_strategy_id", expected_identity },
                                              { "observed_strategy_id", selected_identity->band_id },
                                              { "selected_tile_verified", true },
                                              { "confirmation_issued", false } };
        callback(AsstMsg::SubTaskExtraInfo, recovered);
        expected_default_identity = selected_identity->band_id;
        selected_badge_known = false;
        selected_completed = false;
        scroll_fallback = true;
    }
    if (!m_requested_strategy.empty() && (!selected_identity || selected_identity->band_id != m_requested_strategy)) {
        LogError << "SPA requested strategy identity changed before confirmation" << m_requested_strategy;
        return false;
    }
    if (!confirmation_enabled) {
        m_requested_strategy.clear();
        LogWarn << "SPA strategy confirmation is unavailable; retry with the current default pool";
        return false;
    }
    if (joint_mode) {
        OCRer turn(selected_image, Rect(880, 0, 225, 62));
        const auto header = turn.analyze();
        if (!header || !own_turn_verified(*header)) {
            return false;
        }
    }
    if (!ctrler()->click(*confirm_rect) || !sleep(300)) {
        LogError << "SPA strategy card selection did not expose a confirmation button";
        return false;
    }
    bool stage_three = false;
    bool joint_waiting = false;
    for (int frame = 0; frame < 3 && !need_exit(); ++frame) {
        const auto after = ctrler()->get_image();
        OCRer confirm(after, Rect(400, 0, 520, 120));
        if (const auto confirmed = confirm.analyze()) {
            if (transition_state(*confirmed)) {
                return false;
            }
            stage_three = std::any_of(confirmed->begin(), confirmed->end(), [](const auto& text) {
                const auto value = compact(text.text);
                return text.score >= .8 &&
                       (value.find("3/3") != std::string::npos || value.find("自选编队") != std::string::npos ||
                        value.find("确认编队") != std::string::npos);
            });
        }
        if (!stage_three && joint_mode && selected_identity) {
            OCRer waiting(after, Rect(640, 120, 640, 600));
            if (const auto waiting_text = waiting.analyze()) {
                bool committed = false, same_leader = false;
                for (const auto& text : *waiting_text) {
                    if (text.score >= 0.85) {
                        const auto value = compact(text.text);
                        committed = committed || value == "已选定策略";
                        same_leader = same_leader || value == selected_identity->leader;
                    }
                }
                joint_waiting = committed && same_leader;
            }
        }
        if (stage_three || joint_waiting || (frame < 2 && !sleep(220))) {
            break;
        }
    }
    if (!stage_three && !joint_waiting) {
        LogError << "SPA strategy card click was not followed by a verified 3/3 page";
        return false;
    }
    auto info = basic_info_with_what("SPAStrategyCardSelected");
    info["details"] = json::object { { "strategy_index", m_selected_strategy_index },
                                     { "stage_two_verified", true },
                                     { "stage_three_verified", stage_three },
                                     { "joint_selection_committed", joint_waiting },
                                     { "auto_selected", m_auto_selected },
                                     { "prefer_unclaimed_strategy", m_prefer_unclaimed },
                                     { "selected_highlight_reused", !verified_highlight_frame.empty() },
                                     { "badge_known", selected_badge_known },
                                     { "completed", selected_completed },
                                     { "silver_progress_candidate", selected_orange_only } };
    if (!expected_default_identity.empty()) {
        info["details"]["selection_basis"] =
            scroll_fallback ? "verified_scroll_fallback" : "verified_identity_effects_and_pact_bans";
        info["details"]["inspected_cards"] = inspected_strategy_cards;
        info["details"]["all_catalogue_pages_scanned"] = false;
    }
    if (selected_identity) {
        info["details"]["strategy_id"] = selected_identity->band_id;
        info["details"]["strategy_name"] = selected_identity->name;
        info["details"]["strategy_leader"] = selected_identity->leader;
    }
    callback(AsstMsg::SubTaskExtraInfo, info);
    if (auto* process = dynamic_cast<ProcessTask*>(m_task_ptr)) {
        process->override_next(
            "MiniGame@SPA@SelectStrategy",
            { joint_waiting ? "MiniGame@SPA@LifecycleDispatch" : "MiniGame@SPA@SelectFormation" });
    }
    return true;
}

bool asst::spa::StrategyCardTaskPlugin::on_run_fails()
{
    if (auto* process = dynamic_cast<ProcessTask*>(m_task_ptr)) {
        process->override_next(
            "MiniGame@SPA@SelectStrategy",
            m_recovery_task.empty() ? std::vector<std::string> {} : std::vector<std::string> { m_recovery_task });
    }
    return false;
}
