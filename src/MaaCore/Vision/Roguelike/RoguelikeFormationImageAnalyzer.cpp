#include "RoguelikeFormationImageAnalyzer.h"

#include <algorithm>

#include "MaaUtils/NoWarningCV.hpp"

#include "Config/TaskData.h"
#include "Config/TemplResource.h"
#include "Utils/Logger.hpp"
#include "Vision/MultiMatcher.h"
#include "Vision/OCRer.h"
#include "Vision/TemplDetOCRer.h"

bool asst::RoguelikeFormationImageAnalyzer::analyze()
{
    return analyze("RoguelikeFormationOcr");
}

bool asst::RoguelikeFormationImageAnalyzer::analyze(const std::string& ocr_task_name, std::optional<Rect> expected_card)
{
    m_result.clear();

    const bool blackflow = ocr_task_name == "BlackFlow@RoguelikeFormationOcr";
    TemplDetOCRer analyzer(m_image);
    analyzer.set_task_info(blackflow ? "BlackFlowPreparationStableCard" : "RoguelikeFormationOper", ocr_task_name);
    Rect card_move;
    Rect card_domain;
    if (blackflow) {
        const auto stable = Task.get<MatchTaskInfo>("BlackFlowPreparationStableCard");
        const auto legacy = Task.get("RoguelikeFormationOper");
        if (!stable || !legacy || stable->templ_names.size() != 1 || stable->rect_move.empty()) {
            return false;
        }
        card_move = stable->rect_move;
        const auto& templ = TemplResource::get_instance().get_templ(stable->templ_names.front());
        const auto grid = legacy->roi;
        card_domain = grid;
        Rect search { grid.x - card_move.x,
                      grid.y - card_move.y,
                      grid.width - card_move.width + templ.cols,
                      grid.height - card_move.height + templ.rows };
        if (expected_card) {
            constexpr int anchor_margin = 14;
            search = correct_rect(
                { expected_card->x - card_move.x - anchor_margin,
                  expected_card->y - card_move.y - anchor_margin,
                  templ.cols + 2 * anchor_margin,
                  templ.rows + 2 * anchor_margin },
                search);
            if (search.width < templ.cols || search.height < templ.rows) {
                return false;
            }
        }
        analyzer.set_roi(search);
        analyzer.set_flag_rect_move(card_move.move(Task.get(ocr_task_name)->roi));
    }
    auto replace_task = Task.get<OcrTaskInfo>("CharsNameOcrReplace");
    analyzer.set_replace(replace_task->replace_map, replace_task->replace_full);
    analyzer.set_bin_threshold(Task.get(ocr_task_name)->special_params[0]);

    auto result_opt = analyzer.analyze();
    if (!result_opt) {
        return false;
    }
    sort_by_vertical_(*result_opt);
    for (const auto& res : *result_opt) {
        FormationOper oper;
        oper.rect = blackflow ? res.flag_rect.move(card_move) : res.flag_rect;
        if (!Rect(0, 0, m_image.cols, m_image.rows).include(oper.rect) ||
            (blackflow && !card_domain.include(oper.rect))) {
            continue;
        }
        oper.selected = selected_analyze(oper.rect);
        oper.name = res.text;
        if (ocr_task_name == "BlackFlow@RoguelikeFormationOcr") {
            const auto task = Task.get<OcrTaskInfo>("BlackFlowFormationExpeditionAway");
            if (!task) {
                return false;
            }
            const auto roi = oper.rect.move(task->rect_move);
            if (!roi.empty() && roi.x >= 0 && roi.y >= 0 && roi.x + roi.width <= m_image.cols &&
                roi.y + roi.height <= m_image.rows) {
                OCRer away(m_image);
                away.set_task_info(task);
                away.set_roi(roi);
                if (const auto observed = away.analyze()) {
                    for (const auto& hit : *observed) {
                        if (hit.text == "探查中") {
                            oper.expedition_away_score = std::max(oper.expedition_away_score, hit.score);
                            oper.expedition_away = oper.expedition_away_score >= 0.95;
                        }
                    }
                }
            }
        }

#ifdef ASST_DEBUG
        if (oper.selected) {
            cv::rectangle(m_image_draw, make_rect<cv::Rect>(oper.rect), cv::Scalar(0, 0, 255), 3);
        }
        else {
            cv::rectangle(m_image_draw, make_rect<cv::Rect>(oper.rect), cv::Scalar(0, 255, 0), 3);
        }
#endif

        m_result.emplace_back(oper);
    }

    return !m_result.empty();
}

const std::vector<asst::RoguelikeFormationImageAnalyzer::FormationOper>&
    asst::RoguelikeFormationImageAnalyzer::get_result() const noexcept
{
    return m_result;
}

bool asst::RoguelikeFormationImageAnalyzer::selected_analyze(const Rect& roi)
{
    cv::Mat img_roi = m_image(make_rect<cv::Rect>(roi));
    cv::Mat bin;
    cv::inRange(img_roi, cv::Scalar::all(240), cv::Scalar::all(255), bin);

    // If selected, all the white pixels would be masked by blue stuff, leaving only white digits drawn on top of the
    // mask. Thus, we count and compare white pixels in upper half (where the digits were) and lower half.
    int upper = cv::countNonZero(bin(cv::Rect(bin.cols / 4, 0, bin.cols / 2, bin.rows / 2)));
    int lower = cv::countNonZero(bin(cv::Rect(bin.cols / 4, bin.rows / 2, bin.cols / 2, bin.rows / 2)));
    Log.trace("selected_analyze |", upper, ':', lower);

    return upper > 250 && lower < 2;
}
