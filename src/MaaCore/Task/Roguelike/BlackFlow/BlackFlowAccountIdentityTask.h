#pragma once

#include "Task/AbstractTask.h"
#include <string>

namespace asst::blackflow
{
// One bounded visit to the player's own profile and a positively verified home
// return. This task receives no expected UID or cache and cannot repair OCR.
class BlackFlowAccountIdentityTask final : public AbstractTask
{
public:
    using AbstractTask::AbstractTask;

    [[nodiscard]] const std::string& uid() const noexcept { return m_uid; }

protected:
    bool _run() override;

private:
    bool return_home();
    std::string m_uid;
};
}
