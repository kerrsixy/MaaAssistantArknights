#include "Task/MiniGame/SPA/SPAFormation.h"
#include "Task/MiniGame/SPA/SPAGrowth.h"
#include "Task/MiniGame/SPA/SPAObservation.h"
#include "Task/MiniGame/SPA/SPAPreparationPolicy.h"
#include <cassert>
#include <iostream>

using namespace asst::spa;

static PreparationPolicy active_iberia()
{
    PreparationPolicy policy;
    policy.primary_pact = "伊比利亚";
    policy.primary_locked_after_activation = true;
    policy.dynamic_decision_mode = true;
    policy.shop_level = 2;
    policy.round = 5;
    policy.early_board_ready = true;
    policy.last_round_life_loss = 0;
    policy.deployed_population = 4;
    policy.bench_occupied = 0;
    policy.owned = { { "温蒂", { 1, false, true } },
                     { "流明", { 1, false, true } },
                     { "蓝毒", { 1, false, true } },
                     { "幽灵鲨", { 1, false, true } } };
    policy.observed_pact_layers["伊比利亚"] = 17;
    policy.growth_primary_active_verified = true;
    policy.growth_scenario_horizon_round = 9;
    return policy;
}

static void verify_victoria_shop_label_before_paid_upgrade()
{
    static_assert(canonical_shop_card_name("Miss.Christinę") == "Miss.Christine");
    static_assert(canonical_shop_card_name("Miss.Christine") == "Miss.Christine");
    static_assert(canonical_shop_card_name("Miss.Christin") == "Miss.Christin");
    static_assert(canonical_shop_card_name("Miss.Christinęx") == "Miss.Christinęx");

    const auto catalog = operator_pacts();
    PreparationPolicy policy;
    policy.primary_pact = "维多利亚";
    policy.selected_strategy_id = "band_jenga";
    policy.dynamic_decision_mode = true;
    policy.dynamic_primary_pact = true;
    policy.shop_level = 2;
    policy.round = 4;
    policy.current_life = 25;
    policy.last_round_life_loss = 0;
    policy.early_board_ready = true;
    policy.deployed_population = 5;
    policy.economy_scenario_horizon_round = 14;
    policy.growth_scenario_horizon_round = 14;
    policy.minimum_recruit_price = 1;
    policy.disabled_pacts = { "乌萨斯", "莱塔尼亚", "伊比利亚", "谢拉格", "卡西米尔",
                              "精准",   "远见",     "奇迹",     "突袭",   "奥术" };
    policy.owned = { { "慕斯", { 2, false, true } },
                     { "夏栎", { 1, false, true } },
                     { "摆渡人", { 1, false, true } },
                     { "霜叶", { 1, false, true } } };
    std::vector<ShopOffer> offers { { "夏栎", 2, 3 }, { "复奏", 3, 1 }, { "星源", 3, 0 } };
    assert(should_upgrade_dynamic_shop(policy, 8, 7, offers, catalog));
    offers.push_back({ std::string(canonical_shop_card_name("Miss.Christinę")), 3, 2 });
    const auto choice = choose_preparation(policy, 8, offers, catalog);
    assert(choice.action == PreparationAction::Buy && choice.name == "Miss.Christine" && choice.right_slot == 2);
    std::optional<ShopUpgradeHold> hold;
    assert(!should_upgrade_dynamic_shop(policy, 8, 7, offers, catalog, &hold));
    assert(hold && hold->reason.find("Miss.Christine") != std::string::npos);
}

static void verify_kazimierz_screened_reinforcement_after_one_large_loss()
{
    const auto pacts = operator_pacts();
    PreparationPolicy policy;
    policy.primary_pact = "卡西米尔";
    policy.selected_strategy_id = "band_substitute";
    policy.primary_locked_after_activation = true;
    policy.dynamic_decision_mode = true;
    policy.allow_refresh = true;
    policy.shop_level = 4;
    policy.round = 9;
    policy.early_board_ready = true;
    policy.deployed_population = 8;
    policy.bench_occupied = 2;
    policy.current_life = 15;
    policy.last_round_life_loss = 5;
    policy.earlier_round_life_loss = 0;
    policy.economy_scenario_horizon_round = 14;
    policy.growth_scenario_horizon_round = 14;
    policy.growth_primary_active_verified = true;
    policy.observed_pact_layers["卡西米尔"] = 14;
    policy.owned = {
        { "卡涅利安", { 1, false, true } }, { "历阵锐枪芬", { 1, false, true } }, { "摆渡人", { 1, false, true } },
        { "水灯心", { 1, false, true } },   { "渡桥", { 1, false, true } },       { "砾", { 1, false, true } },
        { "莎草", { 1, false, true } },     { "野鬃", { 1, true, true } },        { "陨星", { 1, false, false } },
        { "霜叶", { 1, false, false } },
    };
    policy.full_field_offer_improvements = { { "寒檀", 1320 },
                                             { "山", 120 },
                                             { "白铁", 120 },
                                             { "波登可", 0 },
                                             { "野鬃", 0 } };
    const std::vector<ShopOffer> offers {
        { "寒檀", 3, 0 }, { "野鬃", 2, 1 }, { "白铁", 3, 2 }, { "山", 3, 3 }, { "波登可", 3, 4 },
    };
    std::optional<ShopUpgradeHold> hold;
    const auto purchase = choose_preparation(policy, 13, offers, pacts);
    assert(purchase.action == PreparationAction::Buy && purchase.name == "寒檀" && purchase.price == 3);
    assert(purchase.selected_pact == "卡西米尔" && purchase.right_slot == 0);
    assert(!should_upgrade_dynamic_shop(policy, 13, 11, offers, pacts, &hold));
    assert(hold && hold->reason.find("寒檀") != std::string::npos);
    assert(should_upgrade_dynamic_shop(policy, 14, 11, offers, pacts));
    assert(should_upgrade_dynamic_shop(policy, 13, 0, offers, pacts));

    policy.current_life = 16;
    assert(should_upgrade_dynamic_shop(policy, 13, 11, offers, pacts));
    policy.current_life = 15;
    policy.earlier_round_life_loss = -1;
    assert(should_upgrade_dynamic_shop(policy, 13, 11, offers, pacts));
    policy.earlier_round_life_loss = 0;
    policy.full_field_offer_improvements = { { "寒檀", 0 } };
    assert(should_upgrade_dynamic_shop(policy, 13, 11, offers, pacts));
}

int main()
{
    verify_victoria_shop_label_before_paid_upgrade();
    verify_kazimierz_screened_reinforcement_after_one_large_loss();
    const auto pacts = operator_pacts();
    const std::vector<ShopOffer> deep { { "深靛", 2, 0 } };
    auto policy = active_iberia();
    auto reserved = fixed_growth_purchase_reservation(policy, 9, 8, deep, pacts);
    assert(reserved && reserved->name == "深靛" && reserved->price == 2);
    assert(reserved->current_layers == 17 && reserved->scenario_horizon_round == 9);
    assert(reserved->remaining_phase_triggers == 5 && reserved->fixed_gain_per_trigger == 2);
    assert(reserved->fixed_layer_additions_if_retained == 10 && reserved->placement_required);
    assert(reserved->reserve_before_upgrade);
    assert(!should_upgrade_dynamic_shop(policy, 9, 8, deep, pacts));

    // The same board used to take the early-book upgrade and lose this card's
    // budget. Unknown facts retain that existing behavior, rather than
    // inventing a minimum yield from a conditional cap.
    auto unknown = policy;
    unknown.growth_primary_active_verified = false;
    assert(!fixed_growth_purchase_reservation(unknown, 9, 8, deep, pacts));
    assert(should_upgrade_dynamic_shop(unknown, 9, 8, deep, pacts));
    unknown = policy;
    unknown.observed_pact_layers.clear();
    assert(!fixed_growth_purchase_reservation(unknown, 9, 8, deep, pacts));
    unknown = policy;
    unknown.observed_pact_layers["伊比利亚"] = -1;
    assert(!fixed_growth_purchase_reservation(unknown, 9, 8, deep, pacts));
    unknown = policy;
    unknown.growth_scenario_horizon_round = 0;
    assert(!fixed_growth_purchase_reservation(unknown, 9, 8, deep, pacts));

    // Merely buying and upgrading in the same preparation is not a conflict.
    reserved = fixed_growth_purchase_reservation(policy, 10, 8, deep, pacts);
    assert(reserved && !reserved->reserve_before_upgrade);
    assert(should_upgrade_dynamic_shop(policy, 10, 8, deep, pacts));
    assert(!fixed_growth_purchase_reservation(policy, 1, 1, deep, pacts));
    assert(!fixed_growth_purchase_reservation(policy, 9, 8, {}, pacts));
    assert(!fixed_growth_purchase_reservation(policy, 9, 8, { { "深靛", 2, -1 } }, pacts));

    auto blocked = policy;
    blocked.disabled_pacts = { "伊比利亚" };
    assert(!fixed_growth_purchase_reservation(blocked, 9, 8, deep, pacts));
    blocked = policy;
    blocked.deployed_population = 8;
    blocked.full_field_offer_improvements["深靛"] = 5000;
    assert(!fixed_growth_purchase_reservation(blocked, 9, 8, deep, pacts));
    blocked = policy;
    blocked.deployed_population = -1;
    assert(!fixed_growth_purchase_reservation(blocked, 9, 8, deep, pacts));
    blocked = policy;
    blocked.bench_occupied = 10;
    assert(!fixed_growth_purchase_reservation(blocked, 9, 8, deep, pacts));

    // A duplicate initial card is not a new guaranteed fixed source; an
    // actual third-copy promotion remains handled by the existing guard.
    blocked = policy;
    blocked.owned["深靛"] = { 1, false, true };
    assert(!fixed_growth_purchase_reservation(blocked, 9, 8, deep, pacts));
    blocked.owned["深靛"].copies = 2;
    assert(!should_upgrade_dynamic_shop(blocked, 9, 8, deep, pacts));

    // N12 R8: the loss response was buying every fitted off-pact recruit,
    // leaving the two initial Deep Indigo copies unpromoted despite the 2-gold quote.
    auto injured = active_iberia();
    injured.round = 8;
    injured.growth_scenario_horizon_round = 14;
    injured.current_life = 15;
    injured.last_round_life_loss = 10;
    injured.deployed_population = 8;
    injured.bench_occupied = 2;
    injured.observed_pact_layers["伊比利亚"] = 10;
    injured.owned["深靛"] = { 2, false, true, OperatorFormCounts { 2, 0 } };
    injured.verified_field_copies["深靛"] = 2;
    injured.full_field_offer_improvements = { { "仇白", 360 },
                                              { "华法琳", 3060 },
                                              { "深靛", 1200 },
                                              { "耶拉", 240 },
                                              { "锡人", 120 } };
    const std::vector<ShopOffer> injured_quotes { { "华法琳", 3, 5 },
                                                  { "仇白", 3, 4 },
                                                  { "深靛", 2, 3 },
                                                  { "锡人", 3, 2 },
                                                  { "耶拉", 3, 1 } };
    const auto result = choose_preparation(injured, 11, injured_quotes, pacts);
    assert(result.action == PreparationAction::Buy && result.name == "深靛" && result.price == 2);
    assert(result.reason.find("preserving the emergency recruit budget") != std::string::npos);
    assert(choose_preparation(injured, 5, injured_quotes, pacts).name == "深靛");
    assert(choose_preparation(injured, 4, injured_quotes, pacts).name == "华法琳");
    const auto both = project_primary_growth("伊比利亚", 8, 14, true, { { "深靛", false, true, std::nullopt, 2 } });
    const auto promoted = project_primary_growth("伊比利亚", 8, 14, true, { { "深靛", true, true } });
    assert(both.valid && promoted.valid && both.fixed_phase_additions == 28 && promoted.fixed_phase_additions == 28);
    injured.verified_field_copies.clear();
    assert(choose_preparation(injured, 11, injured_quotes, pacts).name == "华法琳");
    injured.verified_field_copies["深靛"] = 1;
    assert(choose_preparation(injured, 11, injured_quotes, pacts).name == "深靛");
    injured.bench_occupied = 9;
    assert(choose_preparation(injured, 11, injured_quotes, pacts).name == "华法琳");
    injured.bench_occupied = 2;
    injured.owned["深靛"].deployed = false;
    assert(choose_preparation(injured, 11, injured_quotes, pacts).name == "华法琳");
    injured.owned["深靛"].deployed = true;
    assert(add_initial_copies(injured.owned["深靛"]));
    assert(promote_initial_copies(injured.owned["深靛"], 3));
    assert(choose_preparation(injured, 9, injured_quotes, pacts).name == "华法琳");

    // The current preparation-end trigger is still ahead at the horizon.
    auto terminal = policy;
    terminal.growth_scenario_horizon_round = terminal.round;
    reserved = fixed_growth_purchase_reservation(terminal, 9, 8, deep, pacts);
    assert(reserved && reserved->remaining_phase_triggers == 1);
    assert(reserved->fixed_layer_additions_if_retained == 2);

    // Preparation-start already happened. Only the printed self-recipient
    // gets modeled; no unverified operator in front of Archetto is added.
    auto precision = policy;
    precision.primary_pact = "精准";
    precision.shop_level = 3;
    precision.observed_pact_layers = { { "精准", 20 } };
    precision.growth_scenario_horizon_round = precision.round;
    const std::vector<ShopOffer> archetto { { "空弦", 3, 0 } };
    assert(!fixed_growth_purchase_reservation(precision, 9, 8, archetto, pacts));
    precision.growth_scenario_horizon_round = precision.round + 2;
    reserved = fixed_growth_purchase_reservation(precision, 9, 8, archetto, pacts);
    assert(reserved && reserved->remaining_phase_triggers == 2);
    assert(reserved->fixed_layer_additions_if_retained == 6);

    // A capped deployment/kill source cannot become a fixed lower bound.
    auto egir = policy;
    egir.primary_pact = "阿戈尔";
    egir.observed_pact_layers = { { "阿戈尔", 48 } };
    const std::vector<ShopOffer> andreana { { "安哲拉", 3, 0 } };
    assert(!fixed_growth_purchase_reservation(egir, 9, 8, andreana, pacts));

    // Unmodeled on-acquisition and temporary/converted growth are excluded.
    auto arcane = policy;
    arcane.primary_pact = "奥术";
    arcane.observed_pact_layers = { { "奥术", 25 } };
    assert(!fixed_growth_purchase_reservation(arcane, 9, 8, { { "逻各斯", 4, 0 } }, pacts));
    auto ursus = policy;
    ursus.primary_pact = "乌萨斯";
    ursus.observed_pact_layers = { { "乌萨斯", 25 } };
    assert(!fixed_growth_purchase_reservation(ursus, 9, 8, { { "折桠", 2, 0 } }, pacts));

    std::cout << "Fixed growth reservation invariants passed\n";
}
