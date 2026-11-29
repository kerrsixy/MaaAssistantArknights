#pragma once

#include <memory>
#include <string_view>
#include <utility>

#include "AbstractRoguelikeTaskPlugin.h"
#include "Config/Roguelike/RoguelikeStageEncounterConfig.h"
#include "Vision/Roguelike/RoguelikeEncounterOptionAnalyzer.h"

namespace asst::blackflow
{
class BlackFlowSession;
struct EncounterRule;
struct ExpeditionDecision;
}

namespace asst
{
class RoguelikeStageEncounterTaskPlugin : public AbstractRoguelikeTaskPlugin
{
public:
    using Config = RoguelikeStageEncounterConfig;
    using OptionAnalyzer = RoguelikeEncounterOptionAnalyzer;

    using AbstractRoguelikeTaskPlugin::AbstractRoguelikeTaskPlugin;
    virtual ~RoguelikeStageEncounterTaskPlugin() override = default;

    virtual bool verify(AsstMsg msg, const json::value& details) const override;
    void reset_in_run_variables() override;
    void observe_blackflow_expedition_returns();
    bool blackflow_expedition_member_away(std::string_view name) const;

    void set_blackflow_session(std::shared_ptr<blackflow::BlackFlowSession> session)
    {
        m_blackflow_session = std::move(session);
    }

protected:
    virtual bool _run() override;

    std::optional<std::string> handle_single_event(const std::string& event_name);
    static bool satisfies_condition(const Config::ChoiceRequire& requirement, int special_val);
    static size_t process_task(const Config::RoguelikeEvent& event, int special_val);
    int hp(const cv::Mat& image) const;

private:
    friend class BlackFlowExpeditionFormationTestAccess;

    // 一次选择所需的全部配置，由事件默认配置或命中的策略规则生成。
    struct SelectionPlan
    {
        std::vector<std::string> option_text;
        size_t option_num = 0;
        size_t choose = 0; // 从 1 开始编号，0 表示未指定。
        std::vector<std::pair<size_t, size_t>> fallback_choices;
        bool allow_fallback = true;
        bool continue_single_option = false;
    };

    struct SelectedOption
    {
        size_t index = 0;
        bool used_fallback = false;
    };

    static SelectionPlan plan_from_event(const Config::RoguelikeEvent& event, size_t choose_option);
    static SelectionPlan plan_from_rule(const blackflow::EncounterRule& rule);

    bool update_option_list();
    std::optional<std::string> select_blackflow_option(const Config::RoguelikeEvent& event, size_t choose_option);
    std::optional<SelectedOption> select_event_option(const SelectionPlan& plan, std::string_view event_name);
    bool select_analyzed_option(size_t index);
    bool click_analyzed_option(size_t index);
    cv::Mat get_event_image();
    void report_selected_option(
        const Config::RoguelikeEvent& event,
        const SelectedOption& selected,
        const blackflow::EncounterRule* rule);
    void set_blackflow_result(std::string_view base_task);
    void reset_option_list_and_view_data();
    void report_analyzed_options();
    blackflow::ExpeditionDecision assess_blackflow_expedition(bool promotion_option_verified);
    bool select_blackflow_expedition_member();

    struct PendingExpeditionReturn
    {
        std::string run_id;
        std::string name;
        int floor = 0;
        int dispatch_sequence = 0;
        RoguelikeOper before;
    };

    std::vector<PendingExpeditionReturn> m_expedition_returns;
    std::string m_expedition_candidate;
    std::string m_expedition_run;
    mutable bool m_expedition_ui_pending = false;
    mutable bool m_expedition_restore_next = false;
    bool m_expedition_force_rest = false;

    // 黑流各选项条带相似，以得分最高的一项为锚点推算其余位置；界园仍逐项独立匹配。
    [[nodiscard]] static bool anchored_view_enabled(std::string_view theme) noexcept
    {
        return theme == RoguelikeTheme::BlackFlow;
    }

    bool update_view(const cv::Mat& image = cv::Mat());
    void update_anchored_view(const cv::Mat& image);
    void reset_view();
    bool move_to_option_list_head();
    bool move_forward();
    bool move_backward();

    std::optional<std::string> next_event(const Config::RoguelikeEvent& event);
    std::optional<std::string> next_jiegarden_event(const Config::RoguelikeEvent& event);
    std::optional<std::string> continue_blackflow_event(const Config::RoguelikeEvent& event);

    static bool save_img(const cv::Mat& image, std::string_view description = "image");

    std::shared_ptr<blackflow::BlackFlowSession> m_blackflow_session;
    std::string m_reported_event_name;
    mutable bool m_resume_after_stashed_recruit = false;
    OptionAnalyzer::Result m_option_list;
    size_t m_view_begin = 0;
    size_t m_view_end = 0;
    std::vector<int> m_option_y_in_view;
    std::vector<Rect> m_option_rect_in_view;

    static constexpr size_t MAX_SWIPE_TIMES = 1;

    static constexpr int UNDEFINED = -1;
};
}
