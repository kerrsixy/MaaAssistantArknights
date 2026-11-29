#pragma once

#include "BlackFlowPolicy.h"
#include <algorithm>

namespace asst::blackflow
{
inline std::string route_reserve_release_fact_key(std::string_view id)
{
    return "route.reserve_last_spend_released." + std::string(id);
}

namespace reserve_release_detail
{
inline bool condition_facts_known(const Condition& condition, const FactStore& facts)
{
    if (condition.kind == ConditionKind::Predicate && facts.find(condition.fact) == nullptr) {
        return false;
    }
    return std::ranges::all_of(condition.children, [&](const auto& child) {
        return condition_facts_known(child, facts);
    });
}

inline bool classified(const Node* node)
{
    return node != nullptr && node->identity_state == NodeIdentityState::Classified && node->identity_revealed &&
           node->type != NodeType::Unknown && node->type != NodeType::HideInvisible &&
           node->type != NodeType::HideBattle;
}

inline FactStore spend_facts(const Node& node, const RunState& before, const MoveCandidate& move)
{
    const bool consumed = before.consumed_one_time_nodes.contains(node.id) || node.progress != NodeProgress::Active;
    const NodeType type = !node.traversal.repeatable && consumed ? NodeType::Empty : node.type;
    FactStore facts;
    facts.set("current_floor", static_cast<std::int64_t>(before.floor));
    facts.set("candidate.node_type", std::string(to_string(type)));
    facts.set("candidate.node_name", type == NodeType::Empty ? std::string() : node.name);
    facts.set("candidate.badged", node.badged);
    if (node.buff_scope_known) {
        facts.set("candidate.in_floor_buff_scope", node.buff_scope);
    }
    facts.set("candidate.ideal_source_known", node.ideal_source_known);
    facts.set("candidate.ideal_source_present", node.ideal_source_known && !node.ideal_source.empty());
    if (node.ideal_source_known) {
        facts.set("candidate.ideal_source", node.ideal_source);
    }
    const bool combat = is_combat_node_type(type);
    facts.set("candidate.combat", combat);
    facts.set("candidate.ghost_map_preflight_required", combat);
    facts.set("candidate.boss", combat && type == NodeType::BattleBoss);
    facts.set("candidate.exit", type == NodeType::Final || type == NodeType::BattleBoss);
    facts.set("candidate.uses_processing_item", move.movement != MovementKind::Walk);
    facts.set("candidate.movement", std::string(to_string(move.movement)));
    facts.set(
        "candidate.move_edges",
        static_cast<std::int64_t>(move.movement == MovementKind::Walk ? move.path.size() : 0));
    // Other run/candidate facts are intentionally unknown here, rather than
    // borrowing a root-page value for an unobserved future state.
    return facts;
}
}

// A narrow forecast proof, not an inventory mutation or a new reserve policy.
// Replaying known spends must reproduce the graph's terminal resource balance.
inline bool route_last_spend_released(
    const ResourceRegistry& resources,
    const ResourceReserve& reserve,
    const MapSnapshot& map,
    const RunState& initial,
    const RunState& terminal,
    const std::vector<PlannedRouteStep>& steps,
    bool complete)
{
    if (!complete || steps.empty() || !resources.is_movement_resource(reserve.resource) || reserve.minimum < 0 ||
        !reserve_release_detail::classified(map.find_node(initial.current_node))) {
        return false;
    }
    RunState projected = initial;
    for (const auto& [id, progress] : initial.node_progress) {
        if (progress != NodeProgress::Active) {
            projected.consumed_one_time_nodes.insert(id);
        }
    }
    bool consumed_resource = false;
    bool last_release = false;
    for (const auto& step : steps) {
        const auto& move = step.move;
        if (move.source != projected.current_node || !move.controllable || move.possible_landings.size() > 1 ||
            (move.landing != InvalidNodeId && move.landing != move.target) ||
            (!move.possible_landings.empty() && move.possible_landings.front() != move.target) ||
            step.action_points_before != projected.resources.action_points || step.action_point_cost < 0 ||
            step.action_point_gain < 0 ||
            action_points_after(step.action_points_before, step.action_point_cost, step.action_point_gain) !=
                step.action_points_after) {
            return false;
        }
        const Node* target = map.find_node(move.target);
        if (!reserve_release_detail::classified(target)) {
            return false;
        }
        NodeId previous = move.source;
        for (const NodeId node : move.path) {
            if (!reserve_release_detail::classified(map.find_node(node)) ||
                (move.movement == MovementKind::Walk &&
                 map.edge_knowledge(previous, node) != EdgeKnowledge::Confirmed)) {
                return false;
            }
            previous = node;
        }
        if (move.movement == MovementKind::Walk && (move.path.empty() || previous != move.target)) {
            return false;
        }
        const auto before = resources.read(reserve.resource, projected);
        const auto after = resources.read_after(reserve.resource, projected, move);
        if (!before || !after || *before < 0 || *after < 0) {
            return false;
        }
        if (*after < *before) {
            if (*before < reserve.minimum || *after != *before - 1) {
                return false;
            }
            consumed_resource = true;
            const auto facts = reserve_release_detail::spend_facts(*target, projected, move);
            last_release = reserve_release_detail::condition_facts_known(reserve.release_if, facts) &&
                           reserve.release_if.evaluate(facts);
        }
        if (move.movement != MovementKind::Walk) {
            const auto* spec = find_movement_spec(move.movement);
            const auto charge = projected.resources.movement_charges.find(move.movement);
            if (spec == nullptr || spec->landing_type_after_move ||
                charge == projected.resources.movement_charges.end() || charge->second <= 0) {
                return false;
            }
            --charge->second;
        }
        if (resources.read(reserve.resource, projected) != after) {
            return false;
        }
        projected.resources.action_points = step.action_points_after;
        projected.active_movement = move.movement;
        projected.current_node = move.target;
        if (!target->traversal.repeatable) {
            projected.consumed_one_time_nodes.insert(target->id);
        }
    }
    const auto expected_terminal = resources.read(reserve.resource, terminal);
    return consumed_resource && last_release && expected_terminal && *expected_terminal >= 0 &&
           projected.current_node == terminal.current_node &&
           projected.resources.action_points == terminal.resources.action_points &&
           resources.read(reserve.resource, projected) == expected_terminal;
}
}
