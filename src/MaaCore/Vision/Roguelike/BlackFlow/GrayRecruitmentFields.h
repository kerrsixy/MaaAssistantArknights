#pragma once

#include <optional>

#include "MaaUtils/NoWarningCV.hpp"

namespace asst::blackflow
{
inline bool has_red_recruitment_price_ink(const cv::Mat& image)
{
    if (image.empty() || image.type() != CV_8UC3) {
        return false;
    }
    cv::Mat hsv, low, high, mask;
    cv::cvtColor(image, hsv, cv::COLOR_BGR2HSV);
    cv::inRange(hsv, cv::Scalar(0, 100, 80), cv::Scalar(12, 255, 255), low);
    cv::inRange(hsv, cv::Scalar(170, 100, 80), cv::Scalar(179, 255, 255), high);
    cv::bitwise_or(low, high, mask);
    return cv::countNonZero(mask) >= 8;
}

// Only the single red cost glyph on a disabled recruitment card is supported.
// Multi-digit or edge-touching ink remains unknown rather than guessed.
inline std::optional<cv::Mat> isolated_red_recruitment_price(const cv::Mat& image)
{
    if (image.empty() || image.type() != CV_8UC3 || image.cols != 60 || image.rows != 23) {
        return std::nullopt;
    }
    cv::Mat hsv;
    cv::cvtColor(image, hsv, cv::COLOR_BGR2HSV);
    cv::Mat low, high, mask;
    cv::inRange(hsv, cv::Scalar(0, 100, 80), cv::Scalar(12, 255, 255), low);
    cv::inRange(hsv, cv::Scalar(170, 100, 80), cv::Scalar(179, 255, 255), high);
    cv::bitwise_or(low, high, mask);
    const auto ink = cv::boundingRect(mask);
    if (ink.empty() || ink.x < 2 || ink.y < 1 || ink.br().x > image.cols - 2 || ink.br().y > image.rows - 1 ||
        ink.width < 3 || ink.width > 12 || ink.height < 7 || ink.height > 20) {
        return std::nullopt;
    }
    cv::Mat labels;
    if (cv::connectedComponents(mask, labels, 8) != 2) {
        return std::nullopt;
    }
    return mask;
}
} // namespace asst::blackflow
