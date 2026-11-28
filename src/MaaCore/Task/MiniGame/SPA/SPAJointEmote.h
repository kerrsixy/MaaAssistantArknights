#pragma once

#include "MaaUtils/NoWarningCV.hpp"
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cstdlib>
#include <optional>

namespace asst::spa
{
enum class JointEmote
{
    Neutral,
    SmallLeak,
    LargeLeak,
    ThankTeammate,
};

class JointEmoteBudget
{
public:
    explicit JointEmoteBudget(int limit = 3, int sent = 0) :
        m_limit(std::clamp(limit, 1, 20)),
        m_sent(std::clamp(sent, 0, m_limit))
    {
    }

    bool can_attempt(int round, JointEmote emote) const
    {
        return m_sent < m_limit && last_attempt(emote) != round &&
               (emote != JointEmote::Neutral || m_limit - m_sent > 1);
    }

    void note_attempt(int round, JointEmote emote)
    {
        (emote == JointEmote::ThankTeammate ? m_last_thanks_attempt : m_last_wave_attempt) = round;
    }

    void note_sent() { ++m_sent; }

    int sent() const { return m_sent; }

private:
    int last_attempt(JointEmote emote) const
    {
        return emote == JointEmote::ThankTeammate ? m_last_thanks_attempt : m_last_wave_attempt;
    }

    int m_limit;
    int m_sent;
    int m_last_wave_attempt = -1;
    int m_last_thanks_attempt = -1;
};

inline std::optional<JointEmote> joint_wave_emote(bool local_finished, std::optional<int> leaks, int round)
{
    if (!local_finished) {
        return std::nullopt;
    }
    if (leaks && *leaks > 0) {
        return *leaks > 5 ? JointEmote::LargeLeak : JointEmote::SmallLeak;
    }
    return round == 1 ? std::optional(JointEmote::Neutral) : std::nullopt;
}

struct JointEmotePage
{
    int index;
    int count;
    bool operator==(const JointEmotePage&) const = default;
};

inline std::optional<JointEmotePage> joint_emote_page(const cv::Mat& before, const cv::Mat& panel)
{
    const cv::Rect menu(16, 438, 292, 195);
    if (before.size() != cv::Size(1280, 720) || panel.size() != before.size() || before.type() != CV_8UC3 ||
        panel.type() != CV_8UC3) {
        return std::nullopt;
    }
    cv::Mat changed, gray, mask;
    cv::absdiff(before(menu), panel(menu), changed);
    cv::cvtColor(panel(menu), gray, cv::COLOR_BGR2GRAY);
    if (cv::mean(changed)[0] < 15 || cv::mean(gray)[0] > 100) {
        return std::nullopt;
    }

    // The carousel only shows owned pages. The markers share a baseline,
    // and the active white bar is wider than the inactive dots.
    const cv::Mat indicators = gray(cv::Rect(117, 183, 55, 11));
    cv::inRange(indicators, cv::Scalar(70), cv::Scalar(255), mask);
    cv::Mat labels, stats, centroids;
    const int page_count = cv::connectedComponentsWithStats(mask, labels, stats, centroids) - 1;
    if (page_count < 2 || page_count > 6) {
        return std::nullopt;
    }
    std::optional<int> active_x;
    int baseline = -1;
    for (int i = 1; i <= page_count; ++i) {
        const auto* item = stats.ptr<int>(i);
        const int x = item[cv::CC_STAT_LEFT], y = item[cv::CC_STAT_TOP];
        const int width = item[cv::CC_STAT_WIDTH], height = item[cv::CC_STAT_HEIGHT];
        if ((baseline >= 0 && std::abs(y - baseline) > 1) || height < 3 || height > 6 || width < 3 || width > 12) {
            return std::nullopt;
        }
        baseline = y;
        if (width >= 8) {
            cv::Mat bright;
            cv::inRange(indicators(cv::Rect(x, y, width, height)), cv::Scalar(205), cv::Scalar(255), bright);
            if (active_x || cv::countNonZero(bright) < width * 2) {
                return std::nullopt;
            }
            active_x = x;
        }
    }
    if (!active_x) {
        return std::nullopt;
    }
    int page = 1;
    for (int i = 1; i <= page_count; ++i) {
        page += stats.at<int>(i, cv::CC_STAT_LEFT) < *active_x;
    }
    return JointEmotePage { page, page_count };
}

inline cv::Mat joint_settlement_like_icon(const cv::Mat& frame, int player_column)
{
    if (frame.size() != cv::Size(1280, 720) || frame.type() != CV_8UC3 || player_column < 0 || player_column > 3) {
        return {};
    }
    const cv::Point button { 244 + player_column * 295, 561 };
    cv::Mat hsv, orange;
    cv::cvtColor(frame(cv::Rect(button.x - 34, button.y - 16, 68, 32)), hsv, cv::COLOR_BGR2HSV);
    cv::inRange(hsv, cv::Scalar(3, 90, 120), cv::Scalar(22, 255, 255), orange);
    return orange;
}

inline std::optional<cv::Point> joint_settlement_like_button(const cv::Mat& frame, int player_column, int own_column)
{
    if (own_column < 0 || own_column > 3 || player_column == own_column) {
        return std::nullopt;
    }
    const auto outline = joint_settlement_like_icon(frame, player_column);
    if (outline.empty()) {
        return std::nullopt;
    }
    const int core = cv::countNonZero(outline(cv::Rect(21, 4, 26, 24)));
    const int border = cv::countNonZero(outline) - core;
    const cv::Point button { 244 + player_column * 295, 561 };
    return core >= 105 && core <= 220 && border >= 80 && border <= 250 ? std::optional(button) : std::nullopt;
}

inline bool joint_settlement_like_confirmed(const cv::Mat& frame, int player_column)
{
    const auto icon = joint_settlement_like_icon(frame, player_column);
    // The middle of the thumb becomes filled after the game accepts the like.
    return !icon.empty() && cv::countNonZero(icon(cv::Rect(29, 15, 12, 8))) >= 84;
}

inline std::optional<int> joint_context_emote_page(int page_count)
{
    if (page_count == 2 || page_count == 6) {
        return page_count == 2 ? 1 : 2;
    }
    return std::nullopt;
}

inline std::optional<cv::Point> joint_emote_button(JointEmotePage page, JointEmote emote)
{
    // With only the two free pages, the leak/praise sheets are at indices
    // 1/2. In the full catalogue they are indices 2/3. A partial purchase
    // changes indices without identifying the contents of an individual page.
    const auto context_page = joint_context_emote_page(page.count);
    if (!context_page || page.index < 1 || page.index > page.count) {
        return std::nullopt;
    }
    if (emote != JointEmote::Neutral && page.index != *context_page) {
        return std::nullopt;
    }
    switch (emote) {
    case JointEmote::SmallLeak:
        return cv::Point(254, 480);
    case JointEmote::LargeLeak:
        return cv::Point(162, 480);
    case JointEmote::ThankTeammate:
        return cv::Point(70, 574);
    case JointEmote::Neutral:
        // Use the third sticker on the praise page, outside the two contextual slots.
        return cv::Point(page.index == *context_page + 1 ? 254 : 70, 480);
    }
    return std::nullopt;
}
}

