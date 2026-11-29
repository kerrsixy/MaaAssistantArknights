#include "Config/Miscellaneous/BattleDataConfig.h"
#include "Controller/Controller.h"
#include "StrongholdProtocolTask.h"
#include "Task/MiniGame/SPA/SPAAcquisition.h"
#include "Task/MiniGame/SPA/SPABattleRole.h"
#include "Task/MiniGame/SPA/SPACashEquipmentEvidence.h"
#include "Task/MiniGame/SPA/SPACombatStats.h"
#include "Task/MiniGame/SPA/SPADirectPromotionPolicy.h"
#include "Task/MiniGame/SPA/SPAEgirPolicy.h"
#include "Task/MiniGame/SPA/SPAFormation.h"
#include "Task/MiniGame/SPA/SPAGrowth.h"
#include "Task/MiniGame/SPA/SPAImageEvidence.h"
#include "Task/MiniGame/SPA/SPANumberOcr.h"
#include "Task/MiniGame/SPA/SPAOperatorCatalogue.h"
#include "Task/MiniGame/SPA/SPAPlacementPolicy.h"
#include "Task/MiniGame/SPA/SPAPlanner.h"
#include "Task/MiniGame/SPA/SPAStrategyEligibility.h"
#include "Task/MiniGame/SPA/SPASummonPolicy.h"
#include "Task/MiniGame/SPA/SPASwapTaskPlugin.h"
#include "Task/MiniGame/SPA/SPATerrainModel.h"
#include "Vision/OCRer.h"
#include <algorithm>
#include <chrono>
#include <iterator>
#include <utility>

bool asst::StrongholdProtocolTask::handle_strategy_copy(const json::value& state)
{
    const int round = state.get("round", -1);
    const int funds = state.get("funds", -1);
    const int remaining = state.get("remaining_deployment", -1);
    if (effective_strategy_id() != "band_copy" || !m_strategy_copy_target.empty() ||
        m_strategy_copy_retry_after_round >= round || m_preparation_instruction_attempts.contains(round) ||
        !state.get("round_known", false) || !state.get("funds_known", false) ||
        !state.get("remaining_deployment_known", false) || remaining < 0 || remaining > 8 ||
        state.get("remaining_deployment_inferred", false) || m_policy.bench_occupied < 0 ||
        m_policy.bench_occupied >= 10 || m_field_checkpoint_loaded || m_bench_recount_pending ||
        m_pending_spatial_orientation || m_pending_field_replacement ||
        m_auto_deploy_positions.size() != static_cast<size_t>(8 - remaining) ||
        (m_mode == "joint" && state.get("preparation_seconds_remaining", 0) < 45)) {
        return false;
    }

    spa::ObservedOperatorInventory before;
    std::map<std::string, bool> unchanged_forms;
    std::vector<std::string> mixed_forms_on_field_and_bench;
    int bench_count = 0;
    std::string target;
    int best_value = -1;
    const bool final_preparations = m_expected_boss_round > 0 && round >= m_expected_boss_round - 1;
    for (const auto& [name, unit] : m_policy.owned) {
        const auto form = spa::owned_form_counts(unit);
        const auto field = static_cast<int>(m_auto_deploy_positions.count(name));
        if (!form || field > form->initial + form->elite) {
            return false;
        }
        if (field < form->initial + form->elite) {
            auto benched = *form;
            bench_count += form->initial + form->elite - field;
            if (field > 0 && form->initial > 0 && form->elite > 0) {
                if (m_mode == "joint") {
                    return false;
                }
                mixed_forms_on_field_and_bench.push_back(name);
            }
            else {
                (form->initial == 0 ? benched.elite : benched.initial) -= field;
                if (benched.initial == 0 || benched.elite == 0) {
                    unchanged_forms.emplace(name, benched.elite > 0);
                }
            }
            before.members.emplace(name, benched);
        }
        if (field != 1 || form->initial + form->elite != 1 || !m_equipped_items.contains(name) ||
            !m_verified_field_pose_points.contains(m_auto_deploy_positions.find(name)->second) ||
            (form->elite == 0 && form->initial + 1 >= spa::promotion_copies_required(name))) {
            continue;
        }
        const bool stacker = spa::is_primary_growth_engine(name, m_policy.primary_pact);
        const bool carry = spa::is_primary_output_candidate(name, m_policy.primary_pact) ||
                           std::ranges::find(m_policy.carries, name) != m_policy.carries.end();
        if (!final_preparations && (form->elite == 0 || (!stacker && !carry))) {
            continue;
        }
        const auto stats = spa::season_combat_stats(name, form->elite > 0);
        if (!stats) {
            continue;
        }
        const auto& items = m_equipped_items.at(name);
        const int value = stats->attack + stats->max_hp / 15 + (form->elite > 0 ? 600 : 0) +
                          static_cast<int>(items.size()) * 150 + (carry ? 1000 : 0) + (stacker ? 800 : 0);
        if (value > best_value) {
            target = name;
            best_value = value;
        }
    }
    if (target.empty() || bench_count != m_policy.bench_occupied ||
        !spa::active_strategy_ready(ctrler()->get_image())) {
        return false;
    }
    const auto point = m_auto_deploy_positions.find(target)->second;
    const bool elite = m_policy.owned.at(target).elite;
    auto expected_items = m_equipped_items.at(target);
    std::ranges::sort(expected_items);
    m_preparation_instruction_attempts.insert(round);

    spa::SwapTaskPlugin action(m_callback, m_inst, TaskType);
    action.set_retry_times(0);
    action.set_task_id(m_task_id);
    action.set_task_ptr(this);
    for (const auto& name : mixed_forms_on_field_and_bench) {
        spa::OperatorFormCounts observed_field;
        const auto [begin, end] = m_auto_deploy_positions.equal_range(name);
        for (auto it = begin; it != end; ++it) {
            const auto& [x, y] = it->second;
            if (!m_verified_field_pose_points.contains(it->second)) {
                return true;
            }
            const auto field_form =
                action.inspect_field_operator_form(name, Point(x, y), round, funds, remaining, std::nullopt);
            if (!field_form) {
                return true;
            }
            ++(*field_form ? observed_field.elite : observed_field.initial);
        }
        auto& benched = before.members.at(name);
        const auto remaining_forms = spa::subtract_operator_forms(benched, observed_field);
        if (!remaining_forms) {
            return true;
        }
        benched = *remaining_forms;
        if (benched.initial == 0 || benched.elite == 0) {
            unchanged_forms.emplace(name, benched.elite > 0);
        }
    }
    if (!mixed_forms_on_field_and_bench.empty() && !spa::active_strategy_ready(ctrler()->get_image())) {
        return true;
    }
    before.complete = true;
    if (m_mode == "joint") {
        action.set_spatial_hold_guard([&] {
            const auto left =
                m_joint_preparation_deadline.observe(round, std::nullopt, spa::PreparationDeadline::Clock::now());
            return left && *left >= 30;
        });
    }
    if (action.configure(json::object { { "name", target },
                                        { "replaced", "幻画为真" },
                                        { "strategy_only", true },
                                        { "target_elite", elite },
                                        { "expected_equipment", expected_items },
                                        { "target_equipment_known", true },
                                        { "source_x", 1230 },
                                        { "source_y", 235 },
                                        { "target_x", point.first },
                                        { "target_y", point.second },
                                        { "drag_target_x", point.first },
                                        { "drag_target_y", point.second },
                                        { "round", round },
                                        { "funds", funds },
                                        { "remaining_deployment", remaining } })) {
        static_cast<void>(action.run());
    }
    if (!action.strategy_copy_contact_attempted()) {
        return true;
    }
    m_strategy_copy_target = target;
    const std::map<std::string, std::vector<std::string>> expected_clone_items { { target, expected_items } };
    const auto observe_bench = [&] {
        spa::ObservedOperatorInventory inventory;
        const auto observed =
            action.inspect_bench_operator_forms(round, funds, remaining, unchanged_forms, expected_clone_items);
        if (observed) {
            inventory.complete = true;
            for (const auto& [name, is_elite] : *observed) {
                auto& forms = inventory.members[name];
                ++(is_elite ? forms.elite : forms.initial);
            }
        }
        return inventory;
    };
    auto after = sleep(650) ? observe_bench() : spa::ObservedOperatorInventory {};
    bool verified = spa::verify_strategy_copy_delta(before, after, target, elite);
    bool unchanged = false;
    if (!verified && m_mode != "joint" && sleep(400)) {
        const auto first = std::move(after);
        after = observe_bench();
        verified = spa::verify_strategy_copy_delta(before, after, target, elite);
        unchanged = !verified && spa::strategy_copy_remained_unspent(
                                     before,
                                     first,
                                     after,
                                     spa::active_strategy_ready(ctrler()->get_image()));
    }
    const bool retry_later = unchanged && m_strategy_copy_retry_after_round < 0 && round < m_expected_boss_round;
    if (retry_later) {
        // Two independent bench reads and a live ready icon confirm the
        // one-use strategy is still available. Reassess the target next round.
        m_strategy_copy_retry_after_round = round;
        m_strategy_copy_target.clear();
    }
    m_strategy_copy_unverified = !verified && !unchanged;
    if (verified) {
        auto& unit = m_policy.owned.at(target);
        auto forms = *spa::owned_form_counts(unit);
        ++(elite ? forms.elite : forms.initial);
        m_strategy_copy_unverified = !spa::set_owned_form_counts(unit, forms);
        if (!m_strategy_copy_unverified) {
            ++m_policy.bench_occupied;
            m_recent_bench_acquisition = target;
            m_unavailable_replacement_sources.erase(target);
        }
    }
    auto receipt = basic_info_with_what(
        unchanged                   ? "SPAStrategyCopyUnchanged"
        : m_strategy_copy_unverified ? "SPAStrategyCopyDeferred"
                                     : "SPAStrategyCopyVerified");
    receipt["details"] = json::object { { "run_id", m_run_id },
                                        { "round", round },
                                        { "target", target },
                                        { "elite", elite },
                                        { "expected_equipment", expected_items },
                                        { "mixed_forms_verified_before_copy", mixed_forms_on_field_and_bench },
                                        { "strategy_copy_target", m_strategy_copy_target },
                                        { "strategy_copy_retry_after_round", m_strategy_copy_retry_after_round },
                                        { "strategy_copy_unverified", m_strategy_copy_unverified },
                                        { "requires_roster_resync", m_strategy_copy_unverified },
                                        { "copy_and_equipment_verified", verified && !m_strategy_copy_unverified },
                                        { "bench_occupied", m_policy.bench_occupied },
                                        { "retry_input_allowed", false },
                                        { "later_round_retry_scheduled", retry_later },
                                        { "roster", roster_snapshot() },
                                        { "field_positions", field_position_snapshot() } };
    callback(AsstMsg::SubTaskExtraInfo, receipt);
    return true;
}

bool asst::StrongholdProtocolTask::handle_private_fund(const json::value& state, const cv::Mat& opening)
{
    const int round = state.get("round", -1);
    const int funds = state.get("funds", -1);
    if (effective_strategy_id() != "band_fund" || state.get("page", std::string()) != "preparation" || round < 1 ||
        round > 20 || funds < 0 || !state.get("round_known", false) || !state.get("funds_known", false) ||
        m_preparation_instruction_attempts.contains(round) || m_pending_spatial_orientation ||
        m_pending_field_replacement || m_pending_cash_equipment || m_pending_delayed_cash_equipment ||
        !m_unreconciled_sale.empty() || (m_mode == "joint" && state.get("preparation_seconds_remaining", 0) < 20) ||
        !spa::active_strategy_ready(opening)) {
        return false;
    }
    const auto same_round = [&](const cv::Mat& frame) {
        return spa::preparation_round_number(frame, round, .80) == round;
    };
    const auto wallet = [](const cv::Mat& frame) {
        return spa::shop_number(frame, Rect(1180, 510, 45, 40), .72);
    };
    if (!same_round(opening) || wallet(opening) != funds) {
        return false;
    }

    const Point view(1155, 235);
    m_preparation_instruction_attempts.insert(round);
    if (!ctrler()->click(view) || !sleep(400)) {
        return true;
    }
    const auto panel_frame = ctrler()->get_image();
    OCRer panel(panel_frame, Rect(750, 145, 390, 240));
    std::string description;
    if (const auto items = panel.analyze()) {
        for (const auto& item : *items) {
            if (item.score >= .85) {
                description += item.text;
            }
        }
    }
    std::erase(description, ' ');
    const bool identity = spa::private_fund_panel_matches(description);
    const bool panel_observed =
        description.find("私募基金") != std::string::npos || description.find("小贾斯汀") != std::string::npos;
    if (!panel_observed || !ctrler()->click(view) || !sleep(300) || !identity) {
        spa::save_evidence(panel_frame, utils::path("debug/SPA/private_fund_description_unverified"), false);
        return true;
    }

    const auto ready = ctrler()->get_image();
    const bool free_command =
        description.find("消耗0") != std::string::npos || spa::shop_number(ready, Rect(1220, 185, 23, 22), .72) == 0;
    if (!free_command || !spa::active_strategy_ready(ready) || !same_round(ready) || wallet(ready) != funds ||
        !ctrler()->click(Point(1235, 235))) {
        return true;
    }
    auto issued = basic_info_with_what("SPAActiveStrategyInputIssued");
    issued["details"] = json::object { { "round", round },
                                       { "strategy_id", m_selected_strategy_id },
                                       { "funds_before", funds },
                                       { "price_verified", 0 } };
    callback(AsstMsg::SubTaskExtraInfo, issued);

    int after = -1;
    bool verified = false;
    cv::Mat result;
    for (int attempt = 0; attempt < 2 && !need_exit() && sleep(attempt == 0 ? 650 : 300); ++attempt) {
        result = ctrler()->get_image();
        if (same_round(result)) {
            after = wallet(result).value_or(-1);
            verified = spa::private_fund_gain_verified(funds, after, spa::active_strategy_ready(result));
            if (verified) {
                break;
            }
        }
    }
    auto receipt = basic_info_with_what("SPAPrivateFundOutcome");
    receipt["details"] = json::object { { "round", round },
                                        { "strategy_id", m_selected_strategy_id },
                                        { "funds_before", funds },
                                        { "funds_after", after },
                                        { "funds_gained", verified ? after - funds : -1 },
                                        { "effect_verified", verified },
                                        { "same_round_replay_allowed", false } };
    callback(AsstMsg::SubTaskExtraInfo, receipt);
    if (!verified && !result.empty()) {
        spa::save_evidence(result, utils::path("debug/SPA/private_fund_outcome_unverified"), false);
    }
    // The next observer reads the wallet afresh before shopping. This click
    // has no roster transaction to infer or replay.
    m_cached_deployment_observation.reset();
    m_shopping_complete = false;
    m_spending_reviewed = false;
    m_spending_reason.clear();
    return true;
}

bool asst::StrongholdProtocolTask::handle_ursus_strategy_recruitment(
    const json::value& state,
    bool primary_active,
    std::optional<int> competing_recruit_price,
    const std::vector<std::string>& planned_support_pacts)
{
    const int round = state.get("round", -1), funds = state.get("funds", -1);
    const int remaining = state.get("remaining_deployment", -1);
    if (m_mode != "independent" || effective_strategy_id() != "band_ursus" || m_policy.primary_pact != "乌萨斯" ||
        state.get("page", std::string()) != "preparation" || round < 1 || round > 20 || funds < 0 ||
        m_policy.shop_level < 1 || m_policy.shop_level > 6 || !state.get("round_known", false) ||
        !state.get("funds_known", false) || !state.get("remaining_deployment_known", false) ||
        state.get("remaining_deployment_inferred", false) || remaining < 0 || remaining > 8 ||
        m_preparation_instruction_attempts.contains(round) || !m_pending_tactical_recruitment.empty() ||
        !m_pending_pact_recruitment.empty() || !m_pending_promotion.empty() || m_pending_promotion_reward ||
        m_pending_spatial_orientation || m_pending_field_replacement || m_pending_direct_promotion ||
        m_pending_cash_equipment || m_pending_delayed_cash_equipment || m_field_checkpoint_loaded ||
        m_bench_recount_pending || !m_unreconciled_sale.empty() || m_policy.bench_occupied < 0 ||
        m_policy.bench_occupied > 10 || m_auto_deploy_positions.size() != static_cast<size_t>(8 - remaining)) {
        return false;
    }
    const bool bench_full = m_policy.bench_occupied == 10;
    if (bench_full && (!primary_active || !m_policy.primary_locked_after_activation || remaining != 0 ||
                       competing_recruit_price || m_ursus_recruitment_space_attempt_round == round)) {
        return false;
    }
    int bench_count = 0;
    for (const auto& [name, owned] : m_policy.owned) {
        const auto forms = spa::owned_form_counts(owned);
        const int deployed = static_cast<int>(m_auto_deploy_positions.count(name));
        if (!forms || deployed > forms->initial + forms->elite || owned.deployed != (deployed > 0)) {
            return false;
        }
        bench_count += forms->initial + forms->elite - deployed;
    }
    if (bench_count != m_policy.bench_occupied || !std::ranges::all_of(m_auto_deploy_positions, [&](const auto& unit) {
            return m_policy.owned.contains(unit.first) && m_verified_field_pose_points.contains(unit.second);
        })) {
        return false;
    }
    const auto read_price = [](const cv::Mat& frame) -> std::optional<int> {
        if (!spa::active_strategy_ready(frame)) {
            return std::nullopt;
        }
        return spa::shop_number(frame, Rect(1220, 185, 23, 22), .72);
    };
    const auto same_preparation = [&](const cv::Mat& frame) {
        return spa::preparation_round_number(frame, round, .80) == round &&
               spa::shop_number(frame, Rect(1180, 510, 45, 40), .72) == funds;
    };
    const auto opening = ctrler()->get_image();
    const auto price = read_price(opening);
    // Preserve most of a developed lineup's budget for known recruits and
    // equipment. An unformed Ursus board can use a full-price grant.
    if (!price || *price < 0 || *price > (primary_active ? 2 : 5) || *price > funds ||
        (competing_recruit_price && *competing_recruit_price <= funds - *price) || !same_preparation(opening)) {
        return false;
    }
    if (bench_full) {
        // A second live quote must still be free before releasing a bench-only
        // body. The sale executor keeps the usual pact and roster protections.
        if (*price != 0) {
            return false;
        }
        const auto before_sale = ctrler()->get_image();
        if (read_price(before_sale) != 0 || !same_preparation(before_sale)) {
            return false;
        }
        m_ursus_recruitment_space_attempt_round = round;
        if (handle_full_bench_sale(state, 0, nullptr, nullptr, nullptr, &planned_support_pacts)) {
            auto decision = basic_info_with_what("SPAUrsusRecruitmentBenchSpace");
            decision["details"] = json::object { { "round", round },
                                                 { "free_command_verified", true },
                                                 { "bench_slot_freed", m_policy.bench_occupied < 10 } };
            callback(AsstMsg::SubTaskExtraInfo, decision);
            return true;
        }
        return false;
    }
    const Point view(1155, 235);
    m_preparation_instruction_attempts.insert(round);
    if (!ctrler()->click(view) || !sleep(450)) {
        return true;
    }
    std::string description;
    const auto description_frame = ctrler()->get_image();
    OCRer panel(description_frame, Rect(750, 145, 390, 240));
    if (const auto read = panel.analyze()) {
        for (const auto& text : *read) {
            if (text.score >= .85) {
                description += text.text;
            }
        }
    }
    const bool panel_observed =
        description.find("无惧风雪") != std::string::npos || description.find("怒潮凛冬") != std::string::npos;
    const bool identity =
        description.find("无惧风雪") != std::string::npos && description.find("怒潮凛冬") != std::string::npos &&
        description.find("乌萨斯") != std::string::npos && description.find("调度中心") != std::string::npos;
    if (!panel_observed || !ctrler()->click(view) || !sleep(350) || !identity) {
        spa::save_evidence(description_frame, utils::path("debug/SPA/ursus_recruitment_description_unverified"), false);
        return true;
    }
    const auto ready = ctrler()->get_image();
    if (read_price(ready) != price || !same_preparation(ready)) {
        return true;
    }
    m_pending_tactical_recruitment = "乌萨斯";
    m_pending_tactical_recruitment_round = round;
    m_strategy_recruitment_expected_funds = funds - *price;
    m_tactical_recruitment_probes = 0;
    auto pending = basic_info_with_what("SPAStrategyRecruitmentPending");
    pending["details"] =
        json::object { { "run_id", m_run_id },
                       { "strategy_id", m_selected_strategy_id },
                       { "selected_strategy_id", m_selected_strategy_id },
                       { "round", round },
                       { "resume_after_round", round },
                       { "shop_level", m_policy.shop_level },
                       { "funds_before", funds },
                       { "price_verified", *price },
                       { "competing_recruit_price", competing_recruit_price.value_or(-1) },
                       { "strategy_recruitment_expected_funds", m_strategy_recruitment_expected_funds },
                       { "tactical_recruitment_pending", m_pending_tactical_recruitment },
                       { "tactical_recruitment_round", round },
                       { "bench_occupied", m_policy.bench_occupied },
                       { "field_positions", field_position_snapshot() },
                       { "used_deploy_points", deployment_point_snapshot() },
                       { "roster", roster_snapshot() } };
    callback(AsstMsg::SubTaskExtraInfo, pending);
    if (ctrler()->click(Point(1235, 235))) {
        static_cast<void>(sleep(550));
    }
    return true;
}

bool asst::StrongholdProtocolTask::reconcile_tactical_recruitment(const json::value& state)
{
    const int round = state.get("round", -1);
    const int funds = state.get("funds", -1);
    const int remaining = state.get("remaining_deployment", -1);
    const bool from_strategy = m_strategy_recruitment_expected_funds >= 0;
    if (round != m_pending_tactical_recruitment_round || funds < 0 || remaining < 0 || remaining > 8 ||
        (from_strategy && funds != m_strategy_recruitment_expected_funds) || !state.get("round_known", false) ||
        !state.get("funds_known", false) || !state.get("remaining_deployment_known", false) ||
        state.get("remaining_deployment_inferred", false) || m_pending_field_replacement ||
        m_pending_spatial_orientation || m_bench_recount_pending || !m_pending_promotion.empty() ||
        !m_pending_pact_recruitment.empty()) {
        return false;
    }

    // A cold continuation may have recovered an older checkpoint without
    // the book. Reuse only a positive live HUD read before scanning inventory.
    const int shop_level = m_policy.shop_level > 0                ? m_policy.shop_level
                           : state.get("shop_level_known", false) ? state.get("shop_level", 0)
                                                                  : 0;
    if (shop_level < 1 || shop_level > 6) {
        LogWarn << "SPA tactical recruitment awaits verified shop level" << round;
        return false;
    }
    m_policy.shop_level = shop_level;

    // The confirmed tactic is the only allowed roster-changing input between
    // the prior field/bench ledger and this observation.
    const auto catalogue = spa::operator_pacts();
    spa::ObservedOperatorInventory before;
    std::map<std::string, bool> unchanged_forms;
    int old_bench_count = 0;
    for (const auto& [name, unit] : m_policy.owned) {
        const auto forms = spa::owned_form_counts(unit);
        const auto field_count = static_cast<int>(m_auto_deploy_positions.count(name));
        if (!forms || !catalogue.contains(name) || field_count > forms->initial + forms->elite ||
            unit.deployed != (field_count > 0)) {
            return false;
        }
        before.members.emplace(name, *forms);
        const auto& pacts = catalogue.at(name);
        if ((forms->initial == 0 || forms->elite == 0) &&
            std::ranges::find(pacts, m_pending_tactical_recruitment) == pacts.end()) {
            // This grant cannot affect a different pact's known single form.
            // Its name and physical quantity are still checked in the new scan.
            unchanged_forms.emplace(name, forms->elite > 0);
        }
        old_bench_count += forms->initial + forms->elite - field_count;
    }
    const int observed_field_count = 8 - remaining;
    if (old_bench_count != m_policy.bench_occupied ||
        observed_field_count > static_cast<int>(m_auto_deploy_positions.size()) ||
        !std::ranges::all_of(m_auto_deploy_positions, [&](const auto& entry) {
            return before.members.contains(entry.first) && m_verified_field_pose_points.contains(entry.second);
        })) {
        return false;
    }
    before.complete = true;
    if (!from_strategy) {
        // This confirmed tactic grants one initial card. A new name cannot
        // synthesize from a single card. Keep the full identity scan, the
        // exact grant delta and strict form checks on previously owned copies.
        unchanged_forms.merge(spa::new_tactical_recruitment_forms(before, m_pending_tactical_recruitment, shop_level));
    }

    spa::SwapTaskPlugin probe(m_callback, m_inst, TaskType);
    probe.set_retry_times(0);
    probe.set_task_id(m_task_id);
    probe.set_task_ptr(this);
    const auto bench = probe.inspect_bench_operator_forms(round, funds, remaining, unchanged_forms);
    if (!bench) {
        return false;
    }
    spa::ObservedOperatorInventory observed_bench;
    for (const auto& [name, elite] : *bench) {
        auto& forms = observed_bench.members[name];
        ++(elite ? forms.elite : forms.initial);
    }

    auto after = observed_bench;
    decltype(m_auto_deploy_positions) surviving_field;
    const auto compare = [&](bool check_possible_promotions) {
        after = observed_bench;
        surviving_field.clear();
        for (const auto& [name, forms] : before.members) {
            const auto [begin, end] = m_auto_deploy_positions.equal_range(name);
            const auto field_count = static_cast<int>(std::distance(begin, end));
            if (field_count == 0) {
                continue;
            }
            const bool ambiguous_field_forms =
                forms.initial > 0 && forms.elite > 0 && field_count != forms.initial + forms.elite;
            const bool could_merge =
                forms.initial + 1 == spa::promotion_copies_required(name) &&
                std::ranges::find(catalogue.at(name), m_pending_tactical_recruitment) != catalogue.at(name).end();
            auto& count = after.members[name];
            if (m_field_checkpoint_loaded || ambiguous_field_forms || (check_possible_promotions && could_merge)) {
                // Revalidate the clicked field identity after restoring a
                // checkpoint. A one-copy grant cannot change a known single
                // form unless that operator can synthesize.
                const auto unchanged_form = !could_merge && (forms.initial == 0 || forms.elite == 0)
                                                ? std::optional(forms.elite > 0)
                                                : std::nullopt;
                for (auto it = begin; it != end; ++it) {
                    const auto& [x, y] = it->second;
                    if (const auto elite =
                            probe.inspect_field_operator_form(name, Point(x, y), round, funds, remaining, unchanged_form)) {
                        ++(*elite ? count.elite : count.initial);
                        surviving_field.emplace(*it);
                    }
                }
            }
            else {
                const int on_field_initial = forms.elite == 0 ? field_count : forms.initial == 0 ? 0 : forms.initial;
                count.initial += on_field_initial;
                count.elite += field_count - on_field_initial;
                surviving_field.insert(begin, end);
            }
        }
        after.complete = surviving_field.size() == static_cast<std::size_t>(observed_field_count);
        return spa::verify_pact_recruitment_delta(before, after, m_pending_tactical_recruitment, 1);
    };
    auto delta = compare(m_field_checkpoint_loaded);
    if (!delta.verified && !m_field_checkpoint_loaded) {
        delta = compare(true);
    }
    if (!delta.verified || delta.gained_initial_operators.size() != 1) {
        LogWarn << "SPA tactical recruitment roster delta is unverified" << round << m_pending_tactical_recruitment
                << delta.reason;
        return false;
    }
    const auto& name = delta.gained_initial_operators.front();
    const auto facts =
        std::ranges::find_if(spa::OperatorCatalogue, [&](const auto& entry) { return entry.name == name; });
    if (facts == spa::OperatorCatalogue.end() || facts->tier > shop_level) {
        LogWarn << "SPA tactical recruitment exceeds verified shop level" << round << name << shop_level;
        return false;
    }
    auto reconciled = m_policy.owned;
    if (!spa::set_owned_form_counts(reconciled[name], after.members.at(name))) {
        return false;
    }
    reconciled[name].deployed = surviving_field.contains(name);
    const bool promoted = !delta.promoted_operators.empty();
    m_policy.owned = std::move(reconciled);
    m_policy.round = round;
    m_policy.bench_occupied = static_cast<int>(bench->size());
    m_auto_deploy_positions = std::move(surviving_field);
    m_auto_deploy_used_cells.clear();
    for (const auto& [member, point] : m_auto_deploy_positions) {
        m_auto_deploy_used_cells.insert(point);
        if (promoted && member == name) {
            m_committed_facings.erase(point);
        }
    }
    std::erase_if(m_verified_field_pose_points, [&](const auto& point) {
        return !m_auto_deploy_used_cells.contains(point);
    });
    std::erase_if(m_committed_facings, [&](const auto& entry) {
        return !m_auto_deploy_used_cells.contains(entry.first);
    });
    m_growth_population_poses.clear();
    m_population_grid_members.clear();
    m_row_growth_populations.clear();
    if (promoted) {
        if (const auto equipped = m_equipped_items.find(name); equipped != m_equipped_items.end()) {
            m_equipment_candidates.insert(equipped->second.begin(), equipped->second.end());
            m_equipped_items.erase(equipped);
            m_equipment_inventory_dirty = true;
            m_equipment_inventory_scan_rounds.erase(round);
        }
    }
    else if (!before.members.contains(name)) {
        m_equipped_items[name] = {};
    }
    record_acquired_equipment_hints(name, promoted, round);
    m_recent_bench_acquisition = name;
    m_unavailable_replacement_sources.erase(name);
    const auto pact = std::exchange(m_pending_tactical_recruitment, {});
    m_pending_tactical_recruitment_round = 0;
    m_strategy_recruitment_expected_funds = -1;
    if (from_strategy) {
        m_preparation_instruction_attempts.erase(round);
    }
    auto receipt = basic_info_with_what("SPATacticalRecruitmentReconciled");
    receipt["details"] = json::object { { "run_id", m_run_id },
                                        { "round", round },
                                        { "pact", pact },
                                        { "name", name },
                                        { "strategy_recruitment_payment_verified", from_strategy },
                                        { "strategy_recruitment_expected_funds", -1 },
                                        { "shop_level", shop_level },
                                        { "automatic_synthesis_observed", promoted },
                                        { "tactical_recruitment_pending", std::string() },
                                        { "tactical_recruitment_round", 0 },
                                        { "bench_population_verified", true },
                                        { "bench_occupied", m_policy.bench_occupied },
                                        { "bench_recount_pending", false },
                                        { "field_population_verified", true },
                                        { "field_positions", field_position_snapshot() },
                                        { "used_deploy_points", deployment_point_snapshot() },
                                        { "roster", roster_snapshot() },
                                        { "equipment_slots", equipment_slots_snapshot() },
                                        { "equipment_candidates", equipment_candidates_snapshot() },
                                        { "run_victory_verified", false } };
    callback(AsstMsg::SubTaskExtraInfo, receipt);
    return true;
}

bool asst::StrongholdProtocolTask::reconcile_deferred_opening_gifts(const json::value& state)
{
    constexpr int GrantRound = 3;
    const int round = state.get("round", -1);
    const int funds = state.get("funds", -1);
    if (effective_strategy_id() != "band_lmlee" || round != GrantRound || !m_auto_run || m_mode == "joint" ||
        m_round_only || m_decision_only || m_deferred_opening_gift_scan_attempts >= 2 || funds <= 0 ||
        !state.get("remaining_deployment_known", false) || state.get("remaining_deployment_inferred", false) ||
        state.get("remaining_deployment", -1) != 8 || !m_policy.owned.empty() || m_policy.bench_occupied != 0 ||
        m_bench_recount_pending || !m_auto_deploy_positions.empty()) {
        return false;
    }
    ++m_deferred_opening_gift_scan_attempts;
    spa::SwapTaskPlugin probe(m_callback, m_inst, TaskType);
    probe.set_retry_times(0);
    probe.set_task_id(m_task_id);
    probe.set_task_ptr(this);
    const auto bench = probe.inspect_bench_operator_forms(round, funds, 8, {});
    std::set<int> tiers;
    if (bench) {
        for (const auto& [name, elite] : *bench) {
            const auto facts =
                std::ranges::find_if(spa::OperatorCatalogue, [&](const auto& entry) { return entry.name == name; });
            if (!elite && facts != spa::OperatorCatalogue.end()) {
                tiers.insert(facts->tier);
            }
        }
    }
    const bool verified = bench && bench->size() == 2 && tiers == std::set<int> { 2, 4 };
    auto receipt = basic_info_with_what(verified ? "SPADeferredOpeningGiftsReconciled" : "SPADeferredOpeningGiftScan");
    receipt["details"] = json::object { { "run_id", m_run_id },
                                        { "round", round },
                                        { "attempt", m_deferred_opening_gift_scan_attempts },
                                        { "verified", verified } };
    if (verified) {
        for (const auto& [name, elite] : *bench) {
            m_policy.owned.emplace(name, spa::OwnedOperator { 1, elite, false });
            m_equipped_items[name] = {};
        }
        m_policy.bench_occupied = static_cast<int>(bench->size());
        receipt["details"]["roster"] = roster_snapshot();
        receipt["details"]["bench_occupied"] = m_policy.bench_occupied;
        receipt["details"]["equipment_slots"] = equipment_slots_snapshot();
    }
    callback(AsstMsg::SubTaskExtraInfo, receipt);
    return true;
}

void asst::StrongholdProtocolTask::record_acquired_equipment_hints(const std::string& name, bool elite, int round)
{
    const auto hints = spa::acquired_equipment_hints(name, elite);
    const auto effects = spa::acquired_effects(name, elite, m_policy.shop_level);
    const bool discovery_required = effects && std::any_of(effects->begin(), effects->end(), [](const auto& effect) {
                                        return effect.kind == spa::AcquiredEffectKind::Equipment && effect.amount > 0;
                                    });
    if (discovery_required) {
        // A random gift invalidates the inventory just as a fixed gift does.
        // Its family is not a verified item name or quantity.
        m_equipment_inventory_dirty = true;
        m_equipment_inventory_scan_rounds.erase(round);
    }
    if (hints.empty() && !discovery_required) {
        return;
    }
    json::array names;
    for (const auto& item : hints) {
        m_equipment_candidates.insert(item);
        names.emplace_back(item);
    }
    auto evidence = basic_info_with_what("SPAAcquiredEquipmentHints");
    evidence["details"] = json::object { { "operator", name },
                                         { "elite", elite },
                                         { "round", round },
                                         { "discovery_required", discovery_required },
                                         { "candidate_names", std::move(names) },
                                         { "inventory_presence_verified", false },
                                         { "inventory_count_inferred", false } };
    callback(AsstMsg::SubTaskExtraInfo, evidence);
}

asst::Point asst::StrongholdProtocolTask::equipment_source_hint(const std::string& name) const
{
    const auto hint = m_equipment_source_hints.find(name);
    return hint == m_equipment_source_hints.end() ? Point(-1, -1) : hint->second;
}

bool asst::StrongholdProtocolTask::can_plan_beacon_exchange(int round) const
{
    return m_mode != "joint" && !m_decision_only && !m_pending_beacon_use && !m_beacon_recount_pending &&
           !m_bench_recount_pending && m_beacon_attempted_round != round && !m_pending_field_replacement &&
           !m_pending_spatial_orientation && m_unreconciled_sale.empty() && m_pending_promotion.empty() &&
           m_pending_tactical_recruitment.empty() && m_pending_pact_recruitment.empty();
}

std::set<std::string> asst::StrongholdProtocolTask::known_unequipped_operators() const
{
    std::set<std::string> names;
    for (const auto& [name, items] : m_equipped_items) {
        if (items.empty()) {
            names.insert(name);
        }
    }
    return names;
}

std::set<std::string> asst::StrongholdProtocolTask::beacon_recipients_without_rejected_preview(int round) const
{
    auto candidates = known_unequipped_operators();
    if (m_beacon_preflight_rejection && m_beacon_preflight_rejection->first == round) {
        candidates.erase(m_beacon_preflight_rejection->second);
    }
    std::erase_if(candidates, [&](const auto& name) {
        const auto rejected = m_beacon_rejected_preview_contacts.find(name);
        const auto observed = inventory_operator_contact(name, round);
        return rejected != m_beacon_rejected_preview_contacts.end() &&
               (!observed || std::abs(*observed - rejected->second) <= 24);
    });
    return candidates;
}

bool asst::StrongholdProtocolTask::handle_beacon_equipment(const json::value& state, bool verify_unchanged)
{
    const int round = state.get("round", -1);
    const int funds = state.get("funds", -1);
    const int remaining = state.get("remaining_deployment", -1);
    if (state.get("page", std::string()) != "preparation" || state.get("contradictory", true) || round < 1 ||
        round > 20 || funds < 0 || remaining < 0 || !state.get("round_known", false) ||
        !state.get("funds_known", false) || !state.get("remaining_deployment_known", false)) {
        return false;
    }
    const std::string equipment = "信标";
    Point hint = equipment_source_hint(equipment);
    std::string recipient;
    std::optional<spa::PromotionRewardRank> fallback;
    int gain = 0;
    int tier = 0;
    if (verify_unchanged) {
        if (!m_pending_beacon_use || m_pending_beacon_use->get("round", -1) != round ||
            m_pending_beacon_use->get("funds", -1) != funds ||
            m_pending_beacon_use->get("remaining", -1) != remaining) {
            return false;
        }
        recipient = m_pending_beacon_use->get("recipient", std::string());
        hint = Point(m_pending_beacon_use->get("x", -1), m_pending_beacon_use->get("y", -1));
    }
    else {
        if (!can_plan_beacon_exchange(round) || !m_equipment_candidates.contains(equipment) ||
            !spa::equipment_inventory_probe_safe({ hint.x, hint.y })) {
            return false;
        }
        auto unequipped = beacon_recipients_without_rejected_preview(round);
        const bool boss = is_boss_preparation(state);
        std::set<std::string> tier_six;
        if (boss) {
            for (const auto& card : spa::OperatorCatalogue) {
                if (card.tier == 6 && unequipped.contains(std::string(card.name))) {
                    tier_six.emplace(card.name);
                }
            }
        }
        const auto& pacts = spa::operator_pacts();
        // Prefer a comparable transaction that can be verified this round.
        // The earlier failure may clear when the bench shifts, so keep it
        // available if no other member of the same candidate group fits.
        const std::string_view previously_unverified =
            m_beacon_preflight_rejection && m_beacon_preflight_rejection->first == round - 1
                ? std::string_view(m_beacon_preflight_rejection->second)
                : std::string_view {};
        const auto choose_recipient = [&] {
            if (auto candidate = spa::choose_beacon_recipient(m_policy, tier_six, pacts, previously_unverified)) {
                return candidate;
            }
            return spa::choose_beacon_recipient(m_policy, unequipped, pacts, previously_unverified);
        };
        const auto candidate = choose_recipient();
        if (!candidate) {
            return false;
        }
        recipient = candidate->name;
        gain = candidate->score;
        const auto facts = std::ranges::find(spa::OperatorCatalogue, recipient, &spa::OperatorCatalogueEntry::name);
        tier = facts->tier;
        if (boss) {
            unequipped.erase(recipient);
            tier_six.erase(recipient);
            fallback = choose_recipient();
        }
        m_beacon_attempted_round = round;
    }

    spa::SwapTaskPlugin probe(m_callback, m_inst, TaskType);
    probe.set_retry_times(0);
    probe.set_task_id(m_task_id);
    probe.set_task_ptr(this);
    probe.use_bench_identity_hints(m_inventory_operator_hints, inventory_operator_contact(recipient, round));
    auto receipt = basic_info_with_what(verify_unchanged ? "SPABeaconUseUnchanged" : "SPABeaconUsePending");
    auto& details = receipt["details"];
    details = json::object { { "round", round },
                             { "run_id", m_run_id },
                             { "recipient", recipient },
                             { "beacon_attempted_round", m_beacon_attempted_round },
                             { "roster", roster_snapshot() },
                             { "field_positions", field_position_snapshot() } };
    if (verify_unchanged) {
        if (!probe.use_bench_beacon(recipient, hint, round, funds, remaining, {})) {
            return false;
        }
        // Reopen only after both original items were read on the unchanged
        // preparation. An uncertain recipient drop never qualifies here.
        const int rejected_x = m_pending_beacon_use->get("cancelled_recipient_preview_x", -1);
        if (rejected_x >= 140 && rejected_x < 1000) {
            m_beacon_rejected_preview_contacts[recipient] = rejected_x;
            if (m_beacon_alternate_retry_round != round) {
                m_beacon_alternate_retry_round = round;
                m_beacon_attempted_round = -1;
            }
        }
        details["cancelled_recipient_preview_x"] = rejected_x;
        details["alternate_recipient_review_allowed"] = m_beacon_attempted_round != round;
        details["beacon_attempted_round"] = m_beacon_attempted_round;
        m_pending_beacon_use.reset();
        details["beacon_use_pending"] = nullptr;
        callback(AsstMsg::SubTaskExtraInfo, receipt);
        return true;
    }
    const auto record_contact = [&](const std::string& verified_recipient) {
        if (fallback && verified_recipient == fallback->name) {
            const auto facts =
                std::ranges::find(spa::OperatorCatalogue, verified_recipient, &spa::OperatorCatalogueEntry::name);
            tier = facts->tier;
            gain = fallback->score;
        }
        details["recipient"] = verified_recipient;
        m_pending_beacon_use =
            json::object { { "round", round },
                           { "funds", funds },
                           { "remaining", remaining },
                           { "recipient", verified_recipient },
                           { "tier", tier },
                           { "alternate_recipient_attempt", m_beacon_alternate_retry_round == round },
                           { "x", hint.x },
                           { "y", hint.y } };
        m_policy.round = round;
        details["candidate_gain_proxy"] = gain;
        details["beacon_use_pending"] = *m_pending_beacon_use;
        callback(AsstMsg::SubTaskExtraInfo, receipt);
    };
    const bool attempted = probe.use_bench_beacon(
        recipient,
        hint,
        round,
        funds,
        remaining,
        record_contact,
        fallback ? fallback->name : std::string {});
    if (m_pending_beacon_use) {
        if (const auto cancelled_x = probe.cancelled_beacon_recipient_preview_x()) {
            (*m_pending_beacon_use)["cancelled_recipient_preview_x"] = *cancelled_x;
            details["beacon_use_pending"] = *m_pending_beacon_use;
            callback(AsstMsg::SubTaskExtraInfo, receipt);
        }
    }
    if (!attempted) {
        const bool rescan_source = probe.beacon_source_anchor_unverified() && m_beacon_anchor_refresh_round != round;
        const auto& unverified_recipient = probe.unverified_beacon_recipient();
        const bool try_alternate =
            !m_pending_beacon_use && !unverified_recipient.empty() && m_beacon_alternate_retry_round != round;
        if (rescan_source) {
            // The preparation was verified and the source was rejected before
            // contact. Invalidate the old hint so discovery can read the new row.
            m_beacon_anchor_refresh_round = round;
            m_equipment_candidates.erase(equipment);
            m_equipment_source_hints.erase(equipment);
            m_equipment_inventory_scan_rounds.erase(round);
            m_equipment_inventory_dirty = true;
            m_beacon_attempted_round = -1;
            details["equipment_candidates"] = equipment_candidates_snapshot();
        }
        if (try_alternate) {
            // No drag was started. Recheck preparation and the beacon normally
            // before inspecting a different recipient in the same round.
            m_beacon_alternate_retry_round = round;
            m_beacon_preflight_rejection.emplace(round, unverified_recipient);
            m_beacon_attempted_round = -1;
        }
        if (!unverified_recipient.empty()) {
            details["recipient"] = unverified_recipient;
            details["recipient_unverified_before_contact"] = true;
        }
        details["alternate_recipient_review_allowed"] = try_alternate;
        details["beacon_attempted_round"] = m_beacon_attempted_round;
        details["source_rescan_requested"] = rescan_source;
        // The title scan may have changed the viewport. Resume from a fresh preparation frame.
        auto deferred = basic_info_with_what("SPABeaconUseDeferred");
        deferred["details"] = std::move(details);
        callback(AsstMsg::SubTaskExtraInfo, deferred);
    }
    return true;
}

bool asst::StrongholdProtocolTask::reconcile_beacon_reward_roster(const json::value& state)
{
    const int round = state.get("round", -1);
    const int funds = state.get("funds", -1);
    const int remaining = state.get("remaining_deployment", -1);
    if (round < 1 || funds < 0 || remaining < 0 || remaining > 8 || !state.get("round_known", false) ||
        !state.get("funds_known", false) || !state.get("remaining_deployment_known", false) ||
        state.get("contradictory", true)) {
        return false;
    }
    const auto field_count = static_cast<std::size_t>(8 - remaining);
    if (m_auto_deploy_positions.size() < field_count || m_auto_deploy_positions.size() > field_count + 1) {
        return false;
    }
    spa::SwapTaskPlugin probe(m_callback, m_inst, TaskType);
    probe.set_retry_times(0);
    probe.set_task_id(m_task_id);
    probe.set_task_ptr(this);
    // After a verified reward, the provisional roster still includes the
    // one initial-form recipient consumed by this previously issued beacon.
    std::optional<size_t> expected_bench;
    std::map<std::string, bool> unchanged_forms;
    if (m_pending_beacon_use && m_pending_beacon_use->get("round", -1) == round &&
        m_pending_beacon_use->get("funds", -1) == funds && m_pending_beacon_use->get("remaining", -1) == remaining) {
        const auto count = spa::bench_population_from_roster(
            m_policy.owned,
            static_cast<int>(field_count),
            m_pending_beacon_use->get("recipient", std::string()));
        if (count) {
            expected_bench = static_cast<size_t>(*count);
            // The reward is already registered. This transaction removes
            // one copy without changing the form of other same-name copies.
            // Still require an independently observed title for each slot.
            for (const auto& [name, member] : m_policy.owned) {
                if (const auto forms = spa::owned_form_counts(member);
                    forms && (forms->initial == 0 || forms->elite == 0)) {
                    unchanged_forms.emplace(name, forms->elite > 0);
                }
            }
        }
    }
    const auto bench = probe.inspect_bench_operator_forms(round, funds, remaining, unchanged_forms, {}, expected_bench);
    if (!bench) {
        return false;
    }
    const bool missing_initial_possible = expected_bench && bench->size() == *expected_bench + 1;
    if (expected_bench && bench->size() != *expected_bench && !missing_initial_possible) {
        return false;
    }

    decltype(m_policy.owned) owned;
    std::map<std::string, spa::OperatorFormCounts> forms;
    for (const auto& [name, elite] : *bench) {
        auto& count = forms[name];
        ++(elite ? count.elite : count.initial);
    }
    decltype(m_auto_deploy_positions) survived;
    for (const auto& [name, point] : m_auto_deploy_positions) {
        const auto old = m_policy.owned.find(name);
        const auto known_form = old == m_policy.owned.end() ? std::nullopt : spa::owned_form_counts(old->second);
        const auto unchanged_form =
            !missing_initial_possible && known_form && (known_form->initial == 0 || known_form->elite == 0)
                ? std::optional(known_form->elite > 0)
                : std::nullopt;
        const bool must_recheck = m_field_checkpoint_loaded || m_auto_deploy_positions.size() != field_count ||
                                  !m_verified_field_pose_points.contains(point) || !unchanged_form;
        const auto elite = must_recheck ? probe.inspect_field_operator_form(
                                              name,
                                              Point(point.first, point.second),
                                              round,
                                              funds,
                                              remaining,
                                              unchanged_form)
                                        : unchanged_form;
        if (elite) {
            auto& count = forms[name];
            ++(*elite ? count.elite : count.initial);
            survived.emplace(name, point);
        }
    }
    if (survived.size() != field_count) {
        return false;
    }
    std::map<std::string, spa::OperatorFormCounts> provisional;
    for (const auto& [name, member] : m_policy.owned) {
        const auto before = spa::owned_form_counts(member);
        if (!before) {
            return false;
        }
        provisional.emplace(name, *before);
    }
    const auto recipient = m_pending_beacon_use ? m_pending_beacon_use->get("recipient", std::string()) : std::string();
    const auto delta = spa::verify_beacon_roster_delta(provisional, forms, recipient, missing_initial_possible);
    if (!delta) {
        return false;
    }
    for (const auto& [name, count] : forms) {
        auto& member = owned[name];
        if (!spa::set_owned_form_counts(member, count)) {
            return false;
        }
        member.deployed = survived.contains(name);
    }
    std::erase_if(m_equipped_items, [&](const auto& row) {
        return !owned.contains(row.first) ||
               (m_auto_deploy_positions.contains(row.first) && !survived.contains(row.first));
    });
    std::erase_if(m_policy.released_transitions, [&](const auto& name) { return !owned.contains(name); });
    m_policy.owned = std::move(owned);
    if (survived != m_auto_deploy_positions || m_field_checkpoint_loaded) {
        m_growth_population_poses.clear();
        m_population_grid_members.clear();
        m_row_growth_populations.clear();
        m_spatial_snapshot_round = -1;
    }
    m_auto_deploy_positions = std::move(survived);
    m_verified_field_pose_points.clear();
    m_auto_deploy_used_cells.clear();
    for (const auto& [name, point] : m_auto_deploy_positions) {
        m_verified_field_pose_points.insert(point);
        m_auto_deploy_used_cells.insert(point);
    }
    std::erase_if(m_committed_facings, [&](const auto& row) {
        return !m_verified_field_pose_points.contains(row.first);
    });
    m_field_checkpoint_loaded = false;
    m_policy.bench_occupied = static_cast<int>(bench->size());
    m_bench_recount_pending = false;
    m_beacon_recount_pending = false;
    m_pending_beacon_use.reset();
    m_beacon_attempted_round = -1;
    m_equipment_candidates.erase("信标");
    m_equipment_source_hints.erase("信标");
    release_equipment_capacity_lock(round, funds, "信标");
    m_equipment_inventory_dirty = true;
    m_equipment_inventory_scan_rounds.erase(round);
    m_shopping_complete = false;
    m_spending_reviewed = false;
    m_spending_reason.clear();
    auto reconciled = basic_info_with_what("SPABeaconRosterReconciled");
    reconciled["details"] = json::object { { "round", round },
                                           { "run_id", m_run_id },
                                           { "funds", funds },
                                           { "remaining_deployment", remaining },
                                           { "bench_occupied", m_policy.bench_occupied },
                                           { "bench_recount_pending", false },
                                           { "beacon_recount_pending", false },
                                           { "beacon_attempted_round", -1 },
                                           { "beacon_use_pending", nullptr },
                                           { "equipment_candidates", equipment_candidates_snapshot() },
                                           { "consumed_operator", delta->consumed },
                                           { "recovered_initial_copy", delta->recovered_initial },
                                           { "roster", roster_snapshot() },
                                           { "field_positions", field_position_snapshot() },
                                           { "used_deploy_points", deployment_point_snapshot() },
                                           { "equipment_slots", equipment_slots_snapshot() } };
    callback(AsstMsg::SubTaskExtraInfo, reconciled);
    return true;
}

void asst::StrongholdProtocolTask::release_equipment_capacity_lock(int round, int funds, const std::string& equipment)
{
    if (round < 1 || m_equipment_capacity_blocked_round != round) {
        return;
    }
    m_equipment_capacity_blocked_round = -1;
    const bool reopen_shopping = m_shopping_complete && funds > 0;
    if (reopen_shopping) {
        m_shopping_complete = false;
        m_spending_reviewed = false;
        m_spending_reason.clear();
    }
    auto receipt = basic_info_with_what("SPAEquipmentCapacityReopened");
    receipt["details"] = json::object { { "round", round },
                                        { "equipment", equipment },
                                        { "funds", funds },
                                        { "equipment_removal_verified", true },
                                        { "shopping_reopened", reopen_shopping } };
    callback(AsstMsg::SubTaskExtraInfo, receipt);
}

void asst::StrongholdProtocolTask::note_summon_owner_deployment(int round, std::string_view name)
{
    if (m_equipment_inventory_scan_rounds.contains(round) && spa::owns_preparation_summon(name)) {
        m_summon_inventory_refresh_round = round;
    }
}

std::optional<int> asst::StrongholdProtocolTask::inventory_operator_contact(const std::string& name, int round) const
{
    if (round != m_inventory_operator_contacts_round) {
        return std::nullopt;
    }
    const auto found = m_inventory_operator_contacts.find(name);
    return found == m_inventory_operator_contacts.end() ? std::nullopt : std::optional(found->second);
}

bool asst::StrongholdProtocolTask::refresh_equipment_inventory(const json::value& state)
{
    const int round = state.get("round", -1);
    const bool summon_owner_deployed_after_scan = round > 0 && m_summon_inventory_refresh_round == round;
    const auto may_start_probe = [&] {
        if (m_mode != "joint") {
            return true;
        }
        const auto remaining = m_joint_preparation_deadline.observe(
            round, std::nullopt, spa::PreparationDeadline::Clock::now());
        // Reserve the deployment window plus time for one title probe and restoring the shop.
        return !remaining || *remaining >= 33;
    };
    if (!may_start_probe()) {
        return false;
    }
    const bool scheduled_strategy_gift = spa::strategy_grants_preparation_equipment(effective_strategy_id(), round);
    const bool preparation_gifts = std::any_of(m_policy.owned.begin(), m_policy.owned.end(), [&](const auto& item) {
        if (!item.second.deployed) {
            return false;
        }
        return item.first == "酒神" || item.first == "异客" || spa::owns_preparation_summon(item.first);
    });
    if (!m_auto_run || !m_policy.dynamic_decision_mode || m_decision_only ||
        (!summon_owner_deployed_after_scan && ((!m_equipment_inventory_dirty && !preparation_gifts &&
                                                !scheduled_strategy_gift && !m_pending_cash_equipment) ||
                                               m_equipment_inventory_scan_rounds.contains(round))) ||
        state.get("page", std::string()) != "preparation" || !state.get("round_known", false) ||
        !state.get("funds_known", false) || !state.get("remaining_deployment_known", false) ||
        m_pending_spatial_orientation || m_pending_field_replacement || m_field_checkpoint_loaded ||
        m_auto_deploy_positions.empty() || (state.get("remaining_deployment", 0) > 0 && m_policy.bench_occupied > 0)) {
        return false;
    }
    const auto available_cash_sources = [&] {
        return std::pair(
            spa::cash_funding_candidate_ready(
                m_equipment_candidates.contains("盟约之币"),
                m_pending_cash_equipment,
                round,
                m_cash_equipment_source_verified_round,
                m_cash_equipment_attempted_rounds.contains(round)),
            spa::cash_funding_candidate_ready(
                m_equipment_candidates.contains("定期存折"),
                m_pending_cash_equipment,
                round,
                m_passbook_source_verified_round,
                m_passbook_attempted_rounds.contains(round)));
    };
    const auto [coin_before, passbook_before] = available_cash_sources();
    // Finish discovery in one pass when the current bench cannot immediately
    // use the beacon. A later replacement can make the verified source useful.
    const bool prioritize_beacon =
        scheduled_strategy_gift && effective_strategy_id() == "band_fang" && can_plan_beacon_exchange(round) &&
        !m_equipment_candidates.contains("信标") && m_beacon_discovery_deferred_round != round &&
        m_policy.bench_occupied > 0 && m_policy.bench_occupied < 10 &&
        spa::choose_beacon_recipient(m_policy, beacon_recipients_without_rejected_preview(round), spa::operator_pacts())
            .has_value();
    m_equipment_inventory_scan_rounds.insert(round);
    m_summon_inventory_refresh_round = -1;
    spa::SwapTaskPlugin inspect(m_callback, m_inst, TaskType);
    inspect.set_retry_times(0);
    inspect.set_task_id(m_task_id);
    inspect.set_task_ptr(this);
    auto inspection = inspect.inspect_equipment_inventory(
        round,
        state.get("funds", -1),
        state.get("remaining_deployment", -1),
        m_inventory_operator_hints,
        may_start_probe,
        prioritize_beacon);
    m_inventory_operator_contacts = std::move(inspection.operator_probe_contacts);
    m_inventory_operator_contacts_round = round;
    if (inspection.deferred_after_beacon) {
        // The next observation can use the beacon first or finish discovery
        // once if the bench cannot exchange a candidate.
        m_beacon_discovery_deferred_round = round;
        m_equipment_inventory_scan_rounds.erase(round);
    }
    for (const auto& [name, point] : inspect.inspected_equipment()) {
        m_equipment_candidates.insert(name);
        m_equipment_source_hints[name] = Point(point.x, point.y);
        if (name == "盟约之币") {
            // This list contains titles actually read during this scan, not
            // cached candidates or the operator visual hints skipped above.
            m_cash_equipment_source_verified_round = round;
        }
        else if (name == "定期存折") {
            m_passbook_source_verified_round = round;
        }
    }
    m_observed_bench_summons.clear();
    for (const auto& [name, point] : inspect.inspected_summons()) {
        if (spa::deployable_summon_owner(name).empty()) {
            continue;
        }
        if (std::count_if(
                inspect.inspected_summons().begin(),
                inspect.inspected_summons().end(),
                [&](const auto& slot) { return slot.first == name; }) == 1) {
            m_observed_bench_summons.emplace(name, std::pair(round, point));
        }
    }
    // A completed discovery pass does not make the inventory dirty merely
    // because it found an item. Acquisitions, returned gear and consumption
    // invalidate it explicitly. Keep presence-only hints and never infer
    // stack quantities or completeness from this scheduling flag.
    m_equipment_inventory_dirty = !inspection.probes_complete;
    const auto [coin_after, passbook_after] = available_cash_sources();
    const bool new_funding_source = (coin_after && !coin_before) || (passbook_after && !passbook_before);
    const bool reopen_shopping = m_shopping_complete && state.get("funds", 0) > 0 && new_funding_source;
    if (reopen_shopping) {
        // Revisit the shop only when the scan made financing newly available.
        // An already usable source was considered during the preceding shop pass.
        m_shopping_complete = false;
        m_spending_reviewed = false;
        m_spending_reason.clear();
    }
    const bool reobserve = !inspection.preparation_frame_reusable || reopen_shopping;
    auto receipt = basic_info_with_what("SPAAutomationEquipmentInventoryObserved");
    receipt["details"] =
        json::object { { "run_id", m_run_id },
                       { "round", round },
                       { "summon_owner_deployed_after_scan", summon_owner_deployed_after_scan },
                       { "scheduled_strategy_equipment_grant", scheduled_strategy_gift },
                       { "prioritized_beacon_discovery", prioritize_beacon },
                       { "detected_candidates_inspected", inspection.probes_complete },
                       { "deferred_after_beacon", inspection.deferred_after_beacon },
                       { "equipment_slots_observed", inspect.inspected_equipment().size() },
                       { "summon_slots_observed", inspect.inspected_summons().size() },
                       { "inventory_complete", false },
                       { "inventory_count_inferred", false },
                       { "preparation_frame_invalidated", reobserve },
                       { "cash_equipment_source_verified_round", m_cash_equipment_source_verified_round },
                       { "new_funding_source_available", new_funding_source },
                       { "shopping_reopened_for_funding_review", reopen_shopping },
                       { "equipment_candidates", equipment_candidates_snapshot() },
                       { "roster", roster_snapshot() } };
    callback(AsstMsg::SubTaskExtraInfo, receipt);
    // Only a verified read-only scan can proceed with the prior preparation.
    return reobserve;
}

bool asst::StrongholdProtocolTask::handle_preparation_summons(const json::value& state)
{
    const int round = state.get("round", -1);
    const int remaining = state.get("remaining_deployment", -1);
    if (round < 1 || remaining < 0 || remaining > 8 || !m_auto_run || m_decision_only || m_stop_before_battle ||
        (m_mode == "joint" && state.get("preparation_seconds_remaining", 0) < 30) || m_pending_spatial_orientation ||
        m_pending_field_replacement || m_field_checkpoint_loaded ||
        m_growth_population_poses != m_auto_deploy_positions ||
        m_population_grid_members.size() != static_cast<size_t>(8 - remaining)) {
        return false;
    }
    const auto terrain = spa::terrain_layout_model(m_spatial_map_id, m_spatial_boss_phase);
    if (!terrain || m_observed_bench_summons.empty()) {
        return false;
    }
    for (const auto& [summon, observed] : m_observed_bench_summons) {
        if (observed.first != round || m_preparation_summon_attempts.contains({ round, summon })) {
            continue;
        }
        const auto owner_name = spa::deployable_summon_owner(summon);
        const auto owner =
            std::find_if(m_population_grid_members.begin(), m_population_grid_members.end(), [&](const auto& member) {
                return member.name == owner_name;
            });
        if (owner == m_population_grid_members.end() || m_auto_deploy_positions.count(owner->name) != 1 ||
            !m_verified_field_pose_points.contains(m_auto_deploy_positions.find(owner->name)->second) ||
            !m_policy.owned.contains(owner->name)) {
            continue;
        }
        auto verified_owner = *owner;
        const auto point = m_auto_deploy_positions.find(owner->name)->second;
        if (const auto facing = m_committed_facings.find(point); facing != m_committed_facings.end()) {
            verified_owner.facing = facing->second;
        }
        else {
            verified_owner.facing = '\0';
        }
        const auto stats = spa::season_combat_stats(verified_owner.name, m_policy.owned.at(verified_owner.name).elite);
        if (!stats) {
            continue;
        }
        const std::vector<spa::BoardCell> range(stats->basic_range.begin(), stats->basic_range.end());
        const auto lanes = spa::active_preparation_lanes(*terrain, round);
        auto cells = spa::summon_placement_cells(
            summon,
            verified_owner,
            range,
            terrain->buildable,
            m_population_grid_members,
            lanes,
            true);
        std::erase_if(cells, [&](const auto& cell) { return m_confirmed_summon_cells.contains({ round, cell }); });
        if (owner_name == "白铁") {
            std::map<spa::BoardCell, int> charging_allies;
            for (const auto& ally : m_population_grid_members) {
                const auto props = BattleData.find_first_oper(battle::Role::Unknown, ally.name, true);
                const auto owned = m_policy.owned.find(ally.name);
                if (!props || !spa::has_basic_attack(props->role, props->sub_role) || owned == m_policy.owned.end()) {
                    continue;
                }
                const auto combat = spa::season_combat_stats(ally.name, owned->second.elite);
                if (!combat) {
                    continue;
                }
                const std::vector<spa::BoardCell> ally_range(combat->basic_range.begin(), combat->basic_range.end());
                for (const auto& cell : cells) {
                    if (spa::grid_range_covers(ally.col, ally.row, ally.facing, cell.first, cell.second, ally_range)) {
                        ++charging_allies[cell];
                    }
                }
            }
            std::erase_if(cells, [&](const auto& cell) { return !charging_allies.contains(cell); });
            std::stable_sort(cells.begin(), cells.end(), [&](const auto& left, const auto& right) {
                return charging_allies.at(left) > charging_allies.at(right);
            });
        }
        std::vector<spa::SummonTarget> targets;
        BossOpeningTarget boss_target;
        if (owner_name == "温蒂") {
            boss_target = boss_opening_target(round);
            targets = spa::rank_water_cannon_targets(
                cells,
                verified_owner,
                m_population_grid_members,
                lanes,
                boss_target.cells);
        }
        else if (summon == "爬行号·防护单元") {
            targets = spa::rank_protection_unit_targets(cells, m_population_grid_members, lanes);
        }
        else {
            for (const auto& cell : cells) {
                const char facing = owner_name == "白铁"
                                        ? spa::white_iron_summon_facing(cell, verified_owner.facing, lanes)
                                    : owner_name == "夜莺" && !verified_owner.facing ? 'E'
                                                                                     : verified_owner.facing;
                targets.push_back({ cell, facing });
            }
        }
        if (targets.empty()) {
            continue;
        }
        spa::SwapTaskPlugin deploy(m_callback, m_inst, TaskType);
        deploy.set_retry_times(0);
        deploy.set_task_id(m_task_id);
        deploy.set_task_ptr(this);
        if (!deploy
                 .set_registered_grid_context(m_spatial_grid_reference, m_spatial_grid_projection, m_spatial_map_id)) {
            continue;
        }
        m_preparation_summon_attempts.emplace(round, summon);
        std::optional<spa::SummonTarget> verified_target;
        const auto placement = deploy.deploy_preparation_summon(
            summon,
            observed.second,
            targets,
            round,
            state.get("funds", -1),
            remaining,
            verified_target);
        if (verified_target) {
            m_confirmed_summon_cells.emplace(round, verified_target->cell);
        }
        const bool bench_slot_released = !m_bench_recount_pending && m_unreconciled_sale.empty() &&
                                         spa::summon_releases_full_bench(
                                             m_policy.bench_occupied,
                                             spa::bench_population_from_roster(m_policy.owned, 8 - remaining),
                                             placement.value_or(false));
        const bool reopen_shopping =
            bench_slot_released && m_shopping_complete && state.get("funds_known", false) && state.get("funds", 0) > 0;
        if (bench_slot_released) {
            --m_policy.bench_occupied;
        }
        if (reopen_shopping) {
            // Reobserve the HUD and shop. A remaining capacity warning still
            // blocks recruitment even after the model frees one place.
            m_shopping_complete = false;
            m_spending_reviewed = false;
            m_spending_reason.clear();
        }
        auto receipt = basic_info_with_what("SPAPreparationSummonPlacement");
        receipt["details"] = json::object {
            { "name", summon },
            { "owner", verified_owner.name },
            { "owner_facing_known", verified_owner.facing != '\0' },
            { "boss_opening_target_source", boss_target.source },
            { "boss_opening_region_verified", boss_target.measured },
            { "round", round },
            { "candidate_cells", targets.size() },
            { "bench_slot_released_with_roster_agreement", bench_slot_released },
            { "shopping_reopened_for_capacity_review", reopen_shopping },
            { "drop_attempted", placement.has_value() },
            { "field_title_verified", placement.value_or(false) },
            { "placed_col", verified_target ? verified_target->cell.first : -1 },
            { "placed_row", verified_target ? verified_target->cell.second : -1 },
            { "committed_facing",
              verified_target && verified_target->facing ? std::string(1, verified_target->facing) : "" },
            { "deployment_capacity_effect_known", placement.value_or(false) },
            { "ordinary_operator_population_consumed",
              placement.value_or(false) ? json::value(false) : json::value(nullptr) }
        };
        callback(AsstMsg::SubTaskExtraInfo, receipt);
        return true; // Always reobserve after opening the bench or field panel.
    }
    return false;
}

json::array asst::StrongholdProtocolTask::equipment_candidates_snapshot() const
{
    json::array result;
    for (const auto& name : m_equipment_candidates) {
        result.emplace_back(name);
    }
    return result;
}

std::vector<std::string> asst::StrongholdProtocolTask::field_added_pacts(const std::string& name) const
{
    const auto owned = m_policy.owned.find(name);
    const auto position = m_auto_deploy_positions.find(name);
    const auto items = m_equipped_items.find(name);
    const auto forms = owned == m_policy.owned.end() ? std::nullopt : spa::owned_form_counts(owned->second);
    // Name-level persisted slots cannot assign a transfer to an arbitrary
    // duplicate or a body that has not been revalidated after resumption.
    if (m_field_checkpoint_loaded || owned == m_policy.owned.end() || !owned->second.deployed || !forms ||
        forms->initial + forms->elite != 1 || m_auto_deploy_positions.count(name) != 1 ||
        position == m_auto_deploy_positions.end() || !m_verified_field_pose_points.contains(position->second) ||
        items == m_equipped_items.end()) {
        return {};
    }
    // A viewport or a restored partial list cannot resolve ambiguous
    // conversions. Until empty-slot completeness is separately observed,
    // require the identity-checked body to have every physical slot accounted.
    const bool complete_slots =
        items->second.size() == static_cast<size_t>(spa::equipment_capacity(name, owned->second.elite));
    return spa::equipment_added_pacts(items->second, complete_slots);
}

json::array asst::StrongholdProtocolTask::equipment_slots_snapshot() const
{
    json::array result;
    for (const auto& [name, items] : m_equipped_items) {
        result.emplace_back(json::object { { "name", name }, { "items", items } });
    }
    return result;
}

std::pair<asst::spa::EquipmentAssignmentContext, std::vector<asst::spa::EquipmentRecipient>>
    asst::StrongholdProtocolTask::equipment_assignment_inputs() const
{
    const auto catalog = spa::operator_pacts();
    std::vector<spa::RosterUnit> roster;
    for (const auto& [name, owned] : m_policy.owned) {
        if (owned.copies > 0) {
            roster.push_back({ name, owned.deployed, field_added_pacts(name), owned.elite });
        }
    }
    const auto formation = spa::evaluate_formation(
        roster,
        catalog,
        spa::pact_requirements(),
        spa::enabled_formation_pacts(m_enabled_core_pacts, m_policy.disabled_pacts));
    const auto support_pacts = spa::planning_support_pacts(m_policy, {}, catalog);
    spa::EquipmentAssignmentContext context;
    context.growth_battle_available = m_expected_boss_round > 0 && m_policy.round < m_expected_boss_round;
    const auto jessica = m_policy.owned.find("涤火杰西卡");
    if (formation.complete && jessica != m_policy.owned.end() && jessica->second.deployed &&
        m_auto_deploy_positions.count(jessica->first) == 1 &&
        m_verified_field_pose_points.contains(m_auto_deploy_positions.find(jessica->first)->second) &&
        (m_policy.primary_pact == "维多利亚" || m_policy.primary_pact == "坚守") &&
        std::ranges::find(formation.active_pacts, m_policy.primary_pact) != formation.active_pacts.end()) {
        const auto& growth = spa::growth_profiles().at(jessica->first);
        context.first_equipment_layers = jessica->second.elite ? growth.elite_gain : growth.normal_gain;
    }
    context.kjerag_freeze_growth_active =
        std::find(formation.active_pacts.begin(), formation.active_pacts.end(), "谢拉格") !=
            formation.active_pacts.end() &&
        std::any_of(roster.begin(), roster.end(), [](const auto& unit) {
            return unit.deployed && spa::is_kjerag_freeze_stacker(unit.name);
        });
    std::vector<spa::EquipmentRecipient> recipients;
    std::set<std::string> special_hammers;
    std::set<spa::BoardCell> engagement_cells;
    std::set<spa::BoardCell> frontline_contacts;
    std::vector<spa::BoardCell> boss_targets;
    std::set<std::string> egir_consumption_targets;
    if (!m_field_checkpoint_loaded && m_growth_population_poses == m_auto_deploy_positions &&
        m_population_grid_members.size() == m_auto_deploy_positions.size()) {
        if (m_policy.primary_pact == "阿戈尔" && formation.complete && m_spatial_snapshot_round == m_policy.round &&
            std::ranges::find(formation.active_pacts, "阿戈尔") != formation.active_pacts.end()) {
            auto field = m_population_grid_members;
            for (auto& member : field) {
                if (m_auto_deploy_positions.count(member.name) == 1) {
                    const auto position = m_auto_deploy_positions.find(member.name);
                    const auto facing = m_committed_facings.find(position->second);
                    member.facing = facing == m_committed_facings.end() ? 0 : facing->second;
                }
            }
            const bool harmony = std::ranges::find(formation.active_pacts, "调和") != formation.active_pacts.end();
            const auto entities = registered_egir_entities(field, harmony);
            const auto six_member_rule = effective_strategy_id() == "band_egir"
                                             ? spa::EgirSixMemberRule::ReplaceFromBench
                                             : spa::EgirSixMemberRule::Revive;
            const auto consumption = spa::project_egir_mark_closure(entities, true, six_member_rule);
            if (consumption.complete) {
                for (const auto& entity : entities) {
                    if (spa::egir_marked_for_consumption(consumption, entity.id)) {
                        egir_consumption_targets.insert(entity.name);
                    }
                }
            }
        }
        if (m_spatial_boss_phase && m_spatial_snapshot_round == m_policy.round) {
            boss_targets = boss_opening_target(m_policy.round).cells;
        }
        if (const auto terrain = spa::terrain_layout_model(m_spatial_map_id, m_spatial_boss_phase)) {
            for (const auto& lane : spa::active_preparation_lanes(*terrain, m_policy.round)) {
                const auto blocker = std::ranges::find_if(lane.path, [&](const auto& cell) {
                    return std::ranges::any_of(m_population_grid_members, [&](const auto& member) {
                        if (member.role != spa::PlacementRole::Frontline ||
                            spa::BoardCell(member.col, member.row) != cell) {
                            return false;
                        }
                        const auto unit = m_policy.owned.find(member.name);
                        if (unit == m_policy.owned.end()) {
                            return false;
                        }
                        if (!spa::season_combat_stats(member.name, unit->second.elite)) {
                            return false;
                        }
                        const auto described = describe_deployed_unit(member, {}, 0.0);
                        return described.block_count > 0 && described.holds_position;
                    });
                });
                if (blocker != lane.path.end()) {
                    const auto approach = std::min<std::ptrdiff_t>(std::distance(lane.path.begin(), blocker), 2);
                    engagement_cells.insert(blocker - approach, std::next(blocker));
                    frontline_contacts.insert(*blocker);
                }
            }
        }
    }
    const int field_frontliners =
        static_cast<int>(std::count_if(m_policy.owned.begin(), m_policy.owned.end(), [&](const auto& member) {
            const auto& [name, owned] = member;
            return owned.deployed && (owned.copies > 0 || owned.elite) &&
                   spa::operator_placement_role(name) == spa::PlacementRole::Frontline;
        }));
    const auto at_least_three_tiles = [](spa::BoardCell delta) {
        // Prefer cells at least three tiles in straight-line distance. A
        // diagonal corner that merely passes the old grid-distance gate
        // remains eligible without this stronger bonus.
        return delta.first * delta.first + delta.second * delta.second >= 9;
    };
    for (const auto& [name, owned] : m_policy.owned) {
        if (!owned.deployed) {
            continue;
        }
        const auto props = BattleData.find_first_oper(battle::Role::Unknown, name, true);
        const bool strategy_mech = name == "“暴躁铁皮”";
        if (!props && !strategy_mech) {
            continue;
        }
        if (props) {
            context.field_has_healer = context.field_has_healer || props->role == battle::Role::Medic ||
                                       props->sub_role == battle::SubRole::Support_Bard;
            context.elemental_source_known = context.elemental_source_known ||
                                             props->sub_role == battle::SubRole::Caster_PrimCaster ||
                                             props->sub_role == battle::SubRole::Support_Ritualist;
        }
        const auto slots = m_equipped_items.find(name);
        if (slots != m_equipped_items.end()) {
            for (const auto& item : slots->second) {
                if (item != "维式重锤" && item.find("维式重锤") != std::string::npos) {
                    special_hammers.insert(item);
                }
            }
        }
        // Preserve identical copied gear while the ledger stores one list
        // per name. A later assignment could otherwise change just one copy.
        if (name == m_strategy_copy_target && owned.copies > 1) {
            continue;
        }
        // Actual target identity and slots are re-read on use.
        if (m_auto_deploy_positions.count(name) != 1 || slots == m_equipped_items.end() ||
            !m_verified_field_pose_points.contains(m_auto_deploy_positions.find(name)->second)) {
            continue;
        }
        spa::EquipmentRecipient target;
        target.name = name;
        target.elite = owned.elite;
        target.slots_known = true;
        target.equipped = slots->second;
        target.marked_for_egir_consumption = egir_consumption_targets.contains(name);
        target.frontline =
            strategy_mech || spa::combat_placement_role(props->role, props->sub_role) == spa::PlacementRole::Frontline;
        target.healer =
            !strategy_mech && spa::combat_placement_role(props->role, props->sub_role) == spa::PlacementRole::Healer;
        target.attacks =
            strategy_mech ||
            (props->sub_role != battle::SubRole::Support_Bard &&
             (props->role != battle::Role::Medic || props->sub_role == battle::SubRole::Medic_IncantationMedic));
        target.carry = strategy_mech || spa::is_primary_output_candidate(name, m_policy.primary_pact) ||
                       std::find(m_policy.carries.begin(), m_policy.carries.end(), name) != m_policy.carries.end();
        target.freeze_skill_engine = context.kjerag_freeze_growth_active && (name == "灵知" || name == "圣聆初雪");
        if (const auto growth = spa::growth_profiles().find(name); growth != spa::growth_profiles().end()) {
            target.skill_growth_engine = growth->second.kind == spa::GrowthKind::CappedConditional &&
                                         growth->second.phase == spa::GrowthPhase::BattleEvent &&
                                         growth->second.normal_description.find("开启技能") != std::string::npos;
        }
        const auto roster_member = std::ranges::find(roster, name, &spa::RosterUnit::name);
        const auto pacts = catalog.find(name);
        for (const auto& active : formation.active_pacts) {
            const bool native =
                pacts != catalog.end() && std::ranges::find(pacts->second, active) != pacts->second.end();
            const bool transferred =
                roster_member != roster.end() &&
                std::ranges::find(roster_member->added_pacts, active) != roster_member->added_pacts.end();
            if (native || transferred) {
                target.active_own_pact = true;
                target.active_primary_pact = target.active_primary_pact || active == m_policy.primary_pact;
                target.active_planned_support_pact = target.active_planned_support_pact ||
                                                     std::ranges::find(support_pacts, active) != support_pacts.end();
            }
        }
        if (const auto stats = spa::season_combat_stats(name, owned.elite)) {
            for (const auto& [x, y] : stats->basic_range) {
                target.max_range_distance = std::max(target.max_range_distance, std::abs(x) + std::abs(y));
                target.sniper_three_tile_reach = target.sniper_three_tile_reach || at_least_three_tiles({ x, y });
            }
            const auto member = std::ranges::find(m_population_grid_members, name, &spa::GridPlacementMember::name);
            target.frontline_contact = target.frontline && member != m_population_grid_members.end() &&
                                       frontline_contacts.contains({ member->col, member->row });
            const auto facing = m_committed_facings.find(m_auto_deploy_positions.find(name)->second);
            const auto skill = spa::season_default_skill(name, owned.elite);
            if ((!engagement_cells.empty() || !boss_targets.empty()) && member != m_population_grid_members.end() &&
                facing != m_committed_facings.end()) {
                const std::vector<spa::BoardCell> range(stats->basic_range.begin(), stats->basic_range.end());
                const auto covers = [&](const auto& cell) {
                    return spa::grid_range_covers(
                        member->col, member->row, facing->second, cell.first, cell.second, range);
                };
                if ((target.carry || target.healer) && skill && skill->sp_cost > 0) {
                    target.drum_engagement_cells = static_cast<int>(std::ranges::count_if(
                        engagement_cells, covers));
                }
                if (target.attacks && target.sniper_three_tile_reach && stats->attack_interval > 0) {
                    const auto supports_damage_bonus = [&](const auto& cell) {
                        return at_least_three_tiles({ cell.first - member->col, cell.second - member->row }) &&
                               covers(cell);
                    };
                    const auto matching_cells = boss_targets.empty()
                                                    ? std::ranges::count_if(engagement_cells, supports_damage_bonus)
                                                    : std::ranges::count_if(boss_targets, supports_damage_bonus);
                    target.sniper_engagement_attack_weight =
                        static_cast<int>(stats->attack / stats->attack_interval * static_cast<double>(matching_cells));
                }
            }
        }
        else if (props) {
            for (const auto& cell : BattleData.get_range(props->role, name, owned.elite ? 2 : 1)) {
                target.max_range_distance = std::max(target.max_range_distance, std::abs(cell.x) + std::abs(cell.y));
            }
        }
        // A cooldown helper such as Fartooth is not itself a disposable
        // redeployment engine. Require repeated on-deploy growth, active
        // recipients and other frontliners before recommending a death loop.
        const int other_frontliners = field_frontliners - (target.frontline ? 1 : 0);
        target.deliberate_redeploy = formation.complete && other_frontliners >= 2 &&
                                     !spa::is_primary_output_candidate(name, m_policy.primary_pact) &&
                                     spa::is_redeployment_growth_engine(name, formation.active_pacts, owned.elite);
        recipients.push_back(std::move(target));
    }
    context.special_hammer_types = static_cast<int>(special_hammers.size());
    if (m_policy.primary_pact == "阿戈尔") {
        std::string output;
        for (const std::string name : { "克莱门莎", "乌尔比安", "幽灵鲨", "斯卡蒂", "安哲拉" }) {
            if (m_auto_deploy_positions.count(name) == 1 && m_policy.owned.contains(name) &&
                m_policy.owned.at(name).deployed) {
                output = name;
                break;
            }
        }
        for (auto& target : recipients) {
            target.carry = target.name == output;
        }
    }
    return { std::move(context), std::move(recipients) };
}

bool asst::StrongholdProtocolTask::handle_pact_recruitment_equipment(const json::value& state)
{
    const int round = state.get("round", -1);
    if (!m_policy.dynamic_decision_mode || m_decision_only || !m_equipment_candidates.contains("寻呼模块") ||
        m_policy.shop_level < 1 || m_policy.shop_level > 6 || m_policy.bench_occupied < 0 ||
        m_policy.bench_occupied > 8 || m_auto_deploy_positions.size() < 3 ||
        m_pact_recruitment_attempted_rounds.contains(round) || !m_pending_pact_recruitment.empty() ||
        m_pending_field_replacement || m_pending_spatial_orientation || m_field_checkpoint_loaded ||
        !state.get("funds_known", false) || !state.get("remaining_deployment_known", false)) {
        return false;
    }
    const auto recipients = equipment_assignment_inputs().second;
    const auto recipient = std::find_if(recipients.begin(), recipients.end(), [&](const auto& item) {
        return spa::safe_pact_recruitment_recipient(item.name, m_policy.primary_pact, item.slots_known, item.equipped);
    });
    if (recipient == recipients.end()) {
        return false;
    }
    const auto target = m_auto_deploy_positions.find(recipient->name)->second;
    m_pact_recruitment_attempted_rounds.insert(round);
    // Journal before the contact. A resumed host observes the temporary shop;
    // it never replays a potentially consumed pager from this intent alone.
    m_pending_pact_recruitment = m_policy.primary_pact;
    auto receipt = basic_info_with_what("SPAPactRecruitmentPending");
    receipt["details"] = json::object { { "run_id", m_run_id },
                                        { "round", round },
                                        { "equipment", "寻呼模块" },
                                        { "resume_after_round", round },
                                        { "operator", recipient->name },
                                        { "pact_recruitment_pending", m_pending_pact_recruitment },
                                        { "pact_recruitment_attempted_round", round },
                                        { "shop_level", m_policy.shop_level },
                                        { "roster", roster_snapshot() },
                                        { "field_positions", field_position_snapshot() },
                                        { "equipment_candidates", equipment_candidates_snapshot() },
                                        { "equipment_slots", equipment_slots_snapshot() },
                                        { "bench_occupied", m_policy.bench_occupied },
                                        { "input_committed", false },
                                        { "contact_release_attempted", false },
                                        { "recruited_operator_verified", false },
                                        { "equipment_replay_allowed", false } };
    callback(AsstMsg::SubTaskExtraInfo, receipt);
    spa::SwapTaskPlugin use(m_callback, m_inst, TaskType);
    use.set_retry_times(0);
    use.set_task_id(m_task_id);
    use.set_task_ptr(this);
    const auto source_hint = equipment_source_hint("寻呼模块");
    const json::object options {
        { "name", "寻呼模块" },
        { "replaced", recipient->name },
        { "equip_only", true },
        { "find_equipment_source", true },
        { "fast_mode", true },
        { "preferred_equipment_x", source_hint.x },
        { "preferred_equipment_y", source_hint.y },
        { "target_equipment_known", true },
        { "expected_equipment", recipient->equipped },
        { "pact_recruitment_pact", m_policy.primary_pact },
        { "pact_recruitment_shop_level", m_policy.shop_level },
        { "target_x", target.first },
        { "target_y", target.second },
        { "drag_target_x", target.first },
        { "drag_target_y", target.second },
        { "placement_units", field_position_snapshot() },
        { "round", round },
        { "funds", state.get("funds", -1) },
        { "remaining_deployment", state.get("remaining_deployment", -1) }
    };
    const bool offered = use.configure(options) && use.run();
    const bool contact_attempted = use.equipment_contact_attempted() || use.equipment_committed();
    if (contact_attempted) {
        if (use.equipment_committed()) {
            m_equipment_candidates.erase("寻呼模块");
        }
        m_equipment_inventory_dirty = true;
        m_shopping_complete = false;
        m_spending_reviewed = false;
        m_spending_reason.clear();
    }
    else {
        m_pending_pact_recruitment.clear();
    }
    receipt["details"]["input_committed"] = use.equipment_committed();
    receipt["details"]["contact_release_attempted"] = contact_attempted;
    receipt["details"]["offer_verified"] = offered;
    receipt["details"]["verification_stage"] = use.equipment_stage();
    receipt["details"]["pact_recruitment_pending"] = m_pending_pact_recruitment;
    receipt["details"]["equipment_candidates"] = equipment_candidates_snapshot();
    callback(AsstMsg::SubTaskExtraInfo, receipt);
    return true;
}

std::optional<std::string> asst::StrongholdProtocolTask::direct_promotion_recipient() const
{
    if (m_pending_direct_promotion || m_field_checkpoint_loaded || m_pending_field_replacement ||
        m_pending_spatial_orientation || !m_pending_promotion.empty()) {
        return std::nullopt;
    }
    const auto [context, recipients] = equipment_assignment_inputs();
    (void)context;
    std::vector<spa::RosterUnit> roster;
    for (const auto& [name, owned] : m_policy.owned) {
        if (owned.copies > 0) {
            roster.push_back({ name, owned.deployed, field_added_pacts(name), owned.elite });
        }
    }
    const auto formation = spa::evaluate_formation(
        roster,
        spa::operator_pacts(),
        spa::pact_requirements(),
        spa::enabled_formation_pacts(m_enabled_core_pacts, m_policy.disabled_pacts));
    const bool primary_active =
        formation.complete &&
        std::find(formation.active_pacts.begin(), formation.active_pacts.end(), m_policy.primary_pact) !=
            formation.active_pacts.end();
    std::optional<std::string> selected;
    std::tuple<int, int, int> best {};
    for (const auto& target : recipients) {
        const auto& owned = m_policy.owned.at(target.name);
        const auto forms = spa::owned_form_counts(owned);
        int growth_gain = 0;
        if (primary_active && m_expected_boss_round > m_policy.round) {
            const auto initial = spa::project_primary_growth(
                m_policy.primary_pact,
                m_policy.round + 1,
                m_expected_boss_round,
                true,
                { { target.name, false, true } });
            const auto elite = spa::project_primary_growth(
                m_policy.primary_pact,
                m_policy.round + 1,
                m_expected_boss_round,
                true,
                { { target.name, true, true } });
            if (initial.valid && elite.valid) {
                growth_gain = std::max(0, elite.fixed_phase_additions - initial.fixed_phase_additions);
            }
        }
        if (!forms || !spa::direct_promotion_recipient_supported(
                          target.name,
                          forms->initial,
                          forms->elite,
                          owned.deployed,
                          m_auto_deploy_positions.count(target.name) == 1 &&
                              m_verified_field_pose_points.contains(m_auto_deploy_positions.find(target.name)->second),
                          target.slots_known,
                          static_cast<int>(target.equipped.size()),
                          target.carry,
                          growth_gain)) {
            continue;
        }
        const auto initial = *spa::season_combat_stats(target.name, false);
        const auto elite = *spa::season_combat_stats(target.name, true);
        // A ranking of catalogued improvements, not a damage forecast.
        const auto value = std::tuple { growth_gain,
                                        elite.equipment_slots - initial.equipment_slots,
                                        100 * (elite.attack - initial.attack) / std::max(1, initial.attack) +
                                            100 * (elite.max_hp - initial.max_hp) / std::max(1, initial.max_hp) };
        if (!selected || value > best) {
            selected = target.name;
            best = value;
        }
    }
    return selected;
}

bool asst::StrongholdProtocolTask::handle_direct_promotion_equipment(const json::value& state)
{
    const int round = state.get("round", -1);
    if (!m_policy.dynamic_decision_mode || m_decision_only || !state.get("round_known", false) ||
        !state.get("funds_known", false) || !state.get("remaining_deployment_known", false) ||
        state.get("page", std::string()) != "preparation" || !m_equipment_candidates.contains("博士投影") ||
        m_direct_promotion_attempted_rounds.contains(round) ||
        (m_mode == "joint" &&
         !spa::joint_direct_promotion_fits(
             m_joint_preparation_deadline.observe(round, std::nullopt, spa::PreparationDeadline::Clock::now())))) {
        return false;
    }
    const auto recipient = direct_promotion_recipient();
    if (!recipient) {
        return false;
    }
    const auto point = m_auto_deploy_positions.find(*recipient)->second;
    m_direct_promotion_attempted_rounds.insert(round);
    m_pending_direct_promotion =
        json::object { { "operator", *recipient },           { "equipment", "博士投影" },
                       { "contact_round", round },           { "recipient_initial_form_observed", false },
                       { "effect_timing", "unknown" },       { "restored_from_checkpoint", false },
                       { "equipment_replay_allowed", false } };
    const auto persist = [&](const char* what) {
        auto receipt = basic_info_with_what(what);
        receipt["details"] = json::object { { "run_id", m_run_id },
                                            { "round", round },
                                            { "direct_promotion_pending",
                                              m_pending_direct_promotion ? json::value(*m_pending_direct_promotion)
                                                                         : json::value(nullptr) },
                                            { "equipment_candidates", equipment_candidates_snapshot() },
                                            { "equipment_slots", equipment_slots_snapshot() },
                                            { "roster", roster_snapshot() },
                                            { "inventory_complete", false } };
        callback(AsstMsg::SubTaskExtraInfo, receipt);
    };
    // The parent receipt is synchronously journalled before any equipment
    // input. A crash during contact retains an observation-only reservation.
    persist("SPADirectPromotionPending");
    const AsstCallback observe = [&](AsstMsg msg, const json::value& info, Assistant* inst) {
        if (info.get("what", std::string()) == "SPAPromotionConsumableContactPending" && m_pending_direct_promotion) {
            const auto details = info.find<json::object>("details");
            if (details && details->get("equipment", std::string()) == "博士投影" &&
                details->get("operator", std::string()) == *recipient && details->get("round", -1) == round) {
                (*m_pending_direct_promotion)["effect_timing"] = details->get("effect_timing", std::string());
                (*m_pending_direct_promotion)["recipient_initial_form_observed"] =
                    details->get("recipient_initial_form_observed", false);
                persist("SPADirectPromotionPending");
            }
        }
        if (m_callback) {
            m_callback(msg, info, inst);
        }
    };
    spa::SwapTaskPlugin use(observe, m_inst, TaskType);
    use.set_retry_times(0);
    use.set_task_id(m_task_id);
    use.set_task_ptr(this);
    json::array field;
    for (const auto& [name, location] : m_auto_deploy_positions) {
        field.emplace_back(
            json::object { { "name", name },
                           { "x", location.first },
                           { "y", location.second },
                           { "field_pose_verified", m_verified_field_pose_points.contains(location) } });
    }
    const auto source_hint = equipment_source_hint("博士投影");
    const json::object options {
        { "name", "博士投影" },
        { "replaced", *recipient },
        { "equip_only", true },
        { "find_equipment_source", true },
        { "direct_projection", true },
        { "allow_delayed_projection",
          m_expected_boss_round > round && !state.get("preparation_boss_bar_visible", false) },
        { "preferred_equipment_x", source_hint.x },
        { "preferred_equipment_y", source_hint.y },
        { "fast_mode", true },
        { "target_equipment_known", true },
        { "target_elite", false },
        { "expected_equipment", m_equipped_items.at(*recipient) },
        { "target_x", point.first },
        { "target_y", point.second },
        { "drag_target_x", point.first },
        { "drag_target_y", point.second },
        { "placement_units", field },
        { "round", round },
        { "funds", state.get("funds", -1) },
        { "remaining_deployment", state.get("remaining_deployment", -1) }
    };
    const bool observed = use.configure(options) && use.run();
    if (use.equipment_contact_attempted() || use.equipment_committed()) {
        (*m_pending_direct_promotion)["contact_release_attempted"] = true;
        (*m_pending_direct_promotion)["input_committed"] = use.equipment_committed();
        (*m_pending_direct_promotion)["projection_attached_verified"] = use.projection_attached_verified();
        (*m_pending_direct_promotion)["immediate_elite_form_observed"] = use.recipient_elite_transition_observed();
        m_equipment_candidates.erase("博士投影");
        m_equipment_inventory_dirty = true;
        // A delayed item occupies a real slot until the following round.
        // Unknown equipment after an attempted contact must not authorize a
        // second assignment from the pre-contact slot count.
        if (use.projection_attached_verified()) {
            m_equipped_items.at(*recipient).push_back("博士投影");
        }
        else {
            m_equipped_items.erase(*recipient);
        }
    }
    else {
        m_pending_direct_promotion.reset();
    }
    (void)observed;
    persist("SPADirectPromotionObserved");
    return true;
}

bool asst::StrongholdProtocolTask::reconcile_direct_promotion_equipment(const json::value& state)
{
    const int round = state.get("round", -1);
    if (!m_pending_direct_promotion || !state.get("round_known", false) ||
        m_direct_promotion_observed_rounds.contains(round) || m_field_checkpoint_loaded ||
        m_pending_spatial_orientation || m_pending_field_replacement || m_spatial_snapshot_round != round ||
        m_growth_population_poses != m_auto_deploy_positions || m_population_grid_members.empty() ||
        (m_mode == "joint" && state.get("preparation_seconds_remaining_known", false) &&
         state.get("preparation_seconds_remaining", 0) <= 25)) {
        return false;
    }
    const auto& pending = *m_pending_direct_promotion;
    const std::string name = pending.get("operator", std::string());
    const std::string timing = pending.get("effect_timing", std::string());
    if ((timing != "on_equip" && timing != "next_round_start") || !m_policy.owned.contains(name) ||
        m_auto_deploy_positions.count(name) != 1) {
        return false;
    }
    const spa::PromotionConsumableQuote quote { spa::PromotionConsumableEffect::DirectPromotion,
                                                timing == "on_equip" ? spa::PromotionConsumableTiming::OnEquip
                                                                     : spa::PromotionConsumableTiming::NextRoundStart,
                                                0 };
    const auto forms = spa::owned_form_counts(m_policy.owned.at(name));
    const auto point = m_auto_deploy_positions.find(name)->second;
    if (!forms || forms->initial != 1 || forms->elite != 0 || !m_verified_field_pose_points.contains(point) ||
        !pending.get("recipient_initial_form_observed", false) ||
        !spa::promotion_consumable_due(quote, pending.get("contact_round", -1), round)) {
        return false;
    }
    m_direct_promotion_observed_rounds.insert(round);
    spa::SwapTaskPlugin inspect(m_callback, m_inst, TaskType);
    inspect.set_retry_times(0);
    inspect.set_task_id(m_task_id);
    inspect.set_task_ptr(this);
    std::optional<std::vector<std::string>> observed_equipment;
    const bool elite =
        inspect.revalidate_promoted_pose(name, Point(point.first, point.second), round, true, &observed_equipment);
    const bool verified = spa::direct_promotion_form_transition(
        quote,
        pending.get("contact_round", -1),
        round,
        true,
        elite,
        elite,
        forms->initial,
        forms->elite);
    const bool restored = pending.get("restored_from_checkpoint", false);
    bool retained_equipment_verified = false;
    if (verified) {
        // No three-copy deduction, free reward, or hypothetical bench copy.
        spa::set_owned_form_counts(m_policy.owned.at(name), { 0, 1 });
        if (const auto prior = m_equipped_items.find(name); prior != m_equipped_items.end()) {
            if (spa::direct_promotion_equipment_matches(
                    prior->second,
                    observed_equipment,
                    pending.get("equipment", std::string("博士投影")))) {
                prior->second = std::move(*observed_equipment);
                retained_equipment_verified = true;
            }
            else {
                // A partial or conflicting observation must not authorize further equipment.
                m_equipped_items.erase(prior);
            }
        }
        m_equipment_inventory_dirty = true;
        m_dynamic_layout_context.clear();
        m_dynamic_layout_target.clear();
        m_pending_direct_promotion.reset();
    }
    auto receipt = basic_info_with_what(verified ? "SPADirectPromotionReconciled" : "SPADirectPromotionObserved");
    receipt["details"] =
        json::object { { "run_id", m_run_id },
                       { "round", round },
                       { "operator", name },
                       { "recipient_elite_verified", verified },
                       { "retained_equipment_verified", retained_equipment_verified },
                       { "physical_copy_delta", 0 },
                       { "promotion_reward_created", false },
                       { "direct_effect_causality_verified", verified && !restored },
                       { "direct_promotion_pending",
                         m_pending_direct_promotion ? json::value(*m_pending_direct_promotion) : json::value(nullptr) },
                       { "equipment_slots", equipment_slots_snapshot() },
                       { "roster", roster_snapshot() },
                       { "inventory_complete", false } };
    callback(AsstMsg::SubTaskExtraInfo, receipt);
    return true;
}

bool asst::StrongholdProtocolTask::handle_persistent_equipment(const json::value& state, std::string_view preferred)
{
    const int round = state.get("round", -1);
    if (!m_policy.dynamic_decision_mode || m_decision_only || m_equipment_candidates.empty() ||
        m_pending_field_replacement || m_pending_spatial_orientation || m_field_checkpoint_loaded ||
        !state.get("funds_known", false) || !state.get("remaining_deployment_known", false) ||
        m_auto_deploy_positions.empty()) {
        return false;
    }
    if (state.get("remaining_deployment", 0) > 0 && m_policy.bench_occupied > 0) {
        // Let eligible cards deploy first. A failed fallback probe may leave
        // cards on the bench for the round, even after all deployment work ends.
        const bool bench_deployment_exhausted = !m_bench_recount_pending && m_deployment_targets.empty() &&
                                                m_auto_deploy_blocked_names.contains("*") &&
                                                std::ranges::none_of(m_policy.owned, [&](const auto& entry) {
                                                    return !m_auto_deploy_blocked_names.contains(entry.first) &&
                                                           spa::bench_operator_can_deploy(m_policy, entry.first);
                                                });
        if (!bench_deployment_exhausted) {
            return false;
        }
    }
    if (m_mode == "joint" && m_auto_run) {
        const auto remaining = m_joint_preparation_deadline.observe(
            round, std::nullopt, spa::PreparationDeadline::Clock::now());
        if (!spa::joint_equipment_assignment_fits(remaining)) {
            auto deferred = basic_info_with_what("SPAJointEquipmentAssignmentDeferred");
            deferred["details"] = json::object { { "round", round },
                                                 { "seconds_remaining", remaining.value_or(-1) },
                                                 { "new_transaction_issued", false } };
            callback(AsstMsg::SubTaskExtraInfo, deferred);
            return false;
        }
    }
    const bool solo_boss_finalization = m_mode != "joint" && m_spatial_boss_phase &&
                                        m_spatial_boss_phase_round == round &&
                                        (m_shopping_complete || state.get("funds", -1) == 0);
    m_persistent_equipment_preparation.begin_round(round);
    const auto shop_probes = m_full_bench_refresh_attempts.find(round);
    const bool solo_shop_follow_up = m_mode != "joint" &&
                                     (!m_spatial_boss_phase || m_spatial_boss_phase_round != round) &&
                                     shop_probes != m_full_bench_refresh_attempts.end() && shop_probes->second > 1;
    if (!m_persistent_equipment_preparation.within_attempt_budget(solo_boss_finalization, solo_shop_follow_up)) {
        return false;
    }
    auto [context, recipients] = equipment_assignment_inputs();
    std::vector<std::string> candidates;
    for (const auto& name : m_equipment_candidates) {
        if ((preferred.empty() || name == preferred) && m_persistent_equipment_preparation.may_try(name)) {
            candidates.push_back(name);
        }
    }
    const int remaining = state.get("remaining_deployment", -1);
    const bool field_known = !m_spatial_map_id.empty() &&
                             (!m_spatial_boss_phase || m_spatial_snapshot_round == round) && remaining >= 0 &&
                             remaining <= 8 && m_auto_deploy_positions.size() == static_cast<size_t>(8 - remaining) &&
                             std::ranges::all_of(m_auto_deploy_positions, [&](const auto& unit) {
                                 return m_verified_field_pose_points.contains(unit.second);
                             });
    if (field_known) {
        m_persistent_equipment_preparation.observe_field(m_spatial_map_id, m_auto_deploy_positions);
    }
    const spa::RejectedEquipmentPairs empty_rejections;
    auto assignment = spa::choose_equipment_assignment(
        context,
        candidates,
        recipients,
        field_known ? m_persistent_equipment_preparation.rejected_pairs() : empty_rejections);
    std::optional<spa::IdentityTagTarget> identity_tag_target;
    if (std::find(candidates.begin(), candidates.end(), "随身身份牌") != candidates.end() &&
        (m_mode != "joint" || state.get("preparation_seconds_remaining", 0) >= 25)) {
        identity_tag_target = spa::choose_identity_tag_target(
            m_policy.primary_pact,
            m_policy.support_pacts,
            m_policy.disabled_pacts,
            m_policy.observed_pact_layers,
            recipients,
            true);
        if (identity_tag_target) {
            assignment = { true, "随身身份牌", identity_tag_target->recipient, 42 };
        }
    }
    if (!assignment.found) {
        return false;
    }
    if (assignment.equipment == "精准狙击镜") {
        json::array compared;
        for (const auto& recipient : recipients) {
            if (recipient.attacks && recipient.max_range_distance >= 3) {
                compared.emplace_back(
                    json::object {
                        { "operator", recipient.name },
                        { "slots_used", recipient.equipped.size() },
                        { "carry", recipient.carry },
                        { "three_tile_reach", recipient.sniper_three_tile_reach },
                        { "qualifying_attack_weight", recipient.sniper_engagement_attack_weight },
                        { "marked_for_egir_consumption", recipient.marked_for_egir_consumption },
                    });
            }
        }
        auto planned = basic_info_with_what("SPASniperScopeAssignmentReviewed");
        planned["details"] = json::object { { "round", round },
                                            { "operator", assignment.recipient },
                                            { "score", assignment.score },
                                            { "recipients", std::move(compared) },
                                            { "equipped_verified", false } };
        callback(AsstMsg::SubTaskExtraInfo, planned);
    }
    const bool identity_tag = identity_tag_target.has_value();
    const int first_equipment_layers = !identity_tag && m_equipped_items.at(assignment.recipient).empty()
                                           ? context.first_equipment_layers
                                           : 0;
    const auto target = m_auto_deploy_positions.find(assignment.recipient)->second;
    json::array field;
    for (const auto& [name, point] : m_auto_deploy_positions) {
        field.emplace_back(
            json::object { { "name", name },
                           { "x", point.first },
                           { "y", point.second },
                           { "field_pose_verified", m_verified_field_pose_points.contains(point) } });
    }
    spa::SwapTaskPlugin equip(m_callback, m_inst, TaskType);
    equip.use_bench_identity_hints(m_inventory_operator_hints);
    equip.set_retry_times(0);
    equip.set_task_id(m_task_id);
    equip.set_task_ptr(this);
    const auto source_hint = equipment_source_hint(assignment.equipment);
    const json::object options { { "name", assignment.equipment },
                                 { "replaced", assignment.recipient },
                                 { "equip_only", true },
                                 { "find_equipment_source", true },
                                 { "preferred_equipment_x", source_hint.x },
                                 { "preferred_equipment_y", source_hint.y },
                                 { "fast_mode", true },
                                 { "target_equipment_known", true },
                                 { "target_elite", m_policy.owned.at(assignment.recipient).elite },
                                 { "expected_equipment", m_equipped_items.at(assignment.recipient) },
                                 { "identity_tag_pact", identity_tag ? identity_tag_target->pact : std::string() },
                                 { "target_x", target.first },
                                 { "target_y", target.second },
                                 { "drag_target_x", target.first },
                                 { "drag_target_y", target.second },
                                 { "placement_units", field },
                                 { "round", round },
                                 { "funds", state.get("funds", -1) },
                                 { "remaining_deployment", state.get("remaining_deployment", -1) } };
    const bool configured = equip.configure(options);
    if (configured && field_known && m_spatial_snapshot_round == round &&
        m_growth_population_poses == m_auto_deploy_positions) {
        equip.set_registered_grid_context(m_spatial_grid_reference, m_spatial_grid_projection, m_spatial_map_id);
    }
    const auto transaction_started = std::chrono::steady_clock::now();
    const bool verified = configured && equip.run();
    const auto transaction_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - transaction_started)
            .count();
    const bool contact_attempted = equip.equipment_committed() || equip.equipment_contact_attempted();
    const bool recipient_rejected = field_known && !identity_tag && !verified && !contact_attempted &&
                                    equip.equipment_stage() == "held_target";
    const bool additional_purchased_item_pending = m_persistent_equipment_preparation.record_assignment(
        assignment.equipment,
        verified,
        contact_attempted,
        solo_boss_finalization,
        recipient_rejected ? std::optional<std::string_view>(assignment.recipient) : std::nullopt);
    if (const auto source = equip.equipment_source()) {
        // A priority hint only: every later use still checks the live name.
        m_equipment_source_hints[assignment.equipment] = *source;
    }
    if (verified) {
        if (!identity_tag) {
            m_equipped_items.at(assignment.recipient).push_back(assignment.equipment);
        }
        release_equipment_capacity_lock(round, state.get("funds", -1), assignment.equipment);
        if (!additional_purchased_item_pending) {
            m_equipment_candidates.erase(assignment.equipment);
        }
        m_equipment_source_hints.erase(assignment.equipment);
        m_equipment_inventory_dirty = true;
    }
    else if (identity_tag && equip.equipment_contact_attempted()) {
        // Reinspect the actual source on another preparation after an
        // unconfirmed effect. Retain the last known persistent equipment.
        m_equipment_candidates.erase(assignment.equipment);
        m_equipment_inventory_dirty = true;
    }
    else if (contact_attempted || equip.equipment_slots_mismatch()) {
        m_equipped_items.erase(assignment.recipient);
        if (contact_attempted) {
            m_equipment_candidates.erase(assignment.equipment);
            m_equipment_inventory_dirty = true;
        }
    }
    auto receipt =
        basic_info_with_what(verified ? "SPAAutomationEquipmentReconciled" : "SPAEquipmentAssignmentDeferred");
    receipt["details"] =
        json::object { { "run_id", m_run_id },
                       { "round", round },
                       { "equipment", assignment.equipment },
                       { "operator", assignment.recipient },
                       { "identity_tag_pact", identity_tag ? identity_tag_target->pact : std::string() },
                       { "score", assignment.score },
                       { "input_committed", equip.equipment_committed() },
                       { "verification_stage", equip.equipment_stage() },
                       { "transaction_ms", configured ? transaction_ms : -1 },
                       { "recipient_rejected_on_observed_field", recipient_rejected },
                       { "contact_release_attempted", contact_attempted },
                       { "first_equipment_layers_if_equipped", first_equipment_layers },
                       { "equipped_verified", verified && !identity_tag },
                       { "consumable_effect_verified", verified && identity_tag },
                       { "solo_boss_finalization", solo_boss_finalization },
                       { "additional_purchased_item_pending", additional_purchased_item_pending },
                       { "equipment_candidates", equipment_candidates_snapshot() },
                       { "equipment_slots", equipment_slots_snapshot() },
                       { "roster", roster_snapshot() },
                       { "inventory_complete", false } };
    receipt["details"]["redeployment_growth_candidate"] =
        std::any_of(recipients.begin(), recipients.end(), [&](const auto& target) {
            return target.name == assignment.recipient && target.deliberate_redeploy;
        });
    receipt["details"]["redeployment_cycle_verified"] = false;
    callback(AsstMsg::SubTaskExtraInfo, receipt);
    return true;
}

void asst::StrongholdProtocolTask::observe_delayed_cash_equipment(const json::value& state)
{
    if (!m_pending_delayed_cash_equipment || state.get("page", std::string()) != "preparation" ||
        !state.get("round_known", false) || !state.get("funds_known", false)) {
        return;
    }
    const auto& pending = *m_pending_delayed_cash_equipment;
    const int source_round = pending.get("source_round", -1);
    const int round = state.get("round", -1);
    if (round <= source_round || round > 20 || state.get("contradictory", true)) {
        return;
    }
    const int earlier_observation = pending.get("funds_observed_round", -1);
    const bool recorded = earlier_observation > source_round && earlier_observation <= round;
    const auto equipment = pending.get("equipment", std::string());
    // The wallet combines base income, strategy effects and other gifts.
    // Observing it alone does not isolate this item's credited amount.
    auto receipt = basic_info_with_what("SPADelayedCashFundsObserved");
    json::object details { { "run_id", m_run_id },
                           { "round", round },
                           { "source_round", source_round },
                           { "equipment", equipment },
                           { "funds", recorded ? pending.get("observed_funds", -1) : state.get("funds", -1) },
                           { "funds_observed_round", recorded ? earlier_observation : round },
                           { "next_round_credit_quote", pending.get("next_round_credit_quote", 0) },
                           { "consumption_verified", pending.get("consumption_verified", false) },
                           { "next_round_credit_verified", false },
                           { "income_attribution_known", false },
                           { "recurring_income_effect", spa::is_recurring_cash_equipment(equipment) },
                           { "expected_next_round_observed",
                             (recorded ? earlier_observation : round) == source_round + 1 },
                           { "delayed_cash_attempted_round", source_round },
                           { "roster", roster_snapshot() } };
    // The previous contact has no further observation window. Record its
    // unresolved attribution and release the lock for a fresh verified item.
    details["equipment_replay_allowed"] = false;
    details["delayed_cash_equipment_pending"] = nullptr;
    m_pending_delayed_cash_equipment.reset();
    receipt["details"] = std::move(details);
    callback(AsstMsg::SubTaskExtraInfo, receipt);
}

bool asst::StrongholdProtocolTask::handle_delayed_cash_equipment(const json::value& state)
{
    const int round = state.get("round", -1);
    const std::string equipment = m_equipment_candidates.contains("精打细算玩偶") ? "精打细算玩偶" : "见钱眼开玩偶";
    if (!m_policy.dynamic_decision_mode || m_decision_only || state.get("page", std::string()) != "preparation" ||
        !state.get("round_known", false) || !state.get("funds_known", false) ||
        !state.get("remaining_deployment_known", false) || round < 1 || m_expected_boss_round <= round ||
        state.get("preparation_boss_bar_visible", false) ||
        (m_spatial_boss_phase && m_spatial_boss_phase_round == round) || !m_equipment_candidates.contains(equipment) ||
        m_pending_delayed_cash_equipment || m_delayed_cash_equipment_attempted_rounds.contains(round) ||
        m_auto_deploy_positions.empty() || m_pending_spatial_orientation || m_pending_field_replacement ||
        m_field_checkpoint_loaded) {
        return false;
    }
    const auto recipients = equipment_assignment_inputs().second;
    auto recipient = std::ranges::find_if(recipients, [&](const auto& target) {
        return target.name != m_delayed_cash_rejected_recipient && spa::has_equipment_slot(target);
    });
    if (recipient == recipients.end()) {
        recipient = std::ranges::find_if(recipients, spa::has_equipment_slot);
    }
    if (recipient == recipients.end()) {
        return false;
    }
    m_delayed_cash_equipment_attempted_rounds.insert(round);
    m_pending_delayed_cash_equipment = json::object {
        { "equipment", equipment },           { "operator", recipient->name }, { "source_round", round },
        { "next_round_credit_quote", 0 },     { "input_committed", false },    { "consumption_verified", false },
        { "equipment_replay_allowed", false }
    };
    auto receipt = basic_info_with_what("SPADelayedCashEquipmentPending");
    receipt["details"] = json::object { { "run_id", m_run_id },
                                        { "round", round },
                                        { "equipment", equipment },
                                        { "recurring_income_effect", spa::is_recurring_cash_equipment(equipment) },
                                        { "operator", recipient->name },
                                        { "delayed_cash_attempted_round", round },
                                        { "delayed_cash_equipment_pending", *m_pending_delayed_cash_equipment },
                                        { "next_round_credit_verified", false },
                                        { "equipment_replay_allowed", false },
                                        { "equipment_candidates", equipment_candidates_snapshot() },
                                        { "equipment_slots", equipment_slots_snapshot() },
                                        { "roster", roster_snapshot() },
                                        { "field_positions", field_position_snapshot() } };
    // Persist an intent before any contact, including a lost release reply.
    callback(AsstMsg::SubTaskExtraInfo, receipt);
    const auto target = m_auto_deploy_positions.find(recipient->name)->second;
    spa::SwapTaskPlugin use(m_callback, m_inst, TaskType);
    use.set_retry_times(0);
    use.set_task_id(m_task_id);
    use.set_task_ptr(this);
    const auto source_hint = equipment_source_hint(equipment);
    const json::object options { { "name", equipment },
                                 { "replaced", recipient->name },
                                 { "equip_only", true },
                                 { "find_equipment_source", true },
                                 { "fast_mode", true },
                                 { "preferred_equipment_x", source_hint.x },
                                 { "preferred_equipment_y", source_hint.y },
                                 { "target_equipment_known", true },
                                 { "target_elite", recipient->elite },
                                 { "expected_equipment", recipient->equipped },
                                 { "target_x", target.first },
                                 { "target_y", target.second },
                                 { "drag_target_x", target.first },
                                 { "drag_target_y", target.second },
                                 { "placement_units", field_position_snapshot() },
                                 { "round", round },
                                 { "funds", state.get("funds", -1) },
                                 { "remaining_deployment", state.get("remaining_deployment", -1) } };
    const bool consumed = use.configure(options) && use.run();
    const bool contacted = use.equipment_contact_attempted() || use.equipment_committed();
    if (contacted) {
        m_delayed_cash_rejected_recipient.clear();
        auto& pending = *m_pending_delayed_cash_equipment;
        pending["next_round_credit_quote"] = use.equipment_next_round_credit_quote();
        pending["input_committed"] = use.equipment_committed();
        pending["contact_release_attempted"] = use.equipment_contact_attempted();
        pending["consumption_verified"] = consumed && use.equipment_consumption_verified();
        if (consumed && use.equipment_consumption_verified()) {
            release_equipment_capacity_lock(round, state.get("funds", -1), equipment);
        }
        m_equipment_candidates.erase(equipment);
        m_equipment_inventory_dirty = true;
    }
    else {
        if (use.equipment_stage() == "held_target") {
            m_delayed_cash_rejected_recipient = recipient->name;
        }
        m_pending_delayed_cash_equipment.reset();
    }
    auto& details = receipt["details"];
    details["input_committed"] = use.equipment_committed();
    details["contact_release_attempted"] = use.equipment_contact_attempted();
    details["consumption_verified"] = consumed && use.equipment_consumption_verified();
    details["next_round_credit_quote"] = use.equipment_next_round_credit_quote();
    details["verification_stage"] = use.equipment_stage();
    details["delayed_cash_equipment_pending"] =
        m_pending_delayed_cash_equipment ? json::value(*m_pending_delayed_cash_equipment) : json::value(nullptr);
    details["equipment_candidates"] = equipment_candidates_snapshot();
    callback(AsstMsg::SubTaskExtraInfo, receipt);
    return true;
}

bool asst::StrongholdProtocolTask::reconcile_pending_cash_equipment(const json::value& state)
{
    const int round = state.get("round", -1);
    if (m_pending_cash_equipment) {
        auto& pending = *m_pending_cash_equipment;
        const auto equipment = pending.get("equipment", std::string("盟约之币"));
        const auto decision = spa::pending_cash_observation(pending, state, need_exit());
        if (decision == spa::CashReconciliation::AlreadyClosed) {
            // An incomplete restored record may not identify its old round.
            // Wait until a later round than this first local observation.
            if (!pending.contains("closed_observation_round") && state.get("round_known", false) && round >= 1 &&
                round <= 20) {
                pending["closed_observation_round"] = round;
            }
            return false;
        }
        if (decision != spa::CashReconciliation::Verified) {
            // Allow one more observation before any other transaction, not
            // another equipment contact. After that, keep the unknown guard;
            // a later shopping balance cannot resolve this old contact.
            const int checks = pending.find<int>("wallet_observations").value_or(0);
            const bool observe_again = decision == spa::CashReconciliation::ObserveAgain;
            pending["wallet_observations"] = checks + 1;
            pending["observation_checked"] = !observe_again;
            auto receipt = basic_info_with_what("SPACashEquipmentDeferred");
            receipt["details"] = json::object { { "run_id", m_run_id },
                                                { "round", round },
                                                { "equipment", equipment },
                                                { "effect_verified", false },
                                                { "verification_stage", "post_contact_unverified" },
                                                { "cash_equipment_pending", pending },
                                                { "roster", roster_snapshot() } };
            callback(AsstMsg::SubTaskExtraInfo, receipt);
            return observe_again;
        }
        auto receipt = basic_info_with_what("SPAAutomationEquipmentReconciled");
        receipt["details"] = json::object { { "run_id", m_run_id },
                                            { "round", round },
                                            { "equipment", equipment },
                                            { "operator", pending.get("operator", std::string()) },
                                            { "funds", state.get("funds", -1) },
                                            { "effect_verified", true },
                                            { "cash_effect_verified", true },
                                            { "contact_release_attempted", true },
                                            { "source_and_target_verified", true },
                                            { "inventory_removal_observed",
                                              pending.find<bool>("inventory_removal_observed").value_or(false) },
                                            { "reconciliation_only", true },
                                            { "cash_equipment_pending", nullptr },
                                            { "roster", roster_snapshot() } };
        if (pending.find<bool>("inventory_removal_observed").value_or(false)) {
            release_equipment_capacity_lock(round, state.get("funds", -1), equipment);
        }
        m_pending_cash_equipment.reset();
        m_equipment_candidates.erase(equipment);
        receipt["details"]["equipment_candidates"] = equipment_candidates_snapshot();
        m_equipment_inventory_dirty = true;
        m_shopping_complete = false;
        m_spending_reviewed = false;
        m_spending_reason.clear();
        callback(AsstMsg::SubTaskExtraInfo, receipt);
        return true;
    }
    return false;
}

bool asst::StrongholdProtocolTask::handle_cash_equipment(
    const json::value& state,
    bool boss_preparation,
    int funding_deficit)
{
    // Pending contacts are reconciled before every other preparation action.
    // Never attribute a later sale/shop balance to an old equipment contact.
    const int round = state.get("round", -1);
    const bool coin = (boss_preparation || funding_deficit > 0) && funding_deficit <= 2 &&
                      m_equipment_candidates.contains("盟约之币") && !m_cash_equipment_attempted_rounds.contains(round);
    const bool passbook = !coin && (boss_preparation || funding_deficit > 0) &&
                          m_equipment_candidates.contains("定期存折") && !m_passbook_attempted_rounds.contains(round);
    if (!m_policy.dynamic_decision_mode || m_decision_only || !(coin || passbook) || round < 1 || round > 20 ||
        m_pending_field_replacement || !state.get("funds_known", false) ||
        !state.get("remaining_deployment_known", false) || m_auto_deploy_positions.empty()) {
        return false;
    }
    const std::string equipment = coin ? "盟约之币" : "定期存折";
    auto& attempted_rounds = coin ? m_cash_equipment_attempted_rounds : m_passbook_attempted_rounds;
    const char* attempt_key = coin ? "cash_equipment_attempted_round" : "passbook_attempted_round";
    const int source_verified_round = coin ? m_cash_equipment_source_verified_round : m_passbook_source_verified_round;
    if (m_pending_cash_equipment && !spa::cash_new_source_allowed(
                                        *m_pending_cash_equipment,
                                        round,
                                        source_verified_round,
                                        attempted_rounds.contains(round))) {
        return false;
    }
    const auto recipients = equipment_assignment_inputs().second;
    const auto has_free_slot = [](const spa::EquipmentRecipient& target) {
        return target.slots_known &&
               target.equipped.size() < static_cast<size_t>(spa::equipment_capacity(target.name, target.elite));
    };
    auto recipient = std::find_if(recipients.begin(), recipients.end(), has_free_slot);
    if (recipient == recipients.end()) {
        return false;
    }
    attempted_rounds.insert(round);
    spa::SwapTaskPlugin use(m_callback, m_inst, TaskType);
    use.set_retry_times(0);
    use.set_task_id(m_task_id);
    use.set_task_ptr(this);
    json::array field;
    for (const auto& [name, point] : m_auto_deploy_positions) {
        field.emplace_back(
            json::object { { "name", name },
                           { "x", point.first },
                           { "y", point.second },
                           { "field_pose_verified", m_verified_field_pose_points.contains(point) } });
    }
    const auto closed_contact = m_pending_cash_equipment;
    int attempts = 1;
    const auto execute = [&](const spa::EquipmentRecipient& selected) {
        const auto& point = m_auto_deploy_positions.find(selected.name)->second;
        const json::object options { { "name", equipment },
                                     { "minimum_cash_credit", std::max(1, funding_deficit) },
                                     { "search_relocated_cash_source",
                                       boss_preparation && m_mode == "independent" && attempts == 1 },
                                     { "replaced", selected.name },
                                     { "target_equipment_known", true },
                                     { "target_elite", selected.elite },
                                     { "expected_equipment", selected.equipped },
                                     { "equip_only", true },
                                     { "find_equipment_source", true },
                                     { "fast_mode", true },
                                     { "target_x", point.first },
                                     { "target_y", point.second },
                                     { "drag_target_x", point.first },
                                     { "drag_target_y", point.second },
                                     { "placement_units", field },
                                     { "round", round },
                                     { "funds", state.get("funds", -1) },
                                     { "remaining_deployment", state.get("remaining_deployment", -1) } };
        // Persist an unknown contact before execution, so a host interruption
        // between release and its receipt cannot silently clear the replay guard.
        m_pending_cash_equipment = json::object { { "equipment", equipment },
                                                  { "operator", selected.name },
                                                  { "source_round", round },
                                                  { "funds_before", state.get("funds", -1) },
                                                  { "cash_gain_quote", 0 },
                                                  { "contact_status_known", false },
                                                  { "contact_release_attempted", false },
                                                  { "source_and_target_verified", false },
                                                  { "inventory_removal_observed", false } };
        auto pending_receipt = basic_info_with_what("SPACashEquipmentDeferred");
        pending_receipt["details"] =
            json::object { { "run_id", m_run_id },
                           { "round", round },
                           { "equipment", equipment },
                           { "effect_verified", false },
                           { "verification_stage", "execution_pending" },
                           { attempt_key, round },
                           { "cash_equipment_closed_contact",
                             closed_contact ? json::value(*closed_contact) : json::value(nullptr) },
                           { "closed_contact_effect_verified", false },
                           { "cash_equipment_source_verified_round", m_cash_equipment_source_verified_round },
                           { "cash_equipment_pending", *m_pending_cash_equipment },
                           { "roster", roster_snapshot() } };
        callback(AsstMsg::SubTaskExtraInfo, pending_receipt);
        return use.configure(options) && use.run();
    };
    bool verified = execute(*recipient);
    const auto alternative = std::find_if(std::next(recipient), recipients.end(), has_free_slot);
    // held_target can fail before a drop. Only a confirmed cancellation
    // outside all targets permits switching to a different recipient.
    const bool retry_recipient = boss_preparation && m_mode != "joint" && alternative != recipients.end() &&
                                 spa::cash_recipient_retry_allowed(
                                     use.cash_input_chain_verified(),
                                     use.equipment_contact_attempted(),
                                     use.equipment_committed(),
                                     use.equipment_stage());
    const bool retry_source = spa::cash_source_retry_allowed(
        attempts,
        use.equipment_contact_attempted(),
        use.equipment_committed(),
        use.equipment_stage());
    if (!verified && !need_exit() && (retry_source || retry_recipient)) {
        const auto previous_recipient = recipient;
        if (retry_recipient) {
            recipient = alternative;
        }
        auto retry =
            basic_info_with_what(retry_recipient ? "SPACashEquipmentRecipientRetry" : "SPACashEquipmentSourceRetry");
        retry["details"] = json::object { { "round", round },
                                          { "verification_stage", use.equipment_stage() },
                                          { "contact_release_attempted", false },
                                          { "previous_operator", previous_recipient->name },
                                          { "operator", recipient->name },
                                          { "next_attempt", 2 } };
        callback(AsstMsg::SubTaskExtraInfo, retry);
        // A new pending receipt records this recipient before any input.
        // The executor rechecks the round, wallet, roles and source.
        ++attempts;
        verified = execute(*recipient);
    }
    const bool contact_attempted = use.equipment_contact_attempted() || use.equipment_committed();
    if (!verified && contact_attempted) {
        (*m_pending_cash_equipment)["contact_status_known"] = true;
        (*m_pending_cash_equipment)["contact_release_attempted"] = true;
        (*m_pending_cash_equipment)["input_committed"] = use.equipment_committed();
        (*m_pending_cash_equipment)["source_and_target_verified"] = use.cash_input_chain_verified();
        (*m_pending_cash_equipment)["inventory_removal_observed"] = use.equipment_consumption_verified();
        (*m_pending_cash_equipment)["cash_gain_quote"] = use.equipment_cash_credit();
    }
    else {
        m_pending_cash_equipment = verified ? std::nullopt : closed_contact;
    }
    if (verified || contact_attempted) {
        // A candidate hint is not a physical inventory count. In particular,
        // same-name equipment may have merged into one advanced item.
        m_equipment_candidates.erase(equipment);
        if (coin) {
            m_cash_equipment_acquired_round = -1;
        }
        m_equipment_inventory_dirty = true;
    }
    if (verified) {
        if (use.equipment_consumption_verified()) {
            release_equipment_capacity_lock(round, state.get("funds", 0) + use.equipment_cash_credit(), equipment);
        }
        m_shopping_complete = false;
        m_spending_reviewed = false;
        m_spending_reason.clear();
    }
    auto receipt = basic_info_with_what(verified ? "SPAAutomationEquipmentReconciled" : "SPACashEquipmentDeferred");
    receipt["details"] =
        json::object { { "run_id", m_run_id },
                       { "round", round },
                       { "equipment", equipment },
                       { "operator", recipient->name },
                       { "input_committed", use.equipment_committed() },
                       { "contact_release_attempted", contact_attempted },
                       { "source_and_target_verified", use.cash_input_chain_verified() },
                       { "inventory_removal_observed", use.equipment_consumption_verified() },
                       { "cash_effect_verified", verified },
                       { "attempts", attempts },
                       { attempt_key, round },
                       { "cash_equipment_pending",
                         m_pending_cash_equipment ? json::value(*m_pending_cash_equipment) : json::value(nullptr) },
                       { "verification_stage", use.equipment_stage() },
                       { "effect_verified", verified },
                       { "inventory_complete", false },
                       { "equipment_candidates", equipment_candidates_snapshot() },
                       { "cash_equipment_acquired_round", m_cash_equipment_acquired_round },
                       { "roster", roster_snapshot() } };
    if (verified) {
        receipt["details"]["funds"] = state.get("funds", 0) + use.equipment_cash_credit();
    }
    callback(AsstMsg::SubTaskExtraInfo, receipt);
    return true;
}
