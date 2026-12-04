#include "RoguelikeStageEncounterTaskPlugin.h"

#include <algorithm>

#include "BlackFlow/BlackFlowExpeditionGrowth.h"
#include "BlackFlow/BlackFlowExpeditionPolicy.h"
#include "BlackFlow/BlackFlowRecruitmentDuty.h"
#include "BlackFlow/BlackFlowSession.h"
#include "BlackFlow/BlackFlowTemporaryRecruitmentOpportunity.h"
#include "Config/Roguelike/BlackFlow/BlackFlowAccountProfile.h"
#include "Config/Roguelike/RoguelikeRecruitConfig.h"
#include "Controller/Controller.h"
#include "RoguelikeRecruitTaskPlugin.h"
#include "Task/ProcessTask.h"
#include "Utils/WorkingDir.hpp"
#include "Vision/Roguelike/BlackFlow/BlackFlowExpeditionSelector.h"

asst::blackflow::ExpeditionDecision
    asst::RoguelikeStageEncounterTaskPlugin::assess_blackflow_expedition(bool promotion_option_verified)
{
    using namespace blackflow;
    const auto& status = m_config->status();
    const auto& account = m_config->account_profile();
    const auto recruit = m_task_ptr ? m_task_ptr->find_plugin<RoguelikeRecruitTaskPlugin>() : nullptr;
    const auto temporary_contract = load_temporary_training_contract();
    BlackFlowRecruitmentDutyCatalog catalog;
    catalog.load(
        ResDir.get() / utils::path("roguelike/BlackFlow/recruitment_duties.json"),
        ResDir.get() / utils::path("roguelike/BlackFlow/operator_training.json"),
        ResDir.get() / utils::path("battle_data.json"));
    const auto in_group = [&](const std::string& name, const std::vector<std::string>& groups) {
        const auto ids = RoguelikeRecruit.get_group_ids_of_oper(m_config->get_theme(), name);
        return std::ranges::any_of(groups, [&](const auto& group) {
            const int id = RoguelikeRecruit.get_group_id_from_name(m_config->get_theme(), group);
            return id >= 0 && std::ranges::find(ids, id) != ids.end();
        });
    };
    ExpeditionContext context {
        .floor = m_blackflow_session ? m_blackflow_session->current_floor() : std::nullopt,
        .promotion_option_verified = promotion_option_verified,
        // This adapter is for the known E1 promotion option in regular action.
        // It never promises an avoid-battles route or a returned phase receipt.
        .return_next_floor_verified = m_config->get_mode() == RoguelikeMode::Exp,
    };
    expedition_growth::EarlyGrowthEvidence growth_evidence {
        .floor = context.floor,
        .regular_action = m_config->get_mode() == RoguelikeMode::Exp,
    };
    bool current_healer_present = false;
    bool known_forced_damage = false;
    if (m_blackflow_session) {
        const auto facts = m_blackflow_session->facts();
        const auto known_value = facts.find("floor.buff_identity_known");
        const auto effect_value = facts.find("floor.buff_effect");
        const bool* known = known_value ? std::get_if<bool>(known_value) : nullptr;
        const auto* effect = effect_value ? std::get_if<std::string>(effect_value) : nullptr;
        known_forced_damage = expedition_growth::known_allied_forced_damage(
            known != nullptr && *known,
            effect != nullptr ? *effect : std::string {});
        growth_evidence.known_sustain_dependency = known_forced_damage;
    }
    std::vector<ExpeditionCandidate> candidates;
    std::vector<std::string> names;
    for (const auto& [name, oper] : status.opers) {
        names.emplace_back(name);
    }
    std::ranges::sort(names);
    for (const auto& name : names) {
        const auto& oper = status.opers.at(name);
        const auto origin = recruit ? recruit->current_run_temporary(name) : std::nullopt;
        ExpeditionCandidate candidate {
            .id = name,
            .roster = { .fresh = !status.run_id.empty(),
                        .recruited = true,
                        .available = true,
                        .phase = oper.elite >= 0 ? std::optional<int>(oper.elite) : std::nullopt,
                        .temporary = origin },
        };
        candidate.temporary_e2_verified = origin == true && temporary_e2_progression_supported(temporary_contract);
        if (account) {
            const auto unlocked = account->find_operator(name);
            if (unlocked && unlocked->get().strength_verified) {
                candidate.account_phase = unlocked->get().elite;
                candidate.account_phase_verified = true;
            }
        }
        const auto& policy = RoguelikeRecruit.get_oper_info(m_config->get_theme(), name);
        candidate.promote_priority = policy.promote_priority;
        if (policy.account_module) {
            const auto& requirement = *policy.account_module;
            const bool ready =
                account && account->module_default_available(name, requirement.module_id, requirement.minimum_level);
            candidate.promote_priority = requirement.adjust_priority(*candidate.promote_priority, true, ready);
        }
        if (policy.skill > 0 &&
            RoguelikeTraining.skill_availability(name, policy.skill, oper.elite, oper.level) ==
                SkillAvailability::Locked &&
            RoguelikeTraining.skill_availability(name, policy.skill, 2, 1) == SkillAvailability::Available) {
            candidate.e2_skill_unlock_priority = 1;
        }
        const bool trained = oper.level > 0 && is_recruitment_strength_sufficient(oper.elite, oper.level);
        const auto body = catalog.body(name, oper.elite, oper.level);
        const int current_skill = RoguelikeTraining.skill_availability(name, policy.skill, oper.elite, oper.level) ==
                                          SkillAvailability::Available
                                      ? policy.skill
                                      : policy.alternate_skill;
        const auto conditional_heal = catalog.healing_presence(name, oper.elite, oper.level, current_skill);
        candidate.duties = {
            .fresh = catalog.valid() && trained,
            .output = in_group(name, { "高台输出", "近卫", "领主", "地面远程" }),
            .healing = body[1].lower > 0 || conditional_heal.lower > 0,
            .persistent_blocking = body[0].lower > 0,
        };
        current_healer_present = current_healer_present || (candidate.duties.fresh && candidate.duties.healing == true);
        growth_evidence.retained_persistent_blocker =
            growth_evidence.retained_persistent_blocker ||
            (candidate.duties.fresh && candidate.duties.persistent_blocking == true);
        const auto& preparation = oper.preparation;
        const int actual_skill = preparation.selected_skill;
        const auto actual_rank = current_roster_preparation_rank(name, oper, actual_skill);
        const bool actual_skill_verified =
            preparation.selection_sequence > 0 && preparation.training_sequence > 0 && actual_rank.has_value() &&
            RoguelikeTraining.skill_availability(name, actual_skill, oper.elite, oper.level) ==
                SkillAvailability::Available;
        if (name == m_config->get_core_char()) {
            growth_evidence.retained_primary_output = candidate.duties.output == true;
            growth_evidence.retained_primary_training = catalog.valid() && trained && !status.run_id.empty();
            growth_evidence.retained_primary_actual_skill = actual_skill_verified;
        }
        if (catalog.valid() && actual_skill_verified) {
            const auto row = catalog.skill(RoguelikeTraining.unique_identity(name), actual_skill, *actual_rank);
            const auto model = row.find<json::object>("conditional_primary");
            // Positive source-conditioned sustain dependency only. An absent
            // model is unassessed, never a no-healing survival certificate.
            if (model && json::value(*model).get("requires_sustain_coverage", false)) {
                growth_evidence.known_sustain_dependency = true;
            }
        }
        // Keep the selected opening core while no separate, verified battle
        // assessment authorizes its absence. This is not a DPS comparison.
        candidate.must_retain_until_return = name == m_config->get_core_char();
        candidates.emplace_back(std::move(candidate));
    }
    const bool early_healing_growth = expedition_growth::early_healing_growth_allowed(growth_evidence);
    // Preserve a healing capability that exists now. A known hazard does not
    // turn an already missing capability into a blanket ban on all growth.
    // A stronger caller requirement must remain stronger if one is provided.
    if (current_healer_present && !early_healing_growth) {
        context.minimum_remaining.healing = std::max(context.minimum_remaining.healing, 1);
    }
    auto decision = choose_expedition_candidate(context, candidates);
    json::array assessments;
    for (std::size_t index = 0; index < candidates.size(); ++index) {
        const auto& candidate = candidates[index];
        json::object row {
            { "name", candidate.id },
            { "current_run_elite", candidate.roster.phase.value_or(-1) },
            { "ordinary_origin_verified", candidate.roster.temporary == false },
            { "account_e2_verified", candidate.account_phase_verified && candidate.account_phase == 2 },
            { "opening_core_retained", candidate.must_retain_until_return },
        };
        if (index < decision.assessments.size()) {
            row["reason"] = decision.assessments[index].reason;
            row["dispatch_allowed"] = decision.assessments[index].dispatch_allowed;
        }
        assessments.emplace_back(std::move(row));
    }
    auto receipt = basic_info_with_what("BlackFlowExpeditionDecision");
    receipt["details"] = json::object {
        { "action", decision.action == ExpeditionAction::TrainForPromotion ? "train_for_promotion" : "rest_two_hope" },
        { "candidate", decision.candidate_id.value_or("") },
        { "reason", decision.reason },
        { "floor", context.floor ? json::value(*context.floor) : json::value(nullptr) },
        { "minimum_remaining_healing", context.minimum_remaining.healing },
        { "early_healing_growth_tradeoff", early_healing_growth },
        { "retained_opening_primary_output", growth_evidence.retained_primary_output },
        { "retained_opening_primary_training", growth_evidence.retained_primary_training },
        { "retained_opening_primary_actual_skill", growth_evidence.retained_primary_actual_skill },
        { "retained_persistent_blocker", growth_evidence.retained_persistent_blocker },
        { "known_forced_damage_detected", known_forced_damage },
        { "known_sustain_dependency_detected", growth_evidence.known_sustain_dependency },
        { "weather_and_future_combat_survival", "unassessed_not_proven_safe" },
        { "roster_source", "confirmed_current_run_recruitment_and_preparation" },
        { "account_ownership_used_as_recruitment", false },
        { "dispatch_confirmed", false },
        { "return_phase_confirmed", false },
        { "candidates", assessments },
    };
    callback(AsstMsg::SubTaskExtraInfo, receipt);
    return decision;
}

void asst::RoguelikeStageEncounterTaskPlugin::reset_in_run_variables()
{
    if (auto process = dynamic_cast<ProcessTask*>(m_task_ptr)) {
        process->remove_override_next("BlackFlow@Roguelike@ExpeditionSelect");
    }
    m_expedition_returns.clear();
    m_expedition_candidate.clear();
    m_expedition_run.clear();
    m_expedition_ui_pending = false;
    m_expedition_restore_next = false;
    m_expedition_force_rest = false;
}

bool asst::RoguelikeStageEncounterTaskPlugin::select_blackflow_expedition_member()
{
    using namespace blackflow;
    auto& status = m_config->status();
    const auto current = status.opers.find(m_expedition_candidate);
    const auto floor = m_blackflow_session ? m_blackflow_session->current_floor() : std::nullopt;
    if (m_expedition_candidate.empty() || m_expedition_run != status.run_id || current == status.opers.end() ||
        current->second.elite != 1 || !floor) {
        m_task_ptr->set_enable(false);
        return false;
    }
    const auto before = current->second;
    std::vector<std::string> members;
    for (const auto& [name, oper] : status.opers) {
        members.emplace_back(name);
    }
    const auto report = [&](const std::string& result, bool input, bool confirmed) {
        auto receipt = basic_info_with_what("BlackFlowExpeditionDispatch");
        receipt["details"] = json::object {
            { "name", m_expedition_candidate },
            { "floor", *floor },
            { "result", result },
            { "confirmation_input", input },
            { "departure_confirmed", confirmed },
            { "return_phase_confirmed", false },
        };
        callback(AsstMsg::SubTaskExtraInfo, receipt);
    };
    cv::Mat image;
    const auto read_selector = [&] {
        image = ctrler()->get_image();
        auto observation = observe_expedition_selector(image, members);
        for (int retry = 0; !observation.selector_verified && retry < 2 && !need_exit(); ++retry) {
            if (!sleep(350)) {
                break;
            }
            image = ctrler()->get_image();
            observation = observe_expedition_selector(image, members);
        }
        return observation;
    };
    auto observed = read_selector();
    const auto cancel_to_rest = [&] {
        if (need_exit() || !observed.selector_verified || !observed.back) {
            report("selector_or_back_unverified", false, false);
            m_task_ptr->set_enable(false);
            return false;
        }
        if (!ctrler()->click(*observed.back)) {
            report("back_input_unaccepted", false, false);
            m_task_ptr->set_enable(false);
            return false;
        }
        m_expedition_force_rest = true;
        auto process = dynamic_cast<ProcessTask*>(m_task_ptr);
        if (!process || !process->override_next(
                            "BlackFlow@Roguelike@ExpeditionSelect",
                            { "BlackFlow@Roguelike@ExpeditionReturnEventReady" })) {
            m_task_ptr->set_enable(false);
            return false;
        }
        m_expedition_restore_next = true;
        report("selection_unverified_return_to_rest", false, false);
        m_expedition_candidate.clear();
        m_expedition_run.clear();
        return true;
    };
    if (!observed.selector_verified) {
        return cancel_to_rest();
    }
    const auto sites = observed.portrait_sites;
    for (const auto& site : sites) {
        if (observed.selected_name == m_expedition_candidate) {
            break;
        }
        if (need_exit() || !observed.selector_verified) {
            return cancel_to_rest();
        }
        if (!ctrler()->click(site.center_zoom(0.5))) {
            report("portrait_input_unaccepted", false, false);
            return cancel_to_rest();
        }
        if (!sleep(250)) {
            return false;
        }
        observed = read_selector();
    }
    // A new capture binds the exact footer name and enabled confirmation in
    // the same frame. A preview click or remembered portrait is not authority.
    observed = read_selector();
    if (!observed.selector_verified || observed.selected_name != m_expedition_candidate || !observed.confirm ||
        need_exit()) {
        return cancel_to_rest();
    }
    save_img(image, "expedition_selected");
    const bool accepted = ctrler()->click(*observed.confirm);
    report(accepted ? "confirmation_sent" : "confirmation_input_unaccepted", true, false);
    for (int attempt = 0; attempt < 6 && !need_exit(); ++attempt) {
        if (!sleep(350)) {
            return false;
        }
        image = ctrler()->get_image();
        observed = observe_expedition_selector(image, members);
        if (!observed.departure_verified) {
            continue;
        }
        save_img(image, "expedition_departure");
        m_expedition_returns.push_back({ status.run_id, m_expedition_candidate, *floor, status.decision_seq, before });
        status.opers.erase(m_expedition_candidate);
        report("companion_departure_receipt_verified", true, true);
        m_expedition_candidate.clear();
        m_expedition_run.clear();
        return true;
    }
    // No retry or cleanup input after an unconfirmed irreversible dispatch.
    report("confirmation_result_unverified", true, false);
    save_img(image, "expedition_unconfirmed");
    m_task_ptr->set_enable(false);
    return false;
}

bool asst::RoguelikeStageEncounterTaskPlugin::blackflow_expedition_member_away(std::string_view name) const
{
    if (m_config->get_theme() != RoguelikeTheme::BlackFlow || name.empty()) {
        return false;
    }
    const auto floor = m_blackflow_session ? m_blackflow_session->current_floor() : std::nullopt;
    const auto& run = m_config->status().run_id;
    return !run.empty() && std::ranges::any_of(m_expedition_returns, [&](const PendingExpeditionReturn& pending) {
        return pending.run_id == run && pending.name == name && (!floor || *floor <= pending.floor);
    });
}

void asst::RoguelikeStageEncounterTaskPlugin::observe_blackflow_expedition_returns()
{
    if (!m_blackflow_session || m_config->get_theme() != RoguelikeTheme::BlackFlow) {
        return;
    }
    const auto floor = m_blackflow_session->current_floor();
    if (!floor) {
        return;
    }
    const auto& status = m_config->status();
    std::erase_if(m_expedition_returns, [&](const PendingExpeditionReturn& pending) {
        if (pending.run_id != status.run_id) {
            return true;
        }
        const auto returned = status.opers.find(pending.name);
        if (*floor <= pending.floor || returned == status.opers.end() || returned->second.elite != 2 ||
            returned->second.level <= 0 ||
            returned->second.preparation.operator_id != RoguelikeTraining.unique_identity(pending.name) ||
            returned->second.preparation.training_sequence <= static_cast<std::uint64_t>(pending.dispatch_sequence)) {
            return false;
        }
        const auto recruit = m_task_ptr->find_plugin<RoguelikeRecruitTaskPlugin>();
        const bool inherited = recruit && recruit->confirm_expedition_return(
                                              pending.name,
                                              pending.before,
                                              returned->second.preparation.training_sequence);
        auto receipt = basic_info_with_what("BlackFlowExpeditionReturn");
        receipt["details"] = json::object {
            { "name", pending.name },
            { "departed_floor", pending.floor },
            { "observed_floor", *floor },
            { "current_run_elite", returned->second.elite },
            { "current_run_level", returned->second.level },
            { "preparation_sequence", returned->second.preparation.training_sequence },
            { "return_phase_confirmed", true },
            { "origin_continuity_confirmed", inherited },
        };
        callback(AsstMsg::SubTaskExtraInfo, receipt);
        return true;
    });
}
