#include "AsstCaller.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Task/Roguelike/BlackFlow/BlackFlowMapObservationSource.h"
#include "Task/Roguelike/BlackFlow/BlackFlowModel.h"

#include <algorithm>
#include <filesystem>
#include <iostream>

int wmain(int argc, wchar_t** argv)
{
    using namespace asst::blackflow;
    constexpr int floor = 4;
    const auto source_id = *make_stable_node_id(floor, { 0, 0 });
    const auto entry_id = *make_stable_node_id(floor, { 0, 1 });
    const auto forecast_id = *make_stable_node_id(floor, { 1, 0 });
    const auto exit_id = *make_stable_node_id(floor, { 1, 1 });
    MapSnapshot map;
    map.upsert_node({ .id = source_id, .floor = floor, .position = { 0, 0 }, .type = NodeType::Shop });
    map.upsert_node({ .id = entry_id, .floor = floor, .position = { 0, 1 }, .type = NodeType::Door });
    map.upsert_node({ .id = forecast_id, .floor = floor, .position = { 1, 0 }, .type = NodeType::Door });
    map.upsert_node({ .id = exit_id, .floor = floor, .position = { 1, 1 }, .type = NodeType::Door });
    ViewportObservation viewport;
    viewport.replace({ { entry_id, { 100, 100, 10, 10 }, std::nullopt, 1.0, 0.0 } }, map.revision, 43);
    MoveCandidate move;
    move.source = source_id;
    move.target = entry_id;
    move.landing = forecast_id;
    move.predicted_action_point_cost = 2;
    MovePreview preview;
    preview.reachability = PreviewReachability::Reachable;
    preview.exact_action_point_cost = 2;
    preview.displayed_type = NodeType::Door;
    preview.identity_revealed = true;
    preview.identity_same_frame = true;
    preview.identity_source_node = source_id;
    preview.identity_target_node = entry_id;

    int failed = 0;
    const auto check = [&](bool passed, const char* name) {
        std::cout << "DOOR_LANDING " << (passed ? "PASS " : "FAIL ") << name << '\n';
        failed += !passed;
    };
    const auto commit = [&](const MovePreview& value) {
        auto transaction = MoveTransaction::propose(move, map, viewport);
        if (!transaction || !transaction->record_preview(value) || !transaction->commit(map.revision, 43)) {
            return std::optional<MoveTransaction> {};
        }
        return transaction;
    };
    const MoveObservation actual { exit_id, floor, 3, NodeProgress::Completed, NodeType::Door, map.revision, 44 };
    auto transaction = commit(preview);
    RunState state { .floor = floor, .current_node = source_id };
    state.resources.action_points = 5;
    check(
        transaction && transaction->observe(actual) && transaction->apply(state) && state.current_node == exit_id &&
            state.floor == floor && state.resources.action_points == 3,
        "fresh alternate exit applies the observed landing");

    const auto rejects = [&](const MovePreview& before, const MoveObservation& after) {
        auto candidate = commit(before);
        return candidate && !candidate->observe(after) && candidate->stage() == MoveTransactionStage::Committed;
    };
    auto wrong = actual;
    wrong.current_node = entry_id;
    check(rejects(preview, wrong), "entry tile cannot masquerade as exit");
    wrong.current_node = source_id;
    check(rejects(preview, wrong), "origin cannot masquerade as exit");
    wrong = actual;
    wrong.viewport_revision = 43;
    check(rejects(preview, wrong), "stale observation leaves move pending");
    wrong = actual;
    wrong.floor = floor + 1;
    check(rejects(preview, wrong), "a same-floor door does not advance the floor");
    wrong = actual;
    wrong.landed_type = NodeType::Empty;
    check(rejects(preview, wrong), "an empty tile cannot masquerade as exit");
    auto unbound = preview;
    unbound.identity_target_node = exit_id;
    check(rejects(unbound, actual), "preview from a different target leaves move pending");
    unbound = preview;
    unbound.identity_same_frame = false;
    check(rejects(unbound, actual), "unbound identity cannot authorize a corrected landing");
    unbound = preview;
    unbound.displayed_type = NodeType::Shop;
    check(rejects(unbound, actual), "ordinary moves keep their original landing requirement");
    wrong = actual;
    wrong.current_node = forecast_id;
    transaction = commit(unbound);
    check(transaction && transaction->observe(wrong), "the original predicted landing still works");

    if (argc == 4) {
        const std::filesystem::path root(argv[1]), frame(argv[2]), out(argv[3]);
        const bool loaded = AsstSetUserDir(MAA_NS::from_u16(out.native()).c_str()) &&
                            AsstLoadResource(MAA_NS::from_u16(root.native()).c_str());
        auto image = MAA_NS::imread(frame);
        const cv::Rect exposed_door(578, 451, 40, 44);
        if ((exposed_door & cv::Rect(0, 0, image.cols, image.rows)) != exposed_door) {
            return 3;
        }
        const auto read_current = [&](bool expect_door, const char* message) {
            BlackFlowMapObservationSource recognizer;
            BlackFlowObservationRequest request;
            request.floor = floor;
            request.run_revision = 1;
            request.verified_difficulty = 10;
            BlackFlowMapObservation observation;
            FactStore facts;
            std::string error;
            const bool recognized = loaded && !image.empty() && recognizer.prepare(&error) &&
                                    recognizer.recognize(image, request, observation, facts, &error);
            const auto marker = std::ranges::find(
                observation.nodes,
                observation.current_marker_temporary_id,
                &PerceptionNodeObservation::temporary_id);
            check(
                recognized && observation.current_marker_score > 0 && marker != observation.nodes.end() &&
                    marker->exists && (marker->type == "door") == expect_door,
                message);
        };
        read_current(true, "real post-transfer frame identifies the exit and current marker");
        image(exposed_door).setTo(cv::Scalar::all(0));
        read_current(false, "an intact marker and a distant door cannot replace the missing local glyph");
    }
    else if (argc != 1) {
        return 2;
    }
    return failed != 0;
}
