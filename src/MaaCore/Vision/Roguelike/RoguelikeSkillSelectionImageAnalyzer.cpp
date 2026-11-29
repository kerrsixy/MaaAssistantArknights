#include "RoguelikeSkillSelectionImageAnalyzer.h"

#include "MaaUtils/NoWarningCV.hpp"

#include "Config/Roguelike/RoguelikeRecruitConfig.h"
#include "Config/TaskData.h"
#include "Utils/Logger.hpp"
#include "Utils/StringMisc.hpp"
#include "Vision/Matcher.h"
#include "Vision/MultiMatcher.h"
#include "Vision/RegionOCRer.h"
#include "Vision/Roguelike/RoguelikePreparationAnalyzer.h"

bool asst::RoguelikeSkillSelectionImageAnalyzer::analyze()
{
    return analyze("RoguelikeSkillSelectionFlag");
}

bool asst::RoguelikeSkillSelectionImageAnalyzer::analyze(const std::string& flag_task_name)
{
    m_result.clear();
    m_team_full = false;
    const auto task = Task.get<MatchTaskInfo>(flag_task_name);
    if (!task) {
        return false;
    }
    const bool blackflow = flag_task_name == "BlackFlowPreparationStableSkillFlag";
    Rect canonical_move;
    if (blackflow) {
        const auto stable = Task.get<MatchTaskInfo>("BlackFlowPreparationStableCard");
        if (!stable || stable->rect_move.empty() || !RoguelikePreparationAnalyzer::skill_page_visible(m_image)) {
            return false;
        }
        canonical_move = stable->rect_move;
    }
    MultiMatcher flag_analyzer(m_image);
    flag_analyzer.set_task_info(task);

    if (!flag_analyzer.analyze()) {
        return false;
    }

    const auto& flags = flag_analyzer.get_result();

    if (flags.size() > 13) {
        // https://github.com/MaaAssistantArknights/MaaAssistantArknights/issues/669
        // 不知道为什么会匹配出来一堆结果，得分完全相同，坐标间隔还特别有规律。这种情况直接报错然后重试
        Log.error("Too many flags");
        return false;
    }

    int unknown_index = 0;
    for (const auto& flag : flags) {
        if (blackflow && !Rect(0, 0, m_image.cols, m_image.rows).include(flag.rect.move(canonical_move))) {
            continue;
        }
        const auto origin = task->rect_move.empty() ? flag.rect : flag.rect.move(task->rect_move);
        if (!Rect(0, 0, m_image.cols, m_image.rows).include(origin)) {
            continue;
        }
        std::string name = name_analyze(origin);
        auto skills = skill_analyze(origin);
        if (skills.empty()) {
            continue;
        }
        if (name.empty()) {
            name = "Unknown" + std::to_string(unknown_index++);
        }
        m_result.emplace(std::move(name), std::move(skills));
    }

    team_full_analyze();

    return !m_result.empty();
}

std::string asst::RoguelikeSkillSelectionImageAnalyzer::name_analyze(const Rect& roi)
{
    RegionOCRer analyzer(m_image);
    auto name_task_ptr = Task.get<OcrTaskInfo>("RoguelikeSkillSelectionName");
    analyzer.set_task_info(name_task_ptr);
    analyzer.set_roi(roi.move(name_task_ptr->roi));
    analyzer.set_replace(
        std::dynamic_pointer_cast<OcrTaskInfo>(Task.get("CharsNameOcrReplace"))->replace_map,
        std::dynamic_pointer_cast<OcrTaskInfo>(Task.get("CharsNameOcrReplace"))->replace_full);

    if (!analyzer.analyze()) {
        return {};
    }
    return analyzer.get_result().text;
}

std::vector<asst::Rect> asst::RoguelikeSkillSelectionImageAnalyzer::skill_analyze(const Rect& roi)
{
    static const std::array<std::string, 3> TasksName = {
        "RoguelikeSkillSelectionMove1",
        "RoguelikeSkillSelectionMove2",
        "RoguelikeSkillSelectionMove3",
    };
    std::vector<Rect> result;
    result.reserve(TasksName.size());

    for (const std::string& task_name : TasksName) {
        result.emplace_back(roi.move(Task.get(task_name)->rect_move));
    }
    return result;
}

void asst::RoguelikeSkillSelectionImageAnalyzer::team_full_analyze()
{
    Matcher analyzer(m_image);
    analyzer.set_task_info("RoguelikeSkillSelectionTeamFull");
    m_team_full = !analyzer.analyze();
}
