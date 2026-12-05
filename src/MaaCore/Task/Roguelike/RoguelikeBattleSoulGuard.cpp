#include "RoguelikeBattleTaskPlugin.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <future>

#include "Config/Miscellaneous/BattleDataConfig.h"
#include "Controller/Controller.h"
#include "MaaUtils/ImageIo.h"
#include "Task/Roguelike/BlackFlow/BlackFlowSoulEvidenceBuffer.h"
#include "Task/Roguelike/BlackFlow/BlackFlowSummonRetreat.h"
#include "Utils/Logger.hpp"
#include "Utils/Platform.hpp"
#include "Utils/WorkingDir.hpp"
#include "Vision/Roguelike/BlackFlow/BlackFlowSoulObserver.h"

bool
    asst::RoguelikeBattleTaskPlugin::observe_blackflow_souls(std::optional<Point> required_tile, cv::Mat* handoff_frame)
{
    using namespace blackflow;
    using namespace battle;
    if (!m_soul_observer || need_exit()) {
        LogInfo << __FUNCTION__ << "Soul guard diagnostic early return"
                << (m_soul_observer ? "exit_requested" : "observer_unavailable");
        return false;
    }
    if (!m_soul_selection_owned &&
        ((!required_tile && m_stage_name != "狂热敬虔") || (required_tile && m_stage_name == "狂热敬虔"))) {
        return false;
    }
    const auto intent = m_soul_selection_owned && m_soul_retreat ? m_soul_retreat->intent()
                        : required_tile                          ? SummonRetreatIntent::ReclaimDeploymentTile
                                                                 : SummonRetreatIntent::ProtectOwnerFromBoss;
    const bool reclaim = intent == SummonRetreatIntent::ReclaimDeploymentTile;
    const bool ordinary = intent == SummonRetreatIntent::ObserveDeploymentOccupancy;
    const auto timestamp = [] {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());
    };
    const auto key = m_config->status().run_id + ":" + m_stage_name;
    const OperNameTag owner { Role::Sniper, "维什戴尔" };
    const auto deployed = m_battlefield_opers.find(owner);
    const auto direction = m_observed_deploy_directions.find(owner);
    const auto elite = m_oper_elite.find(owner.name);
    const bool cooling = std::ranges::any_of(m_cur_deployment_opers, [&](const auto& card) {
        return card.name == owner.name && card.role == owner.role && card.cooling;
    });
    const bool owner_present = deployed != m_battlefield_opers.end() && !cooling;
    const bool diagnostic_owner_cached = deployed != m_battlefield_opers.end();
    const std::optional<Point> diagnostic_owner_tile =
        diagnostic_owner_cached ? std::optional<Point>(deployed->second) : std::nullopt;
    const std::optional<int64_t> diagnostic_elite =
        elite == m_oper_elite.end() ? std::nullopt : std::optional<int64_t>(elite->second);
    const std::optional<DeployDirection> diagnostic_direction = direction == m_observed_deploy_directions.end()
                                                                    ? std::nullopt
                                                                    : std::optional<DeployDirection>(direction->second);
    std::optional<SummonRetreatAuthorization> diagnostic_authorization;
    const auto authority_json = [&] {
        if (!diagnostic_authorization) {
            return json::value(json::object {});
        }
        const auto& evidence = *diagnostic_authorization;
        return json::value(
            json::object {
                { "allowed", evidence.allowed },
                { "basis", static_cast<int>(evidence.basis) },
                { "checked_ms", evidence.checked_ms },
                { "observation_valid_through_ms", evidence.observation_valid_through_ms },
                { "transaction_valid_before_ms", evidence.transaction_valid_before_ms },
                { "initial_alive_sequence", evidence.initial_alive_sequence },
                { "initial_alive_observed_ms", evidence.initial_alive_observed_ms },
                { "initial_alive_received_ms", evidence.initial_alive_received_ms },
            });
    };
    std::optional<BossBodyEvidence> diagnostic_boss;
    json::value diagnostic_local_retry = json::object {};
    std::uint64_t diagnostic_boss_sequence = 0;
    std::size_t diagnostic_speculative_soul_count = 0;
    bool diagnostic_speculative_souls_discarded = false;
    std::optional<SummonRetreatObservation> diagnostic_verification;
    std::vector<Point> diagnostic_allowed_sites;
    bool diagnostic_allowed_sites_known = false;
    if (m_soul_selection_owned && m_soul_retreat) {
        diagnostic_allowed_sites = m_soul_retreat->allowed_tiles();
        diagnostic_allowed_sites_known = true;
    }
    const auto diagnose = [&](const char* reason,
                              const SummonRetreatObservation& observation,
                              const SummonRetreatDecision& decision,
                              const cv::Mat& frame,
                              std::optional<bool> input_accepted = std::nullopt) {
        json::array allowed_sites, candidates;
        for (const auto& tile : diagnostic_allowed_sites) {
            allowed_sites.emplace_back(json::array { tile.x, tile.y });
        }
        for (const auto& tile : observation.candidates) {
            candidates.emplace_back(json::array { tile.x, tile.y });
        }
        const auto age = observation.received_ms >= observation.observed_ms && observation.observed_ms != 0
                             ? static_cast<std::int64_t>(observation.received_ms - observation.observed_ms)
                             : -1;
        const auto action_name = [](SummonRetreatAction action) {
            switch (action) {
            case SummonRetreatAction::Select:
                return "Select";
            case SummonRetreatAction::CancelSelection:
                return "CancelSelection";
            case SummonRetreatAction::RetreatSelection:
                return "RetreatSelection";
            default:
                return "None";
            }
        };
        json::value details = json::object {
            { "reason", reason },
            { "input_authorization", authority_json() },
            { "local_body_reobservation", diagnostic_local_retry },
            { "boss_execution_policy", "one const task, async or deferred; joined before permission" },
            { "speculative_soul_count", diagnostic_speculative_soul_count },
            { "speculative_souls_discarded", diagnostic_speculative_souls_discarded },
            { "stage", m_stage_name },
            { "battle_key", key },
            { "sequence", observation.sequence },
            { "observed_ms", observation.observed_ms },
            { "received_ms", observation.received_ms },
            { "age_ms", age },
            { "capture_clock_source",
              "existing pre-get_image steady timestamp; "
              "engine frame time unverified" },
            { "owner_in_battlefield_cache", diagnostic_owner_cached },
            { "owner_cooling", cooling },
            { "owner_present", owner_present },
            { "elite_known", diagnostic_elite.has_value() },
            { "elite", diagnostic_elite.value_or(-1) },
            { "direction_known", diagnostic_direction.has_value() },
            { "direction", diagnostic_direction ? static_cast<int>(*diagnostic_direction) : -1 },
            { "owner_tile",
              !diagnostic_owner_tile ? json::array {}
                                     : json::array { diagnostic_owner_tile->x, diagnostic_owner_tile->y } },
            { "allowed_sites_known_in_this_invocation", diagnostic_allowed_sites_known },
            { "intent",
              ordinary  ? "ordinary_deployment_occupancy"
              : reclaim ? "reclaim_deployment_tile"
                        : "protect_owner_from_boss" },
            { "proposal_source",
              ordinary  ? "ordinary_deployment_verification"
              : reclaim ? "required_deployment_tile_inspection"
                        : "soul_appearance" },
            { "allowed_sites", allowed_sites },
            { "candidates", candidates },
            { "boss_state", static_cast<int>(observation.boss) },
            { "selection_view", observation.selection_view },
            { "normal_view", observation.normal_view },
            { "user_paused", observation.user_paused },
            { "selection_owned", m_soul_selection_owned },
            { "selected_name", observation.selected_name },
            { "selected_id", observation.selected_id },
            { "retreat_button_present", observation.retreat_button_present },
            { "decision", action_name(decision.action) },
            { "decision_tile", decision.tile ? json::array { decision.tile->x, decision.tile->y } : json::array {} },
            { "frame_available", !frame.empty() },
            { "input_result_known", input_accepted.has_value() },
            { "input_accepted", input_accepted.value_or(false) },
            { "removal_confirmed", false },
        };
        if (diagnostic_boss) {
            details["boss_evidence"] = json::object {
                { "sequence", diagnostic_boss_sequence },
                { "same_observation", diagnostic_boss_sequence == observation.sequence },
                { "body_score", diagnostic_boss->score },
                { "positive_hp", diagnostic_boss->positive_hp },
                { "body",
                  json::array { diagnostic_boss->body.x,
                                diagnostic_boss->body.y,
                                diagnostic_boss->body.width,
                                diagnostic_boss->body.height } },
                { "hp_fill",
                  json::array { diagnostic_boss->hp_fill.x,
                                diagnostic_boss->hp_fill.y,
                                diagnostic_boss->hp_fill.width,
                                diagnostic_boss->hp_fill.height } },
            };
        }
        if (diagnostic_verification) {
            details["verification_before_cleanup"] = json::object {
                { "sequence", diagnostic_verification->sequence },
                { "observed_ms", diagnostic_verification->observed_ms },
                { "received_ms", diagnostic_verification->received_ms },
                { "boss_state", static_cast<int>(diagnostic_verification->boss) },
                { "selected_name", diagnostic_verification->selected_name },
                { "selected_id", diagnostic_verification->selected_id },
                { "retreat_button_present", diagnostic_verification->retreat_button_present },
            };
        }
        // Prepare evidence after input or on a rejected path. A held UI lease
        // defers IO across calls; this preparation clock never replaces capture
        // or authorization clocks. Flush records its own actual write time.
        const auto recorded_ms = timestamp();
        details["evidence_prepared_ms"] = recorded_ms;
        const auto directory = UserDir.get() / utils::path("BlackFlowEvidence/soul_guard_diagnostics");
        const auto stem = std::to_string(recorded_ms) + "-" + std::to_string(observation.sequence) + "-" + reason;
        const bool rejected_frame_available = !frame.empty() && !input_accepted.has_value();
        if (rejected_frame_available && !m_soul_evidence) {
            m_soul_evidence = std::make_unique<BlackFlowSoulEvidenceBuffer>();
        }
        const bool write_rejected_frame = rejected_frame_available && m_soul_evidence->reserve_diagnostic_frame(reason);
        if (input_accepted.has_value()) {
            const auto original_frame =
                UserDir.get() / utils::path("BlackFlowEvidence/soul_retreat") /
                utils::path(
                    std::to_string(observation.observed_ms) + "-" + std::to_string(observation.sequence) + ".png");
            details["png_source"] = "existing_action_record";
            details["png_path"] = utils::path_to_utf8_string(original_frame);
        }
        else {
            details["png_source"] = frame.empty()          ? "unavailable_no_new_capture"
                                    : write_rejected_frame ? "rejected_observation"
                                                           : "rejected_observation_budget";
            details["png_path"] = write_rejected_frame
                                      ? utils::path_to_utf8_string(directory / utils::path(stem + ".png"))
                                      : std::string();
        }
        details["additional_png_write_attempted"] = write_rejected_frame;
        SoulEvidenceRecord item;
        item.kind = SoulEvidenceKind::Diagnostic;
        item.payload = std::move(details);
        item.json_path = directory / utils::path(stem + ".json");
        if (write_rejected_frame) {
            item.png_path = directory / utils::path(stem + ".png");
        }
        store_soul_evidence(
            std::move(item),
            write_rejected_frame ? frame : cv::Mat {},
            m_soul_selection_owned && !observation.user_paused && !need_exit());
    };
    const auto record =
        [&](const char* event, const SummonRetreatObservation& observation, bool accepted, const cv::Mat& frame) {
            auto info = basic_info_with_what("BlackFlowSoulRetreat");
            info["details"] = json::object {
                { "stage", m_stage_name },
                { "intent",
                  ordinary  ? "ordinary_deployment_occupancy"
                  : reclaim ? "reclaim_deployment_tile"
                            : "protect_owner_from_boss" },
                { "event", event },
                { "input_authorization", authority_json() },
                { "local_body_reobservation", diagnostic_local_retry },
                { "sequence", observation.sequence },
                { "observed_ms", observation.observed_ms },
                { "received_ms", observation.received_ms },
                { "boss_alive", observation.boss == BossVitalState::ConfirmedAlive },
                { "selected_name", observation.selected_name },
                { "selected_id", observation.selected_id },
                { "input_accepted", accepted },
                { "removal_confirmed", false },
            };
            info["details"]["evidence_prepared_ms"] = timestamp();
            const auto directory = UserDir.get() / utils::path("BlackFlowEvidence/soul_retreat");
            const auto stem = std::to_string(observation.observed_ms) + "-" + std::to_string(observation.sequence);
            SoulEvidenceRecord item;
            item.kind = SoulEvidenceKind::Action;
            item.payload = std::move(info);
            item.json_path = directory / utils::path(stem + ".json");
            item.png_path = directory / utils::path(stem + ".png");
            store_soul_evidence(std::move(item), frame, m_soul_selection_owned);
        };
    const auto observe = [&](const cv::Mat& frame,
                             std::uint64_t captured,
                             bool selected,
                             bool cleanup,
                             const std::vector<SoulSite>* normal_sites = nullptr,
                             std::optional<Rect> local_body_search = std::nullopt) {
        SummonRetreatObservation observation;
        observation.battle_key = key;
        observation.sequence = ++m_soul_sequence;
        observation.observed_ms = captured;
        observation.owner_present = owner_present;
        observation.user_paused = m_soul_observer->paused(frame);
        observation.normal_view = m_soul_observer->normal_running(frame);
        diagnostic_speculative_soul_count = 0;
        diagnostic_speculative_souls_discarded = false;
        std::future<BossBodyEvidence> boss_future;
        if (!observation.user_paused && !cleanup && !reclaim && !ordinary && (selected || observation.normal_view)) {
            const auto* observer = m_soul_observer.get();
            boss_future =
                std::async(std::launch::async | std::launch::deferred, [observer, frame, selected, local_body_search] {
                    return !selected && local_body_search ? observer->boss_in_roi(frame, *local_body_search)
                                                          : observer->boss(frame, selected);
                });
        }
        if (!observation.user_paused && selected && !observation.normal_view) {
            observation.retreat_button_present = m_soul_observer->retreat_button(frame, m_retreat_button_pos);
            if (!cleanup || ordinary) {
                const auto identity = analyze_detail_page_object_identity(frame);
                observation.selected_name = identity.name;
                if (identity.unique && identity.device) {
                    observation.selected_id = identity.id;
                }
                if (m_soul_selection_owned && m_soul_retreat) {
                    observation.selection_request_tile = m_soul_retreat->pending_tile();
                }
            }
            observation.selection_view = observation.retreat_button_present || !observation.selected_name.empty();
        }
        std::vector<Point> proposals;
        if (!observation.user_paused && !cleanup && observation.normal_view && normal_sites != nullptr) {
            if (reclaim) {
                // A requested tile is a proposal to inspect, not a visual claim
                // that a Soul occupies it. Only the selected exact identity can
                // ever authorize retreat. Empty tiles yield back to deployment.
                for (const auto& site : *normal_sites) {
                    proposals.push_back(site.tile);
                }
            }
            else {
                proposals = m_soul_observer->souls(frame, *normal_sites);
                diagnostic_speculative_soul_count = proposals.size();
            }
        }
        if (boss_future.valid()) {
            diagnostic_boss = boss_future.get();
            diagnostic_boss_sequence = observation.sequence;
            observation.boss = diagnostic_boss->alive() ? BossVitalState::ConfirmedAlive : BossVitalState::Unknown;
        }
        if (reclaim || observation.boss == BossVitalState::ConfirmedAlive) {
            observation.candidates = std::move(proposals);
        }
        else {
            diagnostic_speculative_souls_discarded = !proposals.empty();
        }
        observation.received_ms = timestamp();
        return observation;
    };
    const auto acknowledge_normal = [&](SummonRetreatObservation& observation, cv::Mat& frame) {
        if (handoff_frame == nullptr || !observation.normal_view || observation.user_paused ||
            observation.received_ms - observation.observed_ms > 500) {
            return false;
        }
        const auto first_observed = observation.observed_ms;
        m_soul_retreat->acknowledge_normal(observation);
        diagnose("normal_ack_first", observation, {}, frame);
        if (!sleep(100) || need_exit()) {
            return false;
        }
        const auto captured = timestamp();
        frame = ctrler()->get_image();
        observation = observe(frame, captured, true, true);
        if (!m_soul_retreat->acknowledge_normal(observation)) {
            diagnose("normal_ack_second_unqualified", observation, {}, frame);
            return false;
        }
        diagnose("normal_ack_confirmed", observation, {}, frame);
        *handoff_frame = frame;
        auto info = basic_info_with_what("BlackFlowSoulUiNormalAck");
        info["details"] = json::object {
            { "stage", m_stage_name },
            { "intent",
              ordinary  ? "ordinary_deployment_occupancy"
              : reclaim ? "reclaim_deployment_tile"
                        : "protect_owner_from_boss" },
            { "positive_normal_frames", 2 },
            { "first_observed_ms", first_observed },
            { "second_observed_ms", observation.observed_ms },
            { "lease_held_until_fresh_deployment_bar", true },
            { "removal_confirmed", false },
        };
        SoulEvidenceRecord ack_record;
        ack_record.kind = SoulEvidenceKind::Callback;
        ack_record.payload = std::move(info);
        store_soul_evidence(std::move(ack_record), {}, true);
        return true;
    };
    if (!m_soul_selection_owned) {
        if (!owner_present || direction == m_observed_deploy_directions.end() || elite == m_oper_elite.end() ||
            elite->second < 0 || elite->second > 2 ||
            BattleData.get_range(owner.role, owner.name, elite->second) == BattleDataConfig::EmptyRange) {
            SummonRetreatObservation metadata;
            metadata.battle_key = key;
            metadata.sequence = m_soul_sequence;
            diagnose(
                !owner_present                                    ? "owner_missing_or_cooling"
                : direction == m_observed_deploy_directions.end() ? "direction_unknown"
                : elite == m_oper_elite.end()                     ? "elite_unknown"
                : elite->second < 0 || elite->second > 2          ? "elite_out_of_range"
                                                                  : "range_unknown",
                metadata,
                {},
                {});
            return false;
        }
        DeploymentOper oper;
        oper.name = owner.name;
        oper.role = owner.role;
        std::vector<SoulSite> sites;
        std::vector<Point> allowed;
        for (const auto& relative : get_attack_range(oper, direction->second)) {
            const auto tile = deployed->second + relative;
            if (reclaim && (!required_tile || tile != *required_tile)) {
                continue;
            }
            const auto position = m_normal_tile_info.find(tile);
            if (tile == deployed->second || position == m_normal_tile_info.end() ||
                position->second.buildable == LocationType::None ||
                position->second.buildable == LocationType::Invalid) {
                continue;
            }
            sites.push_back({ tile, position->second.pos });
            allowed.emplace_back(tile);
        }
        if (reclaim && sites.size() != 1) {
            return false;
        }
        diagnostic_allowed_sites = allowed;
        diagnostic_allowed_sites_known = true;
        bool local_retry_used = false;
        auto captured = timestamp();
        auto frame = ctrler()->get_image();
        auto observation = observe(frame, captured, false, false, &sites);
        if (!reclaim && !need_exit() && !observation.user_paused && observation.normal_view &&
            observation.boss == BossVitalState::ConfirmedAlive && !observation.candidates.empty() &&
            observation.received_ms >= observation.observed_ms &&
            observation.received_ms - observation.observed_ms > 500 && diagnostic_boss &&
            diagnostic_boss_sequence == observation.sequence) {
            // Expired Alive evidence grants no permission. It only proposes a
            // bounded search rectangle in one genuinely recaptured frame. The
            // old Soul sites remain inspection proposals, not fresh presence
            // evidence. Exact identity and ownership are checked after Select.
            constexpr int Padding = 48;
            const auto body = diagnostic_boss->body;
            const Rect search(body.x - Padding, body.y - Padding, body.width + 2 * Padding, body.height + 2 * Padding);
            auto inspection_proposals = observation.candidates;
            diagnostic_local_retry = json::object {
                { "source_sequence", observation.sequence },
                { "source_observed_ms", observation.observed_ms },
                { "source_received_ms", observation.received_ms },
                { "source_age_ms", observation.received_ms - observation.observed_ms },
                { "proposal_body", json::array { body.x, body.y, body.width, body.height } },
                { "search_roi", json::array { search.x, search.y, search.width, search.height } },
                { "source_alive_authorizes_input", false },
                { "proposals_saved_not_fresh_soul_presence", true },
                { "soul_template_rescan", false },
                { "additional_get_image_calls", 1 },
            };
            local_retry_used = true;
            captured = timestamp();
            frame = ctrler()->get_image();
            observation = observe(frame, captured, false, false, nullptr, search);
            if (observation.boss == BossVitalState::ConfirmedAlive) {
                observation.candidates = std::move(inspection_proposals);
            }
            diagnostic_local_retry["new_sequence"] = observation.sequence;
            diagnostic_local_retry["new_observed_ms"] = observation.observed_ms;
            diagnostic_local_retry["new_received_ms"] = observation.received_ms;
            diagnostic_local_retry["new_age_ms"] = observation.received_ms - observation.observed_ms;
            // No recursion or loop: a slow, paused, occluded, absent or moved
            // Boss remains subject to the original policy and input deadline.
        }
        if (observation.user_paused) {
            m_waiting_for_manual_resume = true;
            diagnose("normal_user_paused", observation, {}, frame);
            return true;
        }
        if (!observation.normal_view) {
            diagnose("normal_ui_unqualified", observation, {}, frame);
            // The caller must not deploy with its older outer frame after this
            // additional capture has observed selected or terminal UI. This
            // owns no panel and performs no cleanup input.
            return local_retry_used;
        }
        if (!reclaim && observation.boss != BossVitalState::ConfirmedAlive) {
            diagnose("normal_boss_not_confirmed_alive", observation, {}, frame);
            return false;
        }
        if (observation.candidates.empty()) {
            diagnose("normal_no_soul_candidates", observation, {}, frame);
            return false;
        }
        m_soul_retreat = std::make_unique<BlackFlowSummonRetreat>(
            key,
            "魂灵之影",
            "token_10035_wisdel_wward",
            deployed->second,
            std::move(allowed),
            intent);
        const auto decision = m_soul_retreat->observe(observation);
        if (decision.action != SummonRetreatAction::Select || !decision.tile ||
            !m_soul_retreat->authorized(decision.action) || need_exit()) {
            diagnose("normal_policy_rejected", observation, decision, frame);
            return false;
        }
        // Direct selection records the controller receipt; the older helper
        // ignores this receipt. No pause toggle is part of this transaction.
        const auto input_position = m_normal_tile_info.at(*decision.tile).pos;
        diagnostic_authorization =
            m_soul_retreat
                ->authorize_input(decision.action, observation, timestamp(), diagnostic_owner_tile, decision.tile);
        if (!diagnostic_authorization->allowed) {
            diagnose("select_input_deadline_or_context_rejected", observation, decision, frame);
            return false;
        }
        const bool accepted = ctrler()->click(input_position);
        m_soul_retreat->input_result(decision.action, accepted);
        m_soul_selection_owned = accepted;
        record("select", observation, accepted, frame);
        diagnose("select_input_receipt", observation, decision, frame, accepted);
        if (accepted) {
            sleep(200);
        }
        // Resume only from the next do_once capture, including an empty-tile
        // inspection. Its handoff must refresh card positions before dragging.
        return accepted;
    }
    const auto captured = timestamp();
    const auto frame = ctrler()->get_image();
    auto evidence_frame = frame;
    if (!m_soul_retreat) {
        LogWarn << __FUNCTION__ << "Owned Soul UI lost its transaction context";
        return true;
    }
    auto observation =
        observe(frame, captured, true, m_soul_retreat->awaiting_normal_ack() || m_soul_retreat->handoff_pending());
    if (observation.normal_view) {
        if (acknowledge_normal(observation, evidence_frame)) {
            // This only proves that our panel is closed. An ordinary deployment
            // still needs its existing independent placement verification.
            return false;
        }
        return true;
    }
    auto decision = m_soul_retreat->awaiting_normal_ack() ? m_soul_retreat->abandon(observation)
                                                          : m_soul_retreat->observe(observation);
    if (observation.user_paused || need_exit()) {
        m_soul_retreat->invalidate_input_permission();
        flush_soul_evidence(observation.user_paused ? "selected_user_pause" : "selected_stop");
        // Keep ownership so a later running frame can finish or cancel. Never
        // dismiss the selection or resume a pause introduced by the user.
        diagnose("selected_user_paused_or_exit", observation, decision, frame);
        return true;
    }
    if (decision.action == SummonRetreatAction::None) {
        // OCR failure or an expired analysis grants no input. Reobserve a fresh
        // selected panel before abandoning only our own UI transaction.
        diagnostic_verification = observation;
        const auto cleanup_captured = timestamp();
        evidence_frame = ctrler()->get_image();
        observation = observe(evidence_frame, cleanup_captured, true, true);
        if (observation.normal_view) {
            if (acknowledge_normal(observation, evidence_frame)) {
                return false;
            }
            return true;
        }
        decision = m_soul_retreat->abandon(observation);
        if (observation.user_paused || need_exit()) {
            m_soul_retreat->invalidate_input_permission();
            flush_soul_evidence(observation.user_paused ? "cleanup_user_pause" : "cleanup_stop");
            diagnose("cleanup_user_paused_or_exit", observation, decision, evidence_frame);
            return true;
        }
    }
    if (!m_soul_retreat->authorized(decision.action)) {
        diagnose("selected_action_not_authorized", observation, decision, evidence_frame);
        return true;
    }
    if (decision.action == SummonRetreatAction::RetreatSelection) {
        // The current exact-name selection is already verified. Selecting the
        // tile again or using click_retreat() would introduce extra toggles.
        diagnostic_authorization =
            m_soul_retreat
                ->authorize_input(decision.action, observation, timestamp(), diagnostic_owner_tile, decision.tile);
        if (!diagnostic_authorization->allowed) {
            diagnose("retreat_input_deadline_or_context_rejected", observation, decision, evidence_frame);
            return true;
        }
        const bool accepted = ctrler()->click(m_retreat_button_pos);
        m_soul_retreat->input_result(decision.action, accepted);
        record("retreat_current_selection", observation, accepted, evidence_frame);
        diagnose("retreat_input_receipt", observation, decision, evidence_frame, accepted);
    }
    else if (decision.action == SummonRetreatAction::CancelSelection) {
        diagnostic_authorization =
            m_soul_retreat
                ->authorize_input(decision.action, observation, timestamp(), diagnostic_owner_tile, decision.tile);
        if (!diagnostic_authorization->allowed) {
            diagnose("cancel_input_freshness_or_context_rejected", observation, decision, evidence_frame);
            return true;
        }
        const bool accepted =
            ordinary ? battle::cancellation_input_accepted(
                           cancel_owned_ordinary_occupancy_selection(evidence_frame, observation.observed_ms))
                     : cancel_oper_selection();
        m_soul_retreat->input_result(decision.action, accepted);
        record("cancel_owned_selection", observation, accepted, evidence_frame);
        diagnose("cancel_input_receipt", observation, decision, evidence_frame, accepted);
    }
    return true;
}

bool asst::RoguelikeBattleTaskPlugin::ordinary_occupancy_inspection_enabled() const
{
    return m_config->get_theme() == RoguelikeTheme::BlackFlow && m_soul_observer != nullptr;
}

bool asst::RoguelikeBattleTaskPlugin::ordinary_occupancy_normal_view(const cv::Mat& image) const
{
    return ordinary_occupancy_inspection_enabled() && !m_soul_selection_owned && !need_exit() &&
           !m_waiting_for_manual_resume && !m_soul_observer->paused(image) && m_soul_observer->normal_running(image);
}

bool asst::RoguelikeBattleTaskPlugin::ordinary_occupancy_selected_view(
    const cv::Mat& image,
    const battle::SelectedObjectIdentity& identity) const
{
    return ordinary_occupancy_inspection_enabled() && !m_soul_selection_owned && !need_exit() && !image.empty() &&
           !m_soul_observer->paused(image) && !m_soul_observer->normal_running(image) &&
           !m_soul_observer->battle_end_scene(image).has_value() &&
           (identity.unique || m_soul_observer->retreat_button(image, m_retreat_button_pos));
}

bool asst::RoguelikeBattleTaskPlugin::consume_ordinary_occupancy_selection(
    battle::SelectedObjectObservation observation,
    const cv::Mat& image)
{
    using namespace blackflow;
    if (!ordinary_occupancy_inspection_enabled() || m_soul_selection_owned ||
        !battle::owns_selected_object_request(observation)) {
        return false;
    }
    const auto timestamp = [] {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());
    };
    if (!observation.cancellation.input_attempted) {
        // This stage retains its existing Boss-Alive protection policy;
        // ordinary occupancy must not open a separate reclamation bypass.
        if (m_stage_name == "狂热敬虔") {
            return false;
        }
        // This hook also runs before ordinary cancellation. Only an exact Soul
        // in the current EW's real range can adopt that still-open selection;
        // all other identities keep the original cancellation/negative path.
        const battle::OperNameTag owner { battle::Role::Sniper, "维什戴尔" };
        const auto deployed = m_battlefield_opers.find(owner);
        const auto direction = m_observed_deploy_directions.find(owner);
        const auto elite = m_oper_elite.find(owner.name);
        const bool cooling = std::ranges::any_of(m_cur_deployment_opers, [&](const auto& card) {
            return card.role == owner.role && card.name == owner.name && card.cooling;
        });
        const auto where = m_normal_tile_info.find(observation.requested_tile);
        if (need_exit() || m_waiting_for_manual_resume || image.empty() || !observation.selected_view ||
            !observation.identity.unique || !observation.identity.device || observation.identity.name != "魂灵之影" ||
            observation.identity.id != "token_10035_wisdel_wward" || deployed == m_battlefield_opers.end() || cooling ||
            direction == m_observed_deploy_directions.end() || elite == m_oper_elite.end() || elite->second < 0 ||
            elite->second > 2 || observation.requested_tile == deployed->second || where == m_normal_tile_info.end() ||
            where->second.buildable == battle::LocationType::None ||
            where->second.buildable == battle::LocationType::Invalid ||
            BattleData.get_range(owner.role, owner.name, elite->second) == BattleDataConfig::EmptyRange) {
            return false;
        }
        if (const auto used = m_ordinary_occupancy_recovery_attempts.find(observation.requested_tile);
            used != m_ordinary_occupancy_recovery_attempts.end() && !battle::deployment_retry_allowed(used->second)) {
            // Do not turn a persistent Soul into unlimited placement-budget
            // exemptions. Ordinary verification/cancellation stays available.
            return false;
        }
        battle::DeploymentOper ew;
        ew.role = owner.role;
        ew.name = owner.name;
        const auto range = get_attack_range(ew, direction->second);
        if (std::ranges::find(range, observation.requested_tile - deployed->second) == range.end()) {
            return false;
        }
        SummonRetreatObservation selected;
        selected.battle_key = m_config->status().run_id + ":" + m_stage_name;
        selected.sequence = ++m_soul_sequence;
        selected.observed_ms = observation.observed_ms;
        selected.received_ms = observation.received_ms;
        selected.owner_present = true;
        // The producer's positive selected_view already excluded pause,
        // normal and terminal UI on this exact immutable frame. Reuse that
        // classification instead of spending this same500ms lease twice.
        selected.user_paused = false;
        selected.normal_view = false;
        selected.selection_view = observation.selected_view;
        selected.selected_name = observation.identity.name;
        selected.selected_id = observation.identity.id;
        selected.retreat_button_present = m_soul_observer->retreat_button(image, m_retreat_button_pos);
        selected.selection_request_tile = observation.selection_request_tile;
        auto transaction = std::make_unique<BlackFlowSummonRetreat>(
            selected.battle_key,
            "魂灵之影",
            "token_10035_wisdel_wward",
            deployed->second,
            std::vector<Point> { observation.requested_tile },
            SummonRetreatIntent::ReclaimDeploymentTile);
        const auto decision = transaction->adopt_reclaim_selection(observation, selected, timestamp());
        if (decision.action != SummonRetreatAction::RetreatSelection || need_exit()) {
            return false;
        }
        const auto authority =
            transaction
                ->authorize_input(decision.action, selected, timestamp(), deployed->second, observation.requested_tile);
        if (!authority.allowed) {
            return false;
        }
        // No evidence IO or second click on the cell before the input. The
        // ordinary accepted inspection already owns this exact selected panel.
        const bool accepted = ctrler()->click(m_retreat_button_pos);
        transaction->input_result(decision.action, accepted);
        if (!accepted) {
            // No exemption on a rejected input. The original ordinary owner
            // still performs its freshness-qualified cancel and bounded retry.
            LogWarn << __FUNCTION__ << "Exact Soul reclamation input rejected; retain ordinary failure budget";
            return false;
        }
        m_soul_retreat = std::move(transaction);
        m_soul_selection_owned = true;
        auto info = basic_info_with_what("BlackFlowSoulReclaimFromOrdinarySelection");
        info["details"] = json::object { { "stage", m_stage_name },
                                         { "observed_ms", selected.observed_ms },
                                         { "received_ms", selected.received_ms },
                                         { "checked_ms", authority.checked_ms },
                                         { "requested_tile",
                                           json::array { observation.requested_tile.x, observation.requested_tile.y } },
                                         { "selected_name", selected.selected_name },
                                         { "selected_id", selected.selected_id },
                                         { "input_accepted", accepted },
                                         { "removal_confirmed", false },
                                         { "ordinary_deployment_still_required", true },
                                         { "cancel_before_reclaim", false } };
        SoulEvidenceRecord record;
        record.kind = SoulEvidenceKind::Callback;
        record.payload = std::move(info);
        store_soul_evidence(std::move(record), {}, true);
        return true;
    }
    // The producer already classified this exact captured frame before its
    // cancellation input. Reuse that result without a second CV pass or clock.
    observation.selected_view = observation.selected_view && !image.empty();
    const auto key = m_config->status().run_id + ":" + m_stage_name;
    auto transaction = std::make_unique<BlackFlowSummonRetreat>(
        key,
        "魂灵之影",
        "token_10035_wisdel_wward",
        Point {}, // Ordinary purpose has no owner and never reads this value.
        std::vector<Point> { observation.requested_tile },
        SummonRetreatIntent::ObserveDeploymentOccupancy);
    const auto adopted_ms = timestamp();
    if (!transaction->adopt_ordinary_selection(observation, ++m_soul_sequence, adopted_ms)) {
        return false;
    }
    m_soul_retreat = std::move(transaction);
    m_soul_selection_owned = true;
    LogInfo << __FUNCTION__ << "Ordinary deployment inspection adopted by existing UI lease"
            << observation.requested_tile << observation.identity.name << observation.identity.id << "select accepted"
            << observation.selection_input_accepted << "cancel schema" << observation.cancellation.schema_verified
            << "cancel attempted" << observation.cancellation.input_attempted << "cancel accepted"
            << observation.cancellation.input_accepted << "observed_ms" << observation.observed_ms << "received_ms"
            << observation.received_ms << "adopted_ms" << adopted_ms << "negative qualified"
            << battle::non_soul_occupancy_evidence(observation, "token_10035_wisdel_wward", adopted_ms);
    return true;
}

bool asst::RoguelikeBattleTaskPlugin::complete_blackflow_selection_handoff()
{
    if (need_exit() || !m_soul_selection_owned || !m_soul_retreat || !m_soul_retreat->handoff_pending()) {
        return false;
    }
    const auto intent = m_soul_retreat->intent();
    const auto tile = m_soul_retreat->pending_tile();
    const auto occupied_tile = m_soul_retreat->non_soul_occupied_tile();
    if (!m_soul_retreat->complete_handoff()) {
        return false;
    }
    if (occupied_tile) {
        // This is a negative observation only. Do not turn unrelated
        // unknown tiles into globally forbidden deployment sites.
        m_dynamic_tile_observation[*occupied_tile] = battle::TileAvailability::Blocked;
    }
    m_soul_selection_owned = false;
    m_soul_retreat.reset();
    auto released = basic_info_with_what("BlackFlowSoulUiReleased");
    released["details"] = json::object {
        { "stage", m_stage_name },
        { "intent",
          intent == blackflow::SummonRetreatIntent::ObserveDeploymentOccupancy ? "ordinary_deployment_occupancy"
          : intent == blackflow::SummonRetreatIntent::ReclaimDeploymentTile    ? "reclaim_deployment_tile"
                                                                               : "protect_owner_from_boss" },
        { "non_soul_occupied_tile",
          occupied_tile ? json::array { occupied_tile->x, occupied_tile->y } : json::array {} },
        { "requested_tile", tile ? json::array { tile->x, tile->y } : json::array {} },
        { "fresh_deployment_bar", true },
        { "ordinary_deployment_still_required", true },
        { "removal_confirmed", false },
    };
    blackflow::SoulEvidenceRecord release_record;
    release_record.kind = blackflow::SoulEvidenceKind::Callback;
    release_record.payload = std::move(released);
    store_soul_evidence(std::move(release_record), {}, true);
    return true;
}

void asst::RoguelikeBattleTaskPlugin::store_soul_evidence(
    blackflow::SoulEvidenceRecord record,
    const cv::Mat& frame,
    bool defer)
{
    if (!m_soul_evidence) {
        m_soul_evidence = std::make_unique<blackflow::BlackFlowSoulEvidenceBuffer>();
    }
    if (!m_soul_evidence->try_push(record, frame)) {
        // Only evidence paths reach here, after input or on a rejection. The
        // bounded overflow fallback cannot grant input or rebase a deadline.
        flush_soul_evidence("bounded_capacity_fallback");
        if (!m_soul_evidence->try_push(std::move(record), frame)) {
            LogError << __FUNCTION__ << "SoulEvidenceDrop: record exceeds bounded capacity";
            return;
        }
    }
    if (!defer) {
        flush_soul_evidence("non_transaction_or_paused");
    }
}

void asst::RoguelikeBattleTaskPlugin::flush_soul_evidence(const char* reason) noexcept
{
    if (!m_soul_evidence || m_soul_evidence->size() == 0) {
        return;
    }
    using namespace blackflow;
    const auto result = m_soul_evidence->flush([&](SoulEvidenceRecord& record) {
        try {
            const auto written = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                                std::chrono::steady_clock::now().time_since_epoch())
                                                                .count());
            auto& details = record.kind == SoulEvidenceKind::Diagnostic ? record.payload : record.payload["details"];
            details["evidence_recorded_ms"] = written;
            details["evidence_flush_reason"] = reason;
            if (record.kind != SoulEvidenceKind::Diagnostic) {
                callback(AsstMsg::SubTaskExtraInfo, record.payload);
            }
            LogInfo << __FUNCTION__
                    << (record.kind == SoulEvidenceKind::Diagnostic ? "Soul guard diagnostic" : "Soul evidence")
                    << record.payload.to_string();
            bool saved = true;
            std::error_code error;
            if (!record.json_path.empty()) {
                std::filesystem::create_directories(record.json_path.parent_path(), error);
                std::ofstream output(record.json_path, std::ios::binary);
                if (error || !output) {
                    saved = false;
                }
                else {
                    output << record.payload.format();
                    output.flush();
                    saved = output.good();
                }
            }
            if (!record.png_path.empty()) {
                error.clear();
                std::filesystem::create_directories(record.png_path.parent_path(), error);
                saved = !error && MAA_NS::imwrite(record.png_path, record.frame) && saved;
            }
            if (!saved) {
                LogError << __FUNCTION__ << "SoulEvidenceDrop: evidence write failed"
                         << utils::path_to_utf8_string(record.json_path) << utils::path_to_utf8_string(record.png_path);
            }
            return saved;
        }
        catch (...) {
            LogError << __FUNCTION__ << "SoulEvidenceDrop: evidence sink threw"
                     << utils::path_to_utf8_string(record.json_path);
            return false;
        }
    });
    if (result.dropped != 0) {
        LogError << __FUNCTION__ << "SoulEvidenceDrop summary" << reason << result.dropped << "delivered"
                 << result.delivered;
    }
}
