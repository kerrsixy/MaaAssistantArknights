#include "BlackFlowPlanner.h"

#include "BlackFlowReserveReleaseProof.h"
#include "BlackFlowSafetyValue.h"
#include "BlackFlowSoftReward.h"

#include <algorithm>
#include <chrono>
#include <deque>
#include <iterator>
#include <limits>
#include <queue>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace asst::blackflow
{
namespace
{
std::vector<std::string> sorted_types(const std::unordered_set<std::string>& types)
{
    std::vector<std::string> result(types.begin(), types.end());
    std::ranges::sort(result);
    return result;
}

struct ReachableFeatures
{
    std::unordered_set<std::string> node_types;
    bool has_badged = false;
    bool has_badged_incident = false;
};

// 羽瞰点无需前往就会揭示曼哈顿距离 2 以内的节点，前往之后揭示范围扩大到 3。
// 前两圈在观测里本来就是已揭示的，所以规划器只需要预测踩上去多开出来的第三圈。
constexpr int LightRevealRadius = 3;

std::optional<NodeId> adjacent_exit_reveal(
    const BlackFlowPlanRequest& request,
    const MoveCandidate& move,
    int exact_cost,
    const ProjectedMoveOutcome& outcome)
{
    const auto& run = *request.run;
    if (request.policy->profile_id != "ending1" || run.floor != 2 || !request.binding_milestone_candidates.empty() ||
        move.movement != MovementKind::Walk || move.landing != move.target || exact_cost <= 0 ||
        run.resources.action_points <= exact_cost || outcome.action_point_gain != 1) {
        return std::nullopt;
    }
    const Node* light = request.map->find_node(move.target);
    if (light == nullptr || light->type != NodeType::Light) {
        return std::nullopt;
    }
    std::optional<NodeId> hint;
    for (const NodeId id : request.map->nodes_within_manhattan(light->id, 1)) {
        const Node* terminal = request.map->find_node(id);
        const auto edge = request.map->edge_knowledge(light->id, id);
        // Icon recognition identifies a ground exit even on a faded tile.
        // The uncertainty here is the connection from the lookout.
        if (terminal == nullptr || terminal->type != NodeType::Final || terminal->progress != NodeProgress::Active ||
            run.visited_nodes.contains(id) || edge != EdgeKnowledge::Unknown ||
            (request.forbidden_nodes && request.forbidden_nodes->contains(id))) {
            continue;
        }
        if (hint.has_value()) {
            return std::nullopt;
        }
        hint = id;
    }
    return hint;
}

bool revealed_by_consumed_light(
    const MapSnapshot& map,
    const OnDemandStateGraph& graph,
    SafetyStateId state,
    NodeId node)
{
    for (const auto& [light_id, light] : map.nodes()) {
        if (light.type != NodeType::Light || !graph.is_light_consumed(state, light_id)) {
            continue;
        }
        const auto revealed = map.nodes_within_manhattan(light_id, LightRevealRadius);
        if (std::ranges::find(revealed, node) != revealed.end()) {
            return true;
        }
    }
    return false;
}

int unknown_big_nodes_revealed(
    const MapSnapshot& map,
    const OnDemandStateGraph& graph,
    SafetyStateId state,
    NodeId light)
{
    const Node* light_node = map.find_node(light);
    if (light_node == nullptr || light_node->type != NodeType::Light) {
        return 0;
    }
    int count = 0;
    for (const NodeId id : map.nodes_within_manhattan(light, LightRevealRadius)) {
        const Node* candidate = map.find_node(id);
        if (candidate == nullptr || candidate->type == NodeType::Empty || candidate->identity_revealed ||
            graph.is_completed(state, id) || graph.source_run().revealed_nodes.contains(id) ||
            revealed_by_consumed_light(map, graph, state, id)) {
            continue;
        }
        ++count;
    }
    return count;
}

int intermediate_interaction_cost(NodeType type) noexcept
{
    return type == NodeType::Empty || type == NodeType::ScrapShop ? 0 : 1;
}

struct RouteMetric
{
    int battles = 0;
    int processing_moves = 0;
    // Walks may have to cross a node that was already completed to reach a
    // fresh branch.  This is a valid fallback, but it is a backtrack and
    // should lose to an equally rewarding route that keeps moving through
    // unvisited nodes.  Repeatable nodes (currently shops) are excluded.
    int backtracking = 0;
    // Empty nodes consume a route step without yielding a node reward.  Door
    // nodes are intentionally excluded: a door can save a full-map movement
    // item and expose a higher-reward branch, so its value must be decided by
    // the downstream route rather than by a fixed penalty.
    int rewardless_entries = 0;
    // Effective walk distance saved by a processing move.  A full-map item
    // that only skips one optional walk is weak; the same item can be
    // necessary when that saved step is what keeps the terminal reachable.
    int walk_distance_saved = 0;
    // 跨层保留的加工品才有残值。过期的（M04、M07）下楼即作废，本层不用就是白扔，
    // 所以比较取舍时只看这一项，过期的不计。
    int persistent_processing_moves = 0;
    int duration = 0;
};

RouteMetric add_metric(RouteMetric lhs, const RouteMetric& rhs) noexcept
{
    const auto add = [](int first, int second) {
        return static_cast<int>(
            std::min<std::int64_t>(static_cast<std::int64_t>(first) + second, std::numeric_limits<int>::max()));
    };
    lhs.battles = add(lhs.battles, rhs.battles);
    lhs.processing_moves = add(lhs.processing_moves, rhs.processing_moves);
    lhs.backtracking = add(lhs.backtracking, rhs.backtracking);
    lhs.rewardless_entries = add(lhs.rewardless_entries, rhs.rewardless_entries);
    lhs.walk_distance_saved = add(lhs.walk_distance_saved, rhs.walk_distance_saved);
    lhs.persistent_processing_moves = add(lhs.persistent_processing_moves, rhs.persistent_processing_moves);
    lhs.duration = add(lhs.duration, rhs.duration);
    return lhs;
}

// 行动力残值为零，跨层保留的加工品残值为正，所以打平时先比后者。
bool route_metric_weakly_better(const RouteMetric& lhs, const RouteMetric& rhs) noexcept
{
    return lhs.battles <= rhs.battles && lhs.processing_moves <= rhs.processing_moves &&
           lhs.persistent_processing_moves <= rhs.persistent_processing_moves && lhs.duration <= rhs.duration &&
           lhs.backtracking <= rhs.backtracking && lhs.rewardless_entries <= rhs.rewardless_entries;
}

struct RouteMilestone
{
    const Milestone* definition = nullptr;
    int initial_progress = 0;
    // 本轮被可行性阶梯锁定。锁定的目标排在字典序最高位，降级的回到软层按 kind 计分。
    bool binding = false;
};

std::vector<RouteMilestone> route_milestones(
    const ResolvedPolicy& policy,
    const MissionState& mission,
    int floor,
    const FactStore& facts,
    const std::unordered_set<std::string>& binding_milestone_ids)
{
    std::vector<RouteMilestone> result;
    for (const Milestone& milestone : policy.milestones) {
        const MilestoneStatus status = mission.status(milestone.id);
        if (floor < milestone.floor_begin || floor > milestone.floor_end || status == MilestoneStatus::Satisfied ||
            status == MilestoneStatus::Missed || status == MilestoneStatus::Impossible ||
            !milestone.active_if.evaluate(facts) || milestone.selector.empty()) {
            continue;
        }
        result.emplace_back(
            RouteMilestone {
                &milestone,
                mission.progress(milestone.id),
                binding_milestone_ids.contains(milestone.id),
            });
    }
    std::ranges::sort(result, [](const RouteMilestone& lhs, const RouteMilestone& rhs) {
        if (lhs.binding != rhs.binding) {
            return lhs.binding;
        }
        return std::tie(lhs.definition->kind, lhs.definition->rank, lhs.definition->id) <
               std::tie(rhs.definition->kind, rhs.definition->rank, rhs.definition->id);
    });
    return result;
}

bool simulated_prerequisites_satisfied(
    const Milestone& milestone,
    const std::vector<RouteMilestone>& milestones,
    const std::vector<int>& progress,
    const MissionState& mission)
{
    return std::ranges::all_of(milestone.prerequisites, [&](const std::string& prerequisite) {
        if (mission.status(prerequisite) == MilestoneStatus::Satisfied) {
            return true;
        }
        for (std::size_t index = 0; index < milestones.size(); ++index) {
            if (milestones[index].definition->id == prerequisite) {
                return progress[index] >= milestones[index].definition->required_count;
            }
        }
        return false;
    });
}

using CountedNodes = std::vector<std::vector<NodeId>>;

std::vector<std::string> advance_milestones(
    const Node& node,
    const std::vector<RouteMilestone>& milestones,
    const MissionState& mission,
    std::vector<int>& progress,
    CountedNodes& counted,
    int unknown_nodes_revealed = 0)
{
    std::vector<std::string> advanced;
    const std::vector<int> before = progress;
    for (std::size_t index = 0; index < milestones.size(); ++index) {
        const Milestone& milestone = *milestones[index].definition;
        if (before[index] >= milestone.required_count || !milestone_matches_node(milestone, node) ||
            milestone.minimum_unknown_nodes_revealed > unknown_nodes_revealed ||
            std::ranges::find(counted[index], node.id) != counted[index].end() ||
            !simulated_prerequisites_satisfied(milestone, milestones, before, mission)) {
            continue;
        }
        progress[index] = std::min(milestone.required_count, before[index] + 1);
        counted[index].emplace_back(node.id);
        std::ranges::sort(counted[index]);
        advanced.emplace_back(milestone.id);
    }
    return advanced;
}

// 已锁定目标占字典序最高位。锁定过的目标一定排在 milestones 的前缀，所以这里从头扫到第一个
// 非锁定项为止即可。
std::vector<int> binding_progress_score(const std::vector<RouteMilestone>& milestones, const std::vector<int>& progress)
{
    std::vector<int> score;
    std::size_t begin = 0;
    while (begin < milestones.size() && milestones[begin].binding) {
        const int rank = milestones[begin].definition->rank;
        int completed = 0;
        int sum = 0;
        std::size_t end = begin;
        while (end < milestones.size() && milestones[end].binding && milestones[end].definition->rank == rank) {
            completed += progress[end] >= milestones[end].definition->required_count ? 1 : 0;
            sum += milestones[end].definition->weight *
                   std::min(progress[end], milestones[end].definition->required_count);
            ++end;
        }
        score.emplace_back(completed);
        score.emplace_back(sum);
        begin = end;
    }
    return score;
}

std::vector<std::int64_t> preferred_progress_score(
    const std::vector<RouteMilestone>& milestones,
    const std::vector<int>& progress,
    bool lower_bound = false)
{
    std::vector<std::int64_t> score;
    for (const MilestoneKind kind : { MilestoneKind::Preferred, MilestoneKind::Opportunistic }) {
        std::size_t begin = 0;
        while (begin < milestones.size()) {
            while (begin < milestones.size() &&
                   (milestones[begin].binding || milestones[begin].definition->kind != kind)) {
                ++begin;
            }
            if (begin == milestones.size()) {
                break;
            }
            const int rank = milestones[begin].definition->rank;
            std::int64_t reward = 0;
            std::size_t end = begin;
            while (end < milestones.size() && !milestones[end].binding && milestones[end].definition->kind == kind &&
                   milestones[end].definition->rank == rank) {
                const Milestone& milestone = *milestones[end].definition;
                const int gained = std::max(
                    0,
                    std::min(progress[end], milestone.required_count) -
                        std::min(milestones[end].initial_progress, milestone.required_count));
                reward +=
                    static_cast<std::int64_t>(lower_bound ? milestone.minimum_reward_weight() : milestone.weight) *
                    gained;
                ++end;
            }
            score.emplace_back(reward);
            begin = end;
        }
    }
    return score;
}

bool score_greater(const std::vector<int>& lhs, const std::vector<int>& rhs)
{
    return std::lexicographical_compare(rhs.begin(), rhs.end(), lhs.begin(), lhs.end());
}

// Movement reserves constrain the continuation as well as its first move.
// Compare complete alternatives under the same declared budgets before the
// policy executor filters first moves using their projected terminal resources.
struct RouteReserveRequirements
{
    const ResourceRegistry& resources;
    std::vector<std::pair<std::string, int>> minimums;

    std::vector<int> evaluate(const PlannerState& state) const
    {
        if (minimums.empty()) {
            return {};
        }
        RunState projected;
        for (const auto& movement : movement_specs()) {
            if (movement.kind != MovementKind::Walk) {
                projected.resources.movement_charges.emplace(
                    movement.kind,
                    state.movement_charges[static_cast<std::size_t>(movement.kind)]);
            }
        }
        std::vector<int> score;
        score.reserve(minimums.size());
        for (const auto& [resource, minimum] : minimums) {
            const auto remaining = resources.read(resource, projected);
            score.emplace_back(remaining.has_value() && *remaining >= minimum ? 1 : 0);
        }
        return score;
    }
};

struct RouteLabel
{
    SafetyStateId state = 0;
    int action_points = 0;
    std::vector<int> progress;
    CountedNodes counted;
    RouteMetric metric;
    int intermediate_interactions = 0;
    std::vector<std::string> immediate_milestone_ids;
    std::vector<NodeId> route;
    std::vector<PlannedRouteStep> steps;
    std::vector<int> reserve_score;
};

bool route_label_better(
    const RouteLabel& lhs,
    const RouteLabel& rhs,
    const std::vector<RouteMilestone>& milestones,
    bool minimize_intermediate_interactions = false)
{
    const auto lhs_end = binding_progress_score(milestones, lhs.progress);
    const auto rhs_end = binding_progress_score(milestones, rhs.progress);
    if (score_greater(lhs_end, rhs_end)) {
        return true;
    }
    if (score_greater(rhs_end, lhs_end)) {
        return false;
    }
    if (lhs.reserve_score != rhs.reserve_score) {
        return score_greater(lhs.reserve_score, rhs.reserve_score);
    }
    const auto lhs_preferred = preferred_progress_score(milestones, lhs.progress);
    const auto rhs_preferred = preferred_progress_score(milestones, rhs.progress);
    const auto lhs_lower = preferred_progress_score(milestones, lhs.progress, true);
    const auto rhs_lower = preferred_progress_score(milestones, rhs.progress, true);
    for (std::size_t index = 0; index < std::min(lhs_preferred.size(), rhs_preferred.size()); ++index) {
        const auto lhs_key = soft_reward_key(
            lhs_lower[index],
            lhs_preferred[index],
            lhs.metric.battles,
            lhs.metric.processing_moves,
            lhs.metric.persistent_processing_moves,
            lhs.metric.duration,
            lhs.metric.backtracking,
            lhs.metric.rewardless_entries,
            minimize_intermediate_interactions ? lhs.intermediate_interactions : 0);
        const auto rhs_key = soft_reward_key(
            rhs_lower[index],
            rhs_preferred[index],
            rhs.metric.battles,
            rhs.metric.processing_moves,
            rhs.metric.persistent_processing_moves,
            rhs.metric.duration,
            rhs.metric.backtracking,
            rhs.metric.rewardless_entries,
            minimize_intermediate_interactions ? rhs.intermediate_interactions : 0);
        if (lhs_key != rhs_key) {
            return lhs_key > rhs_key;
        }
    }
    if (minimize_intermediate_interactions) {
        const auto lhs_metric = std::tie(
            lhs.metric.battles,
            lhs.metric.backtracking,
            lhs.metric.rewardless_entries,
            lhs.metric.walk_distance_saved,
            lhs.intermediate_interactions,
            lhs.metric.persistent_processing_moves,
            lhs.metric.duration);
        const auto rhs_metric = std::tie(
            rhs.metric.battles,
            rhs.metric.backtracking,
            rhs.metric.rewardless_entries,
            rhs.metric.walk_distance_saved,
            rhs.intermediate_interactions,
            rhs.metric.persistent_processing_moves,
            rhs.metric.duration);
        if (lhs_metric != rhs_metric) {
            return lhs_metric < rhs_metric;
        }
    }
    else if (
        std::tie(
            lhs.metric.battles,
            lhs.metric.backtracking,
            lhs.metric.rewardless_entries,
            lhs.metric.walk_distance_saved,
            lhs.metric.persistent_processing_moves,
            lhs.metric.duration) !=
        std::tie(
            rhs.metric.battles,
            rhs.metric.backtracking,
            rhs.metric.rewardless_entries,
            rhs.metric.walk_distance_saved,
            rhs.metric.persistent_processing_moves,
            rhs.metric.duration)) {
        return std::tie(
                   lhs.metric.battles,
                   lhs.metric.backtracking,
                   lhs.metric.rewardless_entries,
                   lhs.metric.walk_distance_saved,
                   lhs.metric.persistent_processing_moves,
                   lhs.metric.duration) <
               std::tie(
                   rhs.metric.battles,
                   rhs.metric.backtracking,
                   rhs.metric.rewardless_entries,
                   rhs.metric.walk_distance_saved,
                   rhs.metric.persistent_processing_moves,
                   rhs.metric.duration);
    }
    return lhs.action_points > rhs.action_points;
}

bool boolean_fact(const FactStore& facts, std::string_view name)
{
    const FactValue* value = facts.find(name);
    return value != nullptr && std::holds_alternative<bool>(*value) && std::get<bool>(*value);
}

struct BudgetStateKey
{
    SafetyStateId state = 0;
    int action_points = 0;

    bool operator==(const BudgetStateKey&) const noexcept = default;
};

struct BudgetStateKeyHash
{
    std::size_t operator()(const BudgetStateKey& key) const noexcept
    {
        const std::size_t first = std::hash<SafetyStateId> {}(key.state);
        const std::size_t second = std::hash<int> {}(key.action_points);
        return first ^ (second + 0x9e3779b97f4a7c15ULL + (first << 6U) + (first >> 2U));
    }
};

class OnDemandSafetyOracle
{
public:
    explicit OnDemandSafetyOracle(
        OnDemandStateGraph& graph,
        std::string instance_name,
        bool enable_resource_dominance = true) :
        m_graph(graph),
        m_solver([&graph, instance_name = std::move(instance_name), enable_resource_dominance]() mutable {
            auto problem = make_on_demand_safety_value_problem(graph, std::move(instance_name));
            problem.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(12);
            if (!enable_resource_dominance) {
                problem.dominance_descriptor = {};
            }
            return problem;
        }())
    {
    }

    bool certifies(SafetyStateId state, int action_points)
    {
        const int required = exact_requirement(state, action_points);
        return required < UnreachableActionPointRequirement && action_points >= required;
    }

    bool action_certifies(const OnDemandSafetyAction& action, int action_points, std::size_t* proof_depth = nullptr)
    {
        const int required = exact_action_requirement(action, action_points);
        if (required >= UnreachableActionPointRequirement || action_points < required) {
            return false;
        }
        std::size_t depth = 0;
        for (const OnDemandSafetyOutcome& outcome : action.outcomes) {
            const int remaining =
                action_points_after(action_points, action.action_point_cost, outcome.action_point_gain);
            const auto successor_proof = proof(outcome.successor, remaining);
            if (!successor_proof.has_value()) {
                return false;
            }
            depth = std::max(depth, successor_proof->depth + 1);
        }
        if (proof_depth != nullptr) {
            *proof_depth = depth;
        }
        return true;
    }

    int requirement(SafetyStateId state, int maximum_action_points)
    {
        return exact_requirement(state, maximum_action_points);
    }

    int action_requirement(const OnDemandSafetyAction& action, int maximum_action_points)
    {
        return exact_action_requirement(action, maximum_action_points);
    }

    // 安全层关闭时没有可证的命题，证明深度与见证动作都不存在。求解器对这两问会按
    // ｢未求解｣ 报错，因此在这里一并短路。
    std::optional<std::size_t> cached_depth(SafetyStateId state, int action_points)
    {
        if (m_graph.exhaustion_terminates()) {
            return std::size_t { 0 };
        }
        std::string error;
        const auto depth = m_solver.bounded_proof_depth(state, action_points, &error);
        if (!error.empty()) {
            m_error = std::move(error);
        }
        return depth;
    }

    std::optional<std::string> lexicographic_first_action(SafetyStateId state, int action_points)
    {
        if (m_graph.exhaustion_terminates()) {
            return std::nullopt;
        }
        std::string error;
        const auto action = m_solver.bounded_witness(state, action_points, &error);
        if (!error.empty()) {
            m_error = std::move(error);
        }
        return action;
    }

    std::optional<std::string> first_action(SafetyStateId state, int action_points)
    {
        return lexicographic_first_action(state, action_points);
    }

    const std::string& error() const noexcept { return m_error; }

private:
    struct Proof
    {
        std::size_t depth = 0;
        std::string action_id;
    };

    // 锁定目标为空且策略允许耗尽收工时，任何走法都能合法收场，安全层没有可证的命题。
    // 直接返回零比让求解器把整个闭包展开一遍再得出同一结论便宜得多。
    int exact_requirement(SafetyStateId state, int maximum_action_points)
    {
        if (m_graph.exhaustion_terminates()) {
            return 0;
        }
        std::string error;
        const int required = m_solver.N_bounded(state, maximum_action_points, &error);
        if (!error.empty()) {
            m_error = std::move(error);
        }
        return required;
    }

    int exact_action_requirement(const OnDemandSafetyAction& action, int maximum_action_points)
    {
        const int first_budget = std::max(action.minimum_action_points_to_start, action.action_point_cost);
        // 下面的扫描在预算不足时一次都不进循环，因而 ｢付不起｣ 与 ｢不可达｣ 共用同一个返回值，
        // 调用方只检查这一个。短路必须保持同一约定，否则付不起的动作会被当成可行。
        //
        // 这条短路同时跳过了对全部结果的遍历，随机落点的动作（目前只有 M07 小八界）因此
        // 不再按最坏落点定价。襁褓动物在最后一层可以接受——落到哪里都算收工，而 M07 本层
        // 不用就作废。换到 ｢走不出去有代价｣ 的层或策略上复用时，这一条必须重新评估。
        if (m_graph.exhaustion_terminates()) {
            return first_budget <= maximum_action_points ? first_budget : UnreachableActionPointRequirement;
        }
        for (int action_points = first_budget; action_points <= maximum_action_points; ++action_points) {
            bool safe = true;
            for (const OnDemandSafetyOutcome& outcome : action.outcomes) {
                const int remaining =
                    action_points_after(action_points, action.action_point_cost, outcome.action_point_gain);
                const int successor = exact_requirement(outcome.successor, remaining);
                if (successor >= UnreachableActionPointRequirement || successor > remaining) {
                    safe = false;
                    break;
                }
            }
            if (safe) {
                return action_points;
            }
        }
        return UnreachableActionPointRequirement;
    }

    std::optional<Proof> proof(SafetyStateId state, int action_points)
    {
        if (m_graph.is_terminal(state) || m_graph.exhaustion_terminates()) {
            return Proof {};
        }
        const BudgetStateKey key { state, action_points };
        if (const auto found = m_proofs.find(key); found != m_proofs.end()) {
            return found->second;
        }
        std::unordered_set<BudgetStateKey, BudgetStateKeyHash> visiting;
        return build_proof(state, action_points, visiting);
    }

    std::optional<Proof> build_proof(
        SafetyStateId state,
        int action_points,
        std::unordered_set<BudgetStateKey, BudgetStateKeyHash>& visiting)
    {
        if (m_graph.is_terminal(state) || m_graph.exhaustion_terminates()) {
            return Proof {};
        }
        const BudgetStateKey key { state, action_points };
        if (const auto found = m_proofs.find(key); found != m_proofs.end()) {
            return found->second;
        }
        if (!visiting.emplace(key).second) {
            return std::nullopt;
        }
        const int state_requirement = exact_requirement(state, action_points);
        const auto* actions = m_graph.actions(state, &m_error);
        if (actions == nullptr) {
            visiting.erase(key);
            return std::nullopt;
        }
        const auto attempt = [&](const OnDemandSafetyAction& action) -> std::optional<Proof> {
            if (exact_action_requirement(action, action_points) != state_requirement) {
                return std::nullopt;
            }
            std::size_t depth = 0;
            for (const OnDemandSafetyOutcome& outcome : action.outcomes) {
                const int remaining =
                    action_points_after(action_points, action.action_point_cost, outcome.action_point_gain);
                const auto successor = build_proof(outcome.successor, remaining, visiting);
                if (!successor.has_value()) {
                    return std::nullopt;
                }
                depth = std::max(depth, successor->depth + 1);
            }
            return Proof { depth, action.candidate.action_id };
        };
        std::optional<Proof> selected;
        for (const OnDemandSafetyAction& action : *actions) {
            const bool direct_terminal =
                std::ranges::all_of(action.outcomes, [&](const OnDemandSafetyOutcome& outcome) {
                    return m_graph.is_terminal(outcome.successor);
                });
            if (direct_terminal && (selected = attempt(action)).has_value()) {
                break;
            }
        }
        if (!selected.has_value()) {
            for (const OnDemandSafetyAction& action : *actions) {
                const bool direct_terminal =
                    std::ranges::all_of(action.outcomes, [&](const OnDemandSafetyOutcome& outcome) {
                        return m_graph.is_terminal(outcome.successor);
                    });
                if (!direct_terminal && (selected = attempt(action)).has_value()) {
                    break;
                }
            }
        }
        visiting.erase(key);
        if (selected.has_value()) {
            m_proofs.insert_or_assign(key, *selected);
        }
        return selected;
    }

    OnDemandStateGraph& m_graph;
    SafetyValueSolver m_solver;
    std::unordered_map<BudgetStateKey, Proof, BudgetStateKeyHash> m_proofs;
    std::string m_error;
};

NodeType route_node_type(const MapSnapshot& map, const OnDemandStateGraph& graph, SafetyStateId source, NodeId node)
{
    const Node* target = map.find_node(node);
    if (target == nullptr) {
        return NodeType::Unknown;
    }
    if (!target->traversal.repeatable && graph.is_completed(source, node)) {
        return NodeType::Empty;
    }
    return target->type;
}

int shortest_walk_distance(const MapSnapshot& map, NodeId source, NodeId target, GraphLayer layer) noexcept
{
    if (source == target) {
        return 0;
    }
    if (map.find_node(source) == nullptr || map.find_node(target) == nullptr) {
        return -1;
    }
    std::deque<NodeId> pending { source };
    std::unordered_map<NodeId, int> distances { { source, 0 } };
    while (!pending.empty()) {
        const NodeId current = pending.front();
        pending.pop_front();
        const int distance = distances.at(current);
        for (const NodeId neighbor : map.neighbors(current, layer)) {
            if (!distances.emplace(neighbor, distance + 1).second) {
                continue;
            }
            if (neighbor == target) {
                return distance + 1;
            }
            pending.emplace_back(neighbor);
        }
        const Node* current_node = map.find_node(current);
        if (current_node != nullptr && current_node->type == NodeType::Door && map.has_valid_transfer_pair(current) &&
            current_node->transfer_target.has_value()) {
            const NodeId landing = *current_node->transfer_target;
            if (distances.emplace(landing, distance).second) {
                if (landing == target) {
                    return distance;
                }
                pending.emplace_front(landing);
            }
        }
    }
    return -1;
}

RouteMetric move_metric(
    const MapSnapshot& map,
    const OnDemandStateGraph& graph,
    SafetyStateId source,
    const MoveCandidate& move)
{
    const bool battle = is_combat_node_type(route_node_type(map, graph, source, move.target));
    const MovementSpec* spec = find_movement_spec(move.movement);
    const bool processing = move.movement != MovementKind::Walk;
    const bool persistent = processing && spec != nullptr && !spec->expires_on_floor_end;
    int backtracking = 0;
    const Node* target = map.find_node(move.target);
    const NodeType target_type =
        target == nullptr ? NodeType::Unknown : route_node_type(map, graph, source, move.target);
    const int rewardless_entries = target_type == NodeType::Empty ? 1 : 0;
    int walk_distance_saved = 0;
    if (processing && target != nullptr) {
        const int walk_distance = shortest_walk_distance(map, move.source, move.target, move.graph_layer);
        const int item_cost = graph.source_run().costs.action_cost(
            move.action_id,
            spec == nullptr ? 0 : graph.source_run().costs.movement_cost(*spec));
        if (walk_distance > item_cost) {
            walk_distance_saved = walk_distance - item_cost;
        }
    }
    if (move.movement == MovementKind::Walk) {
        // MoveCandidate::path contains every node crossed by the walk,
        // including transparent nodes.  A completed, non-repeatable node is
        // already empty for routing purposes; count it as a backtrack when it
        // is used as a transit node.  Shops stay traversable and repeatable.
        for (const NodeId path_node : move.path) {
            const Node* node = map.find_node(path_node);
            const bool completed =
                graph.is_completed(source, path_node) || (node != nullptr && node->progress == NodeProgress::Completed);
            if (node != nullptr && !node->traversal.repeatable && completed) {
                ++backtracking;
            }
        }
    }
    return {
        battle ? 1 : 0,
        processing ? 1 : 0,
        backtracking,
        rewardless_entries,
        walk_distance_saved,
        persistent ? 1 : 0,
        processing ? 1 : std::max(1, static_cast<int>(move.path.size())),
    };
}

int maximum_future_entries(
    const MapSnapshot& map,
    const OnDemandStateGraph& graph,
    SafetyStateId state_id,
    int action_points)
{
    const PlannerState& state = graph.state(state_id);
    int remaining_nodes = 0;
    int possible_light_gains = 0;
    for (const auto& [id, node] : map.nodes()) {
        if (node.progress == NodeProgress::Removed || route_node_type(map, graph, state_id, id) == NodeType::Empty) {
            continue;
        }
        ++remaining_nodes;
        if (node.type == NodeType::Light) {
            ++possible_light_gains;
        }
    }
    if (remaining_nodes == 0) {
        return 0;
    }

    const DynamicCostModel& costs = graph.source_run().costs;
    if (costs.walk_cost_per_edge == 0 ||
        std::ranges::any_of(costs.action_cost_overrides, [](const auto& value) { return value.second == 0; })) {
        return remaining_nodes;
    }

    std::int64_t entries = std::max(action_points, 0) + possible_light_gains;
    for (const MovementSpec& movement : movement_specs()) {
        if (movement.kind == MovementKind::Walk) {
            continue;
        }
        const int charges = state.movement_charges[static_cast<std::size_t>(movement.kind)];
        if (charges <= 0) {
            continue;
        }
        const int cost = costs.movement_cost(movement);
        if (cost == 0) {
            entries += charges;
        }
        entries += static_cast<std::int64_t>(charges) * std::max(movement.effect.action_point_gain, 0);
    }
    return static_cast<int>(std::min<std::int64_t>(remaining_nodes, entries));
}

bool route_may_beat(
    const MapSnapshot& map,
    const OnDemandStateGraph& graph,
    const std::vector<RouteMilestone>& milestones,
    const RouteLabel& current,
    const RouteLabel& incumbent,
    bool minimize_intermediate_interactions)
{
    std::vector<int> upper_progress = current.progress;
    const int entry_limit = maximum_future_entries(map, graph, current.state, current.action_points);
    const int nonterminal_entry_limit = std::max(entry_limit - 1, 0);
    for (std::size_t index = 0; index < milestones.size(); ++index) {
        const Milestone& milestone = *milestones[index].definition;
        int matching_nonterminals = 0;
        bool matching_exact_terminal = false;
        for (const auto& [id, stored] : map.nodes()) {
            if (stored.progress == NodeProgress::Removed ||
                std::ranges::find(current.counted[index], id) != current.counted[index].end()) {
                continue;
            }
            Node node = stored;
            node.type = route_node_type(map, graph, current.state, id);
            if (node.type == NodeType::Empty) {
                node.name.clear();
            }
            if (!milestone_matches_node(milestone, node)) {
                continue;
            }
            if (graph.is_terminal_node(id)) {
                matching_exact_terminal = true;
            }
            else {
                ++matching_nonterminals;
            }
        }
        const int possible_increment = std::min(matching_nonterminals, nonterminal_entry_limit) +
                                       (entry_limit > 0 && matching_exact_terminal ? 1 : 0);
        upper_progress[index] = std::min(milestone.required_count, current.progress[index] + possible_increment);
    }

    const auto upper_end = binding_progress_score(milestones, upper_progress);
    const auto incumbent_end = binding_progress_score(milestones, incumbent.progress);
    if (score_greater(upper_end, incumbent_end)) {
        return true;
    }
    if (score_greater(incumbent_end, upper_end)) {
        return false;
    }

    // Reserve scores are Boolean. Future replenishment cannot improve on
    // an incumbent that already satisfies every declared reserve.
    if (!std::ranges::all_of(incumbent.reserve_score, [](int value) { return value == 1; })) {
        return true;
    }
    const auto upper_lower = preferred_progress_score(milestones, upper_progress, true);
    const auto upper_upper = preferred_progress_score(milestones, upper_progress);
    const auto incumbent_lower = preferred_progress_score(milestones, incumbent.progress, true);
    const auto incumbent_upper = preferred_progress_score(milestones, incumbent.progress);
    for (std::size_t index = 0; index < upper_upper.size(); ++index) {
        const auto optimistic = soft_reward_key(
            upper_lower[index],
            upper_upper[index],
            current.metric.battles,
            current.metric.processing_moves,
            current.metric.persistent_processing_moves,
            current.metric.duration,
            current.metric.backtracking,
            current.metric.rewardless_entries,
            minimize_intermediate_interactions ? current.intermediate_interactions : 0);
        const auto incumbent_key = soft_reward_key(
            incumbent_lower[index],
            incumbent_upper[index],
            incumbent.metric.battles,
            incumbent.metric.processing_moves,
            incumbent.metric.persistent_processing_moves,
            incumbent.metric.duration,
            incumbent.metric.backtracking,
            incumbent.metric.rewardless_entries,
            minimize_intermediate_interactions ? incumbent.intermediate_interactions : 0);
        if (optimistic != incumbent_key) {
            return optimistic > incumbent_key;
        }
    }
    return true;
}

struct RouteSearchBudget
{
    std::chrono::steady_clock::time_point deadline;
    std::size_t remaining_expansions = 0;
    std::size_t initial_expansions = 0;

    [[nodiscard]] bool exhausted() const noexcept
    {
        return remaining_expansions == 0 || std::chrono::steady_clock::now() >= deadline;
    }

    [[nodiscard]] std::size_t consumed_expansions() const noexcept { return initial_expansions - remaining_expansions; }

    [[nodiscard]] bool time_exhausted() const noexcept { return std::chrono::steady_clock::now() >= deadline; }

    bool consume() noexcept
    {
        if (exhausted()) {
            return false;
        }
        --remaining_expansions;
        return true;
    }
};

RouteLabel best_route_after_outcome(
    const MapSnapshot& map,
    OnDemandStateGraph& graph,
    OnDemandSafetyOracle& oracle,
    const std::vector<RouteMilestone>& milestones,
    const MissionState& mission,
    const MoveCandidate& root_move,
    const OnDemandSafetyAction& root_action,
    const OnDemandSafetyOutcome& root_outcome,
    int initial_action_points,
    int remaining_action_points,
    const RouteSearchOptions& search_options,
    RouteSearchBudget& search_budget,
    bool minimize_intermediate_interactions,
    const RouteReserveRequirements& reserve_requirements,
    std::string* error)
{
    std::unordered_map<SafetyStateId, std::vector<int>> reserve_scores;
    const auto reserve_score_for = [&](SafetyStateId state) -> const std::vector<int>& {
        const auto found = reserve_scores.find(state);
        if (found != reserve_scores.end()) {
            return found->second;
        }
        return reserve_scores.emplace(state, reserve_requirements.evaluate(graph.state(state))).first->second;
    };
    RouteLabel initial;
    initial.state = root_outcome.successor;
    initial.reserve_score = reserve_score_for(initial.state);
    initial.action_points = remaining_action_points;
    initial.progress.reserve(milestones.size());
    initial.counted.resize(milestones.size());
    for (std::size_t index = 0; index < milestones.size(); ++index) {
        const RouteMilestone& milestone = milestones[index];
        initial.progress.emplace_back(milestone.initial_progress);
        const auto counted = mission.milestone_nodes.find(milestone.definition->id);
        if (counted != mission.milestone_nodes.end()) {
            initial.counted[index].assign(counted->second.begin(), counted->second.end());
            std::ranges::sort(initial.counted[index]);
        }
    }
    initial.metric = move_metric(map, graph, graph.initial_state(), root_move);
    initial.steps.emplace_back(
        PlannedRouteStep {
            root_move,
            initial_action_points,
            root_action.action_point_cost,
            root_outcome.action_point_gain,
            remaining_action_points,
        });
    NodeId entered_node = root_move.target;
    if (entered_node == InvalidNodeId) {
        entered_node = graph.state(root_outcome.successor).node;
    }
    if (minimize_intermediate_interactions && !graph.is_terminal(root_outcome.successor)) {
        initial.intermediate_interactions =
            intermediate_interaction_cost(route_node_type(map, graph, graph.initial_state(), entered_node));
    }
    if (const Node* target = map.find_node(entered_node); target != nullptr) {
        Node entered = *target;
        entered.type = route_node_type(map, graph, graph.initial_state(), target->id);
        if (entered.type == NodeType::Empty) {
            entered.name.clear();
        }
        initial.immediate_milestone_ids = advance_milestones(
            entered,
            milestones,
            mission,
            initial.progress,
            initial.counted,
            unknown_big_nodes_revealed(map, graph, graph.initial_state(), entered.id));
        initial.route.emplace_back(target->id);
    }

    std::unordered_map<SafetyStateId, std::vector<RouteLabel>> labels;
    labels[initial.state].emplace_back(initial);

    struct PendingRoute
    {
        RouteLabel route;
        std::size_t terminal_depth = std::numeric_limits<std::size_t>::max();
    };

    const auto make_pending = [&](RouteLabel route) {
        return PendingRoute {
            route,
            oracle.cached_depth(route.state, route.action_points).value_or(std::numeric_limits<std::size_t>::max()),
        };
    };
    const auto lower_priority = [&](const PendingRoute& lhs, const PendingRoute& rhs) {
        if (route_label_better(lhs.route, rhs.route, milestones, minimize_intermediate_interactions)) {
            return false;
        }
        if (route_label_better(rhs.route, lhs.route, milestones, minimize_intermediate_interactions)) {
            return true;
        }
        return lhs.terminal_depth > rhs.terminal_depth;
    };
    std::priority_queue<PendingRoute, std::vector<PendingRoute>, decltype(lower_priority)> pending(lower_priority);
    pending.emplace(make_pending(initial));
    std::optional<RouteLabel> best;
    const std::size_t route_expansion_budget_per_root = search_options.expansions_per_root;
    std::size_t expanded_routes = 0;

    const auto build_next = [&](const RouteLabel& current,
                                const OnDemandSafetyAction& action,
                                bool verify_safety = true) -> std::optional<RouteLabel> {
        if (action.outcomes.size() != 1) {
            return std::nullopt;
        }
        const int requirement = verify_safety
                                    ? oracle.action_requirement(action, current.action_points)
                                    : std::max(action.minimum_action_points_to_start, action.action_point_cost);
        if (requirement >= UnreachableActionPointRequirement || current.action_points < requirement) {
            return std::nullopt;
        }
        const OnDemandSafetyOutcome& outcome = action.outcomes.front();
        const int remaining =
            action_points_after(current.action_points, action.action_point_cost, outcome.action_point_gain);
        RouteLabel next = current;
        next.state = outcome.successor;
        next.reserve_score = reserve_score_for(next.state);
        next.action_points = remaining;
        next.metric = add_metric(next.metric, move_metric(map, graph, current.state, action.candidate));
        if (minimize_intermediate_interactions && !graph.is_terminal(outcome.successor)) {
            next.intermediate_interactions +=
                intermediate_interaction_cost(route_node_type(map, graph, current.state, action.candidate.target));
        }
        MoveCandidate planned_move = action.candidate;
        planned_move.action_point_requirement = requirement;
        next.steps.emplace_back(
            PlannedRouteStep {
                std::move(planned_move),
                current.action_points,
                action.action_point_cost,
                outcome.action_point_gain,
                remaining,
            });
        NodeId target_id = action.candidate.target;
        if (target_id == InvalidNodeId) {
            target_id = graph.state(outcome.successor).node;
        }
        if (const Node* target = map.find_node(target_id); target != nullptr) {
            Node entered = *target;
            entered.type = route_node_type(map, graph, current.state, target->id);
            if (entered.type == NodeType::Empty) {
                entered.name.clear();
            }
            (void)advance_milestones(
                entered,
                milestones,
                mission,
                next.progress,
                next.counted,
                unknown_big_nodes_revealed(map, graph, current.state, entered.id));
            next.route.emplace_back(target->id);
        }
        return next;
    };

    // 一条路线走到头的两种方式：站在合法收工点上，或者行动力再也付不起任何一步。
    // 后者只在策略允许耗尽收工时成立，此时安全层已经关闭，路线不必再为出口留行动力。
    const auto route_is_complete = [&](const RouteLabel& route) {
        if (graph.is_terminal(route.state)) {
            return true;
        }
        if (!graph.exhaustion_terminates()) {
            return false;
        }
        const auto* actions = graph.actions(route.state, error);
        if (actions == nullptr) {
            return true;
        }
        return std::ranges::none_of(*actions, [&](const OnDemandSafetyAction& action) {
            return route.action_points >= std::max(action.minimum_action_points_to_start, action.action_point_cost);
        });
    };

    const auto flexibility_score = [&](const RouteLabel& route) {
        const PlannerState& state = graph.state(route.state);
        int score = 0;
        for (const MovementSpec& movement : movement_specs()) {
            if (movement.kind == MovementKind::Walk) {
                continue;
            }
            int range_weight = 1;
            switch (movement.range) {
            case MovementRange::WalkEdges:
                range_weight = 1;
                break;
            case MovementRange::SurroundingEight:
                range_weight = 4;
                break;
            case MovementRange::OrthogonalTwo:
            case MovementRange::ManhattanTwo:
                range_weight = 3;
                break;
            case MovementRange::OrthogonalThree:
            case MovementRange::SameRowOrColumn:
                range_weight = 4;
                break;
            case MovementRange::FullMap:
                range_weight = 8;
                break;
            }
            const int charges = state.movement_charges[static_cast<std::size_t>(movement.kind)];
            score += range_weight * charges;
            if (charges > 0) {
                score += 4;
            }
        }
        return score;
    };
    const auto heuristic_better = [&](const RouteLabel& lhs, const RouteLabel& rhs) {
        const auto lhs_end = binding_progress_score(milestones, lhs.progress);
        const auto rhs_end = binding_progress_score(milestones, rhs.progress);
        if (score_greater(lhs_end, rhs_end)) {
            return true;
        }
        if (score_greater(rhs_end, lhs_end)) {
            return false;
        }
        if (lhs.reserve_score != rhs.reserve_score) {
            return score_greater(lhs.reserve_score, rhs.reserve_score);
        }
        const auto lhs_preferred = preferred_progress_score(milestones, lhs.progress);
        const auto rhs_preferred = preferred_progress_score(milestones, rhs.progress);
        const auto lhs_lower = preferred_progress_score(milestones, lhs.progress, true);
        const auto rhs_lower = preferred_progress_score(milestones, rhs.progress, true);
        for (std::size_t index = 0; index < std::min(lhs_preferred.size(), rhs_preferred.size()); ++index) {
            const auto lhs_key = soft_reward_key(
                lhs_lower[index],
                lhs_preferred[index],
                lhs.metric.battles,
                lhs.metric.processing_moves,
                lhs.metric.persistent_processing_moves,
                lhs.metric.duration,
                lhs.metric.backtracking,
                lhs.metric.rewardless_entries,
                minimize_intermediate_interactions ? lhs.intermediate_interactions : 0);
            const auto rhs_key = soft_reward_key(
                rhs_lower[index],
                rhs_preferred[index],
                rhs.metric.battles,
                rhs.metric.processing_moves,
                rhs.metric.persistent_processing_moves,
                rhs.metric.duration,
                rhs.metric.backtracking,
                rhs.metric.rewardless_entries,
                minimize_intermediate_interactions ? rhs.intermediate_interactions : 0);
            if (lhs_key != rhs_key) {
                return lhs_key > rhs_key;
            }
        }
        const int lhs_flexibility = flexibility_score(lhs);
        const int rhs_flexibility = flexibility_score(rhs);
        if (lhs_flexibility != rhs_flexibility) {
            return lhs_flexibility > rhs_flexibility;
        }
        return route_label_better(lhs, rhs, milestones, minimize_intermediate_interactions);
    };
    const auto complete_greedy = [&](RouteLabel greedy) -> std::optional<RouteLabel> {
        struct PreviewedAction
        {
            const OnDemandSafetyAction* action = nullptr;
            RouteLabel preview;
        };
        struct PreviewedPair
        {
            const OnDemandSafetyAction* first = nullptr;
            const OnDemandSafetyAction* second = nullptr;
            RouteLabel preview;
        };
        struct PreviewedSequence
        {
            std::vector<const OnDemandSafetyAction*> actions;
            RouteLabel preview;
        };

        std::unordered_set<BudgetStateKey, BudgetStateKeyHash> greedy_seen;
        while (!route_is_complete(greedy) &&
               greedy_seen.emplace(BudgetStateKey { greedy.state, greedy.action_points }).second) {
            const auto* actions = graph.actions(greedy.state, error);
            if (actions == nullptr) {
                break;
            }
            const auto witness = oracle.first_action(greedy.state, greedy.action_points);
            std::vector<PreviewedAction> previews;
            previews.reserve(actions->size());
            for (const OnDemandSafetyAction& action : *actions) {
                if (auto preview = build_next(greedy, action, false); preview.has_value()) {
                    previews.emplace_back(PreviewedAction { &action, std::move(*preview) });
                }
            }

            std::unordered_map<const OnDemandSafetyAction*, std::optional<RouteLabel>> verified;
            const auto verify_first = [&](const OnDemandSafetyAction* action) -> std::optional<RouteLabel> {
                if (const auto found = verified.find(action); found != verified.end()) {
                    return found->second;
                }
                if (!search_budget.consume()) {
                    return std::nullopt;
                }
                auto next = build_next(greedy, *action);
                verified.emplace(action, next);
                return next;
            };

            std::optional<RouteLabel> selected;
            if (root_move.movement == MovementKind::Walk && search_options.greedy_preview_depth > 2) {
                std::vector<PreviewedSequence> sequences;
                sequences.reserve(previews.size());
                for (const PreviewedAction& first : previews) {
                    PreviewedSequence sequence { { first.action }, first.preview };
                    std::unordered_set<BudgetStateKey, BudgetStateKeyHash> preview_seen;
                    preview_seen.emplace(BudgetStateKey { sequence.preview.state, sequence.preview.action_points });
                    while (static_cast<int>(sequence.actions.size()) < search_options.greedy_preview_depth &&
                           !graph.is_terminal(sequence.preview.state) && !search_budget.time_exhausted()) {
                        const auto* deeper_actions = graph.actions(sequence.preview.state, error);
                        if (deeper_actions == nullptr) {
                            break;
                        }
                        std::optional<PreviewedAction> best_next;
                        for (const OnDemandSafetyAction& deeper_action : *deeper_actions) {
                            auto next = build_next(sequence.preview, deeper_action, false);
                            if (!next.has_value()) {
                                continue;
                            }
                            if (!graph.is_terminal(next->state) && !heuristic_better(*next, sequence.preview)) {
                                continue;
                            }
                            if (!best_next.has_value() || heuristic_better(*next, best_next->preview)) {
                                best_next = PreviewedAction { &deeper_action, std::move(*next) };
                            }
                        }
                        if (!best_next.has_value() || !preview_seen
                                                           .emplace(
                                                               BudgetStateKey {
                                                                   best_next->preview.state,
                                                                   best_next->preview.action_points,
                                                               })
                                                           .second) {
                            break;
                        }
                        sequence.actions.emplace_back(best_next->action);
                        sequence.preview = std::move(best_next->preview);
                    }
                    sequences.emplace_back(std::move(sequence));
                }
                std::ranges::stable_sort(sequences, [&](const PreviewedSequence& lhs, const PreviewedSequence& rhs) {
                    return heuristic_better(lhs.preview, rhs.preview);
                });
                for (const PreviewedSequence& sequence : sequences) {
                    auto first = verify_first(sequence.actions.front());
                    if (!first.has_value()) {
                        if (search_budget.exhausted()) {
                            break;
                        }
                        continue;
                    }
                    RouteLabel verified_route = *first;
                    bool valid = true;
                    for (std::size_t index = 1; index < sequence.actions.size(); ++index) {
                        if (!search_budget.consume()) {
                            valid = false;
                            break;
                        }
                        auto next = build_next(verified_route, *sequence.actions[index]);
                        if (!next.has_value()) {
                            valid = false;
                            break;
                        }
                        verified_route = std::move(*next);
                    }
                    if (valid) {
                        selected = std::move(*first);
                        break;
                    }
                }
            }
            else if (root_move.movement == MovementKind::Walk && search_options.greedy_preview_depth <= 1) {
                std::ranges::stable_sort(previews, [&](const PreviewedAction& lhs, const PreviewedAction& rhs) {
                    return heuristic_better(lhs.preview, rhs.preview);
                });
                for (const PreviewedAction& preview : previews) {
                    if (auto first = verify_first(preview.action); first.has_value()) {
                        selected = std::move(*first);
                        break;
                    }
                    if (search_budget.exhausted()) {
                        break;
                    }
                }
            }
            else if (root_move.movement == MovementKind::Walk) {
                std::vector<PreviewedPair> pairs;
                for (const PreviewedAction& first : previews) {
                    pairs.emplace_back(PreviewedPair { first.action, nullptr, first.preview });
                    const auto* second_actions = graph.actions(first.preview.state, error);
                    if (second_actions == nullptr) {
                        continue;
                    }
                    for (const OnDemandSafetyAction& second_action : *second_actions) {
                        auto second = build_next(first.preview, second_action, false);
                        if (second.has_value() && heuristic_better(*second, first.preview)) {
                            pairs.emplace_back(
                                PreviewedPair {
                                    first.action,
                                    &second_action,
                                    std::move(*second),
                                });
                        }
                    }
                }
                std::ranges::stable_sort(pairs, [&](const PreviewedPair& lhs, const PreviewedPair& rhs) {
                    return heuristic_better(lhs.preview, rhs.preview);
                });
                for (const PreviewedPair& pair : pairs) {
                    auto first = verify_first(pair.first);
                    if (!first.has_value()) {
                        if (search_budget.exhausted()) {
                            break;
                        }
                        continue;
                    }
                    if (pair.second != nullptr) {
                        if (!search_budget.consume()) {
                            break;
                        }
                        if (!build_next(*first, *pair.second).has_value()) {
                            continue;
                        }
                    }
                    selected = std::move(*first);
                    break;
                }
            }
            else {
                std::ranges::stable_sort(previews, [&](const PreviewedAction& lhs, const PreviewedAction& rhs) {
                    return route_label_better(lhs.preview, rhs.preview, milestones, minimize_intermediate_interactions);
                });
                const auto find_first_safe = [&](const auto& predicate) -> std::optional<RouteLabel> {
                    for (const PreviewedAction& preview : previews) {
                        if (!predicate(preview)) {
                            continue;
                        }
                        if (auto next = verify_first(preview.action); next.has_value()) {
                            return next;
                        }
                        if (search_budget.exhausted()) {
                            break;
                        }
                    }
                    return std::nullopt;
                };
                selected = find_first_safe(
                    [&](const PreviewedAction& preview) { return preview.preview.progress != greedy.progress; });
                if (!selected.has_value()) {
                    selected = find_first_safe(
                        [&](const PreviewedAction& preview) { return graph.is_terminal(preview.preview.state); });
                }
                if (!selected.has_value() && witness.has_value()) {
                    selected = find_first_safe([&](const PreviewedAction& preview) {
                        return preview.action->candidate.action_id == *witness;
                    });
                }
                if (!selected.has_value()) {
                    selected = find_first_safe([](const PreviewedAction&) { return true; });
                }
            }

            if (!selected.has_value() && witness.has_value()) {
                const auto witness_action = std::ranges::find_if(*actions, [&](const OnDemandSafetyAction& action) {
                    return action.candidate.action_id == *witness;
                });
                if (witness_action != actions->end()) {
                    selected = build_next(greedy, *witness_action);
                }
            }
            if (!selected.has_value()) {
                break;
            }
            greedy = std::move(*selected);
        }
        return route_is_complete(greedy) ? std::optional<RouteLabel>(std::move(greedy)) : std::nullopt;
    };
    if (auto greedy = complete_greedy(initial); greedy.has_value()) {
        best = std::move(*greedy);
    }
    while (!pending.empty() && expanded_routes < route_expansion_budget_per_root && search_budget.consume()) {
        RouteLabel current = pending.top().route;
        pending.pop();
        ++expanded_routes;
        if (route_is_complete(current)) {
            if (!best.has_value() ||
                route_label_better(current, *best, milestones, minimize_intermediate_interactions)) {
                best = current;
            }
            continue;
        }
        if (best.has_value() && !score_greater(current.reserve_score, best->reserve_score) &&
            !route_may_beat(map, graph, milestones, current, *best, minimize_intermediate_interactions)) {
            continue;
        }

        const auto* actions = graph.actions(current.state, error);
        if (actions == nullptr) {
            return best.value_or(initial);
        }
        for (const OnDemandSafetyAction& action : *actions) {
            if (action.outcomes.size() != 1) {
                continue;
            }
            const int requirement = oracle.action_requirement(action, current.action_points);
            if (requirement >= UnreachableActionPointRequirement) {
                continue;
            }
            const OnDemandSafetyOutcome& outcome = action.outcomes.front();
            const int remaining =
                action_points_after(current.action_points, action.action_point_cost, outcome.action_point_gain);
            RouteLabel next = current;
            next.state = outcome.successor;
            next.reserve_score = reserve_score_for(next.state);
            next.action_points = remaining;
            next.metric = add_metric(next.metric, move_metric(map, graph, current.state, action.candidate));
            if (minimize_intermediate_interactions && !graph.is_terminal(outcome.successor)) {
                next.intermediate_interactions +=
                    intermediate_interaction_cost(route_node_type(map, graph, current.state, action.candidate.target));
            }
            MoveCandidate planned_move = action.candidate;
            planned_move.action_point_requirement = requirement;
            next.steps.emplace_back(
                PlannedRouteStep {
                    std::move(planned_move),
                    current.action_points,
                    action.action_point_cost,
                    outcome.action_point_gain,
                    remaining,
                });
            if (const Node* target = map.find_node(action.candidate.target); target != nullptr) {
                Node entered = *target;
                entered.type = route_node_type(map, graph, current.state, target->id);
                if (entered.type == NodeType::Empty) {
                    entered.name.clear();
                }
                (void)advance_milestones(
                    entered,
                    milestones,
                    mission,
                    next.progress,
                    next.counted,
                    unknown_big_nodes_revealed(map, graph, current.state, entered.id));
                next.route.emplace_back(target->id);
            }
            auto& existing = labels[next.state];
            const bool dominated = std::ranges::any_of(existing, [&](const RouteLabel& value) {
                return value.progress == next.progress && value.counted == next.counted &&
                       value.action_points >= next.action_points &&
                       (!minimize_intermediate_interactions ||
                        value.intermediate_interactions <= next.intermediate_interactions) &&
                       route_metric_weakly_better(value.metric, next.metric);
            });
            if (dominated) {
                continue;
            }
            std::erase_if(existing, [&](const RouteLabel& value) {
                return value.progress == next.progress && value.counted == next.counted &&
                       next.action_points >= value.action_points &&
                       (!minimize_intermediate_interactions ||
                        next.intermediate_interactions <= value.intermediate_interactions) &&
                       route_metric_weakly_better(next.metric, value.metric);
            });
            existing.emplace_back(next);
            pending.emplace(make_pending(std::move(next)));
        }
    }
    return best.value_or(initial);
}

ReachableFeatures planned_route_features(const MapSnapshot& map, const std::vector<NodeId>& route)
{
    ReachableFeatures result;
    for (const NodeId id : route) {
        const Node* node = map.find_node(id);
        if (node == nullptr || node->type == NodeType::Empty || node->progress == NodeProgress::Removed) {
            continue;
        }
        result.node_types.emplace(to_string(node->type));
        if (node->type == NodeType::BattleBoss || node->type == NodeType::Final) {
            result.node_types.emplace("final");
        }
        result.has_badged = result.has_badged || node->badged;
        result.has_badged_incident = result.has_badged_incident || (node->badged && node->type == NodeType::Incident);
    }
    return result;
}

void merge_route_union(ReachableFeatures& destination, const ReachableFeatures& source)
{
    destination.node_types.insert(source.node_types.begin(), source.node_types.end());
    destination.has_badged = destination.has_badged || source.has_badged;
    destination.has_badged_incident = destination.has_badged_incident || source.has_badged_incident;
}

void intersect_route_features(ReachableFeatures& destination, const ReachableFeatures& source)
{
    std::erase_if(destination.node_types, [&](const std::string& type) { return !source.node_types.contains(type); });
    destination.has_badged = destination.has_badged && source.has_badged;
    destination.has_badged_incident = destination.has_badged_incident && source.has_badged_incident;
}

void set_route_feature_facts(FactStore& facts, const ReachableFeatures& possible, const ReachableFeatures& guaranteed)
{
    facts.set("candidate.route_node_types", sorted_types(possible.node_types));
    facts.set("candidate.guaranteed_route_node_types", sorted_types(guaranteed.node_types));
    facts.set("candidate.route_has_badged", possible.has_badged);
    facts.set("candidate.guaranteed_route_has_badged", guaranteed.has_badged);
    facts.set("candidate.route_has_badged_incident", possible.has_badged_incident);
    facts.set("candidate.guaranteed_route_has_badged_incident", guaranteed.has_badged_incident);
}

void set_first_move_facts(FactStore& facts, const RunState& run, const MoveCandidate& move)
{
    facts.set("candidate.movement", std::string(to_string(move.movement)));
    facts.set(
        "candidate.move_edges",
        static_cast<std::int64_t>(move.movement == MovementKind::Walk ? move.path.size() : 0));
    facts.set(
        "candidate.requires_movement_switch",
        !run.active_movement.has_value() || *run.active_movement != move.movement);
}

FactStore on_demand_candidate_facts(
    const MapSnapshot& map,
    OnDemandStateGraph& graph,
    const OnDemandSafetyAction& root_action,
    const RunState& run,
    bool strategy_end)
{
    FactStore facts;
    const MoveCandidate& move = root_action.candidate;
    const Node* target = map.find_node(move.target);
    facts.set("candidate.node_type", std::string(target == nullptr ? "unclassified" : to_string(target->type)));
    facts.set("candidate.node_name", target == nullptr ? std::string() : target->name);
    facts.set("candidate.badged", target != nullptr && target->badged);
    if (target != nullptr && target->buff_scope_known) {
        facts.set("candidate.in_floor_buff_scope", target->buff_scope);
    }
    facts.set("candidate.ideal_source_known", target != nullptr && target->ideal_source_known);
    facts.set(
        "candidate.ideal_source_present",
        target != nullptr && target->ideal_source_known && !target->ideal_source.empty());
    facts.set("candidate.ideal_source", target == nullptr ? std::string() : target->ideal_source);
    const bool combat = target != nullptr && is_combat_node_type(target->type);
    facts.set("candidate.combat", combat);
    facts.set("candidate.ghost_map_preflight_required", combat);
    facts.set("candidate.boss", combat && target->type == NodeType::BattleBoss);
    facts.set(
        "candidate.exit",
        target != nullptr && (target->type == NodeType::Final || target->type == NodeType::BattleBoss));
    facts.set("candidate.strategy_end", strategy_end);
    facts.set("candidate.uses_processing_item", move.movement != MovementKind::Walk);
    facts.set("candidate.movement_piece_gain", static_cast<std::int64_t>(move.predicted_movement_piece_gain));
    facts.set("candidate.movement_slots_after", static_cast<std::int64_t>(move.predicted_movement_slots_after));
    facts.set("candidate.movement_piece_overflow", move.movement_piece_overflow);
    set_first_move_facts(facts, run, move);
    facts.set(
        "candidate.light_reveal_count",
        static_cast<std::int64_t>(
            target != nullptr && target->type == NodeType::Light
                ? unknown_big_nodes_revealed(map, graph, graph.initial_state(), target->id)
                : 0));

    set_route_feature_facts(facts, ReachableFeatures {}, ReachableFeatures {});
    return facts;
}

struct BindingResolution
{
    std::vector<std::string> locked;
    std::vector<std::string> demoted;
    std::string error;
};

// 可行性阶梯。候选按优先级从高到低给出，这里从全体开始，每次证不出 ｢加上这些约束仍有安全解｣
// 就把优先级最低的一个降级，直到证得出为止。
//
// 关键在于约束只在证明通过之后才施加：被拒绝的路线一定有一条已经证明存在的合规路线可以替代，
// 所以强制目标不会像无条件必达那样把整层判成无解。候选为空时一次求解都不做。
//
// 判定放在 Confirmed 层：它只认已确认的地图事实，因而是保守的。偶尔会因为通路只存在于推断边
// 而误判不可行，代价仅是这一轮降级成倾向，等地图确认更多之后重规划会重新锁上。
BindingResolution resolve_binding_milestones(const BlackFlowPlanRequest& request)
{
    BindingResolution resolution;
    resolution.locked = request.binding_milestone_candidates;
    const int current_action_points = request.run->resources.action_points;
    while (resolution.locked.size() > request.undemotable_binding_count) {
        const std::unordered_set<std::string> ids(resolution.locked.begin(), resolution.locked.end());
        std::string error;
        auto goal = SafetyGoalProgram::compile(*request.policy, *request.mission, *request.facts, ids, &error);
        if (!goal.has_value()) {
            resolution.error = "binding feasibility goal compilation failed: " + error;
            return resolution;
        }

        StateExpansionOptions options;
        options.strategy_terminal_nodes = request.strategy_terminal_nodes;
        options.no_AP_is_terminal = request.no_AP_is_terminal;
        options.graph_layer = GraphLayer::Confirmed;
        options.safety_goal = &*goal;
        options.safety_goal_facts = request.facts;
        options.maximum_states = request.maximum_states;
        if (request.forbidden_actions != nullptr) {
            options.forbidden_action_ids = *request.forbidden_actions;
        }
        if (request.forbidden_nodes != nullptr) {
            options.forbidden_node_ids = *request.forbidden_nodes;
        }

        OnDemandStateGraph graph;
        if (!graph.initialize(*request.map, *request.run, std::move(options), &error)) {
            resolution.error = "binding feasibility graph initialization failed: " + error;
            return resolution;
        }
        OnDemandSafetyOracle oracle(graph, "Binding feasibility", request.route_search.safety_resource_dominance);
        const int requirement = oracle.requirement(graph.initial_state(), current_action_points);
        if (!oracle.error().empty()) {
            resolution.error = "binding feasibility calculation failed: " + oracle.error();
            return resolution;
        }
        // N_bounded 以当前行动力为上界，取到有限值就等于 ｢现在的行动力够｣ 。
        if (requirement < UnreachableActionPointRequirement) {
            return resolution;
        }
        resolution.demoted.emplace_back(std::move(resolution.locked.back()));
        resolution.locked.pop_back();
    }
    return resolution;
}
} // namespace

BlackFlowPlan BlackFlowPlanner::plan(const BlackFlowPlanRequest& request) const
{
    try {
        return plan_impl(request);
    }
    catch (const std::exception& exception) {
        BlackFlowPlan result;
        result.error = std::string("planner exception: ") + exception.what();
        return result;
    }
    catch (...) {
        BlackFlowPlan result;
        result.error = "planner exception: unknown error";
        return result;
    }
}

PreviewSafetyVerification BlackFlowPlanner::verify_previewed_move(
    const BlackFlowPlanRequest& request,
    const MoveCandidate& move,
    int exact_action_point_cost) const
{
    try {
        return verify_previewed_move_impl(request, move, exact_action_point_cost);
    }
    catch (const std::exception& exception) {
        PreviewSafetyVerification result;
        result.error = std::string("planner exception: ") + exception.what();
        return result;
    }
    catch (...) {
        PreviewSafetyVerification result;
        result.error = "planner exception: unknown error";
        return result;
    }
}

PreviewSafetyVerification BlackFlowPlanner::verify_previewed_move_impl(
    const BlackFlowPlanRequest& request,
    const MoveCandidate& move,
    int exact_action_point_cost) const
{
    PreviewSafetyVerification result;
    if (request.map == nullptr || request.run == nullptr || request.policy == nullptr || request.facts == nullptr ||
        request.mission == nullptr) {
        result.error = "preview safety request is incomplete";
        return result;
    }

    auto projected = project_move_outcome(*request.map, *request.run, move, exact_action_point_cost, &result.error);
    if (!projected.has_value()) {
        return result;
    }
    result.action_points_after = projected->run.resources.action_points;

    // 预览验证沿用规划当轮已经定下的锁定集合，不再重跑可行性阶梯：这一步只回答
    // ｢这一步落地之后还走得完｣ ，锁定集合改变属于下一次规划的事。
    const std::unordered_set<std::string> binding_ids(
        request.binding_milestone_candidates.begin(),
        request.binding_milestone_candidates.end());
    std::string goal_error;
    auto safety_goal =
        SafetyGoalProgram::compile(*request.policy, *request.mission, *request.facts, binding_ids, &goal_error);
    if (!safety_goal.has_value()) {
        result.error = "strategy preview safety goal compilation failed: " + goal_error;
        return result;
    }
    SafetyGoalProgressId preview_goal_progress = safety_goal->initial_progress_id();
    if (const Node* entered = request.map->find_node(move.target); entered != nullptr) {
        int newly_revealed_unknown_big_nodes = 0;
        if (entered->type == NodeType::Light) {
            StateExpansionOptions source_options;
            source_options.strategy_terminal_nodes = request.strategy_terminal_nodes;
            source_options.no_AP_is_terminal = request.no_AP_is_terminal;
            source_options.graph_layer = GraphLayer::Confirmed;
            source_options.maximum_states = request.maximum_states;
            if (request.forbidden_actions != nullptr) {
                source_options.forbidden_action_ids = *request.forbidden_actions;
            }
            if (request.forbidden_nodes != nullptr) {
                source_options.forbidden_node_ids = *request.forbidden_nodes;
            }

            OnDemandStateGraph source_graph;
            if (!source_graph.initialize(*request.map, *request.run, std::move(source_options), &result.error)) {
                result.error = "confirmed source graph initialization failed: " + result.error;
                return result;
            }
            newly_revealed_unknown_big_nodes =
                unknown_big_nodes_revealed(*request.map, source_graph, source_graph.initial_state(), entered->id);
        }

        const auto advanced = safety_goal->advance_node(
            preview_goal_progress,
            *entered,
            newly_revealed_unknown_big_nodes,
            *request.facts,
            &goal_error);
        if (!advanced.has_value()) {
            result.error = "strategy preview safety goal transition failed: " + goal_error;
            return result;
        }
        preview_goal_progress = *advanced;
    }

    StateExpansionOptions options;
    options.strategy_terminal_nodes = request.strategy_terminal_nodes;
    options.no_AP_is_terminal = request.no_AP_is_terminal;
    options.graph_layer = GraphLayer::Confirmed;
    options.safety_goal = &*safety_goal;
    options.safety_goal_facts = request.facts;
    options.initial_goal_progress_id = preview_goal_progress;
    options.maximum_states = request.maximum_states;
    if (request.forbidden_actions != nullptr) {
        options.forbidden_action_ids = *request.forbidden_actions;
    }
    if (request.forbidden_nodes != nullptr) {
        options.forbidden_node_ids = *request.forbidden_nodes;
    }

    OnDemandStateGraph graph;
    if (!graph.initialize(*request.map, projected->run, std::move(options), &result.error)) {
        result.error = "confirmed successor graph initialization failed: " + result.error;
        return result;
    }
    OnDemandSafetyOracle oracle(graph, "Confirmed preview", request.route_search.safety_resource_dominance);
    result.required_action_points_after =
        oracle.requirement(graph.initial_state(), projected->run.resources.action_points);
    if (!oracle.error().empty()) {
        result.error = "confirmed successor safety calculation failed: " + oracle.error();
        return result;
    }
    result.safe = result.required_action_points_after < UnreachableActionPointRequirement;
    if (result.safe) {
        result.proof_depth = oracle.cached_depth(graph.initial_state(), result.required_action_points_after);
    }
    else {
        result.adjacent_exit_for_observation = adjacent_exit_reveal(request, move, exact_action_point_cost, *projected);
    }
    return result;
}

BlackFlowPlan BlackFlowPlanner::plan_impl(const BlackFlowPlanRequest& request) const
{
    BlackFlowPlan result;
    if (request.map == nullptr || request.run == nullptr || request.policy == nullptr || request.facts == nullptr ||
        request.mission == nullptr) {
        result.error = "BlackFlow planner request is incomplete";
        return result;
    }
    if (request.route_search.time_budget_ms <= 0 || request.route_search.total_expansions == 0 ||
        request.route_search.expansions_per_root == 0 || request.route_search.greedy_preview_depth <= 0) {
        result.error = "route search options must be positive";
        return result;
    }
    result.map_revision = request.map->revision;
    result.cost_revision = request.run->costs.revision;
    const bool minimize_intermediate_interactions =
        std::ranges::find(request.policy->route_preferences, RoutePreference::MinimizeIntermediateInteractions) !=
        request.policy->route_preferences.end();
    std::string error;

    auto binding = resolve_binding_milestones(request);
    if (!binding.error.empty()) {
        result.error = std::move(binding.error);
        return result;
    }
    result.binding_milestone_ids.insert(binding.locked.begin(), binding.locked.end());
    result.demoted_milestone_ids = binding.demoted;

    // 已锁定目标的匹配节点。策略规则靠 candidate.strategy_end 区分 ｢这个商店是本轮的硬目标｣
    // 和 ｢只是顺路的商店｣ ，例如没资源时不进秘境行商的那条禁止规则就要放行硬目标。
    std::unordered_set<NodeId> binding_goal_nodes;
    for (const std::string& id : binding.locked) {
        const auto definition = std::ranges::find(request.policy->milestones, id, &Milestone::id);
        if (definition == request.policy->milestones.end()) {
            continue;
        }
        for (const auto& [node_id, node] : request.map->nodes()) {
            if (node.progress != NodeProgress::Removed && milestone_matches_node(*definition, node)) {
                binding_goal_nodes.emplace(node_id);
            }
        }
    }

    auto safety_goal = SafetyGoalProgram::compile(
        *request.policy,
        *request.mission,
        *request.facts,
        result.binding_milestone_ids,
        &error);
    if (!safety_goal.has_value()) {
        result.error = "strategy safety goal compilation failed: " + error;
        return result;
    }
    SafetyGoalProgram relaxed_safety_goal = *safety_goal;

    StateExpansionOptions confirmed_options;
    confirmed_options.strategy_terminal_nodes = request.strategy_terminal_nodes;
    confirmed_options.no_AP_is_terminal = request.no_AP_is_terminal;
    confirmed_options.graph_layer = GraphLayer::Confirmed;
    confirmed_options.safety_goal = &*safety_goal;
    confirmed_options.safety_goal_facts = request.facts;
    confirmed_options.maximum_states = request.maximum_states;
    if (request.forbidden_actions != nullptr) {
        confirmed_options.forbidden_action_ids = *request.forbidden_actions;
    }
    if (request.forbidden_nodes != nullptr) {
        confirmed_options.forbidden_node_ids = *request.forbidden_nodes;
    }

    OnDemandStateGraph confirmed_graph;
    if (!confirmed_graph.initialize(*request.map, *request.run, confirmed_options, &error)) {
        result.error = "confirmed on-demand graph initialization failed: " + error;
        return result;
    }
    StateExpansionOptions relaxed_options = confirmed_options;
    relaxed_options.graph_layer = GraphLayer::Relaxed;
    relaxed_options.safety_goal = &relaxed_safety_goal;
    OnDemandStateGraph relaxed_graph;
    if (!relaxed_graph.initialize(*request.map, *request.run, relaxed_options, &error)) {
        result.error = "relaxed on-demand graph initialization failed: " + error;
        return result;
    }

    const int current_action_points = request.run->resources.action_points;
    OnDemandSafetyOracle confirmed_oracle(confirmed_graph, "Confirmed", request.route_search.safety_resource_dominance);
    OnDemandSafetyOracle relaxed_oracle(relaxed_graph, "Relaxed", request.route_search.safety_resource_dominance);
    result.safety.required_action_points =
        confirmed_oracle.requirement(confirmed_graph.initial_state(), current_action_points);
    result.relaxed_safety.required_action_points =
        relaxed_oracle.requirement(relaxed_graph.initial_state(), current_action_points);
    if (!confirmed_oracle.error().empty() || !relaxed_oracle.error().empty()) {
        result.error = "root safety calculation failed: " +
                       (!confirmed_oracle.error().empty() ? confirmed_oracle.error() : relaxed_oracle.error());
        return result;
    }
    if (result.safety.required_action_points < UnreachableActionPointRequirement) {
        result.safety.proof_depth =
            confirmed_oracle.cached_depth(confirmed_graph.initial_state(), result.safety.required_action_points);
        result.safety.first_action = confirmed_oracle.lexicographic_first_action(
            confirmed_graph.initial_state(),
            result.safety.required_action_points);
    }

    const auto* confirmed_root_action_list = confirmed_graph.actions(confirmed_graph.initial_state(), &error);
    if (confirmed_root_action_list == nullptr) {
        result.error = "confirmed root action generation failed: " + error;
        return result;
    }

    if (result.relaxed_safety.required_action_points < UnreachableActionPointRequirement) {
        result.relaxed_safety.proof_depth =
            relaxed_oracle.cached_depth(relaxed_graph.initial_state(), result.relaxed_safety.required_action_points);
        result.relaxed_safety.first_action = relaxed_oracle.lexicographic_first_action(
            relaxed_graph.initial_state(),
            result.relaxed_safety.required_action_points);
    }

    const auto* relaxed_root_action_list = relaxed_graph.actions(relaxed_graph.initial_state(), &error);
    if (relaxed_root_action_list == nullptr) {
        result.error = "relaxed root action generation failed: " + error;
        return result;
    }
    result.confirmed_state_count = confirmed_graph.state_count();
    result.relaxed_state_count = relaxed_graph.state_count();
    std::unordered_map<std::string, const OnDemandSafetyAction*> confirmed_root_actions;
    for (const OnDemandSafetyAction& action : *confirmed_root_action_list) {
        confirmed_root_actions.insert_or_assign(action.candidate.action_id, &action);
    }

    std::unordered_map<std::string, int> confirmed_root_requirements;
    std::unordered_map<std::string, int> relaxed_root_requirements;
    confirmed_root_requirements.reserve(confirmed_root_action_list->size());
    relaxed_root_requirements.reserve(relaxed_root_action_list->size());
    for (const OnDemandSafetyAction& action : *relaxed_root_action_list) {
        relaxed_root_requirements.emplace(
            action.candidate.action_id,
            relaxed_oracle.action_requirement(action, current_action_points));
    }
    for (const OnDemandSafetyAction& action : *confirmed_root_action_list) {
        if (!action.candidate.controllable) {
            confirmed_root_requirements.emplace(
                action.candidate.action_id,
                confirmed_oracle.action_requirement(action, current_action_points));
        }
    }
    if (!confirmed_oracle.error().empty() || !relaxed_oracle.error().empty()) {
        result.error = "batched root safety calculation failed: " +
                       (!confirmed_oracle.error().empty() ? confirmed_oracle.error() : relaxed_oracle.error());
        return result;
    }

    const auto milestones = route_milestones(
        *request.policy,
        *request.mission,
        request.run->floor,
        *request.facts,
        result.binding_milestone_ids);
    RouteSearchBudget route_search_budget {
        std::chrono::steady_clock::now() + std::chrono::milliseconds(request.route_search.time_budget_ms),
        request.route_search.total_expansions,
        request.route_search.total_expansions,
    };
    std::vector<PolicyCandidate> policy_candidates;
    std::vector<const OnDemandSafetyAction*> ordered_root_actions;
    ordered_root_actions.reserve(relaxed_root_action_list->size());
    for (const OnDemandSafetyAction& action : *relaxed_root_action_list) {
        ordered_root_actions.emplace_back(&action);
    }
    std::ranges::stable_sort(ordered_root_actions, [](const auto* lhs, const auto* rhs) {
        const int lhs_processing = lhs->candidate.movement == MovementKind::Walk ? 0 : 1;
        const int rhs_processing = rhs->candidate.movement == MovementKind::Walk ? 0 : 1;
        return lhs_processing < rhs_processing;
    });
    ResourceRegistry resources;
    const auto use_safety_witness = [&](const SafetyAssessment& safety,
                                        OnDemandStateGraph& graph,
                                        const std::vector<OnDemandSafetyAction>& actions,
                                        bool requires_preview) {
        if (!safety.first_action.has_value() || safety.required_action_points > current_action_points) {
            return false;
        }
        const auto witness = std::ranges::find_if(actions, [&](const OnDemandSafetyAction& action) {
            return action.candidate.action_id == *safety.first_action &&
                   (!requires_preview || action.candidate.controllable);
        });
        if (witness == actions.end()) {
            return false;
        }
        PolicyCandidate candidate;
        candidate.move = witness->candidate;
        candidate.move.action_point_requirement = safety.required_action_points;
        candidate.move.requires_preview_verification =
            requires_preview || request.probe_target == candidate.move.target;
        candidate.safe = true;
        candidate.facts = on_demand_candidate_facts(
            *request.map,
            graph,
            *witness,
            *request.run,
            binding_goal_nodes.contains(candidate.move.target));
        candidate.facts.set("candidate.preview_required", candidate.move.requires_preview_verification);
        auto decision = PolicyExecutor {}.choose(
            *request.policy,
            *request.facts,
            *request.mission,
            *request.run,
            resources,
            result.binding_milestone_ids,
            { std::move(candidate) });
        if (!decision.selected.has_value()) {
            return false;
        }
        decision.reason_category = DecisionReasonCategory::SafetyFallback;
        decision.decisive_rule_id = "route_scoring_limit";
        decision.reason = "route scoring stopped at its limit; using the existing safety witness";
        result.decision = std::move(decision);
        return true;
    };
    const auto make_root_candidate = [&](const OnDemandSafetyAction& action) {
        PolicyCandidate candidate;
        candidate.move = action.candidate;
        const int relaxed_requirement = relaxed_root_requirements.at(action.candidate.action_id);
        candidate.move.action_point_requirement = relaxed_requirement;
        const bool relaxed_safe = relaxed_requirement < UnreachableActionPointRequirement;
        bool confirmed_safe = false;
        if (const auto confirmed = confirmed_root_actions.find(candidate.move.action_id);
            confirmed != confirmed_root_actions.end()) {
            const auto requirement = confirmed_root_requirements.find(candidate.move.action_id);
            if (requirement != confirmed_root_requirements.end() &&
                requirement->second < UnreachableActionPointRequirement) {
                candidate.move = confirmed->second->candidate;
                candidate.move.action_point_requirement = requirement->second;
                confirmed_safe = true;
            }
        }
        const Node* target = request.map->find_node(candidate.move.target);
        candidate.move.predicted_movement_piece_gain =
            target == nullptr ? 0 : expected_movement_piece_gain(target->type);
        int projected_slots = movement_slots_used(request.run->resources);
        if (candidate.move.movement != MovementKind::Walk) {
            const auto charges = request.run->resources.movement_charges.find(candidate.move.movement);
            if (charges != request.run->resources.movement_charges.end() && charges->second <= 1) {
                projected_slots = std::max(0, projected_slots - 1);
            }
        }
        projected_slots += candidate.move.predicted_movement_piece_gain;
        candidate.move.predicted_movement_slots_after = projected_slots;
        candidate.move.movement_piece_overflow = request.run->resources.movement_capacity > 0 &&
                                                 request.run->resources.movement_slots_observed >= 0 &&
                                                 projected_slots > request.run->resources.movement_capacity;
        candidate.safe = confirmed_safe || (relaxed_safe && candidate.move.controllable);
        const bool probing_target = request.probe_target.has_value() && candidate.move.target == *request.probe_target;
        candidate.move.requires_preview_verification = candidate.safe && (!confirmed_safe || probing_target);
        candidate.facts = on_demand_candidate_facts(
            *request.map,
            relaxed_graph,
            action,
            *request.run,
            binding_goal_nodes.contains(action.candidate.target));
        candidate.facts.set("candidate.preview_required", candidate.move.requires_preview_verification);
        candidate.battle_count = target != nullptr && is_combat_node_type(target->type) ? 1 : 0;
        candidate.estimated_duration = candidate.move.movement == MovementKind::Walk
                                           ? std::max(1, static_cast<int>(candidate.move.path.size()))
                                           : 1;
        candidate.risk_score = target == nullptr || !target->identity_revealed
                                   ? 5
                                   : (target->type == NodeType::BattleSavage  ? 200
                                      : target->type == NodeType::BattleBoss  ? 30
                                      : target->type == NodeType::BattleElite ? 120
                                      : candidate.battle_count                ? 100
                                                                              : 0);

        return candidate;
    };

    // Reuse the proved first moves to compare known immediate benefits. This
    // also prevents a preferred adjacent boss from skipping safe development.
    const auto choose_floor_five_development = [&](bool route_limited) -> bool {
        const auto& run = *request.run;
        if (request.policy->profile_id != "ending1" || run.floor != 5 || current_action_points < 4 ||
            request.probe_target.has_value() || boolean_fact(*request.facts, "force_exit") ||
            boolean_fact(*request.facts, "safety_margin_low") ||
            boolean_fact(*request.facts, "floor_development_exhausted") ||
            (run.resources.goal_life >= 0 && run.resources.goal_life <= 2)) {
            return false;
        }
        std::vector<PolicyCandidate> development;
        for (const auto* root : ordered_root_actions) {
            const Node* node = request.map->find_node(root->candidate.target);
            if (node == nullptr || !node->identity_revealed || node->progress != NodeProgress::Active ||
                relaxed_root_requirements.at(root->candidate.action_id) >= current_action_points) {
                continue;
            }

            const bool can_trade =
                run.resources.ingots > 0 || (node->type == NodeType::ScrapShop && run.resources.sellable_scraps > 0);
            const bool known_benefit =
                node->type == NodeType::Expedition || node->type == NodeType::Employ || node->type == NodeType::Rest ||
                node->type == NodeType::Wish ||
                ((node->type == NodeType::Shop || node->type == NodeType::ScrapShop) && can_trade) ||
                (node->type == NodeType::Light &&
                 unknown_big_nodes_revealed(*request.map, relaxed_graph, relaxed_graph.initial_state(), node->id) >= 2);
            if (!known_benefit) {
                continue;
            }
            auto candidate = make_root_candidate(*root);
            const auto metric = move_metric(*request.map, relaxed_graph, relaxed_graph.initial_state(), candidate.move);
            candidate.processing_move_count = metric.processing_moves;
            candidate.persistent_processing_move_count = metric.persistent_processing_moves;
            candidate.estimated_duration = metric.duration;

            for (const auto& entry : milestones) {
                const auto& milestone = *entry.definition;
                if (entry.initial_progress < milestone.required_count && milestone_matches_node(milestone, *node) &&
                    std::ranges::all_of(
                        milestone.prerequisites,
                        [&](const auto& prerequisite) {
                            return request.mission->status(prerequisite) == MilestoneStatus::Satisfied;
                        })) {
                    const auto counted = request.mission->milestone_nodes.find(milestone.id);
                    if (counted == request.mission->milestone_nodes.end() || !counted->second.contains(node->id)) {
                        candidate.immediate_milestone_ids.emplace_back(milestone.id);
                        candidate.milestone_progress.emplace(milestone.id, entry.initial_progress + 1);
                    }
                }
            }
            development.emplace_back(std::move(candidate));
        }

        auto decision = PolicyExecutor {}.choose(
            *request.policy,
            *request.facts,
            *request.mission,
            run,
            resources,
            result.binding_milestone_ids,
            development);
        if (!decision.selected.has_value() || !decision.released_reserve_ids.empty()) {
            return false;
        }
        decision.reason_category =
            route_limited ? DecisionReasonCategory::SafetyFallback : DecisionReasonCategory::Development;
        decision.decisive_rule_id =
            route_limited ? "floor5_route_limit_safe_development" : "floor5_development_before_boss";
        decision.reason = route_limited
                              ? "route scoring reached its limit; taking a known benefit with a proved terminal margin"
                              : "taking a known development opportunity before the boss with a proved terminal margin";
        result.decision = std::move(decision);
        return true;
    };

    const auto finish_route_limit = [&] {
        result.confirmed_state_count = confirmed_graph.state_count();
        result.relaxed_state_count = relaxed_graph.state_count();
        result.route_search_expansions = route_search_budget.consumed_expansions();
        result.route_search_time_exhausted = route_search_budget.time_exhausted();
        result.route_search_expansions_exhausted = route_search_budget.remaining_expansions == 0;
    };

    for (const OnDemandSafetyAction* action_pointer : ordered_root_actions) {
        const OnDemandSafetyAction& action = *action_pointer;
        auto candidate = make_root_candidate(action);
        if (!error.empty() || !relaxed_oracle.error().empty()) {
            result.error =
                "candidate reachability calculation failed: " + (!error.empty() ? error : relaxed_oracle.error());
            return result;
        }
        if (!candidate.safe) {
            policy_candidates.emplace_back(std::move(candidate));
            continue;
        }

        bool first_outcome = true;
        ReachableFeatures possible_route_features;
        std::optional<ReachableFeatures> guaranteed_route_features;
        std::vector<int> guaranteed_progress;
        RouteMetric worst_metric;
        int worst_intermediate_interactions = 0;
        std::unordered_map<std::string, std::int64_t> route_resources_after;
        std::unordered_map<std::string, bool> route_spend_releases;
        bool complete_route_resources = true;
        RouteReserveRequirements reserve_requirements { resources, {} };
        const FactStore reserve_facts = request.facts->overlay(candidate.facts);
        for (const auto& reserve : request.policy->reserves) {
            if (resources.is_movement_resource(reserve.resource) && reserve.active_if.evaluate(*request.facts) &&
                !reserve.release_if.evaluate(reserve_facts)) {
                reserve_requirements.minimums.emplace_back(reserve.resource, reserve.minimum);
            }
        }
        for (const OnDemandSafetyOutcome& outcome : action.outcomes) {
            const int remaining =
                action_points_after(current_action_points, action.action_point_cost, outcome.action_point_gain);
            RouteLabel route = best_route_after_outcome(
                *request.map,
                relaxed_graph,
                relaxed_oracle,
                milestones,
                *request.mission,
                candidate.move,
                action,
                outcome,
                current_action_points,
                remaining,
                request.route_search,
                route_search_budget,
                minimize_intermediate_interactions,
                reserve_requirements,
                &error);
            if (!error.empty() || !relaxed_oracle.error().empty()) {
                const std::string& route_error = error.empty() ? relaxed_oracle.error() : error;
                if ((route_error.find(StateExpansionLimitReached) != std::string::npos ||
                     route_error.find(SafetySearchDeadlineReached) != std::string::npos) &&
                    (choose_floor_five_development(true) ||
                     use_safety_witness(result.safety, confirmed_graph, *confirmed_root_action_list, false) ||
                     use_safety_witness(result.relaxed_safety, relaxed_graph, *relaxed_root_action_list, true))) {
                    finish_route_limit();
                    return result;
                }
                result.error = "candidate route calculation failed: " + route_error;
                return result;
            }
            const bool complete = relaxed_graph.is_terminal(route.state);
            complete_route_resources = complete_route_resources && complete;
            if (complete) {
                RunState terminal_run = *request.run;
                terminal_run.current_node = relaxed_graph.state(route.state).node;
                terminal_run.resources.action_points = route.action_points;
                terminal_run.resources.movement_charges.clear();
                for (const auto& spec : movement_specs()) {
                    if (spec.kind != MovementKind::Walk) {
                        terminal_run.resources.movement_charges.emplace(
                            spec.kind,
                            relaxed_graph.state(route.state).movement_charges[static_cast<std::size_t>(spec.kind)]);
                    }
                }
                for (const auto& reserve : request.policy->reserves) {
                    if (!resources.is_movement_resource(reserve.resource)) {
                        continue;
                    }
                    if (const auto value = resources.read(reserve.resource, terminal_run)) {
                        auto [position, inserted] = route_resources_after.emplace(reserve.resource, *value);
                        if (!inserted) {
                            position->second = std::min(position->second, *value);
                        }
                        const bool released = route_last_spend_released(
                            resources,
                            reserve,
                            *request.map,
                            *request.run,
                            terminal_run,
                            route.steps,
                            true);
                        auto [proof, first] = route_spend_releases.emplace(reserve.id, released);
                        if (!first) {
                            proof->second = proof->second && released;
                        }
                    }
                }
            }
            worst_intermediate_interactions =
                std::max(worst_intermediate_interactions, route.intermediate_interactions);
            const ReachableFeatures outcome_features = planned_route_features(*request.map, route.route);
            merge_route_union(possible_route_features, outcome_features);
            if (!guaranteed_route_features.has_value()) {
                guaranteed_route_features = outcome_features;
            }
            else {
                intersect_route_features(*guaranteed_route_features, outcome_features);
            }
            if (first_outcome) {
                guaranteed_progress = route.progress;
                candidate.immediate_milestone_ids = route.immediate_milestone_ids;
                candidate.planned_route = route.route;
                candidate.planned_route_steps = route.steps;
                worst_metric = route.metric;
                first_outcome = false;
            }
            else {
                for (std::size_t index = 0; index < guaranteed_progress.size(); ++index) {
                    guaranteed_progress[index] = std::min(guaranteed_progress[index], route.progress[index]);
                }
                std::erase_if(candidate.immediate_milestone_ids, [&](const std::string& id) {
                    return std::ranges::find(route.immediate_milestone_ids, id) == route.immediate_milestone_ids.end();
                });
                worst_metric.battles = std::max(worst_metric.battles, route.metric.battles);
                worst_metric.processing_moves = std::max(worst_metric.processing_moves, route.metric.processing_moves);
                worst_metric.backtracking = std::max(worst_metric.backtracking, route.metric.backtracking);
                worst_metric.rewardless_entries =
                    std::max(worst_metric.rewardless_entries, route.metric.rewardless_entries);
                worst_metric.walk_distance_saved =
                    std::max(worst_metric.walk_distance_saved, route.metric.walk_distance_saved);
                worst_metric.persistent_processing_moves =
                    std::max(worst_metric.persistent_processing_moves, route.metric.persistent_processing_moves);
                worst_metric.duration = std::max(worst_metric.duration, route.metric.duration);
                candidate.planned_route.clear();
                candidate.planned_route_steps.clear();
            }
        }
        set_route_feature_facts(
            candidate.facts,
            possible_route_features,
            guaranteed_route_features.value_or(ReachableFeatures {}));
        for (std::size_t index = 0; index < milestones.size(); ++index) {
            candidate.milestone_progress.emplace(milestones[index].definition->id, guaranteed_progress[index]);
        }
        candidate.battle_count = worst_metric.battles;
        candidate.intermediate_interaction_count = worst_intermediate_interactions;
        candidate.processing_move_count = worst_metric.processing_moves;
        candidate.persistent_processing_move_count = worst_metric.persistent_processing_moves;
        candidate.estimated_duration = worst_metric.duration;
        candidate.backtracking_count = worst_metric.backtracking;
        candidate.rewardless_entry_count = worst_metric.rewardless_entries;
        candidate.facts.set("route.resources.complete", complete_route_resources);
        if (complete_route_resources) {
            for (const auto& [resource, value] : route_resources_after) {
                candidate.facts.set(ResourceRegistry::route_resource_fact_key(resource), value);
            }
            for (const auto& [reserve, released] : route_spend_releases) {
                if (released) {
                    candidate.facts.set(route_reserve_release_fact_key(reserve), true);
                }
            }
        }
        candidate.development_score = 0;
        policy_candidates.emplace_back(std::move(candidate));
    }

    if (route_search_budget.exhausted() && choose_floor_five_development(true)) {
        finish_route_limit();
        return result;
    }

    const bool has_safe_noncombat_alternative =
        std::ranges::any_of(policy_candidates, [](const PolicyCandidate& candidate) {
            return candidate.safe && !boolean_fact(candidate.facts, "candidate.combat");
        });
    for (auto& candidate : policy_candidates) {
        candidate.facts.set(
            "candidate.combat_is_optional",
            candidate.safe && boolean_fact(candidate.facts, "candidate.combat") && has_safe_noncombat_alternative);
    }

    bool has_safe_direct_exit = false;
    bool has_safe_non_exit = false;
    for (const auto& candidate : policy_candidates) {
        if (!candidate.safe) {
            continue;
        }
        if (boolean_fact(candidate.facts, "candidate.exit")) {
            has_safe_direct_exit = true;
        }
        else {
            has_safe_non_exit = true;
        }
    }
    FactStore policy_facts = *request.facts;
    policy_facts.set(
        "safety_margin_low",
        boolean_fact(*request.facts, "safety_margin_low") || (has_safe_direct_exit && !has_safe_non_exit));
    policy_facts.set(
        "floor_development_exhausted",
        boolean_fact(*request.facts, "floor_development_exhausted") || !has_safe_non_exit);

    PolicyExecutor executor;
    if (request.probe_target.has_value()) {
        std::vector<PolicyCandidate> probe_candidates;
        std::ranges::copy_if(
            policy_candidates,
            std::back_inserter(probe_candidates),
            [&](const PolicyCandidate& candidate) {
                return candidate.safe && candidate.move.target == *request.probe_target;
            });
        if (!probe_candidates.empty()) {
            result.decision = executor.choose(
                *request.policy,
                policy_facts,
                *request.mission,
                *request.run,
                resources,
                result.binding_milestone_ids,
                probe_candidates);
        }
    }
    if (!result.decision.selected.has_value()) {
        result.decision = executor.choose(
            *request.policy,
            policy_facts,
            *request.mission,
            *request.run,
            resources,
            result.binding_milestone_ids,
            policy_candidates);
    }
    if (result.decision.selected.has_value() && request.policy->profile_id == "ending1" && request.run->floor == 5) {
        const auto* selected_node = request.map->find_node(result.decision.selected->target);
        if (selected_node != nullptr && selected_node->type == NodeType::BattleBoss) {
            choose_floor_five_development(false);
        }
    }
    if (!result.decision.selected.has_value()) {
        result.error = result.decision.reason;
    }
    else if (result.decision.selected->controllable) {
        const auto confirmed = confirmed_root_actions.find(result.decision.selected->action_id);
        if (confirmed != confirmed_root_actions.end()) {
            const int confirmed_requirement =
                confirmed_oracle.action_requirement(*confirmed->second, current_action_points);
            if (!confirmed_oracle.error().empty()) {
                result.error = "selected confirmed safety calculation failed: " + confirmed_oracle.error();
                return result;
            }
            if (confirmed_requirement < UnreachableActionPointRequirement) {
                MoveCandidate selected = confirmed->second->candidate;
                selected.action_point_requirement = confirmed_requirement;
                selected.requires_preview_verification =
                    request.probe_target.has_value() && selected.target == *request.probe_target;
                result.decision.selected = selected;
                if (!result.decision.planned_route_steps.empty() &&
                    result.decision.planned_route_steps.front().move.action_id == selected.action_id) {
                    result.decision.planned_route_steps.front().move = selected;
                }
            }
        }
    }
    finish_route_limit();
    return result;
}
} // namespace asst::blackflow

