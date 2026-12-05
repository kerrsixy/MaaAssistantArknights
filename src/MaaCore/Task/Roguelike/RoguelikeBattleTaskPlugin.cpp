#include <regex>

#include "BlackFlow/BlackFlowBattleVariant.h"
#include "BlackFlow/BlackFlowSession.h"
#include "RoguelikeBattleTaskPlugin.h"

#include <chrono>
#include <cmath>

#include <filesystem>
#include <fstream>
#include <future>
#include <ranges>
#include <set>
#include <utility>
#include <vector>

#include "Common/BlackFlowPauseTransition.h"
#include "Config/GeneralConfig.h"
#include "Config/Miscellaneous/BattleDataConfig.h"
#include "Config/Miscellaneous/TilePack.h"
#include "Config/Roguelike/BlackFlow/BlackFlowOpeningDutyCatalog.h"
#include "Config/Roguelike/RoguelikeCopilotConfig.h"
#include "Config/Roguelike/RoguelikeRecruitConfig.h"
#include "Config/Roguelike/RoguelikeTrainingConfig.h"
#include "Config/TaskData.h"
#include "Controller/Controller.h"
#include "MaaUtils/ImageIo.h"
#include "RoguelikeDeploymentBudget.h"
#include "RoguelikeSummonPolicy.h"
#include "Task/ProcessTask.h"
#include "Task/Roguelike/BlackFlow/BlackFlowHunterPreludeController.h"
#include "Task/Roguelike/BlackFlow/BlackFlowSoulEvidenceBuffer.h"
#include "Task/Roguelike/BlackFlow/BlackFlowSummonRetreat.h"
#include "Utils/DebugImageHelper.hpp"
#include "Utils/Logger.hpp"
#include "Utils/WorkingDir.hpp"
#include "Vision/Matcher.h"
#include "Vision/OCRer.h"
#include "Vision/RegionOCRer.h"
#include "Vision/Roguelike/BlackFlow/BlackFlowPauseTransitionAnalyzer.h"
#include "Vision/Roguelike/BlackFlow/BlackFlowSoulObserver.h"

using namespace asst::battle;
using namespace asst::battle::roguelike;

asst::RoguelikeBattleTaskPlugin::RoguelikeBattleTaskPlugin(
    const AsstCallback& callback,
    Assistant* inst,
    std::string_view task_chain,
    const std::shared_ptr<RoguelikeConfig>& roguelike_config_ptr,
    const std::shared_ptr<RoguelikeControlTaskPlugin>& control) :
    AbstractRoguelikeTaskPlugin(callback, inst, task_chain, roguelike_config_ptr, control),
    BattleHelper(inst),
    m_pause_transition(std::make_unique<blackflow::BlackFlowPauseTransition>())
{
}

asst::RoguelikeBattleTaskPlugin::~RoguelikeBattleTaskPlugin()
{
    if (m_soul_retreat) {
        m_soul_retreat->invalidate_input_permission();
    }
    flush_pause_classification("destructor");
    flush_soul_evidence("destructor");
}

bool asst::RoguelikeBattleTaskPlugin::verify(AsstMsg msg, const json::value& details) const
{
    // AbstractTask invokes verify/run synchronously before forwarding the
    // callback. Cache one passive classification here; callbacks and all work
    // stay in _run.
    if (m_pause_transition && m_pause_transition->pending()) {
        const bool process = details.get("subtask", std::string()) == "ProcessTask";
        const bool failed = msg == AsstMsg::SubTaskError || msg == AsstMsg::SubTaskStopped ||
                            msg == AsstMsg::TaskChainError || msg == AsstMsg::TaskChainStopped ||
                            msg == AsstMsg::TaskChainCompleted || msg == AsstMsg::AllTasksCompleted || need_exit();
        const auto task = details.get("details", "task", std::string());
        const bool started = process && msg == AsstMsg::SubTaskStart;
        const auto score = details.get("details", "result", "score", 0.0);
        const bool matched = started && details.get("details", "algorithm", std::string()) == "MatchTemplate" &&
                             std::isfinite(score) && score > 0.0 &&
                             !details.get("details", "result", "template", std::string()).empty();
        if (m_pause_transition->observe_successor(task, started, failed, matched, pause_observation_clock())) {
            return true;
        }
    }
    if (msg != AsstMsg::SubTaskCompleted || details.get("subtask", std::string()) != "ProcessTask") {
        return false;
    }

    if (!RoguelikeConfig::is_valid_theme(m_config->get_theme())) {
        Log.error("Roguelike name doesn't exist!");
        return false;
    }
    const std::string roguelike_name = m_config->get_theme() + "@";
    const std::string& task = details.get("details", "task", "");
    std::string_view task_view = task;
    if (task_view.starts_with(roguelike_name)) {
        task_view.remove_prefix(roguelike_name.length());
    }
    if (task_view == "Roguelike@StartAction" || (!m_resume_stage.empty() && task_view == "Roguelike@BattleResume")) {
        return true;
    }
    else {
        return false;
    }
}

void asst::RoguelikeBattleTaskPlugin::reset_in_run_variables()
{
    flush_pause_classification("run_reset");
}

bool asst::RoguelikeBattleTaskPlugin::load_params(const json::value& params)
{
    invalidate_prepared_primary();
    const auto diagnostics = params.get("blackflow_diagnostics", std::string("normal"));
    m_deployment_drag_diagnostics = diagnostics == "full" || diagnostics == "detailed";
#ifdef ASST_DEBUG
    m_resume_stage = params.get("battle_resume_stage", std::string());
#endif
    return true;
}

bool asst::RoguelikeBattleTaskPlugin::_run()
{
    // A passive successor ack consumes the cached decision exactly once and
    // never re-enters battle initialization or issues a gameplay operation.
    if (m_pause_transition && m_pause_transition->has_decision()) {
        flush_pause_classification();
        return true;
    }

    // This guard spans the entire battle loop, not one Select/observe call.
    // It handles early returns and exceptions without flushing between frames
    // of an owned UI transaction.
    struct EvidenceAtBattleExit
    {
        RoguelikeBattleTaskPlugin& owner;
        bool waiting_successor = false;

        ~EvidenceAtBattleExit()
        {
            if (owner.m_soul_retreat) {
                owner.m_soul_retreat->invalidate_input_permission();
            }
            if (!waiting_successor || owner.need_exit()) {
                owner.flush_pause_classification(owner.need_exit() ? "stop_requested" : "battle_invocation_exit");
            }
            owner.flush_soul_evidence("battle_invocation_exit");
        }
    };

    EvidenceAtBattleExit evidence_at_exit { *this };
    const bool resuming = !m_resume_stage.empty();
    // 进入战斗前位于地图界面，读取「目标生命值」并记录掉血，供判断关卡风险
    {
        RegionOCRer hp_ocr(ctrler()->get_image());
        hp_ocr.set_task_info("Mizuki@Roguelike@HpRecognition");
        const auto hp_res = hp_ocr.analyze();
        const bool hp_ok = hp_res.has_value();
        if (hp_ok) {
            int hp_now = -1;
            // 只在读到 "X/Y" 形式时采信，避免把标签文字当数值
            {
                static const std::regex hp_re(R"((\d{1,2})\s*/\s*(\d{1,2}))");
                std::smatch hp_match;
                const std::string hp_text = hp_ocr.get_result().text;
                if (std::regex_search(hp_text, hp_match, hp_re)) {
                    try {
                        hp_now = std::stoi(hp_match[1].str());
                    }
                    catch (...) {
                        hp_now = -1;
                    }
                }
            }
            if (hp_now > 0 && hp_now <= 30) {
                const int hp_old = m_config->status().hp;
                if (hp_now != hp_old) {
                    Log.info("Roguelike HP changed:", hp_old, "->", hp_now, "loss:", hp_old - hp_now);
                }
                m_config->status().hp = hp_now;
            }
        }
    }
    using namespace std::chrono_literals;
    LogTraceFunction;

    if (!calc_stage_info()) {
        return false;
    }
    if (m_pause_transition) {
        m_pause_transition->begin_battle(m_stage_name + ":" + std::to_string(pause_observation_clock()));
    }
    if (resuming) {
        OCRer paused(ctrler()->get_image());
        paused.set_roi({ 450, 270, 400, 150 });
        paused.set_required({ "PAUSE", "暂停中" });
        if (!paused.analyze()) {
            LogError << "Battle resume requires an observed paused screen";
            m_task_ptr->set_enable(false);
            return false;
        }
        auto ready = basic_info_with_what("BlackFlowBattleResumeReady");
        ready["details"]["stage"] = m_stage_name;
        callback(AsstMsg::SubTaskExtraInfo, ready);
        if (!ctrler()->click(Point { 1200, 50 }) || !sleep(200)) {
            return false;
        }
    }

    if (m_config->get_theme() == RoguelikeTheme::BlackFlow && (m_stage_name == "搏杀" || m_stage_name == "共斗")) {
        LogInfo << "BlackFlow duel preparation is delegated to its observed "
                   "deployment-limit handler";
        return true;
    }

    if (!update_deployment(true)) {
        Log.error("update deployment failed");
        return false;
    }

    cache_oper_elite_status();
    if (m_config->get_theme() == RoguelikeTheme::BlackFlow) {
        auto observer = std::make_unique<blackflow::BlackFlowSoulObserver>();
        std::string error;
        if (observer->load(ResDir.get() / "roguelike/BlackFlow/stage_mechanics/ew_soul_guard", &error)) {
            m_soul_observer = std::move(observer);
        }
        else {
            LogWarn << __FUNCTION__ << "Soul guard unavailable" << error;
        }
    }
    if (m_config->get_theme() == RoguelikeTheme::BlackFlow &&
        !RoguelikeCopilot.get_stage_variant_keys(m_stage_name).empty()) {
        std::uint64_t capture_sequence = 0;
        const auto stamp =
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count();
        const auto directory = UserDir.get() / utils::path("BlackFlowEvidence/predeploy_variant");
        // Keep room for the four fresh captures in this battle.
        utils::filenum_ctrl(directory, 60);
        const auto decision = blackflow::consume_predeploy_battle_variant(
            RoguelikeCopilot,
            m_stage_name,
            resuming || !m_first_deploy || !m_battlefield_opers.empty(),
            m_deploy_plan,
            [&]() {
                const auto sequence = ++capture_sequence;
                if (need_exit() || !ctrler()->screencap(false)) {
                    return blackflow::BattleVariantObservation { .capture_sequence = sequence };
                }
                // Read cache only after this exact screencap succeeded; never
                // promote an old cached frame merely by assigning a new ID.
                const auto frame = ctrler()->get_image_cache();
                auto observation = blackflow::recognize_battle_variant_total(frame, sequence);
                observation.capture_success = true;
                const auto path = directory / utils::path(std::format("{}-{}.png", stamp, sequence));
                observation.frame_path = MAA_NS::path_to_utf8_string(path);
                std::error_code image_error;
                std::filesystem::create_directories(directory, image_error);
                if (!image_error && !frame.empty()) {
                    try {
                        observation.frame_saved = MAA_NS::imwrite(path, frame);
                    }
                    catch (const cv::Exception& error) {
                        LogWarn << __FUNCTION__ << "Predeploy variant frame encoding failed" << error.what();
                    }
                }
                if (!observation.frame_saved) {
                    LogWarn << __FUNCTION__ << "Predeploy variant frame not saved" << observation.frame_path;
                }
                return observation;
            });
        json::array observations;
        for (const auto& item : decision.observations) {
            observations.emplace_back(
                json::object { { "capture_request_sequence", item.capture_sequence },
                               { "physical_capture_success", item.capture_success },
                               { "fresh_matcher_success", item.fresh_success },
                               { "frame_path", item.frame_path },
                               { "frame_saved", item.frame_saved },
                               { "kills", item.kills },
                               { "total", item.total } });
        }
        auto info = basic_info_with_what("BlackFlowBattleVariantSelected");
        info["details"] =
            json::object { { "base_key", m_stage_name },
                           { "selected_key", decision.selected_key },
                           { "reason", decision.reason },
                           { "stable_total",
                             decision.stable_total ? json::value(*decision.stable_total) : json::value(nullptr) },
                           { "variant_applied", decision.applied },
                           { "observations", std::move(observations) },
                           { "capture_budget", 4 },
                           { "capture_source", "Controller::screencap(false)->get_image_cache" },
                           { "saved_frame_matches_HUD_reader_input", true },
                           { "only_deploy_plan_changed", true },
                           { "kills_counter_changed", false },
                           { "selection_locked_for_battle", true },
                           { "actual_deployment_proven", false } };
        callback(AsstMsg::SubTaskExtraInfo, info);
        if (need_exit()) {
            return false;
        }
    }
    speed_up();
    const bool track_battle_progress = m_config->get_theme() == RoguelikeTheme::BlackFlow;
    // Preserve the two-minute recovery interval when the first intervention is delayed by recent progress.
    constexpr auto stall_window = 2min;
    auto start_time = std::chrono::steady_clock::now();
    auto last_progress = start_time;
    int most_kills_observed = 0;
    std::optional<std::chrono::steady_clock::time_point> timeout_recovery;
    cv::Mat image, image_prev;
    while (!need_exit()) {
        const auto iteration_started = std::chrono::steady_clock::now();
        // Flush only after UI ownership was released, before capturing a new
        // ordinary frame. A Select return is not a transaction boundary.
        if (!m_soul_selection_owned) {
            flush_soul_evidence("ui_released_before_capture");
        }
        // 不在战斗场景，且已使用过了干员，说明已经打完了，就结束循环
        const auto captured_ms = pause_observation_clock();
        image = ctrler()->get_image();
        if (!do_once(image, image_prev, captured_ms) &&
            (!m_first_deploy || m_hunter_prelude != nullptr || (m_pause_transition && m_pause_transition->pending()))) {
            break;
        }
        image_prev = std::move(image);

        const auto now = std::chrono::steady_clock::now();
        if (m_waiting_for_manual_resume) {
            const auto paused_duration = now - iteration_started;
            start_time += paused_duration;
            last_progress += paused_duration;
            if (timeout_recovery) {
                *timeout_recovery += paused_duration;
            }
            continue;
        }

        if (track_battle_progress && m_total_kills > 0 && m_kills <= m_total_kills && m_kills > most_kills_observed) {
            most_kills_observed = m_kills;
            last_progress = now;
        }
        const auto duration = now - start_time;
        const bool stalled = !track_battle_progress || now - last_progress >= stall_window;
        if (!timeout_recovery && duration > 8min && stalled) {
            Log.info("Timeout, retreat!");
            // 超时了，一般是某个怪被干员卡住了，一直不结束。
            all_melee_retreat();
            timeout_recovery = std::chrono::steady_clock::now();
        }
        else if (
            timeout_recovery && duration > 10min && stalled &&
            (!track_battle_progress || now - *timeout_recovery >= stall_window)) {
            Log.info("Timeout again, abandon!");
            // 超时撤退了还一直卡着，只能放弃了
            abandon();
            break;
        }
    }
    if (m_soul_retreat) {
        m_soul_retreat->invalidate_input_permission();
    }
    flush_soul_evidence("battle_loop_exit");
    if (m_pause_transition) {
        if (need_exit()) {
            flush_pause_classification("stop_requested");
        }
        else {
            m_pause_transition->battle_loop_left();
            evidence_at_exit.waiting_successor = m_pause_transition->pending();
        }
    }
    // 通知战斗结束，无论成功与否
    auto info = basic_info_with_what("RoguelikeCombatEnd");
    callback(AsstMsg::SubTaskExtraInfo, info);
    return true;
}

bool asst::RoguelikeBattleTaskPlugin::wait_until_start_button_clicked()
{
    const auto task = Task.get<MatchTaskInfo>(m_config->get_theme() + "@Roguelike@WaitForStartButtonClicked");
    if (!task) {
        LogError << __FUNCTION__ << "Missing formation transition recognizer";
        return false;
    }
    const auto start = std::chrono::steady_clock::now();
    const auto timeout = std::chrono::seconds(Config.get_options().battle_start_timeout_seconds);
    while (!need_exit()) {
        if (std::chrono::steady_clock::now() - start >= timeout) {
            LogError << __FUNCTION__ << "Formation transition timed out";
            return false;
        }
        const auto image = ctrler()->get_image();
        if (m_config->get_theme() == RoguelikeTheme::BlackFlow) {
            OCRer leave_prompt(image);
            leave_prompt.set_task_info("BlackFlow@Roguelike@BattleStartEmployLeavePrompt");
            // A normal formation card also contains the operator name. Only
            // warning language proves that the departure dialog is present.
            leave_prompt.set_required({ "离队", "离开", "未编入" });
            if (leave_prompt.analyze()) {
                save_img(utils::path("debug") / utils::path("roguelike"));
                ctrler()->click(Task.get("BlackFlow@Roguelike@BattleStartEmployLeavePrompt")->specific_rect);
                if (!sleep(500)) {
                    return false;
                }
                continue;
            }
        }
        Matcher formation(image);
        formation.set_task_info(task);
        if (!formation.analyze()) {
            // Leaving formation is expected. calc_stage_info subsequently verifies
            // the battle scene.
            return true;
        }
        if (!sleep(250)) {
            return false;
        }
    }
    return false;
}

bool asst::RoguelikeBattleTaskPlugin::calc_stage_info()
{
    LogTraceFunction;

    const std::string resume_stage = std::exchange(m_resume_stage, {});
    if (resume_stage.empty() && !wait_until_start_button_clicked()) {
        return false;
    }
    begin_stage_with_prepared_primary();

    bool calced = false;

    const auto stage_name_task_ptr = Task.get("BattleStageName");
    sleep(stage_name_task_ptr->pre_delay);

    auto start = std::chrono::steady_clock::now();
    const auto timeout = std::chrono::seconds(Config.get_options().battle_start_timeout_seconds);

    while (std::chrono::steady_clock::now() - start < timeout) {
        if (need_exit()) {
            return false;
        }
        std::string text = resume_stage;
        if (text.empty()) {
            RegionOCRer name_analyzer(ctrler()->get_image());
            name_analyzer.set_task_info(stage_name_task_ptr);
            if (!name_analyzer.analyze()) {
                continue;
            }
            text = name_analyzer.get_result().text;
        }
        if (text.empty()) {
            continue;
        }

        static const std::vector<std::string> RoguelikeStageCode = { "ISW-NO",
                                                                     "ISW-DF",
                                                                     "ISW-DU",
                                                                     "ISW-SP",
                                                                     std::string() };
        TilePack::LevelKey stage_key;
        stage_key.name = text;

        for (const std::string& code : RoguelikeStageCode) {
            stage_key.code = code;
            if (!Tile.find(stage_key)) {
                continue;
            }
            calced = true;
            m_stage_name = text;
            m_map_data = TilePack::find_level(stage_key).value_or(Map::Level {});
            auto calc_result = TilePack::calc(m_map_data);
            m_normal_tile_info = std::move(calc_result.normal_tile_info);
            m_side_tile_info = std::move(calc_result.side_tile_info);
            m_retreat_button_pos = calc_result.retreat_button;
            m_skill_button_pos = calc_result.skill_button;
            break;
        }

        if (calced) {
            break;
        }
        std::this_thread::yield();
    }

    if (!calced) {
        callback(AsstMsg::SubTaskExtraInfo, basic_info_with_what("StageInfoError"));
        return false;
    }

    std::optional<CombatData> opt;
    if (m_config->get_mode() == RoguelikeMode::CLP_PDS) {
        opt = RoguelikeCopilot.get_stage_data(m_stage_name + "_collapse");
        if (opt == std::nullopt) {
            opt = RoguelikeCopilot.get_stage_data(m_stage_name);
        }
    }
    else {
        opt = RoguelikeCopilot.get_stage_data(m_stage_name);
    }

    if (opt) {
        m_homes = opt->replacement_home;
        m_allow_to_use_dice = opt->use_dice_stage;
        m_deploy_plan_only = opt->deploy_plan_only;
        m_reserve_deploy_cost = opt->reserve_deploy_cost;
        m_blacklist_location = opt->blacklist_location;
        m_role_order = opt->role_order;
        m_force_deploy_direction = opt->force_deploy_direction;
        m_force_air_defense = AirDefenseData { .stop_blocking_deploy_num = opt->stop_deploy_blocking_num,
                                               .deploy_air_defense_num = opt->force_deploy_air_defense_num,
                                               .ban_medic = opt->force_ban_medic };
        m_deploy_plan = opt->deploy_plan;
        m_retreat_plan = opt->retreat_plan;
        if (opt->hunter_bait_plan) {
            auto opening = std::make_unique<blackflow::BlackFlowHunterPreludeController>();
            std::string error;
            const auto bait_config = RoguelikeCopilot.get_hunter_opening(opt->stage_name);
            if (m_config->get_theme() != RoguelikeTheme::BlackFlow || !bait_config ||
                !opening->prepare(
                    ResDir.get() / "template/Roguelike/BlackFlow/HunterPrelude/manifest.json",
                    ResDir.get() / "roguelike/BlackFlow/stage_mechanics/branch_trap.json",
                    m_map_data,
                    *bait_config,
                    m_config->status().run_id + ":" + m_stage_name,
                    &error)) {
                LogError << __FUNCTION__ << "Hunter opening initialization failed" << error;
                if (check_in_battle()) {
                    pause();
                }
                m_task_ptr->set_enable(false);
                return false;
            }
            m_hunter_prelude = std::move(opening);
        }
    }
    if (m_homes.empty()) {
        for (const auto& [loc, side] : m_normal_tile_info) {
            if (side.key == TilePack::TileKey::Home) {
                m_homes.emplace_back(ReplacementHome { loc, battle::DeployDirection::None });
            }
        }
        m_allow_to_use_dice = true;
        m_role_order = {
            battle::Role::Warrior, battle::Role::Pioneer, battle::Role::Medic,
            battle::Role::Tank,    battle::Role::Sniper,  battle::Role::Caster,
            battle::Role::Support, battle::Role::Special, battle::Role::Drone,
        };
        // 没有作业的关卡原先 stop_blocking_deploy_num 保持 INT_MAX，导致
        // has_deployed_blocking_num >= stop_blocking_deploy_num 永不成立，
        // 高台干员一个都不会下场；第一次阻挡落地后 wait_blocking 又被清掉，
        // 于是整场只部署一个干员，余下敌人直接穿过防线。
        // 这里给出保守默认：第一个阻挡落地后放开高台输出，最多 3 人。
        m_force_air_defense.stop_blocking_deploy_num = 1;
        m_force_air_defense.deploy_air_defense_num = 3;
    }
    else {
        auto homes_pos = m_homes | std::views::transform(&ReplacementHome::location);
        auto invalid_homes_pos =
            homes_pos |
            std::views::filter([&](const auto& home_pos) { return !m_normal_tile_info.contains(home_pos); }) |
            std::views::transform(&Point::to_string);
        if (!invalid_homes_pos.empty()) {
            Log.error("No replacement homes point:", invalid_homes_pos);
        }
        Log.info("replacement home:", homes_pos | std::views::transform(&Point::to_string));
    }

    if (m_homes.empty()) {
        Log.error("Unknown home pos");
        return false;
    }
    m_homes_status.resize(m_homes.size());

    auto cb_info = basic_info_with_what("StageInfo");
    auto& details = cb_info["details"];
    details["name"] = m_stage_name;
    details["size"] = m_side_tile_info.size();
    if (m_config->get_theme() == RoguelikeTheme::BlackFlow) {
        json::array prepared;
        for (const auto& [name, oper] : m_config->status().opers) {
            prepared.emplace_back(
                json::object {
                    { "name", name },
                    { "elite", oper.elite },
                    { "level", oper.level },
                    { "operator_id", oper.preparation.operator_id },
                    { "displayed_skill_levels", oper.preparation.displayed_skill_levels },
                    { "selected_skill", oper.preparation.selected_skill },
                    { "training_source_sequence", oper.preparation.training_sequence },
                    { "selection_source_sequence", oper.preparation.selection_sequence },
                });
        }
        details["current_run_preparation"] = std::move(prepared);
    }
    callback(AsstMsg::SubTaskExtraInfo, cb_info);

    return true;
}

asst::battle::OperPosition asst::RoguelikeBattleTaskPlugin::get_role_position(const battle::Role& role) const
{
    switch (role) {
    case battle::Role::Support:
    case battle::Role::Sniper:
    case battle::Role::Caster:
        return battle::OperPosition::AirDefense;
        break;
    case battle::Role::Pioneer:
    case battle::Role::Warrior:
    case battle::Role::Tank:
        return battle::OperPosition::Blocking;
        break;
    case battle::Role::Medic:
        return m_force_air_defense.ban_medic ? battle::OperPosition::None : battle::OperPosition::AirDefense;
        break;
    case battle::Role::Special:
    case battle::Role::Drone:
    default:
        return battle::OperPosition::None;
        break;
    }
}

asst::battle::OperPosition asst::RoguelikeBattleTaskPlugin::get_oper_position(const battle::OperNameTag& oper) const
{
    const auto position = get_role_position(oper.role);
    if (m_config->get_theme() == RoguelikeTheme::BlackFlow && position == battle::OperPosition::Blocking) {
        const auto props = BattleData.find_first_oper(oper.role, oper.name);
        if (props && props->sub_role == battle::SubRole::Warrior_Liberator) {
            // Skill-dependent blocking cannot establish a permanent defence.
            // The operator remains available to ordinary damage-dealer plans.
            return battle::OperPosition::None;
        }
    }
    return position;
}

bool asst::RoguelikeBattleTaskPlugin::persistent_blocking_available(const battle::OperNameTag& oper) const
{
    const auto props = BattleData.find_first_oper(oper.role, oper.name);
    return props && props->sub_role != battle::SubRole::Unknown &&
           props->sub_role != battle::SubRole::Warrior_Liberator &&
           props->sub_role != battle::SubRole::Pioneer_Bearer &&
           get_role_position(oper.role) == battle::OperPosition::Blocking;
}

void asst::RoguelikeBattleTaskPlugin::cache_oper_elite_status()
{
    const auto& oper_list = m_config->status().opers;
    for (const auto& oper : m_cur_deployment_opers) {
        if (const auto status = oper_list.find(oper.name);
            status != oper_list.end() && status->second.elite >= 0 && status->second.elite <= 2) {
            m_oper_elite.insert_or_assign(oper.name, status->second.elite);
        }
        else {
            m_oper_elite.erase(oper.name);
        }
    }
}

void asst::RoguelikeBattleTaskPlugin::set_position_full(battle::LocationType loc_type, bool full)
{
    switch (loc_type) {
    case battle::LocationType::Melee:
        m_melee_full = full;
        break;
    case battle::LocationType::Ranged:
        m_ranged_full = full;
        break;
    case battle::LocationType::All:
        m_melee_full = full;
        m_ranged_full = full;
        break;
    case battle::LocationType::Invalid:
    case battle::LocationType::None:
    default:
        break;
    }
}

void asst::RoguelikeBattleTaskPlugin::set_position_full(const Point& loc, bool full)
{
    if (auto tile_iter = m_normal_tile_info.find(loc); tile_iter != m_normal_tile_info.end()) {
        set_position_full(tile_iter->second.buildable, full);
    }
}

void asst::RoguelikeBattleTaskPlugin::set_position_full(const battle::DeploymentOper& oper, bool full)
{
    set_position_full(BattleData.get_location_type(oper.role, oper.name), full);
}

bool asst::RoguelikeBattleTaskPlugin::get_position_full(battle::LocationType loc_type) const
{
    switch (loc_type) {
    case battle::LocationType::Melee:
        return m_melee_full;
        break;
    case battle::LocationType::Ranged:
        return m_ranged_full;
        break;
    case battle::LocationType::All:
        return m_melee_full && m_ranged_full;
        break;
    case battle::LocationType::Invalid:
    case battle::LocationType::None:
    default:
        break;
    }
    return false;
}

bool asst::RoguelikeBattleTaskPlugin::get_position_full(const battle::DeploymentOper& oper) const
{
    return get_position_full(BattleData.get_location_type(oper.role, oper.name));
}

bool asst::RoguelikeBattleTaskPlugin::deployment_plan_exhausted(const battle::roguelike::DeployInfoWithRank& plan) const
{
    const auto count = m_plan_deployment_counts.find(plan.plan_index);
    return (count != m_plan_deployment_counts.end() && count->second >= plan.max_deployments) ||
           (m_hunter_prelude && !m_hunter_prelude->allows_plan(plan.plan_index));
}

void asst::RoguelikeBattleTaskPlugin::invalidate_prepared_primary()
{
    m_pending_prepared_primary.reset();
    m_active_prepared_primary.reset();
    m_formation_role_proposal.reset();
}

void asst::RoguelikeBattleTaskPlugin::set_blackflow_session(std::shared_ptr<blackflow::BlackFlowSession> session)
{
    invalidate_prepared_primary();
    m_preparation_session = std::move(session);
}

std::optional<asst::blackflow::PreparationStageContext>
    asst::RoguelikeBattleTaskPlugin::preparation_stage_context() const
{
    return m_preparation_session ? blackflow::current_preparation_stage(
                                       *m_preparation_session,
                                       m_config->account_client(),
                                       m_config->account_uid(),
                                       m_config->status().run_id)
                                 : std::nullopt;
}

void asst::RoguelikeBattleTaskPlugin::publish_formation_role(blackflow::FormationRoleProposal proposal)
{
    const auto current = preparation_stage_context();
    if (current && *current == proposal.stage && proposal.selected_set_verified) {
        m_formation_role_proposal = std::move(proposal);
    }
}

std::optional<asst::blackflow::FormationRoleProposal> asst::RoguelikeBattleTaskPlugin::take_formation_role()
{
    return std::exchange(m_formation_role_proposal, std::nullopt);
}

void asst::RoguelikeBattleTaskPlugin::prepare_primary_from_selection(
    const std::vector<std::string>& names,
    const std::optional<blackflow::FormationRoleProposal>& proposal)
{
    invalidate_prepared_primary();
    blackflow::BlackFlowRecruitmentDutyCatalog catalog;
    catalog.load(
        ResDir.get() / utils::path("roguelike/BlackFlow/recruitment_duties.json"),
        ResDir.get() / utils::path("roguelike/BlackFlow/operator_training.json"),
        ResDir.get() / utils::path("battle_data.json"));
    auto batch = blackflow::build_prepared_primary_components(
        catalog,
        m_config->status(),
        m_config->account_client(),
        m_config->account_uid(),
        names);
    const auto stage = preparation_stage_context();
    const bool role_verified =
        proposal && stage && blackflow::formation_proposal_matches_actual(*proposal, *stage, m_config->status(), names);
    batch.stage = stage;
    if (role_verified) {
        batch.primary_role_candidates = proposal->primary_candidates;
    }
    auto observation = basic_info_with_what("BlackFlowPreparedPrimaryComponents");
    observation["details"] = blackflow::prepared_primary_to_json(batch);
    observation["details"]["calculated_before_start_action"] = true;
    observation["details"]["formation_role_rebuilt_from_actual_skill_page"] = role_verified;
    observation["details"]["formation_proposal_present"] = proposal.has_value();
    std::vector<std::size_t> indices;
    std::size_t legacy = batch.entries.size();
    for (std::size_t i = 0; i < batch.entries.size(); ++i) {
        indices.push_back(i);
        if (batch.entries[i].name == m_config->get_core_char()) {
            legacy = i;
        }
    }
    const auto preference = blackflow::choose_prepared_primary_reference(batch, indices, legacy);
    observation["details"]["reference_reason"] = preference.reason;
    observation["details"]["reference_preference"] =
        preference.preferred ? json::value(batch.entries[*preference.preferred].name) : json::value(nullptr);
    observation["details"]["deployment_geometry_and_DP_pending"] = true;
    callback(AsstMsg::SubTaskExtraInfo, observation);
    if (blackflow::prepared_primary_matches(
            batch,
            m_config->status(),
            m_config->account_client(),
            m_config->account_uid())) {
        m_pending_prepared_primary = std::move(batch);
    }
}

void asst::RoguelikeBattleTaskPlugin::begin_stage_with_prepared_primary()
{
    auto pending = std::exchange(m_pending_prepared_primary, std::nullopt);
    clear();
    if (pending && blackflow::prepared_primary_matches(
                       *pending,
                       m_config->status(),
                       m_config->account_client(),
                       m_config->account_uid())) {
        m_active_prepared_primary = std::move(pending);
    }
}

bool asst::RoguelikeBattleTaskPlugin::prepared_primary_current() const
{
    if (m_config->get_theme() != RoguelikeTheme::BlackFlow || !m_active_prepared_primary ||
        !blackflow::prepared_primary_matches(
            *m_active_prepared_primary,
            m_config->status(),
            m_config->account_client(),
            m_config->account_uid())) {
        return false;
    }
    if (m_active_prepared_primary->stage) {
        const auto current = preparation_stage_context();
        if (!current || *current != *m_active_prepared_primary->stage ||
            (!m_stage_name.empty() && m_stage_name != current->stage_name)) {
            return false;
        }
    }
    return true;
}

std::optional<asst::battle::roguelike::DeployInfoWithRank>
    asst::RoguelikeBattleTaskPlugin::prepared_plan(int plan_index) const
{
    for (const auto& [group, plans] : m_deploy_plan) {
        static_cast<void>(group);
        const auto found = std::ranges::find_if(plans, [&](const auto& p) { return p.plan_index == plan_index; });
        if (found != plans.end()) {
            return *found;
        }
    }
    return std::nullopt;
}

bool asst::RoguelikeBattleTaskPlugin::prepared_runtime_eligible(
    const battle::DeploymentOper& oper,
    Point location,
    battle::DeployDirection direction,
    const std::vector<Point>& targets) const
{
    if (!prepared_primary_current() || oper.cooling || oper.cost <= 0 || targets.empty() ||
        m_battlefield_opers.contains({ oper.role, oper.name }) || m_used_tiles.contains(location) ||
        m_blacklist_location.contains(location) || !deployment_target_allowed(oper, location)) {
        return false;
    }
    const auto observed = m_config->status().opers.find(oper.name);
    const auto elite = m_oper_elite.find(oper.name);
    if (observed == m_config->status().opers.end() || elite == m_oper_elite.end() ||
        elite->second != observed->second.elite ||
        BattleData.get_range(oper.role, oper.name, elite->second) == BattleDataConfig::EmptyRange) {
        return false;
    }
    const auto range = get_attack_range(oper, direction);
    return std::ranges::all_of(targets, [&](const auto& p) {
        return std::ranges::find(range, p - location) != range.end();
    });
}

void asst::RoguelikeBattleTaskPlugin::prioritize_prepared_authored(std::vector<DeployPlanInfo>& candidates)
{
    std::unordered_set<std::size_t> removed;
    std::unordered_set<std::size_t> compared;
    if (prepared_primary_current() && m_prepared_cost_observed && m_cost >= 0) {
        const auto& batch = *m_active_prepared_primary;
        for (std::size_t seed = 0; seed < candidates.size(); ++seed) {
            if (compared.contains(seed)) {
                continue;
            }
            const auto task = prepared_plan(candidates[seed].plan_index);
            if (!task || task->required_attack_tiles.empty()) {
                continue;
            }
            std::vector<std::size_t> task_rows, rows, entries;
            std::unordered_set<std::size_t> unique_entries;
            std::optional<std::size_t> legacy_row;
            std::size_t legacy = batch.entries.size();
            int legacy_cost = -1;
            for (std::size_t i = seed; i < candidates.size(); ++i) {
                const auto& row = candidates[i];
                const auto& first = candidates[seed];
                // Group ranks are preferences within one authored task, not
                // separate tasks. A unit can occur in both a named core group
                // and a later shared group. Keep other sites/tasks untouched.
                if (row.plan_index != first.plan_index || row.placed != first.placed ||
                    row.direction != first.direction || row.preferred_coverage != first.preferred_coverage) {
                    continue;
                }
                compared.emplace(i);
                task_rows.push_back(i);
                const auto oper = std::ranges::find_if(m_cur_deployment_opers, [&](const auto& o) {
                    return o.name == row.oper_name && o.role == row.role;
                });
                const auto e =
                    std::ranges::find_if(batch.entries, [&](const auto& entry) { return entry.name == row.oper_name; });
                if (oper == m_cur_deployment_opers.end() || e == batch.entries.end() ||
                    !prepared_runtime_eligible(
                        *oper,
                        row.placed,
                        resolve_deploy_direction(*oper, row.placed, row.direction),
                        task->required_attack_tiles) ||
                    (!oper->available && !(m_reserve_deploy_cost && deployment_cost_wait_required(*oper, m_cost)))) {
                    continue;
                }
                const auto index = static_cast<std::size_t>(e - batch.entries.begin());
                if (!legacy_row && deployment_requirements_met(*oper, *task)) {
                    legacy_row = i;
                    legacy = index;
                    legacy_cost = oper->cost;
                }
                if (unique_entries.emplace(index).second) {
                    rows.push_back(i);
                    entries.push_back(index);
                }
            }
            if (!legacy_row) {
                continue;
            }
            std::vector<std::size_t> budget_cohort;
            for (std::size_t j = 0; j < entries.size(); ++j) {
                if (candidates[rows[j]].cost > 0 && candidates[rows[j]].cost <= legacy_cost) {
                    budget_cohort.push_back(entries[j]);
                }
            }
            const auto choice = blackflow::choose_prepared_primary_reference(batch, budget_cohort, legacy);
            if (!choice.preferred) {
                continue;
            }
            const auto selected = std::ranges::find(entries, *choice.preferred);
            const auto selected_row = rows[static_cast<std::size_t>(selected - entries.begin())];
            const auto priority = candidates[*legacy_row];
            auto& chosen = candidates[selected_row];
            chosen.rank = priority.rank;
            chosen.oper_order_in_group = priority.oper_order_in_group;
            chosen.prefer_group_order = priority.prefer_group_order;
            chosen.prepared_replacement = true;
            for (const auto row : task_rows) {
                if (row != selected_row) {
                    removed.emplace(row);
                }
            }
            auto receipt = basic_info_with_what("BlackFlowPreparedPrimaryDeploymentChoice");
            receipt["details"] =
                json::object { { "run_id", batch.run_id },
                               { "stage", m_stage_name },
                               { "plan_index", task->plan_index },
                               { "legacy", batch.entries[legacy].name },
                               { "chosen", batch.entries[*choice.preferred].name },
                               { "reason", choice.reason },
                               { "same_plan_site_direction_required_tiles", true },
                               { "reservation_transferred", true },
                               { "legacy_task_rank", priority.rank },
                               { "duplicate_task_rows_removed", static_cast<int>(task_rows.size() - 1) },
                               { "observed_DP", m_cost },
                               { "self_decay_ally_ammo_heal_and_steal_opportunity_cost_not_survival_"
                                 "proof",
                                 true },
                               { "scope", "nonincreasing_DP_first_mode_ground_reference_not_global_strength" } };
            callback(AsstMsg::SubTaskExtraInfo, receipt);
        }
    }
    std::vector<DeployPlanInfo> filtered;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        if (removed.contains(i)) {
            continue;
        }
        const auto& row = candidates[i];
        const auto task = prepared_plan(row.plan_index);
        const auto oper = std::ranges::find_if(m_cur_deployment_opers, [&](const auto& o) {
            return o.name == row.oper_name && o.role == row.role;
        });
        if (task && oper != m_cur_deployment_opers.end() &&
            (row.prepared_replacement || deployment_requirements_met(*oper, *task))) {
            filtered.push_back(row);
        }
    }
    std::stable_sort(filtered.begin(), filtered.end());
    candidates = std::move(filtered);
}

std::optional<asst::battle::DeploymentOper>
    asst::RoguelikeBattleTaskPlugin::prepared_assigned_primary(bool cost_observed) const
{
    if (!prepared_primary_current() || !cost_observed || m_cost < 0 || m_homes.empty()) {
        return std::nullopt;
    }
    const auto& batch = *m_active_prepared_primary;
    // Only an actual selected-set/Skills-verified formation role may replace
    // an absent opening core. This does not change the configured core.
    if (!batch.stage || batch.primary_role_candidates.empty()) {
        return std::nullopt;
    }
    const bool has_blocking = std::ranges::any_of(m_battlefield_opers, [&](const auto& item) {
        return persistent_blocking_available(item.first);
    });
    const bool blocking_waits = std::ranges::any_of(m_cur_deployment_opers, [&](const auto& card) {
        return !card.cooling && persistent_blocking_available({ card.role, card.name }) &&
               !m_battlefield_opers.contains({ card.role, card.name });
    });
    if (!has_blocking && blocking_waits) {
        return std::nullopt;
    }
    std::vector<Point> targets;
    for (const auto& [point, home] : m_blocking_for_home_index) {
        if (home == m_cur_home_index) {
            targets.push_back(point);
        }
    }
    if (targets.empty()) {
        const auto home = m_homes.at(m_cur_home_index).location;
        for (const auto& [point, tile] : m_normal_tile_info) {
            if (tile.key == TilePack::TileKey::Road && std::abs(point.x - home.x) + std::abs(point.y - home.y) == 1) {
                targets.push_back(point);
            }
        }
    }
    std::vector<std::size_t> eligible;
    std::vector<blackflow::ConditionalPrimaryEstimate> components;
    for (const auto& e : batch.entries) {
        components.push_back(e.component);
    }
    for (const auto& card : m_cur_deployment_opers) {
        if (card.cost <= 0 || RoguelikeRecruit.is_oper_excluded(m_config->get_theme(), card.name) ||
            std::ranges::find(batch.primary_role_candidates, card.name) == batch.primary_role_candidates.end()) {
            continue;
        }
        const auto entry = std::ranges::find_if(batch.entries, [&](const auto& e) { return e.name == card.name; });
        const auto location = calc_best_loc(card);
        if (entry != batch.entries.end() && location &&
            prepared_runtime_eligible(card, location->placed, location->direction, targets)) {
            eligible.push_back(static_cast<std::size_t>(entry - batch.entries.begin()));
        }
    }
    const auto chosen = blackflow::choose_initial_primary_reference(components, eligible, std::nullopt);
    if (!chosen.preferred) {
        return std::nullopt;
    }
    const auto card = std::ranges::find_if(m_cur_deployment_opers, [&](const auto& x) {
        return x.name == batch.entries[*chosen.preferred].name;
    });
    return card != m_cur_deployment_opers.end() ? std::optional(*card) : std::nullopt;
}

std::optional<asst::battle::DeploymentOper>
    asst::RoguelikeBattleTaskPlugin::prepared_generic_primary(bool cost_observed) const
{
    if (!prepared_primary_current() || !cost_observed || m_cost < 0 || m_homes.empty()) {
        return std::nullopt;
    }
    const auto& batch = *m_active_prepared_primary;
    const auto legacy =
        std::ranges::find_if(batch.entries, [&](const auto& e) { return e.name == m_config->get_core_char(); });
    const auto core = std::ranges::find_if(m_cur_deployment_opers, [&](const auto& o) {
        return o.name == m_config->get_core_char();
    });
    if (legacy == batch.entries.end() || core == m_cur_deployment_opers.end()) {
        const auto assigned = prepared_assigned_primary(cost_observed);
        return assigned && assigned->available && assigned->cost <= m_cost ? assigned : std::nullopt;
    }
    if (core->cost <= 0) {
        return std::nullopt;
    }
    const bool initial_blocking = std::ranges::any_of(m_battlefield_opers, [&](const auto& entry) {
        return persistent_blocking_available(entry.first);
    });
    if (starting_core_action(*core, m_cost, initial_blocking, false, calc_best_loc(*core).has_value()) ==
        StartingCoreAction::Fallback) {
        // A reference primary preference must not consume the legacy opening
        // fallback intended to establish initial defence or handle a locked core.
        return std::nullopt;
    }
    std::vector<Point> targets;
    for (const auto& [point, home] : m_blocking_for_home_index) {
        if (home == m_cur_home_index) {
            targets.push_back(point);
        }
    }
    if (targets.empty()) {
        const auto home = m_homes.at(m_cur_home_index).location;
        for (const auto& [point, tile] : m_normal_tile_info) {
            if (tile.key == TilePack::TileKey::Road && std::abs(point.x - home.x) + std::abs(point.y - home.y) == 1) {
                targets.push_back(point);
            }
        }
    }
    std::vector<std::size_t> eligible;
    for (const auto& oper : m_cur_deployment_opers) {
        if (oper.cost > core->cost || (!oper.available && oper.name != core->name) ||
            (oper.cost > m_cost && oper.name != core->name) ||
            RoguelikeRecruit.is_oper_excluded(m_config->get_theme(), oper.name)) {
            continue;
        }
        const auto where = calc_best_loc(oper);
        const auto entry = std::ranges::find_if(batch.entries, [&](const auto& e) { return e.name == oper.name; });
        if (where && entry != batch.entries.end() &&
            prepared_runtime_eligible(oper, where->placed, where->direction, targets)) {
            eligible.push_back(static_cast<std::size_t>(entry - batch.entries.begin()));
        }
    }
    const auto choice = blackflow::choose_prepared_primary_reference(
        batch,
        eligible,
        static_cast<std::size_t>(legacy - batch.entries.begin()));
    if (!choice.preferred) {
        return std::nullopt;
    }
    const auto selected = std::ranges::find_if(m_cur_deployment_opers, [&](const auto& o) {
        return o.name == batch.entries[*choice.preferred].name;
    });
    return selected != m_cur_deployment_opers.end() ? std::optional(*selected) : std::nullopt;
}

bool asst::RoguelikeBattleTaskPlugin::starting_core_reserves_site(
    const battle::DeploymentOper& core,
    const battle::roguelike::DeployInfoWithRank& candidate,
    int current_kills,
    const std::string& stage_name) const
{
    if (m_config->get_theme() != "BlackFlow" || core.name.empty() || core.name != m_config->get_core_char() ||
        core.role == battle::Role::Unknown || core.role == battle::Role::Drone) {
        return false;
    }
    const auto& reserved = RoguelikeCopilot.reserved_core_groups(stage_name);
    if (reserved.empty()) {
        return false;
    }
    const auto& names = RoguelikeRecruit.get_group_names(m_config->get_theme());
    const auto groups = RoguelikeRecruit.get_group_ids_of_oper(m_config->get_theme(), { core.role, core.name });
    const battle::roguelike::DeployInfoWithRank* first = nullptr;
    for (const int group : groups) {
        if (std::ranges::find(reserved, names.at(group)) == reserved.end()) {
            continue;
        }
        const auto plans = m_deploy_plan.find(names.at(group));
        if (plans == m_deploy_plan.end()) {
            continue;
        }
        for (const auto& primary : plans->second) {
            if (deployment_plan_exhausted(primary) || current_kills > primary.kill_upper_bound) {
                continue;
            }
            // Temporary occupancy does not release a declared return site.
            // Actual deployment still checks the original exclusive locations.
            auto qualification = primary;
            qualification.exclusive_locations.clear();
            if (!deployment_requirements_met(core, qualification)) {
                continue;
            }
            if (!first || primary.plan_index < first->plan_index) {
                first = &primary;
            }
        }
    }
    return first &&
           (first->location == candidate.location ||
            std::ranges::find(first->exclusive_locations, candidate.location) != first->exclusive_locations.end() ||
            std::ranges::find(candidate.exclusive_locations, first->location) != candidate.exclusive_locations.end());
}

bool asst::RoguelikeBattleTaskPlugin::deployment_requirements_met(
    const battle::DeploymentOper& oper,
    const battle::roguelike::DeployInfoWithRank& plan) const
{
    if (!deployment_hard_requirements_met(oper, plan)) {
        return false;
    }
    if (oper.name != m_config->get_core_char() && !RoguelikeCopilot.reserved_core_groups(m_stage_name).empty()) {
        const auto core = std::ranges::find_if(m_cur_deployment_opers, [&](const auto& current) {
            return current.name == m_config->get_core_char();
        });
        if (core != m_cur_deployment_opers.end() && starting_core_reserves_site(*core, plan, m_kills, m_stage_name)) {
            return false;
        }
    }
    return true;
}

bool asst::RoguelikeBattleTaskPlugin::deployment_hard_requirements_met(
    const battle::DeploymentOper& oper,
    const battle::roguelike::DeployInfoWithRank& plan) const
{
    return deployment_hard_requirements_met(oper, plan, true);
}

bool asst::RoguelikeBattleTaskPlugin::deployment_hard_requirements_met(
    const battle::DeploymentOper& oper,
    const battle::roguelike::DeployInfoWithRank& plan,
    bool check_hunter) const
{
    if (const auto prerequisite = RoguelikeCopilot.deployment_prerequisite(m_stage_name, plan.plan_index)) {
        const auto& condition = prerequisite->get();
        const bool all_match = std::ranges::all_of(condition.all_of, [&](const auto& required) {
            const auto occupied = m_used_tiles.find(required.location);
            // Only verified, currently retained identity-bearing occupancy may
            // satisfy a dependency. Attempt counters and quarantined placements
            // are not evidence that the terrain action completed.
            if (occupied == m_used_tiles.end() || m_blacklist_location.contains(required.location) ||
                m_unverified_deployment_tiles.contains(required.location) ||
                std::ranges::any_of(m_unverified_deployment_attempts, [&](const auto& failed) {
                    return failed.first.second == required.location && failed.second > 0;
                })) {
                return false;
            }
            return occupied->second.role == required.role &&
                   std::ranges::find(required.operator_names, occupied->second.name) != required.operator_names.end();
        });
        if (all_match != condition.matches) {
            return false;
        }
    }
    if (const auto cap = RoguelikeCopilot.maximum_deploy_cost(m_stage_name, plan.plan_index);
        cap && (oper.cost <= 0 || oper.cost > *cap)) {
        // Cost0 also represents OCR failure; a capped opener cannot claim it is
        // proven cheap. Uncapped plans retain their existing behavior.
        return false;
    }
    const auto elite_status = m_oper_elite.find(oper.name);
    if ((plan.minimum_elite > 0 && (elite_status == m_oper_elite.end() || elite_status->second < plan.minimum_elite)) ||
        (!plan.operator_names.empty() &&
         std::ranges::find(plan.operator_names, oper.name) == plan.operator_names.end())) {
        return false;
    }
    if (plan.required_selected_skill != 0) {
        // This is a current selection lease, independent of any physical DPS model.
        // The pending batch is consumed once at stage entry and cleared on reset.
        if (plan.required_selected_skill < 1 || plan.required_selected_skill > 3 || !prepared_primary_current() ||
            !m_active_prepared_primary->stage) {
            return false;
        }
        const auto observed = m_config->status().opers.find(oper.name);
        const auto entry =
            std::ranges::find(m_active_prepared_primary->entries, oper.name, &blackflow::PreparedPrimaryEntry::name);
        if (observed == m_config->status().opers.end() || entry == m_active_prepared_primary->entries.end() ||
            elite_status == m_oper_elite.end() || observed->second.elite != elite_status->second ||
            !blackflow::current_roster_preparation_rank(oper.name, observed->second, plan.required_selected_skill)) {
            return false;
        }
    }
    if (std::ranges::any_of(plan.exclusive_locations, [&](const Point& location) {
            return m_used_tiles.contains(location);
        })) {
        return false;
    }
    if ((plan.exclude_starting_core && oper.name == m_config->get_core_char()) ||
        std::ranges::find(plan.excluded_operator_names, oper.name) != plan.excluded_operator_names.end()) {
        return false;
    }
    if (plan.require_persistent_blocking && !persistent_blocking_available({ oper.role, oper.name })) {
        return false;
    }
    if (plan.minimum_base_block_count > 0) {
        const auto observed = m_config->status().opers.find(oper.name);
        if (elite_status == m_oper_elite.end() || observed == m_config->status().opers.end() ||
            observed->second.elite != elite_status->second) {
            return false;
        }
        const auto capacity =
            RoguelikeTraining.base_block_count(oper.name, elite_status->second, observed->second.level);
        if (!capacity || *capacity < plan.minimum_base_block_count) {
            return false;
        }
    }
    const auto hunter_candidate_allowed = [&] {
        return !check_hunter || !m_hunter_prelude ||
               m_hunter_prelude->candidate_allowed(
                   plan.plan_index,
                   hunter_task_candidate(
                       oper,
                       plan.location,
                       resolve_deploy_direction(oper, plan.location, plan.direction)));
    };
    if (plan.required_attack_tiles.empty() && plan.required_range_tiles.empty()) {
        return hunter_candidate_allowed();
    }
    const auto elite = m_oper_elite.find(oper.name);
    const auto props = BattleData.find_first_oper(oper.role, oper.name);
    if (elite == m_oper_elite.end() || elite->second < 0 || elite->second > 2 || !props ||
        props->sub_role == battle::SubRole::Unknown ||
        BattleData.get_range(oper.role, oper.name, elite->second) == BattleDataConfig::EmptyRange) {
        return false;
    }
    if (!plan.required_attack_tiles.empty() &&
        (props->sub_role == battle::SubRole::Support_Bard ||
         (oper.role == battle::Role::Medic && props->sub_role != battle::SubRole::Medic_IncantationMedic))) {
        return false;
    }
    const auto range = get_attack_range(oper, resolve_deploy_direction(oper, plan.location, plan.direction));
    if (!plan.required_attack_tiles.empty() && m_hunter_prelude &&
        !m_hunter_prelude->attack_range_allowed(plan.plan_index, range)) {
        return false;
    }
    const auto covers = [&](const std::vector<Point>& targets) {
        return std::ranges::all_of(targets, [&](const Point& target) {
            return std::ranges::find(range, target - plan.location) != range.end();
        });
    };
    return covers(plan.required_attack_tiles) && covers(plan.required_range_tiles) && hunter_candidate_allowed();
}

void asst::RoguelikeBattleTaskPlugin::configure_deployed_skill(
    const battle::OperNameTag& oper,
    std::optional<int> plan_index)
{
    const auto& recruit = RoguelikeRecruit.get_oper_info(m_config->get_theme(), oper);
    auto usage = recruit.skill_usage;
    if (plan_index) {
        const auto plan = prepared_plan(*plan_index);
        if (!plan || !plan->allow_auto_skill) {
            usage = battle::SkillUsage::NotUse;
            LogInfo << __FUNCTION__ << "Automatic skill denied for deployment duty" << oper.name << *plan_index;
        }
    }
    m_skill_usage[oper] = usage;
    m_skill_times[oper] = recruit.skill_times;
}

bool asst::RoguelikeBattleTaskPlugin::deployment_cost_wait_required(
    const battle::DeploymentOper& oper,
    int observed_cost)
{
    return !oper.available && !oper.cooling && observed_cost >= 0 && oper.cost > 0 && oper.cost > observed_cost;
}

std::unordered_set<std::string> asst::RoguelikeBattleTaskPlugin::reconcile_returned_blackflow_operators()
{
    std::unordered_set<std::string> returned;
    if (m_config->get_theme() != RoguelikeTheme::BlackFlow) {
        return returned;
    }
    for (const auto& oper : m_cur_deployment_opers) {
        if (!oper.cooling && remove_returned_operator_from_battlefield(oper)) {
            returned.emplace(oper.name);
            m_deployed_time.erase({ oper.role, oper.name });
        }
    }
    return returned;
}

int asst::RoguelikeBattleTaskPlugin::preferred_deployment_coverage(
    const battle::DeploymentOper& oper,
    const battle::roguelike::DeployInfoWithRank& plan) const
{
    const auto elite = m_oper_elite.find(oper.name);
    if (plan.preferred_attack_tiles.empty() || elite == m_oper_elite.end() || elite->second < 0 || elite->second > 2 ||
        BattleData.get_range(oper.role, oper.name, elite->second) == BattleDataConfig::EmptyRange) {
        return 0;
    }
    const auto range = get_attack_range(oper, resolve_deploy_direction(oper, plan.location, plan.direction));
    return static_cast<int>(std::ranges::count_if(plan.preferred_attack_tiles, [&](const Point& target) {
        return std::ranges::find(range, target - plan.location) != range.end();
    }));
}

asst::blackflow::HunterTaskCandidate asst::RoguelikeBattleTaskPlugin::hunter_task_candidate(
    const battle::DeploymentOper& oper,
    Point location,
    battle::DeployDirection direction) const
{
    const auto observed_candidate =
        [&](const battle::DeploymentOper& oper, Point location, battle::DeployDirection direction) {
            blackflow::HunterTaskCandidate candidate;
            candidate.oper = { oper.role, oper.name };
            candidate.location = location;
            candidate.direction = direction;
            const auto observed = m_config->status().opers.find(oper.name);
            const auto elite = m_oper_elite.find(oper.name);
            const auto identity = RoguelikeTraining.unique_identity(oper.name);
            const auto props = BattleData.find_first_oper(oper.role, oper.name);
            if (observed != m_config->status().opers.end() && elite != m_oper_elite.end()) {
                const auto& preparation = observed->second.preparation;
                candidate.operator_id = preparation.operator_id;
                candidate.elite = elite->second;
                candidate.selected_skill = preparation.selected_skill;
                if (candidate.selected_skill >= 1 && candidate.selected_skill <= 3) {
                    candidate.skill_rank = preparation.displayed_skill_levels[candidate.selected_skill - 1];
                }
                candidate.preparation_known = !identity.empty() && props && props->id == identity &&
                                              preparation.operator_id == identity &&
                                              observed->second.elite == elite->second &&
                                              preparation.training_sequence > 0 && preparation.selection_sequence > 0;
            }
            candidate.range = get_attack_range(oper, direction);
            return candidate;
        };
    auto candidate = observed_candidate(oper, location, direction);
    if (!m_hunter_prelude) {
        return candidate;
    }
    std::vector<blackflow::HunterTaskCandidate> projected;
    for (const auto& task : m_hunter_prelude->guard_tasks()) {
        std::set<battle::OperNameTag> seen;
        for (const auto& card : m_cur_deployment_opers) {
            const battle::OperNameTag tag { card.role, card.name };
            if (card.cooling || card.name.empty() || DiceSet.contains(card.name) ||
                RoguelikeRecruit.is_oper_excluded(m_config->get_theme(), card.name) ||
                m_battlefield_opers.contains(tag) ||
                (!card.available && !deployment_cost_wait_required(card, m_cost)) || !seen.insert(tag).second) {
                continue;
            }
            if (!deployment_target_allowed(card, task.location)) {
                continue;
            }
            const auto& group_names = RoguelikeRecruit.get_group_names(m_config->get_theme());
            const auto group_ids = RoguelikeRecruit.get_group_ids_of_oper(m_config->get_theme(), tag);
            const bool authored_eligible = std::ranges::any_of(group_ids, [&](int group) {
                if (group < 0 || static_cast<std::size_t>(group) >= group_names.size()) {
                    return false;
                }
                const auto found = m_deploy_plan.find(group_names[group]);
                return found != m_deploy_plan.end() && std::ranges::any_of(found->second, [&](const auto& plan) {
                           return plan.plan_index == task.plan_index && plan.location == task.location &&
                                  resolve_deploy_direction(card, plan.location, plan.direction) == task.direction &&
                                  deployment_hard_requirements_met(card, plan, false);
                       });
            });
            if (authored_eligible) {
                projected.push_back(observed_candidate(card, task.location, task.direction));
            }
        }
    }
    // Legacy field now means unique qualified identity for a current unfilled
    // Hunter guard task. Ordinary blocker totals never authorize a substitute.
    candidate.sole_persistent_blocker = m_hunter_prelude->guard_identity_required(candidate, projected);
    return candidate;
}

void asst::RoguelikeBattleTaskPlugin::use_hunter_task_skills(const cv::Mat& image)
{
    using UsageMap = std::unordered_map<battle::OperNameTag, battle::SkillUsage>;

    struct RestoreDeniedUsage
    {
        UsageMap& usage;
        std::unordered_map<battle::OperNameTag, std::optional<battle::SkillUsage>> prior;

        ~RestoreDeniedUsage() noexcept
        {
            for (const auto& [tag, value] : prior) {
                if (value) {
                    const auto found = usage.find(tag);
                    if (found != usage.end()) {
                        found->second = *value;
                    }
                }
                else {
                    usage.erase(tag);
                }
            }
        }
    } restore { m_skill_usage, {} };

    for (const auto& [oper, point] : m_battlefield_opers) {
        const auto approved = m_hunter_prelude->active_task(oper);
        const battle::DeploymentOper card { .role = oper.role, .name = oper.name };
        if (approved && m_hunter_prelude->skill_allowed(hunter_task_candidate(card, point, approved->direction))) {
            continue;
        }
        bool matched = false;
        for (auto& [tag, usage] : m_skill_usage) {
            if (tag.name == oper.name && (tag.role == Role::Unknown || tag.role == oper.role)) {
                restore.prior.try_emplace(tag, usage);
                usage = SkillUsage::NotUse;
                matched = true;
            }
        }
        if (!matched) {
            restore.prior.try_emplace(oper, std::nullopt);
            m_skill_usage.emplace(oper, SkillUsage::NotUse);
        }
    }
    // Reuse normal ActivateOnly accounting, retry limits and polling intervals.
    // Only denied skill policies are restored; approved-unit accounting persists.
    use_all_ready_skill(image, SkillButtonIntent::ActivateOnly);
}

bool asst::RoguelikeBattleTaskPlugin::observe_hunter_prelude(const cv::Mat& image, bool normal_battle, bool allow_input)
{
    const auto observed_ms = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
    const auto decision =
        m_hunter_prelude
            ->observe(image, normal_battle && m_in_battle, m_battlefield_opers, m_cur_deployment_opers, observed_ms);
    m_hunter_main_allowed = decision.main_allowed;
    auto info = basic_info_with_what("BlackFlowHunterPrelude");
    info["details"] = json::object {
        { "stage", m_stage_name },
        { "sequence", ++m_hunter_observation_sequence },
        { "kills", m_kills },
        { "cost", m_cost },
        { "main_allowed", decision.main_allowed },
        { "retreat_requested", decision.retreat_bait.has_value() },
        { "observation", decision.diagnostics },
    };
    callback(AsstMsg::SubTaskExtraInfo, info);
    LogInfo << __FUNCTION__ << "Hunter opening observation" << info["details"].to_string();
    const auto directory = UserDir.get() / "BlackFlowEvidence" / "hunter_prelude";
    constexpr int evidence_cleanup_interval = 32;
    if (m_hunter_observation_sequence % evidence_cleanup_interval == 1) {
        // An interval can add at most 32 diagnostic pairs after cleanup.
        utils::filenum_ctrl(directory, 128);
    }
    if (m_hunter_observation_sequence <= 90 || decision.retreat_bait || decision.main_allowed) {
        std::error_code error;
        std::filesystem::create_directories(directory, error);
        if (!error) {
            const auto name = std::to_string(observed_ms) + "-" + std::to_string(m_hunter_observation_sequence);
            std::ofstream(directory / (name + ".json"), std::ios::binary) << info.format();
            MAA_NS::imwrite(directory / (name + ".png"), image);
        }
    }
    if (decision.retreat_bait && allow_input) {
        const bool sent = retreat_oper(*decision.retreat_bait);
        LogInfo << __FUNCTION__ << "Bait withdrawal action" << *decision.retreat_bait << sent;
        return true;
    }
    return false;
}

void asst::RoguelikeBattleTaskPlugin::observe_hunter_after_deployment()
{
    if (!m_hunter_prelude || m_hunter_main_allowed) {
        return;
    }
    // The verified bait can be attacked as soon as deployment completes. Sample
    // the existing visual controller before another full deployment-bar scan.
    // This is a bounded observation burst, never a timed retreat or clearance.
    for (int sample = 0; sample < 3 && !need_exit(); ++sample) {
        if (sample != 0 && !sleep(80)) {
            return;
        }
        const auto image = ctrler()->get_image();
        const bool normal_battle = check_pause_button(image);
        LogInfo << __FUNCTION__ << "Post-deployment hunter observation" << sample << normal_battle;
        // Post-deployment samples precede the next full bar/liveness sync. They
        // must not click an allegedly present bait that already died meanwhile.
        if (observe_hunter_prelude(image, normal_battle, false) || !normal_battle) {
            return;
        }
    }
}

bool asst::RoguelikeBattleTaskPlugin::request_authored_budget_reobservation(
    const battle::DeploymentOper& oper,
    const DeployPlanInfo& plan)
{
    if (m_config->get_theme() != RoguelikeTheme::BlackFlow || !m_reserve_deploy_cost || m_deploy_plan.empty() ||
        oper.role == Role::Drone || is_nameless_deployable(oper.name) || m_soul_selection_owned) {
        return false;
    }
    const auto identity = RoguelikeTraining.unique_identity(oper.name);
    const auto props = BattleData.find_first_oper(oper.role, oper.name);
    blackflow::AuthoredBudgetObservations observed;
    observed.strict_authored = true;
    observed.duty_eligible = deployment_target_allowed(oper, plan.placed) && !m_used_tiles.contains(plan.placed) &&
                             !m_blacklist_location.contains(plan.placed);
    observed.identity_known = !identity.empty() && props && props->id == identity;
    const auto prepared = m_config->status().opers.find(oper.name);
    const auto elite = m_oper_elite.find(oper.name);
    if (prepared != m_config->status().opers.end() && elite != m_oper_elite.end()) {
        const auto& current = prepared->second;
        observed.preparation_valid = current.preparation.operator_id == identity &&
                                     current.preparation.selection_sequence > 0 && current.elite == elite->second &&
                                     RoguelikeTraining.skill_availability(
                                         oper.name,
                                         current.preparation.selected_skill,
                                         current.elite,
                                         current.level) == SkillAvailability::Available;
    }
    observed.already_deployed = m_battlefield_opers.contains({ oper.role, oper.name });
    observed.available = oper.available;
    observed.cooling = oper.cooling;
    observed.card_cost = oper.cost;
    observed.observed_cost = m_cost;
    if (m_authored_budget_reobserver.request(plan.plan_index, observed) !=
        blackflow::AuthoredBudgetReobservation::NeedsReobservation) {
        return false;
    }
    LogInfo << __FUNCTION__
            << "Authored readiness/budget observations need one ordinary "
               "reobservation"
            << oper.name << "plan" << plan.plan_index << "card cost" << oper.cost << "observed cost" << m_cost
            << "same-frame affordability unproven; no deployment input authorized";
    return true;
}

std::vector<asst::RoguelikeBattleTaskPlugin::DeployPlanInfo>
    asst::RoguelikeBattleTaskPlugin::build_prepared_authored_candidates(bool& waiting)
{
    // 构造当前地图的部署指令列表
    std::vector<DeployPlanInfo> deploy_plan_list;
    // 获取当前肉鸽的分组信息[干员组1名称,干员组2名称,...]
    const auto& groups = RoguelikeRecruit.get_group_names(m_config->get_theme());
    // 获取当前肉鸽的分组内排名信息
    // const auto& group_rank = RoguelikeRecruit.get_group_rank(rogue_theme);
    for (const auto& oper : m_cur_deployment_opers) {
        // 骰子等道具永远不在任何 deploy plan 里，直接跳过。
        // 否则每轮循环都会刷一条 "is not in ALL deploy plan"，并且它们还会被当成
        // 候选干员参与后续的部署链判断，干扰正常干员的部署次序。
        if (DiceSet.contains(oper.name) || RoguelikeRecruit.is_oper_excluded(m_config->get_theme(), oper.name)) {
            continue;
        }
        // 地图自带的无名放置物（黑流树海的「工人」）：没有招募信息，只按固定组名匹配。
        // 依据（用户实测）：不先放工人挖开 (4,1)，第 3
        // 手的远程干员会被卡住放不下去。
        if (is_nameless_deployable(oper.name)) {
            if (oper.cooling) {
                LogDebug << "nameless deployable is cooling now.";
                continue;
            }
            // 只认部署栏最右侧那张：地图自带放置物固定排在最后。
            // 不能靠「从左往右数第几张」——部署栏会随选中/费用变化重排，位置索引不可靠；
            // 这里同时要求「没有名字」且「rect.x 最大」，两道条件一起才认为是工人。
            const auto rightmost =
                std::ranges::max_element(m_cur_deployment_opers, [](const auto& lhs, const auto& rhs) {
                    return lhs.rect.x < rhs.rect.x;
                });
            if (rightmost != m_cur_deployment_opers.end() && rightmost->rect.x != oper.rect.x) {
                LogDebug << "nameless card is not the rightmost one, skip" << oper.rect.x << rightmost->rect.x;
                continue;
            }
            static constexpr std::string_view nameless_group = "工人";
            const auto plan_iter = m_deploy_plan.find(std::string(nameless_group));
            if (plan_iter == m_deploy_plan.end()) {
                LogDebug << "nameless deployable but no" << nameless_group << "plan for" << m_stage_name;
                continue;
            }
            for (const auto& info : plan_iter->second) {
                if (deployment_plan_exhausted(info) || m_kills < info.kill_lower_bound ||
                    m_kills > info.kill_upper_bound || !deployment_hard_requirements_met(oper, info)) {
                    continue;
                }
                DeployPlanInfo deploy_plan;
                deploy_plan.role = oper.role;
                deploy_plan.oper_name = oper.name;
                deploy_plan.oper_order_in_group = 0;
                deploy_plan.rank = info.rank;
                deploy_plan.plan_index = info.plan_index;
                deploy_plan.prefer_group_order = info.prefer_group_order;
                deploy_plan.placed = info.location;
                deploy_plan.direction = info.direction;
                deploy_plan.cost = oper.cost;
                deploy_plan_list.emplace_back(deploy_plan);
                Log.info("    deploy plan for nameless deployable", deploy_plan.placed);
            }
            continue;
        }
        // 干员冷却中
        if (oper.cooling) {
            LogDebug << "operator" << oper.name << "is cooling now.";
            continue;
        }

        const battle::OperNameTag oper_tag { oper.role, oper.name };
        // 获取招募信息
        const auto& recruit_info = RoguelikeRecruit.get_oper_info(m_config->get_theme(), oper_tag);
        // 获取会用到该干员的干员组[干员组1序号,干员组2序号,...]
        std::vector<int> group_ids = RoguelikeRecruit.get_group_ids_of_oper(m_config->get_theme(), oper_tag);

        bool is_in_group = false;
        for (const auto& group_id : group_ids) {
            // 当前干员组名,string类型
            std::string group_name = groups[group_id];
            LogDebug << m_stage_name << "group_name" << group_name;
            if (m_deploy_plan.contains(group_name)) {
                is_in_group = true;
                for (const auto& info : m_deploy_plan[group_name]) {
                    if (deployment_plan_exhausted(info)) {
                        continue;
                    }
                    if (!deployment_hard_requirements_met(oper, info)) {
                        continue;
                    }
                    if (m_kills < info.kill_lower_bound) {
                        LogDebug << "    deploy info" << oper.name << "in group" << group_name << "is waiting.";
                        waiting = waiting || deployment_requirements_met(oper, info);
                        continue;
                    }
                    if (m_kills > info.kill_upper_bound) {
                        // 已经过期的部署指令不能阻止后续指令或通用部署。
                        continue;
                    }

                    DeployPlanInfo deploy_plan;
                    deploy_plan.role = oper.role;
                    deploy_plan.oper_name = oper.name;
                    // deploy_plan.oper_priority = recruit_info.recruit_priority;
                    // deploy_plan.oper_order_in_group =
                    // recruit_info.order_in_group.at(group_id);

                    deploy_plan.oper_order_in_group =
                        recruit_info.order_in_group.empty() ? INT_MAX : recruit_info.order_in_group.at(group_id);
                    deploy_plan.rank = info.rank;
                    deploy_plan.plan_index = info.plan_index;
                    deploy_plan.preferred_coverage = preferred_deployment_coverage(oper, info);
                    deploy_plan.prefer_group_order = info.prefer_group_order;
                    deploy_plan.placed = info.location;
                    deploy_plan.direction = info.direction;
                    // 带上部署费用，供同 rank 同位次时按低费优先排序使用。
                    // oper.cost 来自待部署区卡片上的费用数字识别，识别失败时为 0。
                    deploy_plan.cost = oper.cost;
                    deploy_plan_list.emplace_back(deploy_plan);
                    LogDebug << "    deploy info" << deploy_plan.oper_name << "is No. "
                             << deploy_plan.oper_order_in_group + 1 << "in group" << group_name
                             << ", with deploy command rank" << deploy_plan.rank;
                }
            }
            else {
                LogDebug << m_stage_name << "group_name" << group_name << "operator" << oper.name
                         << "is not in the deploy plan.";
            }
        }
        if (!is_in_group) {
            LogTrace << m_stage_name << "operator" << oper.name << "is not in ALL deploy plan.";
        }
    }
    // 用稳定排序而不是 std::sort：当两个条目 rank
    // 与组内排名都相同时（同一落点可被 多个干员匹配），稳定排序保证仍然尊重
    // m_cur_deployment_opers 的原始顺序， 配合 operator<
    // 里的费用比较，行为可预测。
    std::stable_sort(deploy_plan_list.begin(), deploy_plan_list.end());
    prioritize_prepared_authored(deploy_plan_list);
    return deploy_plan_list;
}

asst::blackflow::AuthoredPlanResult asst::RoguelikeBattleTaskPlugin::do_best_deploy(bool allow_soul_inspection)
{
    Log.info("deploy diag: cur_opers", m_cur_deployment_opers.size(), "homes", m_homes.size());
    LogTraceFunction;
    Log.info("m_kills", m_kills);

    bool is_success = false;
    for (const auto& info : m_retreat_plan) {
        if (m_kills >= info.kill_lower_bound && m_kills <= info.kill_upper_bound) {
            if (m_used_tiles.contains(info.location)) {
                retreat_oper(info.location);
                Log.info("retreat operator");
                return blackflow::AuthoredPlanResult::Handled;
            }
        }
    }
    Log.debug("No operator needs to be retreated.");
    auto deploy_plan_list = build_prepared_authored_candidates(is_success);
    // 排序结果必须可见：否则「低费优先」是否真的生效只能靠 best deploy 反推，
    // 而同 rank 多条记录混在一起时根本看不出谁排在前面。
    for (size_t i = 0; i < deploy_plan_list.size() && i < 3; ++i) {
        Log.info(
            "    deploy order #",
            i + 1,
            deploy_plan_list[i].oper_name,
            "rank",
            deploy_plan_list[i].rank,
            "cost",
            deploy_plan_list[i].cost);
    }
    // 部署位预留策略：记录「优先级更高但费用不足」的待命项，
    // 非开局阶段遇到优先级更低的项时先跳过，把部署位留给待命项。
    const DeployPlanInfo* best_waiting_plan = nullptr;
    const bool early_phase = m_kills < 30;
    // 保命优先：场上还没有医疗时，医疗干员不参与「留位」跳过，费用一够就下。
    // 依据（用户实测）：领地意识等图有远程/爆炸原石虫，没有医疗时前期就会漏怪。
    bool need_medic = true;
    for (const auto& [tag, _] : m_deployed_time) {
        if (tag.role == battle::Role::Medic) {
            need_medic = false;
            break;
        }
    }

    for (const auto& deploy_plan : deploy_plan_list) {
        if (!m_used_tiles.contains(deploy_plan.placed) &&
            !m_blacklist_location.contains(deploy_plan.placed) /* 判断该位置是否已被占据 */) {
            const auto oper_it = std::ranges::find_if(m_cur_deployment_opers, [&](const auto& oper) {
                return oper.role == deploy_plan.role && oper.name == deploy_plan.oper_name;
            });
            if (oper_it == m_cur_deployment_opers.end()) {
                continue;
            }
            // An impossible target cannot reserve cost ahead of a viable fallback.
            if (!deployment_target_allowed(*oper_it, deploy_plan.placed) &&
                !is_nameless_deployable(deploy_plan.oper_name)) {
                continue;
            }
            if (!oper_it->available) {
                const bool cost_wait = deployment_cost_wait_required(*oper_it, m_cost);
                LogInfo << __FUNCTION__ << "Deployment card unavailable" << deploy_plan.oper_name << "rank"
                        << deploy_plan.rank << "card cost" << oper_it->cost << "observed cost" << m_cost << "cost wait"
                        << cost_wait;
                if (cost_wait && (best_waiting_plan == nullptr || deploy_plan < *best_waiting_plan)) {
                    best_waiting_plan = &deploy_plan;
                }
                if (!cost_wait && request_authored_budget_reobservation(*oper_it, deploy_plan)) {
                    // No input or plan progress. The next outer iteration obtains
                    // another ordinary image after these iterators are destroyed.
                    return blackflow::AuthoredPlanResult::Reobserve;
                }
                continue;
            }
            // 但也不能一味等：场上人数不足 3 时先把人放下，否则前期就漏怪。
            if ((m_reserve_deploy_cost ||
                 (!is_nameless_deployable(deploy_plan.oper_name) && !early_phase && m_used_tiles.size() >= 3)) &&
                best_waiting_plan != nullptr && *best_waiting_plan < deploy_plan &&
                !(!m_reserve_deploy_cost && need_medic && deploy_plan.role == battle::Role::Medic)) {
                LogInfo << __FUNCTION__ << "Reserve deployment cost" << deploy_plan.oper_name << "rank"
                        << deploy_plan.rank << "waiting for" << best_waiting_plan->oper_name << "rank"
                        << best_waiting_plan->rank;
                continue;
            }
            if (allow_soul_inspection && m_soul_observer && oper_it->role != battle::Role::Drone &&
                !is_nameless_deployable(oper_it->name) && observe_blackflow_souls(deploy_plan.placed)) {
                return blackflow::AuthoredPlanResult::Handled;
            }
            if (need_exit()) {
                return blackflow::AuthoredPlanResult::Handled;
            }
            const auto direction = resolve_deploy_direction(*oper_it, deploy_plan.placed, deploy_plan.direction);
            if (!deploy_oper(deploy_plan.role, deploy_plan.oper_name, deploy_plan.placed, direction)) {
                LogWarn << __FUNCTION__ << "Deployment action failed" << deploy_plan.oper_name << deploy_plan.placed;
                return blackflow::AuthoredPlanResult::Handled;
            }
            ++m_plan_deployment_counts[deploy_plan.plan_index];
            battle::OperNameTag oper_tag { deploy_plan.role, deploy_plan.oper_name };
            if (m_hunter_prelude) {
                m_hunter_prelude->deployed(deploy_plan.plan_index, oper_tag, deploy_plan.placed);
            }
            // 预设部署也必须登记到防线追踪，退场后才能触发紧急补位。
            if (!m_homes.empty()) {
                const auto previous_home = m_cur_home_index;
                const auto nearest = std::ranges::min_element(m_homes, [&](const auto& lhs, const auto& rhs) {
                    const auto distance = [&](const auto& home) {
                        return std::abs(home.location.x - deploy_plan.placed.x) +
                               std::abs(home.location.y - deploy_plan.placed.y);
                    };
                    return distance(lhs) < distance(rhs);
                });
                m_cur_home_index = static_cast<size_t>(std::distance(m_homes.begin(), nearest));
                postproc_of_deployment_conditions(*oper_it, deploy_plan.placed, direction);
                m_cur_home_index = previous_home;
            }
            // 防止滑动丢失(有些物体比如鸟笼没有方向),点一下右下角费用那里
            asst::BattleHelper::cancel_oper_selection();
            // 开始计时
            auto deployed_time = std::chrono::steady_clock::now();
            m_deployed_time.insert_or_assign(oper_tag, deployed_time);
            // 获取技能用法和使用次数
            configure_deployed_skill(oper_tag, deploy_plan.plan_index);
            Log.info("    best deploy is", deploy_plan.oper_name, "with rank", deploy_plan.rank);
            observe_hunter_after_deployment();
            return blackflow::AuthoredPlanResult::Handled;
        }
    }
    if (m_reserve_deploy_cost && best_waiting_plan != nullptr) {
        // A validated shortage owns this strict authored budget. No placement,
        // input retry or plan progress is claimed; the next normal frame must
        // revalidate identity, target, range, cooldown, expiry and affordability.
        return blackflow::AuthoredPlanResult::WaitingForCost;
    }
    return is_success ? blackflow::AuthoredPlanResult::Handled : blackflow::AuthoredPlanResult::NoAction;
}

bool asst::RoguelikeBattleTaskPlugin::authored_dispatch_blocks_generic(bool urgent_home, bool allow_soul_inspection)
{
    // Preserve the existing hybrid urgent-home bypass. Authored-only stages
    // retain their own policy even for urgent homes.
    if (!m_deploy_plan_only && urgent_home) {
        return false;
    }
    const auto planned = do_best_deploy(allow_soul_inspection);
    if (planned == blackflow::AuthoredPlanResult::Handled) {
        m_first_deploy = false;
    }
    return m_deploy_plan_only || planned != blackflow::AuthoredPlanResult::NoAction;
}

// 漏怪 / 崩盘诊断。
// 依据：
//   1)《敌人机制与 MAA 可观测性盘点》§4：战斗内可观测项只有「已击杀 / 敌人总数
//   / 费用」，
//      敌人血量、攻击类型（物理/法术/真实/元素）、攻击范围、元素损伤条、以及「村民」这类
//      中立单位全部不可读；因此元素损伤、村民扣血、精英/领袖识别在本架构下无法做反应式判断。
//   2)《水月肉鸽全地图机制盘点》§5：漏怪集中在窄图与多蓝门图的早期费用真空期。
// 实现取舍：本轮只「把看不见的变成看得见」，不在战斗内做任何会自动改变部署行为的判断，
//      以免在冲 N8 的过程中引入回归。心跳 30
//      秒一条、停滞告警每场最多一次，日志量可控。
bool asst::RoguelikeBattleTaskPlugin::consume_goal_life_observation(const blackflow::GoalLifeObservation& observed)
{
    if (m_config->get_theme() != RoguelikeTheme::BlackFlow || !observed.hud_verified || !observed.life ||
        *observed.life < 0 || *observed.life > 999 || (!observed.ocr_performed && !observed.cache_hit) ||
        observed.score < 0.92 || m_diag_last_goal_life == observed.life) {
        return false;
    }
    if (observed.raw_digits.empty() || observed.raw_digits.size() > 3 ||
        !std::ranges::all_of(observed.raw_digits, [](unsigned char c) { return c >= '0' && c <= '9'; }) ||
        std::stoi(observed.raw_digits) != *observed.life) {
        return false;
    }
    const auto previous = m_diag_last_goal_life;
    m_diag_last_goal_life = observed.life;
    auto info = basic_info_with_what("BlackFlowBattleGoalLifeObserved");
    info["details"] = json::object {
        { "stage", m_stage_name },
        { "run_id", m_config->status().run_id },
        { "life", *observed.life },
        { "previous_life", previous ? json::value(*previous) : json::value(nullptr) },
        { "delta_from_previous_observation",
          previous ? json::value(*observed.life - *previous) : json::value(nullptr) },
        { "source", "existing_frame_top_goal_life_roi" },
        { "anchor_task", observed.anchor_task },
        { "number_roi",
          json::array { observed.number_roi.x,
                        observed.number_roi.y,
                        observed.number_roi.width,
                        observed.number_roi.height } },
        { "raw_digits", observed.raw_digits },
        { "recognition_reason", observed.reason },
        { "score", observed.score },
        { "roi_cache_hit", observed.cache_hit },
        { "ocr_performed", observed.ocr_performed },
        { "ocr_attempt", observed.ocr_attempt },
        { "independent_capture_proven", false },
        { "extra_screenshot_requested", false },
        { "exploration_hp_written", false },
        { "strategy_input_changed", false },
        { "death_or_leak_cause_known", false },
    };
    LogInfo << __FUNCTION__ << "Goal life observation" << *observed.life << "ROI cached" << observed.cache_hit;
    callback(AsstMsg::SubTaskExtraInfo, info);
    return true;
}

void asst::RoguelikeBattleTaskPlugin::diagnose_battle_progress()
{
    const auto now = std::chrono::steady_clock::now();

    // 击杀数回退说明已进入新的一场战斗，重置统计窗口
    if (m_kills < m_diag_last_kills) {
        m_diag_battle_start = now;
        m_diag_last_kill_time = now;
        m_diag_last_kills = m_kills;
        m_diag_last_heartbeat = -1;
        m_diag_stall_warned = false;
        return;
    }
    if (m_diag_battle_start == std::chrono::steady_clock::time_point {}) {
        m_diag_battle_start = now;
        m_diag_last_kill_time = now;
    }
    if (m_kills != m_diag_last_kills) {
        m_diag_last_kills = m_kills;
        m_diag_last_kill_time = now;
        m_diag_stall_warned = false;
    }

    const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - m_diag_battle_start).count();
    const auto stalled = std::chrono::duration_cast<std::chrono::seconds>(now - m_diag_last_kill_time).count();

    // 心跳：每 30 秒一条，记录 地图 / 已用时间 / 已击杀 / 总数 / 剩余 / 费用
    if (elapsed >= 30 && static_cast<int>(elapsed / 30) != m_diag_last_heartbeat) {
        m_diag_last_heartbeat = static_cast<int>(elapsed / 30);
        Log.info("battle_progress", m_stage_name, "elapsed", elapsed, "kills", m_kills);
        Log.info(
            "battle_progress",
            m_stage_name,
            "total",
            m_total_kills,
            "remain",
            m_total_kills - m_kills,
            "cost",
            m_cost);
    }

    // 停滞告警：45 秒没有任何击杀，基本等价于「打不动 / 已经漏怪 / 输出不足」
    if (!m_diag_stall_warned && elapsed >= 45 && stalled >= 45) {
        m_diag_stall_warned = true;
        Log.warn(
            "battle_stalled",
            m_stage_name,
            "no_kill_for",
            stalled,
            "s",
            "kills",
            m_kills,
            "total",
            m_total_kills,
            "cost",
            m_cost);
    }
}

bool asst::RoguelikeBattleTaskPlugin::do_once(cv::Mat& image, const cv::Mat& image_prev, std::int64_t captured_ms)
{
    if (need_exit()) {
        if (m_soul_retreat) {
            m_soul_retreat->invalidate_input_permission();
        }
        flush_soul_evidence("stop_requested");
        flush_pause_classification("stop_requested");
        return false;
    }
    if (m_soul_selection_owned && m_soul_observer) {
        if (const auto terminal = m_soul_observer->battle_end_scene(image)) {
            if (m_soul_retreat) {
                m_soul_retreat->invalidate_input_permission();
            }
            flush_soul_evidence("positive_battle_end");
            auto info = basic_info_with_what("BlackFlowSoulUiBattleEnded");
            info["details"] = json::object {
                { "stage", m_stage_name },
                { "positive_local_result_task", *terminal },
                { "first_ending_clear_proven", false },
            };
            callback(AsstMsg::SubTaskExtraInfo, info);
            m_soul_selection_owned = false;
            m_soul_retreat.reset();
            // Return to the existing reward/settlement chain. A local battle
            // result is not an exploration victory or a certified empty tile.
            return false;
        }
    }
    // 每 5 秒输出一次战斗状态快照，定位漏怪时的可用兵力
    {
        static auto last_snap = std::chrono::steady_clock::now();
        const auto now_ts = std::chrono::steady_clock::now();
        if (now_ts - last_snap >= std::chrono::seconds(5)) {
            last_snap = now_ts;
            Log.info("battle snap: avail", m_cur_deployment_opers.size(), "kills", m_kills);
        }
    }

    // Goal life is visible beside the top HUD gate. Read this existing frame
    // for diagnostics only; never update exploration HP or drive battle input.
    // A selected Soul owns a short input lease. Defer this diagnostic-only
    // HUD read until release; the positive terminal and pause guards remain.
    if (m_config->get_theme() == RoguelikeTheme::BlackFlow && m_soul_observer && !m_soul_selection_owned) {
        consume_goal_life_observation(m_soul_observer->goal_life(image));
    }

    thread_local auto prev_frame_time = std::chrono::steady_clock::time_point {};
    static const auto min_frame_interval =
        std::chrono::milliseconds(Config.get_options().roguelike_fight_screencap_interval);
    const auto frame_interval = m_hunter_prelude && !m_hunter_main_allowed
                                    ? std::min(min_frame_interval, std::chrono::milliseconds(200))
                                    : min_frame_interval;

    // prevent our program from consuming too much CPU
    if (const auto now = std::chrono::steady_clock::now(); prev_frame_time > now - frame_interval) [[unlikely]] {
        Log.debug("Sleeping for framerate limit");
        std::this_thread::sleep_for(frame_interval - (now - prev_frame_time));
    }

    prev_frame_time = std::chrono::steady_clock::now();

    bool transition_frame_observed = false;
    bool official_running = false;
    bool normal_running = false;
    const auto observe_transition = [&](bool paused) {
        normal_running = !paused && m_soul_observer && m_soul_observer->normal_running(image);
        auto facts =
            blackflow::analyze_pause_transition_frame(image, captured_ms, paused, official_running, normal_running);
        facts.selected_ui_owned = m_soul_selection_owned;
        transition_frame_observed = true;
        if (facts.banner) {
            facts.banner_file = save_pause_transition_frame(image, "complete-banner");
        }
        facts.received_ms = pause_observation_clock();
        if (m_pause_transition) {
            m_pause_transition->observe(facts);
            flush_pause_classification();
        }
        return facts;
    };
    if (m_config->get_theme() == RoguelikeTheme::BlackFlow) {
        Matcher running(image);
        running.set_task_info("BattleOfficiallyBegin");
        official_running = running.analyze().has_value();
        const bool soul_guard_paused = m_soul_observer && m_soul_observer->paused(image);
        bool paused_ui = soul_guard_paused;
        if (!official_running && !paused_ui) {
            OCRer paused(image);
            paused.set_roi({ 450, 270, 400, 150 });
            paused.set_required({ "PAUSE", "暂停中" });
            paused_ui = paused.analyze().has_value();
        }
        if (paused_ui) {
            // Preserve all pause protection; neither classification resumes nor
            // cancels the player's panel. Pending observations also own no UI.
            if (m_soul_retreat) {
                m_soul_retreat->invalidate_input_permission();
            }
            flush_soul_evidence("positive_pause_ui");
            auto facts = observe_transition(true);
            if (!m_waiting_for_manual_resume) {
                const auto file = save_pause_transition_frame(image, "pause-ui");
                json::value details = json::object {
                    { "stage", m_stage_name },
                    { "waiting_for_resume", true },
                    { "origin", "unknown" },
                    { "pause_glyph_observed", soul_guard_paused },
                    { "image_saved", !file.empty() },
                    { "image_file", file },
                    { "last_observed_kills", m_kills },
                    { "last_observed_total_kills", m_total_kills },
                    { "automation_resumed_pause", false },
                };
                facts.received_ms = pause_observation_clock();
                if (m_pause_transition && m_pause_transition->begin_pause(facts, details)) {
                    auto info = basic_info_with_what("BlackFlowBattlePausePending");
                    info["details"] = m_pause_transition->pending_details();
                    callback(AsstMsg::SubTaskExtraInfo, info);
                }
                flush_pause_classification();
            }
            m_waiting_for_manual_resume = true;
            if (m_hunter_prelude && !m_hunter_main_allowed) {
                observe_hunter_prelude(image, false);
            }
            return true;
        }
        const bool observe_end =
            m_waiting_for_manual_resume ||
            (m_pause_transition && (m_pause_transition->pending() || m_pause_transition->has_banner())) ||
            (m_total_kills > 0 && m_kills >= m_total_kills - 1);
        if (observe_end) {
            const auto facts = observe_transition(false);
            if (m_pause_transition && m_pause_transition->pending()) {
                // Only a proven ending candidate may leave on HUD disappearance;
                // the original outer result ack still decides classification.
                return facts.hud_known;
            }
            if (m_waiting_for_manual_resume && !facts.strong_running) {
                // An ordinary pause remains protected through black/unknown UI.
                // Absence of a glyph or HUD is never a passive resume/end ack.
                return !(m_soul_observer && m_soul_observer->battle_end_scene(image).has_value());
            }
            if (facts.banner || (m_pause_transition && m_pause_transition->has_banner() && !facts.strong_running)) {
                return facts.hud_known;
            }
        }
        if (m_waiting_for_manual_resume) {
            LogInfo << __FUNCTION__
                    << "Observed strong running view after pause without automation "
                       "input";
            m_waiting_for_manual_resume = false;
            // Resume ordinary automation from the next natural capture, without
            // issuing input from this classification/recovery frame.
            return true;
        }
    }

    // A pending verified-token selection owns this UI transaction. Skill input
    // must not change that selection before it is committed or cancelled.
    const bool yielding_soul_ui = m_soul_selection_owned;
    if (yielding_soul_ui && observe_blackflow_souls(std::nullopt, &image)) {
        return true;
    }
    if (need_exit()) {
        return false;
    }
    check_drone_tiles();

    std::unordered_set<std::string> pre_cooling;
    for (const auto& oper : m_cur_deployment_opers) {
        if (oper.cooling && !oper.name.empty()) {
            pre_cooling.emplace(oper.name);
            m_deployed_time.erase({ oper.role, oper.name });
        }
    }

    auto pre_battlefield = m_battlefield_opers;
    for (const auto& [oper_tag, loc] : pre_battlefield) {
        const auto& oper_info = RoguelikeRecruit.get_oper_info(m_config->get_theme(), oper_tag);
        auto iter = m_deployed_time.find(oper_tag);
        if (!yielding_soul_ui && iter != m_deployed_time.end() && oper_info.auto_retreat > 0) {
            if (std::chrono::steady_clock::now() - m_deployed_time.at(oper_tag) >=
                oper_info.auto_retreat * std::chrono::seconds(1)) {
                // 时间到了就撤退
                asst::BattleHelper::retreat_oper(oper_tag.role, oper_tag.name);
                m_deployed_time.erase(oper_tag);
            }
        }
    }
    pre_battlefield = m_battlefield_opers;

    if (!update_deployment(false, image, true)) {
        if (yielding_soul_ui) {
            LogInfo << __FUNCTION__ << "Retain Soul UI handoff until card recognition completes";
            return !need_exit();
        }
        return check_in_battle(image);
    }
    // A freshly recognized ordinary card is no longer a deployed entity, even
    // when a forced return resets its cooldown. This does not prove unlock.
    auto returned_operators = reconcile_returned_blackflow_operators();
    const bool cost_observed = update_cost(image, image_prev);
    m_prepared_cost_observed = cost_observed;
    update_kills(image, image_prev);
    if (!yielding_soul_ui && !transition_frame_observed && m_config->get_theme() == RoguelikeTheme::BlackFlow &&
        m_total_kills > 0 && m_kills == m_total_kills) {
        if (observe_transition(false).banner) {
            return true;
        }
    }
    if (yielding_soul_ui) {
        // The lease survives recognition failures. Only a fresh complete card
        // observation may consume the handoff and re-enable ordinary actions.
        if (need_exit()) {
            return false;
        }
        if (!m_soul_retreat || !m_soul_retreat->handoff_pending()) {
            return true;
        }
        if (!complete_blackflow_selection_handoff()) {
            return true;
        }
    }
    if (m_hunter_prelude && !m_hunter_main_allowed) {
        auto hunter_frame = ctrler()->get_image();
        const bool yielded = observe_hunter_prelude(hunter_frame);
        image = std::move(hunter_frame);
        if (yielded) {
            return true;
        }
    }
    // Give a newly acknowledged panel to ordinary deployment first. Skill
    // input here could respawn a Soul or invalidate the fresh card observation.
    if (!yielding_soul_ui && !m_first_deploy) {
        if (m_hunter_prelude && !m_hunter_main_allowed) {
            use_hunter_task_skills(image);
        }
        else if (m_config->get_theme() == RoguelikeTheme::BlackFlow) {
            use_all_ready_skill(image, SkillButtonIntent::ActivateOnly);
        }
        else {
            use_all_ready_skill(image);
        }
    }
    // 漏怪 / 崩盘诊断：只记录，不干预部署
    diagnose_battle_progress();
    if (!yielding_soul_ui && m_soul_observer && observe_blackflow_souls()) {
        return true;
    }
    if (need_exit()) {
        return false;
    }

    std::unordered_set<std::string> current_departures = std::move(returned_operators);
    size_t cur_available_count = 0;   // without drones
    size_t cur_deployments_count = 0; // without drones
    for (const auto& oper : m_cur_deployment_opers) {
        if (oper.role == Role::Drone) {
            continue;
        }

        ++cur_deployments_count;
        if (oper.cooling && !oper.name.empty()) {
            current_departures.emplace(oper.name);
            m_deployed_time.erase({ oper.role, oper.name });
        }
        if (oper.available) {
            ++cur_available_count;
        }
    }

    // 退场事件必须先处理；预设部署成功后提前返回会漏掉这一帧的防线失守。
    auto urgent_home_opt = check_urgent(pre_cooling, current_departures, pre_battlefield);
    if (authored_dispatch_blocks_generic(urgent_home_opt.has_value(), !yielding_soul_ui)) {
        return true;
    }

    { // 这是旧的、通用部署逻辑
        battle::DeploymentOper best_oper;
        bool best_oper_is_dice = false;
        size_t normal_home_index = m_cur_home_index;
        if (urgent_home_opt) {
            m_cur_home_index = *urgent_home_opt;

            if (m_allow_to_use_dice) {
                auto dice_key_iter = std::ranges::find_if(m_cur_deployment_opers, [&](const auto& oper) {
                    return DiceSet.contains(oper.name);
                });
                if (dice_key_iter != m_cur_deployment_opers.end()) {
                    best_oper_is_dice = true;
                    best_oper = *dice_key_iter;
                }
            }
        }

        Log.info("To path", m_cur_home_index);

        // Handoff already verified this exact normal frame and deliberately
        // skipped skill/retreat input; reuse its fresh card observation.
        if (!yielding_soul_ui && !update_deployment(false, image, true)) {
            return false;
        }

        if (!best_oper_is_dice) {
            if (auto best_oper_opt = calc_best_oper(urgent_home_opt.has_value(), cost_observed)) {
                best_oper = *best_oper_opt;
            }
            else {
                return true;
            }
        }

        const bool starting_core = m_config->get_theme() == RoguelikeTheme::BlackFlow && m_deploy_plan.empty() &&
                                   best_oper.name == m_config->get_core_char();
        if (!urgent_home_opt && !starting_core && m_battlefield_opers.size() >= 4 &&
            cur_available_count <= cur_deployments_count / 2 && current_departures.size() < cur_available_count) {
            LogTrace << __FUNCTION__ << "Wait for stronger deployment candidates";
            return true;
        }

        // 计算最优部署位置及方向
        auto best_loc_opt = calc_best_loc(best_oper);
        if (!best_loc_opt) {
            // 无有效覆盖不等于整类地形已满，下一帧仍需根据干员和防线重新评估。
            LogTrace << __FUNCTION__ << "No suitable deployment location for" << best_oper.name;
            return true;
        }
        const auto& [placed_loc, direction] = *best_loc_opt;

        if (!yielding_soul_ui && !best_oper_is_dice && m_soul_observer && best_oper.role != Role::Drone &&
            !is_nameless_deployable(best_oper.name) && observe_blackflow_souls(placed_loc)) {
            return true;
        }
        if (need_exit()) {
            return false;
        }
        if (!deploy_oper(best_oper.role, best_oper.name, placed_loc, direction)) {
            LogWarn << __FUNCTION__ << "Deployment action failed" << best_oper.name << placed_loc;
            return true;
        }
        if (best_oper_is_dice) {
            return true;
        }
        postproc_of_deployment_conditions(best_oper, placed_loc, direction);

        battle::OperNameTag oper_tag { best_oper.role, best_oper.name };
        m_first_deploy = false;
        // 开始计时
        auto deployed_time = std::chrono::steady_clock::now();
        m_deployed_time.insert_or_assign(oper_tag, deployed_time);
        // 获取技能用法和使用次数
        configure_deployed_skill(oper_tag);

        if (urgent_home_opt) {
            m_urgent_home_index.pop_front();
            m_cur_home_index = normal_home_index;
        }
        ++m_cur_home_index;
        if (m_cur_home_index >= m_homes.size()) {
            m_cur_home_index = 0;
        }
    }

    return true;
}

void asst::RoguelikeBattleTaskPlugin::postproc_of_deployment_conditions(
    const battle::DeploymentOper& oper,
    const Point& placed_loc,
    battle::DeployDirection direction)
{
    m_observed_deploy_directions.insert_or_assign(battle::OperNameTag { oper.role, oper.name }, direction);
    // 如果是医疗干员，判断覆盖范围内有无第一次放置的干员
    if (oper.role == battle::Role::Medic) {
        std::vector<size_t> contain_index;
        for (const Point& relative_pos : get_attack_range(oper, direction)) {
            Point absolute_pos = placed_loc + relative_pos;
            if (auto iter = m_blocking_for_home_index.find(absolute_pos); iter != m_blocking_for_home_index.end()) {
                m_homes_status[iter->second].wait_medic = false;
                contain_index.emplace_back(iter->second);
            }
        }
        if (!contain_index.empty()) {
            m_medic_for_home_index.emplace(placed_loc, std::move(contain_index));
        }

        m_homes_status[m_cur_home_index].wait_medic = false;
    }

    auto position = get_oper_position({ oper.role, oper.name });
    switch (position) {
    case OperPosition::Blocking: {
        m_force_air_defense.has_deployed_blocking_num++;
        bool& wait_blocking = m_homes_status[m_cur_home_index].wait_blocking;
        if (wait_blocking) {
            wait_blocking = false;
            m_blocking_for_home_index.emplace(placed_loc, m_cur_home_index);
        }
    } break;
    case OperPosition::AirDefense:
        if (!m_force_air_defense.has_finished_deploy_air_defense) {
            m_force_air_defense.has_deployed_air_defense_num++;
            if (m_force_air_defense.has_deployed_air_defense_num >= m_force_air_defense.deploy_air_defense_num) {
                m_force_air_defense.has_finished_deploy_air_defense = true;
                Log.info("FORCE RANGED OPER DEPLOY END");
            }
        }
        break;
    default:
        break;
    }

    if (m_force_air_defense.has_finished_deploy_air_defense && position != OperPosition::AirDefense) {
        Log.info("FORCE RANGED OPER DEPLOY END");
        m_force_air_defense.has_finished_deploy_air_defense = true;
    }
}

// 将存在于场上超过限时的召唤物所在的地块重新设为可用
void asst::RoguelikeBattleTaskPlugin::check_drone_tiles()
{
    Time_Point now_time = std::chrono::system_clock::now();
    while ((!m_need_clear_tiles.empty()) && m_need_clear_tiles.top().placed_time < now_time) {
        const auto& placed_loc = m_need_clear_tiles.top().placed_loc;
        if (auto iter = m_used_tiles.find(placed_loc); iter != m_used_tiles.end()) {
            Log.info("Drone at location (", placed_loc.x, ",", placed_loc.y, ") is recognized as retreated");
            set_position_full(placed_loc, false);
            m_battlefield_opers.erase(iter->second);
            m_used_tiles.erase(iter);
        }
        m_need_clear_tiles.pop();
    }
}

std::optional<size_t> asst::RoguelikeBattleTaskPlugin::check_urgent(
    const std::unordered_set<std::string>& pre_cooling,
    const std::unordered_set<std::string>& cur_cooling,
    const std::map<battle::OperNameTag, Point>& pre_battlefield)
{
    std::vector<size_t> new_urgent;
    for (const auto& name : cur_cooling) {
        if (pre_cooling.find(name) != pre_cooling.cend()) {
            continue;
        }
        // A cooling card can be recognized again after its actual departure has already been processed.
        const auto pre_loc_iter = std::ranges::find_if(pre_battlefield, [&](const auto& pair) {
            return pair.first.name == name && !m_battlefield_opers.contains(pair.first);
        });
        if (pre_loc_iter == pre_battlefield.cend()) {
            continue;
        }
        LogInfo << name << "retreated";
        Point pre_loc = pre_loc_iter->second;

        {
            constexpr auto DeathHotspotWindow = std::chrono::seconds(180);
            constexpr int DeathHotspotLimit = 2;
            auto now = std::chrono::steady_clock::now();
            auto last_iter = m_last_death_time.find(pre_loc);
            if (last_iter != m_last_death_time.end() && now - last_iter->second <= DeathHotspotWindow) {
                ++m_death_count[pre_loc];
            }
            else {
                m_death_count[pre_loc] = 1;
            }
            m_last_death_time[pre_loc] = now;
            if (m_death_count[pre_loc] >= DeathHotspotLimit && m_blacklist_location.emplace(pre_loc).second) {
                Log.info(
                    __FUNCTION__,
                    "| repeated death at",
                    pre_loc,
                    "count",
                    m_death_count[pre_loc],
                    ", blacklist this location");
            }
        }

        if (auto del_loc_blocking = m_blocking_for_home_index.find(pre_loc);
            del_loc_blocking != m_blocking_for_home_index.end()) {
            Log.info("Urgent situation detected");

            size_t home_index = del_loc_blocking->second;
            m_homes_status[home_index].wait_blocking = true;
            new_urgent.emplace_back(home_index);
            m_blocking_for_home_index.erase(del_loc_blocking);
        }
        else if (
            auto del_loc_medic = m_medic_for_home_index.find(pre_loc); del_loc_medic != m_medic_for_home_index.end()) {
            for (const size_t& home_index : del_loc_medic->second) {
                m_homes_status[home_index].wait_medic = true;
            }
            m_medic_for_home_index.erase(del_loc_medic);
        }
        set_position_full(pre_loc, false);
    }

    // 同时出现了多个家门的紧急情况，index 序号小的是靠前的家门，优先入栈
    std::ranges::sort(new_urgent);
    for (const size_t& home_index : new_urgent) {
        if (std::ranges::find(m_urgent_home_index, home_index) != m_urgent_home_index.cend()) {
            continue;
        }
        m_urgent_home_index.emplace_back(home_index);
    }

    if (m_urgent_home_index.empty()) {
        return std::nullopt;
    }
    return m_urgent_home_index.front();
}

std::optional<asst::battle::DeploymentOper>
    asst::RoguelikeBattleTaskPlugin::calc_best_oper(bool urgent_home, bool cost_observed) const
{
    // Only the reviewed base-skill duty may be deferred. Authored or uncertain
    // placement paths keep their existing behavior; this does not classify all
    // Medics.
    const auto defer_idle_opening_healing = [&](const DeploymentOper& oper) {
        if (m_config->get_theme() != RoguelikeTheme::BlackFlow || !m_deploy_plan.empty() || !m_first_deploy) {
            return false;
        }
        const auto prepared = m_config->status().opers.find(oper.name);
        const auto props = BattleData.find_first_oper(oper.role, oper.name);
        if (prepared == m_config->status().opers.end() || !props) {
            return false;
        }
        const auto identity = RoguelikeTraining.unique_identity(oper.name);
        const auto& evidence = prepared->second.preparation;
        const int skill = evidence.selected_skill;
        blackflow::OpeningDutyRuntime current;
        current.unique_operator_id = identity;
        current.prepared_operator_id = evidence.operator_id;
        current.properties_operator_id = props->id;
        current.selected_skill = skill;
        current.elite = prepared->second.elite;
        current.displayed_skill_level = skill >= 1 && skill <= 3 ? evidence.displayed_skill_levels[skill - 1] : -1;
        current.selection_sequence = evidence.selection_sequence;
        current.training_sequence = evidence.training_sequence;
        current.properties_known = true;
        current.medic_role = oper.role == Role::Medic && props->role == Role::Medic;
        current.wander_subrole = props->sub_role == SubRole::Medic_WanderMedic;
        current.ranges = props->ranges;
        current.tokens = BattleData.get_tokens(oper.role, oper.name);
        if (blackflow::opening_duty_catalog().resolve(current) != blackflow::BaseOpeningDuty::HealingOnly) {
            return false;
        }
        blackflow::OpeningDutyContext context;
        context.uncertain_placement =
            !m_unverified_deployment_attempts.empty() || !m_unverified_deployment_tiles.empty();
        if (m_battlefield_opers.empty() && m_used_tiles.empty() && !context.uncertain_placement) {
            context.patient = blackflow::HealingPatientState::NoneCovered;
        }
        else if (!context.uncertain_placement) {
            // A known covered ally retains healing. No guessed incoming task or
            // absence claim is manufactured from a failed/unverified placement.
            if (const auto where = calc_best_loc(oper)) {
                const auto range = get_attack_range(oper, where->direction);
                if (std::ranges::any_of(m_battlefield_opers, [&](const auto& ally) {
                        return ally.first.role != Role::Drone &&
                               std::ranges::find(range, ally.second - where->placed) != range.end();
                    })) {
                    context.patient = blackflow::HealingPatientState::Covered;
                }
            }
        }
        return blackflow::opening_duty_catalog().choose(current, context) ==
               blackflow::OpeningDutyChoice::DeferIdleHealing;
    };

    if (m_deploy_plan.empty() && !urgent_home) {
        if (const auto prepared = prepared_generic_primary(cost_observed)) {
            return prepared;
        }
    }
    // Authored mechanics retain their own order and budget. For unplanned
    // BlackFlow stages, the configured starting core must precede filler roles.
    if (m_config->get_theme() == RoguelikeTheme::BlackFlow && m_deploy_plan.empty() && !urgent_home) {
        const auto core_name = m_config->get_core_char();
        auto core = std::ranges::find_if(m_cur_deployment_opers, [&](const DeploymentOper& oper) {
            return !core_name.empty() && oper.name == core_name && oper.role != Role::Drone && !oper.cooling &&
                   !RoguelikeRecruit.is_oper_excluded(m_config->get_theme(), oper.name) &&
                   !m_battlefield_opers.contains({ oper.role, oper.name });
        });
        if (core == m_cur_deployment_opers.end()) {
            if (const auto assigned = prepared_assigned_primary(cost_observed)) {
                core = std::ranges::find_if(m_cur_deployment_opers, [&](const auto& card) {
                    return card.name == assigned->name;
                });
            }
        }
        if (core != m_cur_deployment_opers.end() && !defer_idle_opening_healing(*core)) {
            const bool initial_blocking = std::ranges::any_of(m_battlefield_opers, [&](const auto& entry) {
                return persistent_blocking_available(entry.first);
            });
            const auto action = starting_core_action(
                *core,
                cost_observed ? m_cost : -1,
                initial_blocking,
                urgent_home,
                calc_best_loc(*core).has_value());
            if (core->name != core_name && action == StartingCoreAction::Deploy &&
                (!cost_observed || core->cost <= 0 || core->cost > m_cost)) {
                return std::nullopt;
            }
            if (action == StartingCoreAction::Deploy) {
                LogInfo << __FUNCTION__
                        << (core->name == core_name ? "Prioritize configured starting core"
                                                    : "Prioritize verified formation primary")
                        << core->name << core->cost;
                return *core;
            }
            if (action == StartingCoreAction::Reserve) {
                LogTrace << __FUNCTION__ << "Reserve DP after initial blocking for current primary" << core->name
                         << core->cost << m_cost;
                return std::nullopt;
            }
        }
    }

    bool has_medic = false;
    bool has_blocking = false;
    bool has_air_defense = false;
    for (const auto& oper : m_cur_deployment_opers) {
        if (!oper.available || oper.cooling || DiceSet.contains(oper.name) ||
            RoguelikeRecruit.is_oper_excluded(m_config->get_theme(), oper.name) || defer_idle_opening_healing(oper)) {
            continue;
        }
        const auto& role = oper.role;
        switch (role) {
        case Role::Medic:
            has_medic = true;
            break;
        default:
            break;
        }

        const auto position = get_oper_position({ oper.role, oper.name });
        switch (position) {
        case OperPosition::Blocking:
            has_blocking = true;
            break;
        case OperPosition::AirDefense:
            has_air_defense = true;
            break;
        default:
            break;
        }

        // found all
        if (has_medic && has_blocking && has_air_defense) {
            break;
        }
    }

    bool use_air_defense =
        has_air_defense && !m_force_air_defense.has_finished_deploy_air_defense &&
        m_force_air_defense.has_deployed_blocking_num >= m_force_air_defense.stop_blocking_deploy_num && !m_ranged_full;
    // 只守一个阻挡位时，该阻挡一旦阵亡就会出现空档，而替补干员还在冷却。
    // 但无作业关卡的 m_role_order 以 Warrior/Pioneer/Tank 打头，长期放开阻挡会让
    // 近战优先于高台输出，DP 全被前排吃掉。这里只在「当前家门正在等阻挡」或
    // 「场上一个阻挡都没有」时才补阻挡。
    const bool blocking_shortage = m_blocking_for_home_index.empty();
    bool use_blocking =
        has_blocking && !m_melee_full && (m_homes_status[m_cur_home_index].wait_blocking || blocking_shortage);
    bool use_medic = has_medic && m_homes_status[m_cur_home_index].wait_medic && !m_ranged_full;
    Log.trace("use_air_defense", use_air_defense, ", use_blocking", use_blocking, ", use_medic", use_medic);

    std::vector<DeploymentOper> cur_available;
    for (const auto& oper : m_cur_deployment_opers) {
        if (oper.available && !RoguelikeRecruit.is_oper_excluded(m_config->get_theme(), oper.name) &&
            !defer_idle_opening_healing(oper)) {
            cur_available.emplace_back(oper);
        }
    }
    // 「无主地」的临时雇员清蕈作业需要先保留费用给核心输出；未验证的召唤物
    // （尤其深海色）会在费用不足时反复点击被占用地块。只在该关隔离这些候选，
    // 不影响其他关卡对召唤体系的正常使用；维什戴尔、机械师等明确核心不在名单内。
    if (m_config->get_theme() == RoguelikeTheme::BlackFlow && m_stage_name == "无主地") {
        std::erase_if(cur_available, [&](const DeploymentOper& oper) {
            return quarantine_blackflow_summon(m_stage_name, oper.name);
        });
        if (cur_available.empty()) {
            LogInfo << __FUNCTION__ << "BlackFlow 无主地 summon quarantine removed all candidates";
        }
    }
    // 已知费用时先把当前买得起的干员放到前面，并在其中优先低费干员。
    // 黑流树海的未知关卡没有专用作业，若继续等待高费目标，前几波会在没有任何部署的情况下漏怪。
    // 费用未知时保留旧的高费优先顺序，避免把 OCR 不确定当成可支付。
    const bool cost_known = m_cost >= 0;
    const auto affordable = [this, cost_known](const DeploymentOper& oper) {
        return !cost_known || oper.cost <= m_cost;
    };
    std::ranges::stable_sort(cur_available, [&](const auto& lhs, const auto& rhs) {
        if (!cost_known) {
            return lhs.cost > rhs.cost;
        }
        const bool lhs_affordable = affordable(lhs);
        const bool rhs_affordable = affordable(rhs);
        if (lhs_affordable != rhs_affordable) {
            return lhs_affordable;
        }
        if (lhs_affordable && lhs.cost != rhs.cost) {
            return lhs.cost < rhs.cost;
        }
        return lhs.cost > rhs.cost;
    });

    const auto strategic_score = [&](const DeploymentOper& oper) {
        const battle::OperNameTag tag { oper.role, oper.name };
        const auto& info = RoguelikeRecruit.get_oper_info(m_config->get_theme(), tag);
        return (info.is_key ? 1'000'000 : 0) + info.recruit_priority;
    };
    // 预备干员 / 罗德岛临时雇员：面板低、费用低，只要还有别的选择就不该占部署位。
    // 依据（用户实测）：阵容里塞满预备干员时，最先落地的全是它们，真正的主力反而上不去。
    const auto is_reserve_oper = [](const std::string& name) {
        return name.starts_with("预备干员") || name.starts_with("罗德岛临时雇员");
    };
    // 同一职业内的取舍：非预备干员优先 → 战术分高优先 → 费用低优先。
    const auto prefer_oper = [&](const DeploymentOper& candidate, const DeploymentOper& current) {
        const bool cand_reserve = is_reserve_oper(candidate.name);
        const bool cur_reserve = is_reserve_oper(current.name);
        if (cand_reserve != cur_reserve) {
            return cur_reserve;
        }
        const int cand_score = strategic_score(candidate);
        const int cur_score = strategic_score(current);
        if (cand_score != cur_score) {
            return cand_score > cur_score;
        }
        return candidate.cost < current.cost;
    };

    // Recover an observed empty home with a real persistent blocker before
    // the legacy role order can choose a temporary blocker. Opening and stale
    // budget paths retain their existing fallback behavior.
    std::optional<DeploymentOper> urgent_persistent_blocker;
    if (m_config->get_theme() == RoguelikeTheme::BlackFlow && urgent_home && !m_first_deploy && cost_observed &&
        m_cost >= 0 && !m_melee_full && m_cur_home_index < m_homes.size() && m_cur_home_index < m_homes_status.size() &&
        m_homes_status[m_cur_home_index].wait_blocking) {
        const bool home_already_blocked = std::ranges::any_of(m_blocking_for_home_index, [&](const auto& entry) {
            const auto occupied = m_used_tiles.find(entry.first);
            return entry.second == m_cur_home_index && occupied != m_used_tiles.end() &&
                   persistent_blocking_available(occupied->second);
        });
        if (!home_already_blocked) {
            for (const auto& oper : cur_available) {
                if (oper.cooling || oper.cost <= 0 || oper.cost > m_cost || DiceSet.contains(oper.name) ||
                    get_position_full(oper) || m_battlefield_opers.contains({ oper.role, oper.name }) ||
                    !persistent_blocking_available({ oper.role, oper.name })) {
                    continue;
                }
                const auto observed = m_config->status().opers.find(oper.name);
                const auto elite = m_oper_elite.find(oper.name);
                if (observed == m_config->status().opers.end() || elite == m_oper_elite.end() ||
                    observed->second.elite != elite->second) {
                    continue;
                }
                const auto blocks =
                    RoguelikeTraining.base_block_count(oper.name, elite->second, observed->second.level);
                if (!blocks || *blocks <= 0) {
                    continue;
                }
                const auto where = calc_best_loc(oper);
                if (!where || !deployment_target_allowed(oper, where->placed)) {
                    continue;
                }
                if (!urgent_persistent_blocker || prefer_oper(oper, *urgent_persistent_blocker)) {
                    urgent_persistent_blocker = oper;
                }
            }
        }
    }

    const auto pick_oper = [&](bool focused, bool affordable_only) -> std::optional<DeploymentOper> {
        if (!focused) {
            std::optional<DeploymentOper> best;
            for (const auto& oper : cur_available) {
                if ((affordable_only && !affordable(oper)) || DiceSet.contains(oper.name) || get_position_full(oper)) {
                    continue;
                }
                if (!best || prefer_oper(oper, *best)) {
                    best = oper;
                }
            }
            return best;
        }

        for (auto role : m_role_order) {
            const battle::OperPosition position = get_role_position(role);
            if (focused && use_air_defense && position != battle::OperPosition::AirDefense) {
                continue;
            }
            if (focused && !use_air_defense && use_blocking && position != battle::OperPosition::Blocking) {
                continue;
            }
            if (focused && !use_air_defense && !use_blocking && use_medic && role != battle::Role::Medic) {
                continue;
            }

            std::optional<DeploymentOper> best_of_role;
            for (const battle::DeploymentOper& oper : cur_available) {
                if (affordable_only && !affordable(oper)) {
                    continue;
                }
                if (oper.role != role || DiceSet.contains(oper.name) || get_position_full(oper)) {
                    continue;
                }
                if (!use_air_defense && use_blocking &&
                    get_oper_position({ oper.role, oper.name }) != OperPosition::Blocking) {
                    continue;
                }
                // 原来这里是「同职业里取第一个」：cur_available
                // 按费用升序，于是预备干员 这类低费单位总能抢先落地。改为同职业内按
                // prefer_oper 取最优。
                if (!best_of_role || prefer_oper(oper, *best_of_role)) {
                    best_of_role = oper;
                }
            }
            if (best_of_role) {
                return best_of_role;
            }
        }
        return std::nullopt;
    };

    // 先满足当前防线的职业需求；若该职业全部等费，则退化到任何买得起的干员，
    // 让未知关卡至少先形成输出/阻挡，而不是等待高费卡直到漏怪。
    const bool focused = use_air_defense || use_blocking || use_medic;
    std::optional<DeploymentOper> best_oper = urgent_persistent_blocker;
    if (!best_oper) {
        best_oper = pick_oper(focused, true);
    }
    if (!best_oper && focused) {
        best_oper = pick_oper(false, true);
        if (best_oper) {
            LogInfo << __FUNCTION__
                    << "focus role unavailable at current cost; deploy affordable "
                       "fallback"
                    << best_oper->name << best_oper->cost << m_cost;
        }
    }
    if (!best_oper) {
        best_oper = pick_oper(focused, false);
    }
    if (!best_oper && focused) {
        best_oper = pick_oper(false, false);
    }
    // 2026-10-26 移除「随机兑底」：职业组全不匹配时强行放人，是无效站位的主要来源
    // （会把近卫放到高台、把医疗放到没怪的路径上）。没有匹配就不放。
    if (!best_oper) {
        LogInfo << __FUNCTION__ << "No best oper" << "stage" << m_stage_name << "cost" << m_cost << "available_cards"
                << cur_available.size();
        for (const auto& candidate : cur_available) {
            LogInfo << __FUNCTION__ << "candidate" << candidate.name << "role" << static_cast<int>(candidate.role)
                    << "cost" << candidate.cost << "cooling" << candidate.cooling << "position_full"
                    << get_position_full(candidate) << "legal_locations" << available_locations(candidate).size();
        }
        return std::nullopt;
    }
    if (m_config->get_theme() == RoguelikeTheme::BlackFlow) {
        const auto deployed_operators = std::ranges::count_if(m_battlefield_opers, [](const auto& entry) {
            return entry.first.role != Role::Drone;
        });
        const bool urgent = focused || m_homes_status[m_cur_home_index].wait_blocking;
        for (const auto& pending : m_cur_deployment_opers) {
            const auto& info = RoguelikeRecruit.get_oper_info(
                m_config->get_theme(),
                battle::OperNameTag { pending.role, pending.name });
            if (pending.cooling || pending.role == Role::Drone || !info.is_key ||
                strategic_score(pending) <= strategic_score(*best_oper) || available_locations(pending).empty()) {
                continue;
            }
            // 场上只有两名干员时谈不上整条防线已经建立：这时候留下的费用往往换来的是
            // 一整段空窗漏怪。要求至少三人再为核心留钱。
            if (reserve_core_budget(deployed_operators >= 3, urgent, m_cost, pending.cost)) {
                LogInfo << __FUNCTION__ << "Reserve deployment cost for core" << pending.name << "cost" << pending.cost
                        << "current" << m_cost << "defer" << best_oper->name;
                return std::nullopt;
            }
        }
    }
    Log.info("best oper is", best_oper->name, "with cost being", best_oper->cost);
    return *best_oper;
}

void asst::RoguelikeBattleTaskPlugin::all_melee_retreat()
{
    std::vector<Point> retreat_locs {};
    for (const auto& loc : m_used_tiles | std::views::keys) {
        auto& tile_info = m_normal_tile_info[loc];
        auto& type = tile_info.buildable;
        if (type == battle::LocationType::Melee || type == battle::LocationType::All) {
            retreat_locs.push_back(loc);
        }
    }
    for (const auto& loc : retreat_locs) {
        retreat_oper(loc);
    }
}

std::int64_t asst::RoguelikeBattleTaskPlugin::pause_observation_clock()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void asst::RoguelikeBattleTaskPlugin::flush_pause_classification(const char* reject_reason) noexcept
{
    try {
        if (!m_pause_transition) {
            return;
        }
        if (reject_reason) {
            m_pause_transition->reject(reject_reason);
        }
        if (auto decision = m_pause_transition->take_decision()) {
            const auto tag = decision->end_transition ? "BlackFlowBattleEndTransition" : "BlackFlowBattlePaused";
            auto info = basic_info_with_what(tag);
            info["details"] = std::move(decision->details);
            info["details"]["classification_reason"] = decision->reason;
            info["details"]["classification_pending"] = false;
            info["details"]["classified_as_end_transition"] = decision->end_transition;
            info["details"]["classification_recorded_ms"] = pause_observation_clock();
            info["details"]["automation_resumed_pause"] = false;
            callback(AsstMsg::SubTaskExtraInfo, info);
        }
    }
    catch (...) {
        LogWarn << __FUNCTION__
                << "Pause classification could not be emitted; acceptance remains "
                   "unresolved";
    }
}

std::string
    asst::RoguelikeBattleTaskPlugin::save_pause_transition_frame(const cv::Mat& image, std::string_view kind) noexcept
{
    try {
        if (image.empty()) {
            return {};
        }
        const auto path = UserDir.get() / utils::path("debug/blackflow") / utils::path(std::string(kind)) /
                          utils::path(std::to_string(pause_observation_clock()) + ".png");
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        if (!error) {
            utils::filenum_ctrl(path.parent_path(), 15);
            if (MAA_NS::imwrite(path, image)) {
                return utils::path_to_utf8_string(path);
            }
        }
    }
    catch (...) {
        LogWarn << __FUNCTION__ << "Pause transition frame could not be saved";
    }
    return {};
}

void asst::RoguelikeBattleTaskPlugin::clear()
{
    flush_pause_classification("battle_reset");
    invalidate_prepared_primary();
    m_prepared_cost_observed = false;
    m_diag_last_goal_life.reset();
    if (m_soul_retreat) {
        m_soul_retreat->invalidate_input_permission();
    }
    flush_soul_evidence("clear_or_stage_change");
    m_soul_evidence.reset();
    BattleHelper::clear();
    m_stage_name.clear();

    m_homes.clear();
    m_allow_to_use_dice = true;
    m_blacklist_location.clear();
    m_last_death_time.clear();
    m_death_count.clear();
    m_dynamic_tile_observation.clear();
    m_dynamic_tile_observation_enabled = false;
    m_force_deploy_direction.clear();
    m_force_air_defense = decltype(m_force_air_defense)();

    m_cur_home_index = 0;
    m_first_deploy = true;
    m_melee_full = false;
    m_ranged_full = false;
    m_homes_status.clear();
    m_blocking_for_home_index.clear();
    m_medic_for_home_index.clear();
    m_urgent_home_index = decltype(m_urgent_home_index)();
    m_need_clear_tiles = decltype(m_need_clear_tiles)();
    m_deploy_plan.clear();
    m_deploy_plan_only = false;
    m_reserve_deploy_cost = false;
    m_plan_deployment_counts.clear();
    m_authored_budget_reobserver.reset();
    m_hunter_prelude.reset();
    m_hunter_main_allowed = false;
    m_hunter_observation_sequence = 0;
    m_waiting_for_manual_resume = false;
    m_retreat_plan.clear();
    m_deployed_time.clear();

    m_oper_elite.clear();
    m_soul_observer.reset();
    m_soul_retreat.reset();
    m_observed_deploy_directions.clear();
    m_soul_sequence = 0;
    m_soul_selection_owned = false;
}

std::vector<asst::Point> asst::RoguelikeBattleTaskPlugin::available_locations(const DeploymentOper& oper) const
{
    auto type = BattleData.get_location_type(oper.role, oper.name);
    auto locations = available_locations(
        type == LocationType::Invalid || type == LocationType::None ? get_role_usual_location(oper.role) : type);
    std::erase_if(locations, [&](const Point& loc) {
        const auto observed = m_dynamic_tile_observation.find(loc);
        return (observed != m_dynamic_tile_observation.end() &&
                observed->second == battle::TileAvailability::Blocked) ||
               !deployment_retry_allowed(oper, loc);
    });
    return locations;
}

bool asst::RoguelikeBattleTaskPlugin::deployment_target_allowed(const DeploymentOper& oper, const Point& loc) const
{
    if (m_dynamic_tile_observation_enabled) {
        const auto it = m_dynamic_tile_observation.find(loc);
        if (it == m_dynamic_tile_observation.end() || !battle::tile_may_be_selected(it->second, true)) {
            return false;
        }
    }
    const auto locations = available_locations(oper);
    return std::ranges::find(locations, loc) != locations.end();
}

void asst::RoguelikeBattleTaskPlugin::set_dynamic_tile_observation(
    std::unordered_map<Point, battle::TileAvailability> observation)
{
    const bool strict_requested = !observation.empty();
    for (const auto& [tile, old_state] : m_dynamic_tile_observation) {
        if (old_state != battle::TileAvailability::Blocked) {
            continue;
        }
        const auto incoming = observation.find(tile);
        if (incoming == observation.end() || incoming->second != battle::TileAvailability::Deployable) {
            observation[tile] = battle::TileAvailability::Blocked;
        }
    }
    for (const auto& [tile, state] : observation) {
        if (state == battle::TileAvailability::Deployable) {
            // No live destruction producer exists yet. This positive API must
            // be called only with independently verified current deployability.
            m_unverified_deployment_tiles.erase(tile);
            std::erase_if(m_unverified_deployment_attempts, [&](const auto& entry) {
                return entry.first.second == tile;
            });
        }
    }
    m_dynamic_tile_observation = std::move(observation);
    m_dynamic_tile_observation_enabled = strict_requested;
    LogInfo << __FUNCTION__ << "Dynamic tile observation updated" << m_dynamic_tile_observation.size();
}

std::vector<asst::Point> asst::RoguelikeBattleTaskPlugin::available_locations(battle::LocationType type) const
{
    std::vector<Point> result;
    for (const auto& [loc, tile] : m_normal_tile_info) {
        bool position_matched = tile.buildable == type || tile.buildable == battle::LocationType::All;
        position_matched |= (type == battle::LocationType::All) && (tile.buildable == battle::LocationType::Melee ||
                                                                    tile.buildable == battle::LocationType::Ranged);
        if (position_matched &&
            tile.key != TilePack::TileKey::DeepSea && // 水上要先放板子才能放人，肉鸽里也没板子，那就当作不可放置
            !m_used_tiles.contains(loc) && !m_blacklist_location.contains(loc)) {
            result.emplace_back(loc);
        }
    }
    return result;
}

asst::battle::AttackRange asst::RoguelikeBattleTaskPlugin::get_attack_range(
    const battle::DeploymentOper& oper,
    DeployDirection direction) const
{
    int64_t elite = 0;
    if (m_oper_elite.contains(oper.name)) {
        elite = m_oper_elite.at(oper.name);
    }
    battle::AttackRange right_attack_range = BattleData.get_range(oper.role, oper.name, elite);

    if (right_attack_range == BattleDataConfig::EmptyRange) {
        switch (oper.role) {
        case battle::Role::Support:
            right_attack_range = {
                Point(-1, -1), Point(0, -1), Point(1, -1), Point(2, -1), //
                Point(-1, 0),  Point(0, 0),  Point(1, 0),  Point(2, 0),  //
                Point(-1, 1),  Point(0, 1),  Point(1, 1),  Point(2, 1),  //
            };
            break;
        case battle::Role::Caster:
            right_attack_range = {
                Point(0, -1), Point(1, -1), Point(2, -1),              //
                Point(0, 0),  Point(1, 0),  Point(2, 0),  Point(3, 0), //
                Point(0, 1),  Point(1, 1),  Point(2, 1),               //
            };
            break;
        case battle::Role::Medic:
        case battle::Role::Sniper:
            right_attack_range = {
                Point(0, -1), Point(1, -1), Point(2, -1), Point(3, -1), //
                Point(0, 0),  Point(1, 0),  Point(2, 0),  Point(3, 0),  //
                Point(0, 1),  Point(1, 1),  Point(2, 1),  Point(3, 1),  //
            };
            break;
        case battle::Role::Warrior:
            right_attack_range = { Point(0, 0), Point(1, 0), Point(2, 0) };
            break;
        case battle::Role::Special:
        case battle::Role::Tank:
        case battle::Role::Pioneer:
        case battle::Role::Drone:
            right_attack_range = { Point(0, 0), Point(1, 0) };
            break;
        default:
            break;
        }
    }

    for (auto cur_direction :
         { DeployDirection::Right, DeployDirection::Up, DeployDirection::Left, DeployDirection::Down }) {
        if (cur_direction == direction) {
            break;
        }

        // rotate relative attack range counterclockwise
        for (Point& point : right_attack_range) {
            point = { point.y, -point.x };
        }
    }

    return right_attack_range;
}

std::optional<asst::RoguelikeBattleTaskPlugin::DeployInfo>
    asst::RoguelikeBattleTaskPlugin::calc_best_loc(const battle::DeploymentOper& oper) const
{
    size_t home_index = m_cur_home_index;
    if (home_index >= m_homes.size()) {
        Log.warn("home index is out of range", m_cur_home_index, m_homes.size());
        home_index = 0;
    }
    const ReplacementHome& home = m_homes[home_index];

    auto comp_dist = [&](const Point& lhs, const Point& rhs) -> bool {
        int lhs_y_dist = std::abs(lhs.y - home.location.y);
        int lhs_dist = std::abs(lhs.x - home.location.x) + lhs_y_dist;
        int rhs_y_dist = std::abs(rhs.y - home.location.y);
        int rhs_dist = std::abs(rhs.x - home.location.x) + rhs_y_dist;
        // 距离一样选择 x 轴上的，因为一般的地图都是横向的长方向
        return lhs_dist == rhs_dist ? lhs_y_dist < rhs_y_dist : lhs_dist < rhs_dist;
    };
    std::vector<Point> available_loc = available_locations(oper);
    if (available_loc.empty()) {
        Log.error("No available locations");
        return std::nullopt;
    }
    // 把所有可用的点按距离排个序
    std::ranges::sort(available_loc, comp_dist);

    if (DiceSet.contains(oper.name)) {
        return DeployInfo { available_loc.back(), DeployDirection::None };
    }

    Point best_location;
    DeployDirection best_direction = DeployDirection::None;
    int max_score = INT_MIN;
    int best_raw_score = INT_MIN; // 不含距离惩罚的原始覆盖分，用于识别「无处可打」的盲放

    const auto& near_loc = available_loc.front();
    int min_dist = std::abs(near_loc.x - home.location.x) + std::abs(near_loc.y - home.location.y);

    // 全图评估合法落点，距离仅作为评分项，不能提前排除能覆盖防线的高台。
    for (const auto& loc : available_loc) {
        const auto& [cur_direction, cur_score] = calc_best_direction_and_score(loc, oper, home.direction);
        // 离得远的要扣分
        constexpr int DistWeights = -1050;
        int extra_dist = std::abs(loc.x - home.location.x) + std::abs(loc.y - home.location.y) - min_dist;
        int extra_dist_score = DistWeights * extra_dist;
        if (oper.role == battle::Role::Medic) { // 医疗干员离得远无所谓
            extra_dist_score = 0;
        }
        // 黑流树海草地机制：干员站在草丛里不会成为敌方远程攻击的目标。
        // 落点自身是草地时给安全加成，让覆盖条件相同时优先站草丛；
        // 该加成不计入 best_raw_score，避免「打不到敌人」的草丛通过盲放抑制检查。
        constexpr int GrassLocationBonus = 2200;
        int location_bonus = 0;
        if (auto tile_iter = m_side_tile_info.find(loc);
            tile_iter != m_side_tile_info.end() && tile_iter->second.key == TilePack::TileKey::Grass) {
            location_bonus = GrassLocationBonus;
        }

        // 近战干员优先站在敌人行军路线上：只有踩在道路上才能真正挡住敌人，
        // 站在道路旁边只能等敌人绕过去，漏怪往往就是从这里开始的。
        constexpr int PathBlockBonus = 1500;
        const bool melee_like =
            oper.role == battle::Role::Tank || oper.role == battle::Role::Warrior || oper.role == battle::Role::Pioneer;
        if (melee_like) {
            if (auto tile_iter = m_side_tile_info.find(loc);
                tile_iter != m_side_tile_info.end() && tile_iter->second.key == TilePack::TileKey::Road) {
                location_bonus += PathBlockBonus;
            }
        }

        if (cur_score + extra_dist_score + location_bonus > max_score) {
            max_score = cur_score + extra_dist_score + location_bonus;
            best_raw_score = cur_score;
            best_location = loc;
            best_direction = cur_direction;
        }
    }

    best_direction = resolve_deploy_direction(oper, best_location, best_direction);

    // 2026-10-26 盲放抑制：场上已有 >=2 人，而最近 4
    // 个候选点的原始覆盖分都不为正，
    // 说明这些位置打不到任何敌人，放出去就是浪费费用和部署位（用户反馈的「瞎放」）。
    if (best_raw_score <= 0 && m_used_tiles.size() >= 2) {
        Log.info("skip blind deploy: no positive coverage, best raw score", best_raw_score);
        return std::nullopt;
    }

    return DeployInfo { best_location, best_direction };
}

asst::battle::DeployDirection asst::RoguelikeBattleTaskPlugin::resolve_deploy_direction(
    const battle::DeploymentOper& oper,
    const Point& location,
    battle::DeployDirection proposed) const
{
    const auto iter = m_force_deploy_direction.find(location);
    if (iter == m_force_deploy_direction.end() || !iter->second.applies_to(oper.role, oper.name)) {
        return proposed;
    }
    if (iter->second.direction != proposed) {
        LogInfo << "Apply stage direction constraint" << m_stage_name << oper.name << location
                << static_cast<int>(iter->second.direction);
    }
    return iter->second.direction;
}

asst::RoguelikeBattleTaskPlugin::DirectionAndScore asst::RoguelikeBattleTaskPlugin::calc_best_direction_and_score(
    Point loc,
    const battle::DeploymentOper& oper,
    DeployDirection recommended_direction) const
{
    LogTraceFunction;

    size_t home_index = m_cur_home_index;
    if (home_index >= m_homes.size()) {
        Log.warn("home index is out of range", m_cur_home_index, m_homes.size());
        home_index = 0;
    }
    Point home_loc = m_homes[home_index].location;

    DeployDirection base_direction = DeployDirection::None;
    if (loc.x == home_loc.x) {
        if (loc.y - home_loc.y >= 0) {
            base_direction = DeployDirection::Up;
        }
        else {
            base_direction = DeployDirection::Down;
        }
    }
    else {
        if (loc.x - home_loc.x >= 0) {
            base_direction = DeployDirection::Right;
        }
        else {
            base_direction = DeployDirection::Left;
        }
    }

    // 家门反过来
    DeployDirection home_direction = DeployDirection::None;
    switch (base_direction) {
    case DeployDirection::Right:
        home_direction = DeployDirection::Left;
        break;
    case DeployDirection::Up:
        home_direction = DeployDirection::Down;
        break;
    case DeployDirection::Left:
        home_direction = DeployDirection::Right;
        break;
    case DeployDirection::Down:
        home_direction = DeployDirection::Up;
        break;
    default:
        break;
    }

    // 医疗优先朝向家门
    if (oper.role == battle::Role::Medic) {
        base_direction = home_direction;
    }

    int max_score = 0;
    DeployDirection best_direction = DeployDirection::None;

    for (auto direction :
         { DeployDirection::Right, DeployDirection::Up, DeployDirection::Left, DeployDirection::Down }) {
        int score = 0;
        // 按朝右算，后面根据方向做转换
        for (const Point& relative_pos : get_attack_range(oper, direction)) {
            Point absolute_pos = loc + relative_pos;

            using TileKey = TilePack::TileKey;
            // 战斗干员朝向的权重
            static const std::unordered_map<TileKey, int> TileKeyFightWeights = {
                { TileKey::Invalid, 0 },    { TileKey::Forbidden, 0 },  { TileKey::Wall, 500 },
                { TileKey::Road, 1000 },    { TileKey::Home, 500 },     { TileKey::EnemyHome, 1000 },
                { TileKey::Green, 0 },      { TileKey::Airport, 1000 }, { TileKey::Floor, 1000 },
                { TileKey::Hole, 0 },       { TileKey::Telin, 700 },    { TileKey::Telout, 800 },
                { TileKey::Grass, 500 },    { TileKey::DeepSea, 1000 }, { TileKey::Volcano, 1000 },
                { TileKey::Healing, 1000 }, { TileKey::Fence, 800 },    { TileKey::Infection, 100 },
            };
            // 治疗干员朝向的权重
            static const std::unordered_map<TileKey, int> TileKeyMedicWeights = {
                { TileKey::Invalid, 0 },    { TileKey::Forbidden, 0 }, { TileKey::Wall, 1000 },
                { TileKey::Road, 1000 },    { TileKey::Home, 0 },      { TileKey::EnemyHome, 0 },
                { TileKey::Green, 0 },      { TileKey::Airport, 0 },   { TileKey::Floor, 0 },
                { TileKey::Hole, 0 },       { TileKey::Telin, 0 },     { TileKey::Telout, 0 },
                { TileKey::Grass, 500 },    { TileKey::DeepSea, 0 },   { TileKey::Volcano, 1000 },
                { TileKey::Healing, 1000 }, { TileKey::Fence, 1000 },  { TileKey::Infection, 1000 },
            };

            switch (oper.role) {
            case battle::Role::Medic:
                if (auto iter = m_used_tiles.find(absolute_pos);
                    iter != m_used_tiles.cend() &&
                    iter->second.role != battle::Role::Drone) { // 根据哪个方向上人多决定朝向哪
                    score += 10'000;
                }
                if (auto iter = m_side_tile_info.find(absolute_pos); iter == m_side_tile_info.end()) {
                }
                else if (auto it = TileKeyMedicWeights.find(iter->second.key); it != TileKeyMedicWeights.end()) {
                    score += it->second;
                }
                break;
            default:
                // 高台输出应支援当前防线；单纯统计道路会偏好远离接敌点的空路。
                if (oper.role == battle::Role::Sniper || oper.role == battle::Role::Caster ||
                    oper.role == battle::Role::Support) {
                    if (auto occupied = m_used_tiles.find(absolute_pos);
                        occupied != m_used_tiles.end() &&
                        get_oper_position(occupied->second) == battle::OperPosition::Blocking) {
                        score += 10'000;
                    }
                    if (absolute_pos == home_loc) {
                        score += 2000;
                    }
                }
                if (auto iter = m_side_tile_info.find(absolute_pos); iter == m_side_tile_info.end()) {
                }
                else if (auto it = TileKeyFightWeights.find(iter->second.key); it != TileKeyFightWeights.end()) {
                    score += it->second;
                }
                break;
            }
        }

        if (direction == base_direction) {
            score += 300;
        }
        if (oper.role != battle::Role::Medic && direction == home_direction) {
            score -= 500;
        }
        if (oper.role != battle::Role::Medic && direction == recommended_direction) {
            score += 2000;
        }
        if (score > max_score) {
            max_score = score;
            best_direction = direction;
        }
    }

    // 所有方向的得分都不大于 0
    // 时（攻击范围完全落在不可通行地块/图外，或地图数据缺失）， best_direction
    // 会保持在 None。None 会让 deploy_oper 跳过朝向拖拽，干员朝向由游戏
    // 默认值决定，行为不可预期。这里退回「朝敌方家」的
    // base_direction，保证朝向有确定性。
    if (best_direction == DeployDirection::None && base_direction != DeployDirection::None) {
        best_direction = base_direction;
    }

    return { best_direction, max_score };
}
