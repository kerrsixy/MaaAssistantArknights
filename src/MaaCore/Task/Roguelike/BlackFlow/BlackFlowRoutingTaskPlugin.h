#pragma once

#include "BlackFlowTaskPluginBase.h"

namespace asst::blackflow
{
class BlackFlowRoutingTaskPlugin final : public BlackFlowTaskPluginBase
{
public:
    using BlackFlowTaskPluginBase::BlackFlowTaskPluginBase;

    virtual bool verify(AsstMsg msg, const json::value& details) const override;
    virtual void reset_in_run_variables() override;

protected:
    virtual bool _run() override;

private:
    enum class PendingWork
    {
        None,
        MapPrepared,
        ObserveAndPlan,
        ResumePendingMove,
        ReplanCurrentMap,
    };

    mutable PendingWork m_pending = PendingWork::None;
    enum class MapRecoveryStage
    {
        None,
        ViewportReset,
        PageRecovery,
    };
    MapRecoveryStage m_map_recovery_stage = MapRecoveryStage::None;
    bool m_recovering_unverified_route = false;
    // 当前选点阶段跨回调沿用更新后的地图，直到行动提交、背包清理、会话终止或重置。
    bool m_replan_current_map = false;
    // A failed/partial inventory attempt must return through a full map refresh.
    bool m_inventory_preflight_allowed = true;
    int m_move_confirmation_dismiss_retries = 0;
};
} // namespace asst::blackflow
