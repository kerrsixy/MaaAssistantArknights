#pragma once

#include "SPADeploymentReview.h"
#include "SPAEgirPolicy.h"
#include "SPAFormation.h"
#include "SPAPlacementPolicy.h"
#include "SPAPreparationPolicy.h"
#include "SPASpatialGrowthPolicy.h"
#include "SPATerrainModel.h"
#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace asst::battle
{
enum class LocationType;
}

namespace asst::spa
{
struct ReplacementMember
{
    std::string name;
    PlacementRole role = PlacementRole::Unknown;
    std::vector<std::string> pacts;
    int value = 0;
    int x = -1;
    int y = -1;
    bool replaceable = false;
    bool accepts_direct_healing = true;
    bool provides_regeneration = false;
    bool route_membership_registered = false;
    std::vector<std::string> terrain_routes;
    int egir_material_tier = 0;
    // A dollkeeper's substitute cannot secure a ground lane. Its normal
    // body still uses ground deployment, including off-route relay cells.
    bool reliable_blocker = true;
    bool strategy_core = false;
    std::map<std::string, size_t> terrain_route_progress;
    std::optional<BoardCell> grid_cell;
    std::vector<BoardCell> healer_range;
    std::optional<bool> single_elite_form;
    bool boss_basic_output_known = false;
    int boss_basic_attack_weight = 0;
    std::vector<BoardCell> boss_basic_range;
    bool melee_only = false;
    bool ranged_only_cell = false;
    char facing = '\0';
    int repeated_body_value = 0;
    bool prioritizes_airborne = false;
    int egir_defended_head_priority = 0;
    int air_attack_weight = 0;
    std::vector<BoardCell> air_attack_range;
    int homogeneous_unequipped_copies = 0;
};

inline bool replacement_blocks_ground(const ReplacementMember& member)
{
    return member.role == PlacementRole::Frontline && member.reliable_blocker;
}

inline void register_egir_replacement_head(std::vector<ReplacementMember>& field, BoardCell home)
{
    const auto has_egir = [](const auto& member) {
        return std::ranges::find(member.pacts, "阿戈尔") != member.pacts.end();
    };
    const auto [col, row] = home;
    const auto head = std::ranges::find_if(field, [&](const auto& member) {
        return member.grid_cell == BoardCell { col + 1, row } && member.facing == 'E' &&
               replacement_blocks_ground(member) && has_egir(member);
    });
    if (head != field.end() && std::ranges::any_of(field, [&](const auto& member) {
            return member.grid_cell == BoardCell { col + 2, row } && has_egir(member);
        })) {
        head->egir_defended_head_priority = egir_output_priority(head->name);
    }
}

// Cells come from a camera-registered field snapshot. These memberships are
// predicted terrain routes, not observations of a particular enemy's path.
inline bool register_replacement_routes(
    std::vector<ReplacementMember>& field,
    const std::vector<GridPlacementMember>& grid,
    const std::vector<DeploymentLane>& lanes,
    const std::string& map_id = {},
    bool boss_phase = false)
{
    for (auto& unit : field) {
        unit.route_membership_registered = false;
        unit.terrain_routes.clear();
        unit.terrain_route_progress.clear();
        unit.grid_cell.reset();
        unit.ranged_only_cell = false;
        unit.facing = '\0';
    }
    if (field.empty() || field.size() != grid.size() || lanes.empty()) {
        return false;
    }
    std::set<BoardCell> cells;
    std::set<std::string> route_ids;
    for (const auto& lane : lanes) {
        if (lane.id.empty() || lane.path.size() < 2 || !route_ids.insert(lane.id).second) {
            return false;
        }
    }
    for (size_t index = 0; index < grid.size(); ++index) {
        if (grid[index].name != field[index].name || grid[index].col < 0 || grid[index].col > 10 ||
            grid[index].row < 0 || grid[index].row > 4 || !cells.emplace(grid[index].col, grid[index].row).second) {
            return false;
        }
    }
    for (size_t index = 0; index < grid.size(); ++index) {
        auto& unit = field[index];
        unit.route_membership_registered = true;
        unit.grid_cell = BoardCell { grid[index].col, grid[index].row };
        unit.ranged_only_cell = !map_id.empty() &&
                                terrain_allows_deployment(map_id, *unit.grid_cell, false, boss_phase) &&
                                !terrain_allows_deployment(map_id, *unit.grid_cell, true, boss_phase);
        unit.facing = grid[index].facing;
        for (const auto& lane : lanes) {
            const auto step =
                std::find(lane.path.begin(), lane.path.end(), BoardCell { grid[index].col, grid[index].row });
            if (step != lane.path.end()) {
                unit.terrain_routes.push_back(lane.id);
                unit.terrain_route_progress.emplace(lane.id, static_cast<size_t>(step - lane.path.begin()));
            }
        }
    }
    return true;
}

inline bool screened_replacement_cell(const ReplacementMember& outgoing, const std::vector<ReplacementMember>& field)
{
    if (!outgoing.route_membership_registered) {
        return !replacement_blocks_ground(outgoing);
    }
    for (const auto& lane : outgoing.terrain_routes) {
        const auto target = outgoing.terrain_route_progress.find(lane);
        if (target == outgoing.terrain_route_progress.end()) {
            return false;
        }
        const bool covered = std::any_of(field.begin(), field.end(), [&](const auto& blocker) {
            const auto step = blocker.terrain_route_progress.find(lane);
            return replacement_blocks_ground(blocker) && blocker.route_membership_registered &&
                   step != blocker.terrain_route_progress.end() && step->second < target->second;
        });
        if (!covered) {
            return false;
        }
    }
    return true;
}

// An off-route healer must still reach an ally that holds an enemy route.
// Unknown geometry is distinct from a registered target with no coverage.
inline std::optional<bool> healer_replacement_covers_frontline(
    const ReplacementMember& incoming,
    const ReplacementMember& outgoing,
    const std::vector<ReplacementMember>& field)
{
    if (incoming.role != PlacementRole::Healer || incoming.healer_range.empty() || !outgoing.grid_cell) {
        return std::nullopt;
    }
    if (!screened_replacement_cell(outgoing, field)) {
        return false;
    }
    const auto [col, row] = *outgoing.grid_cell;
    return std::ranges::any_of(field, [&](const auto& target) {
        if (!target.grid_cell || target.grid_cell == outgoing.grid_cell || target.terrain_routes.empty() ||
            !replacement_blocks_ground(target) || (!target.accepts_direct_healing && !incoming.provides_regeneration)) {
            return false;
        }
        const auto [target_col, target_row] = *target.grid_cell;
        for (const char facing : { 'E', 'N', 'S', 'W' }) {
            if (grid_range_covers(col, row, facing, target_col, target_row, incoming.healer_range)) {
                return true;
            }
        }
        return false;
    });
}

inline bool
    replacement_healer_covers_ally(const ReplacementMember& healer, const std::vector<ReplacementMember>& lineup)
{
    return healer.role == PlacementRole::Healer && healer.grid_cell &&
           std::ranges::any_of(lineup, [&](const auto& ally) {
               return ally.grid_cell && ally.grid_cell != healer.grid_cell && ally.role != PlacementRole::Healer &&
                      (ally.accepts_direct_healing || healer.provides_regeneration) &&
                      grid_range_covers(
                          healer.grid_cell->first,
                          healer.grid_cell->second,
                          healer.facing,
                          ally.grid_cell->first,
                          ally.grid_cell->second,
                          healer.healer_range);
           });
}

struct ReplacementChoice
{
    bool found = false;
    std::string incoming;
    std::string outgoing;
    int x = -1;
    int y = -1;
    int improvement = 0;
    bool restores_strategy_core = false;
    bool heals_frontline = false;
    int boss_attack_weight_gain = 0;
    char boss_attack_facing = '\0';
    char air_attack_facing = '\0';
    int air_exit_gain = 0;
    int air_approach_gain = 0;
    char lineup_facing = '\0';
    int air_exit_backup_gain = 0;
};

inline bool owned_reinforcement_reserves_receiver(const ReplacementChoice& owned, const ReplacementChoice& offer)
{
    return owned.found && offer.found && owned.improvement >= offer.improvement && owned.outgoing == offer.outgoing &&
           owned.x == offer.x && owned.y == offer.y && (!offer.heals_frontline || owned.heals_frontline) &&
           (!offer.restores_strategy_core || owned.restores_strategy_core);
}

struct ReplacementGrowthGeometry
{
    GridPlacementCell receiver;
    std::vector<GridPlacementMember> neighbors;
    std::size_t outgoing_index;
};

inline std::optional<ReplacementGrowthGeometry>
    replacement_growth_geometry(const std::vector<ReplacementMember>& field, const ReplacementChoice& choice)
{
    std::vector<GridPlacementMember> neighbors;
    std::set<BoardCell> occupied;
    std::optional<std::size_t> outgoing_index;
    for (std::size_t index = 0; index < field.size(); ++index) {
        const auto& member = field[index];
        if (!member.route_membership_registered || !member.grid_cell || !occupied.insert(*member.grid_cell).second) {
            return std::nullopt;
        }
        // Two copies can share a name, but only one body occupies the
        // registered screen point selected for this replacement.
        if (member.x == choice.x && member.y == choice.y) {
            if (member.name != choice.outgoing || outgoing_index) {
                return std::nullopt;
            }
            outgoing_index = index;
            continue;
        }
        const auto [col, row] = *member.grid_cell;
        neighbors.push_back({ col, row, member.role, member.name, member.facing, true, member.pacts });
    }
    if (!outgoing_index) {
        return std::nullopt;
    }
    const auto [col, row] = *field[*outgoing_index].grid_cell;
    return ReplacementGrowthGeometry { { col, row, choice.x, choice.y }, std::move(neighbors), *outgoing_index };
}

struct ReplacementBossTargets
{
    std::span<const BoardCell> opening;
    std::span<const BoardCell> waypoints;
    bool preparation = false;
    std::span<const BoardCell> estimated_core;
};

struct ReplacementBossAttack
{
    int weight = 0;
    char facing = '\0';
};

// Compare two bodies at the same registered cell. One facing must cover the
// projected opening and route points. This is a basic attack opportunity,
// without inferred armour, time spent at a waypoint, or skill uptime.
inline ReplacementBossAttack replacement_boss_attack(
    const ReplacementMember& member,
    BoardCell cell,
    const ReplacementBossTargets& boss,
    char preferred_facing)
{
    const size_t samples = static_cast<size_t>(!boss.opening.empty()) + boss.waypoints.size() +
                           static_cast<size_t>(!boss.estimated_core.empty());
    if (samples == 0 || member.boss_basic_attack_weight <= 0 || member.boss_basic_range.empty()) {
        return {};
    }
    int most_covered = 0;
    int least_covered = static_cast<int>(samples);
    char best_facing = '\0';
    for (const char facing : { 'E', 'N', 'S', 'W' }) {
        const auto covers = [&](BoardCell target) {
            return cell == target || grid_range_covers(
                                         cell.first,
                                         cell.second,
                                         facing,
                                         target.first,
                                         target.second,
                                         member.boss_basic_range);
        };
        const int covered = static_cast<int>(std::ranges::any_of(boss.opening, covers)) +
                            static_cast<int>(std::ranges::count_if(boss.waypoints, covers)) +
                            static_cast<int>(std::ranges::any_of(boss.estimated_core, covers));
        least_covered = std::min(least_covered, covered);
        if (covered > most_covered || (covered == most_covered && facing == preferred_facing)) {
            most_covered = covered;
            best_facing = facing;
        }
    }
    return { member.boss_basic_attack_weight * most_covered / static_cast<int>(samples),
             most_covered > least_covered ? best_facing : '\0' };
}

inline int replacement_boss_promotion_attack_gain(
    const ReplacementMember& current,
    const ReplacementMember& promoted,
    const ReplacementBossTargets& boss)
{
    if (current.name != promoted.name || !current.grid_cell || !current.route_membership_registered ||
        !current.boss_basic_output_known || !promoted.boss_basic_output_known) {
        return 0;
    }
    return std::max(
        0,
        replacement_boss_attack(promoted, *current.grid_cell, boss, current.facing).weight -
            replacement_boss_attack(current, *current.grid_cell, boss, current.facing).weight);
}

using ReplacementLineup = std::vector<std::string>;
using ReplacementExchange = std::tuple<std::string, std::string, bool, std::string, bool>;
using ReplacementHistory = std::map<ReplacementExchange, int>;
inline constexpr int ReplacementTierValue = 120;

inline std::optional<ReplacementExchange> replacement_exchange(
    const std::string& primary,
    const ReplacementMember& incoming,
    const ReplacementMember& outgoing)
{
    if (!incoming.single_elite_form || !outgoing.single_elite_form) {
        return std::nullopt;
    }
    return ReplacementExchange { primary,
                                 incoming.name,
                                 *incoming.single_elite_form,
                                 outgoing.name,
                                 *outgoing.single_elite_form };
}

inline ReplacementLineup replacement_lineup_identity(const std::vector<ReplacementMember>& field)
{
    ReplacementLineup names;
    names.reserve(field.size());
    for (const auto& unit : field) {
        names.push_back(unit.name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

// Missing preview or destination registration is local to this round.
// Source movement and facing changes alone do not alter the vacant receiver's neighborhood.
inline std::optional<std::string> spatial_preview_failure_key(
    const std::string& map_context,
    int round,
    const DeploymentStep& step,
    const std::vector<GridPlacementMember>& field,
    const std::map<std::string, bool>& forms)
{
    if (map_context.empty() || round < 1 || step.kind != DeploymentStepKind::Move || !forms.contains(step.unit) ||
        step.to.first < 0 || step.to.first > 10 || step.to.second < 0 || step.to.second > 4) {
        return std::nullopt;
    }
    int sources = 0;
    std::set<std::string> neighbors;
    for (const auto& member : field) {
        if (member.name == step.unit) {
            if (BoardCell(member.col, member.row) != step.from) {
                return std::nullopt;
            }
            ++sources;
            continue;
        }
        if (BoardCell(member.col, member.row) == step.to) {
            return std::nullopt;
        }
        if (std::abs(member.col - step.to.first) <= 1 && std::abs(member.row - step.to.second) <= 1) {
            if (!forms.contains(member.name)) {
                return std::nullopt;
            }
            neighbors.insert(
                member.name + ":" + std::to_string(member.col) + "." + std::to_string(member.row) +
                (forms.at(member.name) ? ":elite" : ":initial"));
        }
    }
    if (sources != 1) {
        return std::nullopt;
    }
    std::string key = "spatial-preview-v1:" + map_context + ":" + std::to_string(round) + ":" + step.unit +
                      (forms.at(step.unit) ? ":elite:" : ":initial:") + std::to_string(step.to.first) + "." +
                      std::to_string(step.to.second);
    for (const auto& neighbor : neighbors) {
        key += "|" + neighbor;
    }
    return key;
}

// Validate every input against its projected pre-input field. This is a
// reachability filter only; runtime evidence must still verify each step.
inline bool spatial_sequence_admissible(
    const DeploymentSequence& sequence,
    std::vector<GridPlacementMember> field,
    const std::function<bool(const DeploymentStep&, const std::vector<GridPlacementMember>&)>& accepts)
{
    if (!sequence.complete || !accepts) {
        return false;
    }
    for (const auto& step : sequence.steps) {
        auto source = std::find_if(field.begin(), field.end(), [&](const auto& member) {
            return member.name == step.unit && BoardCell(member.col, member.row) == step.from;
        });
        if (source == field.end() || !accepts(step, field)) {
            return false;
        }
        if (step.kind == DeploymentStepKind::Swap) {
            auto other = std::find_if(field.begin(), field.end(), [&](const auto& member) {
                return member.name == step.displaced && BoardCell(member.col, member.row) == step.to;
            });
            if (other == field.end() || other == source) {
                return false;
            }
            other->col = step.from.first;
            other->row = step.from.second;
            other->facing = '\0';
        }
        else if (step.kind == DeploymentStepKind::Move && std::any_of(field.begin(), field.end(), [&](const auto& m) {
                     return BoardCell(m.col, m.row) == step.to;
                 })) {
            return false;
        }
        else if (step.kind == DeploymentStepKind::Face && step.from != step.to) {
            return false;
        }
        source->col = step.to.first;
        source->row = step.to.second;
        source->facing = step.facing;
    }
    return true;
}

// A distant recruit does not change the held source or target's local
// occlusion. Reconsider a failed spatial input only after a relevant change.
inline std::optional<std::string> spatial_action_failure_key(
    const std::string& map_context,
    const DeploymentStep& step,
    const std::vector<GridPlacementMember>& field,
    const std::map<std::string, bool>& forms)
{
    const auto valid = [](BoardCell cell) {
        return cell.first >= 0 && cell.first <= 10 && cell.second >= 0 && cell.second <= 4;
    };
    if (map_context.empty() || step.unit.empty() || !valid(step.from) || !valid(step.to) ||
        std::string("ENSW").find(step.facing) == std::string::npos) {
        return std::nullopt;
    }
    int sources = 0;
    std::set<std::string> neighbors;
    for (const auto& member : field) {
        sources += member.name == step.unit && BoardCell(member.col, member.row) == step.from;
        const auto near_endpoint = [&](BoardCell cell) {
            return std::abs(member.col - cell.first) <= 1 && std::abs(member.row - cell.second) <= 1;
        };
        if (!near_endpoint(step.from) && !near_endpoint(step.to)) {
            continue;
        }
        const auto form = forms.find(member.name);
        if (form == forms.end()) {
            return std::nullopt;
        }
        neighbors.insert(
            member.name + ":" + std::to_string(member.col) + "." + std::to_string(member.row) +
            (form->second ? ":elite:" : ":initial:") + (member.facing ? std::string(1, member.facing) : "unknown"));
    }
    if (sources != 1) {
        return std::nullopt;
    }
    auto key = "spatial-local-v2:" + map_context + ":" + std::to_string(static_cast<int>(step.kind)) + ":" + step.unit +
               ":" + std::to_string(step.from.first) + "." + std::to_string(step.from.second) + ">" +
               std::to_string(step.to.first) + "." + std::to_string(step.to.second) + ":" + step.facing + ":" +
               step.displaced;
    for (const auto& member : neighbors) {
        key += "|" + member;
    }
    return key;
}

// Failure to establish the receiver happens before the requested facing is
// entered. Changing E to S/N cannot repair that same camera/identity stage.
inline std::optional<std::string> spatial_receiver_failure_key(
    const std::string& map_context,
    const DeploymentStep& step,
    const std::vector<GridPlacementMember>& field,
    const std::map<std::string, bool>& forms)
{
    auto independent = step;
    independent.facing = 'E';
    auto key = spatial_action_failure_key(map_context, independent, field, forms);
    if (key) {
        *key = "spatial-receiver-v1:" + key->substr(std::string("spatial-local-v2:").size());
    }
    return key;
}

// A release onto a vacant tile can return directly to the unchanged board.
// Remember this only for that operator form, map phase and pair of cells.
inline std::optional<std::string>
    spatial_vacant_drop_failure_key(const std::string& map_context, const DeploymentStep& step, bool elite)
{
    if (map_context.empty() || step.kind != DeploymentStepKind::Move || step.from == step.to) {
        return std::nullopt;
    }
    return "spatial-drop-v1:" + map_context + ":" + step.unit + (elite ? ":elite:" : ":initial:") +
           std::to_string(step.from.first) + "." + std::to_string(step.from.second) + ">" +
           std::to_string(step.to.first) + "." + std::to_string(step.to.second);
}

// Two different operators failing the same preview under one geometry provide
// evidence about that placement type. The caller controls the geometry scope.
class DeploymentPreviewRejections
{
public:
    bool empty() const { return m_sources.empty(); }

    bool record(int round, const std::string& map, BoardCell cell, battle::LocationType type, const std::string& name)
    {
        if (map.empty() || name.empty() || round < 1) {
            return false;
        }
        auto& rejected = m_sources[{ round, map, cell, type }];
        rejected.insert(name);
        return rejected.size() >= 2;
    }

    bool rejected(int round, const std::string& map, BoardCell cell, battle::LocationType type) const
    {
        const auto found = m_sources.find({ round, map, cell, type });
        return found != m_sources.end() && found->second.size() >= 2;
    }

private:
    std::map<std::tuple<int, std::string, BoardCell, battle::LocationType>, std::set<std::string>> m_sources;
};

inline std::optional<std::string> replacement_receiver_geometry(
    BoardCell target,
    const std::vector<GridPlacementMember>& field,
    const std::map<std::string, bool>& forms)
{
    bool occupied = false;
    std::set<std::string> neighbors;
    for (const auto& member : field) {
        if (member.col == target.first && member.row == target.second) {
            occupied = true;
        }
        if (std::abs(member.col - target.first) > 1 || std::abs(member.row - target.second) > 1) {
            continue;
        }
        const auto form = forms.find(member.name);
        if (form == forms.end()) {
            return std::nullopt;
        }
        neighbors.insert(
            member.name + ":" + std::to_string(member.col) + "." + std::to_string(member.row) +
            (form->second ? ":elite" : ":initial"));
    }
    if (!occupied) {
        return std::nullopt;
    }
    auto key = std::to_string(target.first) + "." + std::to_string(target.second);
    for (const auto& member : neighbors) {
        key += "|" + member;
    }
    return key;
}

inline std::string replacement_target_failure_key(
    const std::string& map_id,
    const std::string& incoming,
    bool incoming_elite,
    int incoming_copies,
    const std::string& receiver_geometry)
{
    return "replacement-target:" + map_id + ":" + incoming + (incoming_elite ? ":elite:" : ":initial:") +
           std::to_string(incoming_copies) + ":" + receiver_geometry;
}

inline std::optional<std::string> replacement_target_failure_key(
    const std::string& map_id,
    const std::string& incoming,
    bool incoming_elite,
    int incoming_copies,
    BoardCell target,
    const std::vector<GridPlacementMember>& field,
    const std::map<std::string, bool>& forms)
{
    const auto geometry = replacement_receiver_geometry(target, field, forms);
    if (map_id.empty() || incoming.empty() || incoming_copies < 1 || !geometry) {
        return std::nullopt;
    }
    return replacement_target_failure_key(map_id, incoming, incoming_elite, incoming_copies, *geometry);
}

inline bool previously_rejected_replacement_preview(
    const std::set<std::string>& failed_actions,
    const DeploymentPreviewRejections& occupied_previews,
    int round,
    const std::string& map_context,
    BoardCell cell,
    const std::string& geometry,
    battle::LocationType placement,
    const std::string& incoming,
    bool incoming_elite,
    int incoming_copies)
{
    if (map_context.empty() || geometry.empty()) {
        return false;
    }
    const auto receiver = map_context + ":" + geometry;
    return failed_actions.contains(
               replacement_target_failure_key(map_context, incoming, incoming_elite, incoming_copies, geometry)) ||
           occupied_previews.rejected(round, receiver, cell, placement) ||
           occupied_previews.rejected(round - 1, receiver, cell, placement);
}

// There must be no same-name copy on the bench before the swap, otherwise
// observing that name there afterwards cannot prove this copy moved out.
// Homogeneous forms can be tracked by the verified receiver tile. Mixed
// forms require a per-body form ledger.
inline bool replacement_outgoing_identity_trackable(const OwnedOperator& owned, int field_copies)
{
    const auto forms = owned_form_counts(owned);
    return forms && field_copies > 0 && field_copies == forms->initial + forms->elite &&
           (forms->initial == 0 || forms->elite == 0);
}

inline bool elite_copy_available_for_replacement(const OwnedOperator& owned, int verified_field_copies)
{
    const auto forms = owned_form_counts(owned);
    return owned.deployed && verified_field_copies > 0 && forms && forms->initial == 0 &&
           forms->elite > verified_field_copies;
}

inline int replacement_primary_members(const std::vector<ReplacementMember>& field, const std::string& primary)
{
    std::set<std::string> distinct;
    for (const auto& member : field) {
        if (std::find(member.pacts.begin(), member.pacts.end(), primary) != member.pacts.end()) {
            distinct.insert(member.name);
        }
    }
    return static_cast<int>(distinct.size());
}

inline int replacement_preparation_adjacency_value(
    const std::vector<ReplacementMember>& field,
    const std::string& primary,
    const std::vector<std::string>& disabled)
{
    static const auto rules = pact_requirements();
    const auto rule = std::ranges::find(rules, primary, &PactRequirement::name);
    if (rule == rules.end() || rule->bench_counts || std::ranges::find(disabled, primary) != disabled.end()) {
        return 0;
    }
    const bool harmony = rule->core && std::ranges::find(disabled, "调和") == disabled.end() &&
                         replacement_primary_members(field, "调和") > 0;
    if (replacement_primary_members(field, primary) + harmony < rule->members) {
        return 0;
    }
    std::vector<GridPlacementMember> grid;
    grid.reserve(field.size());
    for (const auto& member : field) {
        if (!member.grid_cell) {
            return 0;
        }
        const auto [col, row] = *member.grid_cell;
        grid.push_back({ col, row, member.role, member.name, member.facing, true, member.pacts });
    }
    return primary_preparation_adjacency_value(grid, primary);
}

inline int replacement_lineup_value(
    const std::vector<ReplacementMember>& field,
    const std::string& primary,
    bool ordinary_wave = true)
{
    std::map<std::string, int> distinct_values;
    int egir_material = 0;
    int repeated_bodies = 0;
    int blockers = 0, ranged = 0, healers = 0;
    for (const auto& member : field) {
        const auto [distinct, first] = distinct_values.try_emplace(member.name, std::max(0, member.value));
        if (!first) {
            distinct->second = std::max(distinct->second, member.value);
            repeated_bodies += member.repeated_body_value;
        }
        if (primary == "阿戈尔" && member.egir_material_tier >= 1 && member.egir_material_tier <= 6 &&
            std::find(member.pacts.begin(), member.pacts.end(), primary) != member.pacts.end()) {
            // Every physical Egir body can extend consumption, including a
            // newly recruited distinct relay. Crediting only duplicates
            // wrongly favored a spare Skadi over the first dollkeeper.
            // Distinct-name activation is still counted separately below.
            // This is a placement preference, not an observed layer payout.
            egir_material += member.egir_material_tier * 350;
        }
        blockers += replacement_blocks_ground(member);
        ranged += member.role == PlacementRole::Ranged;
        healers += member.role == PlacementRole::Healer;
    }
    const bool regeneration = std::any_of(field.begin(), field.end(), [](const auto& member) {
        return member.role == PlacementRole::Healer && member.provides_regeneration;
    });
    const int healing_recipients = static_cast<int>(std::count_if(field.begin(), field.end(), [&](const auto& member) {
        return member.role != PlacementRole::Healer && (member.accepts_direct_healing || regeneration);
    }));
    // Sustain is more valuable when many allies can use it. This remains a
    // composition score, not a mandatory healer rule or a claim of coverage.
    const int sustain = healers > 0 && healing_recipients > 0 ? 700 + healing_recipients * 400 : 0;
    // A fast-shot sniper can focus drones even while ground enemies occupy
    // the blockers. Count the role once, independently of ranged population.
    const int air_priority =
        ordinary_wave && std::ranges::any_of(field, &ReplacementMember::prioritizes_airborne) ? 1400 : 0;
    int value = std::min(blockers, 2) * 800 + std::min(ranged, 2) * 900 + sustain + air_priority;
    for (const auto& [name, strength] : distinct_values) {
        value += strength;
    }
    const bool harmony = std::any_of(field.begin(), field.end(), [](const auto& unit) {
        return std::find(unit.pacts.begin(), unit.pacts.end(), "调和") != unit.pacts.end();
    });
    const int distinct_primary = replacement_primary_members(field, primary);
    const int primary_members = distinct_primary + (harmony ? 1 : 0);
    static const auto rules = pact_requirements();
    const auto rule = std::find_if(rules.begin(), rules.end(), [&](const auto& item) { return item.name == primary; });
    // The additional core effect requires literal distinct members. Harmony
    // contributes to base activation, never to this six-member condition.
    // This is a composition preference, not a damage or survival forecast;
    // a sufficiently valuable role repair may still outweigh the milestone.
    const int advanced =
        rule != rules.end() && rule->core && rule->advanced_members > 0 && distinct_primary >= rule->advanced_members
            ? 2400
            : 0;
    return value + repeated_bodies + primary_members * 400 + (primary_members >= 3 ? 5000 + egir_material : 0) +
           advanced;
}

inline PreparationPolicy
    replacement_lineup_policy(PreparationPolicy context, const std::vector<ReplacementMember>& lineup)
{
    std::set<std::string> deployed;
    for (const auto& unit : lineup) {
        deployed.insert(unit.name);
        // A hypothetical offer contributes one initial body to this lineup.
        context.owned.try_emplace(unit.name, OwnedOperator { 1, false, true });
    }
    for (auto& [name, owned] : context.owned) {
        owned.deployed = deployed.contains(name);
    }
    // Compare prospective lineups using their own fielded support members.
    context.support_pacts = planning_support_pacts(context, {}, operator_pacts());
    return context;
}

inline int replacement_support_pact_value(
    const std::vector<ReplacementMember>& field,
    const std::vector<std::string>& supports,
    const std::vector<std::string>& disabled)
{
    int value = 0;
    for (const auto& rule : pact_requirements()) {
        if (rule.core || rule.bench_counts ||
            std::find(supports.begin(), supports.end(), rule.name) == supports.end() ||
            std::find(disabled.begin(), disabled.end(), rule.name) != disabled.end()) {
            continue;
        }
        const int distinct = replacement_primary_members(field, rule.name);
        value += std::min(distinct, rule.members) * 400;
        if (distinct >= rule.members) {
            value += 1600;
        }
    }
    return value;
}

inline int kjerag_replacement_freeze_value(const PreparationPolicy& lineup_policy)
{
    if (!kjerag_freeze_pair_available(lineup_policy, true)) {
        return 0;
    }
    // Keep the native freeze pair. Credit an additional source on a verified
    // geared body while there are waves left to grow. No trigger count is known.
    const auto verified_ice_sources = std::ranges::count_if(lineup_policy.kjerag_ice_carriers, [&](const auto& name) {
        const auto unit = lineup_policy.owned.find(name);
        return unit != lineup_policy.owned.end() && unit->second.deployed;
    });
    return 1800 + 600 * static_cast<int>(verified_ice_sources);
}

inline ReplacementMember replacement_member_at(const ReplacementMember& incoming, const ReplacementMember& receiver)
{
    auto placed = incoming;
    placed.x = receiver.x;
    placed.y = receiver.y;
    placed.route_membership_registered = receiver.route_membership_registered;
    placed.terrain_routes = receiver.terrain_routes;
    placed.terrain_route_progress = receiver.terrain_route_progress;
    placed.grid_cell = receiver.grid_cell;
    placed.ranged_only_cell = receiver.ranged_only_cell;
    return placed;
}

inline bool replacement_lane_pressure_requires_reserve(const PreparationPolicy& policy)
{
    return policy.current_life > 0 && policy.last_round_life_loss > 0 && policy.earlier_round_life_loss > 0 &&
           policy.current_life <= policy.last_round_life_loss + policy.earlier_round_life_loss;
}

inline bool replacement_lane_pressure_requires_healing(const PreparationPolicy& policy)
{
    return !policy.boss_preparation && policy.current_life > 0 &&
           policy.current_life <= std::max(policy.last_round_life_loss, policy.earlier_round_life_loss);
}

inline bool replacement_requires_lane_healing(const PreparationPolicy& policy, const DeploymentReview& before)
{
    if (policy.boss_preparation) {
        return false;
    }
    return replacement_lane_pressure_requires_healing(policy) ||
           (before.complete && std::ranges::any_of(before.lanes, [&](const auto& lane) {
                // A single body can hold together multiple routes. Losing
                // its coverage is significant even with a healthy life total.
                return lane.healers.size() == 1 &&
                       std::ranges::count_if(before.lanes, [&](const auto& other) {
                           return other.healers == lane.healers;
                       }) >= 2;
            }));
}

inline bool replacement_preserves_lane_healing(const DeploymentReview& before, const DeploymentReview& after)
{
    if (!before.complete || !after.complete) {
        return true;
    }
    return std::ranges::none_of(before.lanes, [&](const auto& previous) {
        const auto lane = std::ranges::find(after.lanes, previous.lane, &LaneCoverage::lane);
        return !previous.healers.empty() && lane != after.lanes.end() && lane->healers.empty();
    });
}

inline bool replacement_preserves_gate_guard(const DeploymentReview& before, const DeploymentReview& after)
{
    if (!before.complete || !after.complete) {
        return true;
    }
    return std::ranges::none_of(before.lanes, [&](const auto& previous) {
        const auto lane = std::ranges::find(after.lanes, previous.lane, &LaneCoverage::lane);
        return previous.has_single_block_gate_guard && lane != after.lanes.end() && !lane->has_single_block_gate_guard;
    });
}

inline bool replacement_preserves_pressured_lanes(const DeploymentReview& before, const DeploymentReview& after)
{
    if (!before.complete || !after.complete) {
        return true;
    }
    for (const auto& previous : before.lanes) {
        const auto lane = std::ranges::find(after.lanes, previous.lane, &LaneCoverage::lane);
        if (!previous.has_supported_reserve || lane == after.lanes.end() || lane->has_supported_reserve ||
            lane->block_capacity >= previous.block_capacity) {
            continue;
        }
        // Compare fire at contact against the amount of blocking lost. This
        // is a formation proxy, not a prediction of kills or wave survival.
        if (before.weakest_lane_attack_weight > after.weakest_lane_attack_weight || lane->block_capacity < 1 ||
            1LL * lane->engagement_attack_weight * lane->block_capacity <
                1LL * previous.engagement_attack_weight * previous.block_capacity) {
            return false;
        }
    }
    return true;
}

inline bool replacement_preserves_ground_hold(const DeploymentReview& before, const DeploymentReview& after)
{
    if (!before.complete || !after.complete || before.balanced_block_capacity <= 0) {
        return true;
    }
    // Losing more than a quarter of the shared blocking budget needs more
    // fire at contact. A second operator counted on both lanes is still one body.
    if (4LL * after.balanced_block_capacity >= 3LL * before.balanced_block_capacity) {
        return true;
    }
    return after.balanced_block_capacity > 0 && after.weakest_lane_attack_weight > before.weakest_lane_attack_weight &&
           1LL * after.balanced_block_capacity * after.weakest_lane_attack_weight >=
               1LL * before.balanced_block_capacity * before.weakest_lane_attack_weight;
}

inline bool replacement_preserves_first_contact(const DeploymentReview& before, const DeploymentReview& after)
{
    if (!before.complete || !after.complete) {
        return true;
    }
    return std::ranges::none_of(before.lanes, [&](const auto& previous) {
        const auto lane = std::ranges::find(after.lanes, previous.lane, &LaneCoverage::lane);
        if (lane == after.lanes.end() || lane->first_block_capacity >= previous.first_block_capacity ||
            lane->block_capacity >= previous.block_capacity ||
            lane->supported_reserve_block_capacity > previous.supported_reserve_block_capacity) {
            return false;
        }
        // Capacity shared or added elsewhere does not repair this contact.
        // Credit extra fire only if it reaches the weakened lane itself.
        return lane->engagement_attack_weight <= previous.engagement_attack_weight ||
               1LL * lane->first_block_capacity * lane->engagement_attack_weight <
                   1LL * previous.first_block_capacity * previous.engagement_attack_weight;
    });
}

inline int replacement_first_gate_guard_value(const DeploymentReview& before, const DeploymentReview& after)
{
    if (!before.complete || !after.complete || after.balanced_block_capacity < before.balanced_block_capacity ||
        4LL * after.weakest_lane_attack_weight < 3LL * before.weakest_lane_attack_weight ||
        !replacement_preserves_first_contact(before, after)) {
        return 0;
    }
    if (std::ranges::any_of(before.lanes, &LaneCoverage::has_single_block_gate_guard)) {
        return 0;
    }
    constexpr int first_gate_guard_value = 1500;
    return std::ranges::any_of(after.lanes, &LaneCoverage::has_single_block_gate_guard) ? first_gate_guard_value : 0;
}

inline int replacement_vacant_gate_guard_value(
    const DeploymentReview& before,
    const DeploymentReview& current,
    std::vector<DeploymentUnit> units,
    const std::vector<DeploymentLane>& lanes,
    const std::vector<BoardCell>& buildable,
    const std::vector<BoardCell>& ground_cells)
{
    const int current_value = replacement_first_gate_guard_value(before, current);
    if (current_value > 0 || !current.complete ||
        std::ranges::any_of(before.lanes, &LaneCoverage::has_single_block_gate_guard)) {
        return current_value;
    }
    // A normal replacement lands on an occupied receiver first. A confirmed
    // vacant gate tile can then be filled by the formation pass.
    std::set<BoardCell> checked;
    for (const auto& lane : lanes) {
        if (lane.path.size() < 3) {
            continue;
        }
        const auto gate = lane.path[lane.path.size() - 2];
        if (!checked.insert(gate).second || std::ranges::find(ground_cells, gate) == ground_cells.end() ||
            std::ranges::find(units, gate, &DeploymentUnit::cell) != units.end()) {
            continue;
        }
        for (auto& unit : units) {
            if (!unit.frontline || !unit.holds_position || unit.healer || !unit.movable || unit.block_count != 1) {
                continue;
            }
            const auto from = unit.cell;
            unit.cell = gate;
            const auto projected = review_deployment(units, lanes, buildable);
            unit.cell = from;
            if (projected.exposed_support_units > current.exposed_support_units ||
                !replacement_preserves_lane_healing(current, projected) ||
                !replacement_preserves_first_contact(current, projected)) {
                continue;
            }
            if (const int gain = replacement_first_gate_guard_value(before, projected); gain > 0) {
                return gain;
            }
        }
    }
    return 0;
}

inline int replacement_ground_reinforcement_value(const DeploymentReview& before, const DeploymentReview& after)
{
    if (!before.complete || !after.complete || after.balanced_block_capacity <= before.balanced_block_capacity ||
        after.unique_route_block_capacity <= before.unique_route_block_capacity ||
        after.weakest_lane_attack_weight <= 0 ||
        4LL * after.weakest_lane_attack_weight < 3LL * before.weakest_lane_attack_weight) {
        return 0;
    }
    const bool reinforced_covered_contact = std::ranges::any_of(after.lanes, [&](const auto& lane) {
        const auto previous = std::ranges::find(before.lanes, lane.lane, &LaneCoverage::lane);
        return previous != before.lanes.end() && !lane.healers.empty() &&
               (lane.first_block_capacity > previous->first_block_capacity ||
                lane.supported_reserve_block_capacity > previous->supported_reserve_block_capacity);
    });
    // A shared path improvement can add real blocking to both lanes, but
    // the new physical capacity only scores once. This is a lineup preference.
    constexpr int value_per_block = 1500;
    return reinforced_covered_contact
               ? value_per_block * std::min(2, after.unique_route_block_capacity - before.unique_route_block_capacity)
               : 0;
}

inline AirRouteCoverage replacement_air_coverage(const std::vector<ReplacementMember>& lineup, const AirRoutes& routes)
{
    std::vector<DeploymentUnit> shooters;
    for (const auto& member : lineup) {
        if (member.grid_cell && member.facing && member.air_attack_weight > 0) {
            shooters.push_back(
                { .id = member.name,
                  .cell = *member.grid_cell,
                  .facing = member.facing,
                  .damage_output = true,
                  .range_known = true,
                  .local_range = member.air_attack_range,
                  .basic_attack_weight = member.air_attack_weight,
                  .can_attack_air = true });
        }
    }
    return review_air_routes(shooters, routes);
}

// Compare the resulting lineups, rather than selling a low-tier unit merely
// because a higher-tier one exists. Keep an activated core and the last known
// blocker of each lane. Unknown poses may contribute to value but are never
// selected as executable outgoing targets.
inline ReplacementChoice choose_replacement(
    const std::string& primary,
    const std::vector<ReplacementMember>& field,
    const std::vector<ReplacementMember>& bench,
    const std::set<std::tuple<std::string, std::string, int, int>>& blocked = {},
    const std::function<std::optional<int>(const std::vector<ReplacementMember>&)>& evaluate = {},
    const std::set<ReplacementLineup>& visited_lineups = {},
    const std::vector<std::string>& disabled_pacts = {},
    const ReplacementHistory& completed_exchanges = {},
    const ReplacementBossTargets& boss = {},
    const std::set<std::tuple<std::string, int, int>>& rejected_previews = {},
    const std::function<bool(const ReplacementMember&, const ReplacementMember&)>& preview_unavailable = {},
    bool activate_primary_only = false,
    const AirRoutes& air_routes = {},
    bool compare_lineup_facing = false)
{
    ReplacementChoice best;
    if (primary.empty() || field.empty() || field.size() > 16 || bench.size() > 10) {
        return best;
    }
    // Context-dependent growth/support values must be recomputed for each
    // complete lineup. Reusing a benched helper's current-context score can
    // make A -> B and B -> A both look profitable without any new evidence.
    const bool boss_targets_known = !boss.opening.empty() || !boss.waypoints.empty();
    const bool ordinary_wave = !boss.preparation && !boss_targets_known;
    const auto value = [&](const auto& lineup) -> std::optional<int> {
        return evaluate ? evaluate(lineup) : std::optional(replacement_lineup_value(lineup, primary, ordinary_wave));
    };
    const auto baseline = value(field);
    if (!baseline) {
        return best;
    }
    std::tuple<bool, bool, int> best_rank {};
    const int strategy_cores = static_cast<int>(
        std::count_if(field.begin(), field.end(), [](const auto& unit) { return unit.strategy_core; }));
    const auto activation_members = [&](const auto& lineup) {
        const bool harmony = std::ranges::find(disabled_pacts, "调和") == disabled_pacts.end() &&
                             replacement_primary_members(lineup, "调和") > 0;
        return replacement_primary_members(lineup, primary) + (harmony ? 1 : 0);
    };
    const int members = activation_members(field);
    const bool field_has_healer =
        std::ranges::any_of(field, [](const auto& unit) { return unit.role == PlacementRole::Healer; });
    int preserve_advanced = 0;
    if (boss_targets_known) {
        static const auto requirements = pact_requirements();
        const auto rule = std::ranges::find(requirements, primary, &PactRequirement::name);
        if (rule != requirements.end() && rule->advanced_members > 0 &&
            replacement_primary_members(field, primary) >= rule->advanced_members) {
            preserve_advanced = rule->advanced_members;
        }
    }
    const auto blockers = [](const auto& lineup, bool lower) {
        return std::count_if(lineup.begin(), lineup.end(), [&](const auto& unit) {
            return replacement_blocks_ground(unit) && unit.y >= 0 && (unit.y > 335) == lower;
        });
    };
    const auto upper = blockers(field, false), lower = blockers(field, true);
    const bool routes_registered =
        std::all_of(field.begin(), field.end(), [](const auto& unit) { return unit.route_membership_registered; });
    const bool consider_air = ordinary_wave && primary != "阿戈尔" && routes_registered && !air_routes.empty();
    const auto air_before = consider_air ? replacement_air_coverage(field, air_routes) : AirRouteCoverage {};
    std::set<std::string> intercepted_routes;
    for (const auto& unit : field) {
        if (replacement_blocks_ground(unit) && unit.route_membership_registered) {
            intercepted_routes.insert(unit.terrain_routes.begin(), unit.terrain_routes.end());
        }
    }
    for (const auto& incoming : bench) {
        if (incoming.name.empty()) {
            continue;
        }
        const bool returning =
            std::ranges::none_of(field, [&](const auto& unit) { return unit.name == incoming.name; }) &&
            std::ranges::any_of(visited_lineups, [&](const auto& lineup) {
                return std::ranges::binary_search(lineup, incoming.name);
            });
        for (size_t index = 0; index < field.size(); ++index) {
            const auto& outgoing = field[index];
            if (!outgoing.replaceable || (outgoing.strategy_core && strategy_cores <= 1) ||
                (incoming.melee_only && outgoing.ranged_only_cell) || outgoing.name == incoming.name ||
                outgoing.x < 180 || outgoing.x >= 1000 || outgoing.y < 160 || outgoing.y >= 495 ||
                blocked.contains({ incoming.name, outgoing.name, outgoing.x, outgoing.y }) ||
                (preview_unavailable && preview_unavailable(incoming, outgoing))) {
                continue;
            }
            if (ordinary_wave && primary == "阿戈尔" && members >= 3 && outgoing.egir_defended_head_priority > 0 &&
                (egir_output_priority(incoming.name) <= outgoing.egir_defended_head_priority ||
                 !replacement_blocks_ground(incoming) ||
                 std::ranges::find(incoming.pacts, primary) == incoming.pacts.end())) {
                continue;
            }
            const auto healing = healer_replacement_covers_frontline(incoming, outgoing, field);
            if ((healing && !*healing) ||
                (needs_screened_position(incoming.name) && !screened_replacement_cell(outgoing, field))) {
                continue;
            }
            // A bench guard cannot inherit an arbitrary rear support tile.
            // Require a registered interception cell before attempting the
            // drag; the held green gate still verifies actual buildability.
            if (replacement_blocks_ground(incoming) && !replacement_blocks_ground(outgoing) &&
                (!outgoing.route_membership_registered || outgoing.terrain_routes.empty())) {
                continue;
            }
            auto proposed = field;
            proposed[index] = replacement_member_at(incoming, outgoing);
            char air_facing = '\0';
            int air_exit_gain = 0, air_approach_gain = 0, air_exit_backup_gain = 0;
            if (consider_air && (incoming.air_attack_weight > 0 || outgoing.air_attack_weight > 0)) {
                const auto without_aim = replacement_air_coverage(proposed, air_routes);
                auto air_after = without_aim;
                if (incoming.air_attack_weight > 0 && incoming.role == PlacementRole::Ranged) {
                    const auto rank_air = [](const AirRouteCoverage& coverage) {
                        return std::tuple(
                            coverage.uncovered_exits,
                            coverage.uncovered_approaches,
                            coverage.exits_without_backup,
                            -coverage.weakest_sampled_attack_weight,
                            -coverage.total_sampled_attack_weight);
                    };
                    for (const char facing : std::string_view("ESWN")) {
                        proposed[index].facing = facing;
                        const auto candidate_air = replacement_air_coverage(proposed, air_routes);
                        if (!air_facing || rank_air(candidate_air) < rank_air(air_after)) {
                            air_after = candidate_air;
                            air_facing = facing;
                        }
                    }
                }
                air_exit_gain = air_before.uncovered_exits - air_after.uncovered_exits;
                air_approach_gain = air_before.uncovered_approaches - air_after.uncovered_approaches;
                air_exit_backup_gain = air_before.exits_without_backup - air_after.exits_without_backup;
                // Also pin the direction if the new shooter must aim to
                // preserve coverage the outgoing unit supplied.
                const bool needs_aim = air_after.uncovered_exits < without_aim.uncovered_exits ||
                                       air_after.uncovered_approaches < without_aim.uncovered_approaches ||
                                       air_after.exits_without_backup < without_aim.exits_without_backup;
                air_facing = needs_aim ? air_facing : '\0';
                proposed[index].facing = air_facing ? air_facing : incoming.facing;
            }
            if (!visited_lineups.empty() && visited_lineups.contains(replacement_lineup_identity(proposed))) {
                continue;
            }
            const int projected_members = activation_members(proposed);
            const bool activates_primary = members < 3 && projected_members >= 3;
            if (activate_primary_only && !activates_primary) {
                continue;
            }
            const bool opens_route =
                std::any_of(intercepted_routes.begin(), intercepted_routes.end(), [&](const auto& route) {
                    return std::none_of(proposed.begin(), proposed.end(), [&](const auto& unit) {
                        return replacement_blocks_ground(unit) && unit.route_membership_registered &&
                               std::find(unit.terrain_routes.begin(), unit.terrain_routes.end(), route) !=
                                   unit.terrain_routes.end();
                    });
                });
            if ((members >= 3 && projected_members < 3) ||
                (preserve_advanced > 0 && replacement_primary_members(proposed, primary) < preserve_advanced) ||
                opens_route ||
                (!routes_registered &&
                 ((upper > 0 && blockers(proposed, false) == 0) || (lower > 0 && blockers(proposed, true) == 0)))) {
                continue;
            }
            const auto incoming_boss_attack =
                boss_targets_known && outgoing.grid_cell && incoming.boss_basic_output_known
                    ? replacement_boss_attack(incoming, *outgoing.grid_cell, boss, outgoing.facing)
                    : ReplacementBossAttack {};
            const int boss_attack_gain =
                boss_targets_known && outgoing.grid_cell && incoming.boss_basic_output_known &&
                        outgoing.boss_basic_output_known
                    ? incoming_boss_attack.weight -
                          replacement_boss_attack(outgoing, *outgoing.grid_cell, boss, outgoing.facing).weight
                    : 0;
            const bool restores_core = incoming.strategy_core && strategy_cores == 0;
            // Generic lineup value alone cannot justify giving up known
            // boss coverage at the exchange cell.
            if (boss_attack_gain < 0 && !restores_core && !activates_primary &&
                (field_has_healer || !healing.value_or(false))) {
                continue;
            }
            // An occupied slot can lose its only working sustain before a
            // different receiver ever accepts the benched healer. Value the
            // registered coverage that survives this one exchange.
            const bool loses_healing = ordinary_wave && incoming.role != PlacementRole::Healer &&
                                       replacement_healer_covers_ally(outgoing, field) &&
                                       std::ranges::none_of(proposed, [&](const auto& unit) {
                                           return replacement_healer_covers_ally(unit, proposed);
                                       });
            if (boss_targets_known && outgoing.role == PlacementRole::Healer && boss_attack_gain <= 0 &&
                std::ranges::none_of(proposed, [](const auto& unit) { return unit.role == PlacementRole::Healer; })) {
                continue;
            }
            constexpr int registered_sustain_value = 400;
            auto candidate_value = value(proposed);
            char lineup_facing = '\0';
            // Try the recruit's facing in the actual receiver before asking
            // the spatial plan to spend a turn on the current occupant.
            if (compare_lineup_facing && evaluate && ordinary_wave && primary != "阿戈尔" && routes_registered &&
                outgoing.grid_cell && incoming.single_elite_form && incoming.role == PlacementRole::Ranged &&
                !air_facing && (!candidate_value || *candidate_value <= *baseline + ReplacementTierValue)) {
                const auto original_air =
                    consider_air ? replacement_air_coverage(proposed, air_routes) : AirRouteCoverage {};
                for (const char facing : std::string_view("ESWN")) {
                    proposed[index].facing = facing;
                    if (consider_air) {
                        const auto aimed_air = replacement_air_coverage(proposed, air_routes);
                        if (aimed_air.uncovered_exits > original_air.uncovered_exits ||
                            aimed_air.uncovered_approaches > original_air.uncovered_approaches ||
                            aimed_air.exits_without_backup > original_air.exits_without_backup ||
                            aimed_air.weakest_sampled_attack_weight < original_air.weakest_sampled_attack_weight) {
                            continue;
                        }
                    }
                    const auto aimed_value = value(proposed);
                    if (aimed_value && (!candidate_value || *aimed_value > *candidate_value)) {
                        candidate_value = aimed_value;
                        lineup_facing = facing;
                    }
                }
            }
            if (!candidate_value) {
                continue;
            }
            constexpr int air_exit_value = 1800, air_approach_value = 650, air_exit_backup_value = 550;
            const int improvement = *candidate_value - *baseline + 2 * boss_attack_gain +
                                    air_exit_value * air_exit_gain + air_approach_value * air_approach_gain -
                                    (loses_healing ? registered_sustain_value : 0) +
                                    air_exit_backup_value * air_exit_backup_gain;
            if (!completed_exchanges.empty() && !restores_core && !activates_primary) {
                // The same verified bodies already made this exchange. A
                // different receiver cell alone does not justify the old gain.
                const auto key = replacement_exchange(primary, incoming, outgoing);
                const auto previous = key ? completed_exchanges.find(*key) : completed_exchanges.end();
                if (previous != completed_exchanges.end() && improvement <= previous->second) {
                    continue;
                }
                // Other exchanges can make an old formation score positive
                // in reverse. Require it to beat the original gain, unless
                // it fixes attack coverage or supplies the first healer.
                const auto reverse_key = replacement_exchange(primary, outgoing, incoming);
                const auto reverse = reverse_key ? completed_exchanges.find(*reverse_key) : completed_exchanges.end();
                if (reverse != completed_exchanges.end() && improvement <= reverse->second && boss_attack_gain <= 0 &&
                    (field_has_healer || !healing.value_or(false))) {
                    continue;
                }
            }
            // Changes elsewhere on the board can bypass the exact-lineup
            // guard. A same-round return needs more than a one-tier gain.
            if (returning && improvement <= ReplacementTierValue && !restores_core) {
                continue;
            }
            // Keep a newly fielded member through marginal ordinary-round upgrades.
            // Intervening swaps can change the lineup while the same slot keeps turning over.
            if (!boss_targets_known && improvement <= ReplacementTierValue && !restores_core && !activates_primary &&
                (field_has_healer || !healing.value_or(false)) &&
                std::ranges::any_of(visited_lineups, [&](const auto& lineup) {
                    return !std::ranges::binary_search(lineup, outgoing.name);
                })) {
                continue;
            }
            const bool same_auxiliary_role =
                incoming.role == outgoing.role && incoming.role != PlacementRole::Unknown &&
                std::ranges::any_of(incoming.pacts, [&](const auto& pact) {
                    return pact != primary && std::ranges::find(disabled_pacts, pact) == disabled_pacts.end() &&
                           std::ranges::find(outgoing.pacts, pact) != outgoing.pacts.end();
                });
            // A same-role exchange sharing a live pact preserves the old
            // slot's job. Apply this preference only after proving a net
            // lineup improvement, so a sideways exchange cannot cycle.
            // During ordinary preparation, try another beneficial receiver before rechecking
            // the same occupied tile. Keep its retry available if it can activate the pact
            // now, is needed for the boss, or no other valid improvement exists.
            const bool preferred_preview = boss_targets_known || activates_primary ||
                                           !rejected_previews.contains({ outgoing.name, outgoing.x, outgoing.y });
            const auto rank =
                std::tuple { restores_core, preferred_preview, improvement + (same_auxiliary_role ? 800 : 0) };
            if ((restores_core || improvement > 100) && (!best.found || rank > best_rank)) {
                best = {
                    true,        incoming.name, outgoing.name,           outgoing.x,       outgoing.y,
                    improvement, restores_core, healing.value_or(false), boss_attack_gain, incoming_boss_attack.facing,
                    air_facing,  air_exit_gain, air_approach_gain,       lineup_facing,    air_exit_backup_gain
                };
                best_rank = rank;
            }
        }
    }
    return best;
}

// During finalization the bench is already known. If a short projected
// sequence replaces its first recruit again, try the same final lineup in
// fewer exchanges. Each retained move must pass the ordinary replacement
// rules in its new order. The caller still verifies every real move.
template <typename Choose>
std::optional<ReplacementChoice> skip_temporary_replacement(
    const ReplacementChoice& first,
    const std::vector<ReplacementMember>& field,
    const std::vector<ReplacementMember>& bench,
    const std::set<ReplacementLineup>& visited,
    size_t attempts_left,
    const Choose& choose)
{
    if (!first.found || first.restores_strategy_core || attempts_left < 2) {
        return std::nullopt;
    }

    const auto receiver = [](auto& lineup, const ReplacementChoice& choice) {
        return std::ranges::find_if(lineup, [&](const auto& member) {
            return member.x == choice.x && member.y == choice.y && member.name == choice.outgoing;
        });
    };
    const auto same_slot = [&](const ReplacementChoice& choice) {
        return choice.x == first.x && choice.y == first.y && choice.outgoing == first.incoming;
    };
    const auto known_receiver = [](const ReplacementMember& target) {
        return target.replaceable && (target.single_elite_form || target.homogeneous_unequipped_copies > 1);
    };
    const auto last_bench_copy = [](const auto& lineup, const ReplacementMember& incoming) {
        const auto field_copies = std::ranges::count(lineup, incoming.name, &ReplacementMember::name);
        return (incoming.single_elite_form && field_copies == 0) ||
               (incoming.homogeneous_unequipped_copies > 1 &&
                field_copies + 1 == incoming.homogeneous_unequipped_copies);
    };
    const auto project = [&](auto& lineup, auto& available, auto& previous, const ReplacementChoice& choice) {
        const auto target = receiver(lineup, choice);
        const auto incoming = std::ranges::find(available, choice.incoming, &ReplacementMember::name);
        if (target == lineup.end() || !target->route_membership_registered || !target->grid_cell ||
            !known_receiver(*target) || incoming == available.end() || !last_bench_copy(lineup, *incoming)) {
            return false;
        }
        *target = replacement_member_at(*incoming, *target);
        if (choice.air_attack_facing) {
            target->facing = choice.air_attack_facing;
        }
        else if (choice.lineup_facing) {
            target->facing = choice.lineup_facing;
        }
        // The incoming name now has no bench copy. The outgoing name does.
        target->replaceable = true;
        for (auto& member : lineup) {
            if (member.name == choice.outgoing) {
                member.replaceable = false;
            }
        }
        available.erase(incoming);
        previous.insert(replacement_lineup_identity(lineup));
        return true;
    };
    const auto constrained =
        [&](auto lineup, const auto& available, const auto& previous, const ReplacementChoice& desired) {
            const auto target = receiver(lineup, desired);
            const auto incoming = std::ranges::find(available, desired.incoming, &ReplacementMember::name);
            if (target == lineup.end() || !known_receiver(*target) || incoming == available.end() ||
                !last_bench_copy(lineup, *incoming)) {
                return ReplacementChoice {};
            }
            for (auto& member : lineup) {
                if (&member != &*target) {
                    member.replaceable = false;
                }
            }
            return choose(lineup, std::vector<ReplacementMember> { *incoming }, previous);
        };

    auto projected = field;
    auto available = bench;
    auto previous = visited;
    if (!project(projected, available, previous, first)) {
        return std::nullopt;
    }
    std::vector<ReplacementChoice> intervening;
    for (size_t step = 1; step < attempts_left; ++step) {
        auto next = choose(projected, available, previous);
        if (!next.found) {
            return std::nullopt;
        }
        if (same_slot(next)) {
            auto shortened = field;
            auto remaining = bench;
            auto checked = visited;
            std::optional<ReplacementChoice> earlier;
            for (const auto& retained : intervening) {
                const auto move = constrained(shortened, remaining, checked, retained);
                if (!move.found || !project(shortened, remaining, checked, move)) {
                    return std::nullopt;
                }
                if (!earlier) {
                    earlier = move;
                }
            }
            next.outgoing = first.outgoing;
            const auto direct = constrained(shortened, remaining, checked, next);
            return direct.found ? std::optional(earlier.value_or(direct)) : std::nullopt;
        }
        if (step + 1 == attempts_left || !project(projected, available, previous, next)) {
            break;
        }
        intervening.push_back(std::move(next));
    }
    return std::nullopt;
}
}
