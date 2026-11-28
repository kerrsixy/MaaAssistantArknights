#include "Task/Roguelike/BlackFlow/BlackFlowRecruitmentDuty.h"
#include "Task/Roguelike/BlackFlow/BlackFlowVoucherOpportunity.h"

#include <iostream>

using namespace asst;
using namespace asst::blackflow;

RecruitmentDutyOffer make_offer(const std::string& name, const std::string& id, int page, int cost, int healing)
{
    RecruitmentDutyOffer offer;
    offer.client = "test_client";
    offer.uid = "test_identity";
    offer.run_id = "test_voucher";
    offer.name = name;
    offer.id = id;
    offer.page_index = page;
    offer.analysis_id = static_cast<std::uint64_t>(page + 1);
    offer.price_index = 0;
    offer.elite = 1;
    offer.level = 80;
    offer.hope_cost = cost;
    offer.operation = "招募";
    offer.planned_skill = 2;
    offer.skill_availability = SkillAvailability::Available;
    offer.observed_temporary = false;
    offer.ordinary_origin = true;
    offer.training_binding = "observed_non_temporary";
    offer.replacement_valid = true;
    offer.feasible = true;
    offer.capability = { DutyBound { 0, 0 }, DutyBound { healing, healing } };
    offer.marginal = offer.capability;
    return offer;
}

int main()
{
    int checks = 0, failures = 0;
    const auto check = [&](bool condition, const char* description) {
        ++checks;
        if (!condition) {
            ++failures;
            std::cout << "FAIL " << description << '\n';
        }
    };
    const auto legacy = make_offer("configured_option", "configured_id", 0, 6, 0);
    const auto first = make_offer("healing_option", "healing_id", 1, 6, 1);
    const auto repeated = make_offer("healing_option", "healing_id", 2, 6, 1);
    const std::vector<std::pair<std::string, int>> eligible { { legacy.name, 0 },
                                                              { first.name, 1 },
                                                              { repeated.name, 2 } };
    const auto duplicate = choose_recruitment_duty({ legacy, first, repeated }, eligible, legacy.name, 0, false);
    check(duplicate.selected_offer == 1, "complete equivalent cross-page observations identify one duty choice");

    auto distinct = repeated;
    distinct.id = "another_healing_id";
    check(
        !choose_recruitment_duty({ legacy, first, distinct }, eligible, legacy.name, 0, false).selected_offer,
        "same name with a different identity remains an ambiguous frontier");
    distinct = repeated;
    distinct.hope_cost = 5;
    check(
        !choose_recruitment_duty({ legacy, first, distinct }, eligible, legacy.name, 0, false).selected_offer,
        "different prices remain independently proved offers");

    auto free_fallback = legacy;
    free_fallback.hope_cost = 0;
    auto unavailable_first = first;
    auto unavailable_repeat = repeated;
    unavailable_first.feasible = false;
    unavailable_repeat.feasible = false;
    check(
        !choose_recruitment_duty(
             { free_fallback, unavailable_first, unavailable_repeat },
             { { legacy.name, 0 } },
             legacy.name,
             0,
             false)
             .selected_offer,
        "consumer excludes unaffordable healing offers before duty selection");
    const VoucherOpportunityContext storage { .hope = 4,
                                              .selected_offer_verified = true,
                                              .baseline_roles_present = true,
                                              .storage_observed = true,
                                              .can_store = true };
    check(
        choose_voucher_opportunity(
            storage,
            { legacy.name, RoguelikeRecruitTier::Suitable, 1, 0 },
            { { first.name, RoguelikeRecruitTier::Suitable, 2, 6 } })
            .request_stash,
        "hope below observed price preserves a verified stash opportunity");
    std::cout << "RECRUITMENT_DUTY checks=" << checks << " failures=" << failures << '\n';
    return failures == 0 ? 0 : 1;
}
