#include "RoguelikeDifficultySelectionTaskPlugin.h"

#include "Config/TaskData.h"
#include "Controller/Controller.h"
#include "MaaUtils/NoWarningCV.hpp"
#include "Task/ProcessTask.h"
#include "Utils/Logger.hpp"
#include "Vision/Matcher.h"
#include "Vision/OCRer.h"

bool asst::RoguelikeDifficultySelectionTaskPlugin::load_params([[maybe_unused]] const json::value& params)
{
    m_config->set_observed_difficulty(std::nullopt);
    m_current_difficulty = -1;
    m_has_changed = false;
    const RoguelikeMode mode = m_config->get_mode();

    // 深入调查和月度小队模式不需要选择难度
    if (mode == RoguelikeMode::Exploration || mode == RoguelikeMode::Squad) {
        return false;
    }

    // 为刷开局模式设置专用难度
    if (mode == RoguelikeMode::Collectible || mode == RoguelikeMode::BlackFlowStartRun) {
        if (m_config->get_difficulty() == -1) {
            m_collectible_difficulty = -1; // 当前难度只能用当前难度烧水
        }
        else {
            const std::string& theme = m_config->get_theme();
            const std::string& squad = params.get("squad", "");
            const std::string& collectible_mode_squad = params.get("collectible_mode_squad", squad);
            if (theme == RoguelikeTheme::JieGarden && collectible_mode_squad == "指挥分队" &&
                // 界园指挥分队可用 3 难快速烧水
                m_config->get_difficulty() >= 3) {
                m_collectible_difficulty = 3;
            }
            else {
                m_collectible_difficulty = 0;
            }
        }
    }

    /*auto opt = params.find<int>("difficulty");
    return opt && *opt != -1;*/
    return true;
}

bool asst::RoguelikeDifficultySelectionTaskPlugin::verify(AsstMsg msg, const json::value& details) const
{
    if (msg != AsstMsg::SubTaskStart || details.get("subtask", std::string()) != "ProcessTask") {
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
    if (task_view.ends_with("Roguelike@GamePass")) {
        m_has_changed = false;
    }
    if (task_view == "Roguelike@StartExplore") { // 烧水时候调来调去的干脆不走
        return m_config->get_mode() == RoguelikeMode::Collectible ||
               m_config->get_mode() == RoguelikeMode::BlackFlowStartRun || !m_has_changed;
    }
    else {
        return false;
    }
}

bool asst::RoguelikeDifficultySelectionTaskPlugin::_run()
{
    LogTraceFunction;

    if (m_config->get_run_for_collectible()) {
        Log.info(__FUNCTION__, "| Running for collectible");
    }

    const int difficulty = m_config->get_run_for_collectible() ? m_collectible_difficulty : m_config->get_difficulty();
    Log.info(__FUNCTION__, "| current_difficulty:", m_current_difficulty, "next difficulty:", difficulty);

    if (m_config->get_theme() == RoguelikeTheme::BlackFlow) {
        if (select_blackflow_difficulty(difficulty)) {
            m_has_changed = true;
            return true;
        }

        LogError << __FUNCTION__ << "Unable to verify BlackFlow difficulty; exploration was not started"
                 << "requested:" << difficulty << "observed:" << m_current_difficulty;
        auto info = basic_info();
        info["what"] = "BlackFlowDifficultySelectionFailed";
        info["details"] = json::object { { "requested", difficulty }, { "observed", m_current_difficulty } };
        save_img(utils::path("debug/roguelike"), true);
        callback(AsstMsg::SubTaskError, info);
        if (auto* process = dynamic_cast<ProcessTask*>(m_task_ptr)) {
            process->fail_current_action();
        }
        return false;
    }

    // 仅在插件记录的当前难度与目标难度不一致时重新选择难度
    select_difficulty(difficulty);

    m_has_changed = true;
    return true;
}

int asst::RoguelikeDifficultySelectionTaskPlugin::detect_current_difficulty() const
{
    LogTraceFunction;
    m_config->set_observed_difficulty(std::nullopt);

    cv::Mat image = ctrler()->get_image();
    const auto name = m_config->get_theme() + "@Roguelike@ChooseDifficulty_AnalyzeCurrentDifficulty";
    if (m_config->get_theme() == RoguelikeTheme::BlackFlow) {
        const auto task = Task.get<OcrTaskInfo>(name);
        const auto roi = make_rect<cv::Rect>(task->roi);
        if (image.empty() || (roi & cv::Rect(0, 0, image.cols, image.rows)) != roi) {
            return -1;
        }

        // The selected digit is saturated; the foliage printed behind it is
        // muted and can make OCR mistake the upper loop of 9 for a complete 0.
        image = image.clone();
        cv::Mat hsv, digit;
        cv::cvtColor(image(roi), hsv, cv::COLOR_BGR2HSV);
        cv::inRange(hsv, cv::Scalar(0, 125, 75), cv::Scalar(179, 255, 255), digit);
        if (cv::countNonZero(digit) < 500) {
            return -1;
        }
        cv::cvtColor(digit, image(roi), cv::COLOR_GRAY2BGR);
    }
    OCRer analyzer(image);
    analyzer.set_task_info(name);
    if (analyzer.analyze()) {
        const std::string text = analyzer.get_result().front().text;
        Log.info("Detected difficulty text:", text);
        int difficulty;
        if (!utils::chars_to_number(text, difficulty)) {
            Log.error("Failed to convert difficulty text to number. Text =", text);
            return -1;
        }
        if (difficulty < 0 || difficulty > 20) {
            LogWarn << __FUNCTION__ << "Difficulty OCR is outside the supported range" << difficulty;
            return -1;
        }
        m_config->set_observed_difficulty(difficulty);
        return difficulty;
    }
    else {
        Log.error("OCR failed. Cannot detect difficulty.");
        return -1;
    }
}

int asst::RoguelikeDifficultySelectionTaskPlugin::detect_current_difficulty_with_retry(const int max_retry) const
{
    int difficulty = -1;
    for (int retry = 0; retry <= max_retry; ++retry) {
        difficulty = detect_current_difficulty();
        if (difficulty >= 0) {
            break;
        }
        LogWarn << __FUNCTION__ << "| failed to detect current difficulty, retry:" << retry + 1 << "/" << max_retry + 1;
        if (m_config->get_theme() == RoguelikeTheme::BlackFlow && retry < max_retry && !sleep(250)) {
            break;
        }
    }
    return difficulty;
}

bool asst::RoguelikeDifficultySelectionTaskPlugin::select_blackflow_difficulty(const int difficulty)
{
    if (difficulty == -1) {
        return true;
    }

    const std::string prefix = "BlackFlow@Roguelike@ChooseDifficulty";
    if (!ProcessTask(*this, { prefix + "Enter" }).set_retry_times(2).run()) {
        return false;
    }

    OCRer confirm(ctrler()->get_image());
    confirm.set_task_info(prefix + "Confirm");
    if (!confirm.analyze()) {
        return false;
    }

    m_current_difficulty = detect_current_difficulty_with_retry();
    constexpr int max_difficulty = 20;
    if (difficulty == INT_MAX) {
        // The digit above the selected level is blank at the top of the list.
        // Higher levels that are still visible use gray digits.
        const auto has_higher_row = [&]() -> std::optional<bool> {
            const auto image = ctrler()->get_image();
            const cv::Rect upper_digit(438, 164, 185, 121);
            if (image.empty() || (upper_digit & cv::Rect(0, 0, image.cols, image.rows)) != upper_digit) {
                return std::nullopt;
            }
            cv::Mat gray;
            cv::cvtColor(image(upper_digit), gray, cv::COLOR_BGR2GRAY);
            return cv::countNonZero(gray > 65) >= 500;
        };
        auto higher_row = has_higher_row();
        for (int step = 0; m_current_difficulty >= 0 && higher_row == true && step < 4; ++step) {
            if (!ProcessTask(*this, { prefix + "SwipeHigher" }).set_retry_times(0).run()) {
                return false;
            }
            m_current_difficulty = detect_current_difficulty_with_retry();
            higher_row = has_higher_row();
        }
        if (higher_row != false) {
            return false;
        }
    }
    for (int step = 0; difficulty != INT_MAX && m_current_difficulty >= 0 && m_current_difficulty != difficulty &&
                       step < max_difficulty;
         ++step) {
        const bool higher = m_current_difficulty < difficulty;
        const int adjacent = m_current_difficulty + (higher ? 1 : -1);
        const std::string task_name = prefix + (higher ? "Higher" : "Lower");
        if (!ProcessTask(*this, { task_name }).set_retry_times(0).run()) {
            return false;
        }
        const int previous = m_current_difficulty;
        m_current_difficulty = detect_current_difficulty_with_retry();
        if (m_current_difficulty != adjacent) {
            LogWarn << __FUNCTION__ << "Difficulty did not move to the adjacent option" << previous << adjacent
                    << m_current_difficulty;
            return false;
        }
    }

    if (m_current_difficulty < 0 || (difficulty != INT_MAX && m_current_difficulty != difficulty)) {
        return false;
    }
    const int verified_difficulty = m_current_difficulty;
    m_config->set_observed_difficulty(std::nullopt);
    if (!ProcessTask(*this, { prefix + "Confirm" }).set_retry_times(2).run()) {
        return false;
    }

    Matcher lobby(ctrler()->get_image());
    lobby.set_task_info("BlackFlow@Roguelike@StartExplore-EnterCheck");
    if (!lobby.analyze()) {
        return false;
    }
    m_config->set_observed_difficulty(verified_difficulty);
    return true;
}

bool asst::RoguelikeDifficultySelectionTaskPlugin::select_difficulty(const int difficulty)
{
    LogTraceFunction;

    const std::string& theme = m_config->get_theme();
    static std::unordered_set<std::string> initialized_themes;

    if (!initialized_themes.contains(theme)) {
        ProcessTask(*this, { theme + "@Roguelike@ChooseDifficultyEnter" }).run();

        // 第一次运行肉鸽或者重装游戏后没有难度按钮，先判断下有没有 Confirm，没有就点一下 StartExplore
        OCRer confirm_matcher(ctrler()->get_image());
        confirm_matcher.set_task_info(theme + "@Roguelike@ChooseDifficultyConfirm");
        if (!confirm_matcher.analyze()) {
            Log.warn("Failed to find difficulty selection UI. Try to click Roguelike@StartExplore.");
            Matcher start_explore_matcher(ctrler()->get_image());
            start_explore_matcher.set_task_info(theme + "@Roguelike@StartExplore");
            if (start_explore_matcher.analyze()) {
                ctrler()->click(start_explore_matcher.get_result().rect);
            }
            else {
                Log.error("Failed to find Roguelike@StartExplore button. Cannot proceed with difficulty selection.");
                return false;
            }
        }

        if (difficulty == m_current_difficulty) {
            Log.info("Current difficulty is already set to the target difficulty:", difficulty);
            ProcessTask(*this, { theme + "@Roguelike@ChooseDifficultyConfirm" }).run();
            initialized_themes.insert(theme);
            return true;
        }
        initialized_themes.insert(theme);
    }
    else {
        if (difficulty == m_current_difficulty) {
            Log.info("Current difficulty is already set to the target difficulty:", difficulty);
            return true;
        }
        ProcessTask(*this, { theme + "@Roguelike@ChooseDifficultyEnter" }).run();
    }

    if (difficulty == INT_MAX) {
        ProcessTask(*this, { "SwipeToTheDown" }).run();
        ProcessTask(*this, { "SwipeToTheDown" }).run();
        m_current_difficulty = detect_current_difficulty_with_retry();
    }
    else if (difficulty == 0) {
        ProcessTask(*this, { "SwipeToTheUp" }).run();
        ProcessTask(*this, { "SwipeToTheUp" }).run();
        m_current_difficulty = detect_current_difficulty_with_retry();
    }
    else {
        m_current_difficulty = detect_current_difficulty_with_retry();
        Log.info("Target difficulty:", difficulty);
        Log.info("Current difficulty:", m_current_difficulty);
        if (m_current_difficulty != difficulty) {
            if (m_current_difficulty < difficulty) {
                ProcessTask(*this, { "SwipeToTheDown" }).run();
                ProcessTask(*this, { "SwipeToTheDown" }).run();
            }
            std::vector<std::string> difficulty_list;
            for (int i = 20; i >= difficulty; --i) { // 难度识别内容为 20 ~ difficulty
                difficulty_list.push_back(std::to_string(i));
            }
            Task.get<OcrTaskInfo>(theme + "@Roguelike@ChooseDifficulty_Specified")->text = difficulty_list;
            ProcessTask(*this, { theme + "@Roguelike@ChooseDifficulty_Specified", "Stop" }).run();
            m_current_difficulty = detect_current_difficulty_with_retry();
        }
    }

    Log.info("Target difficulty:", difficulty);
    Log.info("Current difficulty:", m_current_difficulty);

    ProcessTask(*this, { theme + "@Roguelike@ChooseDifficultyConfirm" }).run();

    return true;
}
