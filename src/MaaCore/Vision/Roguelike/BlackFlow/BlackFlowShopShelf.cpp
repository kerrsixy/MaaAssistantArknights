#include "BlackFlowShopShelf.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

#include "Utils/DebugImageHelper.hpp"
#include "Utils/Logger.hpp"
#include "Utils/StringMisc.hpp"
#include "Vision/Matcher.h"
#include "Vision/OCRer.h"
#include "Vision/RegionOCRer.h"

namespace asst::blackflow::shop_shelf_detail
{
bool is_head_title(const TextRect& title, int image_width, int viewport_bottom)
{
    const auto& rect = title.rect;
    return title.text == "前瞻性投资系统" && title.score >= 0.90 && rect.x >= 410 && rect.x <= 442 && rect.y >= 160 &&
           rect.y <= 210 && rect.width >= 100 && rect.height >= 18 && rect.height <= 40 &&
           rect.x + rect.width <= std::min(605, image_width) && rect.y + rect.height <= viewport_bottom;
}
}

std::optional<asst::blackflow::ShopShelfPage> asst::blackflow::BlackFlowShopShelf::recognize(const cv::Mat& image)
{
    if (image.empty()) {
        return std::nullopt;
    }
    Matcher anchor(image);
    anchor.set_task_info("BlackFlow@Roguelike@StageTraderLeave");
    if (!anchor.analyze()) {
        return std::nullopt;
    }
#ifdef ASST_DEBUG
    utils::save_debug_image(image, utils::path("debug/blackflow_shop"), true);
#endif
    OCRer names(image);
    names.set_task_info("BlackFlow@RoguelikeTraderShoppingOcr");
    const auto result = names.analyze();
    if (!result) {
        return std::nullopt;
    }
    ShopShelfPage page;
    // The fixed footer and leave button cover shelf pixels even though they are inside the screenshot.
    const int viewport_bottom = std::min(630, image.rows);
    const Rect leave = anchor.get_result().rect;
    for (const auto& name : *result) {
        if (shop_shelf_detail::is_head_title(name, image.cols, viewport_bottom)) {
            page.head_verified = true;
        }
        // Product titles start at the left edge of one of the four cards. This excludes price labels,
        // investment balances, and the fixed shop controls from clipped-product evidence.
        const int column = (name.rect.x - 410 + 20) / 207;
        const int card_left = 410 + column * 207;
        const int card_right = std::min(card_left + 195, image.cols);
        if (column < 0 || column > 3 || std::abs(name.rect.x - card_left) > 32 || name.rect.y < 160 ||
            name.rect.height < 18 || name.rect.width < 40 || name.score < 0.85 || name.text == "前瞻性投资系统" ||
            std::ranges::none_of(name.text, [](unsigned char ch) { return ch >= 0x80; })) {
            continue;
        }
        ShopShelfOffer offer { .name = name.text, .rect = name.rect };
        // A thin leading glyph can be omitted by text detection while the full title
        // remains visible inside its card. Re-read that bounded line instead of
        // guessing the item from an approximate name or relaxing its price check.
        if (name.rect.x - card_left > 20) {
            RegionOCRer title(image);
            title.set_task_info("BlackFlow@RoguelikeTraderShoppingOcr");
            title.set_use_raw(true);
            title.set_bin_threshold(0, 255);
            title.set_roi({ card_left, name.rect.y - 3, card_right - card_left, name.rect.height + 6 });
            if (const auto full = title.analyze(); full && full->score >= 0.90 && full->text.ends_with(name.text)) {
                offer.name = full->text;
                LogDebug << __FUNCTION__ << "Complete shelf title observed" << name.text << offer.name;
            }
        }
        const Rect price_area { card_left, name.rect.y + 130, card_right - card_left, 80 };
        if (price_area.y + price_area.height > viewport_bottom) {
            page.clipped_content = true;
            page.offers.emplace_back(std::move(offer));
            continue;
        }
        Matcher coin(image);
        coin.set_task_info("RoguelikeTraderShopping");
        coin.set_roi(price_area);
        if (coin.analyze()) {
            const auto& icon = coin.get_result().rect;
            const Rect field { icon.x + icon.width, icon.y - 8, card_right - icon.x - icon.width, icon.height + 16 };
            const bool covered = field.x < leave.x + leave.width && field.x + field.width > leave.x &&
                                 field.y < leave.y + leave.height && field.y + field.height > leave.y;
            if (!covered && field.width >= 24 && field.y >= 0 && field.y + field.height <= viewport_bottom) {
                RegionOCRer price(image);
                price.set_task_info("NumberOcrReplace");
                price.set_replace({});
                // Thresholding unaffordable grey digits previously left a 6x5 border fragment;
                // the I->1 replacement then turned that fragment into a plausible low price.
                // Recognize the complete card-bounded field without threshold-based cropping.
                price.set_bin_threshold(0, 255);
                price.set_roi(field);
                int amount = 0;
                if (const auto value = price.analyze();
                    value && value->score >= 0.90 && value->rect.height >= 24 && !value->text.empty() &&
                    std::ranges::all_of(value->text, [](char ch) { return ch >= '0' && ch <= '9'; }) &&
                    utils::chars_to_number(value->text, amount) && amount >= 0 && amount < 1000) {
                    offer.price = amount;
                }
            }
        }
        page.offers.emplace_back(std::move(offer));
    }
    std::ranges::sort(page.offers, [](const auto& lhs, const auto& rhs) {
        return std::tie(lhs.name, lhs.rect.y, lhs.rect.x) < std::tie(rhs.name, rhs.rect.y, rhs.rect.x);
    });
    return page;
}

bool asst::blackflow::BlackFlowShopShelf::same_view(const ShopShelfPage& lhs, const ShopShelfPage& rhs)
{
    if (lhs.offers.empty() || rhs.offers.empty() || lhs.clipped_content != rhs.clipped_content) {
        return false;
    }
    const auto column = [](const Rect& rect) {
        return (rect.x - 410 + 20) / 207;
    };
    const auto same_anchor = [&](const ShopShelfOffer& a, const ShopShelfOffer& b) {
        return a.name == b.name && column(a.rect) == column(b.rect);
    };
    const auto exact = [&]() {
        if (lhs.offers.size() != rhs.offers.size()) {
            return false;
        }
        for (std::size_t i = 0; i < lhs.offers.size(); ++i) {
            const auto& a = lhs.offers[i];
            const auto& b = rhs.offers[i];
            if (!same_anchor(a, b) || a.price != b.price || std::abs(a.rect.y - b.rect.y) > 4) {
                return false;
            }
        }
        return true;
    };
    if (exact()) {
        return true;
    }
    // Scrolling geometry is independent of prices and unstable OCR fragments.
    // A purchase still requires seek's fresh exact title and price verification.
    std::size_t matched = 0;
    int first_column = -1, min_y = 10'000, max_y = -1;
    bool multiple_columns = false;
    for (const auto& a : lhs.offers) {
        const auto left_count =
            std::ranges::count_if(lhs.offers, [&](const auto& item) { return same_anchor(a, item); });
        const auto right_count =
            std::ranges::count_if(rhs.offers, [&](const auto& item) { return same_anchor(a, item); });
        if (left_count != 1 || right_count != 1) {
            continue;
        }
        const auto found = std::ranges::find_if(rhs.offers, [&](const auto& item) { return same_anchor(a, item); });
        // Any uniquely associated title with actual vertical movement vetoes stability.
        if (std::abs(a.rect.y - found->rect.y) > 4) {
            return false;
        }
        ++matched;
        const int col = column(a.rect);
        if (first_column < 0) {
            first_column = col;
        }
        multiple_columns = multiple_columns || col != first_column;
        min_y = std::min(min_y, a.rect.y);
        max_y = std::max(max_y, a.rect.y);
    }
    // Require a majority across separate rows and columns. One repeated title or
    // a mostly unobserved page cannot establish a stationary viewport.
    const auto required = std::max<std::size_t>(3, (std::min(lhs.offers.size(), rhs.offers.size()) * 2 + 2) / 3);
    return matched >= required && multiple_columns && max_y - min_y >= 100;
}

std::optional<asst::blackflow::ShopShelfPage>
    asst::blackflow::BlackFlowShopShelf::rewind(const Observe& observe, const Scroll& scroll, int limit)
{
    auto previous = observe();
    if (!previous) {
        return std::nullopt;
    }
    if (limit > 0 && previous->head_verified) {
        return previous;
    }
    int stable = 0;
    for (int i = 0; i < limit; ++i) {
        if (!scroll(false)) {
            return std::nullopt;
        }
        auto current = observe();
        if (!current) {
            return std::nullopt;
        }
        if (current->head_verified) {
            return current;
        }
        stable = same_view(*previous, *current) ? stable + 1 : 0;
        previous = std::move(current);
        if (stable >= 2) {
            return previous;
        }
    }
    LogWarn << __FUNCTION__ << "Shop shelf head was not established";
    return std::nullopt;
}

std::optional<asst::blackflow::ShopShelfInventory>
    asst::blackflow::BlackFlowShopShelf::scan(const Observe& observe, const Scroll& scroll, int limit)
{
    auto previous = rewind(observe, scroll, limit);
    if (!previous) {
        return std::nullopt;
    }
    ShopShelfInventory inventory;
    int stable = 0;
    bool moved = false;
    for (int i = 0; i < limit; ++i) {
        ++inventory.observations;
        for (const auto& offer : previous->offers) {
            if (std::ranges::none_of(inventory.offers, [&](const auto& known) {
                    return known.name == offer.name && known.price == offer.price;
                })) {
                inventory.offers.emplace_back(offer);
            }
        }
        if (!scroll(true)) {
            return std::nullopt;
        }
        auto current = observe();
        if (!current) {
            return std::nullopt;
        }
        const bool unchanged = same_view(*previous, *current);
        stable = unchanged ? stable + 1 : 0;
        moved |= !unchanged;
        const bool settled_shelf =
            unchanged && !current->clipped_content && (moved || current->head_verified) &&
            previous->offers.size() == current->offers.size() &&
            std::ranges::equal(previous->offers, current->offers, [](const auto& a, const auto& b) {
                return a.name == b.name && a.price == b.price && std::abs(a.rect.y - b.rect.y) <= 4;
            });
        if (settled_shelf) {
            return inventory;
        }
        previous = std::move(current);
        if (stable >= 2) {
            if (previous->clipped_content) {
                LogWarn << __FUNCTION__ << "Shop shelf stopped with clipped products; tail remains unverified";
                return std::nullopt;
            }
            return inventory;
        }
    }
    LogWarn << __FUNCTION__ << "Shop shelf tail was not established";
    return std::nullopt;
}

std::optional<asst::blackflow::ShopShelfOffer> asst::blackflow::BlackFlowShopShelf::seek(
    const ShopShelfOffer& target,
    const Observe& observe,
    const Scroll& scroll,
    int limit)
{
    if (limit <= 0) {
        return std::nullopt;
    }
    const auto fresh_match = [&]() -> std::optional<ShopShelfOffer> {
        const auto fresh = observe();
        if (!fresh) {
            return std::nullopt;
        }
        const auto verified = std::ranges::find_if(fresh->offers, [&](const auto& offer) {
            return offer.name == target.name && offer.price == target.price;
        });
        return verified == fresh->offers.end() ? std::nullopt : std::optional(*verified);
    };
    const auto matches_target = [&](const ShopShelfOffer& offer) {
        return offer.name == target.name && offer.price == target.price;
    };
    auto current = observe();
    if (!current) {
        return std::nullopt;
    }
    if (std::ranges::any_of(current->offers, matches_target)) {
        // A full scan often ends on the desired product's page. Verify it again
        // here instead of navigating away and reconstructing the same viewport.
        return fresh_match();
    }
    // No input has occurred since this observation. Reuse it as rewind's first
    // sample, then obtain fresh observations after every subsequent scroll.
    const Observe rewind_observe = [&]() {
        return current ? std::exchange(current, std::nullopt) : observe();
    };
    std::optional<ShopShelfOffer> found_on_return;
    const Observe observe_on_return = [&]() -> std::optional<ShopShelfPage> {
        auto page = rewind_observe();
        if (page) {
            const auto found = std::ranges::find_if(page->offers, matches_target);
            if (found != page->offers.end()) {
                found_on_return = *found;
                return std::nullopt;
            }
        }
        return page;
    };
    auto page = rewind(observe_on_return, scroll, limit);
    if (found_on_return) {
        return fresh_match();
    }
    int stable = 0;
    for (int i = 0; page && i < limit; ++i) {
        const auto found = std::ranges::find_if(page->offers, matches_target);
        if (found != page->offers.end()) {
            // Re-observe after returning to the product; the cached rectangle is intentionally discarded.
            return fresh_match();
        }
        if (!scroll(true)) {
            return std::nullopt;
        }
        auto next = observe();
        if (!next) {
            return std::nullopt;
        }
        stable = same_view(*page, *next) ? stable + 1 : 0;
        if (stable >= 2) {
            return std::nullopt;
        }
        page = std::move(next);
    }
    return std::nullopt;
}
