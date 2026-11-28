#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "Task/Roguelike/RoguelikeRecruitPolicy.h"

namespace asst::blackflow
{
struct TemporaryTrainingContract
{
    std::array<std::optional<int>, 3> effective_rank;
    std::string primary_source_sha256;
    bool promotion_system_max_level_user_declared = false;
    bool all_modules_available_user_declared = false;
};

[[nodiscard]] TemporaryTrainingContract load_temporary_training_contract();

inline bool temporary_e2_progression_supported(const TemporaryTrainingContract& contract)
{
    return !contract.primary_source_sha256.empty() && contract.effective_rank[2].has_value() &&
           contract.promotion_system_max_level_user_declared;
}

inline std::optional<int> temporary_skill_rank(
    const TemporaryTrainingContract& contract,
    bool positive_temporary,
    int elite,
    bool slot_available)
{
    if (!positive_temporary || !slot_available || elite < 0 || elite > 2 || contract.primary_source_sha256.empty()) {
        return std::nullopt;
    }
    return contract.effective_rank[static_cast<std::size_t>(elite)];
}

inline bool use_account_module_gate(bool positive_temporary)
{
    return !positive_temporary;
}

struct TemporaryOutputOption
{
    std::string name;
    int page = 0;
    RoguelikeRecruitTier tier = RoguelikeRecruitTier::Skip;
    int score = 0;
    std::optional<int> hope_cost;
    int rarity = 0;
    int elite = -1;
    int level = -1;
    bool verified = false;
    bool output_group = false;
    bool immediate_duty_gain = false;
    bool promotion = false;
    bool positive_temporary = false;
    bool skill_available = false;
};

struct TemporaryOutputDecision
{
    std::optional<std::size_t> selected;
    std::string reason = "current_role_or_offer_keeps_configured_choice";
};

// This is a free temporary acquisition preference within the configured output
// role, not proof of DPS, anti-air, map coverage or superiority across roles.
inline TemporaryOutputDecision choose_free_temporary_output(
    bool fixed_opening,
    const TemporaryOutputOption& current,
    const std::vector<TemporaryOutputOption>& options)
{
    TemporaryOutputDecision result;
    if (fixed_opening || !current.verified || !current.output_group || current.immediate_duty_gain ||
        current.promotion || current.positive_temporary || current.rarity <= 0 || current.rarity >= 6 ||
        current.tier != RoguelikeRecruitTier::Suitable || current.hope_cost != std::optional<int>(0)) {
        return result;
    }
    for (std::size_t index = 0; index < options.size(); ++index) {
        const auto& offer = options[index];
        if (!offer.verified || !offer.output_group || !offer.positive_temporary || offer.promotion ||
            offer.rarity != 6 || offer.hope_cost != std::optional<int>(0) || offer.tier != current.tier ||
            offer.name.empty() || offer.name == current.name || offer.level <= 0 ||
            !is_recruitment_strength_sufficient(offer.elite, offer.level) || !offer.skill_available) {
            continue;
        }
        if (!result.selected || offer.score > options[*result.selected].score) {
            result.selected = index;
        }
    }
    if (result.selected) {
        result.reason = "free_verified_temporary_six_star_same_output_role_opportunity_not_DPS_dominance";
    }
    return result;
}
}
