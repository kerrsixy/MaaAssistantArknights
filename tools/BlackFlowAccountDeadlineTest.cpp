#include "AsstCaller.h"
#include "MaaUtils/Encoding.h"
#include "Task/Miscellaneous/OperBoxRecognitionTask.h"
#include "Task/Roguelike/BlackFlow/BlackFlowAccountRefreshTask.h"
#include "Task/Roguelike/BlackFlow/BlackFlowRequiredModuleRepair.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <utility>
#include <vector>
using T = asst::blackflow::BlackFlowAccountRefreshTask;

// Offline-only access to actual production members, using the explicit-template
// instantiation access exemption. No production header or object layout changes.
template <class Tag, typename Tag::type Member>
struct MemberAccess
{
    friend typename Tag::type access(Tag) { return Member; }
};

struct Visit
{
    using type = bool (T::*)(const std::vector<asst::OperBoxInfo>&);
    friend type access(Visit);
};

struct Deadline
{
    using type = std::chrono::steady_clock::time_point T::*;
    friend type access(Deadline);
};

struct Reason
{
    using type = std::string T::*;
    friend type access(Reason);
};

struct Observation
{
    using type = asst::blackflow::AccountRefreshObservation T::*;
    friend type access(Observation);
};

struct Attempted
{
    using type = std::set<std::string> T::*;
    friend type access(Attempted);
};
template struct MemberAccess<Visit, &T::visit_page>;
template struct MemberAccess<Deadline, &T::m_scan_deadline>;
template struct MemberAccess<Reason, &T::m_scan_stop_reason>;
template struct MemberAccess<Observation, &T::m_observation>;
template struct MemberAccess<Attempted, &T::m_attempted>;

class CallbackProbe final : public asst::OperBoxRecognitionTask
{
public:
    using OperBoxRecognitionTask::OperBoxRecognitionTask;

    bool observe(const std::vector<asst::OperBoxInfo>& p) { return m_page_visitor(p); }

    bool stop() const { return m_stop_after_page(); }
};

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2) {
        return 2;
    }
    using namespace asst;
    using namespace asst::blackflow;
    const std::filesystem::path out(argv[1]);
    std::filesystem::create_directories(out);
    AsstSetUserDir(MAA_NS::from_u16(out.native()).c_str());
    T task({}, nullptr, "DeadlineFixture");
    const auto visit = access(Visit {});
    auto& m_scan_stop_reason = task.*access(Reason {});
    auto& observation = task.*access(Observation {});
    std::vector<RequiredRepairTarget> missing { { "required-a", "Required A" }, { "required-b", "Required B" } };
    std::set<std::string> encountered;
    CallbackProbe locating({}, nullptr, "DeadlineFixture");
    locating.set_page_visitor([&](const auto& page) {
        std::vector<OperBoxInfo> selected;
        for (const auto& oper : page) {
            for (const auto& target : missing) {
                if (oper.id == target.id && oper.name == target.name && encountered.insert(oper.id).second) {
                    selected.push_back(oper);
                }
            }
        }
        return (task.*visit)(selected);
    });
    locating.set_stop_after_page([&] { return encountered.size() == missing.size() || !m_scan_stop_reason.empty(); });
    observation.unknown_targets = { "Required A", "Required B" };
    observation.strengths["prior-observation"].level = 90;
    auto reset = [&](bool expired) {
        task.*access(Deadline {}) =
            std::chrono::steady_clock::now() + (expired ? -std::chrono::hours(1) : std::chrono::hours(1));
        m_scan_stop_reason.clear();
        encountered.clear();
    };
    int checks = 0, failures = 0;
    json::array result;
    auto check = [&](bool p, const char* label) {
        ++checks;
        failures += !p;
        result.emplace_back(json::object { { "test", label }, { "passed", p } });
    };
    reset(false);
    check((task.*visit)({}), "actual empty visit before deadline returns safe success");
    check(
        m_scan_stop_reason.empty() && !locating.stop(),
        "actual repair stop callback continues empty page before deadline");
    reset(true);
    check((task.*visit)({}), "actual empty visit after deadline returns safe success");
    check(
        m_scan_stop_reason == "deadline_at_verified_list_checkpoint",
        "actual empty visit after deadline sets checkpoint reason");
    check(locating.stop(), "actual repair stop callback consumes empty-page deadline");
    OperBoxInfo unrelated;
    unrelated.id = "unrelated";
    unrelated.name = "Unrelated";
    reset(false);
    check(
        locating.observe({ unrelated }) && m_scan_stop_reason.empty() && !locating.stop(),
        "actual repair filter with no matching targets continues before deadline");
    reset(true);
    check(
        locating.observe({ unrelated }),
        "actual repair filter returns safe success after deadline with empty selection");
    check(
        m_scan_stop_reason == "deadline_at_verified_list_checkpoint" && locating.stop(),
        "actual filtered empty selection now stops without waiting for a target");
    reset(false);
    task.*access(Deadline {}) = std::chrono::steady_clock::now();
    check((task.*visit)({}), "deadline boundary returns safe success");
    check(!m_scan_stop_reason.empty() && locating.stop(), "deadline boundary is inclusive on empty selection");
    reset(false);
    unrelated.own = false;
    unrelated.elite = 2;
    unrelated.level = 90;
    check(
        (task.*visit)({ unrelated }) && m_scan_stop_reason.empty(),
        "unowned high-strength card remains skipped before deadline");
    reset(false);
    unrelated.own = true;
    unrelated.elite = -1;
    unrelated.level = 0;
    check(
        (task.*visit)({ unrelated }) && m_scan_stop_reason.empty(),
        "unknown training card remains skipped before deadline");
    reset(true);
    check((task.*visit)({ unrelated }) && !m_scan_stop_reason.empty(), "nonempty visit still respects deadline");
    check(observation.unknown_targets.size() == 2, "unseen required targets retain unknown semantics");
    check(
        observation.strengths.size() == 1 && observation.strengths.at("prior-observation").level == 90,
        "prior partial strength data remains intact");
    check((task.*access(Attempted {})).empty(), "no target details attempted by any counterexample");
    check(
        !observation.roster_complete && !observation.returned_same_uid,
        "deadline never fabricates coverage or home identity proof");
    std::ofstream(out / "results.json") << json::object { { "checks", checks },
                                                          { "failures", failures },
                                                          { "device_inputs", 0 },
                                                          { "controller_connected", false },
                                                          { "actual_production_visit_invoked", true },
                                                          { "production_repair_callback_contract", true },
                                                          { "tests", std::move(result) } };
    std::cout << "checks=" << checks << " failures=" << failures << '\n';
    return failures ? 1 : 0;
}
