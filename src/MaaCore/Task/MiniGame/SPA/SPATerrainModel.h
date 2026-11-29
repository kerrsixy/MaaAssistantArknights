#pragma once

#include "SPABoardData.h"
#include "SPADeploymentReview.h"
#include <algorithm>
#include <array>
#include <optional>
#include <queue>

namespace asst::spa
{
// Keep columns increasing to the right in both player views. Ranges,
// routes and swipe directions can then share the same coordinate convention.
template <size_t Size>
constexpr auto mirrored_terrain_storage(const std::array<BoardTerrain, Size>& catalogue)
{
    struct Storage
    {
        std::array<char, 10> id {};
        std::array<std::array<char, 11>, 5> rows {};
    };

    std::array<Storage, Size> result {};
    for (size_t board = 0; board < Size; ++board) {
        const auto& source = catalogue[board];
        std::ranges::copy(source.id, result[board].id.begin());
        std::ranges::copy(std::string_view("-mirror"), result[board].id.begin() + 3);
        for (size_t row = 0; row < source.rows.size(); ++row) {
            std::ranges::reverse_copy(source.rows[row], result[board].rows[row].begin());
        }
    }
    return result;
}

template <typename Storage, size_t Size>
constexpr auto terrain_views(const std::array<Storage, Size>& storage)
{
    std::array<BoardTerrain, Size> result {};
    for (size_t board = 0; board < Size; ++board) {
        result[board].id = { storage[board].id.data(), storage[board].id.size() };
        for (size_t row = 0; row < result[board].rows.size(); ++row) {
            result[board].rows[row] = { storage[board].rows[row].data(), storage[board].rows[row].size() };
        }
    }
    return result;
}

inline constexpr auto MirroredBoardStorage = mirrored_terrain_storage(BoardTerrains);
inline constexpr auto MirroredBossBoardStorage = mirrored_terrain_storage(BossBoardTerrains);
inline constexpr auto MirroredBoardTerrains = terrain_views(MirroredBoardStorage);
inline constexpr auto MirroredBossBoardTerrains = terrain_views(MirroredBossBoardStorage);

inline const auto& terrain_catalogue(bool boss, bool mirrored)
{
    if (mirrored) {
        return boss ? MirroredBossBoardTerrains : MirroredBoardTerrains;
    }
    return boss ? BossBoardTerrains : BoardTerrains;
}

struct TerrainLayoutModel
{
    std::vector<BoardCell> buildable;
    std::vector<BoardCell> ground_route;
    std::vector<DeploymentLane> lanes;
};

inline bool terrain_has_blocking_device_below(std::string_view map_id, BoardCell cell, bool boss_phase)
{
    const auto [col, row] = cell;
    if (col < 0 || col > 10 || row < 0 || row >= 4) {
        return false;
    }
    const auto& catalogue = terrain_catalogue(boss_phase, map_id.ends_with("-mirror"));
    const auto board =
        std::find_if(catalogue.begin(), catalogue.end(), [&](const auto& item) { return item.id == map_id; });
    return board != catalogue.end() && board->rows[row + 1][col] == 'X';
}

inline bool terrain_allows_deployment(const std::string& id, BoardCell cell, bool melee, bool boss_phase = false)
{
    if (cell.first < 0 || cell.first > 10 || cell.second < 0 || cell.second > 4) {
        return false;
    }
    const auto& catalogue = terrain_catalogue(boss_phase, id.ends_with("-mirror"));
    const auto board = std::find_if(catalogue.begin(), catalogue.end(), [&](const auto& row) { return row.id == id; });
    if (board == catalogue.end()) {
        return false;
    }
    const char tile = board->rows[cell.second][cell.first];
    return tile == 'G' || tile == 'F' || tile == 'M' || (!melee && tile == 'R');
}

// Current sequence opening schedule supplied by the player: rounds 1-3
// activate only lower entries. Preserve full geometry for future junction
// planning; an unknown round must not silently suppress an enemy entry.
inline std::vector<DeploymentLane> active_preparation_lanes(const TerrainLayoutModel& model, int round)
{
    if (round < 1 || round > 3 || model.lanes.empty()) {
        return model.lanes;
    }
    int lower_row = -1;
    for (const auto& lane : model.lanes) {
        if (lane.path.empty()) {
            return model.lanes;
        }
        lower_row = std::max(lower_row, lane.path.front().second);
    }
    std::vector<DeploymentLane> result;
    for (const auto& lane : model.lanes) {
        if (lane.path.front().second == lower_row) {
            result.push_back(lane);
        }
    }
    return result;
}

// Current-season terrain predicts routes; it does not observe an enemy's
// individual path or validate a screen target. Held-input validation remains
// responsible for the actual map identity, green tile and occupied target.
inline std::optional<TerrainLayoutModel> terrain_layout_model(const std::string& id, bool boss_phase = false)
{
    const auto& catalogue = terrain_catalogue(boss_phase, id.ends_with("-mirror"));
    const auto terrain =
        std::find_if(catalogue.begin(), catalogue.end(), [&](const auto& item) { return item.id == id; });
    if (terrain == catalogue.end()) {
        return std::nullopt;
    }
    const auto walkable = [&](int index) {
        const char tile = terrain->rows[index / 11][index % 11];
        return tile == 'G' || tile == 'M' || tile == '.' || tile == 'S' || tile == 'E';
    };
    int home = -1;
    std::vector<int> spawns;
    for (int index = 0; index < 55; ++index) {
        const char tile = terrain->rows[index / 11][index % 11];
        if (tile == 'E') {
            home = index;
        }
        if (tile == 'S') {
            spawns.push_back(index);
        }
    }
    if (boss_phase && spawns.empty()) {
        // Until the actual preview ingress is available, preserve normal
        // ingress anchors as a conservative route prediction. Buildability
        // below always comes from the separately anchored boss field.
        const auto& normal_catalogue = terrain_catalogue(false, id.ends_with("-mirror"));
        const auto normal = std::find_if(normal_catalogue.begin(), normal_catalogue.end(), [&](const auto& row) {
            return row.id == id;
        });
        if (normal != normal_catalogue.end()) {
            for (int index = 0; index < 55; ++index) {
                if (normal->rows[index / 11][index % 11] == 'S') {
                    spawns.push_back(index);
                }
            }
        }
    }
    if (home < 0 || spawns.empty()) {
        return std::nullopt;
    }
    const auto neighbors = [](int index) {
        std::vector<int> result;
        for (const auto& [dx, dy] : std::array<BoardCell, 4> { { { -1, 0 }, { 0, -1 }, { 0, 1 }, { 1, 0 } } }) {
            const int col = index % 11 + dx, row = index / 11 + dy;
            if (col >= 0 && col < 11 && row >= 0 && row < 5) {
                result.push_back(row * 11 + col);
            }
        }
        return result;
    };
    const auto distances = [&](int start) {
        std::array<int, 55> result;
        result.fill(1000);
        std::queue<int> pending;
        pending.push(start);
        result[start] = 0;
        while (!pending.empty()) {
            const int index = pending.front();
            pending.pop();
            for (const int next : neighbors(index)) {
                if (walkable(next) && result[next] > result[index] + 1) {
                    result[next] = result[index] + 1;
                    pending.push(next);
                }
            }
        }
        return result;
    };
    const auto from_home = distances(home);
    std::array<bool, 55> on_route {};
    TerrainLayoutModel result;
    for (const int spawn : spawns) {
        if (from_home[spawn] >= 1000) {
            return std::nullopt;
        }
        const auto from_spawn = distances(spawn);
        for (int index = 0; index < 55; ++index) {
            on_route[index] = on_route[index] || from_home[index] + from_spawn[index] == from_home[spawn];
        }
        DeploymentLane lane;
        lane.id = "terrain-entry-" + std::to_string(spawn);
        lane.minimum_engagement_column = 3;
        lane.precontact_cells = 2;
        const int lowest_spawn_row = *std::max_element(spawns.begin(), spawns.end()) / 11;
        lane.blocking_weight = spawn / 11 == lowest_spawn_row ? 2 : 1;
        // The map supplies endpoints. Retain the other shortest ground paths
        // so an arbitrary tie in the terrain search cannot certify a lane.
        std::vector<BoardCell> path;
        const auto trace = [&](const auto& self, int current) -> void {
            path.emplace_back(current % 11, current / 11);
            if (current == home) {
                if (lane.path.empty()) {
                    lane.path = path;
                }
                else {
                    lane.alternate_paths.push_back(path);
                }
            }
            else {
                for (const int next : neighbors(current)) {
                    if (walkable(next) && from_home[next] + 1 == from_home[current]) {
                        self(self, next);
                    }
                }
            }
            path.pop_back();
        };
        trace(trace, spawn);
        result.lanes.push_back(std::move(lane));
    }
    for (int index = 0; index < 55; ++index) {
        const char tile = terrain->rows[index / 11][index % 11];
        if (tile == 'G' || tile == 'M' || tile == 'F' || tile == 'R') {
            result.buildable.emplace_back(index % 11, index / 11);
            if (walkable(index) && on_route[index]) {
                result.ground_route.emplace_back(index % 11, index / 11);
            }
        }
    }
    return result;
}
}
