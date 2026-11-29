#pragma once

#include "Controller/ControllerAPI.h"
#include <vector>

namespace asst::test
{
// Only records consumer coordinates. It cannot connect to or operate a device.
class RecordingController final : public ControllerAPI
{
public:
    bool connect(const std::string&, const std::string&, const std::string&) override { return false; }

    bool inited() const noexcept override { return true; }

    const std::string& get_uuid() const override { return m_id; }

    size_t get_pipe_data_size() const noexcept override { return 0; }

    size_t get_version() const noexcept override { return 0; }

    bool screencap(cv::Mat&, bool = false) override { return false; }

    bool start_game(const std::string&) override { return false; }

    bool stop_game(const std::string&) override { return false; }

    bool click(const Point& point) override
    {
        clicks.push_back(point);
        return true;
    }

    bool input(const std::string&) override { return false; }

    bool swipe(const Point&, const Point&, int, SwipeExtraDirection, double, double, bool) override { return false; }

    bool inject_input_event(const InputEvent&) override { return false; }

    bool press_esc() override { return false; }

    ControlFeat::Feat support_features() const noexcept override { return {}; }

    std::pair<int, int> get_screen_res() const noexcept override { return { 1280, 720 }; }

    std::vector<Point> clicks;

private:
    std::string m_id = "offline-coordinate-recorder";
};
}
