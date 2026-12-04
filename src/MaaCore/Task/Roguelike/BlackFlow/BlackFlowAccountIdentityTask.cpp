#include "BlackFlowAccountIdentityTask.h"

#include "Controller/Controller.h"
#include "Task/ProcessTask.h"
#include "Utils/Logger.hpp"
#include "Vision/Miscellaneous/PipelineAnalyzer.h"
#include "Vision/Oper/AccountUidImageAnalyzer.h"

bool asst::blackflow::BlackFlowAccountIdentityTask::return_home()
{
    if (need_exit()) {
        return false;
    }
    // Reuse established QuickSwitch images/actions, replacing their self and
    // loading loops locally. Each of the three possible clicks runs once.
    const std::string prefix = "BlackFlowAccountScan@Home@QuickSwitch";
    const TaskList pages { "BlackFlowAccountScan@Home", "BlackFlowAccountScan@HomeCurrent" };
    ProcessTask recover(*this, { "BlackFlowAccountScan@ReturnHome" });
    recover.set_retry_times(2);
    for (const auto& suffix : { "@ToHome@Open", "@ToHome@Entry", "@Confirm" }) {
        recover.set_times_limit(prefix + suffix, 1);
        recover.set_post_delay(prefix + suffix, 1000);
    }
    const bool overrides =
        recover.override_next(prefix + "@ToHome@Open", { prefix + "@ToHome@Entry" }) &&
        recover.override_next(prefix + "@ToHome@Entry", { pages[0], pages[1], prefix + "@Confirm" }) &&
        recover.override_next(prefix + "@Confirm", pages);
    if (!overrides || !recover.run() || need_exit()) {
        return false;
    }
    PipelineAnalyzer home(ctrler()->get_image());
    home.set_tasks({ "BlackFlow@Roguelike@AccountRead" });
    return home.analyze().has_value() && ctrler()->get_client_type() == "Bilibili";
}

bool asst::blackflow::BlackFlowAccountIdentityTask::_run()
{
    m_uid.clear();
    if (need_exit() || ctrler()->get_client_type() != "Bilibili") {
        return false;
    }
    int capture_attempts = 0;
    std::optional<AccountUidImageObservation> observed;
    const auto initial = ctrler()->get_image();
    PipelineAnalyzer profile(initial);
    profile.set_tasks({ "BlackFlowAccountIdentity@SelfProfilePage" });
    if (profile.analyze()) {
        ++capture_attempts;
        observed = AccountUidImageAnalyzer(initial).self_profile();
    }
    else {
        PipelineAnalyzer home(initial);
        home.set_tasks({ "BlackFlow@Roguelike@AccountRead" });
        // The refresh caller can still be in the operator box. Recover through
        // the same finite home path before the single own-profile visit.
        if (!home.analyze() && !return_home()) {
            LogError << __FUNCTION__ << "Independent identity could not reach a positive home page";
            return false;
        }
        ProcessTask open(*this, { "BlackFlowAccountIdentity@OpenSelfProfile" });
        // The friend entry can open the remembered tab several seconds after the input.
        // Retry page recognition while limiting the entry and tab actions to one each.
        open.set_retry_times(5);
        open.set_times_limit("BlackFlowAccountIdentity@OpenSelfProfile", 1);
        if (open.run()) {
            for (int shot = 0; shot < 3 && !need_exit(); ++shot) {
                ++capture_attempts;
                observed = AccountUidImageAnalyzer(ctrler()->get_image()).self_profile();
                if (observed) {
                    break;
                }
                if (shot != 2 && !sleep(300)) {
                    break;
                }
            }
        }
    }
    // Even an unrecognized UID must leave the single visit through a bounded
    // home return. No UID is published until both independent proof and return.
    const bool returned_home = return_home();
    if (!observed || !returned_home) {
        LogError << __FUNCTION__ << "Independent self-profile UID agreement or bounded home return failed";
        return false;
    }
    m_uid = observed->uid;
    auto receipt = basic_info_with_what("BlackFlowNativeIdentityVerified");
    receipt["details"] = json::object { { "source", "self_profile_full_and_id_row" },
                                        { "returned_home", true },
                                        { "full_score", observed->full_score },
                                        { "row_score", observed->row_score },
                                        { "capture_attempts", capture_attempts } };
    callback(AsstMsg::SubTaskExtraInfo, receipt);
    return true;
}
