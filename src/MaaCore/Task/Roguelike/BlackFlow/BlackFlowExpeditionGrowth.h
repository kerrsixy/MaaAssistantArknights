#pragma once

#include <optional>
#include <string_view>

namespace asst::blackflow::expedition_growth
{
struct EarlyGrowthEvidence
{
    std::optional<int> floor;
    bool regular_action = false;
    bool retained_primary_output = false;
    bool retained_primary_training = false;
    bool retained_primary_actual_skill = false;
    bool retained_persistent_blocker = false;
    bool known_sustain_dependency = false;
};

// Enables an optional growth tradeoff, never a no-healing survival certificate.
// Unknown weather/future ordinary combat is not converted to proven safety.
[[nodiscard]] inline bool early_healing_growth_allowed(const EarlyGrowthEvidence& evidence)
{
    return evidence.floor && *evidence.floor >= 1 && *evidence.floor <= 2 && evidence.regular_action &&
           evidence.retained_primary_output && evidence.retained_primary_training &&
           evidence.retained_primary_actual_skill && evidence.retained_persistent_blocker &&
           !evidence.known_sustain_dependency;
}

// Caller supplies the actual confirmed effect text, never a glyph-only or
// inferred catalog description. Positive damage retains healing even when its
// exact future route applicability remains unresolved.
[[nodiscard]] inline bool known_allied_forced_damage(bool identity_verified, std::string_view effect)
{
    return identity_verified && (effect.find("我方单位部署后损失") != std::string_view::npos ||
                                 effect.find("敌人和我方每秒损失生命") != std::string_view::npos);
}
} // namespace asst::blackflow::expedition_growth
