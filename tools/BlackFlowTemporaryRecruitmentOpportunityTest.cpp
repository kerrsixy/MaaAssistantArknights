#include <algorithm>
#include <iostream>

#include "Task/Roguelike/BlackFlow/BlackFlowTemporaryRecruitmentOpportunity.h"

int main()
{
    using namespace asst;
    using namespace asst::blackflow;
    int checks = 0, failures = 0;
    const auto expect = [&](bool value, const char* label) {
        ++checks;
        if (!value) {
            ++failures;
            std::cerr << "FAIL " << label << '\n';
        }
    };
    // Whitelisted native09c facts, not a synthetic UI or inferred account strength.
    TemporaryOutputOption mei { .name = "梅",
                                .page = 3,
                                .tier = RoguelikeRecruitTier::Suitable,
                                .score = 679,
                                .hope_cost = 0,
                                .rarity = 4,
                                .elite = 1,
                                .level = 60,
                                .verified = true,
                                .output_group = true,
                                .skill_available = true };
    TemporaryOutputOption chen { .name = "假日威龙陈",
                                 .tier = RoguelikeRecruitTier::Suitable,
                                 .score = 280,
                                 .hope_cost = 0,
                                 .rarity = 6,
                                 .elite = 1,
                                 .level = 80,
                                 .verified = true,
                                 .output_group = true,
                                 .positive_temporary = true,
                                 .skill_available = true };
    expect(
        choose_free_temporary_output(false, mei, { chen }).selected == 0,
        "native09c free temporary output precedes ordinary free four-star");
    expect(!choose_free_temporary_output(true, mei, { chen }).selected, "fixed opening unchanged");
    auto current = mei;
    current.immediate_duty_gain = true;
    expect(
        !choose_free_temporary_output(false, current, { chen }).selected,
        "urgent block or healing precedes opportunity");
    current = mei;
    current.output_group = false;
    expect(!choose_free_temporary_output(false, current, { chen }).selected, "do not replace a different role");
    current = mei;
    current.promotion = true;
    expect(!choose_free_temporary_output(false, current, { chen }).selected, "necessary promotion protected");
    current = mei;
    current.hope_cost = 2;
    expect(!choose_free_temporary_output(false, current, { chen }).selected, "narrow free-choice scope only");
    current = mei;
    current.verified = false;
    expect(!choose_free_temporary_output(false, current, { chen }).selected, "unknown current identity protected");
    current = mei;
    current.tier = RoguelikeRecruitTier::EliteTwo;
    expect(!choose_free_temporary_output(false, current, { chen }).selected, "current elite-two strategy protected");
    const auto rejected = [&](TemporaryOutputOption offer) {
        return !choose_free_temporary_output(false, mei, { offer }).selected;
    };
    auto other = chen;
    other.positive_temporary = false;
    expect(rejected(other), "badge unknown or ordinary is not temporary");
    other = chen;
    other.hope_cost = 1;
    expect(rejected(other), "paid temporary not automatically preferred");
    other = chen;
    other.hope_cost.reset();
    expect(rejected(other), "missing exact cost is unknown");
    other = chen;
    other.skill_available = false;
    expect(rejected(other), "locked or unknown selected skill rejected");
    other = chen;
    other.level = 40;
    expect(rejected(other), "weak current phase rejected");
    other = chen;
    other.level = 0;
    expect(rejected(other), "unknown level not maximum");
    other = chen;
    other.elite = -1;
    expect(rejected(other), "unknown elite rejected");
    other = chen;
    other.verified = false;
    expect(rejected(other), "unknown price identity or module qualification rejected");
    other = chen;
    other.output_group = false;
    expect(rejected(other), "no cross-role star-only replacement");
    other = chen;
    other.promotion = true;
    expect(rejected(other), "temporary promotion not a new free acquisition");
    other = chen;
    other.name = mei.name;
    expect(rejected(other), "same identity does not count as independent opportunity");
    other = chen;
    other.score = 300;
    other.name = "other-temporary-output";
    expect(
        choose_free_temporary_output(false, mei, { chen, other }).selected == 1,
        "configured priority chooses within comparable temporary pool");
    expect(
        !choose_free_temporary_output(false, mei, {}).selected,
        "reopened window without prior temporary never reuses old intent");
    // Controlled payable preferred candidate; actual ready-module config priority990.
    TemporaryOutputOption typhon { .name = "提丰",
                                   .tier = RoguelikeRecruitTier::Suitable,
                                   .score = 990,
                                   .hope_cost = 4,
                                   .rarity = 6,
                                   .elite = 2,
                                   .level = 90,
                                   .verified = true,
                                   .output_group = true,
                                   .skill_available = true };
    const std::vector<TemporaryOutputOption> payable_pool { mei, chen, typhon };
    const auto legacy = std::ranges::max_element(payable_pool, [](const auto& a, const auto& b) {
        return a.tier != b.tier ? a.tier > b.tier : a.score < b.score;
    });
    expect(legacy->name == typhon.name, "payable equipped target already wins configured tier priority");
    expect(
        !choose_free_temporary_output(false, *legacy, payable_pool).selected,
        "free temporary cannot displace selected qualified six-star ending target");
    TemporaryTrainingContract contract;
    contract.primary_source_sha256 = "74d7b046f1f36f44d6dfd896817a35aa8f0144838dfb8e4386774adff4976353";
    contract.effective_rank[1] = 7;
    contract.effective_rank[2] = 10;
    contract.promotion_system_max_level_user_declared = true;
    contract.all_modules_available_user_declared = true;
    expect(temporary_skill_rank(contract, true, 1, true) == 7, "actual E1 unlocked skill L7 without account");
    expect(!temporary_skill_rank(contract, true, 1, false), "E1 S3 remains locked despite future mastery");
    expect(temporary_skill_rank(contract, true, 2, true) == 10, "actual E2 unlocked skill M3 without account");
    expect(!temporary_skill_rank(contract, false, 2, true), "ordinary origin cannot borrow temporary mastery");
    expect(!temporary_skill_rank(contract, true, -1, true), "unknown phase does not borrow E2");
    expect(!temporary_skill_rank(contract, true, 0, true), "unsupported E0 system rank remains unknown");
    expect(
        temporary_e2_progression_supported(contract),
        "user promotion scope plus primary skill tiers supports system progression");
    contract.primary_source_sha256.clear();
    expect(!temporary_skill_rank(contract, true, 2, true), "missing primary contract stays unknown");
    expect(!temporary_e2_progression_supported(contract), "missing source cannot authorize promotion forecast");
    expect(!use_account_module_gate(true), "positive or confirmed temporary not vetoed by account module ownership");
    expect(use_account_module_gate(false), "ordinary and unknown origin retain account module gate");
    std::cout << "TEMPORARY_OPPORTUNITY checks=" << checks << " failures=" << failures << '\n';
    return failures ? 1 : 0;
}
