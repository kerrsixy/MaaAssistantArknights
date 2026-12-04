#include "BlackFlowExpeditionSelector.h"

#include <algorithm>

#include "Config/TaskData.h"
#include "Vision/OCRer.h"
#include "Vision/RegionOCRer.h"

asst::blackflow::ExpeditionSelectorObservation asst::blackflow::observe_expedition_selector(
    const cv::Mat& image,
    const std::vector<std::string>& current_run_members)
{
    ExpeditionSelectorObservation observation;
    if (image.empty()) {
        return observation;
    }
    const auto content = Task.get("BlackFlowExpeditionContent");
    if (!content || content->roi.width <= 0 || content->roi.height <= 0 ||
        !Rect(0, 0, image.cols, image.rows).include(content->roi)) {
        return observation;
    }
    OCRer reader(image, content->roi);
    const auto texts = reader.analyze();
    if (!texts) {
        return observation;
    }
    const auto unique_text = [&](const std::string& task_name, double minimum) -> std::optional<OCRer::Result> {
        const auto task = Task.get<OcrTaskInfo>(task_name);
        if (!task || task->text.empty()) {
            return std::nullopt;
        }
        std::optional<OCRer::Result> found;
        for (const auto& text : *texts) {
            if (text.score < minimum || !task->roi.include(text.rect) ||
                !std::ranges::any_of(
                    task->text,
                    [&](const auto& label) { return text.text.find(label) != std::string::npos; })) {
                continue;
            }
            if (found) {
                return std::nullopt;
            }
            found = text;
        }
        return found;
    };
    observation.departure_verified = unique_text("BlackFlowExpeditionDepartureTitle", 0.90).has_value() &&
                                     unique_text("BlackFlowExpeditionDepartureReceipt", 0.95).has_value();
    const bool available = unique_text("BlackFlowExpeditionAvailable", 0.95).has_value();
    const auto back = unique_text("BlackFlowExpeditionBack", 0.95);
    bool list_verified = unique_text("BlackFlowExpeditionList", 0.95).has_value();
    if (available && back && !list_verified) {
        // Re-read the fixed label without the moving decorations beside it.
        OCRer list_label(image);
        list_label.set_task_info("BlackFlowExpeditionListText");
        if (const auto label = list_label.analyze(); label && label->size() == 1) {
            list_verified = label->front().score >= 0.95 && label->front().text == "干员列表";
        }
    }
    const bool member_markers = available && list_verified;
    bool title_verified = unique_text("BlackFlowExpeditionTitle", 0.90).has_value();
    if (member_markers && !title_verified) {
        // The decorative infinity is merged into the unselected heading by
        // text detection. Read only its real four-character title on this frame.
        RegionOCRer title(image);
        title.set_task_info("BlackFlowExpeditionTitleText");
        if (const auto text = title.analyze()) {
            title_verified = text->score >= 0.95 && text->text.find("先行一步") != std::string::npos;
        }
    }
    observation.selector_verified = member_markers && title_verified;
    if (!observation.selector_verified) {
        return observation;
    }
    if (back) {
        observation.back = back->rect;
    }
    const auto sentence = unique_text("BlackFlowExpeditionSelected", 0.95);
    if (sentence) {
        const std::string prefix = "干员";
        const std::string suffix = "将会在本区域探索结束后归来";
        const auto end = sentence->text.find(suffix);
        if (sentence->text.starts_with(prefix) && end != std::string::npos && end > prefix.size()) {
            const auto name = sentence->text.substr(prefix.size(), end - prefix.size());
            if (std::ranges::count(current_run_members, name) == 1) {
                observation.selected_name = name;
            }
        }
    }
    if (observation.selected_name) {
        if (const auto confirm = unique_text("BlackFlowExpeditionConfirm", 0.95)) {
            observation.confirm = confirm->rect;
        }
    }
    const auto grid = Task.get("BlackFlowExpeditionPortraitGrid");
    if (!grid || grid->special_params.size() != 8) {
        return observation;
    }
    const auto& parameters = grid->special_params;
    const Rect first(parameters[0], parameters[1], parameters[2], parameters[3]);
    const int columns = parameters[4], rows = parameters[5], x_stride = parameters[6], y_stride = parameters[7];
    if (first.width <= 0 || first.height <= 0 || columns < 1 || columns > 8 || rows < 1 || rows > 4 ||
        x_stride < first.width || y_stride < first.height ||
        current_run_members.size() > static_cast<std::size_t>(columns * rows)) {
        return observation;
    }
    for (std::size_t index = 0; index < current_run_members.size(); ++index) {
        const auto site = first.move(
            { static_cast<int>(index) % columns * x_stride,
              static_cast<int>(index) / columns * y_stride,
              first.width,
              first.height });
        if (site.x < 0 || site.y < 0 || site.x + site.width > image.cols || site.y + site.height > image.rows) {
            observation.portrait_sites.clear();
            return observation;
        }
        observation.portrait_sites.emplace_back(site);
    }
    return observation;
}
