#include "RoguelikeRecruitImageAnalyzer.h"
#include "BlackFlow/GrayRecruitmentFields.h"
#include "RoguelikeParameterAnalyzer.h"
#include "RoguelikeRecruitEvidence.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <tuple>

#include "Config/TaskData.h"
#include "MaaUtils/NoWarningCV.hpp"
#include "Utils/Logger.hpp"
#include "Vision/Matcher.h"
#include "Vision/MultiMatcher.h"
#include "Vision/OCRer.h"
#include "Vision/RegionOCRer.h"
#include "Vision/TemplDetOCRer.h"

asst::blackflow::RecruitmentHopeReading
    asst::RoguelikeRecruitImageAnalyzer::read_blackflow_hope_balance(const cv::Mat& image)
{
    blackflow::RecruitmentHopeReading reading;
    reading.displayed = RoguelikeParameterAnalyzer::read_blackflow_hope(
        image,
        RoguelikeParameterAnalyzer::BlackFlowHopeLayout::RecruitmentHeader);
    if (!reading.displayed) {
        return reading;
    }
    OCRer empty_selection(image);
    empty_selection.set_task_info("BlackFlow@Roguelike@RecruitUnselectedInstruction");
    if (const auto empty = empty_selection.analyze(); empty && empty->size() == 1 && empty->front().score >= 0.9) {
        reading.state = blackflow::RecruitmentHopeState::UnselectedBalance;
        return reading;
    }

    OCRer title(image);
    title.set_task_info("BlackFlow@Roguelike@RecruitSelectedName");
    title.set_replace(
        Task.get<OcrTaskInfo>("CharsNameOcrReplace")->replace_map,
        Task.get<OcrTaskInfo>("CharsNameOcrReplace")->replace_full);
    const auto names = title.analyze();
    MultiMatcher flags(image);
    flags.set_task_info("RoguelikeRecruitOcrFlag");
    const auto anchors = flags.analyze();
    if (!names || !anchors) {
        return reading;
    }
    std::optional<int> selected_price;
    for (const auto& anchor : *anchors) {
        // Selected cards are tinted blue. The legacy binarized name/level
        // reader can clip their white name; read the raw name at the exact
        // currency anchor without weakening the ordinary candidate analyzer.
        OCRer card_name(image);
        card_name.set_task_info("RoguelikeRecruitOcr");
        card_name.set_roi(anchor.rect.move(Task.get("RoguelikeRecruitOcr")->roi));
        const auto card_names = card_name.analyze();
        if (!card_names || card_names->size() != 1 || card_names->front().score < 0.9) {
            continue;
        }
        const auto matches = std::ranges::count_if(*names, [&](const auto& name) {
            return name.score >= 0.9 && name.text == card_names->front().text;
        });
        if (matches == 0) {
            continue;
        }
        const auto price = analyze_hope_cost(image, anchor.rect, anchor.score);
        if (matches != 1 || selected_price || !price.hope_cost) {
            return reading;
        }
        selected_price = price.hope_cost;
    }
    if (!selected_price) {
        return reading;
    }
    reading.state = blackflow::RecruitmentHopeState::SelectedRemaining;
    reading.selected_cost = selected_price;
    return reading;
}

bool asst::RoguelikeRecruitImageAnalyzer::analyze()
{
    LogTraceFunction;
    m_result.clear();
    m_hope_cost_evidence.clear();
    m_candidate_evidence.clear();
    // Evidence identity only: never used to change recruitment decisions.
    static std::atomic<std::uint64_t> analysis_sequence { 0 };
    m_analysis_id = ++analysis_sequence;

    Matcher temporary_matcher(m_image);
    temporary_matcher.set_task_info("Roguelike@TempRecruitFlag");
    const auto temporary_match = temporary_matcher.analyze();
    const bool temporary_badge = temporary_match.has_value();
    const auto list_roi = Task.get("RoguelikeRecruitOcrFlag")->roi;
    // Detection may reach a partially visible right column. Keep the original
    // list geometry below for first-slot temporary-badge ownership.
    const Rect detection_roi { list_roi.x, list_roi.y, std::max(0, m_image.cols - list_roi.x), list_roi.height };

    // Some disabled cards have name/level text below the name OCR threshold.
    // Their own currency flags still give independent known/unknown price
    // evidence without promoting them into usable recruitment candidates.
    MultiMatcher currency_flags(m_image);
    currency_flags.set_task_info("RoguelikeRecruitOcrFlag");
    currency_flags.set_roi(detection_roi);
    if (const auto flags = currency_flags.analyze()) {
        for (const auto& flag : *flags) {
            m_hope_cost_evidence.emplace_back(analyze_hope_cost(m_image, flag.rect, flag.score));
        }
    }

    TemplDetOCRer analyzer(m_image);
    analyzer.set_task_info("RoguelikeRecruitOcrFlag", "RoguelikeRecruitOcr");
    analyzer.set_roi(detection_roi);
    analyzer.set_replace(
        Task.get<OcrTaskInfo>("CharsNameOcrReplace")->replace_map,
        Task.get<OcrTaskInfo>("CharsNameOcrReplace")->replace_full);
    analyzer.set_bin_threshold(Task.get("RoguelikeRecruitOcr")->specific_rect.x);

    auto result_opt = analyzer.analyze();
    if (!result_opt) {
        return false;
    }

    // using blue channel only when matching level to filter out the yellow ring
    cv::Mat bbb_image;
    {
        cv::Mat blue;
        cv::extractChannel(m_image, blue, 0);
        cv::merge(std::array { blue, blue, blue }, bbb_image);
    }

    sort_by_vertical_(*result_opt);
    for (const auto& res : *result_opt) {
        int elite = match_elite(res.rect);
        int level = match_level(bbb_image, res.rect);

        const auto found = std::ranges::find_if(m_hope_cost_evidence, [&](const auto& evidence) {
            return evidence.currency_rect == res.flag_rect;
        });
        const std::size_t evidence_index = static_cast<std::size_t>(found - m_hope_cost_evidence.begin());
        if (found == m_hope_cost_evidence.end()) {
            m_hope_cost_evidence.emplace_back(analyze_hope_cost(m_image, res.flag_rect, res.flag_score));
        }
        auto& hope_evidence = m_hope_cost_evidence[evidence_index];
        hope_evidence.name = res.text;
        RoguelikeRecruitCandidateEvidence observed {
            .analysis_id = m_analysis_id,
            .observation_index = m_candidate_evidence.size(),
            .name = res.text,
            .name_rect = res.rect,
            .name_score = res.score,
            .currency_flag_rect = res.flag_rect,
            .currency_flag_score = res.flag_score,
            .hope_cost_evidence_index = evidence_index,
            .elite = elite,
            .level = level,
            .temporary_search_roi = Task.get("Roguelike@TempRecruitFlag")->roi,
        };
        const bool positively_temporary = has_first_slot_temporary_badge(
            temporary_badge,
            res.rect.x,
            res.rect.y,
            list_roi.x,
            list_roi.y,
            list_roi.width,
            list_roi.height);
        if (positively_temporary) {
            observed.temporary = true;
            observed.temporary_badge_rect = temporary_match->rect;
            observed.temporary_badge_score = temporary_match->score;
            observed.temporary_reason = "positive_first_slot_badge_rule";
        }
        else {
            observed.temporary_reason = temporary_match ? "positive_badge_not_attributed_to_this_card"
                                                        : "missing_badge_is_not_negative_identity_proof";
        }

        if (level < 0) {
            // Keep the independently observed price as evidence, while retaining
            // the existing rule that an unverified level is not a usable recruit.
            observed.usability_reason = "level_OCR_unverified_legacy_result_excluded";
            m_candidate_evidence.emplace_back(std::move(observed));
            continue;
        }

        battle::roguelike::Recruitment info;
        info.rect = res.rect;
        info.name = res.text;
        info.elite = elite;
        info.level = level;
        info.hope_cost = hope_evidence.hope_cost;
        info.temporary = has_first_slot_temporary_badge(
            temporary_badge,
            res.rect.x,
            res.rect.y,
            list_roi.x,
            list_roi.y,
            list_roi.width,
            list_roi.height);
        if (info.temporary) {
            info.hope_cost = 0;
            hope_evidence.hope_cost = 0;
            hope_evidence.reason = "first_slot_temporary_badge";
            LogInfo << __FUNCTION__ << "First-slot temporary recruit" << info.name << "elite" << elite;
        }

        Log.info(__FUNCTION__, info.name, elite, level, info.rect);
        observed.usable_result_index = m_result.size();
        observed.legacy_temporary_flag = info.temporary;
        observed.usability_reason = level > 0 ? "included_in_legacy_result" : "included_with_unverified_level_zero";
        m_result.emplace_back(std::move(info));
        m_candidate_evidence.emplace_back(std::move(observed));
    }

    for (auto& observed : m_candidate_evidence) {
        observed.exact_price_link = resolve_candidate_hope_cost(observed).has_value();
        observed.price_link_reason = observed.exact_price_link ? "same_analysis_exact_currency_flag_and_index"
                                                               : "currency_link_ambiguous_stale_or_conflicting";
    }
    return !m_result.empty();
}

std::optional<std::reference_wrapper<const asst::RoguelikeRecruitHopeCostEvidence>>
    asst::RoguelikeRecruitImageAnalyzer::resolve_candidate_hope_cost(
        const RoguelikeRecruitCandidateEvidence& candidate) const noexcept
{
    if (candidate.analysis_id == 0 || candidate.analysis_id != m_analysis_id ||
        candidate.observation_index >= m_candidate_evidence.size() || !candidate.hope_cost_evidence_index ||
        *candidate.hope_cost_evidence_index >= m_hope_cost_evidence.size()) {
        return std::nullopt;
    }
    const auto& canonical = m_candidate_evidence[candidate.observation_index];
    if (candidate.name != canonical.name || candidate.name_rect != canonical.name_rect ||
        candidate.currency_flag_rect != canonical.currency_flag_rect ||
        candidate.hope_cost_evidence_index != canonical.hope_cost_evidence_index ||
        candidate.usable_result_index != canonical.usable_result_index) {
        return std::nullopt;
    }
    const auto& price = m_hope_cost_evidence[*candidate.hope_cost_evidence_index];
    if (price.currency_rect != candidate.currency_flag_rect || price.name != candidate.name ||
        std::ranges::count_if(
            m_hope_cost_evidence,
            [&](const auto& value) { return value.currency_rect == candidate.currency_flag_rect; }) != 1 ||
        std::ranges::count_if(m_candidate_evidence, [&](const auto& value) {
            return value.currency_flag_rect == candidate.currency_flag_rect;
        }) != 1) {
        return std::nullopt;
    }
    return std::cref(price);
}

int asst::RoguelikeRecruitImageAnalyzer::match_elite(const Rect& raw_roi)
{
    LogTraceFunction;

    static const std::unordered_map<std::string, int> EliteTaskName = {
        { "RoguelikeRecruitElite0", 0 },
        { "RoguelikeRecruitElite1", 1 },
        { "RoguelikeRecruitElite2", 2 },
    };

    RecruitEliteEvidence elite_result;

    for (const auto& [task_name, elite] : EliteTaskName) {
        Matcher analyzer(m_image);
        auto task_ptr = Task.get(task_name);
        analyzer.set_task_info(task_ptr);
        analyzer.set_roi(raw_roi.move(task_ptr->rect_move));

        if (!analyzer.analyze()) {
            continue;
        }

        elite_result.consider(elite, analyzer.get_result().score);
    }
    return elite_result.elite();
}

int asst::RoguelikeRecruitImageAnalyzer::match_level(const cv::Mat& image, const Rect& raw_roi)
{
    LogTraceFunction;

    RegionOCRer analyzer(image);
    analyzer.set_task_info("NumberOcrReplace");
    analyzer.set_roi(raw_roi.move(Task.get("RoguelikeRecruitLevel")->rect_move));
    analyzer.set_bin_expansion(1);

    if (!analyzer.analyze()) {
        // Disabled cards retain readable gray level digits below the default 140
        // threshold. Recover contrast from this anchored field, never an account.
        const auto roi = raw_roi.move(Task.get("RoguelikeRecruitLevel")->rect_move);
        const auto rect = make_rect<cv::Rect>(roi);
        const cv::Rect bounds(0, 0, image.cols, image.rows);
        if (roi.empty() || (rect & bounds) != rect) {
            return -1;
        }
        cv::Mat gray;
        cv::cvtColor(image(rect), gray, cv::COLOR_BGR2GRAY);
        double minimum = 0.0, maximum = 0.0;
        cv::minMaxLoc(gray, &minimum, &maximum);
        if (maximum >= 140 || maximum - minimum < 20) {
            return -1;
        }
        cv::Mat contrast;
        cv::normalize(gray, contrast, 0, 255, cv::NORM_MINMAX, CV_8U);
        cv::Mat ink;
        cv::threshold(contrast, ink, 140, 255, cv::THRESH_BINARY);
        const auto box = cv::boundingRect(ink);
        if (box.empty() || box.width < 3 || box.height < 7) {
            return -1;
        }
        cv::Mat adjusted = image.clone();
        cv::Mat ink3;
        cv::merge(std::array { contrast, contrast, contrast }, ink3);
        ink3.copyTo(adjusted(rect));
        RegionOCRer fallback(adjusted);
        fallback.set_roi(roi);
        fallback.set_use_char_model(true);
        fallback.set_bin_threshold(140);
        fallback.set_bin_expansion(1);
        const auto result = fallback.analyze();
        if (!result || result->score < 0.95 || result->text.empty() || result->text.size() > 3 ||
            !std::ranges::all_of(result->text, [](unsigned char c) { return c >= '0' && c <= '9'; })) {
            return -1;
        }
        RegionOCRer word(adjusted);
        word.set_roi(roi);
        word.set_bin_threshold(140);
        word.set_bin_expansion(1);
        const auto corroborated = word.analyze();
        if (!corroborated || corroborated->text != result->text || corroborated->score < 0.95) {
            return -1;
        }
        const int value = std::stoi(result->text);
        if (value < 1 || value > 100) {
            return -1;
        }
        LogTrace << __FUNCTION__ << "Anchored disabled-card level recovered" << value << result->score;
        return value;
    }

    const std::string& level = analyzer.get_result().text;
    if (level.empty() || !std::ranges::all_of(level, [](char c) -> bool { return std::isdigit(c); })) {
        return 0;
    }
    return std::stoi(level);
}

asst::RoguelikeRecruitHopeCostEvidence asst::RoguelikeRecruitImageAnalyzer::analyze_hope_cost(
    const cv::Mat& image,
    const Rect& currency_flag,
    double flag_score)
{
    RoguelikeRecruitHopeCostEvidence evidence;
    evidence.currency_rect = currency_flag;
    evidence.reason = "unverified_currency_anchor";
    if (image.empty() || image.type() != CV_8UC3 || !std::isfinite(flag_score) || flag_score < 0.9 ||
        currency_flag.width != 36 || currency_flag.height != 16) {
        return evidence;
    }

    // The fixed hope flag is a stable anchor; the name OCR rectangle is tightly
    // trimmed and therefore cannot safely locate these neighbouring fields.
    evidence.operation_roi = currency_flag.move({ 15, -25, 58, 23 });
    evidence.price_roi = currency_flag.move({ 38, -3, 60, 23 });
    const cv::Rect bounds(0, 0, image.cols, image.rows);
    const auto inside = [&](const Rect& roi) {
        const auto rect = make_rect<cv::Rect>(roi);
        return !roi.empty() && (rect & bounds) == rect;
    };
    if (!inside(currency_flag) || !inside(evidence.operation_roi) || !inside(evidence.price_roi) ||
        evidence.price_roi.y + evidence.price_roi.height > 630) {
        evidence.reason = "clipped_card_price_field";
        return evidence;
    }

    cv::Mat price_gray;
    cv::cvtColor(image(make_rect<cv::Rect>(evidence.price_roi)), price_gray, cv::COLOR_BGR2GRAY);
    double minimum = 0.0;
    double maximum = 0.0;
    cv::minMaxLoc(price_gray, &minimum, &maximum);
    if (maximum - minimum < 12.0) {
        evidence.reason = "no_price_ink";
        return evidence;
    }
    cv::Mat price_ink;
    double price_threshold = cv::threshold(price_gray, price_ink, 0, 255, cv::THRESH_BINARY | cv::THRESH_OTSU);
    auto ink = cv::boundingRect(price_ink);
    cv::Mat price_image = image;
    if (blackflow::has_red_recruitment_price_ink(image(make_rect<cv::Rect>(evidence.price_roi))) || ink.empty() ||
        ink.x < 2 || ink.y < 1 || ink.br().x > price_ink.cols - 2 || ink.br().y > price_ink.rows - 1 ||
        ink.width > 45 || ink.height < 7 || ink.height > 20) {
        const auto red = blackflow::isolated_red_recruitment_price(image(make_rect<cv::Rect>(evidence.price_roi)));
        if (!red) {
            evidence.reason = "clipped_or_ambiguous_price_ink";
            return evidence;
        }
        price_ink = *red;
        ink = cv::boundingRect(price_ink);
        price_image = image.clone();
        cv::Mat red3;
        cv::merge(std::array { price_ink, price_ink, price_ink }, red3);
        red3.copyTo(price_image(make_rect<cv::Rect>(evidence.price_roi)));
        price_threshold = 140;
    }
    evidence.digits_rect = { evidence.price_roi.x + ink.x, evidence.price_roi.y + ink.y, ink.width, ink.height };

    cv::Mat operation_gray;
    cv::cvtColor(image(make_rect<cv::Rect>(evidence.operation_roi)), operation_gray, cv::COLOR_BGR2GRAY);
    cv::Mat operation_ink;
    const double operation_threshold =
        cv::threshold(operation_gray, operation_ink, 0, 255, cv::THRESH_BINARY | cv::THRESH_OTSU);
    RegionOCRer operation(image, evidence.operation_roi);
    operation.set_bin_threshold(static_cast<int>(operation_threshold) + 1);
    operation.set_bin_expansion(1);
    if (const auto result = operation.analyze()) {
        evidence.operation = result->text;
        evidence.operation_score = result->score;
    }
    if ((evidence.operation != "招募" && evidence.operation != "进阶") || evidence.operation_score < 0.9) {
        evidence.reason = "unverified_card_operation";
        return evidence;
    }

    RegionOCRer price(price_image, evidence.price_roi);
    price.set_use_char_model(true);
    price.set_bin_threshold(static_cast<int>(price_threshold) + 1);
    price.set_bin_expansion(1);
    // No NumberOcrReplace: a clipped glyph such as I must never turn into 1.
    if (const auto result = price.analyze()) {
        evidence.raw_digits = result->text;
        evidence.digits_score = result->score;
    }
    if (evidence.raw_digits.empty() || evidence.raw_digits.size() > 2 || evidence.digits_score < 0.92 ||
        !std::ranges::all_of(evidence.raw_digits, [](unsigned char value) { return value >= '0' && value <= '9'; })) {
        evidence.reason = "unverified_price_digits";
        return evidence;
    }
    evidence.hope_cost = std::stoi(evidence.raw_digits);
    evidence.reason = "card_operation_and_price_digits";
    LogTrace << __FUNCTION__ << evidence.operation << "hope cost" << *evidence.hope_cost << evidence.price_roi
             << "score" << evidence.digits_score;
    return evidence;
}

asst::RoguelikeRecruitPageGeometry asst::RoguelikeRecruitImageAnalyzer::paging_geometry() const
{
    RoguelikeRecruitPageGeometry geometry;
    for (const auto& candidate : m_candidate_evidence) {
        if (!candidate.name.empty() && !candidate.name_rect.empty()) {
            geometry.named_cards.emplace_back(candidate.name, candidate.name_rect);
        }
    }
    for (const auto& price : m_hope_cost_evidence) {
        if (!price.currency_rect.empty()) {
            geometry.currency_anchors.emplace_back(price.currency_rect);
        }
    }
    std::ranges::sort(geometry.named_cards, [](const auto& lhs, const auto& rhs) {
        return std::tie(lhs.first, lhs.second.y, lhs.second.x) < std::tie(rhs.first, rhs.second.y, rhs.second.x);
    });
    std::ranges::sort(geometry.currency_anchors, [](const Rect& lhs, const Rect& rhs) {
        return std::tie(lhs.y, lhs.x) < std::tie(rhs.y, rhs.x);
    });
    return geometry;
}

asst::RoguelikeRecruitImageAnalyzer::PageAffordability asst::RoguelikeRecruitImageAnalyzer::classify_page_affordability(
    const std::vector<RoguelikeRecruitHopeCostEvidence>& prices,
    int hope)
{
    if (hope < 0 || prices.empty()) {
        return PageAffordability::Unknown;
    }
    if (std::ranges::any_of(prices, [hope](const auto& price) {
            return price.hope_cost && *price.hope_cost >= 0 && *price.hope_cost <= hope;
        })) {
        return PageAffordability::HasAffordableCard;
    }
    if (std::ranges::all_of(prices, [hope](const auto& price) { return price.hope_cost && *price.hope_cost > hope; })) {
        return PageAffordability::NoAffordableCard;
    }
    return PageAffordability::Unknown;
}

std::string asst::RoguelikeRecruitImageAnalyzer::paging_stop_reason(
    const RoguelikeRecruitPageGeometry& current,
    const std::optional<RoguelikeRecruitPageGeometry>& previous,
    int observation_step,
    int max_observations)
{
    if (observation_step < 0 || max_observations <= 0 || observation_step >= max_observations) {
        return "invalid_observation_budget";
    }
    if (previous && !current.named_cards.empty() && !current.currency_anchors.empty() &&
        current.named_cards.size() == previous->named_cards.size() &&
        current.currency_anchors.size() == previous->currency_anchors.size()) {
        const auto close = [](const Rect& lhs, const Rect& rhs) {
            return std::abs(lhs.x - rhs.x) < 20 && std::abs(lhs.y - rhs.y) < 5;
        };
        const bool names_equal =
            std::ranges::equal(current.named_cards, previous->named_cards, [&](const auto& lhs, const auto& rhs) {
                return lhs.first == rhs.first && close(lhs.second, rhs.second);
            });
        if (names_equal && std::ranges::equal(current.currency_anchors, previous->currency_anchors, close)) {
            return "raw_geometry_unchanged";
        }
    }
    if (observation_step >= max_observations - 1) {
        return "observation_limit";
    }
    return {};
}
