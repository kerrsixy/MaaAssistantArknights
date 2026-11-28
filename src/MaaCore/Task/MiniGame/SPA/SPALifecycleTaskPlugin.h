#pragma once

#include <chrono>
#include <functional>

#include "SPALifecycle.h"
#include "Task/AbstractTaskPlugin.h"

namespace asst::spa
{
class LifecycleTaskPlugin final : public AbstractTaskPlugin
{
public:
    LifecycleTaskPlugin(
        const AsstCallback& callback,
        Assistant* inst,
        std::string_view chain,
        std::function<bool()> execute,
        std::string client_type,
        std::string mode = "independent",
        std::optional<int> fresh_independent_difficulty = std::nullopt);
    bool verify(AsstMsg msg, const json::value& details) const override;
    void observe_event(AsstMsg msg, const json::value& details);

    void note_battle(bool seen) { m_battle_seen = m_battle_seen || seen; }

    void note_solo_result(const json::object& result);

    void note_input_reconciliation(std::string_view event) { m_reconciliation_event = event; }

    void allow_joint_commendation(bool allowed) { m_allow_joint_commendation = allowed; }

protected:
    bool _run() override;

private:
    void commend_joint_teammates(const json::value& state);

    std::function<bool()> m_execute;
    std::string m_client_type;
    std::string m_mode;
    std::optional<int> m_fresh_independent_difficulty;
    bool m_fresh_independent_start_issued = false;
    bool m_fresh_independent_hud_verified = false;
    mutable std::string m_phase;
    std::optional<json::object> m_result;
    std::optional<json::object> m_personal_result;
    bool m_battle_seen = false;
    bool m_allow_joint_commendation = false;
    bool m_joint_commendation_attempted = false;
    std::string m_reconciliation_event;
    LifecycleNavigationGuard m_navigation_guard;
    LifecycleLoadingGrace m_loading_grace;
    int m_dispatches = 0;
    std::optional<std::chrono::steady_clock::time_point> m_joint_search_started;
    std::optional<std::chrono::steady_clock::time_point> m_result_return_started;
    std::optional<std::chrono::steady_clock::time_point> m_reconnecting_result_since;
};
}
