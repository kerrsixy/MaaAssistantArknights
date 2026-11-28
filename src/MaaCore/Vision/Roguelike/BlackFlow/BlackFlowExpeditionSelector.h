#pragma once

#include <optional>
#include <string>
#include <vector>

#include "Common/AsstTypes.h"
#include "MaaUtils/NoWarningCVMat.hpp"

namespace asst::blackflow
{
struct ExpeditionSelectorObservation
{
    bool selector_verified = false;
    bool departure_verified = false;
    std::optional<std::string> selected_name;
    std::optional<Rect> back;
    std::optional<Rect> confirm;
    std::vector<Rect> portrait_sites;
};

// Identity comes from the complete return sentence, not skin-dependent heads
// or the name labels that overlap rarity stars in this selector.
[[nodiscard]] ExpeditionSelectorObservation
    observe_expedition_selector(const cv::Mat& image, const std::vector<std::string>& current_run_members);
}
