#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>

#include "AsstCaller.h"
#include "Config/Miscellaneous/BattleDataConfig.h"
#include "Config/TaskData.h"
#include "MaaUtils/Encoding.h"
#include "MaaUtils/ImageIo.h"
#include "Task/ProcessTask.h"
#include "Task/Roguelike/RoguelikeFormationTaskPlugin.h"

namespace asst
{
class BlackFlowExpeditionFormationTestAccess
{
public:
    using Card = RoguelikeFormationImageAnalyzer::FormationOper;

    static bool known(const std::string& name)
    {
        return RoguelikeFormationTaskPlugin::formation_operator_name_known(name);
    }

    static std::string identity(const std::string& name)
    {
        return RoguelikeFormationTaskPlugin::formation_operator_identity(name);
    }

    static bool consume(
        RoguelikeFormationTaskPlugin& p,
        const cv::Mat& image,
        const std::vector<Card>& cards,
        int page,
        bool training)
    {
        p.cur_page = page;
        return p.consume_formation_page(image, cards, training);
    }

    static const auto& cards(const RoguelikeFormationTaskPlugin& p) { return p.oper_list; }

    static const auto& raw(const RoguelikeFormationTaskPlugin& p) { return p.m_last_detected_oper_names; }

    static bool failed(const RoguelikeFormationTaskPlugin& p) { return p.m_scan_failed; }

    static bool available(const RoguelikeFormationTaskPlugin& p, const Card& c)
    {
        return p.formation_member_available(c);
    }

    static void observe(RoguelikeFormationTaskPlugin& p, const cv::Mat& image, const std::vector<Card>& c)
    {
        p.observe_preparation(image, c);
    }
};
}

int wmain(int argc, wchar_t** argv)
{
    using namespace asst;
    using A = BlackFlowExpeditionFormationTestAccess;
    if (argc != 4) {
        return 2;
    }
    const std::filesystem::path resources(argv[1]), manifest_path(argv[2]), out(argv[3]);
    std::filesystem::create_directories(out);
    if (!AsstSetUserDir(MAA_NS::from_u16(out.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(resources.native()).c_str())) {
        return 3;
    }
    const auto manifest = json::open(manifest_path);
    if (!manifest) {
        return 4;
    }
    int checks = 0, failures = 0;
    const auto check = [&](bool b, const char* text) {
        ++checks;
        failures += !b;
        if (!b) {
            std::cerr << "FAIL " << text << '\n';
        }
    };
    std::vector<cv::Mat> images;
    std::vector<std::vector<A::Card>> raw;
    json::array frames;
    std::set<std::string> raw_union;
    for (const auto& f : manifest->at("frames").as_array()) {
        auto image = MAA_NS::imread(utils::path(f.at("path").as_string()));
        if (image.empty()) {
            return 5;
        }
        RoguelikeFormationImageAnalyzer analyzer(image);
        check(
            analyzer.analyze("BlackFlow@RoguelikeFormationOcr"),
            "actual773 stable analyzer reads each original frame");
        std::vector<std::string> names;
        json::array cards;
        for (const auto& c : analyzer.get_result()) {
            names.push_back(c.name);
            raw_union.insert(c.name);
            cards.emplace_back(
                json::object { { "name", c.name },
                               { "selected", c.selected },
                               { "rect", c.rect },
                               { "identity", A::identity(c.name) } });
        }
        check(names.size() == 6, "six physical cards remain visible; this is not the old missing anchor");
        frames.emplace_back(json::object { { "label", f.at("label") }, { "cards", cards } });
        images.push_back(image);
        raw.push_back(analyzer.get_result());
    }
    check(raw.size() == 7, "six failed preparation originals plus actual terminal");
    check(
        raw_union.size() == 7 && raw_union.contains("司霆惊蛰") && raw_union.contains("司霆惊垫"),
        "actual raw OCR makes the previous seventh-name failure reproducible");
    auto cfg = std::make_shared<RoguelikeConfig>();
    check(cfg->verify_and_load_params(json::object { { "theme", "BlackFlow" }, { "mode", 0 } }), "actual BF config");
    cfg->status().run_id = "controlled_replay_of_frozen20a";
    ProcessTask task({}, nullptr, "FormationIdentityReadOnly");
    const auto collector = task.register_plugin<RoguelikeFormationTaskPlugin>(cfg, nullptr);
    collector->set_task_ptr(&task);
    check(A::consume(*collector, images[0], raw[0], 1, true), "real collector accepts first original six-card page");
    check(A::consume(*collector, images[1], raw[1], 2, true), "raw changed typo page still represents progress");
    check(
        !A::consume(*collector, images[1], raw[1], 3, true) && !A::failed(*collector),
        "same raw page ends normally without inventing new member");
    check(
        std::ranges::find(A::raw(*collector), "司霆惊垫") != A::raw(*collector).end(),
        "raw page signature retains rejected text");
    check(A::cards(*collector).size() == 6, "actual collector has six candidates across the typo page");
    check(!cfg->status().opers.contains("司霆惊垫"), "unrecognized name never enters actual preparation status");
    check(cfg->status().opers.contains("司霆惊蛰"), "correct first-page identity and actual training remain");
    blackflow::FormationRoleProposal requested;
    for (const auto& c : A::cards(*collector)) {
        requested.requested_members.push_back(c.name);
    }
    const auto closure = task.register_plugin<RoguelikeFormationTaskPlugin>(cfg, nullptr);
    closure->set_task_ptr(&task);
    check(A::consume(*closure, images.back(), raw.back(), 1, false), "actual selected terminal enters closure reader");
    std::vector<std::string> actual;
    for (const auto& c : A::cards(*closure)) {
        if (c.selected) {
            actual.push_back(c.name);
        }
    }
    check(
        actual.size() == 6 && blackflow::verify_formation_selected_set(requested, actual),
        "real consumer six candidates close against real six selected cards");
    check(
        std::ranges::all_of(A::cards(*collector), [&](const auto& c) { return A::available(*collector, c); }),
        "all six actual members pass fresh identity and expedition eligibility");
    for (const auto* name :
         { "机械师", "卡达", "古米", "清流", "预备干员-近战", "预备干员-狙击", "预备干员-术师", "司霆惊蛰", "惊蛰" }) {
        check(A::known(name), "actual operator dictionary preserves common, reserve and distinct related names");
    }
    auto mech_ids = BattleData.get_ids(battle::Role::Unknown, "机械师");
    std::erase_if(mech_ids, [](const auto& id) { return !id.starts_with("char_"); });
    check(
        mech_ids.size() == 1 && A::identity("机械师") == mech_ids.front(),
        "nonoperator namesakes do not make Mech ambiguous");
    check(A::identity("司霆惊蛰") != A::identity("惊蛰"), "real similar names retain different exact IDs");
    check(
        A::identity("司霆惊垫").empty() && A::identity("司霆惊蛰X").empty() && A::identity("魂灵之影").empty(),
        "unknown strings and token do not gain operator identity");
    auto ami = BattleData.get_ids(battle::Role::Unknown, "阿米娅");
    std::erase_if(ami, [](const auto& id) { return !id.starts_with("char_"); });
    check(
        ami.size() > 1 && A::identity("阿米娅").empty(),
        "actual multiple char identities stay unresolved for training, not first-hit guessed");
    auto bad = raw[0].front();
    bad.name = "司霆惊垫";
    bad.selected = true;
    check(!A::available(*collector, bad), "exact unknown card is unavailable for selection");
    cfg->status().opers[bad.name] = RoguelikeOper { .elite = 2, .level = 90 };
    A::observe(*collector, images[0], { bad });
    check(!cfg->status().opers.contains(bad.name), "actual observation entry cannot backfill unknown cached identity");
    const auto unknown = task.register_plugin<RoguelikeFormationTaskPlugin>(cfg, nullptr);
    unknown->set_task_ptr(&task);
    check(
        !A::consume(*unknown, images[0], { bad }, 1, true) && A::failed(*unknown),
        "all-unknown page is a failed scan, never empty end success");
    auto mixed = raw.back();
    mixed.push_back(bad);
    const auto strict = task.register_plugin<RoguelikeFormationTaskPlugin>(cfg, nullptr);
    strict->set_task_ptr(&task);
    check(A::consume(*strict, images.back(), mixed, 1, false), "controlled mixed closure retains raw extra evidence");
    std::vector<std::string> extra;
    for (const auto& c : A::cards(*strict)) {
        if (c.selected) {
            extra.push_back(c.name);
        }
    }
    check(
        extra.size() == 7 && !blackflow::verify_formation_selected_set(requested, extra),
        "extra selected Unknown is not erased to wash closure green");
    const auto similar = task.register_plugin<RoguelikeFormationTaskPlugin>(cfg, nullptr);
    similar->set_task_ptr(&task);
    auto one = bad, two = bad;
    one.name = "惊蛰";
    two.name = "司霆惊蛰";
    check(
        A::consume(*similar, images[0], { one }, 1, false) && A::consume(*similar, images[1], { two }, 2, false) &&
            A::cards(*similar).size() == 2,
        "controlled different pages with different valid identities remain two members");
    auto other_cfg = std::make_shared<RoguelikeConfig>();
    check(
        other_cfg->verify_and_load_params(json::object { { "theme", "Phantom" }, { "mode", 0 } }),
        "legacy theme config");
    const auto legacy = task.register_plugin<RoguelikeFormationTaskPlugin>(other_cfg, nullptr);
    legacy->set_task_ptr(&task);
    check(
        A::consume(*legacy, images[0], { bad }, 1, false) && !A::failed(*legacy) && A::cards(*legacy).size() == 1,
        "default other-theme raw-name behavior unchanged; controlled input only");
    for (const auto* name : { "预备干员-术师", "预备干员-狙击", "阿米娅" }) {
        auto card = bad;
        card.name = name;
        check(
            A::known(name) && A::identity(name).empty() && A::available(*collector, card),
            "known ambiguous exact names stay eligible without selecting a guessed char ID");
        A::observe(*collector, images[0], { card });
        check(!cfg->status().opers.contains(name), "original strict training commit rejects ambiguous identity");
    }
    std::vector<PreparationCardAnchor> final_anchors;
    const auto relative = Task.get("BlackFlowPreparationFormationAnchor")->rect_move;
    for (const auto& card : raw.back()) {
        final_anchors.push_back({ card.name, card.rect.move(relative) });
    }
    const auto final_full =
        RoguelikePreparationAnalyzer(images.back()).analyze(final_anchors, PreparationPage::Formation);
    json::array visible;
    for (const auto& card : raw.back()) {
        const auto full = std::ranges::find(final_full, card.name, &PreparationOperatorObservation::name);
        const auto id = A::identity(card.name);
        const bool qualified =
            full != final_full.end() && full->anchor_verified && full->operator_id == id && !id.empty();
        check(qualified, "actual terminal visible member has exact stable anchor and unique identity");
        visible.emplace_back(
            json::object {
                { "name", card.name },
                { "operator_id", id },
                { "elite", qualified && full->elite >= 0 ? json::value(full->elite) : json::value(nullptr) },
                { "level", qualified && full->level > 0 ? json::value(full->level) : json::value(nullptr) } });
    }
    std::ofstream(out / L"current_frame_roster_native.json")
        << json::object { { "frame_path",
                            manifest->at("frames").at(manifest->at("frames").as_array().size() - 1).at("path") },
                          { "visible_members_only", true },
                          { "producer_qualified", failures == 0 },
                          { "device_inputs", 0 },
                          { "operators", visible },
                          { "training_not_authorized_for_resume_import", true } };
    std::ofstream(out / L"formation20a_identity.json")
        << json::object { { "checks", checks },
                          { "failures", failures },
                          { "frames", frames },
                          { "candidate_members", requested.requested_members },
                          { "actual_terminal_selected", actual },
                          { "raw_union_names", std::vector<std::string>(raw_union.begin(), raw_union.end()) },
                          { "controller_inputs", 0 },
                          { "capture_calls", 0 },
                          { "scope",
                            "actual raw analyzer + new real page/training/closure consumers; no UI "
                            "select/click/capture loop executed; related-name and extra-Unknown cases controlled" } };
    std::cout << "FORMATION20A_IDENTITY " << checks << '/' << failures << '\n';
    return failures ? 1 : 0;
}
