#include "Task/Roguelike/BlackFlow/BlackFlowExpeditionGrowth.h"
#include "Task/Roguelike/BlackFlow/BlackFlowExpeditionPolicy.h"

#include <iostream>
#include <string>

using namespace asst::blackflow;
using namespace asst::blackflow::expedition_growth;

int main()
{
    int checks = 0, failures = 0;
    const auto check = [&](bool value, const std::string& description) {
        ++checks;
        if (!value) {
            ++failures;
            std::cout << "FAIL " << description << '\n';
        }
    };
    // Current-run run12 proof: core E2/90 with actually selected S3/rank10,
    // blocker E1/80 with S2/rank7. No account-derived skill evidence.
    EarlyGrowthEvidence current { 2, true, true, true, true, true, false };
    check(early_healing_growth_allowed(current), "run12 observed current primary and blocker enable growth tradeoff");
    auto altered = current;
    altered.floor = 1;
    check(early_healing_growth_allowed(altered), "same evidence contract applies to floor1 without a name rule");
    for (int floor : { 3, 4, 5 }) {
        altered = current;
        altered.floor = floor;
        check(!early_healing_growth_allowed(altered), "boss floor and later do not use early growth exception");
    }
    altered = current;
    altered.floor.reset();
    check(!early_healing_growth_allowed(altered), "unknown floor does not inherit early status");
    altered = current;
    altered.regular_action = false;
    check(!early_healing_growth_allowed(altered), "different action mode has no regular return contract");
    altered = current;
    altered.retained_primary_output = false;
    check(!early_healing_growth_allowed(altered), "selected healer or support core is not an output proof");
    altered = current;
    altered.retained_primary_training = false;
    check(
        !early_healing_growth_allowed(altered),
        "low-level or unqualified selected main is not masked by another caster");
    altered = current;
    altered.retained_primary_actual_skill = false;
    check(
        !early_healing_growth_allowed(altered),
        "missing actual selected skill or rank does not borrow account training");
    altered = current;
    altered.retained_persistent_blocker = false;
    check(!early_healing_growth_allowed(altered), "missing or stale persistent blocker keeps sole healing requirement");
    altered = current;
    altered.known_sustain_dependency = true;
    check(!early_healing_growth_allowed(altered), "positive sustain dependency blocks early healing departure");
    check(
        known_allied_forced_damage(true, "我方单位部署后损失50%生命值（每个单位退场前只会生效一次）"),
        "confirmed landing HP loss retains healing");
    check(
        known_allied_forced_damage(true, "敌人和我方每秒损失生命"),
        "confirmed continuous allied HP loss retains healing");
    check(
        !known_allied_forced_damage(false, "我方单位部署后损失50%生命值"),
        "glyph-only or catalog-only text is not a confirmed damage observation");
    check(
        !known_allied_forced_damage(true, "敌方单位生命值提高"),
        "enemy-only HP modifiers are not invented allied forced damage");
    check(!known_allied_forced_damage(false, {}), "unknown weather is unassessed and not a positive hazard fact");

    ExpeditionCandidate core;
    core.id = "current_main";
    core.roster = { true, true, true, 2, false };
    core.duties = { true, true, false, false };
    core.must_retain_until_return = true;
    ExpeditionCandidate blocker;
    blocker.id = "persistent_blocker";
    blocker.roster = { true, true, true, 1, false };
    blocker.duties = { true, false, false, true };
    ExpeditionCandidate healer;
    healer.id = "growth_target";
    healer.roster = { true, true, true, 1, false };
    healer.account_phase = 2;
    healer.account_phase_verified = true;
    healer.duties = { true, false, true, false };
    healer.promote_priority = 980;
    ExpeditionContext growth;
    growth.floor = 2;
    growth.promotion_option_verified = true;
    growth.return_next_floor_verified = true;
    check(
        choose_expedition_candidate(growth, { core, blocker, healer }).candidate_id == healer.id,
        "verified growth input permits healer promotion proposal without "
        "avoidance fiction");
    // Existing capability preservation and baseline deficiency are distinct
    // caller contracts. This replays the actual policy, not adapter execution.
    const auto healthy_core = core;
    auto known_damage = current;
    known_damage.known_sustain_dependency = true;
    check(!early_healing_growth_allowed(known_damage), "known damage still disables the optional exception");
    auto no_healing_target = healer;
    no_healing_target.id = "non_healing_growth_target";
    no_healing_target.duties.healing = false;
    auto no_healer_contract = growth;
    const auto no_healer_result =
        choose_expedition_candidate(no_healer_contract, { healthy_core, blocker, no_healing_target });
    check(
        no_healer_result.candidate_id == no_healing_target.id,
        "known damage with no existing healer does not veto an independent promotion");
    check(
        !no_healer_result.requires_battle_avoidance,
        "baseline deficiency is not disguised as a verified avoid-battles route");
    auto invented_healing_requirement = no_healer_contract;
    invented_healing_requirement.minimum_remaining.healing = 1;
    check(
        choose_expedition_candidate(invented_healing_requirement, { healthy_core, blocker, no_healing_target })
                .action == ExpeditionAction::RestTwoHope,
        "the old invented healing quota reproduces blanket growth rejection");
    auto protected_growth_target = no_healing_target;
    protected_growth_target.must_retain_until_return = true;
    check(
        choose_expedition_candidate(no_healer_contract, { healthy_core, blocker, protected_growth_target }).action ==
            ExpeditionAction::RestTwoHope,
        "absence of healing does not release protected core retention");
    auto only_blocking_target = no_healing_target;
    only_blocking_target.duties.persistent_blocking = true;
    check(
        choose_expedition_candidate(no_healer_contract, { healthy_core, only_blocking_target }).action ==
            ExpeditionAction::RestTwoHope,
        "absence of healing does not permit sending the unique persistent blocker");
    auto only_output_target = no_healing_target;
    only_output_target.duties.output = true;
    check(
        choose_expedition_candidate(no_healer_contract, { blocker, only_output_target }).action ==
            ExpeditionAction::RestTwoHope,
        "absence of healing does not permit sending the unique output");
    auto healing_dependency = growth;
    healing_dependency.minimum_remaining.healing = 1;
    check(
        choose_expedition_candidate(healing_dependency, { healthy_core, blocker, healer }).action ==
            ExpeditionAction::RestTwoHope,
        "existing sole healing plus explicit damage dependence still retains the healer");
    auto retained_healer = healer;
    retained_healer.id = "retained_healing_capability";
    retained_healer.roster.phase = 2;
    check(
        choose_expedition_candidate(healing_dependency, { healthy_core, blocker, retained_healer, no_healing_target })
                .candidate_id == no_healing_target.id,
        "known healing dependence allows another promotion while current healing remains");
    check(
        choose_expedition_candidate(healing_dependency, { healthy_core, blocker, retained_healer, healer })
                .candidate_id == healer.id,
        "a second verified healer can remain while one healer grows despite known damage");
    auto explicit_requirement = growth;
    explicit_requirement.minimum_remaining.healing = 2;
    check(
        choose_expedition_candidate(explicit_requirement, { healthy_core, blocker, no_healing_target }).action ==
            ExpeditionAction::RestTwoHope,
        "an explicit caller requirement remains a hard requirement despite baseline deficiency");
    auto retain_healer = growth;
    retain_healer.minimum_remaining.healing = 1;
    core.roster.phase = 1;
    core.duties.fresh = false;
    ExpeditionCandidate other_caster;
    other_caster.id = "secondary_caster";
    other_caster.roster = { true, true, true, 1, std::nullopt };
    other_caster.duties = { true, true, false, false };
    check(
        choose_expedition_candidate(retain_healer, { core, other_caster, blocker, healer }).action ==
            ExpeditionAction::RestTwoHope,
        "withheld growth exception closes low-main counterexample despite "
        "secondary output tag");
    check(
        !early_healing_growth_allowed(EarlyGrowthEvidence { 2, true, true, false, true, true, false }),
        "low-main case independently requires fallback retention");
    std::cout << "EARLY_GROWTH_GATE checks=" << checks << " failures=" << failures
              << " actual_adapter_executed=false device_inputs=0 "
                 "future_combat_survival=unassessed\n";
    return failures == 0 ? 0 : 1;
}
