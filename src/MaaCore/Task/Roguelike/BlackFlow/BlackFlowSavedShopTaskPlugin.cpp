#include "BlackFlowSavedShopTaskPlugin.h"

#ifdef ASST_DEBUG
#include <algorithm>
#include <climits>
#include <unordered_set>
#include <utility>

#include "BlackFlowResumeRoster.h"
#include "Config/Roguelike/RoguelikeTrainingConfig.h"
#include "Config/TaskData.h"
#include "Controller/Controller.h"
#include "Task/Roguelike/RoguelikePreparationTask.h"
#include "Utils/Logger.hpp"
#include "Vision/Matcher.h"
#include "Vision/OCRer.h"
#include "Vision/Roguelike/BlackFlow/BlackFlowShopShelf.h"
#include "Vision/Roguelike/RoguelikeFormationImageAnalyzer.h"

namespace asst::blackflow
{
std::optional<SavedShopServiceRequest> parse_saved_shop_service_request(const json::value& params, std::string* error)
{
    const auto reject = [error](const char* reason) -> std::optional<SavedShopServiceRequest> {
        if (error) {
            *error = reason;
        }
        return std::nullopt;
    };
    const bool legacy_only = params.get("blackflow_saved_shop_service_only", false);
    auto mode = params.get("blackflow_saved_shop_mode", std::string {});
    if (mode.empty() && legacy_only) {
        mode = "verify";
    }
    if ((mode != "verify" && mode != "continue") || (legacy_only && mode == "continue")) {
        return reject("saved shop requires an explicit verify or continue mode without conflicting only mode");
    }
    if (params.get("theme", "") != "BlackFlow" || params.get("starts_count", -1) != 0 ||
        params.get("scan_account_modules", true) || params.get("blackflow_life_game_only", false) ||
        params.get("stashed_recruit_service_only", false) || params.get("formation_only", false) ||
        params.get("duel_prepare_only", false) || !params.get("battle_resume_stage", std::string {}).empty() ||
        !params.get("duel_battle_resume", std::string {}).empty()) {
        return reject("saved shop service requires explicit BlackFlow saved-only cache mode");
    }
    // The shop prelude must reach MapAck before an optional same-task handoff.
    // The generic investment plugin can
    // call exit_then_stop(true) when its finite count/full-stop policy fires.
    // Refuse those configurations before any account navigation or service input.
    if (params.get("mode", 0) != 0 || params.get("stop_when_investment_full", false) ||
        params.get("investments_count", INT_MAX) != INT_MAX) {
        return reject("saved shop service forbids investment stop policies or nonstandard mode");
    }
    SavedShopServiceRequest request;
    request.continue_exploration = mode == "continue";
    request.floor = params.get("blackflow_saved_shop_service_floor", 0);
    request.roster_file = params.get("blackflow_resume_roster_file", std::string {});
    if (request.floor < 1 || request.floor > 6 || request.roster_file.empty()) {
        return reject("saved shop service requires observed floor and assisted roster evidence");
    }
    const auto snapshot = json::open(utils::path(request.roster_file));
    if (!snapshot || snapshot->get("schema", 0) != 1 || snapshot->get("acceptance_eligible", true) ||
        !snapshot->get("requires_fresh_same_uid_verification_before_import", false)) {
        return reject("saved shop service has no valid assisted roster declaration");
    }
    request.uid = snapshot->get("uid", std::string {});
    request.client = snapshot->get("client", std::string {});
    if (request.uid.empty() || (request.client != "Official" && request.client != "Bilibili")) {
        return reject("saved shop service account identity is unknown");
    }
    const bool reobserve = params.get("blackflow_saved_shop_reobserve_party", false);
    const auto expected = params.find<json::array>("blackflow_saved_shop_expected_party");
    if (reobserve) {
        if (!expected || expected->empty() || expected->size() > 64) {
            return reject("saved shop formation recovery requires a bounded expected party");
        }
        for (const auto& entry : *expected) {
            const auto name = entry.find<std::string>("name");
            const auto elite = entry.find<int>("elite");
            const auto level = entry.find<int>("level");
            if (!name || name->empty() || !elite || *elite < 0 || *elite > 2 || !level || *level < 1 || *level > 90 ||
                !request.expected_party.emplace(*name, RoguelikeOper { .elite = *elite, .level = *level }).second) {
                return reject("saved shop expected party has an invalid or repeated member");
            }
        }
    }
    else if (expected) {
        return reject("saved shop expected party requires explicit formation recovery");
    }
    if (request.expected_party.empty()) {
        return reject("saved shop service requires complete fresh formation recovery in every mode");
    }
    return request;
}

bool verify_saved_shop_formation_observations(
    const std::vector<PreparationOperatorObservation>& observations,
    const SavedShopServiceRequest& request,
    std::string* error)
{
    const auto reject = [error](const char* reason) {
        if (error) {
            *error = reason;
        }
        return false;
    };
    if (request.expected_party.empty() || observations.size() != request.expected_party.size()) {
        return reject("saved shop formation observation is not the exact complete party");
    }
    std::unordered_set<std::string> seen;
    for (const auto& observed : observations) {
        const auto expected = request.expected_party.find(observed.name);
        const auto identity = RoguelikeTraining.unique_identity(observed.name);
        if (expected == request.expected_party.end() || !seen.emplace(observed.name).second || identity.empty() ||
            observed.operator_id != identity || !observed.anchor_verified || !observed.training_observed ||
            observed.elite != expected->second.elite || observed.level != expected->second.level) {
            return reject("saved shop formation requires explicit anchored current strength for every member");
        }
    }
    return true;
}

bool verify_saved_shop_formation_party(
    const RoguelikeStatus& status,
    const SavedShopServiceRequest& request,
    int after_sequence,
    std::string* error)
{
    const auto reject = [error](const char* reason) {
        if (error) {
            *error = reason;
        }
        return false;
    };
    if (after_sequence < 0 || request.expected_party.empty() || status.opers.size() != request.expected_party.size()) {
        return reject("saved shop formation has no complete exact party");
    }
    for (const auto& [name, expected] : request.expected_party) {
        const auto found = status.opers.find(name);
        const auto identity = RoguelikeTraining.unique_identity(name);
        const auto cap = RoguelikeTraining.maximum_level(name, expected.elite);
        if (found == status.opers.end() || identity.empty() || !cap || expected.level <= 0 || expected.level > *cap) {
            return reject("saved shop formation member identity or current strength is unknown");
        }
        const auto& oper = found->second;
        if (oper.elite != expected.elite || oper.level != expected.level || oper.preparation.operator_id != identity ||
            oper.preparation.training_sequence <= static_cast<std::uint64_t>(after_sequence) ||
            oper.preparation.training_sequence > static_cast<std::uint64_t>(status.decision_seq) ||
            oper.preparation.selection_sequence != 0) {
            return reject("saved shop formation member lacks fresh applied current training");
        }
    }
    return true;
}

std::optional<int> recognize_saved_shop_service(const cv::Mat& image, int expected_floor)
{
    if (image.empty() || expected_floor < 1 || expected_floor > 6) {
        return std::nullopt;
    }
    Matcher leave(image), coin(image), modal(image);
    leave.set_task_info("BlackFlow@Roguelike@StageTraderLeave");
    coin.set_task_info("BlackFlow@Roguelike@TraderRandomShopping");
    modal.set_task_info("BlackFlow@Roguelike@TraderRandomShoppingConfirm");
    if (!leave.analyze() || !coin.analyze() || modal.analyze() || recognize_saved_shop_service_map(image)) {
        return std::nullopt;
    }
    const auto floor_task = Task.get<OcrTaskInfo>("BlackFlow@Roguelike@NextLevel");
    if (!floor_task || floor_task->text.size() != 6) {
        return std::nullopt;
    }
    OCRer title(image);
    title.set_task_info("BlackFlow@Roguelike@NextLevel");
    const auto titles = title.analyze();
    if (!titles || std::ranges::none_of(*titles, [&](const auto& value) {
            return value.text == floor_task->text.at(static_cast<std::size_t>(expected_floor - 1));
        })) {
        return std::nullopt;
    }
    // Positive title is used only after both shop anchors; it never proves Map.
    return expected_floor;
}

bool recognize_saved_shop_service_map(const cv::Mat& image)
{
    if (image.empty()) {
        return false;
    }
    Matcher map(image);
    map.set_task_info("BlackFlow@Roguelike@SavedShopMapAck");
    return map.analyze().has_value();
}

void BlackFlowSavedShopTaskPlugin::set_service_scope(
    std::vector<std::pair<std::string, std::optional<TaskList>>> previous_next,
    std::vector<std::pair<TaskPluginPtr, bool>> previous_enable)
{
    m_previous_next = std::move(previous_next);
    m_previous_enable = std::move(previous_enable);
}

bool BlackFlowSavedShopTaskPlugin::restore_service_scope(ProcessTask& task)
{
    for (const auto& [name, previous] : m_previous_next) {
        if (previous ? !task.override_next(name, *previous) : !task.remove_override_next(name)) {
            return false;
        }
    }
    m_previous_next.clear();
    for (const auto& [plugin, enabled] : m_previous_enable) {
        if (plugin) {
            plugin->set_enable(enabled);
        }
    }
    m_previous_enable.clear();
    return true;
}

bool BlackFlowSavedShopTaskPlugin::load_params(const json::value& params)
{
    m_account_verified = false;
    m_formation_baseline_sequence = -1;
    m_party_verified_sequence = -1;
    m_started = false;
    m_finished = false;
    m_pending = PendingWork::None;
    m_previous_enable.clear();
    m_request = parse_saved_shop_service_request(params);
    return m_request.has_value();
}

bool BlackFlowSavedShopTaskPlugin::verify(AsstMsg msg, const json::value& details) const
{
    if (!m_request || details.get("subtask", "") != "ProcessTask") {
        return false;
    }
    const auto task = details.get("details", "task", "");
    if (msg == AsstMsg::SubTaskCompleted && task == "BlackFlow@Roguelike@AccountRead") {
        m_pending = PendingWork::Account;
        return true;
    }
    if (msg == AsstMsg::SubTaskStart && task == "BlackFlow@Roguelike@SavedShopPartyObserve" &&
        !m_request->expected_party.empty()) {
        m_pending = PendingWork::Formation;
        return true;
    }
    if (msg == AsstMsg::SubTaskStart && task == "BlackFlow@Roguelike@SavedShopReady") {
        m_pending = PendingWork::Ready;
        return true;
    }
    if (msg == AsstMsg::SubTaskStart && task == "BlackFlow@Roguelike@SavedShopContinueMap" &&
        m_request->continue_exploration) {
        m_pending = PendingWork::Handoff;
        return true;
    }
    if (msg == AsstMsg::SubTaskCompleted && task == "BlackFlow@Roguelike@SavedShopMapAck") {
        m_pending = PendingWork::Map;
        return true;
    }
    return false;
}

bool BlackFlowSavedShopTaskPlugin::_run()
{
    const auto work = std::exchange(m_pending, PendingWork::None);
    const auto reject = [&](const std::string& reason) {
        LogError << __FUNCTION__ << reason;
        m_task_ptr->set_enable(false);
        return false;
    };
    if (!m_request || !m_session || (m_finished && work != PendingWork::Handoff)) {
        return reject("saved shop service is not active");
    }
    if (work == PendingWork::Account) {
        // AccountRead's existing plugin ran fresh AccountSnapshotTask before this
        // outer completion. Re-check its exact current-run roster, never maxima.
        const auto& account = m_config->account_profile();
        const auto snapshot = json::open(utils::path(m_request->roster_file));
        std::string error;
        const auto roster = snapshot && account ? parse_resume_roster(*snapshot, *account, &error) : std::nullopt;
        if (!account || m_config->account_uid() != m_request->uid || m_config->account_client() != m_request->client ||
            account->uid() != m_request->uid || account->client() != m_request->client || !roster ||
            roster->size() != m_config->status().opers.size()) {
            return reject("saved shop service account or restored roster was not verified");
        }
        for (const auto& [name, strength] : *roster) {
            const auto found = m_config->status().opers.find(name);
            if (found == m_config->status().opers.end() || found->second.elite != strength.elite ||
                found->second.level != strength.level) {
                return reject("saved shop service roster differs from confirmed run evidence");
            }
        }
        m_formation_baseline_sequence = m_config->status().decision_seq;
        m_party_verified_sequence = -1;
        m_account_verified = true;
        return true;
    }
    if (!m_account_verified) {
        return reject("saved shop service has no fresh same-UID gate");
    }
    if (work == PendingWork::Handoff) {
        const auto& account = m_config->account_profile();
        auto process = dynamic_cast<ProcessTask*>(m_task_ptr);
        if (!m_request->continue_exploration || !m_finished || !process || !account ||
            m_config->account_uid() != m_request->uid || m_config->account_client() != m_request->client ||
            account->uid() != m_request->uid || account->client() != m_request->client ||
            m_party_verified_sequence <= m_formation_baseline_sequence || !restore_service_scope(*process)) {
            return reject("saved shop continuation has no complete owned account/map handoff");
        }

        auto info = basic_info_with_what("BlackFlowSavedShopContinuationReady");
        info["details"] = json::object { { "party_count", m_config->status().opers.size() },
                                         { "same_native_task", true },
                                         { "next_task", "BlackFlow@Roguelike@ResumeSavedMap" },
                                         { "assisted", true },
                                         { "unattended_acceptance_eligible", false } };
        callback(AsstMsg::SubTaskExtraInfo, info);
        return true;
    }
    if (work == PendingWork::Formation) {
        m_party_verified_sequence = -1;
        const auto frame = ctrler()->get_image();
        RoguelikeFormationImageAnalyzer names(frame);
        if (!names.analyze("BlackFlow@RoguelikeFormationOcr") ||
            names.get_result().size() != m_request->expected_party.size()) {
            return reject("saved shop formation has no complete actual card list");
        }
        const auto move = Task.get("BlackFlowPreparationFormationAnchor")->rect_move;
        std::vector<PreparationCardAnchor> cards;
        for (const auto& oper : names.get_result()) {
            if (!m_request->expected_party.contains(oper.name)) {
                return reject("saved shop formation contains an unexpected actual member");
            }
            cards.push_back({ oper.name, oper.rect.move(move) });
        }
        RoguelikePreparationAnalyzer analyzer(frame);
        const auto observations = analyzer.analyze(cards, PreparationPage::Formation);
        std::string error;
        if (!verify_saved_shop_formation_observations(observations, *m_request, &error)) {
            return reject(error);
        }
        // The normal formation plugin merged before changing selections. This
        // bounded fresh read also proves every explicit field, rather than
        // treating its permitted merge fallback as new observed strength.
        const auto receipt =
            commit_preparation_observations(m_config->status(), frame, observations, PreparationPage::Formation);
        if (!verify_saved_shop_formation_party(m_config->status(), *m_request, m_formation_baseline_sequence, &error)) {
            return reject(error);
        }
        m_party_verified_sequence = m_config->status().decision_seq;
        auto info = basic_info_with_what("BlackFlowSavedShopPartyObserved");
        info["details"] = receipt;
        callback(AsstMsg::SubTaskExtraInfo, info);
        return true;
    }
    if (work == PendingWork::Ready) {
        if (m_started) {
            return true;
        }
        std::string error;
        if (!m_request->expected_party.empty()) {
            const auto& account = m_config->account_profile();
            if (m_party_verified_sequence <= m_formation_baseline_sequence || !account ||
                m_config->account_uid() != m_request->uid || m_config->account_client() != m_request->client ||
                account->uid() != m_request->uid || account->client() != m_request->client ||
                !verify_saved_shop_formation_party(
                    m_config->status(),
                    *m_request,
                    m_formation_baseline_sequence,
                    &error)) {
                return reject(error.empty() ? "saved shop formation account or observation changed" : error);
            }
            if (std::ranges::any_of(m_config->status().opers, [&](const auto& entry) {
                    return entry.second.preparation.training_sequence !=
                           static_cast<std::uint64_t>(m_party_verified_sequence);
                })) {
                return reject("saved shop formation receipt was replaced before shop return");
            }
        }
        const auto floor = recognize_saved_shop_service(ctrler()->get_image(), m_request->floor);
        if (!floor || !m_session->begin_debug_shop_service(*floor, true, true, &error)) {
            return reject(error.empty() ? "saved shop frame is not confirmed" : error);
        }
        m_started = true;
        auto info = basic_info_with_what("BlackFlowSavedShopServiceStarted");
        info["details"] = json::object {
            { "client", m_request->client }, { "uid", m_request->uid },  { "floor", *floor },
            { "map_move", false },           { "node_id_known", false }, { "unattended_acceptance_eligible", false }
        };
        callback(AsstMsg::SubTaskExtraInfo, info);
        return true;
    }
    if (work == PendingWork::Map) {
        std::string error;
        if (!m_started ||
            !m_session->finish_debug_shop_service(recognize_saved_shop_service_map(ctrler()->get_image()), &error)) {
            return reject(error.empty() ? "saved shop service has no actual map acknowledgement" : error);
        }
        m_finished = true;
        auto info = basic_info_with_what("BlackFlowSavedShopServiceCompleted");
        info["details"] = json::object { { "client", m_request->client },
                                         { "uid", m_request->uid },
                                         { "floor", m_request->floor },
                                         { "ack_task", "BlackFlow@Roguelike@SavedShopMapAck" },
                                         { "actual_map_ack", true },
                                         { "settlement", false },
                                         { "unattended_acceptance_eligible", false } };
        callback(AsstMsg::SubTaskExtraInfo, info);
        return true;
    }
    return reject("saved shop service has no recognized work");
}
}
#endif
