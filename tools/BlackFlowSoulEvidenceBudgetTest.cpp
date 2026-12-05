#include "Task/Roguelike/BlackFlow/BlackFlowSoulEvidenceBuffer.h"

#include <iostream>
#include <string>

int main()
{
    using namespace asst::blackflow;
    BlackFlowSoulEvidenceBuffer battle;
    std::size_t repeated_frames = 0;
    for (int i = 0; i < 200; ++i) {
        repeated_frames += battle.reserve_diagnostic_frame("normal_policy_rejected");
    }
    std::size_t other_frames = 0;
    for (int i = 0; i < 20; ++i) {
        other_frames += battle.reserve_diagnostic_frame("other_reason_" + std::to_string(i));
    }

    const cv::Mat frame(12, 12, CV_8UC3, cv::Scalar(0, 0, 0));
    SoulEvidenceRecord action;
    action.kind = SoulEvidenceKind::Action;
    action.png_path = "action.png";
    const bool action_queued = battle.try_push(action, frame);
    const auto flushed = battle.flush([](const SoulEvidenceRecord& record) {
        return record.kind == SoulEvidenceKind::Action && !record.frame.empty() &&
               record.png_path == std::filesystem::path("action.png");
    });
    const bool remains_bounded = !battle.reserve_diagnostic_frame("another_flush");
    BlackFlowSoulEvidenceBuffer next_battle;
    const bool next_battle_available = next_battle.reserve_diagnostic_frame("normal_policy_rejected");
    const bool passed = repeated_frames == BlackFlowSoulEvidenceBuffer::MaxDiagnosticFramesPerReason &&
                        repeated_frames + other_frames == BlackFlowSoulEvidenceBuffer::MaxDiagnosticFrames &&
                        action_queued && flushed.delivered == 1 && flushed.dropped == 0 && remains_bounded &&
                        next_battle_available;
    std::cout << "SOUL_EVIDENCE_BUDGET passed=" << passed << " repeated_frames=" << repeated_frames
              << " total_diagnostic_frames=" << repeated_frames + other_frames << " action_frames=" << flushed.delivered
              << " inputs=0\n";
    return passed ? 0 : 1;
}
