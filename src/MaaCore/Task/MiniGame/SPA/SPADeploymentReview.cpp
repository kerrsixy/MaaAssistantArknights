#include "SPADeploymentReview.h"
#include "SPAPlacementPolicy.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <set>
#include <span>
#include <string_view>
#include <tuple>

namespace
{
using namespace asst::spa;

bool covers_for_known_or_all_facings(
    const DeploymentUnit& unit,
    std::span<const BoardCell> targets,
    const std::vector<BoardCell>& range,
    bool own_cell_is_target = false)
{
    const auto covers = [&](char facing) {
        return std::ranges::any_of(targets, [&](const auto target) {
            return (own_cell_is_target && unit.cell == target) ||
                   grid_range_covers(unit.cell.first, unit.cell.second, facing, target.first, target.second, range);
        });
    };
    return unit.facing_known ? covers(unit.facing) : std::ranges::all_of(std::string_view("ESWN"), covers);
}

bool has_fixed_air_attack(const DeploymentUnit& unit)
{
    return unit.can_attack_air && unit.damage_output && unit.range_known && unit.facing_known && unit.holds_position &&
           std::string_view("ESWN").find(unit.facing) != std::string_view::npos &&
           unit.basic_attack_weight.value_or(1) > 0;
}

struct AirCheckpointMask
{
    std::uint64_t approaches = 0;
    std::uint64_t exits = 0;
};

AirCheckpointMask air_checkpoints(const DeploymentUnit& unit, const AirRoutes& paths)
{
    AirCheckpointMask mask;
    for (size_t index = 0; index < paths.size(); ++index) {
        const auto path = paths[index];
        if (path.size() < 4) {
            continue;
        }
        const auto interior = path.subspan(1, path.size() - 2);
        const auto bit = std::uint64_t { 1 } << index;
        if (covers_for_known_or_all_facings(unit, interior.first(2), unit.local_range)) {
            mask.approaches |= bit;
        }
        if (covers_for_known_or_all_facings(unit, interior.last(2), unit.local_range)) {
            mask.exits |= bit;
        }
    }
    return mask;
}

template <typename Consider>
void consider_air_shooter_pairs(
    const std::vector<DeploymentUnit>& units,
    const AirRoutes& paths,
    const AirRouteCoverage& before,
    const Consider& consider)
{
    if (paths.size() > std::numeric_limits<std::uint64_t>::digits) {
        return;
    }

    struct Pose
    {
        BoardCell cell;
        char facing;
        AirCheckpointMask coverage;
    };

    std::vector<AirCheckpointMask> current(units.size());
    std::vector<std::vector<Pose>> poses(units.size());
    for (size_t index = 0; index < units.size(); ++index) {
        const auto& unit = units[index];
        if (!has_fixed_air_attack(unit)) {
            continue;
        }
        current[index] = air_checkpoints(unit, paths);
        if (!unit.movable || unit.frontline) {
            continue;
        }
        for (const auto& cell : unit.placement_cells) {
            if (cell != unit.cell && std::ranges::find(units, cell, &DeploymentUnit::cell) != units.end()) {
                continue;
            }
            auto positioned = unit;
            positioned.cell = cell;
            for (const char facing : std::string_view("ESWN")) {
                if (cell == unit.cell && facing == unit.facing) {
                    continue;
                }
                positioned.facing = facing;
                const auto coverage = air_checkpoints(positioned, paths);
                if (coverage.approaches || coverage.exits) {
                    poses[index].push_back({ cell, facing, coverage });
                }
            }
        }
    }

    const int routes = static_cast<int>(std::ranges::count_if(paths, [](auto path) { return path.size() >= 4; }));
    auto candidate = units;
    for (size_t a = 0; a < units.size(); ++a) {
        if (poses[a].empty()) {
            continue;
        }
        for (size_t b = a + 1; b < units.size(); ++b) {
            if (poses[b].empty()) {
                continue;
            }
            AirCheckpointMask fixed;
            std::uint64_t fixed_backup = 0;
            for (size_t index = 0; index < units.size(); ++index) {
                if (index == a || index == b) {
                    continue;
                }
                fixed_backup |= fixed.exits & current[index].exits;
                fixed.exits |= current[index].exits;
                fixed.approaches |= current[index].approaches;
            }
            for (const auto& first : poses[a]) {
                for (const auto& second : poses[b]) {
                    const auto approach = fixed.approaches | first.coverage.approaches | second.coverage.approaches;
                    const auto pair_exits = first.coverage.exits | second.coverage.exits;
                    const auto backup =
                        fixed_backup | (fixed.exits & pair_exits) | (first.coverage.exits & second.coverage.exits);
                    if (first.cell == second.cell || routes - std::popcount(approach) > before.uncovered_approaches ||
                        routes - std::popcount(fixed.exits | pair_exits) > before.uncovered_exits ||
                        routes - std::popcount(backup) >= before.exits_without_backup) {
                        continue;
                    }
                    candidate[a].cell = first.cell;
                    candidate[a].facing = first.facing;
                    candidate[b].cell = second.cell;
                    candidate[b].facing = second.facing;
                    if (!consider(candidate)) {
                        return;
                    }
                }
            }
            candidate[a] = units[a];
            candidate[b] = units[b];
        }
    }
}
}

bool asst::spa::range_covers(const DeploymentUnit& unit, BoardCell target)
{
    return unit.range_known && covers_for_known_or_all_facings(unit, std::span(&target, 1), unit.local_range);
}

asst::spa::AirRouteCoverage
    asst::spa::review_air_routes(const std::vector<DeploymentUnit>& units, const AirRoutes& paths)
{
    AirRouteCoverage result;
    if (paths.empty()) {
        return result;
    }
    // Use the registered 11 by 5 board. Only recorded basic attack ranges
    // contribute to this spatial estimate of firing opportunities.
    constexpr int cols = 11;
    constexpr int rows = 5;
    std::array<int, cols * rows> attack_weight {};
    // Zero means no shooter. A negative value means distinct shooters overlap.
    std::array<int, cols * rows> first_shooter {};
    int shooter = 0;
    const auto on_board = [](int col, int row) {
        return col >= 0 && col < cols && row >= 0 && row < rows;
    };
    for (const auto& unit : units) {
        if (!has_fixed_air_attack(unit)) {
            continue;
        }
        const int weight = unit.basic_attack_weight.value_or(1);
        ++shooter;
        for (const auto& [x, y] : unit.local_range) {
            const auto [dx, dy] = rotate_range_offset(x, y, unit.facing);
            const int col = unit.cell.first + dx;
            const int row = unit.cell.second + dy;
            if (on_board(col, row)) {
                const int index = row * cols + col;
                attack_weight[index] += weight;
                auto& source = first_shooter[index];
                if (source != shooter) {
                    source = source == 0 ? shooter : -1;
                }
            }
        }
    }
    const auto weight_at = [&](const BoardCell& point) {
        const auto [col, row] = point;
        return on_board(col, row) ? attack_weight[row * cols + col] : 0;
    };
    const auto covered = [&](const BoardCell& point) {
        return weight_at(point) > 0;
    };
    const auto shooter_at = [&](const BoardCell& point) {
        const auto [col, row] = point;
        return on_board(col, row) ? first_shooter[row * cols + col] : 0;
    };
    int weakest_sampled_attack = std::numeric_limits<int>::max();
    for (const auto& path : paths) {
        if (path.size() < 4) {
            continue;
        }
        // Spawn and home are endpoint anchors. Look for attack opportunities
        // on the first and last two interior checkpoints.
        const auto interior = path.subspan(1, path.size() - 2);
        const int first_exit_shooter = shooter_at(interior[interior.size() - 2]);
        const int last_exit_shooter = shooter_at(interior.back());
        result.uncovered_approaches += std::ranges::none_of(interior.first(2), covered);
        result.uncovered_exits += first_exit_shooter == 0 && last_exit_shooter == 0;
        result.exits_without_backup +=
            first_exit_shooter >= 0 && last_exit_shooter >= 0 &&
            (first_exit_shooter == 0 || last_exit_shooter == 0 || first_exit_shooter == last_exit_shooter);
        result.covered_waypoints += static_cast<int>(std::ranges::count_if(interior, covered));
        int route_attack = 0;
        // A MOVE can cross several cells between authored turning points.
        // Count each segment's start and interior once, excluding the blue gate.
        for (size_t i = 1; i < path.size(); ++i) {
            const auto [col, row] = path[i - 1];
            const auto [next_col, next_row] = path[i];
            const int dx = next_col - col;
            const int dy = next_row - row;
            const int steps = std::max(std::abs(dx), std::abs(dy));
            for (int step = 0; step < steps; ++step) {
                const double fraction = static_cast<double>(step) / steps;
                route_attack += weight_at(
                    { col + static_cast<int>(std::lround(dx * fraction)),
                      row + static_cast<int>(std::lround(dy * fraction)) });
            }
        }
        weakest_sampled_attack = std::min(weakest_sampled_attack, route_attack);
        result.total_sampled_attack_weight += route_attack;
    }
    if (weakest_sampled_attack != std::numeric_limits<int>::max()) {
        result.weakest_sampled_attack_weight = weakest_sampled_attack;
    }
    return result;
}

asst::spa::DeploymentReview asst::spa::review_deployment(
    const std::vector<DeploymentUnit>& units,
    const std::vector<DeploymentLane>& lanes,
    const std::vector<BoardCell>& deployable_cells,
    const std::optional<DeploymentUnit>& fixed_healer)
{
    DeploymentReview result;
    std::set<std::string> ids;
    std::set<BoardCell> occupied;
    const std::set<BoardCell> legal(deployable_cells.begin(), deployable_cells.end());
    if (units.empty() || lanes.empty() || lanes.size() > 8 || legal.empty()) {
        result.problems.emplace_back("Missing units, route geometry or deployable-cell evidence");
        return result;
    }
    for (const auto& unit : units) {
        if (unit.id.empty() || !ids.insert(unit.id).second || !occupied.insert(unit.cell).second ||
            !legal.contains(unit.cell) || unit.block_count < 0 ||
            (unit.facing != 'E' && unit.facing != 'S' && unit.facing != 'W' && unit.facing != 'N') ||
            ((unit.healer || unit.damage_output) && (!unit.range_known || unit.local_range.empty()))) {
            result.problems.emplace_back(
                "Invalid placement, duplicate identity, blocked cell or unknown effective range");
            return result;
        }
    }
    const auto valid_path = [](const std::vector<BoardCell>& path) {
        std::set<BoardCell> visited;
        for (size_t index = 0; index < path.size(); ++index) {
            if (!visited.insert(path[index]).second ||
                (index > 0 && std::abs(path[index].first - path[index - 1].first) +
                                      std::abs(path[index].second - path[index - 1].second) !=
                                  1)) {
                return false;
            }
        }
        return true;
    };
    std::set<std::string> lane_ids;
    for (const auto& lane : lanes) {
        if (lane.id.empty() || !lane_ids.insert(lane.id).second || lane.path.size() < 2 || lane.precontact_cells < 1 ||
            lane.precontact_cells > 5 || lane.blocking_weight < 1 || lane.blocking_weight > 100) {
            result.problems.emplace_back("Invalid route identity or approach requirement");
            return result;
        }
        if (!valid_path(lane.path) || std::ranges::any_of(lane.alternate_paths, [&](const auto& path) {
                return path.size() != lane.path.size() || path.front() != lane.path.front() ||
                       path.back() != lane.path.back() || !valid_path(path);
            })) {
            result.problems.emplace_back("Route cells are contradictory or not contiguous");
            return result;
        }
    }
    result.complete = true;
    result.static_constraints_met = true;
    std::vector<unsigned> route_membership;
    for (const auto& unit : units) {
        unsigned mask = 0;
        if (unit.frontline && unit.holds_position && !unit.healer && unit.block_count > 0) {
            for (size_t index = 0; index < lanes.size(); ++index) {
                if (std::find(lanes[index].path.begin(), lanes[index].path.end(), unit.cell) !=
                    lanes[index].path.end()) {
                    mask |= 1U << index;
                }
            }
        }
        route_membership.push_back(mask);
        if (mask) {
            result.unique_route_block_capacity += unit.block_count;
        }
    }
    result.balanced_block_capacity = std::numeric_limits<int>::max();
    for (unsigned subset = 1; subset < (1U << lanes.size()); ++subset) {
        int weight = 0, capacity = 0;
        for (size_t index = 0; index < lanes.size(); ++index) {
            if (subset & (1U << index)) {
                weight += lanes[index].blocking_weight;
            }
        }
        for (size_t index = 0; index < units.size(); ++index) {
            if (route_membership[index] & subset) {
                capacity += units[index].block_count;
            }
        }
        result.balanced_block_capacity = std::min(result.balanced_block_capacity, 60 * capacity / weight);
    }
    const auto review_path = [&](const DeploymentLane& lane, const std::vector<BoardCell>& path) {
        int exposed_support = 0;
        LaneCoverage report;
        report.lane = lane.id;
        const DeploymentUnit* blocker = nullptr;
        size_t contact = path.size();
        for (const auto& unit : units) {
            // A medic's incidental block count is not accepted as a frontline assignment.
            if (!unit.frontline || !unit.holds_position || unit.healer || unit.block_count <= 0) {
                continue;
            }
            const auto found = std::find(path.begin(), path.end(), unit.cell);
            const auto index = static_cast<size_t>(found - path.begin());
            if (found != path.end()) {
                report.block_capacity += unit.block_count;
            }
            if (index < contact) {
                blocker = &unit;
                contact = index;
            }
        }
        if (!blocker) {
            report.problems.emplace_back("No frontline blocker on the inspected enemy path");
            // Ranged openings can still cover an approach before a blocker is recruited.
            const auto interior = std::span(path).subspan(1, path.size() - 2);
            for (const auto& unit : units) {
                if (unit.damage_output && !unit.healer && unit.holds_position && unit.basic_attack_weight) {
                    const auto covered_cells =
                        std::ranges::count_if(interior, [&](const auto& cell) { return range_covers(unit, cell); });
                    if (covered_cells > 0) {
                        report.damage_support.push_back(unit.id);
                        report.engagement_attack_weight += *unit.basic_attack_weight * static_cast<int>(covered_cells);
                    }
                }
            }
            if (!interior.empty()) {
                report.engagement_attack_weight /= static_cast<int>(interior.size());
            }
        }
        else {
            report.blocker = blocker->id;
            report.first_block_capacity = blocker->block_count;
            for (const auto& unit : units) {
                if (unit.id == blocker->id || unit.block_count <= 0) {
                    continue;
                }
                const auto encountered = std::find(path.begin(), path.end(), unit.cell);
                if (static_cast<size_t>(encountered - path.begin()) < contact) {
                    if (!unit.frontline || unit.healer) {
                        ++exposed_support;
                    }
                    report.problems.emplace_back(
                        "Another blocking unit intercepts enemies before the assigned frontline");
                }
            }
            if (blocker->cell.first < lane.minimum_engagement_column) {
                report.problems.emplace_back("Engagement line is behind the required forward position");
            }
            const auto heals = [](const DeploymentUnit& healer, const DeploymentUnit& patient) {
                return healer.healer && (patient.accepts_direct_healing || healer.provides_regeneration) &&
                       range_covers(healer, patient.cell);
            };
            const auto fixed_heals = [&](const DeploymentUnit& patient) {
                return fixed_healer && patient.accepts_direct_healing && range_covers(*fixed_healer, patient.cell);
            };
            for (const auto& unit : units) {
                if (heals(unit, *blocker)) {
                    report.healers.emplace_back(unit.id);
                }
            }
            if (fixed_heals(*blocker)) {
                report.healers.emplace_back(fixed_healer->id);
            }
            // A gate reserve needs another operator making first contact.
            const size_t gate_approach = path.size() - 2;
            if (contact < gate_approach) {
                const auto guard = std::ranges::find(units, path[gate_approach], &DeploymentUnit::cell);
                report.has_gate_reserve = guard != units.end() && guard->frontline && guard->holds_position &&
                                          !guard->healer && guard->block_count > 0;
                report.has_single_block_gate_guard = report.has_gate_reserve && guard->block_count == 1;
                if (report.has_single_block_gate_guard) {
                    report.nominal_gate_guard_cell = guard->cell;
                }
            }
            // The reserve must have fire support after the first blocker is lost.
            constexpr size_t ReserveDepth = 3;
            for (size_t index = contact + 1; index < std::min(path.size(), contact + 1 + ReserveDepth); ++index) {
                const auto reserve = std::ranges::find(units, path[index], &DeploymentUnit::cell);
                if (reserve == units.end() || !reserve->frontline || !reserve->holds_position || reserve->healer ||
                    reserve->block_count <= 0) {
                    continue;
                }
                if (std::ranges::any_of(
                        units,
                        [&](const auto& attacker) {
                            return &attacker != blocker && attacker.damage_output && !attacker.healer &&
                                   attacker.holds_position && range_covers(attacker, blocker->cell) &&
                                   range_covers(attacker, reserve->cell);
                        }) &&
                    (report.healers.empty() || fixed_heals(*reserve) ||
                     std::ranges::any_of(units, [&](const auto& healer) { return heals(healer, *reserve); }))) {
                    report.has_supported_reserve = true;
                    report.supported_reserve_block_capacity =
                        std::max(report.supported_reserve_block_capacity, reserve->block_count);
                }
            }
            if (report.healers.empty()) {
                report.problems.emplace_back(
                    blocker->accepts_direct_healing ? "Frontline blocker has no verified healing-range coverage"
                                                    : "Unhealable frontline has no verified regeneration coverage");
            }
            report.required_approach_cells = lane.precontact_cells;
            report.available_approach_cells =
                static_cast<int>(std::min(contact, static_cast<size_t>(lane.precontact_cells)));
            if (report.available_approach_cells < report.required_approach_cells) {
                report.problems.emplace_back("Insufficient verified route cells before contact");
            }
            std::set<std::string> support;
            int engagement_weight = 0;
            for (const auto& unit : units) {
                if (unit.damage_output && !unit.healer && unit.holds_position && range_covers(unit, blocker->cell)) {
                    engagement_weight += 2 * unit.basic_attack_weight.value_or(0);
                }
            }
            for (int step = 1; step <= report.available_approach_cells; ++step) {
                bool covered = false;
                const auto cell = path[contact - step];
                for (const auto& unit : units) {
                    if (unit.damage_output && !unit.healer && range_covers(unit, cell)) {
                        if (unit.id != blocker->id) {
                            support.insert(unit.id);
                            covered = true;
                        }
                        if (unit.holds_position) {
                            engagement_weight += unit.basic_attack_weight.value_or(0);
                        }
                    }
                }
                report.covered_approach_cells += covered ? 1 : 0;
            }
            report.engagement_attack_weight = engagement_weight / (2 + report.required_approach_cells);
            if (report.covered_approach_cells < report.available_approach_cells) {
                report.problems.emplace_back("Damage support starts too late on the enemy approach");
            }
            report.damage_support.assign(support.begin(), support.end());
        }
        report.ready = report.problems.empty();
        return std::pair(std::move(report), exposed_support);
    };
    const auto path_risk = [](const auto& covered) {
        const auto& [report, exposed_support] = covered;
        return std::tuple(
            report.blocker.empty(),
            exposed_support,
            report.blocker.empty() ? -report.engagement_attack_weight : 0);
    };
    int weakest_lane_attack_weight = std::numeric_limits<int>::max();
    for (const auto& lane : lanes) {
        auto weakest = review_path(lane, lane.path);
        int max_exposed_support = weakest.second;
        bool gate_reserve_on_every_path = weakest.first.has_gate_reserve;
        bool gate_guard_on_every_path = weakest.first.has_single_block_gate_guard;
        const auto nominal_gate_guard_cell = weakest.first.nominal_gate_guard_cell;
        for (const auto& alternate : lane.alternate_paths) {
            auto alternative = review_path(lane, alternate);
            max_exposed_support = std::max(max_exposed_support, alternative.second);
            gate_reserve_on_every_path = gate_reserve_on_every_path && alternative.first.has_gate_reserve;
            gate_guard_on_every_path = gate_guard_on_every_path && alternative.first.has_single_block_gate_guard;
            // An inferred turn is enough to expose an otherwise sheltered support.
            // Healing and damage comparisons with equal blocking risks use the nominal path.
            if (path_risk(alternative) > path_risk(weakest)) {
                weakest = std::move(alternative);
                weakest.first.coverage_limited_by_alternate_path = true;
            }
        }
        auto& report = weakest.first;
        report.modeled_path_count = 1 + static_cast<int>(lane.alternate_paths.size());
        report.has_gate_reserve = gate_reserve_on_every_path;
        report.has_single_block_gate_guard = gate_guard_on_every_path;
        report.nominal_gate_guard_cell = nominal_gate_guard_cell;
        result.exposed_support_units += max_exposed_support;
        result.static_constraints_met = result.static_constraints_met && report.ready;
        weakest_lane_attack_weight =
            std::min(weakest_lane_attack_weight, 2 * report.engagement_attack_weight / lane.blocking_weight);
        result.lanes.emplace_back(std::move(report));
    }
    result.weakest_lane_attack_weight = weakest_lane_attack_weight;
    return result;
}

asst::spa::DeploymentProposal asst::spa::propose_initial_deployment(
    std::vector<DeploymentUnit> field,
    DeploymentUnit incoming,
    const std::vector<DeploymentLane>& lanes,
    const std::vector<BoardCell>& deployable_cells,
    const std::function<int(const std::vector<DeploymentUnit>&)>& preference)
{
    for (auto& unit : field) {
        unit.movable = false;
        unit.placement_cells = { unit.cell };
    }
    if (std::ranges::find(field, incoming.id, &DeploymentUnit::id) != field.end()) {
        incoming.id += "#" + std::to_string(incoming.cell.first) + "." + std::to_string(incoming.cell.second);
    }
    const auto budget = 1 + 4 * static_cast<int>(incoming.placement_cells.size());
    field.push_back(std::move(incoming));
    return propose_deployment(field, lanes, deployable_cells, budget, preference, {}, {}, {}, 1, {}, true);
}

std::vector<std::string> asst::spa::uncovered_healable_allies(
    const std::vector<DeploymentUnit>& units,
    const std::optional<DeploymentUnit>& fixed_healer)
{
    std::vector<std::string> uncovered;
    for (const auto& ally : units) {
        bool can_receive_healing = !ally.healer && ally.accepts_direct_healing;
        bool covered = false;
        for (const auto& healer : units) {
            if (!healer.healer || healer.id == ally.id ||
                (!ally.accepts_direct_healing && !healer.provides_regeneration)) {
                continue;
            }
            can_receive_healing = true;
            if (range_covers(healer, ally.cell)) {
                covered = true;
                break;
            }
        }
        if (!covered && fixed_healer && ally.accepts_direct_healing) {
            can_receive_healing = true;
            covered = range_covers(*fixed_healer, ally.cell);
        }
        if (can_receive_healing && !covered) {
            uncovered.push_back(ally.id);
        }
    }
    return uncovered;
}

std::optional<asst::spa::DeploymentStep> asst::spa::repair_healing_coverage(
    const DeploymentUnit& healer,
    const std::vector<DeploymentUnit>& units,
    const std::vector<DeploymentLane>& lanes,
    const std::vector<BoardCell>& legal_cells,
    const std::optional<DeploymentUnit>& fixed_healer,
    std::span<const BoardCell> protected_contacts)
{
    if (!healer.healer || healer.local_range.empty() || lanes.empty() || legal_cells.empty()) {
        return std::nullopt;
    }
    std::vector<std::pair<BoardCell, int>> recipients;
    for (const auto& unit : units) {
        if (unit.id == healer.id || (!unit.accepts_direct_healing && !healer.provides_regeneration) ||
            (!protected_contacts.empty() &&
             std::ranges::find(protected_contacts, unit.cell) == protected_contacts.end())) {
            continue;
        }
        if ((fixed_healer && unit.accepts_direct_healing && range_covers(*fixed_healer, unit.cell)) ||
            std::any_of(units.begin(), units.end(), [&](const auto& other) {
                return other.healer && other.id != healer.id && other.id != unit.id &&
                       (unit.accepts_direct_healing || other.provides_regeneration) && range_covers(other, unit.cell);
            })) {
            continue;
        }
        const bool on_route = unit.frontline && unit.holds_position && unit.block_count > 0 &&
                              std::any_of(lanes.begin(), lanes.end(), [&](const auto& lane) {
                                  return std::find(lane.path.begin(), lane.path.end(), unit.cell) != lane.path.end();
                              });
        recipients.emplace_back(unit.cell, on_route ? 5000 : unit.frontline ? 550 : 450);
    }
    const auto score = [&](const DeploymentUnit& source) {
        int value = 0;
        for (const auto& [cell, weight] : recipients) {
            if (range_covers(source, cell)) {
                value += weight;
            }
        }
        return value;
    };

    const bool exposed = std::any_of(lanes.begin(), lanes.end(), [&](const auto& lane) {
        const auto position = std::find(lane.path.begin(), lane.path.end(), healer.cell);
        return position != lane.path.end() && std::none_of(units.begin(), units.end(), [&](const auto& unit) {
                   return unit.frontline && unit.holds_position && unit.block_count > 0 &&
                          std::find(lane.path.begin(), position, unit.cell) != position;
               });
    });
    int best_score = score(healer) - (exposed ? 6000 : 0);
    if (healer.range_known && best_score >= 5000) {
        // Avoid moving for a tie. An extra patient still pays for a short
        // safe move when the current frontline remains within reach.
        best_score += 80;
    }
    std::optional<DeploymentStep> best;
    auto candidate = healer;
    candidate.range_known = true;
    candidate.facing_known = true;
    for (const auto& cell : legal_cells) {
        const bool moving = cell != healer.cell;
        if (moving && (std::any_of(units.begin(), units.end(), [&](const auto& unit) { return unit.cell == cell; }) ||
                       std::any_of(lanes.begin(), lanes.end(), [&](const auto& lane) {
                           return std::find(lane.path.begin(), lane.path.end(), cell) != lane.path.end();
                       }))) {
            continue;
        }
        candidate.cell = cell;
        for (const char direction : { 'E', 'N', 'S', 'W' }) {
            candidate.facing = direction;
            const int distance = std::abs(cell.first - healer.cell.first) + std::abs(cell.second - healer.cell.second);
            const int coverage = score(candidate);
            const int value = coverage - (moving ? 250 + distance * 25 : exposed ? 6000 : 0);
            if (coverage > 0 && value > best_score) {
                best_score = value;
                best = DeploymentStep { moving ? DeploymentStepKind::Move : DeploymentStepKind::Face,
                                        healer.id,
                                        {},
                                        healer.cell,
                                        cell,
                                        direction };
            }
        }
    }
    return best;
}

bool asst::spa::boss_basic_attack_covers(const DeploymentUnit& unit, std::span<const BoardCell> boss_cells)
{
    return unit.damage_output && !unit.healer && unit.holds_position &&
           (unit.range_known ? covers_for_known_or_all_facings(unit, boss_cells, unit.local_range, true)
                             : std::ranges::find(boss_cells, unit.cell) != boss_cells.end());
}

bool asst::spa::boss_conditional_skill_covers(const DeploymentUnit& unit, std::span<const BoardCell> boss_cells)
{
    return unit.range_known && !unit.healer && unit.holds_position && unit.boss_skill_attack_uptime_percent > 0 &&
           !unit.boss_skill_attack_range.empty() &&
           covers_for_known_or_all_facings(unit, boss_cells, unit.boss_skill_attack_range, true);
}

int asst::spa::stationary_boss_attackers(
    const std::vector<DeploymentUnit>& units,
    const std::vector<BoardCell>& boss_cells)
{
    return static_cast<int>(std::ranges::count_if(units, [&](const auto& unit) {
        return boss_basic_attack_covers(unit, boss_cells);
    }));
}

int asst::spa::stationary_boss_attack_weight(
    const std::vector<DeploymentUnit>& units,
    const std::vector<BoardCell>& boss_cells)
{
    int weight = 0;
    for (const auto& unit : units) {
        if (boss_basic_attack_covers(unit, boss_cells)) {
            weight += unit.basic_attack_weight.value_or(1);
        }
    }
    return weight;
}

namespace
{
using namespace asst::spa;

int boss_attack_coverage_weight(const DeploymentUnit& unit, std::span<const BoardCell> cells)
{
    const bool basic = boss_basic_attack_covers(unit, cells);
    const bool skill = boss_conditional_skill_covers(unit, cells);
    const int uptime = std::clamp(unit.boss_skill_attack_uptime_percent, 0, 100);
    return unit.basic_attack_weight.value_or(1) * (basic * (100 - uptime) + skill * uptime);
}

struct BossAttackWeights
{
    int opening = 0;
    int supported = 0;
    int splash_exposure = 0;
};

BossAttackWeights boss_attack_weights(
    const std::vector<DeploymentUnit>& units,
    std::span<const BoardCell> boss_cells,
    const std::optional<DeploymentUnit>& fixed_healer,
    bool splash_stun = false)
{
    BossAttackWeights weights;
    if (boss_cells.empty()) {
        return weights;
    }
    std::vector<std::pair<BoardCell, int>> active_attackers;
    for (const auto& attacker : units) {
        const int attack_weight = boss_attack_coverage_weight(attacker, boss_cells);
        if (attack_weight <= 0) {
            continue;
        }
        weights.opening += attack_weight;
        const bool covered = std::any_of(units.begin(), units.end(), [&](const auto& support) {
            if (support.id == attacker.id || (!attacker.accepts_direct_healing && !support.provides_regeneration)) {
                return false;
            }
            return (support.healer && range_covers(support, attacker.cell)) ||
                   (support.holds_position && !support.boss_skill_healing_range.empty() &&
                    covers_for_known_or_all_facings(
                        support,
                        std::span(&attacker.cell, 1),
                        support.boss_skill_healing_range));
        });
        const bool healed =
            covered || (fixed_healer && attacker.accepts_direct_healing && range_covers(*fixed_healer, attacker.cell));
        if (healed) {
            weights.supported += attack_weight;
        }
        if (splash_stun) {
            active_attackers.emplace_back(attacker.cell, attack_weight * (healed ? 5 : 1));
        }
    }
    // Attack buffs can change who is targeted in combat. Assess each possible
    // impact tile and keep the worst loss of firing coverage from one explosion.
    if (splash_stun) {
        for (const auto& target : units) {
            int exposed = 0;
            for (const auto& [cell, weight] : active_attackers) {
                if (std::abs(cell.first - target.cell.first) <= 1 && std::abs(cell.second - target.cell.second) <= 1) {
                    exposed += weight;
                }
            }
            weights.splash_exposure = std::max(weights.splash_exposure, exposed);
        }
    }
    return weights;
}

int sustained_boss_attack_weight(int opening, int supported)
{
    return opening + 4 * supported;
}

// Compare routes without any surviving blocker first, then routes left with only one block.
std::pair<int, int> ground_splash_risk(
    const std::vector<DeploymentUnit>& units,
    const std::vector<DeploymentLane>& lanes,
    std::span<const BoardCell> centers = {})
{
    std::pair<int, int> worst;
    const auto review_center = [&](const BoardCell& center) {
        const auto remaining_block = [&](const auto& path) {
            int capacity = 0;
            for (const auto& unit : units) {
                if (unit.frontline && unit.holds_position && !unit.healer && unit.block_count > 0 &&
                    (std::abs(unit.cell.first - center.first) > 1 || std::abs(unit.cell.second - center.second) > 1) &&
                    std::ranges::find(path, unit.cell) != path.end()) {
                    capacity += unit.block_count;
                    if (capacity >= 2) {
                        return 2;
                    }
                }
            }
            return capacity;
        };
        std::pair<int, int> risk;
        for (const auto& lane : lanes) {
            int capacity = remaining_block(lane.path);
            for (const auto& path : lane.alternate_paths) {
                capacity = std::min(capacity, remaining_block(path));
            }
            risk.first += capacity == 0;
            risk.second += capacity == 1;
        }
        worst = std::max(worst, risk);
    };
    if (centers.empty()) {
        for (const auto& unit : units) {
            review_center(unit.cell);
        }
    }
    else {
        for (const auto& center : centers) {
            review_center(center);
        }
    }
    return worst;
}

int boss_interception_attack_weight(
    const std::vector<DeploymentUnit>& units,
    const BossInterception& interception,
    const std::optional<DeploymentUnit>& fixed_healer)
{
    if (interception.cells.empty()) {
        return 0;
    }
    int best = 0;
    for (const auto& unit : units) {
        if (!unit.frontline || !unit.holds_position || unit.block_count < interception.required_block_count ||
            std::ranges::find(interception.cells, unit.cell) == interception.cells.end()) {
            continue;
        }
        const auto weights = boss_attack_weights(units, std::span(&unit.cell, 1), fixed_healer);
        best = std::max(best, sustained_boss_attack_weight(weights.opening, weights.supported));
    }
    return best;
}

struct BossRouteCoverage
{
    int first_weight = 0;
    int weakest_weight = 0;
    int total_weight = 0;
    int uncovered_waypoints = 0;
};

BossRouteCoverage boss_route_coverage(
    const std::vector<DeploymentUnit>& units,
    std::span<const BoardCell> waypoints,
    const std::optional<DeploymentUnit>& fixed_healer)
{
    BossRouteCoverage result;
    // These are route checkpoints, with no measured travel time between
    // them. Score local attack access and healing at each known checkpoint.
    for (size_t i = 0; i < waypoints.size(); ++i) {
        const auto& waypoint = waypoints[i];
        const auto weights = boss_attack_weights(units, std::span(&waypoint, 1), fixed_healer);
        const int weight = sustained_boss_attack_weight(weights.opening, weights.supported);
        if (i == 0) {
            result.first_weight = weight;
            result.weakest_weight = weight;
        }
        result.weakest_weight = std::min(result.weakest_weight, weight);
        result.total_weight += weight / 100;
        result.uncovered_waypoints += weight == 0;
    }
    return result;
}
}

int asst::spa::boss_movement_attack_weight(
    const std::vector<DeploymentUnit>& units,
    const std::vector<BoardCell>& waypoints)
{
    return boss_route_coverage(units, waypoints, std::nullopt).total_weight;
}

asst::spa::DeploymentProposal asst::spa::propose_deployment(
    const std::vector<DeploymentUnit>& units,
    const std::vector<DeploymentLane>& lanes,
    const std::vector<BoardCell>& deployable_cells,
    int evaluation_budget,
    const std::function<int(const std::vector<DeploymentUnit>&)>& preference,
    const std::vector<BoardCell>& opening_boss_cells,
    const std::vector<BoardCell>& boss_movement_waypoints,
    const std::function<int(const std::vector<DeploymentUnit>&)>& preparation_growth_preference,
    std::optional<int> available_input_steps,
    const std::optional<DeploymentUnit>& fixed_healer,
    bool prefer_supported_reserve,
    const BossInterception& boss_interception,
    const AirRoutes& air_routes,
    bool prioritize_gate_reserve,
    bool boss_splash_stun,
    std::span<const BoardCell> estimated_boss_core_cells)
{
    DeploymentProposal result;
    const auto initial = review_deployment(units, lanes, deployable_cells, fixed_healer);
    if (!initial.complete || evaluation_budget < 1 || evaluation_budget > 100'000 ||
        (available_input_steps && *available_input_steps < 0)) {
        result.reason = "Incomplete geometry or invalid search budget";
        return result;
    }
    const std::set<BoardCell> legal(deployable_cells.begin(), deployable_cells.end());
    const auto accepts = [&](const DeploymentUnit& unit, BoardCell cell) {
        return legal.contains(cell) &&
               std::find(unit.placement_cells.begin(), unit.placement_cells.end(), cell) != unit.placement_cells.end();
    };
    for (const auto& unit : units) {
        if (unit.placement_cells.empty() || !accepts(unit, unit.cell) ||
            std::any_of(unit.placement_cells.begin(), unit.placement_cells.end(), [&](BoardCell cell) {
                return !legal.contains(cell);
            })) {
            result.reason = "Missing verified unit-specific deployment terrain";
            return result;
        }
    }

    struct CandidateScore
    {
        int unblocked_lanes = 0;
        int thin_boss_opening_attack_cost = 0;
        int exposed_support = 0;
        int boss_opening_weight_shortfall = 0;
        int boss_interception_attack_cost = 0;
        bool boss_opening_uncovered = false;
        bool boss_first_contact_uncovered = false;
        int boss_uncovered_waypoints = 0;
        int boss_weakest_waypoint_cost = 0;
        int boss_route_only_cost = 0;
        int boss_early_contact_floor_cost = 0;
        int boss_early_contact_sum_cost = 0;
        int estimated_boss_core_attack_cost = 0;
        int boss_sustained_attack_cost = 0;
        int boss_opening_cost = 0;
        int boss_healed_attack_cost = 0;
        int boss_idle_gate_units = 0;
        int lost_frontline_healing = 0;
        int weakened_supported_reserve_lanes = 0;
        int lost_first_block_capacity = 0;
        int lost_gate_guard_lanes = 0;
        int new_air_exit_gaps = 0;
        int new_air_approach_gaps = 0;
        bool missing_gate_guard = false;
        bool missing_gate_reserve = false;
        int lane_problem_count = 0;
        int lost_block_capacity = 0;
        int first_block_capacity_cost = 0;
        int dropped_ground_lane_risk = 0;
        int preparation_growth_cost = 0;
        int approach_penalty = 0;
        int block_capacity_cost = 0;
        int gate_guard_lanes_cost = 0;
        int supported_reserve_lanes_cost = 0;
        int air_exit_gaps = 0;
        int air_approach_gaps = 0;
        int splash_ground_gaps = 0;
        int splash_ground_single_block_lanes = 0;
        int air_backup_gaps = 0;
        int air_weakest_sampled_attack_cost = 0;
        int air_total_sampled_attack_cost = 0;
        int supported_reserve_capacity_cost = 0;
        int air_waypoint_cost = 0;
        int weakest_lane_attack_weight_cost = 0;
        int pressured_preparation_growth_cost = 0;
        int boss_movement_cost = 0;
        int placement_preference_cost = 0;

        auto operator<=>(const CandidateScore&) const = default;
    };

    const bool regular_wave = opening_boss_cells.empty() && boss_movement_waypoints.empty();
    const bool has_early_boss_positions = !opening_boss_cells.empty() && !boss_movement_waypoints.empty();
    const int opening_attackers = stationary_boss_attackers(units, opening_boss_cells);
    const bool thin_boss_opening =
        has_early_boss_positions && deployable_cells.size() > units.size() && opening_attackers < 2;
    // Additional route coverage may trade a little opening damage. When the
    // board already has a firing group, protect most of its actual weight.
    const int opening_weight_floor = has_early_boss_positions && opening_attackers >= 3
                                         ? (stationary_boss_attack_weight(units, opening_boss_cells) * 3 + 3) / 4
                                         : 0;
    const bool prioritize_growth = preparation_growth_preference && regular_wave;
    const bool prioritize_reserve = prefer_supported_reserve && regular_wave;
    const bool protect_gate_reserve = prioritize_gate_reserve && prioritize_reserve;
    // A clean previous wave does not make two nearby blocking positions
    // independent. Check the current terrain before spending growth on it.
    const bool separated_hold_needed =
        prioritize_reserve && !protect_gate_reserve &&
        std::ranges::all_of(initial.lanes, [](const auto& lane) { return !lane.blocker.empty(); }) &&
        std::ranges::any_of(initial.lanes, &LaneCoverage::has_gate_reserve) &&
        ground_splash_risk(units, lanes, deployable_cells).first > 0;
    const auto initial_air = regular_wave ? review_air_routes(units, air_routes) : AirRouteCoverage {};
    const auto is_gate_approach = [&](BoardCell cell) {
        return std::ranges::any_of(lanes, [&](const auto& lane) {
            return lane.path.size() >= 3 && lane.path[lane.path.size() - 2] == cell;
        });
    };
    result.input_complete = true;
    result.units = units;
    const auto score = [&](const std::vector<DeploymentUnit>& candidate) {
        ++result.evaluations;
        const auto review = review_deployment(candidate, lanes, deployable_cells, fixed_healer);
        if (!review.complete) {
            return CandidateScore { .unblocked_lanes = 1'000'000, .exposed_support = 1'000'000 };
        }
        int unblocked = 0;
        int lane_problems = 0;
        int uncovered_approach = 0;
        int lost_frontline_healing = 0;
        int weakened_supported_reserve_lanes = 0;
        int lost_first_block_capacity = 0;
        int first_block_capacity = 0;
        int lost_gate_guard_lanes = 0;
        int gate_guard_lanes = 0;
        bool has_gate_reserve = false;
        int supported_reserve_lanes = 0;
        int supported_reserve_capacity = 0;
        for (size_t index = 0; index < review.lanes.size(); ++index) {
            const auto& lane = review.lanes[index];
            const auto& original = initial.lanes[index];
            unblocked += lane.blocker.empty() ? 1 : 0;
            first_block_capacity += lanes[index].blocking_weight * lane.first_block_capacity;
            gate_guard_lanes += lane.has_single_block_gate_guard ? 1 : 0;
            has_gate_reserve |= lane.has_gate_reserve;
            if (prioritize_reserve && original.has_single_block_gate_guard && !lane.has_single_block_gate_guard) {
                ++lost_gate_guard_lanes;
            }
            supported_reserve_lanes += lane.has_supported_reserve ? 1 : 0;
            // The first two backup slots cover a single leak and one following enemy.
            supported_reserve_capacity += std::min(2, lane.supported_reserve_block_capacity);
            if (regular_wave && !original.healers.empty() && lane.healers.empty()) {
                ++lost_frontline_healing;
            }
            // Each ingress needs its own hold. Increased shared capacity
            // elsewhere does not cover simultaneous losses at both contacts
            // on a lane that already had a supported reserve.
            if (prioritize_reserve && original.has_supported_reserve && !lane.has_supported_reserve &&
                lane.first_block_capacity < original.first_block_capacity) {
                ++weakened_supported_reserve_lanes;
            }
            if (regular_wave && review.balanced_block_capacity <= initial.balanced_block_capacity) {
                // Moving capacity rearward must improve coverage between lanes.
                lost_first_block_capacity += std::max(0, original.first_block_capacity - lane.first_block_capacity);
            }
            lane_problems += static_cast<int>(lane.problems.size());
            uncovered_approach += lane.required_approach_cells - lane.covered_approach_cells;
        }
        const auto boss_attack = boss_attack_weights(candidate, opening_boss_cells, fixed_healer, boss_splash_stun);
        const int boss_opening_weight = boss_attack.opening;
        const int boss_supported_weight = boss_attack.supported;
        // Keep some value for burst without coverage, but favour keeping attackers
        // in reach of healing. This is a search priority, not predicted survival.
        const int boss_sustained_attack_weight =
            sustained_boss_attack_weight(boss_opening_weight, boss_supported_weight) - boss_attack.splash_exposure / 4;
        const auto core_attack =
            boss_attack_weights(candidate, estimated_boss_core_cells, fixed_healer, boss_splash_stun);
        const auto route = boss_route_coverage(candidate, boss_movement_waypoints, fixed_healer);
        // Preserve firing access at the opening and first contact. Once
        // those are covered, an empty later checkpoint matters more than
        // adding another attacker to the opening cluster.
        const int early_contact_floor =
            has_early_boss_positions ? std::min(boss_sustained_attack_weight, route.first_weight) : 0;
        const int early_contact_sum = has_early_boss_positions ? boss_sustained_attack_weight + route.first_weight : 0;
        const int boss_idle_gate_units =
            regular_wave ? 0 : static_cast<int>(std::ranges::count_if(candidate, [&](const DeploymentUnit& unit) {
                const bool near_gate = std::ranges::any_of(lanes, [&](const DeploymentLane& lane) {
                    if (lane.path.empty()) {
                        return false;
                    }
                    const auto [col, row] = lane.path.back();
                    return std::abs(unit.cell.first - col) + std::abs(unit.cell.second - row) <= 1;
                });
                return near_gate && !boss_basic_attack_covers(unit, opening_boss_cells) &&
                       !boss_conditional_skill_covers(unit, opening_boss_cells);
            }));
        // Preparation-only growth can break a tie in survival coverage.
        // Preserve the original coverage ordering when there is no growth
        // objective. A pair cannot trade away a lane, a healing check or
        // existing balanced block capacity.
        const auto air = regular_wave ? review_air_routes(candidate, air_routes) : AirRouteCoverage {};
        const auto [splash_ground_gaps, splash_ground_single_block_lanes] =
            separated_hold_needed  ? ground_splash_risk(candidate, lanes, deployable_cells)
            : protect_gate_reserve ? ground_splash_risk(candidate, lanes)
                                   : std::pair<int, int>();
        const int growth_cost = prioritize_growth ? -preparation_growth_preference(candidate) : 0;
        return CandidateScore {
            .unblocked_lanes = regular_wave ? unblocked : 0,
            // A moving Boss should take real damage before it reaches the rear line.
            // Once there is an opening firing group, resume balancing the entire route.
            .thin_boss_opening_attack_cost = thin_boss_opening ? -boss_opening_weight : 0,
            .exposed_support = regular_wave ? review.exposed_support_units : 0,
            .boss_opening_weight_shortfall =
                opening_weight_floor > 0
                    ? std::max(0, opening_weight_floor - stationary_boss_attack_weight(candidate, opening_boss_cells))
                    : 0,
            .boss_interception_attack_cost =
                -boss_interception_attack_weight(candidate, boss_interception, fixed_healer),
            .boss_opening_uncovered = has_early_boss_positions && boss_sustained_attack_weight == 0,
            .boss_first_contact_uncovered = has_early_boss_positions && route.first_weight == 0,
            .boss_uncovered_waypoints = route.uncovered_waypoints,
            .boss_weakest_waypoint_cost = -route.weakest_weight,
            .boss_route_only_cost = has_early_boss_positions ? 0 : -route.total_weight,
            .boss_early_contact_floor_cost = -early_contact_floor,
            .boss_early_contact_sum_cost = -early_contact_sum,
            .estimated_boss_core_attack_cost =
                -sustained_boss_attack_weight(core_attack.opening, core_attack.supported) +
                core_attack.splash_exposure / 4,
            .boss_sustained_attack_cost = -boss_sustained_attack_weight,
            .boss_opening_cost = -boss_opening_weight,
            .boss_healed_attack_cost = -boss_supported_weight,
            .boss_idle_gate_units = boss_idle_gate_units,
            .lost_frontline_healing = lost_frontline_healing,
            .weakened_supported_reserve_lanes = weakened_supported_reserve_lanes,
            .lost_first_block_capacity = lost_first_block_capacity,
            .lost_gate_guard_lanes = lost_gate_guard_lanes,
            // Keep existing flight coverage before improving ground approach scores.
            .new_air_exit_gaps = std::max(0, air.uncovered_exits - initial_air.uncovered_exits),
            .new_air_approach_gaps = std::max(0, air.uncovered_approaches - initial_air.uncovered_approaches),
            .missing_gate_guard = prioritize_reserve && gate_guard_lanes == 0,
            .missing_gate_reserve = protect_gate_reserve && !has_gate_reserve,
            .lane_problem_count = prioritize_growth ? lane_problems : 0,
            .lost_block_capacity =
                prioritize_growth ? std::max(0, initial.balanced_block_capacity - review.balanced_block_capacity) : 0,
            .first_block_capacity_cost = regular_wave ? -first_block_capacity : 0,
            .dropped_ground_lane_risk = separated_hold_needed ? splash_ground_gaps : 0,
            .preparation_growth_cost = protect_gate_reserve ? 0 : growth_cost,
            .approach_penalty = regular_wave ? lane_problems * 1000 + uncovered_approach * 100 : 0,
            .block_capacity_cost = regular_wave ? -review.balanced_block_capacity : 0,
            .gate_guard_lanes_cost = prioritize_reserve ? -gate_guard_lanes : 0,
            .supported_reserve_lanes_cost = prioritize_reserve ? -supported_reserve_lanes : 0,
            .air_exit_gaps = air.uncovered_exits,
            .air_approach_gaps = air.uncovered_approaches,
            // Keep a staggered hold after a leak. This stress test represents
            // one local interruption, independently of the exact enemy skill.
            .splash_ground_gaps = splash_ground_gaps,
            .splash_ground_single_block_lanes = protect_gate_reserve ? splash_ground_single_block_lanes : 0,
            .air_backup_gaps = air.exits_without_backup,
            .air_weakest_sampled_attack_cost = -air.weakest_sampled_attack_weight,
            .air_total_sampled_attack_cost = -air.total_sampled_attack_weight,
            .supported_reserve_capacity_cost = prioritize_reserve ? -supported_reserve_capacity : 0,
            .air_waypoint_cost = -air.covered_waypoints,
            .weakest_lane_attack_weight_cost = prioritize_reserve ? -review.weakest_lane_attack_weight : 0,
            // After a leak, compare layer generation once survival and
            // engagement have tied. Keep the strongest defence available.
            .pressured_preparation_growth_cost = protect_gate_reserve ? growth_cost : 0,
            .boss_movement_cost = has_early_boss_positions ? -route.total_weight : 0,
            .placement_preference_cost = preference ? -preference(candidate) : 0
        };
    };
    auto best_score = score(result.units);
    const auto initial_score = best_score;
    std::pair<int, int> best_input_cost {};
    bool air_pairs_checked = false;
    bool ground_pairs_checked = false;
    while (result.evaluations < evaluation_budget) {
        auto best = result.units;
        auto next_score = best_score;
        auto next_input_cost = best_input_cost;
        const auto consider = [&](std::vector<DeploymentUnit> candidate) {
            const auto value = score(candidate);
            if (value > next_score || (value == next_score && next_input_cost.first == 0)) {
                return;
            }
            std::pair<int, int> input_cost {};
            if (available_input_steps) {
                int changed = 0;
                for (size_t member = 0; member < units.size(); ++member) {
                    changed +=
                        units[member].cell != candidate[member].cell ||
                        (candidate[member].facing_known &&
                         (!units[member].facing_known || units[member].facing != candidate[member].facing));
                }
                if (changed > *available_input_steps) {
                    return;
                }
                const auto sequence = sequence_deployment(units, candidate, 1500);
                const int inputs = deployment_input_steps_with_facing_repairs(sequence);
                if (!sequence.complete || inputs > *available_input_steps) {
                    return;
                }
                // Keep the preventive repair executable. An unrelated third
                // move would make this two-step defence fail the input gate.
                if (separated_hold_needed && value.dropped_ground_lane_risk < initial_score.dropped_ground_lane_risk &&
                    inputs > 2) {
                    return;
                }
                input_cost = { inputs, deployment_preference_input_cost(sequence) };
            }
            if (value == next_score && input_cost >= next_input_cost) {
                return;
            }
            next_score = value;
            next_input_cost = input_cost;
            best = std::move(candidate);
        };
        for (size_t index = 0; index < result.units.size() && result.evaluations < evaluation_budget; ++index) {
            const auto& actor = result.units[index];
            if (!actor.movable ||
                (prioritize_reserve && !actor.facing_known && actor.block_count > 1 && is_gate_approach(actor.cell))) {
                continue;
            }
            for (const auto cell : result.units[index].placement_cells) {
                if (result.evaluations >= evaluation_budget) {
                    break;
                }
                for (const char direction : std::string("ESWN")) {
                    if (result.evaluations >= evaluation_budget) {
                        break;
                    }
                    if (cell == result.units[index].cell && result.units[index].facing_known &&
                        direction == result.units[index].facing) {
                        continue;
                    }
                    auto candidate = result.units;
                    const auto occupied =
                        std::find_if(candidate.begin(), candidate.end(), [&](const DeploymentUnit& unit) {
                            return unit.cell == cell;
                        });
                    candidate[index].cell = cell;
                    candidate[index].facing = direction;
                    candidate[index].facing_known = true;
                    if (occupied != candidate.end() && occupied->id != actor.id) {
                        if (!occupied->movable || !accepts(*occupied, actor.cell)) {
                            continue;
                        }
                        occupied->cell = actor.cell;
                        const bool installs_gate_guard =
                            prioritize_reserve && (!available_input_steps || *available_input_steps >= 2) &&
                            actor.frontline && actor.holds_position && !actor.healer && actor.block_count == 1 &&
                            (!occupied->frontline || !occupied->holds_position || occupied->healer ||
                             occupied->block_count != 1) &&
                            is_gate_approach(cell);
                        if (installs_gate_guard && (occupied->facing_known || occupied->block_count > 1)) {
                            // A gate exchange can need new facings for both operators to
                            // retain the frontline's healing and the air-exit coverage.
                            occupied->facing_known = true;
                            for (const char displaced_facing : std::string_view("ESWN")) {
                                if (result.evaluations >= evaluation_budget) {
                                    break;
                                }
                                occupied->facing = displaced_facing;
                                consider(candidate);
                            }
                            continue;
                        }
                        if (!occupied->facing_known) {
                            continue;
                        }
                    }
                    consider(std::move(candidate));
                }
            }
        }
        if (!ground_pairs_checked && separated_hold_needed && available_input_steps.value_or(0) >= 2 &&
            next_score.dropped_ground_lane_risk > 0 && result.evaluations < evaluation_budget) {
            ground_pairs_checked = true;
            // Advancing a blocker can break healing until the medic takes the
            // vacated tile. Compare the complete formation before either move.
            const int current_risk = next_score.dropped_ground_lane_risk;
            for (size_t index = 0; index < result.units.size() && result.evaluations < evaluation_budget; ++index) {
                const auto& blocker = result.units[index];
                if (!blocker.movable || !blocker.frontline || !blocker.holds_position || blocker.block_count <= 0 ||
                    !blocker.facing_known) {
                    continue;
                }
                for (const auto& cell : blocker.placement_cells) {
                    if (result.evaluations >= evaluation_budget ||
                        std::ranges::find(result.units, cell, &DeploymentUnit::cell) != result.units.end()) {
                        continue;
                    }
                    auto candidate = result.units;
                    candidate[index].cell = cell;
                    if (ground_splash_risk(candidate, lanes, deployable_cells).first >= current_risk) {
                        continue;
                    }
                    for (size_t support = 0; support < result.units.size(); ++support) {
                        const auto& medic = result.units[support];
                        if (!medic.healer || !medic.movable) {
                            continue;
                        }
                        for (const auto& target : medic.placement_cells) {
                            const auto occupant = std::ranges::find(candidate, target, &DeploymentUnit::cell);
                            if (occupant != candidate.end() && occupant->id != medic.id) {
                                continue;
                            }
                            candidate[support].cell = target;
                            candidate[support].facing_known = true;
                            for (const char facing : std::string_view("ESWN")) {
                                if (result.evaluations >= evaluation_budget) {
                                    break;
                                }
                                candidate[support].facing = facing;
                                consider(candidate);
                            }
                            candidate[support] = medic;
                        }
                    }
                }
            }
        }
        if (!air_pairs_checked && regular_wave && available_input_steps.value_or(0) >= 2 &&
            initial_air.uncovered_exits == 0 && next_score.air_backup_gaps > 0 &&
            next_score.air_backup_gaps == best_score.air_backup_gaps && result.evaluations < evaluation_budget) {
            air_pairs_checked = true;
            const auto before = review_air_routes(best, air_routes);
            const int pair_budget = std::min(96, evaluation_budget - result.evaluations);
            int pair_evaluations = 0;
            consider_air_shooter_pairs(result.units, air_routes, before, [&](const auto& candidate) {
                const auto after = review_air_routes(candidate, air_routes);
                if (4LL * after.weakest_sampled_attack_weight >= 3LL * before.weakest_sampled_attack_weight) {
                    consider(candidate);
                }
                return ++pair_evaluations < pair_budget;
            });
        }
        if (!regular_wave && next_score == best_score && next_input_cost == best_input_cost) {
            // An exchange can preserve coverage only when both units turn.
            // Try the paired facings after single-unit changes stall.
            for (size_t first = 0; first < result.units.size() && result.evaluations < evaluation_budget; ++first) {
                const auto& a = result.units[first];
                if (!a.movable || !a.facing_known) {
                    continue;
                }
                for (size_t second = first + 1; second < result.units.size() && result.evaluations < evaluation_budget;
                     ++second) {
                    const auto& b = result.units[second];
                    if (!b.movable || !b.facing_known || !accepts(a, b.cell) || !accepts(b, a.cell)) {
                        continue;
                    }
                    for (const char facing_a : std::string_view("ESWN")) {
                        if (facing_a == a.facing || result.evaluations >= evaluation_budget) {
                            continue;
                        }
                        for (const char facing_b : std::string_view("ESWN")) {
                            if (result.evaluations >= evaluation_budget) {
                                break;
                            }
                            if (facing_b == b.facing) {
                                continue;
                            }
                            auto candidate = result.units;
                            candidate[first].cell = b.cell;
                            candidate[first].facing = facing_a;
                            candidate[second].cell = a.cell;
                            candidate[second].facing = facing_b;
                            consider(std::move(candidate));
                        }
                    }
                }
            }
        }
        if (next_score == best_score && next_input_cost == best_input_cost) {
            break;
        }
        best_score = next_score;
        best_input_cost = next_input_cost;
        result.units = std::move(best);
    }
    result.found = review_deployment(result.units, lanes, deployable_cells, fixed_healer).static_constraints_met;
    result.unblocked_lanes_improvement = initial_score.unblocked_lanes - best_score.unblocked_lanes;
    result.score_improvement = (initial_score.exposed_support - best_score.exposed_support) * 10'000 +
                               initial_score.approach_penalty - best_score.approach_penalty;
    result.blocking_capacity_improvement = initial_score.block_capacity_cost - best_score.block_capacity_cost;
    result.first_block_capacity_improvement =
        initial_score.first_block_capacity_cost - best_score.first_block_capacity_cost;
    result.gate_guard_lanes_improvement = initial_score.gate_guard_lanes_cost - best_score.gate_guard_lanes_cost;
    result.gate_reserve_acquired = initial_score.missing_gate_reserve && !best_score.missing_gate_reserve;
    result.supported_reserve_lanes_improvement =
        initial_score.supported_reserve_lanes_cost - best_score.supported_reserve_lanes_cost;
    result.supported_reserve_capacity_improvement =
        initial_score.supported_reserve_capacity_cost - best_score.supported_reserve_capacity_cost;
    result.ground_splash_backup_improvement = initial_score.splash_ground_gaps - best_score.splash_ground_gaps;
    result.ground_splash_single_block_lanes_improvement =
        initial_score.splash_ground_single_block_lanes - best_score.splash_ground_single_block_lanes;
    result.air_approach_improvement = initial_score.air_approach_gaps - best_score.air_approach_gaps;
    result.air_exit_improvement = initial_score.air_exit_gaps - best_score.air_exit_gaps;
    result.air_exit_backup_improvement = initial_score.air_backup_gaps - best_score.air_backup_gaps;
    result.air_waypoints_improvement = initial_score.air_waypoint_cost - best_score.air_waypoint_cost;
    result.air_weakest_sampled_attack_improvement =
        initial_score.air_weakest_sampled_attack_cost - best_score.air_weakest_sampled_attack_cost;
    result.air_total_sampled_attack_improvement =
        initial_score.air_total_sampled_attack_cost - best_score.air_total_sampled_attack_cost;
    result.weakest_lane_attack_weight_before = -initial_score.weakest_lane_attack_weight_cost;
    result.weakest_lane_attack_weight_improvement =
        initial_score.weakest_lane_attack_weight_cost - best_score.weakest_lane_attack_weight_cost;
    result.boss_movement_coverage_improvement = initial_score.boss_route_only_cost + initial_score.boss_movement_cost -
                                                best_score.boss_route_only_cost - best_score.boss_movement_cost;
    result.boss_uncovered_waypoints_improvement =
        initial_score.boss_uncovered_waypoints - best_score.boss_uncovered_waypoints;
    result.boss_weakest_waypoint_improvement =
        initial_score.boss_weakest_waypoint_cost - best_score.boss_weakest_waypoint_cost;
    result.boss_early_contact_floor_improvement =
        initial_score.boss_early_contact_floor_cost - best_score.boss_early_contact_floor_cost;
    result.boss_early_contact_sum_improvement =
        initial_score.boss_early_contact_sum_cost - best_score.boss_early_contact_sum_cost;
    result.boss_interception_attack_improvement =
        initial_score.boss_interception_attack_cost - best_score.boss_interception_attack_cost;
    result.boss_coverage_improvement = stationary_boss_attack_weight(result.units, opening_boss_cells) -
                                       stationary_boss_attack_weight(units, opening_boss_cells);
    result.boss_estimated_attack_improvement = initial_score.boss_opening_cost - best_score.boss_opening_cost;
    result.boss_supported_attack_improvement =
        initial_score.boss_healed_attack_cost - best_score.boss_healed_attack_cost;
    result.estimated_boss_core_attack_improvement =
        initial_score.estimated_boss_core_attack_cost - best_score.estimated_boss_core_attack_cost;
    result.boss_sustained_attack_improvement =
        initial_score.boss_sustained_attack_cost - best_score.boss_sustained_attack_cost;
    if (boss_splash_stun) {
        result.boss_splash_exposure_before =
            boss_attack_weights(units, opening_boss_cells, fixed_healer, true).splash_exposure;
        result.boss_splash_exposure_after =
            boss_attack_weights(result.units, opening_boss_cells, fixed_healer, true).splash_exposure;
    }
    result.preparation_growth_preference_improvement =
        initial_score.preparation_growth_cost + initial_score.pressured_preparation_growth_cost -
        best_score.preparation_growth_cost - best_score.pressured_preparation_growth_cost;
    result.preference_improvement = initial_score.placement_preference_cost - best_score.placement_preference_cost;
    result.improved = best_score < initial_score;
    result.budget_exhausted = result.evaluations >= evaluation_budget;
    result.reason = result.found ? "Static coverage constraints satisfied; movement sequence and live pose unverified"
                                 : "No satisfying layout found by bounded local search; infeasibility is not proven";
    return result;
}

int asst::spa::deployment_preference_input_cost(const DeploymentSequence& sequence)
{
    int cost = 0;
    for (const auto& step : sequence.steps) {
        cost += step.kind == DeploymentStepKind::Face ? 100 : 250;
    }
    const auto unplanned_facings =
        deployment_input_steps_with_facing_repairs(sequence) - static_cast<int>(sequence.steps.size());
    return cost + unplanned_facings * 100;
}

int asst::spa::deployment_input_steps_with_facing_repairs(const DeploymentSequence& sequence)
{
    std::set<std::string> pending_facing;
    for (const auto& step : sequence.steps) {
        // Any later action by the displaced operator sets its own facing.
        pending_facing.erase(step.unit);
        if (step.kind == DeploymentStepKind::Swap) {
            pending_facing.insert(step.displaced);
        }
    }
    return static_cast<int>(sequence.steps.size() + pending_facing.size());
}

bool asst::spa::deployment_change_worth_input(
    const DeploymentProposal& proposal,
    const DeploymentSequence& sequence,
    std::optional<int> urgent_reserve_input_budget)
{
    if (!proposal.input_complete || !proposal.improved || !sequence.complete || sequence.steps.empty()) {
        return false;
    }
    if (proposal.unblocked_lanes_improvement > 0 || proposal.score_improvement > 0 ||
        proposal.blocking_capacity_improvement > 0 || proposal.first_block_capacity_improvement > 0 ||
        proposal.boss_movement_coverage_improvement > 0 || proposal.boss_uncovered_waypoints_improvement > 0 ||
        proposal.boss_weakest_waypoint_improvement > 0 || proposal.boss_sustained_attack_improvement > 0 ||
        proposal.boss_early_contact_floor_improvement > 0 || proposal.boss_early_contact_sum_improvement > 0 ||
        proposal.boss_interception_attack_improvement > 0 || proposal.estimated_boss_core_attack_improvement > 0) {
        return true;
    }
    const int input_steps = deployment_input_steps_with_facing_repairs(sequence);
    // Replacing the occupant of the last tile may require a swap and restoring its facing.
    if ((proposal.gate_guard_lanes_improvement > 0 || proposal.gate_reserve_acquired) &&
        input_steps <= urgent_reserve_input_budget.value_or(std::max(2, proposal.gate_guard_lanes_improvement))) {
        return true;
    }
    if ((proposal.ground_splash_backup_improvement > 0 ||
         (proposal.ground_splash_backup_improvement == 0 &&
          proposal.ground_splash_single_block_lanes_improvement > 0)) &&
        input_steps <= urgent_reserve_input_budget.value_or(2)) {
        return true;
    }
    if (proposal.supported_reserve_lanes_improvement > 0 &&
        input_steps <= urgent_reserve_input_budget.value_or(proposal.supported_reserve_lanes_improvement)) {
        return true;
    }
    if (proposal.supported_reserve_capacity_improvement > 0 && input_steps <= urgent_reserve_input_budget.value_or(1)) {
        return true;
    }
    if (proposal.air_exit_improvement > 0 ||
        (proposal.air_exit_improvement == 0 &&
         ((proposal.air_approach_improvement >= 0 && proposal.air_exit_backup_improvement > 0 && input_steps <= 2) ||
          proposal.air_approach_improvement >= input_steps ||
          (proposal.air_approach_improvement == 0 && proposal.air_waypoints_improvement >= 2 * input_steps)))) {
        return true;
    }
    constexpr int min_air_attack_gain_per_input = 200;
    if (proposal.air_exit_improvement >= 0 && proposal.air_approach_improvement >= 0 &&
        (proposal.air_weakest_sampled_attack_improvement >= min_air_attack_gain_per_input * input_steps ||
         (proposal.air_weakest_sampled_attack_improvement >= 0 &&
          proposal.air_total_sampled_attack_improvement >= 2 * min_air_attack_gain_per_input * input_steps))) {
        return true;
    }
    constexpr int minimum_attack_gain_per_input = 70;
    if (proposal.weakest_lane_attack_weight_improvement >= minimum_attack_gain_per_input * input_steps) {
        return true;
    }
    // One additional covered approach cell is worth 200 preference points;
    // it cannot alone justify a 250-point relocation. A new lane (2500),
    // actual growth relationship (600/1200), or meaningful frontline advance
    // (800 per tile) can still pay for the required physical changes.
    return std::max(proposal.preference_improvement, proposal.preparation_growth_preference_improvement) >=
           deployment_preference_input_cost(sequence);
}

asst::spa::DeploymentSequence asst::spa::sequence_deployment(
    const std::vector<DeploymentUnit>& current,
    const std::vector<DeploymentUnit>& target,
    int state_budget)
{
    DeploymentSequence result;
    result.reason = "Incomplete movement input or unit-specific terrain evidence";
    if (current.empty() || current.size() > 20 || current.size() != target.size() || state_budget < 1 ||
        state_budget > 10'000) {
        return result;
    }
    std::set<std::string> ids;
    std::set<BoardCell> occupied;
    std::set<BoardCell> goals;
    std::vector<BoardCell> start;
    std::vector<BoardCell> goal;
    std::vector<char> facings;
    std::vector<bool> target_facings_known;
    const auto accepts = [&](size_t index, BoardCell cell) {
        const auto& cells = current[index].placement_cells;
        return std::find(cells.begin(), cells.end(), cell) != cells.end();
    };
    for (size_t index = 0; index < current.size(); ++index) {
        const auto& unit = current[index];
        const auto destination =
            std::find_if(target.begin(), target.end(), [&](const DeploymentUnit& item) { return item.id == unit.id; });
        if (unit.id.empty() || !ids.insert(unit.id).second || !occupied.insert(unit.cell).second ||
            destination == target.end() || !goals.insert(destination->cell).second || !accepts(index, unit.cell) ||
            !accepts(index, destination->cell) ||
            (std::string("ESWN").find(unit.facing) == std::string::npos && (unit.facing != '\0' || !unit.movable)) ||
            std::string("ESWN").find(destination->facing) == std::string::npos ||
            (!destination->facing_known && unit.cell != destination->cell) ||
            (!unit.movable && (unit.cell != destination->cell || unit.facing != destination->facing ||
                               (destination->facing_known && !unit.facing_known)))) {
            return result;
        }
        start.push_back(unit.cell);
        goal.push_back(destination->cell);
        facings.push_back(destination->facing);
        target_facings_known.push_back(destination->facing_known);
    }
    const auto can_move = [&](size_t index) {
        return current[index].movable && target_facings_known[index];
    };

    struct Node
    {
        std::vector<BoardCell> cells;
        size_t parent;
        DeploymentStep step;
    };

    std::vector<Node> nodes { { start, 0, {} } };
    std::set<std::vector<BoardCell>> visited { start };
    size_t solved = std::numeric_limits<size_t>::max();
    for (size_t head = 0; head < nodes.size(); ++head) {
        ++result.explored_states;
        const auto cells = nodes[head].cells;
        if (cells == goal) {
            solved = head;
            break;
        }
        const auto append = [&](size_t index, BoardCell cell) {
            if (!can_move(index)) {
                return;
            }
            auto next = cells;
            const auto found = std::find(next.begin(), next.end(), cell);
            const size_t other = static_cast<size_t>(found - next.begin());
            DeploymentStep step { DeploymentStepKind::Move, current[index].id, {}, cells[index], cell, facings[index] };
            if (other < current.size()) {
                if (other == index || !can_move(other) || !accepts(other, cells[index])) {
                    return;
                }
                next[other] = cells[index];
                step.kind = DeploymentStepKind::Swap;
                step.displaced = current[other].id;
            }
            next[index] = cell;
            if (visited.contains(next)) {
                return;
            }
            if (nodes.size() >= static_cast<size_t>(state_budget)) {
                result.budget_exhausted = true;
                return;
            }
            visited.insert(next);
            nodes.push_back({ std::move(next), head, std::move(step) });
        };
        const auto destination_occupant = [&](size_t index) {
            return static_cast<size_t>(std::find(cells.begin(), cells.end(), goal[index]) - cells.begin());
        };
        const auto leads_to_vacancy = [&](size_t index) {
            for (size_t depth = 0; depth < current.size(); ++depth) {
                if (index == current.size()) {
                    return true;
                }
                if (!can_move(index)) {
                    return false;
                }
                index = destination_occupant(index);
            }
            return false;
        };
        for (size_t index = 0; index < current.size(); ++index) {
            if (cells[index] == goal[index]) {
                continue;
            }
            const size_t other = destination_occupant(index);
            // An open chain can move in reverse dependency order. Swapping
            // its occupants adds receiver checks and intermediate positions.
            if (other < current.size() && leads_to_vacancy(other)) {
                continue;
            }
            append(index, goal[index]);
            if (other == current.size()) {
                continue;
            }
            // If a direct swap violates terrain restrictions, clear its destination through a verified empty cell.
            if (!accepts(other, cells[index])) {
                for (const auto buffer : current[other].placement_cells) {
                    if (std::find(cells.begin(), cells.end(), buffer) == cells.end()) {
                        append(other, buffer);
                    }
                }
            }
        }
    }
    if (solved >= nodes.size() || nodes[solved].cells != goal) {
        result.reason = "No movement sequence found within the bounded search; infeasibility is not proven";
        return result;
    }
    for (size_t node = solved; node != 0; node = nodes[node].parent) {
        result.steps.push_back(nodes[node].step);
    }
    std::reverse(result.steps.begin(), result.steps.end());
    // Each move commits the actor's planned facing. A unit displaced by
    // its last swap can still need a facing action at its new cell.
    for (size_t index = 0; index < current.size(); ++index) {
        const auto last_move =
            std::find_if(result.steps.rbegin(), result.steps.rend(), [&](const DeploymentStep& step) {
                return step.unit == current[index].id || step.displaced == current[index].id;
            });
        const bool needs_facing = target_facings_known[index] &&
                                  (last_move != result.steps.rend()
                                       ? last_move->displaced == current[index].id
                                       : !current[index].facing_known || current[index].facing != facings[index]);
        if (needs_facing) {
            result.steps.push_back(
                { DeploymentStepKind::Face, current[index].id, {}, goal[index], goal[index], facings[index] });
        }
    }
    result.complete = true;
    result.reason = "Terrain-compatible sequence generated; runtime identity and direction verification still required";
    return result;
}
