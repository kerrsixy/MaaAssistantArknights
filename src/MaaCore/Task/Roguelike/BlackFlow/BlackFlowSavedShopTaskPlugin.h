#pragma once

#include "BlackFlowTaskPluginBase.h"
#include "Vision/Roguelike/RoguelikePreparationAnalyzer.h"

#ifdef ASST_DEBUG
namespace asst::blackflow
{
struct SavedShopServiceRequest
{
    std::string uid;
    std::string client;
    int floor = 0;
    bool continue_exploration = false;
    std::string roster_file;
    std::unordered_map<std::string, RoguelikeOper> expected_party;
};

std::optional<SavedShopServiceRequest>
    parse_saved_shop_service_request(const json::value& params, std::string* error = nullptr);
std::optional<int> recognize_saved_shop_service(const cv::Mat& image, int expected_floor);
bool recognize_saved_shop_service_map(const cv::Mat& image);
[[nodiscard]] bool verify_saved_shop_formation_observations(
    const std::vector<PreparationOperatorObservation>& observations,
    const SavedShopServiceRequest& request,
    std::string* error = nullptr);
[[nodiscard]] bool verify_saved_shop_formation_party(
    const RoguelikeStatus& status,
    const SavedShopServiceRequest& request,
    int after_sequence,
    std::string* error = nullptr);

class BlackFlowSavedShopTaskPlugin final : public BlackFlowTaskPluginBase
{
public:
    using BlackFlowTaskPluginBase::BlackFlowTaskPluginBase;
    bool load_params(const json::value& params) override;
    bool verify(AsstMsg msg, const json::value& details) const override;
    void set_service_scope(
        std::vector<std::pair<std::string, std::optional<TaskList>>> previous_next,
        std::vector<std::pair<TaskPluginPtr, bool>> previous_enable);
    bool restore_service_scope(ProcessTask& task);

protected:
    bool _run() override;

private:
    enum class PendingWork
    {
        None,
        Account,
        Formation,
        Ready,
        Map,
        Handoff
    };
    std::optional<SavedShopServiceRequest> m_request;
    mutable PendingWork m_pending = PendingWork::None;
    bool m_account_verified = false;
    int m_formation_baseline_sequence = -1;
    int m_party_verified_sequence = -1;
    bool m_started = false;
    bool m_finished = false;
    std::vector<std::pair<std::string, std::optional<TaskList>>> m_previous_next;
    std::vector<std::pair<TaskPluginPtr, bool>> m_previous_enable;
};
}
#endif
