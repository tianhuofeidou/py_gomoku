#pragma once

#include "backprop/backprop.hpp"
#include "types.hpp"
#include "tactical/tactical.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace gomoku {

class Search;
struct TreeNode;

// 精确局面键：黑、白各 225 位位图（行优先），与 Python (black, white) 一致。
struct PosKey {
    std::array<std::uint64_t, 4> black{};
    std::array<std::uint64_t, 4> white{};

    bool operator==(const PosKey& other) const noexcept {
        return black == other.black && white == other.white;
    }
    bool operator!=(const PosKey& other) const noexcept { return !(*this == other); }
};

struct PosKeyHash {
    std::size_t operator()(const PosKey& key) const noexcept;
};

struct MoveKey {
    int r = 0;
    int c = 0;
    int player = 0;
    bool operator==(const MoveKey& other) const noexcept {
        return r == other.r && c == other.c && player == other.player;
    }
};

struct MoveKeyHash {
    std::size_t operator()(const MoveKey& key) const noexcept;
};

struct GearContext {
    int black_gear = 3;
    int white_gear = 3;
    int black_progress = 0;
    int white_progress = 0;
    bool operator==(const GearContext& other) const noexcept {
        return black_gear == other.black_gear && white_gear == other.white_gear
            && black_progress == other.black_progress && white_progress == other.white_progress;
    }
    bool operator!=(const GearContext& other) const noexcept { return !(*this == other); }
};

struct GearContextHash {
    std::size_t operator()(const GearContext& gear) const noexcept;
};

// 保留顺序与原始权重；权重绝不等权化。
struct Candidate {
    int r = 0;
    int c = 0;
    double w = 0.0;
};

struct Edge {
    int r = 0;
    int c = 0;
    int player = 0;
    double weight = 0.0;
    double temperature = 0.0;
    double path_weight = 0.0;

    bool operator==(const Edge& other) const noexcept {
        return r == other.r && c == other.c && player == other.player
            && weight == other.weight && temperature == other.temperature
            && path_weight == other.path_weight;
    }
    bool operator!=(const Edge& other) const noexcept { return !(*this == other); }
};

struct BranchStep {
    int r = 0;
    int c = 0;
    int player = 0;
    double weight = 0.0;
};

struct WeightedBranch {
    double path_weight = 0.0;
    int r = 0;
    int c = 0;
    double weight = 0.0;
};

struct Frontier {
    int player = 0;
    double temperature = 0.0;
    double path_weight = 0.0;
    std::int64_t epoch = 0;
    bool before_move = false;
    int depth = 0;
    std::optional<double> score;
    int state = 0;
    bool terminal = false;
    int tactical_count = 0;
    std::array<int, 3> extension_state{0, 0, 0};
    std::string leaf_end_reason = "temperature";
    std::optional<int> to_move;
};

struct MoveResult {
    double score = 0.0;
    int state = 0;
    int wins = 0;
    int losses = 0;
    int total = 0;
    bool complete = true;

    bool operator==(const MoveResult& other) const noexcept {
        return score == other.score && state == other.state && wins == other.wins
            && losses == other.losses && total == other.total && complete == other.complete;
    }
};

struct RecursiveResult {
    double score = 0.0;
    int state = 0;
    int wins = 0;
    int losses = 0;
    int total = 0;
    int new_state = 0;
    std::vector<int> next_states;

    bool operator==(const RecursiveResult& other) const noexcept {
        return score == other.score && state == other.state && wins == other.wins
            && losses == other.losses && total == other.total
            && new_state == other.new_state && next_states == other.next_states;
    }
};

struct CandidateKey {
    int player = 0;
    GearContext gear;
    bool operator==(const CandidateKey& other) const noexcept {
        return player == other.player && gear == other.gear;
    }
};

struct CandidateKeyHash {
    std::size_t operator()(const CandidateKey& key) const noexcept;
};

struct LeafValueKey {
    std::string status;
    int player = 0;
    int leaf_turn = 0;
    GearContext gear;
    int tactical_count = 0;
    std::array<int, 3> extension_state{0, 0, 0};

    bool operator==(const LeafValueKey& other) const noexcept {
        return status == other.status && player == other.player
            && leaf_turn == other.leaf_turn && gear == other.gear
            && tactical_count == other.tactical_count
            && extension_state == other.extension_state;
    }
};

struct LeafValueKeyHash {
    std::size_t operator()(const LeafValueKey& key) const noexcept;
};

struct ResultKey {
    int player = 0;
    int main_player = 0;
    double temperature = 0.0;
    double path_weight = 0.0;
    GearContext gear;
    int tactical_count = 0;
    std::array<int, 3> extension_state{0, 0, 0};
    int min_remaining = 0;

    bool operator==(const ResultKey& other) const noexcept {
        return player == other.player && main_player == other.main_player
            && temperature == other.temperature && path_weight == other.path_weight
            && gear == other.gear && tactical_count == other.tactical_count
            && extension_state == other.extension_state
            && min_remaining == other.min_remaining;
    }
};

struct ResultKeyHash {
    std::size_t operator()(const ResultKey& key) const noexcept;
};

struct ColdKey {
    PosKey board;
    int player = 0;
    int opp = 0;
    int main_player = 0;
    double temperature = 0.0;
    double path_weight = 0.0;
    int depth = 0;
    GearContext gear;
    double t0 = 0.0;
    int tactical_count = 0;
    std::array<int, 3> extension_state{0, 0, 0};

    bool operator==(const ColdKey& other) const noexcept {
        return board == other.board && player == other.player && opp == other.opp
            && main_player == other.main_player && temperature == other.temperature
            && path_weight == other.path_weight && depth == other.depth && gear == other.gear
            && t0 == other.t0 && tactical_count == other.tactical_count
            && extension_state == other.extension_state;
    }
};

struct ColdKeyHash {
    std::size_t operator()(const ColdKey& key) const noexcept;
};

using PathKey = std::vector<int>;

struct PathKeyHash {
    std::size_t operator()(const PathKey& key) const noexcept;
};

struct MemoLeafKey {
    PathKey branch;
    LeafValueKey value_key;
    bool operator==(const MemoLeafKey& other) const noexcept {
        return branch == other.branch && value_key == other.value_key;
    }
};

struct MemoLeafKeyHash {
    std::size_t operator()(const MemoLeafKey& key) const noexcept;
};

struct PosCaches {
    // 同盘面共享的纯局面派生缓存；路径欠温、结果聚合与展开进度不在此共享。
    std::unordered_map<int, std::pair<std::string, WeightedPoints>> tactical;
    std::map<int, VcfPlan> relief;
    std::unordered_map<CandidateKey, std::vector<Candidate>, CandidateKeyHash> candidates;
    std::unordered_map<LeafValueKey, double, LeafValueKeyHash> values;
};

struct TreeNode {
    // Only the temporary analysis tree borrows nodes. Never mutate the source.
    std::shared_ptr<const TreeNode> assist_source;
    PosKey board;
    std::unordered_map<MoveKey, std::shared_ptr<TreeNode>, MoveKeyHash> children;
    std::shared_ptr<PosCaches> pos = std::make_shared<PosCaches>();
    std::unordered_map<ResultKey, RecursiveResult, ResultKeyHash> results;
    std::int64_t result_epoch = -1;
    std::optional<Frontier> frontier;
    std::int64_t resume_epoch = -1;
    std::optional<Frontier> resume_source;
    std::map<std::pair<int, bool>, double> resume_values;
    bool resume_blocked = false;
    std::optional<std::pair<int, bool>> resume_blocked_key;
    std::optional<int> terminal;
    std::optional<RecursiveResult> last_result;
    int mover = 0;
    std::optional<std::vector<Edge>> edges;
    int main_player = 0;
    std::optional<MoveResult> move_result;
    std::int64_t continued_epoch = -1;
    int tactical_count = 0;
    std::array<int, 3> extension_state{0, 0, 0};
    std::optional<double> contribution_unit;
    bool contribution_complete = false;
    int contribution_leaves = 0;
    std::vector<Edge> pending_edges;
    std::int64_t batch_epoch = -1;
    std::vector<MoveKey> batch_moves;
    std::optional<double> branch_temperature;
    std::optional<GearContext> gear_context;
    std::optional<std::string> selection_reason;
};

using TreeNodePtr = std::shared_ptr<TreeNode>;

struct ContributionRoot {
    int r = 0;
    int c = 0;
    double share = 0.0;
    std::optional<double> contribution;
    bool complete = false;
    std::optional<double> score;
    std::optional<int> state;
    std::optional<std::string> state_name;
    int leaf_count = 0;
};

struct RootContributionReport {
    double root_share = 100.0;
    std::vector<ContributionRoot> roots;
    std::optional<double> total;
    bool complete = false;
    int leaf_count = 0;
    std::optional<std::string> reason;
    bool root_leaf = false;
};

struct LeafEvalStatus {
    std::string mode = "not_triggered";
    std::size_t total = 0;
    std::size_t heuristic = 0;
    std::optional<std::string> reason;
};

struct CacheStats {
    std::size_t proof_cutoffs = 0;
    std::size_t discovery_nodes = 0;
    std::size_t tactical_hits = 0;
    std::size_t tactical_misses = 0;
    std::size_t candidate_hits = 0;
    std::size_t leaf_hits = 0;
    std::size_t feature_hits = 0;
    std::size_t subtree_hits = 0;
    std::size_t frontier_resumes = 0;
    std::size_t cold_result_hits = 0;
    std::size_t tactical_cutoffs = 0;
    std::size_t tactical_probe_moves = 0;
    std::size_t pending_expansions = 0;
};

struct StepContext {
    int camp = 0;
    double move_w = 0.0;
    std::vector<double> cand_ws;
    std::vector<int> cand_sub_ids;
    double temp = 0.0;
    int depth = 0;
    int fatal = 0;
    int kill = 0;
    int gear = 0;
    int tactical_count = 0;
    std::array<int, 3> extension_state{0, 0, 0};
    std::optional<std::unordered_set<int>> extension_before;
};

struct RootVcf {
    PosKey key;
    int player = 0;
    Point point;
};

struct RootConstraint {
    int r = 0;
    int c = 0;
    int player = 0;
    double weight = 0.0;
    bool operator==(const RootConstraint& other) const noexcept {
        return r == other.r && c == other.c && player == other.player
            && weight == other.weight;
    }
};

struct CachedTurnResult {
    WeightedPoints points;
    std::optional<std::string> reason;
    std::vector<Ranked> rows;
};

struct ReturnMove : public std::exception {
    const char* what() const noexcept override { return "return_move"; }
};

// 比赛本手时钟：预留末尾 2 秒结算、0.2 秒回滚。时钟不进入搜索值，只控制调度。
class CompetitionClock {
public:
    CompetitionClock(double started, double seconds);
    bool settling() const;  // now >= return_at 抛 ReturnMove；否则返回是否已到结算点
    double settle_at() const noexcept { return settle_at_; }
    double return_at() const noexcept { return return_at_; }

    bool first_pass = true;
    std::unordered_set<const void*> paused;  // TreeNode* 身份
    bool interrupted = false;

private:
    double settle_at_ = 0.0;
    double return_at_ = 0.0;
};

class DeepSearch;

class CompetitionGuard {
public:
    CompetitionGuard(DeepSearch& owner, double started, double seconds);
    ~CompetitionGuard();
    CompetitionGuard(const CompetitionGuard&) = delete;
    CompetitionGuard& operator=(const CompetitionGuard&) = delete;
    CompetitionGuard(CompetitionGuard&& other) noexcept;
    CompetitionGuard& operator=(CompetitionGuard&& other) noexcept;

    CompetitionClock& clock();
    const CompetitionClock& clock() const;

private:
    DeepSearch* owner_ = nullptr;
    CompetitionClock* clock_ = nullptr;
};

class DeepSearch {
public:
    explicit DeepSearch(Search& search);
    void borrow_for_assist(const DeepSearch& live, const Board& board);
    std::optional<Ranked> inherited_win(const Board& board, int player) const;
    ~DeepSearch();
    DeepSearch(const DeepSearch&) = delete;
    DeepSearch& operator=(const DeepSearch&) = delete;

    // ---------- 参数（与 deep_search.py v1.17.0 一致，可变以便实验/入口覆盖） ----------
    inline static double T0 = 160.0;
    inline static double DT_M = 200.0;
    inline static double DT_SCALE = 150.0;
    inline static double DT_POW = 2.0;
    inline static double DT_N = 3.0;
    inline static int MIN_SEARCH_PLIES = 3;
    inline static int CAND_N_FULL = 5;
    inline static int TACTICAL_BATCH_SIZE = 3;
    inline static double OPENING_COLD_T0 = 160.0;
    inline static double MIDDLE_COLD_T0 = 120.0;
    inline static int CAND_N_ORDINARY = 4;
    inline static std::optional<int> TACTICAL_FREE_PLIES = 8;
    inline static std::optional<int> TACTICAL_EXTENSION_PLIES = std::nullopt;
    inline static double TACTICAL_THREAT_VALUE = 200.0;
    inline static int TACTICAL_THREAT_CLAMP = 4;
    inline static int TACTICAL_STAGE_PLIES = 8;
    inline static std::array<double, 3> TACTICAL_COSTS = {2.0, 4.0, 8.0};
    inline static double WIN_SCORE = 1000.0;
    inline static double HIGH_THREAT_SCORE = 160.0;
    inline static double KILL_VALUE_WIN = 920.0;
    inline static double KILL_VALUE_STRONG = 850.0;
    inline static double KILL_VALUE_STRONG_OPP = -700.0;
    inline static double KILL_VALUE_WEAK = 650.0;
    inline static double KILL_VALUE_WEAK_OPP = -500.0;
    inline static double KILL_VALUE_WIN_OPP = -920.0;
    inline static double LEAF_TAX_R = 0.05;
    inline static double LEAF_TAX_S = 500.0;
    inline static double PRUNE_W = 0.02;
    inline static double CONTINUE_W_MIN = 0.10;
    inline static double CONTINUE_BASE = 64.0;
    inline static double CONTINUE_HALF_DEPTH = 4.0;
    inline static double THREAT_BONUS_WHITE = 100.0;
    inline static double THREAT_BONUS_BLACK = 50.0;
    inline static constexpr double ROOT_SHARE = 100.0;

    inline static constexpr int STATE_WIN = 1;
    inline static constexpr int STATE_EXISTS_WIN = 2;
    inline static constexpr int STATE_NONE = 0;
    inline static constexpr int STATE_EXISTS_LOSE = -2;
    inline static constexpr int STATE_LOSE = -1;

    inline static std::function<double()> monotonic_override;
    static double monotonic_now();

    // ---------- 五态、回溯与排序（与 backprop 同一规则） ----------
    static int merge_fatal_states(const std::vector<int>& child_states);
    static int merge_child_states(const std::vector<int>& child_states,
                                  const std::vector<int>& grandchild_states = {});
    static int flip_state(int state);
    static int state_forced(int state);
    static std::string state_child_state(int state);
    static std::string state_name(int state);
    static int state_order(int state);
    static std::pair<int, double> pick_key_state(int state, double score);
    static double fatal_ratio(int n_win, int n_lose, int n_total);
    static double weighted_average(const std::vector<std::pair<double, double>>& items);
    double hard_score(int state, int mover, int score_player, double fallback) const;
    static Ranked candidate_result(int r, int c, double score, int state = 0,
                                   double fatal_ratio = 0.0);
    static std::vector<Ranked> sort_ranked(std::vector<Ranked> rows);

    // ---------- 入口与生命周期 ----------
    void clear_search_cache();
    void advance_search_cache(const Board& board, int r, int c, int player);
    void reset_leaf_eval_stats();
    LeafEvalStatus leaf_eval_status() const;
    std::vector<Ranked> rank_candidates(Board& board, const WeightedPoints& points,
                                        int player, bool complete_scores = false);
    Point deep_search(Board& board, const WeightedPoints& points, int player,
                      bool trace = false);
    std::optional<CachedTurnResult> cached_turn(
        Board& board, int player,
        const std::optional<std::vector<RootConstraint>>& required_roots = std::nullopt);
    std::vector<Ranked> no_defense_turn(Board& board, int player, const std::string& reason);

    // Engine/protocol 配置接口。
    void set_temperature(double temperature);
    void set_cold_temperature(std::optional<double> temperature);
    void set_competition(bool enabled);
    bool competition_enabled() const noexcept { return competition_enabled_; }
    bool competition_active() const noexcept { return competition_ != nullptr; }
    void begin_competition_turn(double started, double seconds);
    void begin_competition_turn(double seconds);
    void end_competition_turn();
    CompetitionGuard competition_turn(double started, double seconds);
    void set_root_vcf(std::optional<RootVcf> proof);
    void set_root_relief(std::optional<PosKey> key, int player, VcfPlan plan);

    Search& search() noexcept { return search_; }
    const Search& search() const noexcept { return search_; }
    CompetitionClock* competition() noexcept { return competition_.get(); }
    const CompetitionClock* competition() const noexcept { return competition_.get(); }

    // ---------- 基础工具（与 Python 同名语义） ----------
    static PosKey position_key(const Board& board);
    static bool check_win(const Board& board, int r, int c, int player);
    static double dt(double w);
    TreeNodePtr new_tree_node(const PosKey& key);
    double initial_temperature() const;
    std::string reuse_signature() const;
    std::array<int, 3> extension_state(const std::vector<StepContext>& contexts = {},
                                       const TreeNode* node = nullptr) const;
    static std::array<int, 3> extension_state_of(const StepContext& context);
    ResultKey result_key(int player, int main_player, double temperature,
                         double path_weight, int tactical_count = 0,
                         const std::array<int, 3>& extension = {0, 0, 0},
                         std::optional<int> depth = std::nullopt) const;
    std::optional<ColdKey> cold_result_key(const Board& board, int player, int opp,
                                           int main_player, double temperature,
                                           double path_weight, int depth,
                                           int tactical_count = 0,
                                           const std::array<int, 3>& extension = {0, 0, 0}) const;
    std::pair<double, bool> continuation_temperature(const Frontier& frontier,
                                                     int depth) const;
    bool minimum_depth_pending(std::optional<int> depth = std::nullopt) const;
    bool extension_limit_reached(int count) const;
    double path_temperature_cost(double weight, bool is_tactical, int count,
                                 double temperature = 1.0) const;
    bool temperature_exhausted(Board& board, int turn, double temperature, int count,
                               bool blocked = false, int extension_count = 0,
                               std::optional<int> depth = std::nullopt);
    static double step_quality(double w, const std::vector<double>& cand_ws);
    std::vector<WeightedBranch> prune_branches(const std::vector<WeightedBranch>& branches) const;

    // ---------- 缓存、树与续推（保留公开以便定向测试与 engine 检查） ----------
    TreeNodePtr position_node(const Board& board);
    TreeNodePtr remember_position(const Board& board,
                                  const std::vector<BranchStep>& branch);
    void normalize_subtree_weights(const TreeNodePtr& root, double denominator);
    void copy_cold_subtree(const TreeNodePtr& target, const TreeNodePtr& source);
    void save_tree_result(const TreeNodePtr& node, const ResultKey& key,
                          const RecursiveResult& result);
    bool store_cached_move(const TreeNodePtr& node, double score, int state,
                           int wins, int losses, int total, int main_player,
                           bool complete = true);
    std::optional<MoveResult> aggregate_cached_move(const TreeNodePtr& node,
                                                    int main_player);
    void refresh_node_contribution(const TreeNodePtr& node);
    void refresh_root_contribution_report(const std::vector<Ranked>& ranked);
    std::tuple<std::optional<double>, bool, int> subtree_contribution(
        const TreeNodePtr& node, double share) const;
    void activate_tactical_batch(const TreeNodePtr& node);
    std::vector<WeightedBranch> cache_edges(Board& board, const TreeNodePtr& node,
                                            int player,
                                            const std::vector<WeightedBranch>& items,
                                            double temperature, int main_player);
    std::vector<Edge> open_pending_root_batch(const TreeNodePtr& node);
    static std::vector<int> pending_state(const TreeNodePtr& node,
                                          std::vector<int> states);
    std::pair<std::string, WeightedPoints> tactical_result(Board& board, int player);
    std::vector<Candidate> candidate_points(Board& board, int player, int n = 5,
                                            int plies = 0);
    std::vector<Candidate> ordered_candidates(Board& board, int player,
                                              const WeightedPoints& points);
    double stale_result_score(Board& board, int player,
                              std::optional<int> turn = std::nullopt);
    double tactical_budget_score(Board& board, int turn, int score_player);
    double leaf_score_cached(Board& board, const std::vector<BranchStep>& branch,
                             const std::string& status, int player,
                             const std::vector<StepContext>& contexts);
    double cutoff_leaf(Board& board, const TreeNodePtr& node,
                       std::vector<BranchStep>& branch,
                       std::vector<StepContext>& contexts, int score_player, int turn,
                       double temperature, double path_weight,
                       bool before_move = false);
    std::optional<double> no_defense_leaf(Board& board, const TreeNodePtr& node,
                                          const std::vector<BranchStep>& branch,
                                          const std::vector<StepContext>& contexts,
                                          int score_player, int defender,
                                          double temperature, double path_weight);
    bool has_forcing_threat(int player) const;
    bool has_kill_points(const Board& board) const;
    double extension_score(const std::vector<StepContext>& contexts,
                           const TreeNode* node, int score_player) const;
    std::unordered_set<int> active_threat_points(Board& board, int player);
    bool d34_is_defensible(Board& board, int r, int c, int player);
    StepContext make_ctx(Board& board, int player, int main_player, double w,
                         const std::vector<double>& cand_ws,
                         const std::vector<Candidate>& cand_pts, bool tactical,
                         double temp, int depth);
    int tactical_count_of(const std::vector<StepContext>& contexts,
                          const TreeNode* node = nullptr) const;
    int advance_tactical_count(int count, bool is_tactical) const;
    void prepare_extension_step(StepContext& context, Board& board, int player,
                                double temperature, bool tactical,
                                const std::array<int, 3>& previous);
    void finish_extension_step(StepContext& context, Board& board, int player,
                               bool already_won = false);
    void store_proven_move(const TreeNodePtr& node, int winner, int main_player);
    std::vector<Ranked> proven_rows(int player, const WeightedPoints& points);
    void save_extension_state(const TreeNodePtr& node, const StepContext& context);
    void update_frontier(const TreeNodePtr& node,
                         std::optional<double> score = std::nullopt,
                         std::optional<int> state = std::nullopt);
    void remember_frontier(const TreeNodePtr& node, int player, double temperature,
                           double path_weight, bool before_move = false, int depth = 0,
                           std::optional<double> score = std::nullopt, int state = 0,
                           bool terminal = false);
    double resume_temperature(const TreeNodePtr& node, int player,
                              double temperature, int depth, bool before_move = false);
    bool resume_blocked(const TreeNodePtr& node, int player,
                        bool before_move = false) const;

    struct RootPass {
        std::string mode = "full";
        std::unordered_map<PathKey, RecursiveResult, PathKeyHash> proof;
        std::unordered_map<PathKey, RecursiveResult, PathKeyHash> complete;
        std::unordered_map<MemoLeafKey, double, MemoLeafKeyHash> leaves;
        std::unordered_set<PathKey, PathKeyHash> incomplete;
        std::unordered_set<PathKey, PathKeyHash> partial_roots;
        std::vector<bool> stack;
        std::optional<Point> root;
        bool memo_leaves = false;
        double t0 = 160.0;
    };

    struct ColdEntry {
        RecursiveResult value;
        TreeNodePtr source;
    };

    void begin_search_cache(Board& board, bool trace = false);
    void mark_state_cut(const TreeNodePtr& node, const std::string& reason);
    std::optional<MoveResult> continue_cached_move(
        Board& board, const TreeNodePtr& node, int main_player,
        std::vector<BranchStep>& branch, std::vector<StepContext>& contexts,
        double temperature, double path_weight);
    void walk_cached_edges(Board& board, const TreeNodePtr& node, int main_player,
                           std::vector<BranchStep>& branch,
                           std::vector<StepContext>& contexts);
    void expand_cached_leaf(Board& board, const TreeNodePtr& node, int main_player,
                            double temperature, double path_weight,
                            std::vector<BranchStep>& branch,
                            std::vector<StepContext>& contexts);
    std::vector<Ranked> competition_rows(Board& board, int player);
    std::vector<Ranked> rank_candidates_impl(Board& board, WeightedPoints points,
                                             int player, bool trace,
                                             bool complete_scores,
                                             std::optional<double> temperature);
    std::vector<Ranked> rank_candidates_pass(Board& board, WeightedPoints points,
                                             int player, bool trace);
    RecursiveResult recursive(Board& board, int player, int opp, int main_player,
                              double temp, std::vector<BranchStep>& branch,
                              std::vector<StepContext>& ctx_branch,
                              std::unordered_map<PathKey, RecursiveResult, PathKeyHash>& cache,
                              bool trace = false, int indent = 0, double path_w = 1.0);
    RecursiveResult recursive_impl(Board& board, int player, int opp, int main_player,
                                   double temp, std::vector<BranchStep>& branch,
                                   std::vector<StepContext>& ctx_branch,
                                   std::unordered_map<PathKey, RecursiveResult, PathKeyHash>& cache,
                                   bool trace = false, int indent = 0, double path_w = 1.0);
    std::vector<Ranked> rank_candidates_impl_trace(
        Board& board, const WeightedPoints& points, int player, bool trace,
        bool complete_scores);
    int tactical_count_for_node(const TreeNodePtr& node) const;
    void set_leaf_turn(std::optional<int> turn) { leaf_turn_ = turn; }

    // ---------- 公开可检查状态 ----------
    TreeNodePtr tree_root;
    CacheStats cache_stats;
    std::optional<RootContributionReport> root_contribution_report;
    std::optional<std::string> last_temperature_kind;
    std::optional<double> cold_temperature;
    std::int64_t tree_epoch = 0;
    std::optional<std::string> tree_signature;
    bool reuse_active = false;
    double cache_credit = 64.0;

private:
    Search& search_;
    std::shared_ptr<const TreeNode> assist_root_;
    void import_assist_children(const TreeNodePtr& node, int player);
    // Per root pass, shared by both colors. Never charge read-only hits.
    int tactical_work_left_ = 0;
    int discovery_left_ = 0;
    // 当前分支剩余的冲四前缀，不写入同盘共享候选。
    VcfPlan forced_line_;
    VcfPlan available_lines_;
    VcfPlan root_relief_;
    std::optional<PosKey> root_relief_key_;
    int root_relief_player_ = 0;
    struct LineScope {
        DeepSearch& owner;
        VcfPlan forced, available;
        LineScope(DeepSearch& ds, const Point& move)
            : owner(ds), forced(ds.forced_line_), available(ds.available_lines_) {
            const auto& lines = forced ? forced : available;
            owner.forced_line_.reset();
            owner.available_lines_.reset();
            if (lines && lines->moves.count(move))
                owner.forced_line_ = lines->moves.at(move);
        }
        ~LineScope() {
            owner.forced_line_ = forced;
            owner.available_lines_ = available;
        }
    };
    std::unique_ptr<CompetitionClock> competition_;
    bool competition_enabled_ = false;
    std::optional<RootPass> root_pass_;
    std::optional<int> leaf_turn_;
    std::optional<RootVcf> root_vcf_;
    std::optional<PosKey> pending_verified_key_;
    std::optional<std::unordered_map<ColdKey, ColdEntry, ColdKeyHash>> cold_results_;
    std::unordered_map<PosKey, TreeNodePtr, PosKeyHash> cache_positions_;
    std::unordered_map<PathKey, TreeNodePtr, PathKeyHash> cache_paths_;
    std::int64_t state_cut_serial_ = 0;
};

}  // namespace gomoku
