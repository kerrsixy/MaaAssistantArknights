#include "SPABoardGeometry.h"

#include "SPABoardData.h"
#include "SPAGreenCellTarget.h"
#include "SPAProjection.h"
#include "SPATerrainModel.h"
#include <algorithm>
#include <array>
#include <limits>
#include <opencv2/core/optim.hpp>
#include <opencv2/imgproc.hpp>
#include <queue>

namespace asst::spa
{
cv::Mat board_adjustment(const double* p)
{
    return (
        cv::Mat_<double>(3, 3) << 1 + p[2],
        p[4],
        p[0] - p[2] * 160 - p[4] * 90,
        p[5],
        1 + p[3],
        p[1] - p[5] * 160 - p[3] * 90,
        0,
        0,
        1);
}

class BoardOverlayFit final : public cv::MinProblemSolver::Function
{
public:
    BoardOverlayFit(cv::Mat model, cv::Mat observed, cv::Mat occluded) :
        m_model(std::move(model)),
        m_observed(std::move(observed)),
        m_occluded(std::move(occluded))
    {
        m_observed = m_observed.clone();
        m_observed.setTo(0, m_occluded);
        m_sum = cv::sum(m_observed)[0];
        m_variance = m_observed.dot(m_observed) - m_sum * m_sum / m_observed.total();
    }

    int getDims() const override { return 6; }

    double calc(const double* p) const override
    {
        if (std::abs(p[0]) > 11 || std::abs(p[1]) > 11 || std::abs(p[2]) > .18 || std::abs(p[3]) > .18 ||
            std::abs(p[4]) > .12 || std::abs(p[5]) > .12) {
            return 1;
        }
        const auto homography = board_adjustment(p);
        cv::Mat aligned;
        cv::warpAffine(m_model, aligned, homography(cv::Rect(0, 0, 3, 2)), m_observed.size());
        aligned.setTo(0, m_occluded);
        const double sum = cv::sum(aligned)[0];
        const double variance = aligned.dot(aligned) - sum * sum / aligned.total();
        if (variance <= 0 || m_variance <= 0) {
            return 1;
        }
        return -(aligned.dot(m_observed) - sum * m_sum / aligned.total()) / std::sqrt(variance * m_variance);
    }

private:
    cv::Mat m_model, m_observed, m_occluded;
    double m_sum = 0, m_variance = 0;
};

cv::Point2f board_project(const cv::Mat& matrix, float col, float row)
{
    std::vector<cv::Point2f> out;
    cv::perspectiveTransform(std::vector<cv::Point2f> { { col, row } }, out, matrix);
    return out.front();
}

bool board_grid_consensus(const cv::Mat& selected, const std::vector<cv::Mat>& alternatives)
{
    if (selected.rows != 3 || selected.cols != 3 || !cv::checkRange(selected) || alternatives.empty()) {
        return false;
    }
    for (const auto& alternative : alternatives) {
        if (alternative.rows != 3 || alternative.cols != 3 || !cv::checkRange(alternative)) {
            return false;
        }
        for (int row = 1; row <= 4; ++row) {
            for (int col = 3; col <= 9; ++col) {
                const auto a = board_project(selected, static_cast<float>(col), static_cast<float>(row));
                const auto b = board_project(alternative, static_cast<float>(col), static_cast<float>(row));
                if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y) ||
                    cv::norm(a - b) > 10) {
                    return false;
                }
            }
        }
    }
    return true;
}

bool terrain_walkable(char tile)
{
    return tile == 'G' || tile == 'M' || tile == '.' || tile == 'S' || tile == 'E';
}

std::array<int, 55> board_distances(const BoardTerrain& terrain, int start)
{
    std::array<int, 55> distances;
    distances.fill(1000);
    std::queue<int> pending;
    pending.push(start);
    distances[start] = 0;
    while (!pending.empty()) {
        const int index = pending.front();
        pending.pop();
        const int row = index / 11, col = index % 11;
        for (const auto offset : { cv::Point(1, 0), cv::Point(-1, 0), cv::Point(0, 1), cv::Point(0, -1) }) {
            const int r = row + offset.y, c = col + offset.x;
            if (r < 0 || r >= 5 || c < 0 || c >= 11 || !terrain_walkable(terrain.rows[r][c])) {
                continue;
            }
            const int next = r * 11 + c;
            if (distances[next] > distances[index] + 1) {
                distances[next] = distances[index] + 1;
                pending.push(next);
            }
        }
    }
    return distances;
}

static std::optional<std::array<bool, 55>> board_ground_routes(const BoardTerrain& terrain, bool boss_phase)
{
    int home = -1;
    std::vector<int> spawns;
    for (int row = 0; row < 5; ++row) {
        for (int col = 0; col < 11; ++col) {
            if (terrain.rows[row][col] == 'E') {
                home = row * 11 + col;
            }
            if (terrain.rows[row][col] == 'S') {
                spawns.push_back(row * 11 + col);
            }
        }
    }
    if (boss_phase && spawns.empty()) {
        const auto& normal_catalogue = terrain_catalogue(false, terrain.id.ends_with("-mirror"));
        const auto normal = std::ranges::find(normal_catalogue, terrain.id, &BoardTerrain::id);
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
    const auto from_home = board_distances(terrain, home);
    std::array<bool, 55> routes {};
    for (const auto spawn : spawns) {
        if (from_home[spawn] >= 1000) {
            continue;
        }
        const auto from_spawn = board_distances(terrain, spawn);
        for (int index = 0; index < 55; ++index) {
            routes[index] = routes[index] || from_home[index] + from_spawn[index] == from_home[spawn];
        }
    }
    return routes;
}

static bool board_tile_buildable(char tile, bool melee_only)
{
    return tile == 'G' || tile == 'M' || tile == 'F' || (tile == 'R' && !melee_only);
}

static BoardRegistration
    populate_board_cells(BoardRegistration result, const BoardTerrain& terrain, const cv::Mat& image, bool melee_only)
{
    const auto routes = board_ground_routes(terrain, result.boss_phase_visible);
    if (!routes) {
        return result;
    }
    for (int row = 0; row < 5; ++row) {
        for (int col = 0; col < 11; ++col) {
            const char tile = terrain.rows[row][col];
            if (!board_tile_buildable(tile, melee_only)) {
                continue;
            }
            const auto point = board_project(result.grid_to_screen, static_cast<float>(col), static_cast<float>(row));
            const cv::Point center(cvRound(point.x), cvRound(point.y));
            if (center.y < 160 || center.y >= 495 || !green_deployment_hint(image, center)) {
                continue;
            }
            result.legal_cells.push_back({ row, col, center, terrain_walkable(tile), (*routes)[row * 11 + col] });
        }
    }
    result.verified = !result.legal_cells.empty();
    result.grid_verified = result.verified;
    return result;
}

void recover_registered_deployment_interiors(
    BoardRegistration& board,
    const cv::Mat& held,
    bool melee_only,
    std::span<const GridPlacementMember> field,
    int expected_occupied)
{
    if (!board.verified || !board.grid_verified || !board.identity_from_reference || expected_occupied <= 0 ||
        field.size() != static_cast<size_t>(expected_occupied)) {
        return;
    }
    std::array<bool, 55> occupied {};
    for (const auto& member : field) {
        if (member.col < 0 || member.col >= 11 || member.row < 0 || member.row >= 5 ||
            occupied[member.row * 11 + member.col]) {
            return;
        }
        occupied[member.row * 11 + member.col] = true;
    }
    const auto& catalogue = terrain_catalogue(board.boss_phase_visible, board.map_id.ends_with("-mirror"));
    const auto terrain = std::ranges::find(catalogue, board.map_id, &BoardTerrain::id);
    if (terrain == catalogue.end()) {
        return;
    }
    const auto routes = board_ground_routes(*terrain, board.boss_phase_visible);
    if (!routes) {
        return;
    }
    for (int row = 0; row < 5; ++row) {
        for (int col = 0; col < 11; ++col) {
            const char tile = terrain->rows[row][col];
            if (occupied[row * 11 + col] || !board_tile_buildable(tile, melee_only) ||
                std::ranges::any_of(board.legal_cells, [&](const auto& cell) {
                    return cell.row == row && cell.col == col;
                })) {
                continue;
            }
            if (const auto target =
                    registered_green_cell_target(held, board.grid_to_screen, { col, row }, true, true, true)) {
                board.legal_cells.push_back({ row, col, *target, terrain_walkable(tile), (*routes)[row * 11 + col] });
            }
        }
    }
}

BoardRegistration register_preparation_board(
    const cv::Mat& image,
    bool melee_only,
    const std::vector<cv::Point>& occupied,
    bool verified_boss_phase,
    std::string_view verified_map_id,
    bool verified_left_boss_view)
{
    BoardRegistration result;
    if (image.empty() || image.size() != cv::Size(1280, 720) || image.type() != CV_8UC3) {
        return result;
    }
    cv::Mat hsv, observed;
    cv::cvtColor(image, hsv, cv::COLOR_BGR2HSV);
    // Industrial shadows put the active green overlay near V=50--55.
    // Retain that silhouette using its hue/saturation, without lowering map
    // confidence or changing the separate per-cell placement-preview gate.
    cv::inRange(hsv, cv::Scalar(35, 80, 40), cv::Scalar(85, 255, 255), observed);
    const auto boss_bar = preparation_boss_health_bar(image);
    result.boss_phase_visible = verified_boss_phase || boss_bar.has_value();
    const auto right_gate = result.boss_phase_visible ? right_home_gate_bounds(image) : std::nullopt;
    const bool mirrored = result.boss_phase_visible &&
                          (boss_bar ? boss_bar->br().x < image.cols / 2
                                    : verified_left_boss_view || verified_map_id.ends_with("-mirror") || right_gate);
    const int left_edge = mirrored ? 180 : 300;
    const auto restrict_board = [left_edge](cv::Mat& mask) {
        mask(cv::Rect(0, 0, 1280, 160)).setTo(0);
        mask(cv::Rect(0, 495, 1280, 225)).setTo(0);
        mask(cv::Rect(0, 0, left_edge, 720)).setTo(0);
        mask(cv::Rect(1000, 0, 280, 720)).setTo(0);
    };
    restrict_board(observed);
    if (cv::countNonZero(observed) < 8000) {
        return result;
    }
    cv::Mat reduced;
    cv::resize(observed, reduced, cv::Size(320, 180));
    reduced.convertTo(reduced, CV_32F, 1.0 / 255);
    cv::Mat occluded = cv::Mat::zeros(image.size(), CV_8UC1);
    for (const auto& point : occupied) {
        const auto body = cv::Rect(point.x - 30, point.y - 78, 60, 95) & cv::Rect(0, 0, image.cols, image.rows);
        occluded(body).setTo(255);
    }
    cv::resize(occluded, occluded, reduced.size(), 0, 0, cv::INTER_NEAREST);
    // This is an initialization for image registration, not an authorized
    // placement. The actual overlay must fit and every output cell is gated
    // against the live green preview after the fit.
    const std::array<cv::Point2f, 4> grid { { { 3, 1 }, { 8, 1 }, { 3, 4 }, { 9, 4 } } };
    const std::array<cv::Point2f, 4> seed_pixels { { { 480, 238 }, { 878, 238 }, { 470, 440 }, { 978, 440 } } };
    cv::Mat initial = cv::getPerspectiveTransform(grid.data(), seed_pixels.data());
    if (mirrored) {
        const cv::Mat screen_flip = (cv::Mat_<double>(3, 3) << -1, 0, 1279, 0, 1, 0, 0, 0, 1);
        const cv::Mat grid_flip = (cv::Mat_<double>(3, 3) << -1, 0, 10, 0, 1, 0, 0, 0, 1);
        initial = screen_flip * initial * grid_flip;
        if (right_gate) {
            // The right player's camera can be offset within the same
            // projection. Anchor the solver to the visible blue gate.
            const double gate_x = right_gate->x + right_gate->width * .5;
            const double shift = gate_x - board_project(initial, 8, 4).x;
            if (std::abs(shift) >= 30 && std::abs(shift) <= 95) {
                const cv::Mat align_gate = (cv::Mat_<double>(3, 3) << 1, 0, shift, 0, 1, 0, 0, 0, 1);
                initial = align_gate * initial;
            }
        }
    }
    const BoardTerrain* winner = nullptr;
    std::vector<std::pair<double, cv::Mat>> fitted_boards;
    const auto& catalogue = terrain_catalogue(result.boss_phase_visible, mirrored);
    for (const auto& terrain : catalogue) {
        cv::Mat model = cv::Mat::zeros(image.size(), CV_8UC1);
        for (int row = 0; row < 5; ++row) {
            for (int col = 0; col < 11; ++col) {
                const char tile = terrain.rows[row][col];
                // Mire remains walkable/deployable, but its dark textured
                // surface does not render the same solid green overlay.
                // Do not require its colour to look like an ordinary floor.
                if (tile != 'G' && tile != 'F' && !(tile == 'R' && !melee_only)) {
                    continue;
                }
                std::vector<cv::Point> corners;
                for (const auto offset : { cv::Point2f(-.45F, -.45F),
                                           cv::Point2f(.45F, -.45F),
                                           cv::Point2f(.45F, .45F),
                                           cv::Point2f(-.45F, .45F) }) {
                    const auto point = board_project(initial, col + offset.x, row + offset.y);
                    corners.emplace_back(cvRound(point.x), cvRound(point.y));
                }
                cv::fillConvexPoly(model, corners, cv::Scalar(255));
            }
        }
        restrict_board(model);
        cv::resize(model, model, reduced.size());
        model.convertTo(model, CV_32F, 1.0 / 255);
        cv::Mat parameters = cv::Mat::zeros(1, 6, CV_64F);
        double score = 0;
        try {
            const cv::Mat steps = (cv::Mat_<double>(1, 6) << 2, 2, .015, .015, .01, .01);
            const auto solver = cv::DownhillSolver::create(
                cv::makePtr<BoardOverlayFit>(model, reduced, occluded),
                steps,
                cv::TermCriteria(cv::TermCriteria::COUNT | cv::TermCriteria::EPS, 140, 1e-3));
            score = -solver->minimize(parameters);
        }
        catch (const cv::Exception&) {
            continue;
        }
        const auto adjustment64 = board_adjustment(parameters.ptr<double>());
        const cv::Mat enlarge = (cv::Mat_<double>(3, 3) << 4, 0, 0, 0, 4, 0, 0, 0, 1);
        const cv::Mat shrink = (cv::Mat_<double>(3, 3) << .25, 0, 0, 0, .25, 0, 0, 0, 1);
        cv::Mat fitted = enlarge * adjustment64 * shrink * initial;
        bool bounded = cv::checkRange(fitted);
        for (size_t index = 0; bounded && index < grid.size(); ++index) {
            bounded = cv::norm(
                          board_project(fitted, grid[index].x, grid[index].y) -
                          board_project(initial, grid[index].x, grid[index].y)) < 45;
        }
        if (!bounded) {
            continue;
        }
        fitted_boards.emplace_back(score, fitted);
        if (score > result.score) {
            result.alternative_score = result.score;
            result.score = score;
            result.map_id = terrain.id;
            result.grid_to_screen = fitted;
            winner = &terrain;
        }
        else {
            result.alternative_score = std::max(result.alternative_score, score);
        }
    }
    if (!winner) {
        return result;
    }
    const bool weak_overlay = result.score < .80;
    const bool clear_winner = result.score - result.alternative_score >= .04;
    const auto map_without_side = [](std::string_view id) {
        if (id.ends_with("-mirror")) {
            id.remove_suffix(7);
        }
        return id;
    };
    const bool same_run_map = result.map_id == verified_map_id ||
                              (mirrored && right_gate && map_without_side(result.map_id) == verified_map_id);
    if (weak_overlay) {
        // A crowded field can obscure the green overlay. Use independently
        // registered feet to corroborate a known map or a clear Boss fit.
        const bool tightly_anchored_boss =
            result.score < .75 && result.boss_phase_visible && same_run_map && clear_winner && result.score >= .74;
        if ((!same_run_map && !(result.boss_phase_visible && clear_winner)) || occupied.size() != 8 ||
            (result.score < .75 && !tightly_anchored_boss)) {
            return result;
        }
        std::vector<cv::Point2f> screen(occupied.begin(), occupied.end()), logical;
        cv::perspectiveTransform(screen, logical, result.grid_to_screen.inv());
        std::array<bool, 55> occupied_cells {};
        // Require tighter agreement from all eight feet when the
        // corroborated Boss overlay narrowly misses its normal score floor.
        const double tolerance = tightly_anchored_boss ? .10 : result.boss_phase_visible && same_run_map ? .20 : .15;
        for (const auto& point : logical) {
            if (!std::isfinite(point.x) || !std::isfinite(point.y) || point.x < -tolerance ||
                point.x > 10 + tolerance || point.y < -tolerance || point.y > 4 + tolerance) {
                return result;
            }
            const int col = cvRound(point.x), row = cvRound(point.y), index = row * 11 + col;
            if (std::abs(point.x - col) > tolerance || std::abs(point.y - row) > tolerance || occupied_cells[index] ||
                !board_tile_buildable(winner->rows[row][col], false)) {
                return result;
            }
            occupied_cells[index] = true;
        }
    }
    std::vector<cv::Mat> competing_grids;
    for (const auto& [score, fitted] : fitted_boards) {
        if (score >= result.score - .04) {
            competing_grids.push_back(fitted);
        }
    }
    result.grid_verified = board_grid_consensus(result.grid_to_screen, competing_grids);
    // A weak fit relying on a same-run map still needs agreement among
    // the current geometric fits, even if it has a clear terrain winner.
    if (weak_overlay && same_run_map && !result.grid_verified) {
        return result;
    }
    const bool prior_corroborated =
        (result.boss_phase_visible || weak_overlay) && result.grid_verified && occupied.size() == 8 && same_run_map;
    if (!clear_winner && !prior_corroborated) {
        if (result.grid_verified) {
            for (int row = 1; row <= 4; ++row) {
                for (int col = 3; col <= 9; ++col) {
                    const auto point =
                        board_project(result.grid_to_screen, static_cast<float>(col), static_cast<float>(row));
                    const cv::Point center(cvRound(point.x), cvRound(point.y));
                    if (center.x >= 300 && center.x < 1000 && center.y >= 160 && center.y < 495 &&
                        green_deployment_hint(image, center)) {
                        // Geometry and the live preview authorize this cell;
                        // neither walkability nor a route has been established.
                        result.legal_cells.push_back({ row, col, center, false, false });
                    }
                }
            }
            result.grid_verified = !result.legal_cells.empty();
        }
        return result;
    }
    return populate_board_cells(std::move(result), *winner, image, melee_only);
}

std::optional<MirroredBossRegistration> register_occluded_mirrored_boss_board(
    const cv::Mat& clean,
    const cv::Mat& held,
    const std::vector<cv::Point>& field,
    size_t source,
    bool melee_only,
    std::string_view verified_map_id)
{
    const auto bar = preparation_boss_health_bar(clean);
    const auto clean_gate = right_home_gate_bounds(clean);
    const auto held_gate = right_home_gate_bounds(held);
    if (field.size() != 8 || source >= field.size() || !bar || bar->br().x >= 640 || !clean_gate || !held_gate ||
        cv::norm(clean_gate->tl() - held_gate->tl()) > 2 || cv::norm(clean_gate->br() - held_gate->br()) > 2) {
        return std::nullopt;
    }
    const auto camera = estimate_camera_projection(clean, held, true);
    if (camera.inliers < 100 || camera.inliers < .9 * camera.matches || camera.median_error > .75) {
        return std::nullopt;
    }
    auto peers = field;
    peers.erase(peers.begin() + source);
    auto mapped = registered_field_points(camera, peers, FieldView::Held);
    if (!mapped || !std::equal(peers.begin(), peers.end(), mapped->begin(), [](auto before, auto after) {
            return cv::norm(before - after) <= 2;
        })) {
        return std::nullopt;
    }
    // The clean source is an occlusion mask input for terrain fitting. It
    // does not authorize a point outside the observed board projection.
    mapped->insert(mapped->begin() + source, field[source]);
    auto board = register_preparation_board(held, melee_only, *mapped, true, verified_map_id, true);
    if (!board.verified || !board.grid_verified || !board.map_id.ends_with("-mirror")) {
        return std::nullopt;
    }
    std::vector<PlacementMember> contacts;
    for (auto point : *mapped) {
        contacts.push_back({ point.x, point.y, {}, "occupied", '\0' });
    }
    // Require separate legal grid cells for every identified operator,
    // including the held source hidden by the detail panel.
    const auto members = registered_grid_members(board.grid_to_screen, contacts, FieldView::Held);
    if (!members) {
        return std::nullopt;
    }
    return MirroredBossRegistration { std::move(board), std::move(*mapped) };
}

BoardRegistration reproject_preparation_board(
    const cv::Mat& reference,
    const cv::Mat& image,
    const cv::Mat& grid_to_reference,
    const std::string& verified_map_id,
    bool melee_only,
    bool verified_boss_phase)
{
    const bool boss_phase = verified_boss_phase || preparation_boss_health_bar(image).has_value();
    const auto& catalogue = terrain_catalogue(boss_phase, verified_map_id.ends_with("-mirror"));
    const auto terrain =
        std::find_if(catalogue.begin(), catalogue.end(), [&](const auto& item) { return item.id == verified_map_id; });
    if (terrain == catalogue.end()) {
        return {};
    }
    const auto projection = registered_grid_projection(reference, image, grid_to_reference);
    if (!projection) {
        return {};
    }
    BoardRegistration result;
    result.map_id = verified_map_id;
    result.grid_to_screen = *projection;
    result.identity_from_reference = true;
    result.boss_phase_visible = boss_phase;
    return populate_board_cells(std::move(result), *terrain, image, melee_only);
}
}
