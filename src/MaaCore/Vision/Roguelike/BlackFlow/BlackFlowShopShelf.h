#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "Common/AsstTypes.h"
#include "MaaUtils/NoWarningCVMat.hpp"

namespace asst::blackflow
{
struct ShopShelfOffer
{
    std::string name;
    std::optional<int> price;
    Rect rect;
};

struct ShopShelfPage
{
    std::vector<ShopShelfOffer> offers;
    // A visible product title whose price row extends under the fixed footer.
    bool clipped_content = false;
    // Exact investment-system title fully visible in the first card/top row.
    // This proves only the head, never tail completeness or a product price.
    bool head_verified = false;
};

struct ShopShelfInventory
{
    std::vector<ShopShelfOffer> offers;
    int observations = 0;
};

// Navigation supplies fresh observations. Coordinates from earlier pages are never clickable evidence.
class BlackFlowShopShelf
{
public:
    using Observe = std::function<std::optional<ShopShelfPage>()>;
    using Scroll = std::function<bool(bool down)>;

    static std::optional<ShopShelfPage> recognize(const cv::Mat& image);
    static bool same_view(const ShopShelfPage& lhs, const ShopShelfPage& rhs);

    static std::optional<ShopShelfInventory> scan(const Observe& observe, const Scroll& scroll, int limit = 8);
    static std::optional<ShopShelfOffer>
        seek(const ShopShelfOffer& target, const Observe& observe, const Scroll& scroll, int limit = 8);

    // Restore the verified shelf head before handing control to the investment entry.
    static std::optional<ShopShelfPage> rewind(const Observe& observe, const Scroll& scroll, int limit = 8);
};
}
