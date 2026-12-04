#include "BattleHelper.h"

#include <cstdlib>
#include <future>
#include <limits>
#include <thread>

#include "Config/GeneralConfig.h"
#include "Config/Miscellaneous/AvatarCacheManager.h"
#include "Config/Miscellaneous/BattleDataConfig.h"
#include "Config/TaskData.h"
#include "Controller/Controller.h"
#include "MaaUtils/NoWarningCV.hpp"
#include "Task/ProcessTask.h"
#include "Utils/DebugImageHelper.hpp"
#include "Utils/Logger.hpp"
#include "Vision/Battle/BattlefieldClassifier.h"
#include "Vision/Battle/BattlefieldMatcher.h"
#include "Vision/Matcher.h"
#include "Vision/MultiMatcher.h"
#include "Vision/Oper/OperNameAnalyzer.h"
#include "Vision/RegionOCRer.h"
#include <array>
#include <ranges>

#include "Arknights-Tile-Pos/TileCalc2.hpp"

using namespace asst::battle;

asst::BattleHelper::BattleHelper(Assistant* inst) :
    m_inst_helper(inst)
{
}

bool asst::BattleHelper::set_stage_name(const std::string& name)
{
    LogTraceFunction;

    if (auto result = Tile.find(name); !result || !json::open(result->second)) {
        return false;
    }
    m_stage_name = name;
    return true;
}

void asst::BattleHelper::clear()
{
    m_side_tile_info.clear();
    m_normal_tile_info.clear();
    m_skill_usage.clear();
    m_skill_times.clear();
    m_skill_error_count.clear();
    m_last_use_skill_time.clear();
    m_camera_count = 0;
    m_camera_shift = { 0., 0. };

    m_in_battle = false;
    m_kills = 0;
    m_total_kills = 0;
    m_stopwatch_enabled = false;
    m_cur_deployment_opers.clear();
    m_battlefield_opers.clear();
    m_used_tiles.clear();
    m_unverified_deployment_attempts.clear();
    m_unverified_deployment_tiles.clear();
    m_ordinary_occupancy_recovery_attempts.clear();
}

bool asst::BattleHelper::calc_tiles_info(const std::string& stage_name, double shift_x, double shift_y)
{
    LogTraceFunction;

    if (auto result = Tile.find(stage_name); !result || !json::open(result->second)) {
        return false;
    }

    m_map_data = TilePack::find_level(stage_name).value_or(Map::Level {});
    auto calc_result = TilePack::calc(stage_name, shift_x, shift_y);
    m_normal_tile_info = std::move(calc_result.normal_tile_info);
    m_side_tile_info = std::move(calc_result.side_tile_info);
    m_retreat_button_pos = calc_result.retreat_button;
    m_skill_button_pos = calc_result.skill_button;
    m_has_multi_stages = calc_result.has_multi_phases;

    return true;
}

bool asst::BattleHelper::pause()
{
    LogTraceFunction;

    return ProcessTask(this_task(), { "BattlePause" }).run();
}

bool asst::BattleHelper::speed_up()
{
    LogTraceFunction;

    return ProcessTask(this_task(), { "BattleSpeedUp" }).run();
}

bool asst::BattleHelper::abandon()
{
    return ProcessTask(this_task(), { "RoguelikeBattleExitBegin" }).run();
}

template <typename T>
requires std::ranges::range<T> && asst::OperAvatarPair<std::ranges::range_value_t<T>>
std::optional<asst::BestMatcher::Result>
    analyze_oper_with_cache(const asst::battle::DeploymentOper& oper, T&& avatar_cache)
{
    using namespace asst;

    BestMatcher avatar_analyzer(oper.avatar);
    avatar_analyzer.set_method(MatchMethod::Ccoeff);
    if (oper.cooling) {
        Log.trace("start matching cooling", oper.index);
        static const auto cooling_threshold =
            Task.get<MatchTaskInfo>("BattleAvatarCoolingData")->templ_thresholds.front();
        static const auto cooling_mask_range = Task.get<MatchTaskInfo>("BattleAvatarCoolingData")->mask_ranges;
        avatar_analyzer.set_threshold(cooling_threshold);
        avatar_analyzer.set_mask_ranges(cooling_mask_range, true, true);
    }
    else {
        static const auto threshold = Task.get<MatchTaskInfo>("BattleAvatarData")->templ_thresholds.front();
        static const auto drone_threshold = Task.get<MatchTaskInfo>("BattleDroneAvatarData")->templ_thresholds.front();
        avatar_analyzer.set_threshold(oper.role == Role::Drone ? drone_threshold : threshold);
    }

    for (const auto& [name, avatar] : avatar_cache) {
        avatar_analyzer.append_templ(name, avatar);
    }

    if (avatar_analyzer.analyze()) {
        return avatar_analyzer.get_result();
    }

    return std::nullopt;
}

bool asst::BattleHelper::update_deployment_(
    std::vector<battle::DeploymentOper>& cur_opers,
    const std::vector<battle::DeploymentOper>& old_deployment_opers,
    const bool analyze_unknown)
{
    LogTraceFunction;

    if (cur_opers.empty() && !old_deployment_opers.empty()) {
        // Keep identity templates for recovery, but an unobserved card cannot authorize input.
        m_cur_deployment_opers = old_deployment_opers;
        for (auto& oper : m_cur_deployment_opers) {
            oper.available = false;
        }
        LogWarn << __FUNCTION__ << "Deployment bar is empty; retaining identities without deployment permission"
                << m_cur_deployment_opers.size();
        return false;
    }

    // ————————————————————————————————————————
    // 准备 lambda 函数
    // ————————————————————————————————————————
    // 设置干员名与部署位类型（近战/远程）
    auto set_oper_name = [&](DeploymentOper& oper, const std::string& name) {
        oper.name = name;
        oper.location_type = BattleData.get_location_type(oper.role, name);
        oper.is_usual_location = battle::get_role_usual_location(oper.role) == oper.location_type;
    };

    // ————————————————————————————————————————
    // 初始化变量
    // ————————————————————————————————————————
    m_cur_deployment_opers = std::vector<battle::DeploymentOper>();
    m_cur_deployment_opers.reserve(cur_opers.size());
    std::vector<DeploymentOper> unknown_opers;

    // ————————————————————————————————————————
    // 匹配已知干员
    // ————————————————————————————————————————
    for (auto& oper : cur_opers) {
        bool is_analyzed = false;
        if (!old_deployment_opers.empty()) {
            auto avatar = old_deployment_opers | std::views::filter([&](const battle::DeploymentOper& temp_oper) {
                              return temp_oper.role == oper.role && !temp_oper.name.empty();
                          }) |
                          std::views::transform([&](const battle::DeploymentOper& temp_oper) {
                              return std::make_pair(temp_oper.name, temp_oper.avatar);
                          });
            const auto& result = analyze_oper_with_cache(oper, avatar);
            if (result) {
                set_oper_name(oper, result->templ_info.name);
                remove_cooling_from_battlefield(oper);
                is_analyzed = true;
            }
        }
        if (!is_analyzed) {
            // 之前的干员都没匹配上，那就把所有的干员都加进去
            const auto& result2 = analyze_oper_with_cache(oper, AvatarCache.get_avatars(oper.role));
            if (result2) {
                set_oper_name(oper, result2->templ_info.name);
                remove_cooling_from_battlefield(oper);
            }
            else {
                Log.info("unknown oper", oper.index);
                // 冷却中的未知干员不进行匹配
                if (!analyze_unknown && !oper.cooling) {
                    return false;
                }
                unknown_opers.emplace_back(oper);
            }
        }

        m_cur_deployment_opers.emplace_back(oper);

        if (oper.cooling) {
            Log.trace("stop matching cooling", oper.index);
        }
    }

    // ————————————————————————————————————————
    // 匹配未知非冷却干员
    // ————————————————————————————————————————
    if (std::ranges::count_if(unknown_opers, [](const DeploymentOper& it) { return !it.cooling; }) > 0) {
        // 一个都没匹配上的，挨个点开来看一下
        LogTraceScope("rec unknown opers");

        cv::Mat name_image;
        for (auto& oper : unknown_opers) {
            LogTraceScope("rec unknown oper: " + std::to_string(oper.index));
            if (oper.cooling) {
                Log.info("cooling oper, skip");
                // oper.name = "UnknownCooling_" + std::to_string(oper.index); // 为什么还要取名字啊喵
                continue;
            }

            Rect oper_rect = oper.rect;

            click_oper_on_deployment(oper_rect);

            name_image = m_inst_helper.ctrler()->get_image();

            std::string name = analyze_detail_page_oper_name(name_image, oper.role);

#ifdef ASST_DEBUG
            // Preserve the frame from the existing name-recognition click.
            // This diagnostic adds no capture, input or placement permission.
            const bool save_hand_preview = [] {
#ifdef _WIN32
                std::size_t length = 0;
                if (getenv_s(&length, nullptr, 0, "MAA_BLACKFLOW_HAND_PREVIEW_DIAGNOSTICS") != 0 || length != 2) {
                    return false;
                }
                char value[2] {};
                return getenv_s(&length, value, sizeof(value), "MAA_BLACKFLOW_HAND_PREVIEW_DIAGNOSTICS") == 0 &&
                       value[0] == '1';
#else
                const auto* value = std::getenv("MAA_BLACKFLOW_HAND_PREVIEW_DIAGNOSTICS");
                return value != nullptr && std::string_view(value) == "1";
#endif
            }();
            if (save_hand_preview && !name_image.empty()) {
                try {
                    const auto directory = utils::path("debug/blackflow/hand-preview");
                    std::error_code image_error;
                    std::filesystem::create_directories(UserDir.get() / directory, image_error);
                    const bool saved = !image_error && utils::save_debug_image(
                                                           name_image,
                                                           directory,
                                                           false,
                                                           "existing hand-card name frame",
                                                           "card_" + std::to_string(oper.index));
                    LogInfo << __FUNCTION__ << "Hand preview diagnostic" << "stage" << m_stage_name << "card index"
                            << oper.index << "name" << name << "saved" << saved
                            << "additional captures 0 additional inputs 0 placement proof false";
                }
                catch (const std::exception& error) {
                    LogWarn << __FUNCTION__ << "Hand preview diagnostic could not be persisted" << error.what();
                }
            }
#endif
            // 这时候即使名字不合法也只能凑合用了，但是为空还是不行的
            if (is_card_name_unusable(name)) {
                // Failed operator OCR is not evidence of a nameless summon.
                if (oper.role == Role::Drone) {
                    name = std::string(NamelessDeployablePrefix) + std::to_string(oper.index);
                    LogWarn << "Nameless drone card, synthesized name" << name;
                    set_oper_name(oper, name);
                }
                else {
                    LogWarn << "Operator identity unresolved; defer deployment" << oper.index;
                    oper.available = false;
                }
                m_cur_deployment_opers[oper.index] = oper;
            }
            else {
                set_oper_name(oper, name);
                remove_cooling_from_battlefield(oper);

                m_cur_deployment_opers[oper.index] = oper;
                AvatarCache.set_avatar(name, oper.role, oper.avatar);
            }

            // 再点一下部署栏头像取消选择
            // 注意，点完部署区的干员之后，他的头像会放大；干员的位置都被挤开了，不在原来的位置了
            // 所以要重新识别一下位置
            MultiMatcher re_matcher(name_image);
            re_matcher.set_task_info("BattleAvatarReMatch");
            re_matcher.set_templ(oper.avatar);
            if (re_matcher.analyze()) {
                if (const auto& results = re_matcher.get_result(); !results.empty()) {
                    // 遍历结果，找到 y 最小的（之前选中的） rect
                    auto min_rect_iter = std::ranges::min_element(results, [](const auto& a, const auto& b) {
                        return a.rect.y < b.rect.y;
                    });

                    oper_rect = min_rect_iter->rect;
                }
            }
            click_oper_on_deployment(oper_rect);
        }
    }

    return true;
}

bool asst::BattleHelper::update_deployment(bool init, const cv::Mat& reusable, bool need_oper_cost)
{
    LogTraceFunction;

    if (init) {
        AvatarCache.remove_confusing_avatars(); // 移除小龙等不同技能很像的召唤物，防止错误识别
        if (!wait_until_start(false)) {
            return false;
        }
    }

    cv::Mat image = init || reusable.empty() ? m_inst_helper.ctrler()->get_image() : reusable;
    if (init) {
        auto draw_future = std::async(std::launch::async, [&]() { save_map(image); });
    }

    BattlefieldMatcher oper_analyzer(image);

    // 保全要识别开局费用，先用init判断了，之后别的地方要用的话再做cache
    if (init || need_oper_cost) {
        oper_analyzer.set_object_of_interest({ .deployment = true, .oper_cost = true });
    }
    else {
        oper_analyzer.set_object_of_interest({ .deployment = true });
    }
    auto oper_result_opt = oper_analyzer.analyze();
    if (!oper_result_opt) {
        check_in_battle(image);
        return false;
    }
    const auto old_deployment_opers = std::move(m_cur_deployment_opers);

    // An empty observation can retain identity templates, but cannot authorize a deployment.
    if (oper_result_opt->deployment.empty() && !old_deployment_opers.empty() && check_in_battle(image)) {
        return update_deployment_(oper_result_opt->deployment, old_deployment_opers, false);
    }

    if (!update_deployment_(oper_result_opt->deployment, old_deployment_opers, false)) {
        // 发现未知干员，暂停游戏后再重新识别干员
        do {
            pause();
            // 在刚进入游戏的时候（画面刚刚完全亮起来的时候），点暂停是没反应的
            // 所以这里一直点，直到真的点上了为止
            if (!init || !check_pause_button()) {
                break;
            }
            std::this_thread::yield();
        } while (!m_inst_helper.need_exit());

        // 重新截图
        image = m_inst_helper.ctrler()->get_image();

        // 如果需要停止任务或者已经不在战斗中，则退出；否则默认之后的操作一直都在战斗中
        if (m_inst_helper.need_exit() || !check_in_battle(image)) {
            return false;
        }

        // 重新识别
        BattlefieldMatcher oper_analyzer2(image);
        if (init || need_oper_cost) {
            oper_analyzer2.set_object_of_interest({ .deployment = true, .oper_cost = true });
        }
        else {
            oper_analyzer2.set_object_of_interest({ .deployment = true });
        }
        oper_result_opt = oper_analyzer2.analyze();
        if (!oper_result_opt) {
            check_in_battle(image);
            return false;
        }
        update_deployment_(oper_result_opt->deployment, old_deployment_opers, true);
        pause();
        cancel_oper_selection();
        image = m_inst_helper.ctrler()->get_image();
    }

    if (init) {
        update_kills(image);
    }

    return check_in_battle(image);
}

// if side = true, get top view of the selected operator, tile size is 5x5
// has_multi_phases: does map have multi phases, e.g. TN-1 ~ TN-4
cv::Mat asst::BattleHelper::get_top_view(const cv::Mat& cam_img, bool side, bool has_multi_phases)
{
    if (!side) {
        return cv::Mat {}; // TODO
    }

    const std::vector<cv::Point2f> world_points {
        { -2.5, -2.5 },
        { 2.5, -2.5 },
        { -2.5, 2.5 },
        { 2.5, 2.5 },
    };
    const std::vector<cv::Point2f> dst_points {
        { 0, 0 },
        { 500, 0 },
        { 0, 500 },
        { 500, 500 },
    };
    std::vector<cv::Point2f> screen_points;
    for (const auto& point : world_points) {
        cv::Vec3d temp { point.x + (has_multi_phases ? m_map_data.view[0].x : 0), -point.y, Map::TileCalc2::rel_pos_z };
        auto screen_pt = Map::TileCalc2::world_to_screen(m_map_data, temp, true);
        screen_points.push_back(screen_pt);
    }

    const auto xform = cv::getPerspectiveTransform(screen_points, dst_points);
    cv::Mat result;
    cv::warpPerspective(cam_img, result, xform, cv::Size(500, 500));
    return result;
}

bool asst::BattleHelper::update_kills(const cv::Mat& image, const cv::Mat& image_prev)
{
    BattlefieldMatcher analyzer(image);
    analyzer.set_object_of_interest({ .kills = true });
    analyzer.set_image_prev(image_prev);
    if (m_total_kills) {
        analyzer.set_total_kills_prompt(m_total_kills);
    }
    auto result_opt = analyzer.analyze();
    if (!result_opt || result_opt->kills.status == BattlefieldMatcher::MatchStatus::Invalid) {
        return false;
    }
    if (result_opt->kills.status == BattlefieldMatcher::MatchStatus::Success) {
        std::tie(m_kills, m_total_kills) = result_opt->kills.value;
    }
    return true;
}

bool asst::BattleHelper::update_cost(const cv::Mat& image, const cv::Mat& image_prev)
{
    BattlefieldMatcher analyzer(image);
    analyzer.set_object_of_interest({ .costs = true });
    analyzer.set_image_prev(image_prev);
    auto result_opt = analyzer.analyze();
    if (!result_opt || result_opt->costs.status == BattlefieldMatcher::MatchStatus::Invalid) {
        return false;
    }
    else if (result_opt->costs.status == BattlefieldMatcher::MatchStatus::Success) {
        m_cost = result_opt->costs.value;
    }
    return true;
}

bool asst::BattleHelper::deploy_oper(const std::string& name, const Point& loc, DeployDirection direction)
{
    return deploy_oper(battle::Role::Unknown, name, loc, direction);
}

bool asst::BattleHelper::is_terrain_roadblock(const battle::DeploymentOper& oper)
{
    if (oper.role != Role::Drone) {
        return false;
    }
    // Terrain roadblocks use single-step placement. Do not infer this from a zero
    // attack range: Mechanist's similarly shaped token can have a directional charge.
    static constexpr std::array<std::string_view, 3> RoadblockIds {
        "trap_001_crate",
        "trap_163_foolcrate",
        "trap_1640_akbtst",
    };
    const auto candidates = BattleData.find_opers(oper.role, oper.name);
    // BattleData normalizes the source NONE placement type to All.
    return !candidates.empty() && std::ranges::all_of(candidates, [](const auto& candidate) {
        return candidate && candidate->location_type == LocationType::All &&
               std::ranges::find(RoadblockIds, candidate->id) != RoadblockIds.end() &&
               std::ranges::all_of(candidate->ranges, [](const auto& range) { return range == "0-1"; });
    });
}

asst::battle::DeployDirection
    asst::BattleHelper::deployment_direction_for(const battle::DeploymentOper& oper, battle::DeployDirection requested)
{
    return is_terrain_roadblock(oper) ? DeployDirection::None : requested;
}

bool asst::BattleHelper::deploy_oper(
    battle::Role role,
    const std::string& name,
    const Point& loc,
    battle::DeployDirection direction)
{
    LogTraceFunction;

    const auto swipe_oper_task_ptr = Task.get("BattleSwipeOper");
    const auto use_oper_task_ptr = Task.get("BattleUseOper");

    auto it = std::ranges::find_if(m_cur_deployment_opers, [&](const auto& oper) {
        return (role == battle::Role::Unknown || oper.role == role) && oper.name == name;
    });

    if (it == m_cur_deployment_opers.cend()) {
        LogError << "No oper" << enum_to_string(role) << name;
        return false;
    }

    const auto oper = *it;
    const bool nameless_deployable = is_nameless_deployable(name);
    if (verify_deployment_enabled() && !nameless_deployable &&
        (!oper.available || oper.cooling || !deployment_target_allowed(oper, loc))) {
        LogWarn << __FUNCTION__ << "Deployment precondition rejected" << oper.name << loc;
        return false;
    }
    const auto& oper_role = oper.role;
    const auto& oper_name = oper.name;
    const Rect& oper_rect = oper.rect;
    const auto deployment_direction = deployment_direction_for(oper, direction);
    if (deployment_direction != direction) {
        LogInfo << __FUNCTION__ << "Skipping facing swipe for verified terrain roadblock" << oper_name;
    }

    auto target_iter = m_side_tile_info.find(loc);
    if (target_iter == m_side_tile_info.cend()) {
        LogError << "No loc" << loc;
        return false;
    }
    Point target_point = target_iter->second.pos;

    int dist = static_cast<int>(
        Point::distance(target_point, { oper_rect.x + oper_rect.width / 2, oper_rect.y + oper_rect.height / 2 }));

    // 1000 是随便取的一个系数，把整数的 pre_delay 转成小数用的
    int duration = static_cast<int>(dist / 1000.0 * swipe_oper_task_ptr->pre_delay);
    // 时间太短了的压根放不上去，故意加长一点
    if (int min_duration = swipe_oper_task_ptr->special_params.at(4); duration < min_duration) {
        duration = min_duration;
    }
    const auto kind = deployment_kind(oper);
    if (ordinary_occupancy_inspection_enabled() && !nameless_deployable && kind != battle::DeploymentKind::Consumable &&
        m_inst_helper.ctrler()->get_controller_type() == ControllerType::Mumu) {
        // On MuMu, several 300 ms drags left their cards in the hand. The same tiles accepted 600 ms retries.
        duration = std::max(duration, 600);
    }
    const bool inspect_ordinary = ordinary_occupancy_inspection_applies(oper);
    const auto failed = m_unverified_deployment_attempts.find({ { oper.role, oper.name }, loc });
    const bool retry_ordinary =
        inspect_ordinary && failed != m_unverified_deployment_attempts.end() && failed->second > 0;
    if (retry_ordinary) {
        // Preserve the existing bounded retry budget. Controller acceptance is
        // not deployment evidence; an unconfirmed drag gets more gesture time.
        duration += 300;
        LogInfo << __FUNCTION__ << "Retry ordinary deployment with longer drag" << oper_name << loc << duration;
    }
    bool deploy_with_pause =
        ControlFeat::support(m_inst_helper.ctrler()->support_features(), ControlFeat::SWIPE_WITH_PAUSE);
    if (deploy_with_pause) {
        pause();
    }
    Point oper_point(oper_rect.x + oper_rect.width / 2, oper_rect.y + oper_rect.height / 2);
    bool input_accepted = m_inst_helper.ctrler()->swipe(
        oper_point,
        target_point,
        duration,
        SwipeExtraDirection::None,
        swipe_oper_task_ptr->special_params.at(2) / 10.0,
        swipe_oper_task_ptr->special_params.at(3) / 10.0);

    if (m_deployment_drag_diagnostics && inspect_ordinary && input_accepted) {
        // BlackFlow ordinary inspection is the only current opt-in. This is
        // diagnostic capture, not proof of camera pose or placement. Capturing
        // and saving here changes the time before the optional facing gesture.
        const auto clock_ms = [] {
            return static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                 std::chrono::steady_clock::now().time_since_epoch())
                                                 .count());
        };
        const auto requested_ms = clock_ms();
        const auto sample_id = std::to_string(requested_ms);
        const auto image = m_inst_helper.ctrler()->get_image();
        const auto returned_ms = clock_ms();
        const auto normal = m_normal_tile_info.find(loc);
        const bool saved = utils::save_debug_image(
            image,
            utils::path("debug/blackflow_deployment_drag"),
            true,
            "BlackFlow first-drag diagnostic",
            sample_id);
        const auto ids = BattleData.get_ids(oper.role, oper_name);
        LogInfo << __FUNCTION__ << "BlackFlowFirstDragDiagnostic"
                << json::value(
                       json::object {
                           { "sample_id", sample_id },
                           { "stage", m_stage_name },
                           { "operator", oper_name },
                           { "expected_id", ids.size() == 1 ? ids.front() : std::string() },
                           { "planned_tile", json::array { loc.x, loc.y } },
                           { "normal_point",
                             normal == m_normal_tile_info.end()
                                 ? json::value(nullptr)
                                 : json::value(json::array { normal->second.pos.x, normal->second.pos.y }) },
                           { "side_point", json::array { target_point.x, target_point.y } },
                           { "hand_point", json::array { oper_point.x, oper_point.y } },
                           { "duration_ms", duration },
                           { "slope_in", swipe_oper_task_ptr->special_params.at(2) / 10.0 },
                           { "slope_out", swipe_oper_task_ptr->special_params.at(3) / 10.0 },
                           { "swipe_with_pause_argument", false },
                           { "support_features", m_inst_helper.ctrler()->support_features() },
                           { "helper_pause_requested", deploy_with_pause },
                           { "camera_count", m_camera_count },
                           { "camera_shift", json::array { m_camera_shift.first, m_camera_shift.second } },
                           { "screen", json::array { image.cols, image.rows } },
                           { "capture_requested_ms", requested_ms },
                           { "capture_returned_ms", returned_ms },
                           { "recorded_ms", clock_ms() },
                           { "image_saved", saved },
                           { "phase", "after_first_swipe_before_optional_facing" },
                           { "engine_frame_clock_verified", false },
                           { "camera_pose_confirmed", false },
                           { "placement_confirmed", false },
                           { "adds_capture_and_save_delay", true },
                       })
                       .to_string();
    }

    // 拖动干员朝向
    if (deployment_direction != DeployDirection::None && input_accepted) {
        static const std::unordered_map<DeployDirection, Point> DirectionMap = {
            { DeployDirection::Right, Point::right() }, { DeployDirection::Down, Point::down() },
            { DeployDirection::Left, Point::left() },   { DeployDirection::Up, Point::up() },
            { DeployDirection::None, Point::zero() },
        };

        // 计算往哪边拖动
        const Point& direction_target = DirectionMap.at(deployment_direction);

        // 将方向转换为实际的 swipe end 坐标点，并对滑动距离进行缩放
        const auto scale_size = m_inst_helper.ctrler()->get_scale_size();
        static const int coeff =
            static_cast<int>(swipe_oper_task_ptr->special_params.at(0) * scale_size.second / 720.0);
        Point end_point = target_point + (direction_target * coeff);

        fix_swipe_out_of_limit(
            target_point,
            end_point,
            scale_size.first,
            scale_size.second,
            swipe_oper_task_ptr->special_params.at(1));

        m_inst_helper.sleep(use_oper_task_ptr->post_delay);
        input_accepted =
            m_inst_helper.ctrler()->swipe(target_point, end_point, swipe_oper_task_ptr->post_delay) && input_accepted;
        // 仅简单复用，该延迟含义与此处逻辑无关 by MistEO
        m_inst_helper.sleep(use_oper_task_ptr->pre_delay);
    }

    if (deploy_with_pause) {
        // m_inst_helper.ctrler()->press_esc();
        ProcessTask(this_task(), { "BattlePauseCancel" }).run();
    }

    if (!input_accepted) {
        cancel_oper_selection();
        return false;
    }
    auto outcome = battle::DeploymentOutcome::Confirmed;
    // 无名放置物的卡片没有名字、头像也不在模板库里，验证一定失败并会把格子拉黑，因此直接跳过。
    if (verify_deployment_enabled() && !nameless_deployable) {
        outcome = verify_deployment(oper, loc, input_accepted);
        LogInfo << __FUNCTION__ << "Deployment verification" << oper_name << loc << static_cast<int>(outcome);
        // An event summon can share a reserve operator's displayed name. It must not consume a use
        // or claim its work tile unless placement was actually confirmed.
        if (outcome == battle::DeploymentOutcome::Unknown && kind == battle::DeploymentKind::Operator &&
            (oper_name.starts_with("预备干员") || oper_name.starts_with("罗德岛临时雇员"))) {
            LogInfo << __FUNCTION__ << "Allowing unverified reserve operator deployment" << oper_name << loc;
            outcome = battle::DeploymentOutcome::Confirmed;
        }
        if (outcome == battle::DeploymentOutcome::RecoveryPending) {
            ++m_ordinary_occupancy_recovery_attempts[loc];
        }
        if (outcome != battle::DeploymentOutcome::Confirmed && outcome != battle::DeploymentOutcome::RecoveryPending) {
            ++m_unverified_deployment_attempts[{ { oper.role, oper.name }, loc }];
            if (battle::shares_deployment_tile_retry_budget(
                    outcome,
                    input_accepted,
                    ordinary_occupancy_inspection_applies(oper))) {
                // Exact unexpected occupants must not lose the shared retry
                // budget merely because Unknown became an explicit rejection.
                const int attempts = ++m_unverified_deployment_tiles[loc];
                LogWarn << __FUNCTION__ << "Unverified deployment tile" << loc << "attempts" << attempts
                        << "quarantined" << !battle::deployment_retry_allowed(attempts);
            }
        }
        else if (outcome == battle::DeploymentOutcome::Confirmed) {
            m_unverified_deployment_attempts.erase({ { oper.role, oper.name }, loc });
            m_unverified_deployment_tiles.erase(loc);
            m_ordinary_occupancy_recovery_attempts.erase(loc);
        }
        if (kind == battle::DeploymentKind::Consumable) {
            return outcome == battle::DeploymentOutcome::Confirmed;
        }
    }

    return battle::commit_verified_deployment(outcome, [&]() {
        // for SSS, multiple operator may be deployed at the same location.
        if (m_used_tiles.contains(loc)) {
            const auto& pre_oper = m_used_tiles.at(loc);
            LogInfo << "remove previous oper" << pre_oper << loc;
            m_battlefield_opers.erase(pre_oper);
            m_used_tiles.erase(loc);
        }

        // 肉鸽中，一个干员可能被部署多次
        battle::OperNameTag oper_tag { oper_role, oper_name };
        if (m_battlefield_opers.contains(oper_tag) && oper_role != battle::Role::Drone) {
            Point pre_loc = m_battlefield_opers.at(oper_tag);
            LogInfo << "remove deploy failed oper" << oper_tag << pre_loc;
            m_battlefield_opers.erase(oper_tag);
            if (const auto previous = m_used_tiles.find(pre_loc);
                previous != m_used_tiles.end() && previous->second == oper_tag) {
                m_used_tiles.erase(previous);
            }
        }

        register_deployed_oper(oper_role, oper_name, loc);
        m_inst_helper.sleep(200); // 部署完会有 166 ms 的动画
    });
}

bool asst::BattleHelper::ordinary_occupancy_inspection_applies(const battle::DeploymentOper& oper) const
{
    return ordinary_occupancy_inspection_enabled() && oper.role != battle::Role::Drone &&
           !is_nameless_deployable(oper.name) && !oper.name.starts_with("预备干员") &&
           !oper.name.starts_with("罗德岛临时雇员");
}

std::optional<asst::Rect>
    asst::BattleHelper::ordinary_occupancy_cancel_rect(const TaskConstPtr& task, const cv::Mat& image)
{
    if (!task || image.empty() || task->name != "BattleCancelSelection" ||
        task->algorithm != AlgorithmType::JustReturn || task->action != ProcessTaskAction::ClickRect ||
        task->pre_delay != 0 || task->post_delay < 0 || task->max_times != (std::numeric_limits<int>::max)() ||
        !task->required_page.empty() || !task->excluded_pages.empty() || !task->sub.empty() || !task->next.empty() ||
        !task->on_error_next.empty() || !task->exceeded_next.empty() || !task->reduce_other_times.empty()) {
        return std::nullopt;
    }
    const auto& rect = task->specific_rect;
    if (rect.x < 0 || rect.y < 0 || rect.width <= 0 || rect.height <= 0 || rect.width > image.cols ||
        rect.height > image.rows || rect.x > image.cols - rect.width || rect.y > image.rows - rect.height) {
        return std::nullopt;
    }
    return rect;
}

asst::battle::SelectionCancellationReceipt
    asst::BattleHelper::cancel_owned_ordinary_occupancy_selection(const cv::Mat& image, std::uint64_t observed_ms)
{
    battle::SelectionCancellationReceipt receipt;
    if (!ordinary_occupancy_inspection_enabled()) {
        return receipt;
    }
    const auto rect = ordinary_occupancy_cancel_rect(Task.get("BattleCancelSelection"), image);
    receipt.schema_verified = rect.has_value();
    const auto controller = m_inst_helper.ctrler();
    if (!rect || m_inst_helper.need_exit() || !controller) {
        return receipt;
    }
    // Only the accepted same-frame ordinary inspection (or its owned cleanup)
    // reaches here. Reuse the existing Controller and the resource's rectangle;
    // the existing two-normal/fresh-bar lease replaces the fixed post-action wait.
    const auto now_ms = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
    if (!battle::selected_frame_is_fresh(observed_ms, now_ms)) {
        return receipt;
    }
    receipt.input_attempted = true;
    receipt.input_accepted = controller->click(*rect);
    return receipt;
}

asst::battle::DeploymentOutcome
    asst::BattleHelper::verify_deployment(const battle::DeploymentOper& oper, const Point& loc, bool input_accepted)
{
    battle::DeploymentEvidence evidence { .input_accepted = input_accepted };
    const auto kind = deployment_kind(oper);
    const bool inspect_occupancy = ordinary_occupancy_inspection_applies(oper);
    const auto timestamp = [] {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());
    };
    if (!input_accepted) {
        return battle::DeploymentOutcome::Rejected;
    }
    cancel_oper_selection();
    for (int attempt = 0; attempt < 2 && !m_inst_helper.need_exit(); ++attempt) {
        evidence.card_present.reset();
        evidence.target_identity_matches.reset();
        if (!m_inst_helper.sleep(200)) {
            break;
        }
        const auto bar_image = m_inst_helper.ctrler()->get_image();
        BattlefieldMatcher bar(bar_image);
        bar.set_object_of_interest({ .deployment = true });
        if (const auto result = bar.analyze();
            result && result->deployment.size() + 1 >= m_cur_deployment_opers.size()) {
            bool present = false;
            for (const auto& candidate : result->deployment) {
                if (candidate.role != oper.role || candidate.cooling) {
                    continue;
                }
                if (analyze_oper_with_cache(candidate, std::vector { std::make_pair(oper.name, oper.avatar) })) {
                    present = true;
                    break;
                }
            }
            evidence.card_present = present;
        }
        evidence.absent_observations = evidence.card_present == false ? evidence.absent_observations + 1 : 0;
        battle::SelectedObjectObservation selection;
        cv::Mat selected_image;
        if (inspect_occupancy) {
            selection.requested_tile = loc;
            selection.card_present = evidence.card_present;
            selection.normal_before_selection = ordinary_occupancy_normal_view(bar_image);
            const auto position = m_normal_tile_info.find(loc);
            const int camera_before = m_camera_count;
            const auto shift_before = m_camera_shift;
            if (kind != battle::DeploymentKind::Consumable && selection.normal_before_selection &&
                position != m_normal_tile_info.end() && !m_inst_helper.need_exit()) {
                // Consume the real controller receipt; the legacy click helper
                // deliberately remains unchanged for all other callers.
                selection.selection_input_accepted = m_inst_helper.ctrler()->click(position->second.pos);
                if (selection.selection_input_accepted) {
                    selection.selection_request_tile = loc;
                    if (m_inst_helper.sleep(Task.get("BattleUseOper")->pre_delay) && !m_inst_helper.need_exit()) {
                        selection.observed_ms = timestamp();
                        selected_image = m_inst_helper.ctrler()->get_image();
                        selection.identity = analyze_detail_page_object_identity(selected_image);
                        // Reobserve this owned request during panel entry. Do
                        // not issue another click or treat a missing identity
                        // as a confirmed placement.
                        for (int settle = 0; !selection.identity.unique && settle < 3 && !m_inst_helper.need_exit();
                             ++settle) {
                            if (!m_inst_helper.sleep(200)) {
                                break;
                            }
                            const auto observed_ms = timestamp();
                            auto next_image = m_inst_helper.ctrler()->get_image();
                            if (next_image.empty() || next_image.size() != selected_image.size()) {
                                break;
                            }
                            if (cv::norm(next_image, selected_image, cv::NORM_INF) == 0.0) {
                                continue;
                            }
                            selected_image = std::move(next_image);
                            selection.observed_ms = observed_ms;
                            selection.identity = analyze_detail_page_object_identity(selected_image);
                            LogInfo << __FUNCTION__ << "Reobserved owned deployment inspection" << oper.name << loc
                                    << "attempt" << settle + 1 << "identity" << selection.identity.id;
                        }
                        const auto expected_ids = BattleData.get_ids(oper.role, oper.name);
                        if (selection.identity.unique && expected_ids.size() == 1) {
                            evidence.target_identity_matches = selection.identity.id == expected_ids.front();
                        }
                        selection.expected_identity_matches = evidence.target_identity_matches;
                        selection.camera_unchanged = camera_before == m_camera_count && shift_before == m_camera_shift;
                        selection.selected_view = ordinary_occupancy_selected_view(selected_image, selection.identity);
                        if (!m_inst_helper.need_exit()) {
                            if (battle::evaluate_deployment(kind, evidence) == battle::DeploymentOutcome::Confirmed) {
                                // Preserve the original successful deployment's
                                // ProcessTask path and its500ms post-delay.
                                cancel_oper_selection();
                            }
                            else if (selection.selected_view && selection.camera_unchanged) {
                                // Let a scoped exact-Soul consumer reuse our accepted
                                // selection before cancel destroys its fresh identity.
                                // RecoveryPending grants no placement acknowledgement.
                                selection.received_ms = timestamp();
                                if (consume_ordinary_occupancy_selection(selection, selected_image)) {
                                    return battle::DeploymentOutcome::RecoveryPending;
                                }
                                selection.cancellation =
                                    cancel_owned_ordinary_occupancy_selection(selected_image, selection.observed_ms);
                            }
                        }
                    }
                }
            }
            selection.camera_unchanged = camera_before == m_camera_count && shift_before == m_camera_shift;
            selection.received_ms = timestamp();
        }
        else if (kind != battle::DeploymentKind::Consumable && click_oper_on_battlefield(loc)) {
            const auto observed_name = analyze_detail_page_oper_name(m_inst_helper.ctrler()->get_image(), oper.role);
            if (!observed_name.empty()) {
                evidence.target_identity_matches = observed_name == oper.name;
            }
            cancel_oper_selection();
        }
        const auto outcome = battle::evaluate_deployment(kind, evidence);
        LogInfo << __FUNCTION__ << "Deployment evidence" << m_stage_name << oper.name << loc << "kind"
                << static_cast<int>(kind) << "card_present"
                << (evidence.card_present ? static_cast<int>(*evidence.card_present) : -1) << "identity_matches"
                << (evidence.target_identity_matches ? static_cast<int>(*evidence.target_identity_matches) : -1)
                << "outcome" << static_cast<int>(outcome);
        if (inspect_occupancy && outcome != battle::DeploymentOutcome::Confirmed &&
            consume_ordinary_occupancy_selection(std::move(selection), selected_image)) {
            // The existing single UI lease now owns recovery. Do not issue a
            // second inspection or continue using this selected image.
            return outcome;
        }
        if (outcome != battle::DeploymentOutcome::Unknown) {
            return outcome;
        }
    }
    LogWarn << __FUNCTION__ << "Unconfirmed deployment; occupancy was not committed" << oper.name << loc;
    utils::save_debug_image(m_inst_helper.ctrler()->get_image_cache(), utils::path("debug/roguelike"), true);
    return battle::DeploymentOutcome::Unknown;
}

bool asst::BattleHelper::deployment_retry_allowed(const battle::DeploymentOper& oper, const Point& loc) const
{
    if (const auto tile = m_unverified_deployment_tiles.find(loc);
        tile != m_unverified_deployment_tiles.end() && !battle::deployment_retry_allowed(tile->second)) {
        return false;
    }
    const auto it = m_unverified_deployment_attempts.find({ { oper.role, oper.name }, loc });
    return it == m_unverified_deployment_attempts.end() || battle::deployment_retry_allowed(it->second);
}

bool asst::BattleHelper::retreat_oper(const std::string& name)
{
    return retreat_oper(battle::Role::Unknown, name);
}

bool asst::BattleHelper::retreat_oper(battle::Role role, const std::string& name)
{
    LogTraceFunction;

    auto oper_iter = std::ranges::find_if(m_battlefield_opers, [&](const auto& pair) {
        return (role == battle::Role::Unknown || pair.first.role == role) && pair.first.name == name;
    });
    if (oper_iter == m_battlefield_opers.cend()) {
        LogError << "No oper" << name << "role:" << enum_to_string(role);
        return false;
    }

    if (!retreat_oper(oper_iter->second, false)) {
        return false;
    }

    m_battlefield_opers.erase(oper_iter);
    return true;
}

bool asst::BattleHelper::retreat_oper(const Point& loc, bool manually)
{
    LogTraceFunction;

    if (!click_oper_on_battlefield(loc) || !click_retreat()) {
        return false;
    }

    m_used_tiles.erase(loc);
    if (manually) {
        std::erase_if(m_battlefield_opers, [&loc](const auto& pair) -> bool { return pair.second == loc; });
    }
    cancel_oper_selection(); // 兜底一下, 防止格子上面并没有干员, 导致点到隔壁格子
    return true;
}

bool asst::BattleHelper::set_unit_location(battle::Role role, const std::string& name, const Point& loc)
{
    LogTraceFunction;

    if (!m_normal_tile_info.contains(loc)) {
        LogError << __FUNCTION__ << "| No tile found at" << loc << "for unit" << name;
        return false;
    }

    auto oper_iter = std::ranges::find_if(m_battlefield_opers, [&](const auto& pair) {
        return (role == battle::Role::Unknown || pair.first.role == role) && pair.first.name == name;
    });

    battle::OperNameTag tag;
    if (oper_iter != m_battlefield_opers.cend()) {
        tag = oper_iter->first;
        if (oper_iter->second == loc) {
            LogInfo << __FUNCTION__ << "| Location of unit" << tag.name << "is already" << loc;
            return true;
        }
        // 单位已不在旧格，迁移时同步释放旧格占用
        m_used_tiles.erase(oper_iter->second);
        m_battlefield_opers.erase(oper_iter);
    }
    else {
        // 不在场的单位（装置、设施等）直接登记，使其参与技能用法与自动开技能流程
        tag = { role, name };
        LogInfo << __FUNCTION__ << "| Unit" << name << "not on battlefield, register it at" << loc;
    }

    // 一格只保留一条单位记录：目标格已有占用者时，旧单位的记录整条移除（其名字不再可按名引用）
    if (m_used_tiles.contains(loc)) {
        const auto& pre_oper = m_used_tiles.at(loc);
        LogInfo << __FUNCTION__ << "| remove previous oper" << pre_oper << loc;
        m_battlefield_opers.erase(pre_oper);
        m_used_tiles.erase(loc);
    }

    register_deployed_oper(tag.role, tag.name, loc);
    return true;
}

bool asst::BattleHelper::is_skill_ready(const Point& loc, const cv::Mat& reusable)
{
    cv::Mat image = reusable.empty() ? m_inst_helper.ctrler()->get_image() : reusable;

    auto target_iter = m_normal_tile_info.find(loc);
    if (target_iter == m_normal_tile_info.end()) {
        Log.error("No loc", loc);
        return false;
    }
    const Point& battlefield_point = target_iter->second.pos;
    static const Rect screen_rect = { 0, 0, WindowWidthDefault, WindowHeightDefault };
    if (!screen_rect.include(battlefield_point)) {
        return false;
    }
    BattlefieldClassifier skill_analyzer(image);
    skill_analyzer.set_object_of_interest({ .skill_ready = true });
    skill_analyzer.set_base_point(battlefield_point);

    return skill_analyzer.analyze()->skill_ready.ready;
}

bool asst::BattleHelper::is_skill_ready(const std::string& name, const cv::Mat& reusable)
{
    return is_skill_ready(battle::Role::Unknown, name, reusable);
}

bool asst::BattleHelper::is_skill_ready(battle::Role role, const std::string& name, const cv::Mat& reusable)
{
    auto oper_iter = std::ranges::find_if(m_battlefield_opers, [&](const auto& pair) {
        return (role == battle::Role::Unknown || pair.first.role == role) && pair.first.name == name;
    });
    if (oper_iter == m_battlefield_opers.cend()) {
        LogError << "No oper" << name << "role:" << enum_to_string(role);
        return false;
    }
    return is_skill_ready(oper_iter->second, reusable);
}

bool asst::BattleHelper::use_skill(const std::string& name, int timeout_ms)
{
    return use_skill(battle::Role::Unknown, name, timeout_ms);
}

bool asst::BattleHelper::use_skill(battle::Role role, const std::string& name, int timeout_ms)
{
    LogTraceFunction;

    auto oper_iter = std::ranges::find_if(m_battlefield_opers, [&](const auto& pair) {
        return (role == battle::Role::Unknown || pair.first.role == role) && pair.first.name == name;
    });
    if (oper_iter == m_battlefield_opers.cend()) {
        LogError << "No oper" << name << "role:" << enum_to_string(role);
        return false;
    }

    return use_skill(oper_iter->second, timeout_ms);
}

bool asst::BattleHelper::use_skill(const Point& loc, int timeout_ms)
{
    LogTraceFunction;

    return click_oper_on_battlefield(loc) && click_skill(timeout_ms) && m_inst_helper.sleep(200);
}

asst::BattleHelper::SkillInputResult
    asst::BattleHelper::use_skill(const Point& loc, int timeout_ms, SkillButtonIntent intent)
{
    if (m_inst_helper.need_exit()) {
        return SkillInputResult::Interrupted;
    }
    // The typed path never owns a pause, so it can never resume a user's pause.
    if (!check_pause_button(m_inst_helper.ctrler()->get_image())) {
        return SkillInputResult::Interrupted;
    }
    if (!click_oper_on_battlefield(loc)) {
        return SkillInputResult::Failed;
    }
    const auto result = click_skill(timeout_ms, intent);
    if (result == SkillInputResult::InputIssued) {
        m_inst_helper.sleep(200);
    }
    return result;
}

asst::BattleHelper::SkillButtonState asst::BattleHelper::classify_skill_button(const cv::Mat& top_view)
{
    if (top_view.empty() || top_view.type() != CV_8UC3) {
        return SkillButtonState::Unknown;
    }
    // Positive stop evidence vetoes activation even if readiness also matches.
    Matcher active(top_view);
    active.set_task_info("BattleSkillActiveOnClick-TopView");
    active.set_roi({ 250, 250, 250, 250 });
    if (active.analyze()) {
        return SkillButtonState::Active;
    }
    Matcher ready(top_view);
    ready.set_task_info("BattleSkillActivateOnClick-TopView");
    ready.set_roi({ 250, 250, 250, 250 });
    return ready.analyze() ? SkillButtonState::Ready : SkillButtonState::Unknown;
}

bool asst::BattleHelper::skill_button_click_allowed(SkillButtonState state, SkillButtonIntent intent)
{
    return (intent == SkillButtonIntent::ActivateOnly && state == SkillButtonState::Ready) ||
           (intent == SkillButtonIntent::StopOnly && state == SkillButtonState::Active);
}

asst::BattleHelper::SkillInputResult asst::BattleHelper::dispatch_skill_button(
    SkillButtonState state,
    SkillButtonIntent intent,
    bool input_allowed,
    const std::function<bool()>& click,
    const std::function<bool()>& close_selection)
{
    if (!input_allowed) {
        return SkillInputResult::Interrupted;
    }
    if (state == SkillButtonState::Unknown) {
        return SkillInputResult::Failed;
    }
    if (skill_button_click_allowed(state, intent)) {
        if (click()) {
            return SkillInputResult::InputIssued;
        }
        close_selection();
        return SkillInputResult::Failed;
    }
    if (!close_selection()) {
        return SkillInputResult::Failed;
    }
    return state == SkillButtonState::Active ? SkillInputResult::AlreadyActive : SkillInputResult::AlreadyInactive;
}

bool asst::BattleHelper::record_automatic_skill_result(
    SkillInputResult result,
    battle::SkillUsage& usage,
    int& times,
    int& errors,
    std::chrono::steady_clock::time_point& last_poll,
    std::chrono::steady_clock::time_point now,
    bool suppress_error_backoff)
{
    if (result == SkillInputResult::Interrupted) {
        return false;
    }
    if (result == SkillInputResult::AlreadyActive || result == SkillInputResult::AlreadyInactive) {
        errors = 0;
        last_poll = now;
        return false;
    }
    if (result == SkillInputResult::Failed) {
        if (!suppress_error_backoff && ++errors >= 3) {
            errors = 0;
            last_poll = now + std::chrono::seconds(15);
        }
        return false;
    }
    errors = 0;
    last_poll = now;
    if (usage == battle::SkillUsage::Times && --times == 0) {
        usage = battle::SkillUsage::TimesUsed;
    }
    return true;
}

asst::BattleHelper::SkillInputResult asst::BattleHelper::click_skill(int timeout_ms, SkillButtonIntent intent)
{
    LogTraceFunction;
    const auto start = std::chrono::steady_clock::now();
    // Keep a bounded selected-panel recognition retry without pausing the game.
    const int recognition_timeout = timeout_ms == 0 ? 1200 : timeout_ms;
    cv::Mat top_view;
    while (!m_inst_helper.need_exit()) {
        const auto image = m_inst_helper.ctrler()->get_image();
        if (!check_pause_button(image)) {
            // No cleanup input on an unverified page, user pause or task exit.
            return SkillInputResult::Interrupted;
        }
        top_view = get_top_view(image, true, m_has_multi_stages);
        const auto state = classify_skill_button(top_view);
        if (state != SkillButtonState::Unknown) {
            const auto result = dispatch_skill_button(
                state,
                intent,
                !m_inst_helper.need_exit(),
                [&]() { return m_inst_helper.ctrler()->click(m_skill_button_pos); },
                [&]() { return cancel_oper_selection(); });
            LogInfo << __FUNCTION__ << "Typed skill button result"
                    << (intent == SkillButtonIntent::ActivateOnly ? "activate" : "stop") << static_cast<int>(result)
                    << "Engine transition unverified";
            return result;
        }
        if (recognition_timeout >= 0 &&
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count() >=
                recognition_timeout) {
            break;
        }
        if (!m_inst_helper.sleep(Config.get_options().task_delay)) {
            return SkillInputResult::Interrupted;
        }
    }
    if (m_inst_helper.need_exit()) {
        return SkillInputResult::Interrupted;
    }
    // Only a still-running board owns this selection-cleanup input.
    if (check_pause_button(m_inst_helper.ctrler()->get_image())) {
        cancel_oper_selection();
    }
    return SkillInputResult::Failed;
}

bool asst::BattleHelper::check_pause_button(const cv::Mat& reusable)
{
    cv::Mat image = reusable.empty() ? m_inst_helper.ctrler()->get_image() : reusable;
    Matcher battle_flag_analyzer(image);
    battle_flag_analyzer.set_task_info("BattleOfficiallyBegin");
    bool ret = battle_flag_analyzer.analyze().has_value();

    BattlefieldMatcher battle_flag_analyzer_2(image);
    auto battle_result_opt = battle_flag_analyzer_2.analyze();
    ret &= battle_result_opt && battle_result_opt->pause_button;
    return ret;
}

bool asst::BattleHelper::check_skip_plot_button(const cv::Mat& reusable)
{
    cv::Mat image = reusable.empty() ? m_inst_helper.ctrler()->get_image() : reusable;

    Matcher battle_plot_analyzer(image);
    battle_plot_analyzer.set_task_info("SkipThePreBattlePlot");
    bool ret = battle_plot_analyzer.analyze().has_value();
    if (ret) {
        ProcessTask(this_task(), { "SkipThePreBattlePlot" }).run();
    }
    return ret;
}

bool asst::BattleHelper::check_avatar_dialog(const cv::Mat& reusable)
{
    cv::Mat image = reusable.empty() ? m_inst_helper.ctrler()->get_image() : reusable;

    Matcher battle_plot_analyzer(image);
    battle_plot_analyzer.set_task_info("BattleAvatarDialog");
    bool ret = battle_plot_analyzer.analyze().has_value();
    if (ret) {
        ProcessTask(this_task(), { "BattleAvatarDialog" }).run();
    }
    return ret;
}

bool asst::BattleHelper::check_in_speedup(const cv::Mat& reusable)
{
    cv::Mat image = reusable.empty() ? m_inst_helper.ctrler()->get_image() : reusable;
    Matcher analyzer(image);
    analyzer.set_task_info("BattleSpeedUpCheck");
    return analyzer.analyze().has_value();
}

bool asst::BattleHelper::check_in_battle(const cv::Mat& reusable, bool weak)
{
    cv::Mat image = reusable.empty() ? m_inst_helper.ctrler()->get_image() : reusable;
    if (weak) {
        BattlefieldMatcher analyzer(image);
        auto result = analyzer.analyze();
        m_in_battle = result.has_value();
        if (m_in_battle && !result->pause_button) {
            if (check_skip_plot_button(image)) {
                if (m_in_speedup && !check_in_speedup()) {
                    speed_up(); // 跳过剧情会退出2倍速
                }
            }
            else if (check_avatar_dialog(image)) {
                if (m_in_speedup && !check_in_speedup()) {
                    speed_up(); // 跳过剧情会退出2倍速
                    m_inst_helper.sleep(Config.get_options().task_delay);
                    int times = 0;
                    while (times < 20 && !m_inst_helper.need_exit() && !check_in_speedup()) {
                        speed_up(); // 跳过剧情会退出2倍速
                        m_inst_helper.sleep(Config.get_options().task_delay);
                        times++;
                    }
                }
            }
        }
    }
    else {
        check_skip_plot_button(image);
        m_in_battle = check_pause_button(image);
    }
    return m_in_battle;
}

bool asst::BattleHelper::wait_until_start(bool weak)
{
    LogTraceFunction;

    const auto timeout_duration = std::chrono::seconds(Config.get_options().battle_start_timeout_seconds);
    const auto start_time = std::chrono::steady_clock::now();

    cv::Mat image = m_inst_helper.ctrler()->get_image();
    while (!m_inst_helper.need_exit() && !check_in_battle(image, weak)) {
        if (std::chrono::steady_clock::now() - start_time > timeout_duration) {
            Log.warn("Timeout reached while waiting to start the battle.");
            return false;
        }

        std::this_thread::yield();
        image = m_inst_helper.ctrler()->get_image();
    }
    return true;
}

bool asst::BattleHelper::wait_until_end(bool weak, bool do_strategy)
{
    LogTraceFunction;

    cv::Mat image = m_inst_helper.ctrler()->get_image();
    while (!m_inst_helper.need_exit() && check_in_battle(image, weak)) {
        if (do_strategy) {
            do_strategic_action(image);
        }
        std::this_thread::yield();

        image = m_inst_helper.ctrler()->get_image();
    }
    return true;
}

bool asst::BattleHelper::do_strategic_action(const cv::Mat& reusable)
{
    cv::Mat image = reusable.empty() ? m_inst_helper.ctrler()->get_image() : reusable;
    return use_all_ready_skill(image);
}

bool asst::BattleHelper::use_all_ready_skill(const cv::Mat& reusable)
{
    return use_all_ready_skill_impl(reusable, std::nullopt);
}

bool asst::BattleHelper::use_all_ready_skill(const cv::Mat& reusable, SkillButtonIntent intent)
{
    return use_all_ready_skill_impl(reusable, intent);
}

bool asst::BattleHelper::use_all_ready_skill_impl(const cv::Mat& reusable, std::optional<SkillButtonIntent> intent)
{
    // TODO: 可配置延迟时间
    static constexpr auto min_frame_interval = std::chrono::milliseconds(1500);
    static const bool suppress_error_backoff = std::filesystem::exists("DEBUG_skill_ready.txt");

    bool used = false;
    const auto now = std::chrono::steady_clock::now();
    const cv::Mat image = reusable.empty() ? m_inst_helper.ctrler()->get_image() : reusable;
    for (const auto& [oper_tag, loc] : m_battlefield_opers) {
        const auto& skill_it = std::ranges::find_if(m_skill_usage, [&](const auto& pair) {
            return (pair.first.role == battle::Role::Unknown || pair.first.role == oper_tag.role) &&
                   pair.first.name == oper_tag.name;
        });
        battle::OperNameTag skill_tag;
        if (skill_it == m_skill_usage.cend()) {
            skill_tag = oper_tag;
        }
        else {
            skill_tag = skill_it->first;
        }
        auto& usage = m_skill_usage[skill_tag];
        auto& times = m_skill_times[skill_tag];
        auto& retry = m_skill_error_count[skill_tag];
        auto& last_use_time = m_last_use_skill_time[oper_tag];
        if (usage != SkillUsage::Possibly && usage != SkillUsage::Times) {
            continue;
        }

        if (auto interval = now - last_use_time; min_frame_interval > interval) {
            LogInfo << oper_tag.name << "analyze skill too fast, interval time:"
                    << std::chrono::duration_cast<std::chrono::milliseconds>(interval).count() << " ms";
            continue;
        }

        if (!is_skill_ready(loc, image)) {
            continue;
        }

        LogInfo << "Skill" << oper_tag.name << "is ready";

        // 识别到了，但点进去发现没有。一般来说是识别错了
        if (intent) {
            const auto result = use_skill(loc, 0, *intent);
            if (result == SkillInputResult::Interrupted) {
                return used;
            }
            const bool issued =
                record_automatic_skill_result(result, usage, times, retry, last_use_time, now, suppress_error_backoff);
            used = used || issued;
            continue;
        }
        if (!use_skill(loc, 0)) {
            LogWarn << "Skill" << oper_tag.name << "is not ready";
            if (!suppress_error_backoff) {
                constexpr int MaxRetry = 3;
                constexpr int BackoffSeconds = 15;
                if (++retry >= MaxRetry) {
                    // 原实现是 usage = SkillUsage::NotUse，把该干员的技能整场永久禁用。
                    // 但「图标亮却不点不动」多半是识别抖动或技能处在不可打断的后摇里，
                    // 一次误判就换来整场零技能，代价太大。改成退避一段时间后重试：
                    // 把上次尝试时间推到未来，下一次 now - last_use_time 为负，
                    // 会被上面的 min_frame_interval 检查拦下，天然实现冷却。
                    LogWarn << "Skill" << oper_tag.name << "ready but unusable, back off" << BackoffSeconds
                            << "seconds";
                    retry = 0;
                    last_use_time = now + std::chrono::seconds(BackoffSeconds);
                }
            }
            continue;
        }
        used = true;
        retry = 0;
        m_last_use_skill_time[oper_tag] = now;

        if (usage == SkillUsage::Times) {
            times--;
            if (times == 0) {
                usage = SkillUsage::TimesUsed;
            }
        }
        // image = m_inst_helper.ctrler()->get_image();
    }

    return used;
}

bool asst::BattleHelper::check_and_use_skill(const std::string& name, bool& has_error, const cv::Mat& reusable)
{
    return check_and_use_skill(battle::Role::Unknown, name, has_error, reusable);
}

bool asst::BattleHelper::check_and_use_skill(
    battle::Role role,
    const std::string& name,
    bool& has_error,
    const cv::Mat& reusable)
{
    auto oper_iter = std::ranges::find_if(m_battlefield_opers, [&](const auto& pair) {
        return (role == battle::Role::Unknown || pair.first.role == role) && pair.first.name == name;
    });
    if (oper_iter == m_battlefield_opers.cend()) {
        LogError << "No oper" << name << "role" << enum_to_string(role);
        return false;
    }
    return check_and_use_skill(oper_iter->second, has_error, reusable);
}

bool asst::BattleHelper::check_and_use_skill(const Point& loc, bool& has_error, const cv::Mat& reusable)
{
    const cv::Mat image = reusable.empty() ? m_inst_helper.ctrler()->get_image() : reusable;
    if (!is_skill_ready(loc, image)) {
        return false;
    }
    has_error = !use_skill(loc, 0);
    return true;
}

void asst::BattleHelper::save_map(const cv::Mat& image)
{
    LogTraceFunction;

    auto draw = image.clone();

    for (const auto& [loc, info] : m_normal_tile_info) {
        cv::circle(draw, cv::Point(info.pos.x, info.pos.y), 5, cv::Scalar(0, 255, 0), -1);
        cv::putText(draw, loc.to_string(), cv::Point(info.pos.x - 30, info.pos.y), 1, 1.5, cv::Scalar(0, 0, 255), 2);
    }

    std::string suffix;
    if (++m_camera_count > 1) {
        suffix = "-" + std::to_string(m_camera_count);
    }
    // Keep lossless evidence before annotations obscure small random objects.
    // This is the same observed frame, with no additional capture or game input.
    utils::save_debug_image(image, utils::path("debug") / "map_raw", true, "", m_stage_name + suffix);
    std::vector<int> jpeg_params = { cv::IMWRITE_JPEG_QUALITY, 50, cv::IMWRITE_JPEG_OPTIMIZE, 1 };
    utils::save_debug_image(draw, utils::path("debug") / "map", true, "", m_stage_name + suffix, "jpeg", jpeg_params);
}

bool asst::BattleHelper::click_oper_on_deployment(const std::string& name)
{
    LogTraceFunction;

    auto rect_opt = get_oper_rect_on_deployment(battle::Role::Unknown, name);
    if (!rect_opt) {
        return false;
    }

    return click_oper_on_deployment(*rect_opt);
}

bool asst::BattleHelper::click_oper_on_deployment(battle::Role role, const std::string& name)
{
    LogTraceFunction;

    auto rect_opt = get_oper_rect_on_deployment(role, name);
    if (!rect_opt) {
        return false;
    }

    return click_oper_on_deployment(*rect_opt);
}

bool asst::BattleHelper::click_oper_on_deployment(const Rect& rect)
{
    LogTraceFunction;

    const auto use_oper_task_ptr = Task.get("BattleUseOper");
    m_inst_helper.ctrler()->click(Point { rect.x + rect.width / 2, rect.y + rect.height / 2 });
    m_inst_helper.sleep(use_oper_task_ptr->pre_delay);

    return true;
}

bool asst::BattleHelper::click_oper_on_battlefield(const std::string& name)
{
    return click_oper_on_battlefield(battle::Role::Unknown, name);
}

bool asst::BattleHelper::click_oper_on_battlefield(battle::Role role, const std::string& name)
{
    LogTraceFunction;

    auto oper_iter = std::ranges::find_if(m_battlefield_opers, [&](const auto& pair) {
        return (role == battle::Role::Unknown || pair.first.role == role) && pair.first.name == name;
    });
    if (oper_iter == m_battlefield_opers.cend()) {
        LogError << "No oper" << name << "role" << enum_to_string(role);
        return false;
    }
    return click_oper_on_battlefield(oper_iter->second);
}

bool asst::BattleHelper::click_oper_on_battlefield(const Point& loc)
{
    LogTraceFunction;

    const auto use_oper_task_ptr = Task.get("BattleUseOper");

    auto target_iter = m_normal_tile_info.find(loc);
    if (target_iter == m_normal_tile_info.end()) {
        Log.error("No loc", loc);
        return false;
    }
    const Point& target_point = target_iter->second.pos;

    m_inst_helper.ctrler()->click(target_point);
    m_inst_helper.sleep(use_oper_task_ptr->pre_delay);

    return true;
}

bool asst::BattleHelper::click_retreat()
{
    LogTraceFunction;
    bool deploy_with_pause =
        ControlFeat::support(m_inst_helper.ctrler()->support_features(), ControlFeat::SWIPE_WITH_PAUSE);

    if (deploy_with_pause) {
        ProcessTask(this_task(), { "BattlePause" }).run();
    }
    // return ProcessTask(this_task(), { "BattleOperRetreatJustClick" }).run();
    bool ret = m_inst_helper.ctrler()->click(m_retreat_button_pos);

    if (deploy_with_pause) {
        ProcessTask(this_task(), { "BattlePauseCancel" }).run();
    }
    return ret;
}

bool asst::BattleHelper::click_skill(int timeout_ms)
{
    LogTraceFunction;
    const auto start_time = std::chrono::steady_clock::now();
    bool deploy_with_pause =
        ControlFeat::support(m_inst_helper.ctrler()->support_features(), ControlFeat::SWIPE_WITH_PAUSE);

    bool pausing = false;
    if (timeout_ms == 0 && deploy_with_pause) {
        pausing = ProcessTask(this_task(), { "BattlePause" }).run();
        // 暂停模式下原本只识别一帧：下面的超时判断 timeout_ms == 0 会立刻成立，
        // 单帧识别抖动就会漏放一次技能（实测约 1/3 的释放失败是这种假阴性）。
        // 这里给一个短重试窗口，仍然停留在暂停分支内，不会拖慢战斗节奏。
        timeout_ms = 1200;
    }

    cv::Mat top_view;
    cv::Mat image;
    int retry = 0;
    while (!m_inst_helper.need_exit()) {
        image = m_inst_helper.ctrler()->get_image();
        if (retry > 0 && (retry % 10 == 0) && !check_in_battle(image)) {
            return false;
        }
        top_view = get_top_view(image, true, m_has_multi_stages);
        Matcher skill_analyzer { top_view };
        skill_analyzer.set_task_info("BattleSkillReadyOnClick-TopView");
        skill_analyzer.set_roi({ 250, 250, 250, 250 });
        if (skill_analyzer.analyze()) {
            m_inst_helper.ctrler()->click(m_skill_button_pos);
            if (pausing) {
                ProcessTask(this_task(), { "BattlePauseCancel" }).run();
            }
            return true;
        }
        if (timeout_ms > -1) {
            const auto elapsed_ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start_time)
                    .count();
            if (elapsed_ms >= timeout_ms) {
                break;
            }
        }
        m_inst_helper.sleep(Config.get_options().task_delay);
        ++retry;
    }

    // this means false positive in skill ready detection

#ifdef ASST_DEBUG
    if (!top_view.empty()) {
        // Retain recent false-positive samples for skill-readiness analysis.
        utils::save_debug_image(top_view, utils::path("debug") / "skill", true, "", m_stage_name);
    }
#endif
    cancel_oper_selection();
    if (pausing) {
        ProcessTask(this_task(), { "BattlePauseCancel" }).run();
    }
    return false;
}

bool asst::BattleHelper::cancel_oper_selection()
{
    return ProcessTask(this_task(), { "BattleCancelSelection" }).run();
}

void asst::BattleHelper::fix_swipe_out_of_limit(
    Point& p1,
    Point& p2,
    int width,
    int height,
    int max_distance,
    double radian)
{
    Point direct = Point::zero();
    int distance = 0;
    if (p2.y > height) {
        // 下边界超限
        direct = Point::up();
        distance = p2.y - height;
    }
    else if (p2.x > width) {
        // 右边界超限
        direct = Point::left();
        distance = p2.x - width;
    }
    else if (p2.y < 0) {
        // 上边界超限
        direct = Point::down();
        distance = -p2.y;
    }
    else if (p2.x < 0) {
        // 左边界超限
        direct = Point::right();
        distance = -p2.x;
    }
    else {
        return;
    }

    std::tuple<double, double> adjust_scale = {
        direct.x * std::cos(radian) - direct.y * std::sin(radian),
        direct.y * std::cos(radian) + direct.x * std::sin(radian),
    };

    // 旋转后偏移值会不够，计算补偿比例
    double adjust_more = std::get<0>(adjust_scale) * direct.x + std::get<1>(adjust_scale) * direct.y;

    Point adjust = {
        static_cast<int>(std::get<0>(adjust_scale) / adjust_more * distance),
        static_cast<int>(std::get<1>(adjust_scale) / adjust_more * distance),
    };

    if (auto point_distance = Point::distance(adjust, { 0, 0 }); point_distance > max_distance) {
        adjust = {
            static_cast<int>(adjust.x * max_distance / point_distance),
            static_cast<int>(adjust.y * max_distance / point_distance),
        };
    }

    Log.info(__FUNCTION__, "swipe end_point out of limit, start:", p1, ", end:", p2, ", adjust:", adjust);
    p1 += adjust;
    p2 += adjust;
}

bool asst::BattleHelper::move_camera(const std::pair<double, double>& delta, bool keep_kills)
{
    LogTraceFunction;
    Log.info("move", delta.first, delta.second);

    update_kills(m_inst_helper.ctrler()->get_image());

    // keep_kills 为 false 时（引航者试炼转场）：等待当前波次结束并归零击杀数；
    // 为 true 时（同一波内移动镜头）：跳过等待与归零，击杀数保持连续
    if (!keep_kills) {
        // 还没转场的时候
        if (m_kills != 0) {
            wait_until_end(false);
        }

        m_kills = 0;
        m_total_kills = 0;
    }

    m_camera_shift.first += delta.first;
    m_camera_shift.second += delta.second;

    calc_tiles_info(m_stage_name, -m_camera_shift.first, m_camera_shift.second);
    return update_deployment(true);
}

asst::battle::SelectedObjectIdentity asst::BattleHelper::analyze_detail_page_object_identity(const cv::Mat& image)
{
    battle::SelectedObjectIdentity result;
    if (image.empty()) {
        return result;
    }
    result.name = analyze_detail_page_oper_name(image, battle::Role::Unknown);
    const auto ids = BattleData.get_ids(battle::Role::Unknown, result.name);
    if (ids.size() != 1) {
        return result;
    }
    const auto properties = BattleData.find_oper_by_id(ids.front());
    if (!properties) {
        return result;
    }
    result.id = ids.front();
    result.unique = true;
    result.device = properties->role == battle::Role::Drone;
    return result;
}

std::string asst::BattleHelper::analyze_detail_page_oper_name(const cv::Mat& image, battle::Role role)
{
    const auto& replace_task = Task.get<OcrTaskInfo>("CharsNameOcrReplace");
    const auto& task = Task.get<OcrTaskInfo>(oper_name_ocr_task_name());

    // 使用 OperNameAnalyzer 处理左对齐文本
    OperNameAnalyzer preproc_analyzer(image);
    preproc_analyzer.set_task_info(task);
    preproc_analyzer.set_text_alignment(OperNameAnalyzer::TextAlignment::Left); // 左对齐
    const auto& params = task->special_params;
    preproc_analyzer.set_bin_threshold(params[0]);
    preproc_analyzer.set_bin_expansion(params[1]);
    preproc_analyzer.set_bin_trim_threshold(params[2], params[3]);
    preproc_analyzer.set_bottom_line_height(params[4]);
    preproc_analyzer.set_width_threshold(params[5]);
    preproc_analyzer.set_replace(replace_task->replace_map, replace_task->replace_full);
    auto preproc_result_opt = preproc_analyzer.analyze();

    if (preproc_result_opt && !BattleData.is_name_invalid(role, preproc_result_opt->text)) {
        return preproc_result_opt->text;
    }

    Log.warn("ocr with preprocess got a invalid name, try to use detect model");
    OCRer det_analyzer(image);
    det_analyzer.set_task_info(task);
    det_analyzer.set_replace(replace_task->replace_map, replace_task->replace_full);
    auto det_result_opt = det_analyzer.analyze();
    if (!det_result_opt) {
        return {};
    }
    sort_by_score_(*det_result_opt);
    const auto& det_name = det_result_opt->front().text;

    if (!BattleData.is_name_invalid(role, det_name)) {
        return det_name;
    }

    det_analyzer.save_img(utils::path("debug") / utils::path("battle"));
    return std::string();
}

std::optional<asst::Rect>
    asst::BattleHelper::get_oper_rect_on_deployment(battle::Role role, const std::string& name) const
{
    auto oper_iter = std::ranges::find_if(m_cur_deployment_opers, [&](const auto& oper) {
        return (role == battle::Role::Unknown || oper.role == role) && oper.name == name;
    });
    if (oper_iter == m_cur_deployment_opers.end()) {
        LogError << "No oper" << name << "with role" << enum_to_string(role);
        return std::nullopt;
    }

    return oper_iter->rect;
}

int asst::BattleHelper::elapsed_time()
{
    if (!m_stopwatch_enabled) {
        return -1;
    }
    auto now = std::chrono::steady_clock::now();
    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_stopwatch_start_time).count();
    if (elapsed_ms > std::numeric_limits<int>::max()) {
        Log.error(__FUNCTION__, "| elapsed time exceeds int maximum");
        return std::numeric_limits<int>::max();
    }
    return static_cast<int>(elapsed_ms);
}

void asst::BattleHelper::register_deployed_oper(battle::Role role, const std::string& name, const Point& loc)
{
    m_used_tiles.emplace(loc, battle::OperNameTag { role, name });
    // A reusable roadblock card can cool down while the placed terrain remains.
    // Keep every occupied tile, without treating the barrier as a retreating unit.
    if (is_terrain_roadblock(battle::DeploymentOper { .role = role, .name = name })) {
        return;
    }
    m_battlefield_opers.emplace(battle::OperNameTag { role, name }, loc);
    m_last_use_skill_time.emplace(battle::OperNameTag { role, name }, std::chrono::steady_clock::time_point());
}

void asst::BattleHelper::remove_cooling_from_battlefield(const battle::DeploymentOper& oper)
{
    // A reusable card can cool down while its placed entities remain alive.
    // Release those occupied tiles only from independent per-tile retirement evidence.
    if (!oper.cooling || deployment_kind(oper) != battle::DeploymentKind::Operator) {
        return;
    }
    remove_returned_operator_from_battlefield(oper);
}

bool asst::BattleHelper::remove_returned_operator_from_battlefield(const battle::DeploymentOper& oper)
{
    if (oper.name.empty() || deployment_kind(oper) != battle::DeploymentKind::Operator) {
        return false;
    }
    const battle::OperNameTag tag { oper.role, oper.name };
    const auto tracked = m_battlefield_opers.find(tag);
    if (tracked == m_battlefield_opers.end()) {
        return false;
    }
    const auto location = tracked->second;
    const auto occupied = m_used_tiles.find(location);
    if (occupied != m_used_tiles.end() && occupied->second == tag) {
        m_used_tiles.erase(occupied);
    }
    m_battlefield_opers.erase(tracked);
    LogInfo << __FUNCTION__ << "Observed returned operator card; released prior battlefield occupancy" << tag
            << location << "cooling" << oper.cooling << "available" << oper.available;
    return true;
}

