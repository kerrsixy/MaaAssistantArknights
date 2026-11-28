#include "SPAEgirPolicy.h"
#include "SPAPlacementPolicy.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <tuple>

int asst::spa::egir_output_priority(const std::string& name)
{
    static const std::array<std::string, 6> names { "克莱门莎", "乌尔比安", "幽灵鲨", "斯卡蒂", "安哲拉", "歌蕾蒂娅" };
    const auto found = std::find(names.begin(), names.end(), name);
    return found == names.end() ? 0 : static_cast<int>(names.end() - found);
}

std::optional<std::string> asst::spa::designate_egir_output(std::vector<EgirEntity>& entities)
{
    EgirEntity* selected = nullptr;
    int highest = 0;
    bool ambiguous = false;
    for (auto& unit : entities) {
        if (!unit.egir_member || unit.intent == EgirIntent::ProtectedSupport) {
            continue;
        }
        unit.intent = EgirIntent::Relay;
        const int priority = egir_output_priority(unit.name);
        if (priority == 0 || !unit.base_attack || *unit.base_attack <= 0 || !unit.block_count ||
            *unit.block_count <= 0) {
            continue;
        }
        if (priority > highest) {
            selected = &unit;
            highest = priority;
            ambiguous = false;
        }
        else if (priority == highest) {
            ambiguous = true;
        }
    }
    if (!selected || ambiguous) {
        return std::nullopt;
    }
    selected->intent = EgirIntent::Core;
    return selected->id;
}

std::optional<std::string> asst::spa::egir_output_on_reached_target(
    std::vector<EgirEntity>& entities,
    const std::vector<DeploymentUnit>& target,
    std::string_view core)
{
    if (entities.empty() || entities.size() != target.size() || core.empty()) {
        return std::nullopt;
    }
    EgirEntity* selected = nullptr;
    std::set<BoardCell> matched_cells;
    for (const auto& planned : target) {
        auto actual = std::ranges::find_if(entities, [&](const auto& unit) {
            return unit.cell == planned.cell && (unit.id == planned.id || unit.name == planned.id) && unit.facing &&
                   unit.facing == planned.facing;
        });
        if (actual == entities.end() || !matched_cells.insert(actual->cell).second) {
            return std::nullopt;
        }
        if (planned.id == core) {
            if (selected || !actual->egir_member || actual->intent == EgirIntent::ProtectedSupport) {
                return std::nullopt;
            }
            selected = &*actual;
        }
    }
    if (!selected) {
        return std::nullopt;
    }
    for (auto& unit : entities) {
        if (unit.egir_member && unit.intent != EgirIntent::ProtectedSupport) {
            unit.intent = &unit == selected ? EgirIntent::Core : EgirIntent::Relay;
        }
    }
    return selected->id;
}

std::optional<asst::spa::DeploymentStep>
    asst::spa::egir_field_step(const DeploymentStep& step, const std::vector<EgirPlacementUnit>& units)
{
    const auto find = [&](const std::string& id) {
        return std::ranges::find_if(units, [&](const auto& unit) { return unit.entity.id == id; });
    };
    const auto copies = [&](const std::string& name) {
        return std::ranges::count_if(units, [&](const auto& unit) { return unit.entity.name == name; });
    };
    const auto source = find(step.unit);
    if (source == units.end() ||
        (copies(source->entity.name) > 1 &&
         (step.kind != DeploymentStepKind::Face || step.from != source->entity.cell || step.to != step.from))) {
        return std::nullopt;
    }
    auto input = step;
    input.unit = source->entity.name;
    if (!step.displaced.empty()) {
        const auto displaced = find(step.displaced);
        if (displaced == units.end() || copies(displaced->entity.name) != 1) {
            return std::nullopt;
        }
        input.displaced = displaced->entity.name;
    }
    return input;
}

asst::spa::EgirConsumptionProjection asst::spa::project_egir_mark_closure(
    const std::vector<EgirEntity>& entities,
    bool pact_active,
    EgirSixMemberRule six_member_rule)
{
    EgirConsumptionProjection result;
    result.active = pact_active;
    if (entities.empty() || entities.size() > 8) {
        result.problems.emplace_back("Missing or excessive physical field entities");
        return result;
    }
    std::set<std::string> ids, names;
    std::map<BoardCell, size_t> cells;
    std::vector<size_t> order;
    for (size_t index = 0; index < entities.size(); ++index) {
        const auto& unit = entities[index];
        if (unit.id.empty() || unit.name.empty() || !ids.insert(unit.id).second ||
            !cells.emplace(unit.cell, index).second || unit.cell.first < 0 || unit.cell.first > 10 ||
            unit.cell.second < 0 || unit.cell.second > 4 || unit.tier < 0 || unit.tier > 6 ||
            (unit.base_attack && (!std::isfinite(*unit.base_attack) || *unit.base_attack < 0)) ||
            (unit.block_count && *unit.block_count < 0) ||
            (unit.hp_before_consumption &&
             (!std::isfinite(*unit.hp_before_consumption) || *unit.hp_before_consumption <= 0)) ||
            (unit.damage_per_mark && (!std::isfinite(*unit.damage_per_mark) || *unit.damage_per_mark < 0))) {
            result.problems.emplace_back("Invalid identity, cell or declared combat observation");
            return result;
        }
        if (unit.egir_member) {
            if (unit.counts_for_literal_egir_milestone) {
                names.insert(unit.name);
            }
            order.push_back(index);
            if (pact_active && (std::string("ENSW").find(unit.facing) == std::string::npos || !unit.facing)) {
                result.problems.emplace_back("Egir facing is unobserved");
                return result;
            }
        }
    }
    result.distinct_egir_members = static_cast<int>(names.size());
    if (pact_active && names.size() >= 6) {
        if (six_member_rule == EgirSixMemberRule::Revive) {
            result.base_six_member_revive_limit = 3;
        }
        else {
            result.six_member_bench_replacement_limit = 3;
        }
    }
    if (!pact_active) {
        result.complete = true;
        result.conditional_unique_target_layers = 0;
        return result;
    }
    // Column then row: printed current-season left/top priority. Do not use
    // an operator-name sort or the older season's bottom-first priority.
    std::sort(order.begin(), order.end(), [&](size_t left, size_t right) {
        return entities[left].cell < entities[right].cell;
    });
    const auto front = [&](size_t index) -> std::optional<size_t> {
        const auto& unit = entities[index];
        auto cell = unit.cell;
        cell.first += unit.facing == 'E' ? 1 : unit.facing == 'W' ? -1 : 0;
        cell.second += unit.facing == 'S' ? 1 : unit.facing == 'N' ? -1 : 0;
        const auto found = cells.find(cell);
        return found == cells.end() ? std::nullopt : std::optional(found->second);
    };
    std::vector<std::set<size_t>> marks(entities.size());
    std::vector<int> received(entities.size());
    for (const size_t source : order) {
        std::deque<size_t> pending;
        if (const auto target = front(source)) {
            pending.push_back(*target);
        }
        while (!pending.empty()) {
            const auto target = pending.front();
            pending.pop_front();
            if (target == source || marks[source].contains(target) || marks[target].contains(source)) {
                continue;
            }
            marks[source].insert(target);
            ++received[target];
            if (entities[target].egir_member) {
                if (const auto next = front(target)) {
                    pending.push_back(*next);
                }
            }
        }
        EgirConsumptionSource report;
        report.source = entities[source].id;
        report.inherited_base_attack = 0;
        report.inherited_block_count = 0;
        for (const size_t target : marks[source]) {
            const auto& victim = entities[target];
            report.marked_targets.push_back(victim.id);
            if (report.inherited_base_attack && victim.base_attack) {
                *report.inherited_base_attack += *victim.base_attack;
            }
            else {
                report.inherited_base_attack.reset();
            }
            if (report.inherited_block_count && victim.block_count) {
                *report.inherited_block_count += *victim.block_count;
            }
            else {
                report.inherited_block_count.reset();
            }
        }
        result.sources.push_back(std::move(report));
    }
    result.conditional_unique_target_layers = 0;
    for (size_t index = 0; index < entities.size(); ++index) {
        if (!received[index]) {
            continue;
        }
        const auto& unit = entities[index];
        const bool protected_target = unit.intent == EgirIntent::Core || unit.intent == EgirIntent::ProtectedSupport;
        EgirConsumptionVictim victim { unit.id, received[index], std::nullopt, protected_target };
        if (unit.hp_before_consumption && unit.damage_per_mark) {
            victim.defeated = *unit.hp_before_consumption <= received[index] * *unit.damage_per_mark;
        }
        if (protected_target) {
            result.problems.emplace_back("Consumption marks a protected core or support entity");
        }
        if (result.conditional_unique_target_layers && unit.tier > 0) {
            *result.conditional_unique_target_layers += unit.tier;
        }
        else {
            result.conditional_unique_target_layers.reset();
        }
        result.victims.push_back(std::move(victim));
    }
    result.complete = true;
    return result;
}

bool asst::spa::append_egir_defended_member(
    std::vector<std::string>& prefix,
    const std::vector<EgirPlacementUnit>& units,
    const std::string& name,
    BoardCell home)
{
    const BoardCell target(home.first + 1 + static_cast<int>(prefix.size()), home.second);
    const auto found = std::find_if(units.begin(), units.end(), [&](const auto& unit) {
        return unit.entity.name == name && unit.entity.egir_member && (!prefix.empty() || unit.eligible_chain_head) &&
               std::find(prefix.begin(), prefix.end(), unit.entity.id) == prefix.end() &&
               std::find(unit.deployment.placement_cells.begin(), unit.deployment.placement_cells.end(), target) !=
                   unit.deployment.placement_cells.end() &&
               (!unit.required_cell || *unit.required_cell == target) &&
               (!unit.required_facing || *unit.required_facing == 'E') &&
               (unit.deployment.movable || (unit.entity.cell == target && unit.entity.facing == 'E'));
    });
    if (found == units.end()) {
        return false;
    }
    prefix.push_back(found->entity.id);
    return true;
}

bool asst::spa::append_egir_defended_name(
    std::vector<std::string>& names,
    const std::vector<EgirPlacementUnit>& units,
    const std::string& name,
    BoardCell home,
    char head_facing)
{
    if (names.size() >= 3 || !head_facing || std::string("ENSW").find(head_facing) == std::string::npos ||
        std::find(names.begin(), names.end(), name) != names.end()) {
        return false;
    }
    auto wanted = names;
    wanted.push_back(name);
    const auto advance = [](BoardCell cell, char facing) {
        cell.first += facing == 'E' ? 1 : facing == 'W' ? -1 : 0;
        cell.second += facing == 'S' ? 1 : facing == 'N' ? -1 : 0;
        return cell;
    };
    std::set<size_t> used;
    std::set<BoardCell> taken;
    std::function<bool(size_t, BoardCell)> visit = [&](size_t offset, BoardCell cell) {
        for (size_t i = 0; i < units.size(); ++i) {
            const auto& unit = units[i];
            if (used.contains(i) || taken.contains(cell) || unit.entity.name != wanted[offset] ||
                !unit.entity.egir_member || unit.entity.intent == EgirIntent::ProtectedSupport ||
                (offset == 0 && !unit.eligible_chain_head) ||
                (offset == 0 && ((!unit.deployment.movable && unit.entity.facing != head_facing) ||
                                 (unit.required_facing && *unit.required_facing != head_facing))) ||
                (!unit.deployment.movable && !unit.entity.facing) ||
                (!unit.deployment.movable && unit.entity.cell != cell) ||
                (unit.required_cell && *unit.required_cell != cell) ||
                std::find(unit.deployment.placement_cells.begin(), unit.deployment.placement_cells.end(), cell) ==
                    unit.deployment.placement_cells.end()) {
                continue;
            }
            if (offset + 1 == wanted.size()) {
                return true;
            }
            used.insert(i);
            taken.insert(cell);
            for (const char direction : std::string("ENSW")) {
                if ((offset == 0 && direction != head_facing) ||
                    (!unit.deployment.movable && direction != unit.entity.facing) ||
                    (unit.required_facing && direction != *unit.required_facing)) {
                    continue;
                }
                if (visit(offset + 1, advance(cell, direction))) {
                    return true;
                }
            }
            taken.erase(cell);
            used.erase(i);
        }
        return false;
    };
    if (!visit(0, advance(home, head_facing))) {
        return false;
    }
    names = std::move(wanted);
    return true;
}

static bool egir_boss_cell_overlaps(const asst::spa::DeploymentUnit& unit, asst::spa::BoardCell cell, bool allow_skill)
{
    const auto [col, row] = unit.cell;
    return asst::spa::boss_attack_overlaps_cell(unit, cell) ||
           (allow_skill &&
            asst::spa::grid_range_covers(col, row, unit.facing, cell.first, cell.second, unit.boss_skill_attack_range));
}

static bool egir_boss_opening_overlaps(
    const asst::spa::DeploymentUnit& unit,
    const asst::spa::EgirFormationContext& context,
    bool allow_skill)
{
    if (context.boss_cells.empty()) {
        return false;
    }
    const auto overlaps = [&](asst::spa::BoardCell cell) {
        return egir_boss_cell_overlaps(unit, cell, allow_skill);
    };
    return context.boss_cells_are_alternatives ? std::ranges::all_of(context.boss_cells, overlaps)
                                               : std::ranges::any_of(context.boss_cells, overlaps);
}

static bool
    egir_boss_pose_reaches(const asst::spa::DeploymentUnit& unit, const asst::spa::EgirFormationContext& context)
{
    return egir_boss_opening_overlaps(unit, context, true) ||
           (!context.stationary_boss && !context.boss_cells_are_alternatives &&
            std::ranges::any_of(context.boss_movement_waypoints, [&](asst::spa::BoardCell cell) {
                return asst::spa::boss_attack_overlaps_cell(unit, cell);
            }));
}

static bool
    egir_boss_early_basic_attack(const asst::spa::DeploymentUnit& unit, const asst::spa::EgirFormationContext& context)
{
    if (context.stationary_boss && context.estimated_stationary_boss_spawn && unit.damage_output && unit.range_known) {
        const auto [col, row] = *context.estimated_stationary_boss_spawn;
        const auto distance_to_spawn = [&](asst::spa::BoardCell cell) {
            return std::abs(cell.first - col) + std::abs(cell.second - row);
        };
        const int distance = distance_to_spawn(unit.cell);
        // Overlap with an estimated footprint remains useful for coverage.
        // Treat it as a preferred opening pose only if the attack reaches
        // toward the spawn or the unit already occupies that spawn cell.
        return distance == 0 || std::ranges::any_of(context.boss_cells, [&](auto cell) {
                   return distance_to_spawn(cell) < distance && asst::spa::range_covers(unit, cell);
               });
    }
    return unit.damage_output && unit.range_known &&
           (egir_boss_opening_overlaps(unit, context, false) ||
            (!context.stationary_boss && !context.boss_cells_are_alternatives &&
             !context.boss_movement_waypoints.empty() &&
             asst::spa::boss_attack_overlaps_cell(unit, context.boss_movement_waypoints.front())));
}

bool asst::spa::egir_marked_for_consumption(const EgirConsumptionProjection& projection, std::string_view physical_id)
{
    return std::ranges::find(projection.victims, physical_id, &EgirConsumptionVictim::id) != projection.victims.end();
}

static bool egir_attacker_survives(
    const asst::spa::DeploymentUnit& unit,
    const asst::spa::EgirConsumptionProjection& consumption)
{
    return unit.damage_output && !unit.healer && unit.range_known &&
           !asst::spa::egir_marked_for_consumption(consumption, unit.id);
}

asst::spa::AirRouteCoverage asst::spa::review_egir_air_routes(
    const std::vector<DeploymentUnit>& units,
    const EgirConsumptionProjection& consumption,
    const AirRoutes& paths)
{
    if (!consumption.complete || paths.empty()) {
        return {};
    }
    std::vector<DeploymentUnit> surviving_shooters;
    for (const auto& unit : units) {
        if (unit.can_attack_air && egir_attacker_survives(unit, consumption)) {
            surviving_shooters.push_back(unit);
        }
    }
    return review_air_routes(surviving_shooters, paths);
}

static int egir_surviving_opening_attackers(
    const std::vector<asst::spa::DeploymentUnit>& units,
    const asst::spa::EgirConsumptionProjection& consumption,
    const asst::spa::EgirFormationContext& context)
{
    return static_cast<int>(std::ranges::count_if(units, [&](const auto& unit) {
        return egir_attacker_survives(unit, consumption) && egir_boss_opening_overlaps(unit, context, false);
    }));
}

static double egir_stationary_boss_basic_attack_weight(
    const std::vector<asst::spa::EgirPlacementUnit>& roster,
    const std::vector<asst::spa::DeploymentUnit>& units,
    const asst::spa::EgirConsumptionProjection& consumption,
    const asst::spa::EgirFormationContext& context)
{
    if (!context.stationary_boss || std::ranges::any_of(roster, [](const auto& entry) {
            const auto& unit = entry.deployment;
            return !entry.entity.base_attack || (unit.damage_output && !unit.healer && unit.range_known &&
                                                 (!unit.basic_attack_weight || *entry.entity.base_attack <= 0));
        })) {
        return 0.0;
    }
    // Compare baseline attack rates on the same roster. Each source's inherited
    // attack uses its own attack interval. Skills, gear and mitigation are separate.
    double total = 0.0;
    for (size_t index = 0; index < units.size(); ++index) {
        const auto& unit = units[index];
        if (!egir_attacker_survives(unit, consumption) || !egir_boss_opening_overlaps(unit, context, false)) {
            continue;
        }
        const auto source = std::ranges::find(consumption.sources, unit.id, &asst::spa::EgirConsumptionSource::source);
        const double inherited =
            source == consumption.sources.end() ? 0.0 : source->inherited_base_attack.value_or(0.0);
        total += unit.basic_attack_weight.value_or(0) * (1.0 + inherited / *roster[index].entity.base_attack);
    }
    return total;
}

static int egir_surviving_attackers_movement_coverage(
    const std::vector<asst::spa::DeploymentUnit>& units,
    const asst::spa::EgirConsumptionProjection& consumption,
    const asst::spa::EgirFormationContext& context)
{
    if (context.stationary_boss || context.boss_cells_are_alternatives) {
        return 0;
    }
    return static_cast<int>(std::ranges::count_if(context.boss_movement_waypoints, [&](asst::spa::BoardCell cell) {
        return std::ranges::any_of(units, [&](const auto& unit) {
            return egir_attacker_survives(unit, consumption) && asst::spa::boss_attack_overlaps_cell(unit, cell);
        });
    }));
}

asst::spa::EgirFormationPlan asst::spa::plan_egir_core_chain(
    const std::vector<EgirPlacementUnit>& units,
    const EgirFormationContext& context,
    const std::string& forced_core)
{
    EgirFormationPlan result;
    const bool aim_at_boss =
        context.stationary_boss || context.boss_opening_only || !context.boss_movement_waypoints.empty();
    if (units.empty() || units.size() > 8 || !context.pact_active || context.evaluation_budget <= 0 ||
        !context.chain_facing || std::string("ENSW").find(context.chain_facing) == std::string::npos ||
        (aim_at_boss ? context.boss_cells.empty() : context.lanes.empty())) {
        result.reason = "Missing active pact, field, objective or evaluation budget";
        return result;
    }
    const auto contains = [](const auto& cells, BoardCell cell) {
        return std::find(cells.begin(), cells.end(), cell) != cells.end();
    };
    std::set<std::string> ids;
    std::set<BoardCell> occupied;
    std::optional<size_t> core;
    for (size_t index = 0; index < units.size(); ++index) {
        const auto& unit = units[index];
        if (unit.entity.id.empty() || unit.entity.id != unit.deployment.id ||
            unit.entity.cell != unit.deployment.cell || !ids.insert(unit.entity.id).second ||
            !occupied.insert(unit.entity.cell).second || unit.deployment.placement_cells.empty() ||
            !contains(unit.deployment.placement_cells, unit.entity.cell)) {
            result.reason = "Incomplete physical identity or terrain-compatible placement domain";
            return result;
        }
        for (const auto& cell : unit.deployment.placement_cells) {
            if (cell.first < 0 || cell.first > 10 || cell.second < 0 || cell.second > 4) {
                result.reason = "Placement cell is outside the current field";
                return result;
            }
        }
        if (unit.eligible_chain_head && unit.entity.egir_member && unit.entity.intent != EgirIntent::ProtectedSupport &&
            unit.deployment.damage_output && unit.deployment.range_known &&
            (forced_core.empty() || unit.entity.id == forced_core) &&
            (!core || std::tuple(unit.entity.intent == EgirIntent::Core, unit.core_priority) >
                          std::tuple(units[*core].entity.intent == EgirIntent::Core, units[*core].core_priority))) {
            core = index;
        }
    }
    if (!core) {
        result.reason = "No identified attacking Egir core with a known range";
        return result;
    }
    result.input_complete = true;
    result.core = units[*core].entity.id;
    const bool ordered_head =
        !aim_at_boss &&
        ((!context.defended_chain_prefix.empty() && result.core == context.defended_chain_prefix.front()) ||
         (!context.defended_chain_names.empty() && units[*core].entity.name == context.defended_chain_names.front()));
    using Score = std::tuple<bool, int, double, int, int, int, double, int, int, int, double, int, int, int, int, int>;
    std::optional<Score> best;
    std::vector<size_t> chain { *core };
    std::vector<BoardCell> chain_cells;
    std::set<size_t> used { *core };
    const auto can_place = [&](size_t index, BoardCell cell) {
        return contains(units[index].deployment.placement_cells, cell) &&
               (!units[index].required_cell || cell == *units[index].required_cell) &&
               (units[index].deployment.movable || cell == units[index].entity.cell);
    };
    const auto advance = [](BoardCell cell, char facing) {
        cell.first += facing == 'E' ? 1 : facing == 'W' ? -1 : 0;
        cell.second += facing == 'S' ? 1 : facing == 'N' ? -1 : 0;
        return cell;
    };
    const auto between = [](BoardCell from, BoardCell to) {
        return to.first > from.first ? 'E' : to.first < from.first ? 'W' : to.second > from.second ? 'S' : 'N';
    };
    const auto evaluate = [&](BoardCell root) {
        if (result.evaluations >= context.evaluation_budget) {
            result.budget_exhausted = true;
            return;
        }
        ++result.evaluations;
        const int sources = static_cast<int>(
            std::count_if(chain.begin(), chain.end(), [&](size_t index) { return units[index].entity.egir_member; }));
        if (sources < 2) {
            return;
        }
        if (ordered_head &&
            chain.size() < std::max(context.defended_chain_prefix.size(), context.defended_chain_names.size())) {
            return;
        }
        std::vector<DeploymentUnit> candidate;
        for (const auto& unit : units) {
            candidate.push_back(unit.deployment);
        }
        std::set<BoardCell> taken;
        for (size_t offset = 0; offset < chain.size(); ++offset) {
            auto& target = candidate[chain[offset]];
            target.cell = chain_cells[offset];
            if (units[chain[offset]].entity.egir_member) {
                const char facing = offset + 1 < chain.size()
                                        ? between(chain_cells[offset], chain_cells[offset + 1])
                                        : units[chain[offset]].required_facing.value_or(target.facing);
                if ((!target.movable && target.facing != facing) ||
                    (units[chain[offset]].required_facing && *units[chain[offset]].required_facing != facing)) {
                    return;
                }
                target.facing = facing;
            }
            taken.insert(target.cell);
        }
        // Rehouse displaced bodies using their own legal domain. No sale,
        // withdrawal or bench assumption is introduced by a formation plan.
        std::vector<size_t> others;
        std::set<BoardCell> fixed_off_chain_mark_cells;
        for (size_t index = 0; index < units.size(); ++index) {
            if (!used.contains(index)) {
                others.push_back(index);
                const auto& pose = candidate[index];
                if (units[index].entity.egir_member && !pose.movable) {
                    fixed_off_chain_mark_cells.insert(advance(pose.cell, pose.facing));
                }
            }
        }
        const auto& tail = candidate[chain.back()];
        const auto& tail_unit = units[chain.back()];
        const auto fixed_tail_front =
            tail_unit.entity.egir_member && (!tail.movable || tail_unit.required_facing)
                ? std::optional(advance(tail.cell, tail_unit.required_facing.value_or(tail.facing)))
                : std::nullopt;
        const auto can_consume_off_chain = [&](size_t index) {
            const auto& unit = units[index];
            return unit.entity.intent == EgirIntent::Relay ||
                   (unit.entity.intent == EgirIntent::Material && unit.expendable_material);
        };
        std::set<BoardCell> defended_contacts;
        if (!aim_at_boss) {
            for (const auto& lane : context.lanes) {
                const auto remember_approach = [&](const std::vector<BoardCell>& path) {
                    const auto contact = std::ranges::find(path, root);
                    if (contact == path.end()) {
                        return;
                    }
                    const auto steps =
                        std::min(contact - path.begin(), std::ptrdiff_t { std::max(0, lane.precontact_cells) });
                    defended_contacts.insert(contact - steps, contact + 1);
                };
                remember_approach(lane.path);
                for (const auto& path : lane.alternate_paths) {
                    remember_approach(path);
                }
            }
        }
        std::stable_sort(others.begin(), others.end(), [&](size_t left, size_t right) {
            return std::tuple(
                       units[left].required_cell.has_value(),
                       !candidate[left].movable,
                       candidate[left].healer,
                       aim_at_boss && units[left].preferred_boss_output) >
                   std::tuple(
                       units[right].required_cell.has_value(),
                       !candidate[right].movable,
                       candidate[right].healer,
                       aim_at_boss && units[right].preferred_boss_output);
        });
        for (const size_t index : others) {
            auto& target = candidate[index];
            const auto value = [&](const DeploymentUnit& choice) {
                const bool healing = choice.healer && choice.range_known &&
                                     (candidate[*core].accepts_direct_healing || choice.provides_regeneration) &&
                                     range_covers(choice, root);
                // A unit outside the directed chain can still contribute at
                // the opening even when it is not a designated carry.
                const bool boss_coverage = aim_at_boss && choice.damage_output && !choice.healer &&
                                           choice.range_known && egir_boss_pose_reaches(choice, context);
                const bool basic_opening = boss_coverage && (context.estimated_stationary_boss_spawn
                                                                 ? egir_boss_early_basic_attack(choice, context)
                                                                 : egir_boss_opening_overlaps(choice, context, false));
                const auto additional_waypoints =
                    boss_coverage && !context.stationary_boss && !context.boss_cells_are_alternatives
                        ? std::ranges::count_if(
                              context.boss_movement_waypoints,
                              [&](BoardCell cell) {
                                  return boss_attack_overlaps_cell(choice, cell) &&
                                         !boss_attack_overlaps_cell(candidate[*core], cell);
                              })
                        : 0;
                const bool supports_defended_contact =
                    !units[index].entity.egir_member && !choice.frontline && !choice.healer && choice.damage_output &&
                    choice.range_known &&
                    std::ranges::any_of(defended_contacts, [&](BoardCell cell) { return range_covers(choice, cell); });
                return std::tuple(
                    healing,
                    boss_coverage,
                    additional_waypoints,
                    basic_opening,
                    choice.cell == target.cell,
                    supports_defended_contact,
                    choice.facing == target.facing);
            };
            std::optional<std::pair<BoardCell, char>> best_pose;
            decltype(value(target)) best_pose_value {};
            auto choice = target;
            for (const auto& cell : target.placement_cells) {
                // An immovable eater cannot turn away from an occupant after placement.
                // Its front can hold off-chain material only, or must remain empty at the chain tail.
                if (taken.contains(cell) || !can_place(index, cell) || fixed_tail_front == cell ||
                    (!can_consume_off_chain(index) && fixed_off_chain_mark_cells.contains(cell))) {
                    continue;
                }
                choice.cell = cell;
                for (const char facing : std::string("ENSW")) {
                    if ((!target.movable && facing != target.facing) ||
                        (units[index].required_facing && facing != *units[index].required_facing)) {
                        continue;
                    }
                    choice.facing = facing;
                    const auto rank = value(choice);
                    if (!best_pose || rank > best_pose_value) {
                        best_pose.emplace(cell, facing);
                        best_pose_value = rank;
                    }
                }
            }
            if (!best_pose) {
                return;
            }
            target.cell = best_pose->first;
            target.facing = best_pose->second;
            taken.insert(target.cell);
        }
        // Keep the core chain's terminal clear. Off-chain sources may feed
        // on explicitly consumable off-chain bodies while still covering
        // enemies; forcing every such source to face empty space can turn a
        // ranged growth/output unit toward the blue gate.
        for (size_t index = 0; index < units.size(); ++index) {
            if (!units[index].entity.egir_member || (used.contains(index) && index != chain.back())) {
                continue;
            }
            auto& target = candidate[index];
            std::optional<char> best_facing;
            std::pair<int, bool> best_value { -1, false };
            for (const char facing : std::string("ENSW")) {
                if ((!target.movable && facing != target.facing) ||
                    (units[index].required_facing && facing != *units[index].required_facing)) {
                    continue;
                }
                const auto next = advance(target.cell, facing);
                const auto victim = std::find_if(candidate.begin(), candidate.end(), [&](const auto& unit) {
                    return unit.cell == next;
                });
                if (victim != candidate.end()) {
                    const auto victim_index = static_cast<size_t>(std::distance(candidate.begin(), victim));
                    if (used.contains(index) || used.contains(victim_index) || !can_consume_off_chain(victim_index)) {
                        continue;
                    }
                }
                auto choice = target;
                choice.facing = facing;
                int coverage = 0;
                if (choice.damage_output && choice.range_known) {
                    if (aim_at_boss) {
                        for (const auto& cell : context.boss_cells) {
                            coverage += egir_boss_cell_overlaps(choice, cell, true);
                        }
                    }
                    else {
                        for (const auto& lane : context.lanes) {
                            for (const auto& cell : lane.path) {
                                coverage += range_covers(choice, cell) ? lane.blocking_weight : 0;
                            }
                        }
                    }
                }
                const std::pair value { coverage, facing == target.facing };
                if (!best_facing || value > best_value) {
                    best_facing = facing;
                    best_value = value;
                }
            }
            if (!best_facing) {
                return;
            }
            target.facing = *best_facing;
        }
        std::vector<EgirEntity> entities;
        int moved = 0, rotated = 0, row_triggers = 0, healing = 0;
        for (size_t index = 0; index < units.size(); ++index) {
            auto entity = units[index].entity;
            entity.cell = candidate[index].cell;
            entity.facing = candidate[index].facing;
            if (index == *core) {
                entity.intent = EgirIntent::Core;
            }
            entities.push_back(std::move(entity));
            moved += candidate[index].cell != units[index].deployment.cell;
            rotated += candidate[index].facing != units[index].deployment.facing;
            healing += candidate[index].healer && candidate[index].range_known &&
                       (candidate[*core].accepts_direct_healing || candidate[index].provides_regeneration) &&
                       range_covers(candidate[index], root);
            if (units[index].same_row_recruitment_members > 0) {
                std::set<std::string> row_names;
                for (size_t other = 0; other < units.size(); ++other) {
                    if (candidate[other].cell.second == candidate[index].cell.second) {
                        row_names.insert(units[other].entity.name);
                    }
                }
                row_triggers += row_names.size() >= static_cast<size_t>(units[index].same_row_recruitment_members);
            }
        }
        auto projection = project_egir_mark_closure(entities, true, context.six_member_rule);
        if (!projection.complete || !projection.problems.empty()) {
            return;
        }
        const auto source = std::find_if(projection.sources.begin(), projection.sources.end(), [&](const auto& item) {
            return item.source == result.core;
        });
        if (source == projection.sources.end() || source->marked_targets.empty() ||
            (!aim_at_boss && !candidate[*core].holds_position) ||
            candidate[*core].block_count + source->inherited_block_count.value_or(0) <= 0) {
            return;
        }
        int guarded = 0, min_approach = 100, boss_covered = 0;
        for (const auto& lane : context.lanes) {
            const auto at = std::find(lane.path.begin(), lane.path.end(), root);
            guarded += at != lane.path.end();
            int covered = 0;
            if (at != lane.path.end()) {
                for (auto point = lane.path.begin(); point != at; ++point) {
                    covered += range_covers(candidate[*core], *point);
                }
            }
            min_approach = std::min(min_approach, covered);
        }
        for (const auto& cell : context.boss_cells) {
            boss_covered += boss_attack_overlaps_cell(candidate[*core], cell);
        }
        const auto movement_coverage = static_cast<int>(std::count_if(
            context.boss_movement_waypoints.begin(),
            context.boss_movement_waypoints.end(),
            [&](auto cell) { return boss_attack_overlaps_cell(candidate[*core], cell); }));
        if (aim_at_boss ? !egir_boss_pose_reaches(candidate[*core], context)
                        : static_cast<size_t>(guarded) != context.lanes.size()) {
            return;
        }
        const int distance = std::abs(root.first - context.home.first) + std::abs(root.second - context.home.second);
        int priority_attackers = 0, chain_attack_priority = 0;
        if (aim_at_boss) {
            const auto attacks_boss = [&](size_t index) {
                const auto& unit = candidate[index];
                return unit.damage_output && !unit.healer && unit.range_known && egir_boss_pose_reaches(unit, context);
            };
            for (size_t index = 0; index < units.size(); ++index) {
                if (index == *core) {
                    ++priority_attackers;
                    continue;
                }
                if (units[index].preferred_boss_output && attacks_boss(index) &&
                    egir_attacker_survives(candidate[index], projection)) {
                    ++priority_attackers;
                }
            }
            for (size_t offset = 1; offset < chain.size(); ++offset) {
                if (attacks_boss(chain[offset])) {
                    chain_attack_priority += 8 - static_cast<int>(offset);
                }
            }
        }
        int tail_preference = 0;
        if (units[*core].entity.name == "克莱门莎" || units[*core].entity.name == "乌尔比安") {
            for (size_t offset = 0; offset < chain.size(); ++offset) {
                if (units[chain[offset]].entity.name == "幽灵鲨") {
                    tail_preference = static_cast<int>(offset);
                }
            }
        }
        const int surviving_movement_coverage =
            egir_surviving_attackers_movement_coverage(candidate, projection, context);
        const int opening_attackers =
            aim_at_boss ? egir_surviving_opening_attackers(candidate, projection, context) : 0;
        const bool early_core_attack = aim_at_boss && egir_boss_early_basic_attack(candidate[*core], context);
        const double stationary_weight =
            egir_stationary_boss_basic_attack_weight(units, candidate, projection, context);
        const Score score { early_core_attack,
                            surviving_movement_coverage,
                            stationary_weight,
                            aim_at_boss ? priority_attackers : guarded,
                            movement_coverage,
                            aim_at_boss ? static_cast<int>(boss_covered > 0) : boss_covered,
                            aim_at_boss ? source->inherited_base_attack.value_or(0)
                                        : static_cast<double>(projection.conditional_unique_target_layers.value_or(0)),
                            opening_attackers,
                            chain_attack_priority,
                            -distance,
                            aim_at_boss ? static_cast<double>(projection.conditional_unique_target_layers.value_or(0))
                                        : source->inherited_base_attack.value_or(0),
                            min_approach,
                            tail_preference,
                            row_triggers,
                            healing,
                            -moved * 2 - rotated };
        if (!best || score > *best) {
            if (context.target_admissible && !context.target_admissible(candidate)) {
                return;
            }
            best = score;
            result.found = true;
            result.boss_core_early_basic_attack = early_core_attack;
            result.boss_priority_attackers = priority_attackers;
            result.boss_opening_surviving_attackers = opening_attackers;
            result.stationary_boss_basic_attack_weight = stationary_weight;
            result.boss_chain_attack_priority = chain_attack_priority;
            result.boss_core_movement_waypoints = movement_coverage;
            result.boss_surviving_attackers_movement_waypoints = surviving_movement_coverage;
            result.units = std::move(candidate);
            result.conditional_consumption = std::move(projection);
            result.changed_units = 0;
            result.chain.clear();
            for (const size_t index : chain) {
                result.chain.push_back(units[index].entity.id);
            }
            for (size_t index = 0; index < units.size(); ++index) {
                result.changed_units += result.units[index].cell != units[index].deployment.cell ||
                                        result.units[index].facing != units[index].deployment.facing;
            }
        }
    };
    std::function<void(BoardCell)> extend = [&](BoardCell root) {
        if (result.budget_exhausted) {
            return;
        }
        evaluate(root);
        std::vector<size_t> choices;
        for (size_t i = 0; i < units.size(); ++i) {
            if (!used.contains(i)) {
                choices.push_back(i);
            }
        }
        std::stable_sort(choices.begin(), choices.end(), [&](size_t left, size_t right) {
            const auto value = [&](size_t i) {
                const auto& unit = units[i];
                const bool last_ghost =
                    (units[*core].entity.name == "克莱门莎" || units[*core].entity.name == "乌尔比安") &&
                    unit.entity.name == "幽灵鲨";
                return std::tuple(unit.entity.egir_member, !last_ghost, unit.entity.base_attack.value_or(0));
            };
            return value(left) > value(right);
        });
        const auto& previous = units[chain.back()];
        const auto straight =
            chain.size() == 1 ? context.chain_facing : between(chain_cells[chain.size() - 2], chain_cells.back());
        std::string directions(1, straight);
        for (const char direction : std::string("ENSW")) {
            if (direction != straight) {
                directions.push_back(direction);
            }
        }
        for (const char direction : directions) {
            if ((chain.size() == 1 && direction != context.chain_facing) ||
                (!previous.deployment.movable && previous.entity.facing != direction) ||
                (previous.required_facing && *previous.required_facing != direction)) {
                continue;
            }
            const auto next = advance(chain_cells.back(), direction);
            if (std::find(chain_cells.begin(), chain_cells.end(), next) != chain_cells.end()) {
                continue;
            }
            for (const size_t index : choices) {
                const auto& unit = units[index];
                if (!can_place(index, next) ||
                    (ordered_head && chain.size() < context.defended_chain_prefix.size() &&
                     unit.entity.id != context.defended_chain_prefix[chain.size()]) ||
                    (ordered_head && chain.size() < context.defended_chain_names.size() &&
                     unit.entity.name != context.defended_chain_names[chain.size()])) {
                    continue;
                }
                const bool relay = unit.entity.egir_member && unit.entity.intent == EgirIntent::Relay;
                const bool material =
                    !unit.entity.egir_member && unit.entity.intent == EgirIntent::Material && unit.expendable_material;
                if (!relay && !material) {
                    continue;
                }
                chain.push_back(index);
                chain_cells.push_back(next);
                used.insert(index);
                if (relay) {
                    extend(root);
                }
                else {
                    evaluate(root);
                }
                used.erase(index);
                chain_cells.pop_back();
                chain.pop_back();
                if (result.budget_exhausted) {
                    break;
                }
            }
            if (result.budget_exhausted) {
                break;
            }
        }
    };
    auto roots = units[*core].deployment.placement_cells;
    auto root_pose = units[*core].deployment;
    root_pose.facing = context.chain_facing;
    std::ranges::stable_sort(roots, {}, [&](BoardCell cell) {
        root_pose.cell = cell;
        const int distance = std::abs(cell.first - context.home.first) + std::abs(cell.second - context.home.second);
        return std::pair(!aim_at_boss || !egir_boss_early_basic_attack(root_pose, context), distance);
    });
    for (const auto& root : roots) {
        if (aim_at_boss) {
            auto attacking_pose = units[*core].deployment;
            attacking_pose.cell = root;
            attacking_pose.facing = context.chain_facing;
            if (!egir_boss_pose_reaches(attacking_pose, context)) {
                continue;
            }
        }
        if (ordered_head && root != advance(context.home, context.chain_facing)) {
            continue;
        }
        if (can_place(*core, root)) {
            chain_cells = { root };
            extend(root);
        }
        if (result.budget_exhausted) {
            break;
        }
    }
    result.reason = result.found ? "Provisional directed Egir chain; current-season consumption remains unverified"
                                 : "No compatible protected-core chain found within this placement family";
    return result;
}

static void improve_egir_air_cover(
    asst::spa::EgirFormationPlan& plan,
    const std::vector<asst::spa::EgirPlacementUnit>& units,
    const asst::spa::EgirFormationContext& context)
{
    using namespace asst::spa;
    if (context.air_routes.empty() || context.remaining_layout_inputs < 1) {
        return;
    }
    const auto initial_air = review_egir_air_routes(plan.units, plan.conditional_consumption, context.air_routes);
    // A chain may consume the only shooter. Its nominal pre-combat range is irrelevant.
    if (initial_air.total_sampled_attack_weight == 0 && std::ranges::none_of(plan.units, [&](const auto& unit) {
            return unit.can_attack_air && unit.facing_known &&
                   egir_attacker_survives(unit, plan.conditional_consumption);
        })) {
        return;
    }
    std::vector<DeploymentUnit> current;
    std::set<BoardCell> occupied, mark_cells, ground_path;
    for (size_t index = 0; index < units.size(); ++index) {
        current.push_back(units[index].deployment);
        const auto& pose = plan.units[index];
        occupied.insert(pose.cell);
        if (units[index].entity.egir_member) {
            const auto [dx, dy] = rotate_range_offset(1, 0, pose.facing);
            mark_cells.emplace(pose.cell.first + dx, pose.cell.second + dy);
        }
    }
    for (const auto& lane : context.lanes) {
        ground_path.insert(lane.path.begin(), lane.path.end());
        for (const auto& alternative : lane.alternate_paths) {
            ground_path.insert(alternative.begin(), alternative.end());
        }
    }
    const auto base = sequence_deployment(current, plan.units, 1500);
    if (!base.complete) {
        return;
    }
    const int budget = std::min(context.remaining_layout_inputs, deployment_input_steps_with_facing_repairs(base) + 1);
    const auto air_rank = [](const AirRouteCoverage& air) {
        return std::tuple(
            -air.uncovered_exits,
            -air.uncovered_approaches,
            air.weakest_sampled_attack_weight,
            air.total_sampled_attack_weight);
    };
    auto best = air_rank(initial_air);
    std::optional<std::pair<size_t, DeploymentUnit>> improvement;
    auto candidate = plan.units;
    for (size_t index = 0; index < units.size(); ++index) {
        const auto& input = units[index];
        const auto& original = plan.units[index];
        if (input.entity.egir_member || !original.movable || original.healer || !original.can_attack_air ||
            !original.holds_position || !original.range_known || !original.facing_known ||
            !egir_attacker_survives(original, plan.conditional_consumption)) {
            continue;
        }
        auto& choice = candidate[index];
        for (const auto& cell : input.deployment.placement_cells) {
            if ((input.required_cell && cell != *input.required_cell) ||
                (cell != original.cell &&
                 (occupied.contains(cell) || mark_cells.contains(cell) ||
                  (original.block_count > 0 && (ground_path.contains(cell) || ground_path.contains(original.cell)))))) {
                continue;
            }
            choice.cell = cell;
            for (const char facing : std::string_view("ENSW")) {
                if (input.required_facing && facing != *input.required_facing) {
                    continue;
                }
                choice.facing = facing;
                const auto air = review_egir_air_routes(candidate, plan.conditional_consumption, context.air_routes);
                if (air.uncovered_exits > initial_air.uncovered_exits ||
                    air.uncovered_approaches > initial_air.uncovered_approaches ||
                    air.weakest_sampled_attack_weight < initial_air.weakest_sampled_attack_weight ||
                    air_rank(air) <= best ||
                    std::ranges::any_of(
                        ground_path,
                        [&](const auto& point) {
                            return range_covers(original, point) && !range_covers(choice, point);
                        })) {
                    continue;
                }
                const auto sequence = sequence_deployment(current, candidate, 1500);
                if (!sequence.complete || deployment_input_steps_with_facing_repairs(sequence) > budget ||
                    (context.target_admissible && !context.target_admissible(candidate))) {
                    continue;
                }
                best = air_rank(air);
                improvement.emplace(index, choice);
            }
        }
        choice = original;
    }
    if (improvement) {
        auto& [index, pose] = *improvement;
        const auto changed = [&](const DeploymentUnit& target) {
            return target.cell != current[index].cell || target.facing != current[index].facing;
        };
        plan.changed_units += static_cast<int>(changed(pose)) - static_cast<int>(changed(plan.units[index]));
        plan.units[index] = std::move(pose);
    }
}

asst::spa::EgirFormationPlan
    asst::spa::plan_egir_formation(const std::vector<EgirPlacementUnit>& units, const EgirFormationContext& context)
{
    if (units.empty() || units.size() > 8 || context.evaluation_budget <= 0 || !context.pact_active) {
        return plan_egir_core_chain(units, context, "");
    }
    std::vector<size_t> cores;
    for (size_t index = 0; index < units.size(); ++index) {
        const auto& unit = units[index];
        if (unit.eligible_chain_head && unit.entity.egir_member && unit.entity.intent != EgirIntent::ProtectedSupport &&
            unit.deployment.damage_output && unit.deployment.range_known) {
            cores.push_back(index);
        }
    }
    std::stable_sort(cores.begin(), cores.end(), [&](size_t left, size_t right) {
        return std::tuple(units[left].entity.intent == EgirIntent::Core, units[left].core_priority) >
               std::tuple(units[right].entity.intent == EgirIntent::Core, units[right].core_priority);
    });
    EgirFormationPlan result;
    int evaluated = 0;
    if (context.boss_cells.empty() ||
        (!context.stationary_boss && !context.boss_opening_only && context.boss_movement_waypoints.empty())) {
        for (const auto index : cores) {
            if (!context.defended_chain_prefix.empty() &&
                units[index].entity.id != context.defended_chain_prefix.front()) {
                continue;
            }
            if (!context.defended_chain_names.empty() &&
                units[index].entity.name != context.defended_chain_names.front()) {
                continue;
            }
            if (evaluated >= context.evaluation_budget) {
                break;
            }
            auto candidate_context = context;
            candidate_context.evaluation_budget = std::min(1200, context.evaluation_budget - evaluated);
            auto candidate = plan_egir_core_chain(units, candidate_context, units[index].entity.id);
            evaluated += candidate.evaluations;
            result.input_complete = result.input_complete || candidate.input_complete;
            if (candidate.found) {
                if (context.boss_cells.empty()) {
                    improve_egir_air_cover(candidate, units, context);
                }
                candidate.evaluations = evaluated;
                return candidate;
            }
        }
        result.evaluations = evaluated;
        result.budget_exhausted = evaluated >= context.evaluation_budget;
        result.reason = "No admissible defended Egir core chain within budget";
        return result;
    }
    for (const auto index : cores) {
        const auto& attacker = units[index];
        std::vector<DeploymentUnit> poses;
        for (const auto cell : attacker.deployment.placement_cells) {
            for (const char facing : std::string("ENSW")) {
                if ((attacker.required_cell && cell != *attacker.required_cell) ||
                    (attacker.required_facing && facing != *attacker.required_facing) ||
                    (!attacker.deployment.movable &&
                     (cell != attacker.deployment.cell || facing != attacker.deployment.facing))) {
                    continue;
                }
                auto pose = attacker.deployment;
                pose.cell = cell;
                pose.facing = facing;
                if (egir_boss_pose_reaches(pose, context)) {
                    poses.push_back(std::move(pose));
                }
            }
        }
        const auto attacks_early = [&](const DeploymentUnit& pose) {
            return egir_boss_early_basic_attack(pose, context);
        };
        std::ranges::stable_sort(poses, {}, [&](const DeploymentUnit& pose) {
            return std::tuple(
                !attacks_early(pose),
                pose.cell != attacker.entity.cell,
                pose.facing != attacker.entity.facing);
        });
        const bool early_pose_available = !poses.empty() && attacks_early(poses.front());
        // Keep search capacity for an independent early attacker when its legal attack tile
        // has no relay cell. A chain that only reaches later checkpoints can still be used.
        const int independent_budget =
            early_pose_available ? std::min(800, (context.evaluation_budget - evaluated) / 3) : 0;
        const int direct_limit = context.evaluation_budget - independent_budget;
        EgirFormationPlan best_direct;
        const auto direct_value = [](const EgirFormationPlan& plan) {
            const auto source = std::find_if(
                plan.conditional_consumption.sources.begin(),
                plan.conditional_consumption.sources.end(),
                [&](const auto& item) { return item.source == plan.core; });
            return std::tuple(
                plan.boss_core_early_basic_attack,
                plan.boss_surviving_attackers_movement_waypoints,
                plan.stationary_boss_basic_attack_weight,
                plan.boss_priority_attackers,
                plan.boss_core_movement_waypoints,
                source == plan.conditional_consumption.sources.end() ? 0.0 : source->inherited_base_attack.value_or(0),
                plan.boss_opening_surviving_attackers,
                plan.boss_chain_attack_priority,
                plan.conditional_consumption.conditional_unique_target_layers.value_or(0),
                -plan.changed_units);
        };
        for (const char direction : std::string("EWNS")) {
            const bool can_feed = std::any_of(poses.begin(), poses.end(), [&](const auto& pose) {
                if (pose.facing != direction) {
                    return false;
                }
                const BoardCell next { pose.cell.first + (direction == 'E'   ? 1
                                                          : direction == 'W' ? -1
                                                                             : 0),
                                       pose.cell.second + (direction == 'S'   ? 1
                                                           : direction == 'N' ? -1
                                                                              : 0) };
                return std::any_of(units.begin(), units.end(), [&](const auto& relay) {
                    return relay.entity.id != attacker.entity.id && relay.entity.egir_member &&
                           relay.entity.intent == EgirIntent::Relay &&
                           (relay.deployment.movable || next == relay.entity.cell) &&
                           std::find(
                               relay.deployment.placement_cells.begin(),
                               relay.deployment.placement_cells.end(),
                               next) != relay.deployment.placement_cells.end();
                });
            });
            if (!can_feed || evaluated >= direct_limit) {
                continue;
            }
            auto direct_context = context;
            direct_context.chain_facing = direction;
            direct_context.evaluation_budget = std::min(1200, direct_limit - evaluated);
            auto direct = plan_egir_core_chain(units, direct_context, attacker.entity.id);
            evaluated += direct.evaluations;
            result.input_complete = result.input_complete || direct.input_complete;
            if (direct.found && (!best_direct.found || direct_value(direct) > direct_value(best_direct))) {
                best_direct = std::move(direct);
            }
        }
        if (best_direct.found && (!early_pose_available || best_direct.boss_core_early_basic_attack)) {
            best_direct.evaluations = evaluated;
            best_direct.budget_exhausted = best_direct.budget_exhausted || evaluated >= context.evaluation_budget;
            return best_direct;
        }
        // Some maps have a forward attack tile with no feed tile ahead.
        // Preserve that attacking terminal and build a separate defended
        // growth chain, rather than turning the terminal toward the gate.
        for (const auto& pose : poses) {
            if (best_direct.found && !attacks_early(pose)) {
                break;
            }
            for (const auto engine_index : cores) {
                if (engine_index == index || evaluated >= context.evaluation_budget) {
                    continue;
                }
                if (!context.defended_chain_prefix.empty() &&
                    attacker.entity.id != context.defended_chain_prefix.front() &&
                    units[engine_index].entity.id != context.defended_chain_prefix.front()) {
                    continue;
                }
                if (!context.defended_chain_names.empty() &&
                    attacker.entity.name != context.defended_chain_names.front() &&
                    units[engine_index].entity.name != context.defended_chain_names.front()) {
                    continue;
                }
                auto working = units;
                working[index].entity.intent = EgirIntent::ProtectedSupport;
                working[index].required_cell = pose.cell;
                working[index].required_facing = pose.facing;
                auto growth_context = context;
                growth_context.stationary_boss = false;
                growth_context.boss_opening_only = false;
                growth_context.boss_movement_waypoints.clear();
                if (!growth_context.defended_chain_prefix.empty() &&
                    growth_context.defended_chain_prefix.front() == attacker.entity.id) {
                    growth_context.defended_chain_prefix.clear();
                }
                if (!growth_context.defended_chain_names.empty() &&
                    growth_context.defended_chain_names.front() == attacker.entity.name) {
                    growth_context.defended_chain_names.clear();
                }
                growth_context.evaluation_budget = std::min(800, context.evaluation_budget - evaluated);
                auto growth = plan_egir_core_chain(working, growth_context, units[engine_index].entity.id);
                evaluated += growth.evaluations;
                result.input_complete = result.input_complete || growth.input_complete;
                if (growth.found) {
                    growth.core = attacker.entity.id;
                    growth.attacking_core_separate_from_chain = true;
                    growth.boss_core_early_basic_attack = attacks_early(pose);
                    growth.boss_priority_attackers = 1;
                    growth.boss_opening_surviving_attackers =
                        egir_surviving_opening_attackers(growth.units, growth.conditional_consumption, context);
                    growth.stationary_boss_basic_attack_weight = egir_stationary_boss_basic_attack_weight(
                        units,
                        growth.units,
                        growth.conditional_consumption,
                        context);
                    growth.boss_core_movement_waypoints =
                        static_cast<int>(std::ranges::count_if(context.boss_movement_waypoints, [&](BoardCell cell) {
                            return boss_attack_overlaps_cell(pose, cell);
                        }));
                    growth.boss_surviving_attackers_movement_waypoints = egir_surviving_attackers_movement_coverage(
                        growth.units,
                        growth.conditional_consumption,
                        context);
                    growth.evaluations = evaluated;
                    growth.reason = "Provisional boss attacker with a separate defended Egir growth chain";
                    return growth;
                }
            }
            if (evaluated >= context.evaluation_budget) {
                break;
            }
        }
        if (best_direct.found) {
            best_direct.evaluations = evaluated;
            best_direct.budget_exhausted = evaluated >= context.evaluation_budget;
            return best_direct;
        }
    }
    result.evaluations = evaluated;
    result.budget_exhausted = evaluated >= context.evaluation_budget;
    result.reason = "No protected boss-reaching attacker and compatible Egir chain within budget";
    return result;
}
