#include "BlackFlowRoutingTaskPlugin.h"
#include "BlackFlowCombatReadiness.h"
#include "BlackFlowLifecycleTaskPlugin.h"

#include "BlackFlowRoutingLoop.h"

#include "Config/TaskData.h"
#include "Controller/Controller.h"
#include "Utils/Logger.hpp"
#include "Vision/Matcher.h"

namespace asst::blackflow
{
namespace
{
// 首次完整确认耗尽时关闭预览面板并重新选择；再次耗尽时重开当前局。
constexpr int MoveConfirmationDismissRetryLimit = 1;
constexpr int MovePreviewDismissRetryLimit = 2;
}

bool movement_inventory_map_ready(const cv::Mat& image)
{
    if (image.empty()) {
        return false;
    }
    const auto matches = [&](std::string_view task) {
        const auto info = Task.get<MatchTaskInfo>(task);
        if (info == nullptr) {
            return false;
        }
        Matcher matcher(image);
        matcher.set_task_info(info);
        return matcher.analyze().has_value();
    };
    if (Task.get("BlackFlow@Roguelike@InventoryCleanupClose") == nullptr ||
        Task.get("BlackFlow@Roguelike@MovePreviewConfirm") == nullptr) {
        return false;
    }
    return matches("BlackFlow@Roguelike@MapPrepare-Ready") && !matches("BlackFlow@Roguelike@InventoryCleanupClose") &&
           !matches("BlackFlow@Roguelike@MovePreviewConfirm");
}

bool BlackFlowRoutingTaskPlugin::verify(AsstMsg msg, const json::value& details) const
{
    if (details.get("subtask", std::string()) != "ProcessTask") {
        return false;
    }
    const std::string task = details.get("details", "task", "");
    if (msg == AsstMsg::SubTaskCompleted && task == "BlackFlow@Roguelike@MapPrepare-Ready") {
        m_pending = PendingWork::MapPrepared;
        return true;
    }
    if (msg != AsstMsg::SubTaskStart) {
        return false;
    }
    // RoutingAction is a shared placeholder.  After a move is committed the
    // node plugin also listens to it to bind the pending page to the selected
    // node.  If routing observes it as well, it rebuilds the map while the
    // node page is still open and the page is lost.  Routing-Enter/Routing
    // are the only entry points that need a routing cycle; leave the
    // placeholder to BlackFlowNodeTaskPlugin when a page is dispatchable.
    if (task == "BlackFlow@Roguelike@Routing-Enter" || task == "BlackFlow@Roguelike@Routing") {
        m_pending = PendingWork::ObserveAndPlan;
        return true;
    }
    if (task == "BlackFlow@Roguelike@RoutingResume") {
        m_pending = PendingWork::ResumePendingMove;
        return true;
    }
    return false;
}

void BlackFlowRoutingTaskPlugin::reset_in_run_variables()
{
    m_pending = PendingWork::None;
    m_map_recovery_stage = MapRecoveryStage::None;
    m_recovering_unverified_route = false;
    m_move_preview_dismiss_retries = 0;
    m_move_confirmation_dismiss_retries = 0;
    m_inventory_preflight_allowed = true;
}

bool BlackFlowRoutingTaskPlugin::_run()
{
    LogTraceFunction;
    const PendingWork work = m_pending;
    m_pending = PendingWork::None;
    if (work == PendingWork::None) {
        return true;
    }
    if (work == PendingWork::MapPrepared) {
        if (m_session != nullptr && !m_session->terminated() && !m_session->current_floor().has_value()) {
            LogInfo << __FUNCTION__ << "Recover floor identity before map routing";
            Task.set_task_base(
                "BlackFlow@Roguelike@MapPrepare-ReadyAction",
                "BlackFlow@Roguelike@MapFloorRecovery-Enter");
            return true;
        }
        // 第五层每次准备地图都向左滑，避免最右列被遮挡
        const bool swipe = m_session != nullptr && !m_session->terminated() && m_session->current_floor() == 5;
        Task.set_task_base(
            "BlackFlow@Roguelike@MapPrepare-ReadyAction",
            swipe ? "BlackFlow@Roguelike@MapPrepare-Floor5Swipe" : "BlackFlow@Roguelike@Routing-Enter");
        return true;
    }
    LogInfo << __FUNCTION__ << "BlackFlow routing entry" << "work" << static_cast<int>(work) << "session"
            << (m_session != nullptr) << "port" << (m_port != nullptr);
    Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@RecoveryFailed");

    if (m_session == nullptr || m_port == nullptr) {
        if (m_session != nullptr) {
            m_session->fail("perception_port_missing", "BlackFlow perception and task port is not attached");
        }
        Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@StrategyTerminated-Enter");
        report_outputs();
        return true;
    }

    std::string identity_error;
    const bool identity_verified = m_session->bind_routing_identity(
        m_config->account_client(),
        m_config->account_uid(),
        m_config->status().run_id,
        &identity_error);
    if (!identity_verified && m_session->has_avoided_stage_nodes()) {
        m_session->fail("routing_identity_unverified", identity_error, FailureDisposition::StopTask);
        Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@StrategyTerminated-Enter");
        report_outputs();
        return true;
    }
    m_session->observe_combat_roster_scope(combat_roster_scope(
        m_config->status(),
        m_config->account_client(),
        m_config->account_uid(),
        m_config->get_core_char()));
    m_session->set_observed_difficulty(m_config->get_observed_difficulty());
    const bool inventory_entry_verified =
        work == PendingWork::ObserveAndPlan && identity_verified && m_inventory_preflight_allowed &&
        session_allows_inventory_before_refresh(*m_session) && movement_inventory_map_ready(ctrler()->get_image());
    const RoutingCycleOutcome cycle =
        execute_routing_cycle(*m_session, *m_port, inventory_entry_verified, &m_inventory_preflight_allowed);
    LogInfo << __FUNCTION__ << "BlackFlow routing cycle outcome" << "status" << static_cast<int>(cycle.status)
            << "failure" << cycle.failure_code << "error" << cycle.error;
    const auto lifecycle = m_task_ptr == nullptr ? nullptr : m_task_ptr->find_plugin<BlackFlowLifecycleTaskPlugin>();
    const auto recovery_disposition = lifecycle != nullptr && lifecycle->can_restart_on_error()
                                          ? FailureDisposition::RestartRun
                                          : FailureDisposition::StopTask;
    if (cycle.status == RoutingCycleStatus::NoSafeStageAlternative) {
        m_session->fail(cycle.failure_code, cycle.error, recovery_disposition);
        Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@StrategyTerminated-Enter");
        report_outputs();
        return true;
    }
    if (cycle.status == RoutingCycleStatus::NeedsPageRecovery) {
        // 返回地图时按钮状态和实际镜头比例可能不同步。先在地图内重置镜头，
        // 仍失败才退出重进一次；每一阶段都有界，不能在相同失败帧上无限循环。
        const bool unresolved_route =
            cycle.failure_code == "routing_search_limit" || cycle.failure_code == "routing_preview_unproven";
        if (unresolved_route) {
            m_recovering_unverified_route = true;
        }
        if (m_map_recovery_stage == MapRecoveryStage::None) {
            m_map_recovery_stage = MapRecoveryStage::ViewportReset;
            Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@MapViewportReset-Dispatch");
        }
        else if (m_map_recovery_stage == MapRecoveryStage::ViewportReset) {
            m_map_recovery_stage = MapRecoveryStage::PageRecovery;
            Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@RecoverMap-Enter");
        }
        else {
            const auto* pending_move = m_session->transaction();
            const bool preserve = pending_move && (pending_move->stage() == MoveTransactionStage::Committed ||
                                                   pending_move->stage() == MoveTransactionStage::PageResolved);
            m_session->fail(
                unresolved_route ? cycle.failure_code : "map_rebuild_failed",
                cycle.error,
                m_recovering_unverified_route || preserve ? recovery_disposition : FailureDisposition::RestartRun);
            Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@StrategyTerminated-Enter");
        }
        report_outputs();
        return true;
    }
    if (!m_recovering_unverified_route || cycle.status == RoutingCycleStatus::MoveCommitted ||
        cycle.status == RoutingCycleStatus::MoveCommittedToMap) {
        m_map_recovery_stage = MapRecoveryStage::None;
        m_recovering_unverified_route = false;
    }
    if (cycle.status == RoutingCycleStatus::MovementInventoryObservationRequired) {
        Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@MovementInventoryCheck");
        report_outputs();
        return true;
    }
    if (cycle.status == RoutingCycleStatus::MovementSelectionRequired) {
        Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@SelectMovement-Enter");
        report_outputs();
        return true;
    }
    if (cycle.status == RoutingCycleStatus::ReplanRequired) {
        Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@MapPrepare");
        report_outputs();
        return true;
    }
    if (cycle.status == RoutingCycleStatus::PreviewNeedsReplan ||
        cycle.status == RoutingCycleStatus::PreviewNeedsDismiss) {
        // Dismissal can recenter the map. Reusing the prior viewport would click the old tile.
        m_inventory_preflight_allowed = false;
        if (cycle.failure_code == "repeated_unreadable_preview") {
            m_move_preview_dismiss_retries = 0;
            LogInfo << __FUNCTION__ << "Replan around a repeatedly unreadable move preview" << cycle.error;
        }
        if (cycle.status == RoutingCycleStatus::PreviewNeedsDismiss) {
            if (m_move_preview_dismiss_retries >= MovePreviewDismissRetryLimit) {
                m_session->fail("move_preview_unresolved", cycle.error, recovery_disposition);
                Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@StrategyTerminated-Enter");
                report_outputs();
                return true;
            }
            ++m_move_preview_dismiss_retries;
            LogInfo << __FUNCTION__ << "Refresh map after unreadable move preview" << m_move_preview_dismiss_retries
                    << cycle.failure_code << cycle.error;
        }
        Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@CancelNodeSelection");
        report_outputs();
        return true;
    }
    if (cycle.status == RoutingCycleStatus::InventoryCleaned) {
        m_move_confirmation_dismiss_retries = 0;
        LogInfo << "BlackFlow inventory | event=routing_resumed_after_cleanup";
        Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@MapPrepare");
        report_outputs();
        return true;
    }
    if (cycle.status == RoutingCycleStatus::ConfirmationNeedsDismiss) {
        if (m_move_confirmation_dismiss_retries < MoveConfirmationDismissRetryLimit) {
            ++m_move_confirmation_dismiss_retries;
            LogInfo << __FUNCTION__ << "BlackFlow move confirmation exhausted; dismissing preview before retry"
                    << "attempt" << m_move_confirmation_dismiss_retries << "of" << MoveConfirmationDismissRetryLimit
                    << cycle.error;
            Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@CancelNodeSelection");
        }
        else {
            LogError << __FUNCTION__ << "BlackFlow move confirmation retries exhausted; restarting the run"
                     << cycle.failure_code << cycle.error;
            m_session->fail(cycle.failure_code, cycle.error, FailureDisposition::RestartRun);
            Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@StrategyTerminated-Enter");
        }
        report_outputs();
        return true;
    }
    if (cycle.status == RoutingCycleStatus::MoveCommitted || cycle.status == RoutingCycleStatus::MoveCommittedToMap) {
        m_move_preview_dismiss_retries = 0;
        m_move_confirmation_dismiss_retries = 0;
        Task.set_task_base(
            "BlackFlow@Roguelike@RoutingAction",
            cycle.status == RoutingCycleStatus::MoveCommittedToMap ? "BlackFlow@Roguelike@MapPrepare"
                                                                   : "BlackFlow@Roguelike@NodeDispatch");
        report_outputs();
        return true;
    }
    if (cycle.status == RoutingCycleStatus::SessionTerminated) {
        Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@StrategyTerminated-Enter");
        report_outputs();
        return true;
    }

    LogError << __FUNCTION__ << "BlackFlow routing cycle failed; restarting the run" << cycle.failure_code
             << cycle.error;
    m_session->fail(cycle.failure_code, cycle.error, FailureDisposition::RestartRun);
    Task.set_task_base("BlackFlow@Roguelike@RoutingAction", "BlackFlow@Roguelike@StrategyTerminated-Enter");
    report_outputs();
    return true;
}
} // namespace asst::blackflow

