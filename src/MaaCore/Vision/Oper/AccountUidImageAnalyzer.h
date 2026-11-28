#pragma once
#include "Vision/OCRer.h"
#include "Vision/RegionOCRer.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>

namespace asst
{
struct AccountUidImageObservation
{
    std::string uid;
    double full_score = 0;
    double row_score = 0;
};

// Strict field parsing: no digit substitutions, substrings, cache hints or
// approximate identity matching. UID/ID are labels, never part of the number.
inline std::optional<std::string> parse_account_uid_field(std::string text, bool require_label = false)
{
    std::erase_if(text, [](unsigned char c) { return std::isspace(c) != 0; });
    auto upper = text;
    for (auto& c : upper) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    std::size_t prefix = upper.starts_with("UID") ? 3 : upper.starts_with("ID") ? 2 : 0;
    if (require_label && !prefix) {
        return std::nullopt;
    }
    if (prefix) {
        text.erase(0, prefix);
        if (text.starts_with(":")) {
            text.erase(0, 1);
        }
        else if (text.starts_with("：")) {
            text.erase(0, std::string("：").size());
        }
    }
    if (text.size() < 8 || text.size() > 12 ||
        !std::ranges::all_of(text, [](unsigned char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    return text;
}

inline std::optional<std::string> reconcile_account_uid_fields(
    const std::optional<std::string>& full,
    double full_score,
    const std::optional<std::string>& row,
    double row_score)
{
    if (!full || !row || !std::isfinite(full_score) || !std::isfinite(row_score) || full_score < .95 ||
        row_score < .95 || *full != *row) {
        return std::nullopt;
    }
    return full;
}

class AccountUidImageAnalyzer final : public VisionHelper
{
public:
    using VisionHelper::VisionHelper;

    [[nodiscard]] std::optional<AccountUidImageObservation> home() const { return read(false); }

    [[nodiscard]] std::optional<AccountUidImageObservation> self_profile() const { return read(true); }

private:
    std::optional<AccountUidImageObservation> read(bool profile) const
    {
        if (m_image.empty() || m_image.cols != 1280 || m_image.rows != 720) {
            return std::nullopt;
        }
        OCRer full_reader(m_image);
        const auto text = full_reader.analyze();
        if (!text) {
            return std::nullopt;
        }
        const auto within = [](const Rect& r, const Rect& band) {
            return r.x >= band.x && r.y >= band.y && r.width > 0 && r.height > 0 &&
                   r.x + r.width <= band.x + band.width && r.y + r.height <= band.y + band.height;
        };
        const auto anchor = [&](std::string_view expected, Rect band) {
            return std::ranges::any_of(*text, [&](const auto& row) {
                return row.text == expected && std::isfinite(row.score) && row.score >= .95 && within(row.rect, band);
            });
        };
        if (profile && (!anchor("我的信息", { 650, 0, 260, 85 }) || !anchor("个人名片", { 35, 75, 250, 100 }) ||
                        !anchor("雇佣干员进度", { 220, 430, 200, 70 }))) {
            return std::nullopt;
        }
        const Rect full_band = profile ? Rect { 800, 180, 300, 60 } : Rect { 0, 410, 300, 55 };
        std::optional<std::string> full;
        double full_score = 0;
        for (const auto& row : *text) {
            if (!std::isfinite(row.score) || row.score < .95 || !within(row.rect, full_band)) {
                continue;
            }
            const auto candidate = parse_account_uid_field(row.text, profile);
            if (!candidate) {
                continue;
            }
            if (full && *full != *candidate) {
                return std::nullopt;
            }
            full = candidate;
            full_score = std::max(full_score, row.score);
        }
        // This recognition-only read is always independent of the full detector,
        // even when full OCR found a seemingly confident numeric field.
        RegionOCRer row_reader(m_image, profile ? Rect { 830, 198, 120, 30 } : Rect { 60, 423, 115, 26 });
        row_reader.set_use_raw(true);
        row_reader.set_bin_threshold(80, 255);
        const auto row = row_reader.analyze();
        const auto numeric = row ? parse_account_uid_field(row->text) : std::nullopt;
        const double row_score = row ? row->score : 0;
        const auto uid = reconcile_account_uid_fields(full, full_score, numeric, row_score);
        if (!uid) {
            return std::nullopt;
        }
        return AccountUidImageObservation { *uid, full_score, row_score };
    }
};
}
