#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>

#include "AsstCaller.h"
#include "Config/Roguelike/RoguelikeCopilotConfig.h"
#include "MaaUtils/Encoding.h"
#include "Task/Roguelike/RoguelikeBattleTaskPlugin.h"

namespace asst
{
class RoguelikePreparedPrimaryTestAccess
{
public:
    static bool initialize(RoguelikeBattleTaskPlugin& actor, blackflow::PreparedComponentBatch batch)
    {
        actor.invalidate_prepared_primary();
        TilePack::LevelKey key;
        key.name = "狂热敬虔";
        const auto map = TilePack::find_level(key);
        if (!map) {
            return false;
        }
        actor.m_stage_name = key.name;
        actor.m_map_data = *map;
        auto tiles = TilePack::calc(*map);
        actor.m_normal_tile_info = std::move(tiles.normal_tile_info);
        actor.m_side_tile_info = std::move(tiles.side_tile_info);
        actor.m_homes.clear();
        for (const auto& [loc, tile] : actor.m_normal_tile_info) {
            if (tile.key == TilePack::TileKey::Home) {
                actor.m_homes.emplace_back(battle::roguelike::ReplacementHome { loc, battle::DeployDirection::None });
            }
        }
        actor.m_active_prepared_primary = std::move(batch);
        actor.m_oper_elite.clear();
        for (const auto& [name, oper] : actor.m_config->status().opers) {
            actor.m_oper_elite[name] = oper.elite;
        }
        return !actor.m_normal_tile_info.empty() && !actor.m_side_tile_info.empty() && !actor.m_homes.empty();
    }

    static bool bind(RoguelikeBattleTaskPlugin& actor, bool resuming = false)
    {
        return actor.bind_prepared_skill_to_battle_stage(resuming);
    }

    static bool hard(
        RoguelikeBattleTaskPlugin& actor,
        const battle::DeploymentOper& oper,
        const battle::roguelike::DeployInfoWithRank& plan)
    {
        return actor.deployment_hard_requirements_met(oper, plan);
    }

    static bool preview_still_unknown(const RoguelikeBattleTaskPlugin& actor)
    {
        return actor.m_active_prepared_primary && !actor.m_active_prepared_primary->stage &&
               actor.m_active_prepared_primary->primary_role_candidates.empty();
    }

    static void stage(RoguelikeBattleTaskPlugin& actor, std::string name) { actor.m_stage_name = std::move(name); }

    static void no_homes(RoguelikeBattleTaskPlugin& actor) { actor.m_homes.clear(); }

    static void invalidate(RoguelikeBattleTaskPlugin& actor) { actor.invalidate_prepared_primary(); }

    static void clear(RoguelikeBattleTaskPlugin& actor) { actor.clear(); }

    static void wrong_preview(RoguelikeBattleTaskPlugin& actor)
    {
        blackflow::PreparationStageContext stage;
        stage.client = "Bilibili";
        stage.uid = "controlled-not-real-account";
        stage.run_id = "archived18m-normalized";
        stage.stage_name = "光荣远征";
        actor.m_active_prepared_primary->stage = std::move(stage);
    }
};
}

int wmain(int argc, wchar_t** argv)
{
    using namespace asst;
    using A = RoguelikePreparedPrimaryTestAccess;
    if (argc != 4) {
        return 2;
    }
    const std::filesystem::path resources(argv[1]), fixture(argv[2]), output(argv[3]);
    std::filesystem::create_directories(output);
    if (!AsstSetUserDir(MAA_NS::from_u16(output.native()).c_str()) ||
        !AsstLoadResource(MAA_NS::from_u16(resources.native()).c_str())) {
        return 3;
    }
    const auto raw = json::open(fixture);
    if (!raw) {
        return 4;
    }
    int checks = 0, failures = 0;
    const auto check = [&](bool ok, const char* label) {
        ++checks;
        failures += !ok;
        if (!ok) {
            std::cerr << "FAIL " << label << '\n';
        }
    };
    auto cfg = std::make_shared<RoguelikeConfig>();
    check(cfg->verify_and_load_params(json::object { { "theme", "BlackFlow" }, { "mode", 0 } }), "configuration");
    cfg->bind_account("Bilibili", "controlled-not-real-account");
    cfg->status().run_id = "archived18m-normalized";
    blackflow::PreparedComponentBatch batch;
    batch.client = cfg->account_client();
    batch.uid = cfg->account_uid();
    batch.run_id = cfg->status().run_id;
    for (const auto& row : raw->at("actual_prepared_entries").as_array()) {
        RoguelikeOper oper;
        oper.elite = row.at("elite").as_integer();
        oper.level = row.at("level").as_integer();
        oper.preparation.operator_id = row.at("operator_id").as_string();
        oper.preparation.selected_skill = row.at("selected_skill").as_integer();
        oper.preparation.training_sequence = row.at("training_sequence").as_integer();
        oper.preparation.selection_sequence = row.at("selection_sequence").as_integer();
        for (int k = 0; k < 3; ++k) {
            oper.preparation.displayed_skill_levels[k] = row.at("displayed_levels").at(k).as_integer();
        }
        const auto name = row.at("name").as_string();
        cfg->status().opers.emplace(name, oper);
        batch.entries.push_back({ .name = name, .observed = oper });
    }
    check(batch.entries.size() == 5, "actual source batch has five prepared members, no invented Leizi skill");
    const auto before = cfg->status().opers.at("凯尔希·思衡托");
    check(
        before.elite == 2 && before.level == 90 && before.preparation.selected_skill == 2 &&
            before.preparation.displayed_skill_levels[1] == 10 && before.preparation.training_sequence == 2 &&
            before.preparation.selection_sequence == 2,
        "archived Thinking actual E2 S2rank10 seq2");
    RoguelikeBattleTaskPlugin actor({}, nullptr, "Roguelike", cfg, nullptr);
    check(A::initialize(actor, batch), "actual TilePack geometry and home");
    const auto data = RoguelikeCopilot.get_stage_data("狂热敬虔");
    check(data.has_value(), "actual parser stage");
    if (!data) {
        return 5;
    }
    std::optional<battle::roguelike::DeployInfoWithRank> support;
    for (const auto& [group, plans] : data->deploy_plan) {
        for (const auto& plan : plans) {
            if (plan.location == Point { 8, 3 } && plan.required_selected_skill == 2 &&
                std::ranges::find(plan.operator_names, "凯尔希·思衡托") != plan.operator_names.end()) {
                support = plan;
            }
        }
    }
    check(support.has_value(), "actual resource conditional support slot");
    if (!support) {
        return 6;
    }
    const battle::DeploymentOper oper { .role = battle::Role::Medic,
                                        .cost = 19,
                                        .available = true,
                                        .name = "凯尔希·思衡托" };
    check(!A::hard(actor, oper, *support), "null preview without actual battle lease rejects");
    check(A::bind(actor), "same run complete batch binds after real geometry");
    check(A::hard(actor, oper, *support), "actual required skill and native range admit support");
    check(A::preview_still_unknown(actor), "never fabricate preview or formation primary candidates");

    A::stage(actor, "光荣远征");
    check(!A::hard(actor, oper, *support), "lease does not cross stage");
    A::stage(actor, "狂热敬虔");
    cfg->status().run_id = "different-run";
    check(!A::hard(actor, oper, *support), "lease does not cross run");
    cfg->status().run_id = batch.run_id;
    cfg->bind_account("Bilibili", "different-account");
    check(!A::hard(actor, oper, *support), "lease does not cross account");
    cfg->bind_account("Bilibili", batch.uid);
    cfg->status().opers.at(oper.name).preparation.selected_skill = 1;
    check(!A::hard(actor, oper, *support), "changed selected skill rejects");
    cfg->status().opers.at(oper.name) = before;
    ++cfg->status().opers.at(oper.name).preparation.selection_sequence;
    check(!A::hard(actor, oper, *support), "changed selection sequence rejects");
    cfg->status().opers.at(oper.name) = before;
    ++cfg->status().opers.at(oper.name).preparation.training_sequence;
    check(!A::hard(actor, oper, *support), "changed training sequence rejects");
    cfg->status().opers.at(oper.name) = before;
    check(!A::bind(actor, true) && !A::hard(actor, oper, *support), "in-battle resume cannot bind preparation");
    check(A::initialize(actor, batch), "reset fixture");
    A::no_homes(actor);
    check(!A::bind(actor), "missing geometry home cannot bind");
    check(A::initialize(actor, batch), "restore actual geometry");
    A::wrong_preview(actor);
    check(!A::bind(actor) && !A::hard(actor, oper, *support), "known wrong preview cannot fall back to local lease");
    check(A::initialize(actor, batch) && A::bind(actor), "restore valid local lease");
    A::invalidate(actor);
    check(!A::hard(actor, oper, *support), "invalidate drops batch and local lease");
    check(A::initialize(actor, batch) && A::bind(actor), "restore before real clear");
    A::clear(actor);
    check(!A::hard(actor, oper, *support), "actual battle clear drops local lease");

    std::ofstream(output / L"results.json") << json::object {
        { "checks", checks },
        { "failures", failures },
        { "connected_devices", 0 },
        { "gameplay_inputs", 0 },
        { "actual_calc_stage_info_Controller_path_executed", false },
        { "source_fixture",
          "archived18m preparation observations normalized identity; actual five entries and exact numerical fields" },
        { "scope", "real private binder plus real deployment_hard_requirements and native ranges, no dispatch" }
    };
    std::cout << "PREPARED_SKILL_BATTLE_LEASE checks=" << checks << " failures=" << failures << " inputs=0\n";
    return failures == 0 ? 0 : 1;
}
