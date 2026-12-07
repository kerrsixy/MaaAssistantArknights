#pragma once

#include "BlackFlowCombatReadinessTypes.h"

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "Common/AsstTypes.h"

namespace asst::blackflow
{
using NodeId = std::uint64_t;

inline constexpr NodeId InvalidNodeId = std::numeric_limits<NodeId>::max();

struct GridPosition
{
    int row = 0;
    int column = 0;

    bool operator==(const GridPosition&) const noexcept = default;
    auto operator<=>(const GridPosition&) const noexcept = default;
};

struct GridPositionHash
{
    std::size_t operator()(const GridPosition& position) const noexcept;
};

[[nodiscard]] std::optional<NodeId> make_stable_node_id(int floor, GridPosition position) noexcept;

enum class NodeType
{
    Unknown,
    BattleElite,
    BattleNormal,
    BattleSavage,
    Duel,
    Door,
    Employ,
    Expedition,
    HideBattle,
    HideInvisible,
    Incident,
    Light,
    Portal,
    Rest,
    Sacrifice,
    ScrapShop,
    Shop,
    Wish,
    Empty,
    Evacuate,
    Final,
    BattleBoss,
    Fate,
};

enum class NodeProgress
{
    Active,
    Completed,
    Removed,
};

enum class NodeIdentityState
{
    Classified,
    Hidden,
    Unclassified,
};

enum class EdgeKnowledge
{
    Unknown,
    Confirmed,
    Absent,
};

enum class GraphLayer
{
    Confirmed,
    Relaxed,
};

struct NodeTraversal
{
    bool blocks_walk = true;
    bool blocks_vision = true;
    bool repeatable = false;
    bool enterable = true;

    bool operator==(const NodeTraversal&) const noexcept = default;
};

struct NodeOccupation
{
    NodeType base_type = NodeType::Unknown;
    std::string base_name;
    NodeType entry_type = NodeType::Unknown;
    NodeType cleared_type = NodeType::Unknown;
    std::string stage_title;
    [[nodiscard]] bool matches_preview(NodeType observed_base, NodeType displayed_type) const noexcept;
    bool operator==(const NodeOccupation&) const noexcept = default;
};

[[nodiscard]] std::optional<NodeOccupation>
    parse_rest_occupation_description(std::string text, std::string stage_title = {});
[[nodiscard]] std::optional<NodeOccupation>
    parse_node_occupation_description(std::string text, std::string stage_title = {});

struct Node
{
    NodeId id = InvalidNodeId;
    int floor = 0;
    GridPosition position;
    NodeType type = NodeType::Unknown;
    std::string name;
    NodeProgress progress = NodeProgress::Active;
    NodeTraversal traversal;
    NodeIdentityState identity_state = NodeIdentityState::Unclassified;
    bool identity_revealed = false;
    // 身份由地图模板补出（目前只有险路尽头），游戏里这个节点还没揭开。
    bool identity_from_template = false;
    std::string marker_type;
    std::string marker_display_name;
    double marker_score = 0.0;
    bool badged = false;
    // False is meaningful only after the scope has been observed.
    bool buff_scope_known = false;
    bool buff_scope = false;
    // 战斗节点预览中 OCR 读到的理想源。只有在普通作战节点的预览
    // 画面明确出现“理想源”或“希望的沃土”时才置 known；险路恶敌不扫描。
    bool ideal_source_known = false;
    std::string ideal_source;
    std::optional<NodeId> transfer_target;
    // type/name are effective entry facts; retain independent base-map identity.
    std::optional<NodeOccupation> occupation;
    // A base-map Light glyph does not prove an unoccupied AP reward.
    // Cleared on the existing movement scope reset, identity change, or floor reset.
    bool light_reward_verified = false;

    [[nodiscard]] bool has_resident_marker() const noexcept { return marker_type == "savage"; }

    [[nodiscard]] NodeType occupation_base_type() const noexcept
    {
        return occupation ? occupation->base_type : has_resident_marker() ? NodeType::Unknown : type;
    }

    bool operator==(const Node&) const noexcept = default;
};

[[nodiscard]] int
    guaranteed_node_action_point_gain(const Node& node, bool consumed, bool scene_rewards_available = true) noexcept;

struct EdgeEvidence
{
    double probability = 0.0;
    bool cnn_connected = false;
    bool forced_by_connectivity_constraint = false;
    std::string decision_source;

    bool operator==(const EdgeEvidence&) const noexcept = default;
};

struct Edge
{
    NodeId first = InvalidNodeId;
    NodeId second = InvalidNodeId;
    EdgeKnowledge knowledge = EdgeKnowledge::Unknown;
    EdgeEvidence evidence;

    bool operator==(const Edge&) const noexcept = default;
};

class MapSnapshot
{
public:
    bool upsert_node(Node node);
    bool remove_node(NodeId id);
    bool upsert_edge(Edge edge);

    [[nodiscard]] const Node* find_node(NodeId id) const noexcept;
    [[nodiscard]] const Node* find_node(int floor, GridPosition position) const noexcept;
    [[nodiscard]] EdgeKnowledge edge_knowledge(NodeId first, NodeId second) const noexcept;
    [[nodiscard]] const Edge* find_edge(NodeId first, NodeId second) const noexcept;
    [[nodiscard]] std::vector<NodeId> neighbors(NodeId id, GraphLayer layer = GraphLayer::Confirmed) const;
    [[nodiscard]] std::unordered_set<NodeId> reveal_through_transparent_nodes(NodeId origin) const;
    [[nodiscard]] std::unordered_set<NodeId> nodes_within_manhattan(NodeId origin, int distance) const;
    [[nodiscard]] bool has_valid_transfer_pair(NodeId node) const noexcept;
    [[nodiscard]] bool validate(std::string* error = nullptr) const;

    [[nodiscard]] const auto& nodes() const noexcept { return m_nodes; }

    [[nodiscard]] const auto& edges() const noexcept { return m_edges; }

    std::uint64_t revision = 0;

private:
    std::unordered_map<NodeId, Node> m_nodes;
    std::vector<Edge> m_edges;
};

enum class ObservationCoverage
{
    PartialViewport,
    FullMap,
};

struct ObservedNode
{
    GridPosition position;
    std::optional<NodeType> type;
    std::optional<std::string> name;
    std::optional<NodeProgress> progress;
    std::optional<NodeTraversal> traversal;
    std::optional<NodeIdentityState> identity_state;
    std::optional<bool> identity_revealed;
    std::optional<bool> identity_from_template;
    std::optional<std::string> marker_type;
    std::optional<std::string> marker_display_name;
    std::optional<double> marker_score;
    std::optional<bool> badged;
    std::optional<bool> buff_scope;
    std::optional<std::optional<GridPosition>> transfer_target;
};

struct ObservedEdge
{
    GridPosition first;
    GridPosition second;
    EdgeKnowledge knowledge = EdgeKnowledge::Unknown;
    EdgeEvidence evidence;
};

struct MapObservationBatch
{
    int floor = 0;
    ObservationCoverage coverage = ObservationCoverage::PartialViewport;
    std::vector<GridPosition> covered_positions;
    std::vector<ObservedNode> nodes;
    std::vector<ObservedEdge> edges;
};

struct MovePreview;

class NormalizedMap
{
public:
    [[nodiscard]] bool merge(const MapObservationBatch& batch, std::string* error = nullptr);
    void reset();
    void clear_occupations();
    void finalize_revision(const MapSnapshot& previous);
    bool accept_preview(NodeId target, const MovePreview& preview, bool& changed, std::string* error);

    [[nodiscard]] const MapSnapshot& snapshot() const noexcept { return m_snapshot; }

    [[nodiscard]] MapSnapshot& snapshot() noexcept { return m_snapshot; }

    [[nodiscard]] int floor() const noexcept { return m_floor; }

private:
    int m_floor = 0;
    MapSnapshot m_snapshot;
};

struct NodeObservation
{
    NodeId node = InvalidNodeId;
    Rect icon_rect;
    std::optional<Rect> text_rect;
    double icon_confidence = 0.0;
    double text_confidence = 0.0;
};

class ViewportObservation
{
public:
    void
        replace(std::vector<NodeObservation> observations, std::uint64_t map_revision, std::uint64_t viewport_revision);
    void clear(std::uint64_t map_revision, std::uint64_t viewport_revision);

    void associate_map(std::uint64_t revision) noexcept { m_map_revision = revision; }

    [[nodiscard]] const NodeObservation* find(NodeId node) const noexcept;
    [[nodiscard]] std::optional<Rect> clickable_rect(
        NodeId node,
        std::uint64_t expected_map_revision,
        std::uint64_t expected_viewport_revision) const;

    [[nodiscard]] const auto& nodes() const noexcept { return m_nodes; }

    [[nodiscard]] std::uint64_t map_revision() const noexcept { return m_map_revision; }

    [[nodiscard]] std::uint64_t viewport_revision() const noexcept { return m_viewport_revision; }

private:
    std::unordered_map<NodeId, NodeObservation> m_nodes;
    std::uint64_t m_map_revision = 0;
    std::uint64_t m_viewport_revision = 0;
};

[[nodiscard]] NodeTraversal default_traversal_for(NodeType type) noexcept;
[[nodiscard]] bool is_transfer_node(NodeType type) noexcept;
[[nodiscard]] bool is_combat_node_type(NodeType type) noexcept;
[[nodiscard]] bool is_exit_node_type(NodeType type) noexcept;
[[nodiscard]] std::optional<NodeType> node_type_from_string(std::string_view value) noexcept;

enum class MovementKind
{
    Walk,
    M01,
    M02,
    M03,
    M04,
    M05,
    M06,
    M07,
    M08,
    M09,
    M10,
    M11,
    M12,
    M13,
    M14,
    M15,
    M16,
};

// 按种类索引的定长数组都用它，新增加工品时不会漏改某一处。
inline constexpr std::size_t MovementKindCount = static_cast<std::size_t>(MovementKind::M16) + 1;

enum class MovementRange
{
    WalkEdges,
    OrthogonalTwo,
    SurroundingEight,
    ManhattanTwo,
    OrthogonalThree,
    FullMap,
    SameRowOrColumn,
};

struct MovementEffect
{
    int action_point_gain = 0;
    int hope_gain = 0;
    int ingot_gain = 0;
};

struct MovementSpec
{
    MovementKind kind = MovementKind::Walk;
    std::string_view id;
    std::string_view name;
    MovementRange range = MovementRange::WalkEdges;
    std::vector<NodeType> target_types;
    int action_point_cost = 1;
    int initial_charges = 0;
    bool random_target = false;
    bool expires_on_floor_end = false;
    MovementEffect effect;
    // 落地后节点变成的类型，例如坎诺特特快把不期而遇变成诡意行商。规划器还没有建模节点类型的变化，
    // 带这一项的加工品暂不参与规划。
    std::optional<NodeType> landing_type_after_move;
};

[[nodiscard]] bool node_type_allowed(const MovementSpec& movement, NodeType type) noexcept;

// 紧急逃生座椅不能落到仅由地图模板补出身份的节点；其他加工品按各自的落点类型判断。
[[nodiscard]] bool movement_can_land(const MovementSpec& movement, NodeType type, bool identity_from_template) noexcept;

// 加工品移动可以作为落点的全部节点类型。按落点能力划分资源时需要逐个遍历，取用同一份表
// 可以保证资源定义与候选生成用的白名单不会分叉。
[[nodiscard]] const std::vector<NodeType>& all_target_node_types() noexcept;

struct DynamicCostModel
{
    int walk_cost_per_edge = 1;
    std::unordered_map<MovementKind, int> movement_cost_overrides;
    std::unordered_map<std::string, int> action_cost_overrides;
    std::uint64_t revision = 0;

    [[nodiscard]] int movement_cost(const MovementSpec& movement, std::size_t walked_edges = 0) const noexcept;
    [[nodiscard]] int action_cost(std::string_view action_id, int fallback) const noexcept;
    bool clear_action_cost_overrides() noexcept;
    [[nodiscard]] bool validate(std::string* error = nullptr) const;
};

[[nodiscard]] int action_points_after(int current, int cost, int gain) noexcept;

[[nodiscard]] const std::vector<MovementSpec>& movement_specs();
[[nodiscard]] const MovementSpec* find_movement_spec(MovementKind kind) noexcept;
[[nodiscard]] bool is_in_geometric_range(
    const MapSnapshot& map,
    NodeId source,
    NodeId target,
    const MovementSpec& movement,
    GraphLayer layer = GraphLayer::Confirmed);
[[nodiscard]] std::vector<NodeId> enumerate_geometric_targets(
    const MapSnapshot& map,
    NodeId source,
    const MovementSpec& movement,
    GraphLayer layer = GraphLayer::Confirmed);

// 进入作战节点或非 Boss 出口后，下一步结算会新增一件加工品；空节点/商店等不产生
// 这类奖励。规划器用它提前预留零件箱空位，实际结算仍以地图/背包观测为准。
[[nodiscard]] int expected_movement_piece_gain(NodeType type) noexcept;

struct RunResources
{
    int action_points = 0;
    int hope = 0;
    int ingots = 0;
    int seeds = 0;
    int sellable_scraps = 0;
    int white_model_birds = 0;
    // 零件箱容量会被特殊节点、干员和藏品改变；0 表示当前还没有可靠 OCR 观测。
    int movement_capacity = 0;
    // -1 表示尚未读到地图底部“已占用/总容量”；已观测值包含自然物、概念体等全部零件。
    int movement_slots_observed = -1;
    bool painted_liberi = false;
    std::unordered_map<MovementKind, int> movement_charges;
    std::unordered_map<MovementKind, int> movement_pieces;

    // Unknown until a complete current/max ratio is read on a recognized map.
    int goal_life = -1;

    bool operator==(const RunResources&) const noexcept = default;
};

// 加工品按一件占一格、按 MovementSpec::initial_charges 提供多次使用次数。
// 规划器和观测层共用这两个读数，避免只用剩余次数近似格数导致容量误判。
[[nodiscard]] int movement_slots_used(const RunResources& resources) noexcept;
[[nodiscard]] int movement_slots_remaining(const RunResources& resources) noexcept;

struct RunState
{
    int floor = 0;
    NodeId current_node = InvalidNodeId;
    RunResources resources;
    std::optional<MovementKind> active_movement;
    DynamicCostModel costs;
    std::uint64_t resources_revision = 0;
    std::unordered_set<NodeId> visited_nodes;
    std::unordered_set<NodeId> consumed_one_time_nodes;
    std::unordered_set<NodeId> revealed_nodes;
    std::unordered_set<MovementKind> cross_floor_expired;
    std::unordered_map<NodeId, NodeProgress> node_progress;
    bool strategy_terminal = false;
    // Transient hypothetical projection flag; actual scene proofs expire on a move.
    bool scene_rewards_available = true;
};

struct MoveCandidate
{
    std::string action_id;
    MovementKind movement = MovementKind::Walk;
    NodeId source = InvalidNodeId;
    NodeId target = InvalidNodeId;
    NodeId landing = InvalidNodeId;
    std::vector<NodeId> path;
    std::vector<NodeId> possible_landings;
    std::unordered_map<NodeId, int> landing_action_point_gains;
    int predicted_action_point_cost = 0;
    int predicted_action_point_gain = 0;
    // 当前动作完成后预计新增的加工品件数（作战/非 Boss 进入下一层等）。
    int predicted_movement_piece_gain = 0;
    int predicted_movement_slots_after = 0;
    bool movement_piece_overflow = false;
    int action_point_requirement = std::numeric_limits<int>::max() / 4;
    bool controllable = true;
    bool terminal_on_completion = false;
    bool requires_preview_verification = false;
    GraphLayer graph_layer = GraphLayer::Confirmed;
    bool uses_unconfirmed_edge = false;
    bool uses_inferred_edge = false;
    std::optional<NodeId> first_unclassified;
};

// Walk paths contain actual traversed nodes. Processing moves currently contain
// only their target; geometric fly-over cells are not synthesized into this path.
[[nodiscard]] inline bool
    move_path_visits_any_node(const MoveCandidate& candidate, const std::unordered_set<NodeId>& nodes)
{
    for (const NodeId step : candidate.path) {
        if (nodes.contains(step)) {
            return true;
        }
    }
    return false;
}

struct MoveAction
{
    MoveCandidate candidate;
    std::vector<NodeId> possible_landings;
};

[[nodiscard]] NodeId resolve_landing(const MapSnapshot& map, NodeId target) noexcept;
[[nodiscard]] std::vector<MoveAction>
    enumerate_move_actions(const MapSnapshot& map, const RunState& state, GraphLayer layer = GraphLayer::Confirmed);

enum class PreviewReachability
{
    Unknown,
    Reachable,
    Blocked,
    InsufficientActionPoints,
    TargetStateChanged,
};

struct MovePreview
{
    PreviewReachability reachability = PreviewReachability::Unknown;
    int exact_action_point_cost = 0;
    NodeType displayed_type = NodeType::Unknown;
    std::string displayed_name;
    bool identity_revealed = false;
    bool ideal_source_known = false;
    std::string ideal_source;
    std::string stage_title;
    std::optional<CombatReadinessEvidence> combat_readiness;
    std::optional<NodeOccupation> occupation;
    // Exact existing preview frame; this is observation provenance, not a new capture.
    std::string identity_client;
    std::string identity_uid;
    std::string identity_run_id;
    std::string identity_frame_key;
    std::string identity_frame_path;
    bool identity_frame_saved = false;
    bool identity_same_frame = false;
    // Bound at the original node-panel observation, never by a later consumer.
    NodeId identity_source_node = InvalidNodeId;
    NodeId identity_target_node = InvalidNodeId;
    std::uint64_t identity_map_revision = 0;
    std::uint64_t identity_viewport_revision = 0;
};

enum class MoveTransactionStage
{
    Proposed,
    Previewed,
    Committed,
    PageResolved,
    Observed,
    Applied,
    Cancelled,
    Invalidated,
};

struct MoveObservation
{
    NodeId current_node = InvalidNodeId;
    int floor = 0;
    int action_points = 0;
    NodeProgress target_progress = NodeProgress::Active;
    NodeType landed_type = NodeType::Unknown;
    std::uint64_t map_revision = 0;
    std::uint64_t viewport_revision = 0;
};

class MoveTransaction
{
public:
    static std::optional<MoveTransaction> propose(
        MoveCandidate proposal,
        const MapSnapshot& map,
        const ViewportObservation& viewport,
        std::string* error = nullptr);

    [[nodiscard]] bool record_preview(MovePreview preview, std::string* error = nullptr);
    [[nodiscard]] bool commit(
        std::uint64_t current_map_revision,
        std::uint64_t current_viewport_revision,
        std::string* error = nullptr);
    [[nodiscard]] bool resolve_target_type(NodeType type, std::string* error = nullptr);
    [[nodiscard]] bool mark_page_resolved(std::string* error = nullptr);
    [[nodiscard]] bool observe(MoveObservation observation, std::string* error = nullptr);
    [[nodiscard]] bool apply(RunState& state, std::string* error = nullptr);
    void cancel() noexcept;
    void invalidate() noexcept;

    [[nodiscard]] const MoveCandidate& proposal() const noexcept { return m_proposal; }

    [[nodiscard]] const std::optional<MovePreview>& preview() const noexcept { return m_preview; }

    [[nodiscard]] MoveTransactionStage stage() const noexcept { return m_stage; }

    [[nodiscard]] int authoritative_cost() const noexcept;

    [[nodiscard]] std::uint64_t map_revision() const noexcept { return m_map_revision; }

    [[nodiscard]] std::uint64_t viewport_revision() const noexcept { return m_viewport_revision; }

private:
    MoveCandidate m_proposal;
    std::optional<MovePreview> m_preview;
    std::optional<MoveObservation> m_observation;
    MoveTransactionStage m_stage = MoveTransactionStage::Proposed;
    int m_source_floor = 0;
    NodeType m_target_type = NodeType::Unknown;
    std::uint64_t m_map_revision = 0;
    std::uint64_t m_viewport_revision = 0;
};

[[nodiscard]] std::string_view to_string(NodeType type) noexcept;
[[nodiscard]] std::string_view to_string(MovementKind kind) noexcept;
} // namespace asst::blackflow

