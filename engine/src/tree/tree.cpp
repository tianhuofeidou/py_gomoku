#include "tree/tree.hpp"
#include "engine/cancellation.hpp"

#include "leaf/leaf.hpp"
#include "ordinary/ordinary.hpp"
#include "state/state.hpp"
#include "tactical/tactical.hpp"
#include "utils/utils.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <exception>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace gomoku {
namespace {

template <class F>
struct ScopeExit {
    F fn;
    explicit ScopeExit(F f) : fn(std::move(f)) {}
    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;
    ScopeExit(ScopeExit&& other) noexcept : fn(std::move(other.fn)) {}
    ~ScopeExit() { fn(); }
};

template <class F>
ScopeExit<F> make_scope_exit(F fn) {
    return ScopeExit<F>(std::move(fn));
}

std::size_t hash_combine(std::size_t seed, std::size_t value) noexcept {
    seed ^= value + 0x9e3779b97f4a7c15ULL + (seed << 6U) + (seed >> 2U);
    return seed;
}

template <class T>
std::size_t hash_value_of(const T& value) noexcept {
    return std::hash<T>{}(value);
}

int move_code(int r, int c, int player) {
    return ((r * SIZE + c) << 2) | (player & 3);
}

int point_code(int r, int c) {
    return r * SIZE + c;
}

PathKey move_path_key(const std::vector<BranchStep>& branch) {
    PathKey path;
    path.reserve(branch.size());
    for (const auto& step : branch) path.push_back(move_code(step.r, step.c, step.player));
    return path;
}

PathKey point_path_key(const std::vector<BranchStep>& branch) {
    PathKey path;
    path.reserve(branch.size());
    for (const auto& step : branch) path.push_back(point_code(step.r, step.c));
    return path;
}

MoveKey move_key(int r, int c, int player) { return MoveKey{r, c, player}; }
MoveKey move_key(const Edge& edge) { return MoveKey{edge.r, edge.c, edge.player}; }
MoveKey move_key(const BranchStep& step) { return MoveKey{step.r, step.c, step.player}; }

bool contains_point(const WeightedPoints& points, int r, int c) {
    for (const auto& item : points) {
        if (item.first.first == r && item.first.second == c) return true;
    }
    return false;
}

double weight_for(const WeightedPoints& points, int r, int c, double fallback = 60.0) {
    for (const auto& item : points) {
        if (item.first.first == r && item.first.second == c) return item.second;
    }
    return fallback;
}

bool edges_equal(const std::vector<Edge>& a, const std::vector<Edge>& b) {
    return a == b;
}

// ---------------------------------------------------------------------------
// 同伴接口适配：隔离 Search 字段命名差异，只读取/更新状态表、journal 与档位。
// 若 state 线提供与 Python 同名的公开成员（sb/sw、on_move/restore、_gear_context），
// 这些分支会直接命中；其余分支为接口协商缺口，集中列在 HANDOFF.md。
// ---------------------------------------------------------------------------

template <class S>
int subclass_at_impl(S& s, int player, int r, int c) {
    if constexpr (requires { s.subclass(player, r, c); }) {
        return s.subclass(player, r, c);
    } else if constexpr (requires { s.subclass_at(player, r, c); }) {
        return s.subclass_at(player, r, c);
    } else if constexpr (requires { s._sub_at(player, r, c); }) {
        return s._sub_at(player, r, c);
    } else if constexpr (requires { s.get_subclass(player, r, c); }) {
        return s.get_subclass(player, r, c);
    } else if constexpr (requires { s.sb[r][c]; s.sw[r][c]; }) {
        return player == BLACK ? s.sb[r][c] : s.sw[r][c];
    } else if constexpr (requires { s.state(player, r, c); }) {
        return s.state(player, r, c);
    } else {
        return 17;
    }
}

template <class T>
GearContext to_gear_context_impl(const T& v) {
    if constexpr (requires { std::get<0>(v); std::get<1>(v); std::get<2>(v); std::get<3>(v); }) {
        return GearContext{static_cast<int>(std::get<0>(v)), static_cast<int>(std::get<1>(v)),
                           static_cast<int>(std::get<2>(v)), static_cast<int>(std::get<3>(v))};
    } else if constexpr (requires { v[0]; v[1]; v[2]; v[3]; }) {
        return GearContext{static_cast<int>(v[0]), static_cast<int>(v[1]),
                           static_cast<int>(v[2]), static_cast<int>(v[3])};
    } else if constexpr (requires {
                             v.black_gear; v.white_gear; v.black_progress; v.white_progress;
                         }) {
        return GearContext{v.black_gear, v.white_gear, v.black_progress, v.white_progress};
    } else if constexpr (requires { v.black; v.white; }) {
        return GearContext{static_cast<int>(v.black), static_cast<int>(v.white), 0, 0};
    } else {
        return GearContext{};
    }
}

template <class S>
GearContext gear_context_impl(S& s) {
    if constexpr (requires { s._gear_context(); }) {
        return to_gear_context_impl(s._gear_context());
    } else if constexpr (requires { s.gear_context(); }) {
        return to_gear_context_impl(s.gear_context());
    } else if constexpr (requires {
                             s.gear[BLACK]; s.gear[WHITE];
                             s.gear_progress[BLACK]; s.gear_progress[WHITE];
                         }) {
        return GearContext{static_cast<int>(s.gear[BLACK]), static_cast<int>(s.gear[WHITE]),
                           static_cast<int>(s.gear_progress[BLACK]),
                           static_cast<int>(s.gear_progress[WHITE])};
    } else {
        return GearContext{};
    }
}

template <class S>
auto make_journal_impl(S& s) {
    if constexpr (requires { typename S::Journal; }) {
        return typename S::Journal{};
    } else if constexpr (requires { typename S::MoveJournal; }) {
        return typename S::MoveJournal{};
    } else if constexpr (requires { s.make_journal(); }) {
        return s.make_journal();
    } else if constexpr (requires { s.new_journal(); }) {
        return s.new_journal();
    } else {
        struct EmptyJournal {};
        return EmptyJournal{};
    }
}

template <class S, class J>
void call_on_move_impl(S& s, Board& board, int r, int c, int player, J& journal) {
    if constexpr (requires { s.on_move(board, r, c, player, journal, false); }) {
        s.on_move(board, r, c, player, journal, false);
    } else if constexpr (requires { s.on_move(board, r, c, player, &journal, false); }) {
        s.on_move(board, r, c, player, &journal, false);
    } else if constexpr (requires { s.on_move(board, r, c, player, journal); }) {
        s.on_move(board, r, c, player, journal);
    } else if constexpr (requires { s.on_move(board, r, c, player, &journal); }) {
        s.on_move(board, r, c, player, &journal);
    } else if constexpr (requires { s.on_move(board, r, c, player); }) {
        s.on_move(board, r, c, player);
    } else {
        static_assert(sizeof(S) == 0,
                      "Search::on_move signature not supported by tree adapter");
    }
}

template <class S, class J>
void call_restore_impl(S& s, J& journal) {
    if constexpr (requires { s.restore(journal); }) {
        s.restore(journal);
    } else if constexpr (requires { s.restore(&journal); }) {
        s.restore(&journal);
    } else if constexpr (requires { s.undo(journal); }) {
        s.undo(journal);
    } else if constexpr (requires { s.undo_move(journal); }) {
        s.undo_move(journal);
    } else {
        static_assert(sizeof(S) == 0,
                      "Search::restore signature not supported by tree adapter");
    }
}

template <class S, class F>
void with_simulated_move(S& s, Board& board, int r, int c, int player, F&& body) {
    auto journal = make_journal_impl(s);
    board[r][c] = player;
    try {
        call_on_move_impl(s, board, r, c, player, journal);
        body();
    } catch (...) {
        try {
            call_restore_impl(s, journal);
        } catch (...) {
            board[r][c] = EMPTY;
            throw;
        }
        board[r][c] = EMPTY;
        throw;
    }
    try {
        call_restore_impl(s, journal);
    } catch (...) {
        board[r][c] = EMPTY;
        throw;
    }
    board[r][c] = EMPTY;
}

void set_vcf_deadline_impl(Search& s, std::optional<double> deadline) {
    using Clock = std::chrono::steady_clock;
    std::optional<Clock::time_point> point;
    if (deadline) point = Clock::time_point(std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(*deadline)));
    s.vcf_deadline = point;
}

template <class S>
bool d34_is_defensible_impl(S& s, Board& board, int r, int c, int player) {
    if constexpr (requires { s._d34_is_defensible(board, r, c, player); }) {
        return static_cast<bool>(s._d34_is_defensible(board, r, c, player));
    } else if constexpr (requires { s.d34_is_defensible(board, r, c, player); }) {
        return static_cast<bool>(s.d34_is_defensible(board, r, c, player));
    } else if constexpr (requires { d34_is_defensible(s, board, r, c, player); }) {
        return static_cast<bool>(d34_is_defensible(s, board, r, c, player));
    } else {
        return false;
    }
}

std::optional<Point> defense_fallback_impl(Search& search, Board& board, int player,
                                           const std::string& reason) {
    const int other = 3 - player;
    auto grade_ok = [&](int grade) {
        if (reason == "opp-vcf") return grade == 1 || grade == 2 || grade == 3;
        return grade == 4;
    };
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] != EMPTY) continue;
            if (grade_ok(subclass_at_impl(search, other, r, c))) return Point{r, c};
        }
    }
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] == EMPTY) return Point{r, c};
        }
    }
    return std::nullopt;
}

const char* kStateWinName = "必胜";
const char* kStateExistsWinName = "存在必胜";
const char* kStateNoneName = "无";
const char* kStateExistsLoseName = "存在必败";
const char* kStateLoseName = "必败";

}  // namespace

// ===========================================================================
// Hash / key helpers
// ===========================================================================

std::size_t PosKeyHash::operator()(const PosKey& key) const noexcept {
    std::size_t seed = 0;
    for (auto v : key.black) seed = hash_combine(seed, hash_value_of(v));
    for (auto v : key.white) seed = hash_combine(seed, hash_value_of(v));
    return seed;
}

std::size_t MoveKeyHash::operator()(const MoveKey& key) const noexcept {
    std::size_t seed = hash_value_of(key.r);
    seed = hash_combine(seed, hash_value_of(key.c));
    seed = hash_combine(seed, hash_value_of(key.player));
    return seed;
}

std::size_t GearContextHash::operator()(const GearContext& gear) const noexcept {
    std::size_t seed = hash_value_of(gear.black_gear);
    seed = hash_combine(seed, hash_value_of(gear.white_gear));
    seed = hash_combine(seed, hash_value_of(gear.black_progress));
    seed = hash_combine(seed, hash_value_of(gear.white_progress));
    return seed;
}

std::size_t CandidateKeyHash::operator()(const CandidateKey& key) const noexcept {
    std::size_t seed = hash_value_of(key.player);
    seed = hash_combine(seed, GearContextHash{}(key.gear));
    return seed;
}

std::size_t LeafValueKeyHash::operator()(const LeafValueKey& key) const noexcept {
    std::size_t seed = hash_value_of(key.status);
    seed = hash_combine(seed, hash_value_of(key.player));
    seed = hash_combine(seed, hash_value_of(key.leaf_turn));
    seed = hash_combine(seed, GearContextHash{}(key.gear));
    seed = hash_combine(seed, hash_value_of(key.tactical_count));
    for (int v : key.extension_state) seed = hash_combine(seed, hash_value_of(v));
    return seed;
}

std::size_t ResultKeyHash::operator()(const ResultKey& key) const noexcept {
    std::size_t seed = hash_value_of(key.player);
    seed = hash_combine(seed, hash_value_of(key.main_player));
    seed = hash_combine(seed, hash_value_of(key.temperature));
    seed = hash_combine(seed, hash_value_of(key.path_weight));
    seed = hash_combine(seed, GearContextHash{}(key.gear));
    seed = hash_combine(seed, hash_value_of(key.tactical_count));
    for (int v : key.extension_state) seed = hash_combine(seed, hash_value_of(v));
    seed = hash_combine(seed, hash_value_of(key.min_remaining));
    return seed;
}

std::size_t ColdKeyHash::operator()(const ColdKey& key) const noexcept {
    std::size_t seed = PosKeyHash{}(key.board);
    seed = hash_combine(seed, hash_value_of(key.player));
    seed = hash_combine(seed, hash_value_of(key.opp));
    seed = hash_combine(seed, hash_value_of(key.main_player));
    seed = hash_combine(seed, hash_value_of(key.temperature));
    seed = hash_combine(seed, hash_value_of(key.path_weight));
    seed = hash_combine(seed, hash_value_of(key.depth));
    seed = hash_combine(seed, GearContextHash{}(key.gear));
    seed = hash_combine(seed, hash_value_of(key.t0));
    seed = hash_combine(seed, hash_value_of(key.tactical_count));
    for (int v : key.extension_state) seed = hash_combine(seed, hash_value_of(v));
    return seed;
}

std::size_t PathKeyHash::operator()(const PathKey& key) const noexcept {
    std::size_t seed = key.size();
    for (int v : key) seed = hash_combine(seed, hash_value_of(v));
    return seed;
}

std::size_t MemoLeafKeyHash::operator()(const MemoLeafKey& key) const noexcept {
    std::size_t seed = PathKeyHash{}(key.branch);
    seed = hash_combine(seed, LeafValueKeyHash{}(key.value_key));
    return seed;
}

// ===========================================================================
// Clock / guard
// ===========================================================================

CompetitionClock::CompetitionClock(double started, double seconds) {
    settle_at_ = started + std::max(0.0, seconds - 2.0);
    return_at_ = started + std::max(0.0, seconds - 0.2);
}

bool CompetitionClock::settling() const {
    const double now = DeepSearch::monotonic_now();
    if (now >= return_at_) throw ReturnMove{};
    return now >= settle_at_;
}

CompetitionGuard::CompetitionGuard(DeepSearch& owner, double started, double seconds)
    : owner_(&owner) {
    owner_->begin_competition_turn(started, seconds);
    clock_ = owner_->competition();
}

CompetitionGuard::~CompetitionGuard() {
    if (owner_ != nullptr) owner_->end_competition_turn();
}

CompetitionGuard::CompetitionGuard(CompetitionGuard&& other) noexcept
    : owner_(other.owner_), clock_(other.clock_) {
    other.owner_ = nullptr;
    other.clock_ = nullptr;
}

CompetitionGuard& CompetitionGuard::operator=(CompetitionGuard&& other) noexcept {
    if (this == &other) return *this;
    if (owner_ != nullptr) owner_->end_competition_turn();
    owner_ = other.owner_;
    clock_ = other.clock_;
    other.owner_ = nullptr;
    other.clock_ = nullptr;
    return *this;
}

CompetitionClock& CompetitionGuard::clock() {
    if (clock_ == nullptr) throw std::logic_error("competition clock unavailable");
    return *clock_;
}

const CompetitionClock& CompetitionGuard::clock() const {
    if (clock_ == nullptr) throw std::logic_error("competition clock unavailable");
    return *clock_;
}

// ===========================================================================
// DeepSearch basics
// ===========================================================================

DeepSearch::DeepSearch(Search& search) : search_(search) { clear_search_cache(); }

DeepSearch::~DeepSearch() = default;

double DeepSearch::monotonic_now() {
    if (monotonic_override) return monotonic_override();
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

void DeepSearch::clear_search_cache() {
    assist_root_.reset();
    reuse_active = false;
    tree_root.reset();
    tree_signature.reset();
    tree_epoch = 0;
    state_cut_serial_ = 0;
    cache_positions_.clear();
    cache_paths_.clear();
    cold_results_.reset();
    pending_verified_key_.reset();
    root_contribution_report.reset();
    cache_stats = CacheStats{};
}

int DeepSearch::merge_fatal_states(const std::vector<int>& child_states) {
    if (child_states.empty()) return STATE_NONE;
    bool any_win = false;
    bool all_lose = true;
    for (int state : child_states) {
        const int hard = state_forced(state);
        if (hard == STATE_WIN) any_win = true;
        if (hard != STATE_LOSE) all_lose = false;
    }
    if (any_win) return STATE_WIN;
    if (all_lose) return STATE_LOSE;
    return STATE_NONE;
}

int DeepSearch::merge_child_states(const std::vector<int>& child_states,
                                   const std::vector<int>& grandchild_states) {
    if (child_states.empty()) return STATE_NONE;
    bool any_child_win = false;
    bool all_child_lose = true;
    bool any_child_lose = false;
    for (int state : child_states) {
        if (state == STATE_WIN) any_child_win = true;
        if (state != STATE_LOSE) all_child_lose = false;
        if (state == STATE_LOSE) any_child_lose = true;
    }
    if (any_child_win) return STATE_LOSE;
    if (all_child_lose) return STATE_WIN;
    for (int state : grandchild_states) {
        if (state == STATE_LOSE) return STATE_EXISTS_LOSE;
    }
    if (any_child_lose) return STATE_EXISTS_WIN;
    return STATE_NONE;
}

int DeepSearch::flip_state(int state) {
    return (state == STATE_WIN || state == STATE_LOSE) ? -state : 0;
}

int DeepSearch::state_forced(int state) {
    return (state == STATE_WIN || state == STATE_LOSE) ? state : 0;
}

std::string DeepSearch::state_child_state(int state) {
    if (state == STATE_EXISTS_WIN) return "exists_win";
    if (state == STATE_EXISTS_LOSE) return "exists_lose";
    return "none";
}

std::string DeepSearch::state_name(int state) {
    switch (state) {
        case STATE_WIN: return kStateWinName;
        case STATE_EXISTS_WIN: return kStateExistsWinName;
        case STATE_EXISTS_LOSE: return kStateExistsLoseName;
        case STATE_LOSE: return kStateLoseName;
        case STATE_NONE:
        default: return kStateNoneName;
    }
}

int DeepSearch::state_order(int state) {
    switch (state) {
        case STATE_WIN: return 4;
        case STATE_EXISTS_WIN: return 3;
        case STATE_EXISTS_LOSE: return 1;
        case STATE_LOSE: return 0;
        case STATE_NONE:
        default: return 2;
    }
}

std::pair<int, double> DeepSearch::pick_key_state(int state, double score) {
    return {state_order(state), score};
}

double DeepSearch::fatal_ratio(int n_win, int n_lose, int n_total) {
    if (n_total <= 0) return 0.0;
    return (static_cast<double>(n_win) - static_cast<double>(n_lose))
         / static_cast<double>(n_total);
}

double DeepSearch::weighted_average(const std::vector<std::pair<double, double>>& items) {
    double total = 0.0;
    for (const auto& item : items) total += item.first;
    if (total <= 0.0) return 0.0;
    double value = 0.0;
    for (const auto& item : items) value += (item.first / total) * item.second;
    return value;
}

double DeepSearch::hard_score(int state, int mover, int score_player, double fallback) const {
    if (state_forced(state) == 0) return fallback;
    if ((mover != BLACK && mover != WHITE)
        || (score_player != BLACK && score_player != WHITE)) {
        throw std::invalid_argument("硬态评分缺少明确落子方/主评分方");
    }
    return WIN_SCORE * static_cast<double>(state)
         * (mover == score_player ? 1.0 : -1.0);
}

Ranked DeepSearch::candidate_result(int r, int c, double score, int state, double ratio) {
    if (state_forced(state) != 0) score = WIN_SCORE * static_cast<double>(state);
    Ranked row{};
    row.r = r;
    row.c = c;
    row.score = score;
    row.score_complete = true;
    row.state = state;
    row.state_name = state_name(state);
    row.child_state = state_child_state(state);
    row.forced = state_forced(state);
    row.fatal_ratio = ratio;
    return row;
}

std::vector<Ranked> DeepSearch::sort_ranked(std::vector<Ranked> rows) {
    std::stable_sort(rows.begin(), rows.end(), [](const Ranked& a, const Ranked& b) {
        return pick_key_state(a.state, a.score) > pick_key_state(b.state, b.score);
    });
    return rows;
}

PosKey DeepSearch::position_key(const Board& board) {
    PosKey key{};
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            const int cell = board[r][c];
            if (cell == EMPTY) continue;
            const int index = r * SIZE + c;
            const int word = index / 64;
            const std::uint64_t bit = 1ULL << (index % 64);
            if (cell == BLACK) key.black[word] |= bit;
            else if (cell == WHITE) key.white[word] |= bit;
        }
    }
    return key;
}

bool DeepSearch::check_win(const Board& board, int r, int c, int player) {
    return gomoku::check_win(board, r, c, player);
}

double DeepSearch::dt(double w) {
    const double x = std::max(0.0, w) / DT_SCALE;
    return DT_N + DT_M / (1.0 + std::pow(x, DT_POW));
}

TreeNodePtr DeepSearch::new_tree_node(const PosKey& key) {
    auto node = std::make_shared<TreeNode>();
    node->board = key;
    node->pos = std::make_shared<PosCaches>();
    return node;
}

double DeepSearch::initial_temperature() const {
    return cold_temperature.has_value() ? *cold_temperature : T0;
}

std::string DeepSearch::reuse_signature() const {
    std::ostringstream out;
    out << std::setprecision(17);
    auto add = [&](const char* name, auto value) { out << name << '=' << value << ';'; };
    add("T0", T0);
    add("DT_M", DT_M);
    add("DT_SCALE", DT_SCALE);
    add("DT_POW", DT_POW);
    add("DT_N", DT_N);
    add("MIN_SEARCH_PLIES", MIN_SEARCH_PLIES);
    add("CAND_N_FULL", CAND_N_FULL);
    add("CAND_N_ORDINARY", CAND_N_ORDINARY);
    add("TACTICAL_BATCH_SIZE", TACTICAL_BATCH_SIZE);
    add("OPENING_COLD_T0", OPENING_COLD_T0);
    add("MIDDLE_COLD_T0", MIDDLE_COLD_T0);
    add("TACTICAL_FREE_PLIES", TACTICAL_FREE_PLIES.has_value() ? *TACTICAL_FREE_PLIES : -1);
    add("TACTICAL_FREE_NONE", TACTICAL_FREE_PLIES.has_value() ? 0 : 1);
    add("TACTICAL_EXTENSION_PLIES",
        TACTICAL_EXTENSION_PLIES.has_value() ? *TACTICAL_EXTENSION_PLIES : -1);
    add("TACTICAL_EXTENSION_NONE",
        TACTICAL_EXTENSION_PLIES.has_value() ? 0 : 1);
    add("TACTICAL_THREAT_VALUE", TACTICAL_THREAT_VALUE);
    add("TACTICAL_THREAT_CLAMP", TACTICAL_THREAT_CLAMP);
    add("TACTICAL_STAGE_PLIES", TACTICAL_STAGE_PLIES);
    for (double c : TACTICAL_COSTS) add("TACTICAL_COST", c);
    add("WIN_SCORE", WIN_SCORE);
    add("PRUNE_W", PRUNE_W);
    add("CONTINUE_W_MIN", CONTINUE_W_MIN);
    add("CONTINUE_BASE", CONTINUE_BASE);
    add("CONTINUE_HALF_DEPTH", CONTINUE_HALF_DEPTH);
    add("HIGH_THREAT_SCORE", HIGH_THREAT_SCORE);
    add("KILL_VALUE_WIN", KILL_VALUE_WIN);
    add("KILL_VALUE_STRONG", KILL_VALUE_STRONG);
    add("KILL_VALUE_STRONG_OPP", KILL_VALUE_STRONG_OPP);
    add("KILL_VALUE_WEAK", KILL_VALUE_WEAK);
    add("KILL_VALUE_WEAK_OPP", KILL_VALUE_WEAK_OPP);
    add("KILL_VALUE_WIN_OPP", KILL_VALUE_WIN_OPP);
    add("LEAF_TAX_R", LEAF_TAX_R);
    add("LEAF_TAX_S", LEAF_TAX_S);
    add("competition", competition_ != nullptr ? 1 : 0);
    return out.str();
}

std::array<int, 3> DeepSearch::extension_state_of(const StepContext& context) {
    return context.extension_state;
}

std::array<int, 3> DeepSearch::extension_state(
    const std::vector<StepContext>& contexts, const TreeNode* node) const {
    if (!contexts.empty()) return extension_state_of(contexts.back());
    if (node != nullptr) return node->extension_state;
    return {0, 0, 0};
}

ResultKey DeepSearch::result_key(int player, int main_player, double temperature,
                                 double path_weight, int tactical_count,
                                 const std::array<int, 3>& extension,
                                 std::optional<int> depth) const {
    ResultKey key{};
    key.player = player;
    key.main_player = main_player;
    key.temperature = temperature;
    key.path_weight = path_weight;
    key.gear = gear_context_impl(search_);
    key.tactical_count = tactical_count;
    key.extension_state = extension;
    key.min_remaining = depth.has_value()
        ? std::max(0, MIN_SEARCH_PLIES - *depth) : 0;
    return key;
}

std::optional<ColdKey> DeepSearch::cold_result_key(
    const Board& board, int player, int opp, int main_player, double temperature,
    double path_weight, int depth, int tactical_count,
    const std::array<int, 3>& extension) const {
    if (forced_line_ || !cold_results_.has_value()) return std::nullopt;
    if (root_pass_.has_value() && root_pass_->mode != "full") return std::nullopt;
    ColdKey key{};
    key.board = position_key(board);
    key.player = player;
    key.opp = opp;
    key.main_player = main_player;
    key.temperature = temperature;
    key.path_weight = path_weight;
    key.depth = depth;
    key.gear = gear_context_impl(search_);
    key.t0 = root_pass_.has_value() ? root_pass_->t0 : initial_temperature();
    key.tactical_count = tactical_count;
    key.extension_state = extension;
    return key;
}

bool DeepSearch::minimum_depth_pending(std::optional<int> depth) const {
    const int limit = MIN_SEARCH_PLIES;
    if (limit < 0 || limit > SIZE * SIZE) {
        throw std::invalid_argument("MIN_SEARCH_PLIES须为0..225的整数");
    }
    return depth.has_value() && *depth < limit;
}

bool DeepSearch::extension_limit_reached(int count) const {
    if (!TACTICAL_EXTENSION_PLIES.has_value()) return false;
    const int limit = *TACTICAL_EXTENSION_PLIES;
    if (limit < 0) {
        throw std::invalid_argument("TACTICAL_EXTENSION_PLIES须为None或非负整数");
    }
    return count >= limit;
}

int DeepSearch::advance_tactical_count(int count, bool is_tactical) const {
    if (!TACTICAL_FREE_PLIES.has_value()) return 0;
    return count + (is_tactical ? 1 : 0);
}

int DeepSearch::tactical_count_of(const std::vector<StepContext>& contexts,
                                  const TreeNode* node) const {
    if (!TACTICAL_FREE_PLIES.has_value()) return 0;
    if (!contexts.empty()) return contexts.back().tactical_count;
    return node != nullptr ? node->tactical_count : 0;
}

int DeepSearch::tactical_count_for_node(const TreeNodePtr& node) const {
    return tactical_count_of({}, node.get());
}

double DeepSearch::path_temperature_cost(double weight, bool is_tactical, int count,
                                         double temperature) const {
    auto temperature_cost = [&](bool tactical) {
        return tactical ? 0.0 : dt(weight);
    };
    if (!is_tactical) return temperature_cost(false);
    if (temperature <= 0.0) return temperature_cost(true);
    if (!TACTICAL_FREE_PLIES.has_value()) return temperature_cost(true);
    const int free = *TACTICAL_FREE_PLIES;
    if (free < 0) throw std::invalid_argument("TACTICAL_FREE_PLIES须为None或非负整数");
    if (count < free) return 0.0;
    if (TACTICAL_STAGE_PLIES <= 0 || TACTICAL_COSTS.empty()) {
        throw std::invalid_argument("TACTICAL_STAGE_PLIES/TACTICAL_COSTS无效");
    }
    const int stage = std::min((count - free) / TACTICAL_STAGE_PLIES,
                               static_cast<int>(TACTICAL_COSTS.size()) - 1);
    return TACTICAL_COSTS[static_cast<std::size_t>(stage)];
}

double DeepSearch::step_quality(double w, const std::vector<double>& cand_ws) {
    double top = 0.0;
    if (!cand_ws.empty()) top = *std::max_element(cand_ws.begin(), cand_ws.end());
    if (top <= 0.0) return 1.0;
    return std::min(1.0, w / top);
}

std::vector<WeightedBranch> DeepSearch::prune_branches(
    const std::vector<WeightedBranch>& branches) const {
    if (branches.empty()) return {};
    double total = 0.0;
    for (const auto& branch : branches) total += branch.path_weight;
    if (total <= 0.0) return branches;
    std::vector<WeightedBranch> kept;
    for (const auto& branch : branches) {
        if (branch.path_weight >= PRUNE_W) kept.push_back(branch);
    }
    if (kept.empty()) {
        auto best = std::max_element(branches.begin(), branches.end(),
            [](const WeightedBranch& a, const WeightedBranch& b) {
                return a.path_weight < b.path_weight;
            });
        if (best != branches.end()) kept.push_back(*best);
    }
    return kept;
}

bool DeepSearch::temperature_exhausted(Board& board, int turn, double temperature,
                                       int count, bool blocked, int extension_count,
                                       std::optional<int> depth) {
    if (temperature > 0.0) return false;
    auto [reason, points] = tactical_result(board, turn);
    if (reason == "my-vct-proof") return false;
    if ((reason == "opp-vcf" || reason == "opp-d33") && points.empty()) return false;
    if (reason == "my-five" || reason == "my-vcf-proof") return false;
    if (extension_limit_reached(extension_count)) return true;
    if (!blocked && minimum_depth_pending(depth)) return false;
    if (!TACTICAL_FREE_PLIES.has_value()) return blocked || reason.empty();
    if (!TACTICAL_EXTENSION_PLIES.has_value()) {
        return blocked || reason.empty()
            || path_temperature_cost(100.0, true, count, 1.0) > 0.0;
    }
    return blocked || reason.empty();
}

bool DeepSearch::has_forcing_threat(int player) const {
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (subclass_at_impl(search_, player, r, c) <= 12) return true;
        }
    }
    return false;
}

bool DeepSearch::has_kill_points(const Board& board) const {
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] != EMPTY) continue;
            const int b = subclass_at_impl(search_, BLACK, r, c);
            const int w = subclass_at_impl(search_, WHITE, r, c);
            if ((b >= 0 && b <= 4) || (w >= 0 && w <= 4)) return true;
        }
    }
    return false;
}

bool DeepSearch::d34_is_defensible(Board& board, int r, int c, int player) {
    return d34_is_defensible_impl(search_, board, r, c, player);
}

std::unordered_set<int> DeepSearch::active_threat_points(Board& board, int player) {
    std::unordered_set<int> points;
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] != EMPTY) continue;
            const int grade = subclass_at_impl(search_, player, r, c);
            if (grade < 0 || grade > 4) continue;
            if (grade == 3 && d34_is_defensible(board, r, c, player)) continue;
            points.insert(point_code(r, c));
        }
    }
    return points;
}

void DeepSearch::prepare_extension_step(StepContext& context, Board& board, int player,
                                        double temperature, bool tactical,
                                        const std::array<int, 3>& previous) {
    context.extension_state = previous;
    if (TACTICAL_EXTENSION_PLIES.has_value() && temperature <= 0.0 && tactical
        && !extension_limit_reached(previous[0])) {
        context.extension_before = active_threat_points(board, player);
    }
}

void DeepSearch::finish_extension_step(StepContext& context, Board& board, int player,
                                       bool already_won) {
    // A turn-specific certificate closes this branch before discovery
    // consumes the shared budget or extension bookkeeping runs.
    if (already_won || tactical_proof(search_,3-player)) return;
    // All main-tree moves (including resumed edges) pass here. Tactical
    // verification uses Search::simulate directly and cannot re-enter this.
    const int allowance=std::min({discovery_left_,tactical_work_left_,32});
    if (allowance>0) {
        const auto update=discover_tactical_proofs(search_,board,allowance,2);
        cache_stats.discovery_nodes+=update.nodes;
        discovery_left_-=update.nodes;
        tactical_work_left_-=update.nodes;
    }
    if (!context.extension_before.has_value()) return;
    auto before = std::move(*context.extension_before);
    context.extension_before.reset();
    const auto now = active_threat_points(board, player);
    int created = 0;
    for (int point : now) {
        if (before.find(point) == before.end()) ++created;
    }
    int count = context.extension_state[0];
    int black = context.extension_state[1];
    int white = context.extension_state[2];
    context.extension_state = {count + 1,
                               black + (player == BLACK ? created : 0),
                               white + (player == WHITE ? created : 0)};
}

double DeepSearch::extension_score(const std::vector<StepContext>& contexts,
                                   const TreeNode* node, int score_player) const {
    const auto state = extension_state(contexts, node);
    const int difference = score_player == BLACK
        ? state[1] - state[2] : state[2] - state[1];
    const int clamped = std::max(-TACTICAL_THREAT_CLAMP,
                                 std::min(TACTICAL_THREAT_CLAMP, difference));
    return TACTICAL_THREAT_VALUE * static_cast<double>(clamped);
}

StepContext DeepSearch::make_ctx(Board& board, int player, int main_player, double w,
                                 const std::vector<double>& cand_ws,
                                 const std::vector<Candidate>& cand_pts, bool tactical,
                                 double temp, int depth) {
    StepContext ctx{};
    ctx.camp = player == main_player ? 1 : 0;
    ctx.move_w = w;
    ctx.cand_ws = cand_ws;
    ctx.cand_sub_ids.reserve(cand_pts.size());
    for (const auto& point : cand_pts) {
        ctx.cand_sub_ids.push_back(subclass_at_impl(search_, player, point.r, point.c));
    }
    ctx.temp = temp;
    ctx.depth = depth;
    ctx.kill = tactical ? 1 : 0;
    const GearContext gear = gear_context_impl(search_);
    ctx.gear = tactical ? 0 : (player == BLACK ? gear.black_gear : gear.white_gear);
    return ctx;
}

// ===========================================================================
// Tactical / ordinary / leaf bridges
// ===========================================================================

std::pair<std::string, WeightedPoints> DeepSearch::tactical_result(Board& board,
                                                                    int player) {
    available_lines_.reset();
    auto winning_move = [&]() -> std::optional<Point> {
        if (auto proof = tactical_proof(search_,player)) return proof->move;
        return {};
    };
    if (auto move = winning_move())
        return {"my-vct-proof", {{*move,100.0}}};
    if (forced_line_) {
        WeightedPoints moves;
        for (const auto& entry : forced_line_->moves) moves.emplace_back(entry.first, 100.0);
        return {"vcf-prefix", std::move(moves)};
    }
    TreeNodePtr node = position_node(board);
    // 前缀只沿选中的路径执行。普通局面缓存同时恢复候选和对应的证明树。
    if (root_relief_ && root_relief_player_ == player &&
        root_relief_key_ == position_key(board)) {
        available_lines_ = root_relief_;
    }
    auto with_relief = [&](std::pair<std::string, WeightedPoints> result) {
        if (available_lines_) {
            for (const auto& [move, next] : available_lines_->moves) {
                if (!contains_point(result.second, move.first, move.second))
                    result.second.emplace_back(move, 100.0);
            }
        }
        if (result.first=="opp-vcf" || result.first=="opp-d33") {
            for (const auto& line : tactical_reliefs(search_,player)) {
                if (!contains_point(result.second,line.move.first,line.move.second))
                    result.second.emplace_back(line.move,100.0);
            }
        }
        return result;
    };
    // A cached candidate list can outlive a suspended proof search.
    // Reuse the list and spend only the current turn's remaining allowance.
    auto finish = [&](std::pair<std::string,WeightedPoints> result) {
        if (node && node != tree_root && tactical_work_left_ > 0 &&
            (result.first == "opp-vcf" || result.first == "opp-d33") &&
            !result.second.empty() && !tactical_proof(search_,player) &&
            (result.first=="opp-d33" || search_.immediate_attacks(player).any() ||
             search_.promotions(player).all().any())) {
            const int allowance = std::min(tactical_work_left_,64);
            const auto start=std::chrono::steady_clock::now();
            const auto repair=refresh_tactical_proofs(search_,board,player,allowance,4);
            const int spent=int(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now()-start).count());
            int used=repair.nodes;
            if (!repair.repaired && used<allowance && spent<4)
                used+=vct_search(search_,board,player,allowance-used,4-spent).nodes;
            tactical_work_left_-=used;
            if (auto move = winning_move()) {
                available_lines_.reset();
                return std::pair<std::string,WeightedPoints>{"my-vct-proof", {{*move,100.0}}};
            }
        }
        return with_relief(std::move(result));
    };
    if (node != nullptr) {
        auto it = node->pos->tactical.find(player);
        if (it != node->pos->tactical.end()) {
            ++cache_stats.tactical_hits;
            const auto line = node->pos->relief.find(player);
            if (!available_lines_ && line != node->pos->relief.end())
                available_lines_ = line->second;
            return finish(it->second);
        }
    }
    std::pair<std::string, WeightedPoints> result;
    FourChains chains;
    VcfPlan local;
    if (root_vcf_ && player == root_vcf_->player && root_vcf_->key == position_key(board)) {
        result = {"my-vcf-proof", {{root_vcf_->point, 100.0}}};
    } else {
        result = gomoku::tactical_candidates(search_, board, player, false, &local, &chains);
        if (!available_lines_) available_lines_ = local;
    }
    // Cache recovered candidates before adding any path-specific prefix.
    // Re-reading this position must not repeat the same defense check.
    if (node && node != tree_root)
        recover_defenses(search_,board,player,result.first,result.second);
    if (node != nullptr && (chains.complete || chains.state == VcfState::Win)) {
        ++cache_stats.tactical_misses;
        if (local) node->pos->relief[player] = local;
        else node->pos->relief.erase(player);
        node->pos->tactical[player] = result;
    }
    return finish(std::move(result));
}

std::vector<Candidate> DeepSearch::ordered_candidates(Board& board, int player,
                                                      const WeightedPoints& points) {
    std::vector<Candidate> out;
    out.reserve(points.size());
    for (const auto& item : points) {
        out.push_back(Candidate{item.first.first, item.first.second, item.second});
    }
    auto [reason, tactical] = tactical_result(board, player);
    if (!reason.empty()) {
        std::map<Point, int> order;
        for (std::size_t i = 0; i < tactical.size(); ++i) {
            if (!order.count(tactical[i].first)) {
                order[tactical[i].first] = static_cast<int>(i);
            }
        }
        const int fallback = static_cast<int>(order.size());
        std::stable_sort(out.begin(), out.end(), [&](const Candidate& a, const Candidate& b) {
            auto ia = order.find({a.r, a.c});
            auto ib = order.find({b.r, b.c});
            const int oa = ia == order.end() ? fallback : ia->second;
            const int ob = ib == order.end() ? fallback : ib->second;
            return oa < ob;
        });
    } else {
        std::stable_sort(out.begin(), out.end(), [](const Candidate& a, const Candidate& b) {
            return a.w > b.w;
        });
    }
    return out;
}

std::vector<Candidate> DeepSearch::candidate_points(Board& board, int player, int n,
                                                    int plies) {
    (void)plies;
    n = std::min(n, CAND_N_FULL);
    auto [reason, tactical] = tactical_result(board, player);
    if (!reason.empty()) {
        std::vector<Candidate> out;
        out.reserve(tactical.size());
        for (const auto& item : tactical) {
            out.push_back(Candidate{item.first.first, item.first.second, item.second});
        }
        return out;
    }
    n = std::min(n, CAND_N_ORDINARY);
    TreeNodePtr node = position_node(board);
    const CandidateKey key{player, gear_context_impl(search_)};
    if (node != nullptr) {
        auto it = node->pos->candidates.find(key);
        if (it != node->pos->candidates.end()) {
            ++cache_stats.candidate_hits;
            std::vector<Candidate> out = it->second;
            if (static_cast<int>(out.size()) > n) out.resize(static_cast<std::size_t>(n));
            return out;
        }
    }
    WeightedPoints raw = gomoku::ordinary_candidates(search_, board, player);
    std::vector<Candidate> ordered = ordered_candidates(board, player, raw);
    if (node != nullptr) node->pos->candidates[key] = ordered;
    if (static_cast<int>(ordered.size()) > n) ordered.resize(static_cast<std::size_t>(n));
    return ordered;
}

double DeepSearch::stale_result_score(Board& board, int player,
                                      std::optional<int> turn) {
    const int actual_turn = turn.has_value() ? *turn : leaf_turn_.value_or(EMPTY);
    return gomoku::leaf_score(search_, board, player, actual_turn);
}

double DeepSearch::tactical_budget_score(Board& board, int turn, int score_player) {
    auto [reason, points] = tactical_result(board, turn);
    (void)reason;
    std::vector<std::pair<double, double>> weighted;
    for (const auto& item : points) {
        const int r = item.first.first;
        const int c = item.first.second;
        const double weight = item.second;
        if (board[r][c] != EMPTY) continue;
        double score = 0.0;
        with_simulated_move(search_, board, r, c, turn, [&]() {
            ++cache_stats.tactical_probe_moves;
            ++gomoku::leaf_eval_stats().tactical_probe_moves;
            if (check_win(board, r, c, turn)) {
                score = turn == score_player ? WIN_SCORE : -WIN_SCORE;
            } else {
                const int next_turn = 3 - turn;
                const double value = stale_result_score(board, next_turn, next_turn);
                score = next_turn == score_player ? value : -value;
            }
        });
        weighted.push_back({weight, score});
    }
    if (!weighted.empty()) return weighted_average(weighted);
    return stale_result_score(board, score_player, turn);
}

double DeepSearch::leaf_score_cached(Board& board, const std::vector<BranchStep>& branch,
                                     const std::string& status, int player,
                                     const std::vector<StepContext>& contexts) {
    const bool use_tree_cache = reuse_active;
    const bool use_memo_cache = root_pass_.has_value() && root_pass_->memo_leaves;
    TreeNodePtr node = use_tree_cache ? position_node(board) : nullptr;

    const bool has_key = use_tree_cache || use_memo_cache;
    LeafValueKey value_key{};
    if (has_key) {
        value_key.status = status;
        value_key.player = player;
        if (status == "stale") {
            value_key.leaf_turn = leaf_turn_.value_or(EMPTY);
        } else if (status == "tactical_extension") {
            const auto ext = extension_state(contexts, node.get());
            value_key.extension_state = {ext[1] - ext[2], 0, 0};
        } else if (status != "win" && status != "lose") {
            value_key.leaf_turn = leaf_turn_.value_or(EMPTY);
            value_key.gear = gear_context_impl(search_);
            value_key.tactical_count = tactical_count_of(contexts, node.get());
            value_key.extension_state = extension_state(contexts, node.get());
        }
    }

    MemoLeafKey memo_key{};
    if (has_key && use_memo_cache) {
        memo_key.branch = move_path_key(branch);
        memo_key.value_key = value_key;
    }

    if (node != nullptr && has_key) {
        auto it = node->pos->values.find(value_key);
        if (it != node->pos->values.end()) {
            ++cache_stats.leaf_hits;
            return it->second;
        }
    }

    const auto impl = [&]() -> double {
        if (status == "win") return WIN_SCORE;
        if (status == "lose") return -WIN_SCORE;
        if (status == "tactical_extension") {
            auto& stats = gomoku::leaf_eval_stats();
            ++stats.total;
            ++stats.heuristic;
            stats.reason = "纯算法：战术8手截断，主动新增威胁计分";
            ++cache_stats.tactical_cutoffs;
            ++stats.tactical_cutoffs;
            return extension_score(contexts, node.get(), player);
        }
        if (status.rfind("tactical_budget:", 0) == 0) {
            auto& stats = gomoku::leaf_eval_stats();
            ++stats.total;
            ++stats.heuristic;
            stats.reason = "纯算法：战术预算截断，一层静态应手";
            ++cache_stats.tactical_cutoffs;
            ++stats.tactical_cutoffs;
            int turn = 0;
            try {
                turn = std::stoi(status.substr(std::string("tactical_budget:").size()));
            } catch (...) {
                turn = 0;
            }
            return tactical_budget_score(board, turn, player);
        }
        return gomoku::leaf_score(search_, board, player, leaf_turn_.value_or(EMPTY), "stale");
    };

    double value = 0.0;
    if (!use_memo_cache) {
        value = impl();
    } else {
        if (!root_pass_.has_value()) throw std::logic_error("memo leaf without root pass");
        auto it = root_pass_->leaves.find(memo_key);
        if (it != root_pass_->leaves.end()) {
            value = it->second;
        } else {
            value = impl();
            root_pass_->leaves[memo_key] = value;
        }
    }

    if (node != nullptr && has_key) {
        node->pos->values[value_key] = value;
        if (status == "win" || status == "lose") {
            node->terminal = status == "win" ? player : 3 - player;
        }
    }
    return value;
}

void DeepSearch::reset_leaf_eval_stats() {
    if (root_pass_.has_value()) return;
    gomoku::reset_leaf_eval_stats();
}

LeafEvalStatus DeepSearch::leaf_eval_status() const {
    const auto& stats = gomoku::leaf_eval_stats();
    LeafEvalStatus out{};
    out.total = stats.total;
    out.heuristic = stats.heuristic;
    if (!stats.reason.empty()) out.reason = stats.reason;
    if (out.heuristic > 0) {
        out.mode = "heuristic";
    } else if (cache_stats.leaf_hits > 0 || cache_stats.subtree_hits > 0) {
        out.mode = "heuristic";
        out.reason = "命中纯算法搜索缓存；本次未重算叶子";
    } else {
        out.mode = "not_triggered";
    }
    return out;
}

// ===========================================================================
// Tree node helpers / cache
// ===========================================================================

TreeNodePtr DeepSearch::position_node(const Board& board) {
    if (!reuse_active) return nullptr;
    const PosKey key = position_key(board);
    auto it = cache_positions_.find(key);
    if (it != cache_positions_.end()) return it->second;
    TreeNodePtr node = new_tree_node(key);
    cache_positions_[key] = node;
    return node;
}

TreeNodePtr DeepSearch::remember_position(const Board& board,
                                          const std::vector<BranchStep>& branch) {
    if (!reuse_active) return nullptr;
    if (branch.empty()) return tree_root;
    const PathKey path = move_path_key(branch);
    PathKey parent_path(path.begin(), path.end() - 1);
    auto parent_it = cache_paths_.find(parent_path);
    if (parent_it == cache_paths_.end()) {
        throw std::runtime_error("缓存路径父节点缺失");
    }
    TreeNodePtr parent = parent_it->second;
    const MoveKey move = move_key(branch.back());
    const PosKey key = position_key(board);
    TreeNodePtr node;
    auto child_it = parent->children.find(move);
    if (child_it == parent->children.end() || child_it->second->board != key) {
        node = new_tree_node(key);
        parent->children[move] = node;
    } else {
        node = child_it->second;
    }
    auto position_it = cache_positions_.find(key);
    if (position_it != cache_positions_.end() && position_it->second != node) {
        const auto shared = position_it->second->pos;
        for (const auto& entry : node->pos->relief) shared->relief[entry.first] = entry.second;
        for (const auto& entry : node->pos->tactical) shared->tactical[entry.first] = entry.second;
        for (const auto& entry : node->pos->candidates) shared->candidates[entry.first] = entry.second;
        for (const auto& entry : node->pos->values) shared->values[entry.first] = entry.second;
        node->pos = shared;
    }
    node->mover = branch.back().player;
    node->gear_context = gear_context_impl(search_);
    cache_positions_[key] = node;
    cache_paths_[path] = node;
    return node;
}

void DeepSearch::normalize_subtree_weights(const TreeNodePtr& root, double denominator) {
    if (!root) return;
    const double scale = 1.0 / denominator;
    std::vector<TreeNodePtr> stack{root};
    std::unordered_set<const TreeNode*> seen;
    while (!stack.empty()) {
        TreeNodePtr node = stack.back();
        stack.pop_back();
        if (!node) continue;
        if (!seen.insert(node.get()).second) continue;
        if (node->edges.has_value()) {
            for (auto& edge : *node->edges) edge.path_weight *= scale;
        }
        for (auto& edge : node->pending_edges) edge.path_weight *= scale;
        if (node->frontier.has_value()) node->frontier->path_weight *= scale;
        if (node->resume_source.has_value()) node->resume_source->path_weight *= scale;
        for (const auto& entry : node->children) stack.push_back(entry.second);
    }
}

void DeepSearch::copy_cold_subtree(const TreeNodePtr& target, const TreeNodePtr& source) {
    if (!target || !source || target == source) return;
    std::vector<std::pair<TreeNodePtr, TreeNodePtr>> pending{{target, source}};
    while (!pending.empty()) {
        auto [dst, src] = pending.back();
        pending.pop_back();
        dst->board = src->board;
        dst->pos = src->pos;
        dst->results = src->results;
        dst->result_epoch = src->result_epoch;
        dst->frontier = src->frontier;
        dst->resume_epoch = src->resume_epoch;
        dst->resume_source = src->resume_source;
        dst->resume_values = src->resume_values;
        dst->resume_blocked = src->resume_blocked;
        dst->resume_blocked_key = src->resume_blocked_key;
        dst->terminal = src->terminal;
        dst->last_result = src->last_result;
        dst->mover = src->mover;
        dst->edges = src->edges;
        dst->main_player = src->main_player;
        dst->move_result = src->move_result;
        dst->continued_epoch = src->continued_epoch;
        dst->tactical_count = src->tactical_count;
        dst->extension_state = src->extension_state;
        dst->contribution_unit = src->contribution_unit;
        dst->contribution_complete = src->contribution_complete;
        dst->contribution_leaves = src->contribution_leaves;
        dst->pending_edges = src->pending_edges;
        dst->batch_epoch = src->batch_epoch;
        dst->batch_moves = src->batch_moves;
        dst->branch_temperature = src->branch_temperature;
        dst->gear_context = src->gear_context;
        dst->selection_reason = src->selection_reason;
        dst->children.clear();
        for (const auto& entry : src->children) {
            TreeNodePtr copied = new_tree_node(entry.second->board);
            dst->children[entry.first] = copied;
            pending.push_back({copied, entry.second});
        }
    }
}

void DeepSearch::save_tree_result(const TreeNodePtr& node, const ResultKey& key,
                                  const RecursiveResult& result) {
    if (!node) return;
    const int main_player = key.main_player;
    if (node->terminal && node->move_result && node->move_result->complete &&
        state_forced(node->move_result->state)) return;
    if (node->edges.has_value() && !node->edges->empty()) {
        aggregate_cached_move(node, main_player);
    } else if (!(node->frontier.has_value()
                 && node->frontier->leaf_end_reason == "no_common_defense")) {
        store_cached_move(node, result.score, 0, result.wins, result.losses,
                          result.total, main_player);
    }
    if (node->move_result.has_value() && node->move_result->complete) {
        node->results[key] = result;
        node->last_result = result;
    }
}

// Only a closed certificate or a five may supersede unfinished edges.
// Keep child objects for real-move reuse, but detach stale aggregation inputs.
void DeepSearch::store_proven_move(const TreeNodePtr& node, int winner, int main_player) {
    ++cache_stats.proof_cutoffs;
    if (!node) return;
    node->edges.reset();
    node->pending_edges.clear();
    node->batch_moves.clear();
    node->frontier.reset();
    node->resume_source.reset();
    node->resume_values.clear();
    node->resume_blocked=false;
    node->resume_blocked_key.reset();
    node->results.clear();
    node->last_result.reset();
    node->terminal=winner;
    const bool win=winner==main_player;
    store_cached_move(node,win ? WIN_SCORE : -WIN_SCORE,
                      winner==node->mover ? STATE_WIN : STATE_LOSE,
                      int(win),int(!win),1,main_player);
}

std::vector<Ranked> DeepSearch::proven_rows(int player, const WeightedPoints& points) {
    std::vector<Ranked> rows;
    auto proof=tactical_proof(search_,player);
    if (!proof) return rows;
    const bool won=proof->winner==player;
    if (won && (!proof->move || !contains_point(points, proof->move->first, proof->move->second))) {
        // A restricted root may admit another certified start on this board.
        const auto wins = tactical_wins(search_, player);
        const auto allowed = std::find_if(wins.begin(), wins.end(), [&](const auto& win) {
            return win.winner == player && win.move &&
                   contains_point(points, win.move->first, win.move->second);
        });
        if (allowed == wins.end()) return rows;
        proof = *allowed;
    }
    for (const auto& [move,weight] : points) {
        if (won && proof->move!=move) continue;  // respect restricted roots
        rows.push_back(candidate_result(move.first,move.second,0.0,won ? STATE_WIN : STATE_LOSE));
        if (won) break;
    }
    if (!rows.empty()) {
        reset_leaf_eval_stats();
        cache_stats={};
        ++cache_stats.proof_cutoffs;
        last_temperature_kind="hard_terminal";
        RootContributionReport report{};
        report.total=rows.front().score;
        report.complete=report.root_leaf=true;
        report.leaf_count=1;
        report.reason="hard_state";
        root_contribution_report=report;
    }
    return rows;
}

bool DeepSearch::store_cached_move(const TreeNodePtr& node, double score, int state,
                                   int wins, int losses, int total, int main_player,
                                   bool complete) {
    if (!node) return complete;
    node->main_player = main_player;
    const std::vector<Edge> edges = node->edges.has_value() ? *node->edges
                                                            : std::vector<Edge>{};
    if (!edges.empty()) {
        std::vector<int> child_states;
        std::vector<int> grandchildren;
        bool any_incomplete = false;
        for (const auto& edge : edges) {
            auto it = node->children.find(move_key(edge));
            if (it == node->children.end() || !it->second->move_result.has_value()
                || !it->second->move_result->complete) {
                complete = false;
                any_incomplete = true;
            }
            if (it == node->children.end() || !it->second->move_result.has_value()) {
                child_states.push_back(0);
            } else {
                child_states.push_back(it->second->move_result->state);
            }
            if (it == node->children.end()) continue;
            const TreeNodePtr& child = it->second;
            if (child->edges.has_value()) {
                for (const auto& child_edge : *child->edges) {
                    auto git = child->children.find(move_key(child_edge));
                    if (git != child->children.end() && git->second->move_result.has_value()) {
                        grandchildren.push_back(git->second->move_result->state);
                    }
                }
            }
        }
        if (any_incomplete) {
            state = merge_child_states(child_states, grandchildren);
        }
    }
    if (state_forced(state) != 0) {
        score = hard_score(state, node->mover, main_player, score);
        complete = true;
    }
    update_frontier(node, score, state);
    node->move_result = MoveResult{score, state, wins, losses, total, complete};
    node->continued_epoch = tree_epoch;
    refresh_node_contribution(node);
    return complete;
}

std::optional<MoveResult> DeepSearch::aggregate_cached_move(const TreeNodePtr& node,
                                                            int main_player) {
    if (!node || !node->edges.has_value() || node->edges->empty()) return std::nullopt;
    const std::vector<Edge>& edges = *node->edges;
    std::vector<int> child_states;
    std::vector<int> grandchildren;
    std::vector<std::pair<double, double>> ready;
    int wins = 0;
    int losses = 0;
    int total = 1;
    bool complete = node->pending_edges.empty();
    for (const auto& edge : edges) {
        auto it = node->children.find(move_key(edge));
        const TreeNodePtr child = it == node->children.end() ? nullptr : it->second;
        if (!child || !child->move_result.has_value()) {
            child_states.push_back(0);
            if (!complete) {
                // already incomplete
            } else {
                complete = false;
            }
        } else {
            const MoveResult& value = *child->move_result;
            child_states.push_back(value.state);
            if (!value.complete) complete = false;
            ready.push_back({edge.path_weight, value.score});
            wins += value.wins;
            losses += value.losses;
            total += value.total;
        }
        if (child) {
            if (child->edges.has_value()) {
                for (const auto& child_edge : *child->edges) {
                    auto git = child->children.find(move_key(child_edge));
                    if (git != child->children.end() && git->second->move_result.has_value()) {
                        grandchildren.push_back(git->second->move_result->state);
                    }
                }
            }
        }
    }
    if (ready.empty()) return std::nullopt;
    const double score = weighted_average(ready);
    int state = merge_child_states(child_states, grandchildren);
    const int selected = merge_fatal_states(child_states);
    if (selected != 0) {
        const int winner = selected == STATE_WIN ? edges.front().player : node->mover;
        wins += winner == main_player ? 1 : 0;
        losses += winner != main_player ? 1 : 0;
    }
    store_cached_move(node, score, state, wins, losses, total, main_player, complete);
    return node->move_result;
}

void DeepSearch::refresh_node_contribution(const TreeNodePtr& node) {
    if (!node) return;
    const auto value = node->move_result;
    if (value.has_value() && value->complete && state_forced(value->state) != 0) {
        node->contribution_unit = value->score;
        node->contribution_complete = true;
        node->contribution_leaves = 1;
        return;
    }
    const std::vector<Edge> edges = node->edges.has_value() ? *node->edges
                                                            : std::vector<Edge>{};
    auto leaf_score_value = [&]() -> std::optional<double> {
        if (node->move_result.has_value()) {
            if (node->move_result->complete) return node->move_result->score;
            return std::nullopt;
        }
        if (node->frontier.has_value() && node->frontier->score.has_value()) {
            return node->frontier->score;
        }
        return std::nullopt;
    };
    if (edges.empty()) {
        const auto score = leaf_score_value();
        if (!score.has_value()) {
            node->contribution_unit.reset();
            node->contribution_complete = false;
            node->contribution_leaves = 1;
        } else {
            node->contribution_unit = *score;
            node->contribution_complete = true;
            node->contribution_leaves = 1;
        }
        return;
    }
    if (node->move_result.has_value() && !node->move_result->complete) {
        node->contribution_unit.reset();
        node->contribution_complete = false;
        node->contribution_leaves = 0;
        return;
    }
    double total_weight = 0.0;
    for (const auto& edge : edges) total_weight += edge.weight;
    if (total_weight <= 0.0) {
        node->contribution_unit.reset();
        node->contribution_complete = false;
        node->contribution_leaves = 0;
        return;
    }
    double unit = 0.0;
    bool complete = true;
    int leaves = 0;
    for (const auto& edge : edges) {
        auto it = node->children.find(move_key(edge));
        if (it == node->children.end() || !it->second) {
            complete = false;
            continue;
        }
        const TreeNodePtr& child = it->second;
        leaves += child->contribution_leaves;
        if (!child->contribution_complete || !child->contribution_unit.has_value()) {
            complete = false;
            continue;
        }
        unit += (edge.weight / total_weight) * (*child->contribution_unit);
    }
    if (complete) node->contribution_unit = unit;
    else node->contribution_unit.reset();
    node->contribution_complete = complete;
    node->contribution_leaves = leaves;
}

std::tuple<std::optional<double>, bool, int> DeepSearch::subtree_contribution(
    const TreeNodePtr& node, double share) const {
    if (!node) return {std::nullopt, false, 0};
    const int leaves = node->contribution_leaves;
    if (!node->contribution_complete || !node->contribution_unit.has_value()) {
        return {std::nullopt, false, leaves};
    }
    return {share / ROOT_SHARE * (*node->contribution_unit), true, leaves};
}

void DeepSearch::refresh_root_contribution_report(const std::vector<Ranked>& ranked) {
    RootContributionReport report{};
    if (!tree_root) {
        report.reason = "no_tree";
        root_contribution_report = report;
        return;
    }
    const auto hard = tree_root->move_result;
    if (hard.has_value() && hard->complete && state_forced(hard->state) != 0) {
        report.total = hard->score;
        report.complete = true;
        report.leaf_count = 1;
        report.reason = "hard_state";
        report.root_leaf = true;
        root_contribution_report = report;
        return;
    }
    const std::vector<Edge> edges = tree_root->edges.has_value() ? *tree_root->edges
                                                                 : std::vector<Edge>{};
    if (edges.empty()) {
        if (tree_root->contribution_complete && tree_root->contribution_unit.has_value()) {
            report.total = *tree_root->contribution_unit;
            report.complete = true;
            report.leaf_count = tree_root->contribution_leaves;
            report.reason = "root_leaf";
            report.root_leaf = true;
        } else {
            report.total.reset();
            report.complete = false;
            report.leaf_count = 0;
            report.reason = "no_root_edges";
        }
        root_contribution_report = report;
        return;
    }
    std::map<std::pair<int, int>, const Ranked*> rows;
    for (const auto& row : ranked) rows[{row.r, row.c}] = &row;
    double total_weight = 0.0;
    for (const auto& edge : edges) total_weight += edge.weight;
    if (total_weight <= 0.0) {
        report.total.reset();
        report.complete = false;
        report.leaf_count = 0;
        report.reason = "no_root_edges";
        root_contribution_report = report;
        return;
    }
    bool complete = true;
    double total = 0.0;
    int leaf_count = 0;
    for (const auto& edge : edges) {
        const double share = ROOT_SHARE * edge.weight / total_weight;
        auto it = tree_root->children.find(move_key(edge));
        TreeNodePtr child = it == tree_root->children.end() ? nullptr : it->second;
        auto [value, child_complete, child_leaves] = subtree_contribution(child, share);
        leaf_count += child_leaves;
        ContributionRoot row{};
        row.r = edge.r;
        row.c = edge.c;
        row.share = share;
        row.contribution = value;
        row.complete = child_complete;
        row.leaf_count = child_leaves;
        auto rit = rows.find({edge.r, edge.c});
        if (rit != rows.end()) {
            row.score = rit->second->score;
            row.state = rit->second->state;
            row.state_name = rit->second->state_name;
        }
        if (!child_complete || !value.has_value()) complete = false;
        else total += *value;
        report.roots.push_back(std::move(row));
    }
    if (complete) report.total = total;
    else report.total.reset();
    report.complete = complete;
    report.leaf_count = leaf_count;
    report.reason = std::nullopt;
    report.root_leaf = false;
    root_contribution_report = report;
}

void DeepSearch::save_extension_state(const TreeNodePtr& node,
                                      const StepContext& context) {
    if (node) node->extension_state = context.extension_state;
}

void DeepSearch::remember_frontier(const TreeNodePtr& node, int player, double temperature,
                                   double path_weight, bool before_move, int depth,
                                   std::optional<double> score, int state, bool terminal) {
    if (!node) return;
    node->edges.reset();
    Frontier frontier{};
    frontier.player = player;
    frontier.temperature = temperature;
    frontier.path_weight = path_weight;
    frontier.epoch = tree_epoch;
    frontier.before_move = before_move;
    frontier.depth = depth;
    frontier.score = score;
    frontier.state = state;
    frontier.terminal = terminal;
    frontier.tactical_count = node->tactical_count;
    frontier.extension_state = node->extension_state;
    frontier.leaf_end_reason = "temperature";
    node->frontier = frontier;
}

void DeepSearch::update_frontier(const TreeNodePtr& node, std::optional<double> score,
                                 std::optional<int> state) {
    if (!node || !node->frontier.has_value()) return;
    if (score.has_value()) node->frontier->score = score;
    if (state.has_value()) node->frontier->state = *state;
}

std::pair<double, bool> DeepSearch::continuation_temperature(const Frontier& frontier,
                                                             int depth) const {
    if (state_forced(frontier.state) != 0 || frontier.terminal
        || extension_limit_reached(frontier.extension_state[0])) {
        return {0.0, true};
    }
    double weight = frontier.path_weight;
    weight = std::min(std::max(weight, 0.0), 1.0);
    if (weight < CONTINUE_W_MIN) return {0.0, true};
    const double d = std::max(0.0, static_cast<double>(depth));
    const double grant = CONTINUE_BASE * std::pow(2.0, -d / CONTINUE_HALF_DEPTH);
    const double debt = std::min(0.0, frontier.temperature);
    return {debt * std::min(d / 12.0, 1.0) + grant, false};
}

bool DeepSearch::resume_blocked(const TreeNodePtr& node, int player, bool before_move) const {
    if (!node || !node->resume_blocked || !node->resume_blocked_key.has_value()) return false;
    return *node->resume_blocked_key == std::make_pair(player, before_move);
}

double DeepSearch::resume_temperature(const TreeNodePtr& node, int player,
                                      double temperature, int depth, bool before_move) {
    if (!node) return temperature;
    if (node->resume_epoch != tree_epoch) {
        node->resume_epoch = tree_epoch;
        node->resume_source = node->frontier.has_value()
            ? std::optional<Frontier>(*node->frontier) : std::nullopt;
        node->resume_values.clear();
        node->resume_blocked = false;
        node->resume_blocked_key.reset();
    }
    const auto old = node->resume_source;
    if (!old.has_value() || old->epoch >= tree_epoch || old->player != player
        || old->before_move != before_move) {
        return temperature;
    }
    const auto key = std::make_pair(player, before_move);
    auto it = node->resume_values.find(key);
    if (it == node->resume_values.end()) {
        auto [resumed, blocked] = continuation_temperature(*old, depth);
        node->resume_values[key] = resumed;
        node->resume_blocked = blocked;
        node->resume_blocked_key = key;
        if (!blocked) {
            Frontier next = *old;
            next.temperature = resumed;
            next.depth = depth;
            next.epoch = tree_epoch;
            node->frontier = next;
        }
        ++cache_stats.frontier_resumes;
        return resumed;
    }
    return it->second;
}

// ===========================================================================
// Branch caching / batches
// ===========================================================================

void DeepSearch::borrow_for_assist(const DeepSearch& live, const Board& board) {
    const auto& root = live.tree_root;
    if (live.tree_signature && *live.tree_signature != reuse_signature()) return;
    if (!root || root->board != position_key(board) || !root->edges ||
        (root->gear_context && *root->gear_context != gear_context_impl(search_))) return;
    assist_root_ = root;
    tree_epoch = live.tree_epoch + 1;
}

// A loss label alone cannot name the winning reply. Require the actual
// child and its completed mover-relative result, on the exact live board.
std::optional<Ranked> DeepSearch::inherited_win(const Board& board, int player) const {
    if (!assist_root_ || assist_root_->board != position_key(board)) return {};
    for (const auto& edge : *assist_root_->edges) {
        if (edge.player != player || board[edge.r][edge.c] != EMPTY) continue;
        const auto it = assist_root_->children.find(move_key(edge));
        if (it == assist_root_->children.end() || !it->second) continue;
        const auto& child = *it->second;
        if (child.mover == player && child.move_result && child.move_result->complete
            && child.move_result->state == STATE_WIN) {
            auto after = board;
            after[edge.r][edge.c] = player;
            if (child.board != position_key(after)) continue;
            return candidate_result(edge.r, edge.c, WIN_SCORE, STATE_WIN);
        }
    }
    return {};
}

// Materialize only the next layer on demand. No mutable position caches,
// scoring results, batch cursors or path maps are shared with the live tree.
void DeepSearch::import_assist_children(const TreeNodePtr& node, int player) {
    auto source = std::move(node->assist_source);
    if (!source || !node->edges) return;
    for (const auto& edge : *node->edges) {
        const auto key = move_key(edge);
        auto it = source->children.find(key);
        if (it == source->children.end() || !it->second) continue;
        const auto& src = *it->second;
        if (src.mover != edge.player) continue;
        auto child = new_tree_node(src.board);
        child->mover = src.mover;
        child->main_player = player;
        child->gear_context = src.gear_context;
        child->tactical_count = src.tactical_count;
        child->extension_state = src.extension_state;
        child->selection_reason = src.selection_reason;
        child->branch_temperature = src.branch_temperature;
        if (src.move_result && src.move_result->complete && state_forced(src.move_result->state)) {
            const int state = src.move_result->state;
            const double score = hard_score(state, src.mover, player, 0);
            child->move_result = MoveResult{score,state,int(score>0),int(score<0),1,true};
        } else if (src.edges && !src.edges->empty()) {
            child->edges = src.edges;
            child->assist_source = it->second;
        } else if (src.frontier && !src.frontier->terminal) {
            child->frontier = src.frontier;
            child->frontier->player = player;
            child->frontier->before_move = src.mover != player;
            child->frontier->score.reset();
            child->frontier->state = STATE_NONE;
        } else continue;
        node->children.emplace(key, std::move(child));
    }
}

void DeepSearch::activate_tactical_batch(const TreeNodePtr& node) {
    if (!node || node->batch_epoch == tree_epoch) return;
    const std::vector<Edge> edges = node->edges.has_value() ? *node->edges
                                                            : std::vector<Edge>{};
    std::vector<Edge> pending;
    for (const auto& edge : edges) {
        auto it = node->children.find(move_key(edge));
        if (it == node->children.end() || !it->second
            || !it->second->move_result.has_value()) {
            pending.push_back(edge);
        }
    }
    if (node->selection_reason.has_value() && !node->selection_reason->empty()
        && !pending.empty()) {
        const int limit = TACTICAL_BATCH_SIZE;
        if (limit < 1) throw std::invalid_argument("TACTICAL_BATCH_SIZE须为正整数");
        const std::size_t take = std::min(static_cast<std::size_t>(limit), pending.size());
        std::vector<Edge> added(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(take));
        std::vector<Edge> remaining(pending.begin() + static_cast<std::ptrdiff_t>(take), pending.end());
        node->pending_edges = remaining;
        node->batch_moves.clear();
        for (const auto& edge : edges) {
            bool in_remaining = false;
            for (const auto& pending_edge : remaining) {
                if (edge == pending_edge) { in_remaining = true; break; }
            }
            if (!in_remaining) node->batch_moves.push_back(move_key(edge));
        }
        cache_stats.pending_expansions += added.size();
    } else if (pending.empty()) {
        node->pending_edges.clear();
        node->batch_moves.clear();
        for (const auto& edge : edges) node->batch_moves.push_back(move_key(edge));
    }
    node->batch_epoch = tree_epoch;
}

std::vector<WeightedBranch> DeepSearch::cache_edges(
    Board& board, const TreeNodePtr& node, int player,
    const std::vector<WeightedBranch>& items, double temperature, int main_player) {
    if (!node) return items;
    auto [reason, tactical] = tactical_result(board, player);
    std::vector<Edge> edges;
    edges.reserve(items.size());
    for (const auto& item : items) {
        const bool is_tactical = contains_point(tactical, item.r, item.c);
        const double temp_after = temperature - path_temperature_cost(
            item.weight, is_tactical, node->tactical_count, temperature);
        edges.push_back(Edge{item.r, item.c, player, item.weight, temp_after,
                             item.path_weight});
    }
    if (!node->edges.has_value()) {
        const int limit = TACTICAL_BATCH_SIZE;
        if (limit < 1) throw std::invalid_argument("TACTICAL_BATCH_SIZE须为正整数");
        std::vector<Edge> active;
        if (!reason.empty()) {
            const std::size_t take = std::min(static_cast<std::size_t>(limit), edges.size());
            active.assign(edges.begin(), edges.begin() + static_cast<std::ptrdiff_t>(take));
        } else {
            active = edges;
        }
        std::vector<Edge> pending(edges.begin() + static_cast<std::ptrdiff_t>(active.size()),
                                  edges.end());
        node->pending_edges = pending;
        node->batch_moves.clear();
        for (const auto& edge : active) node->batch_moves.push_back(move_key(edge));
        node->batch_epoch = tree_epoch;
        node->edges = edges;
        node->branch_temperature = temperature;
    } else if (!edges_equal(*node->edges, edges)) {
        throw std::runtime_error("已有节点的候选边/温度上下文变化，不能覆盖待展开进度");
    }
    activate_tactical_batch(node);
    node->main_player = main_player;
    node->selection_reason = reason.empty() ? std::nullopt
                                            : std::optional<std::string>(reason);
    node->frontier.reset();
    node->move_result.reset();
    node->contribution_unit.reset();
    node->contribution_complete = false;
    node->contribution_leaves = 0;

    std::vector<WeightedBranch> selected;
    for (const auto& item : items) {
        for (const auto& allowed : node->batch_moves) {
            if (allowed.r == item.r && allowed.c == item.c && allowed.player == player) {
                selected.push_back(item);
                break;
            }
        }
    }
    return selected;
}

std::vector<Edge> DeepSearch::open_pending_root_batch(const TreeNodePtr& node) {
    if (!node || node->pending_edges.empty()) return {};
    const std::vector<Edge> pending = node->pending_edges;
    const int limit = TACTICAL_BATCH_SIZE;
    if (limit < 1) throw std::invalid_argument("TACTICAL_BATCH_SIZE须为正整数");
    const std::size_t take = std::min(static_cast<std::size_t>(limit), pending.size());
    std::vector<Edge> added(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(take));
    node->pending_edges.assign(pending.begin() + static_cast<std::ptrdiff_t>(take), pending.end());
    for (const auto& edge : added) node->batch_moves.push_back(move_key(edge));
    cache_stats.pending_expansions += added.size();
    return added;
}

std::vector<int> DeepSearch::pending_state(const TreeNodePtr& node,
                                           std::vector<int> states) {
    if (node && !node->pending_edges.empty()) states.push_back(0);
    return states;
}

// ===========================================================================
// Leaf cutoff / no-defense
// ===========================================================================

double DeepSearch::cutoff_leaf(Board& board, const TreeNodePtr& node,
                               std::vector<BranchStep>& branch,
                               std::vector<StepContext>& contexts, int score_player,
                               int turn, double temperature, double path_weight,
                               bool before_move) {
    const auto ext = extension_state(contexts, node.get());
    const std::string reason = tactical_result(board, turn).first;
    const bool extension_cut = extension_limit_reached(ext[0]) && !reason.empty();
    const bool tactical = TACTICAL_FREE_PLIES.has_value() && !reason.empty();
    const std::string status = extension_cut ? "tactical_extension"
        : tactical ? ("tactical_budget:" + std::to_string(turn))
                   : "stale";
    remember_frontier(node, score_player, temperature, path_weight, before_move,
                      static_cast<int>(branch.size()));
    if (node) {
        node->frontier->leaf_end_reason = extension_cut ? "tactical_extension"
            : tactical ? "tactical_budget" : "temperature";
        node->frontier->to_move = turn;
    }
    const auto previous_turn = leaf_turn_;
    leaf_turn_ = turn;
    double score = 0.0;
    try {
        score = leaf_score_cached(board, branch, status, score_player, contexts);
    } catch (...) {
        leaf_turn_ = previous_turn;
        throw;
    }
    leaf_turn_ = previous_turn;
    update_frontier(node, score);
    return score;
}

std::optional<double> DeepSearch::no_defense_leaf(
    Board& board, const TreeNodePtr& node, const std::vector<BranchStep>& branch,
    const std::vector<StepContext>& contexts, int score_player, int defender,
    double temperature, double path_weight) {
    (void)contexts;
    auto [reason, points] = tactical_result(board, defender);
    if ((reason != "opp-vcf" && reason != "opp-d33") || !points.empty()) {
        return std::nullopt;
    }
    const int winner = 3 - defender;
    const double score = winner == score_player ? WIN_SCORE : -WIN_SCORE;
    int mover = node ? node->mover : 0;
    if (mover == 0) {
        mover = !branch.empty() ? branch.back().player : 3 - defender;
        if (node) node->mover = mover;
    }
    const int state = mover == defender ? STATE_LOSE : STATE_WIN;
    remember_frontier(node, score_player, temperature, path_weight,
                      defender == score_player, static_cast<int>(branch.size()),
                      score, state, true);
    if (node) {
        node->selection_reason = reason;
        node->frontier->leaf_end_reason = "no_common_defense";
        node->frontier->to_move = defender;
    }
    store_cached_move(node, score, state, winner == score_player ? 1 : 0,
                      winner != score_player ? 1 : 0, 1, score_player);
    return score;
}

std::vector<Ranked> DeepSearch::no_defense_turn(Board& board, int player,
                                                const std::string& reason) {
    begin_search_cache(board, false);
    auto cleanup = [&]() {
        reuse_active = false;
        cache_positions_.clear();
        cache_paths_.clear();
        cold_results_.reset();
    };
    try {
        TreeNodePtr node = reuse_active ? tree_root : nullptr;
        if (node) node->mover = 3 - player;
        const std::vector<BranchStep> branch;
        const std::vector<StepContext> contexts;
        auto score = no_defense_leaf(board, node, branch, contexts, player, player,
                                     T0, 1.0);
        if (!score.has_value()) throw std::runtime_error("无解根的防守条件已改变");
        const auto point = defense_fallback_impl(search_, board, player, reason);
        std::vector<Ranked> rows;
        if (point.has_value()) {
            rows.push_back(candidate_result(point->first, point->second, *score,
                                            STATE_LOSE));
        }
        refresh_root_contribution_report(rows);
        cleanup();
        return rows;
    } catch (...) {
        cleanup();
        throw;
    }
}

// ===========================================================================
// Search tree recursive expansion
// ===========================================================================

void DeepSearch::mark_state_cut(const TreeNodePtr& node, const std::string& reason) {
    (void)node;
    (void)reason;
    ++state_cut_serial_;
}

RecursiveResult DeepSearch::recursive(
    Board& board, int player, int opp, int main_player, double temp,
    std::vector<BranchStep>& branch, std::vector<StepContext>& ctx_branch,
    std::unordered_map<PathKey, RecursiveResult, PathKeyHash>& cache,
    bool trace, int indent, double path_w) {
    if (auto proof = tactical_proof(search_,player)) {
        const bool won = proof->winner == player;
        if (!branch.empty()) store_proven_move(remember_position(board,branch),proof->winner,main_player);
        return {proof->winner == main_player ? WIN_SCORE : -WIN_SCORE, won ? STATE_WIN : STATE_LOSE,
                int(won),int(!won),1,won ? STATE_WIN : STATE_LOSE,{}};
    }
    TreeNodePtr node = remember_position(board, branch);
    int tactical_count = tactical_count_of(ctx_branch, node.get());
    if (node) node->tactical_count = tactical_count;
    const auto ext = extension_state(ctx_branch, node.get());
    if (node) node->extension_state = ext;
    const ResultKey result_key_value = result_key(player, main_player, temp, path_w,
                                                   tactical_count, ext,
                                                   static_cast<int>(branch.size()));
    if (node) {
        if (node->result_epoch != tree_epoch) {
            node->results.clear();
            node->result_epoch = tree_epoch;
        }
        auto it = node->results.find(result_key_value);
        if (it != node->results.end()) {
            ++cache_stats.subtree_hits;
            return it->second;
        }
    }
    const auto cold_key = cold_result_key(board, player, opp, main_player, temp,
                                           path_w, static_cast<int>(branch.size()),
                                           tactical_count, ext);
    if (cold_key.has_value() && cold_results_.has_value()) {
        auto it = cold_results_->find(*cold_key);
        if (it != cold_results_->end()) {
            const RecursiveResult value = it->second.value;
            const TreeNodePtr source = it->second.source;
            if (node && source && source->result_epoch == tree_epoch
                && source->results.find(result_key_value) != source->results.end()
                && source->results[result_key_value] == value
                && source->move_result.has_value() && source->move_result->complete) {
                copy_cold_subtree(node, source);
                ++cache_stats.cold_result_hits;
                ++cache_stats.subtree_hits;
                return value;
            }
        }
    }
    const bool full = !root_pass_.has_value() || root_pass_->mode == "full";
    if (full) {
        RecursiveResult value = recursive_impl(board, player, opp, main_player, temp,
                                               branch, ctx_branch, cache, trace,
                                               indent, path_w);
        save_tree_result(node, result_key_value, value);
        if (cold_key.has_value() && node && cold_results_.has_value()
            && node->move_result.has_value() && node->move_result->complete) {
            if (cold_results_->find(*cold_key) == cold_results_->end()) {
                (*cold_results_)[*cold_key] = ColdEntry{value, node};
            }
        }
        return value;
    }
    // proof 模式（实验/旧结构）：按路径记录完整与不完整结果。
    const PathKey key = point_path_key(branch);
    const bool initially_incomplete =
        root_pass_->incomplete.find(key) == root_pass_->incomplete.end();
    root_pass_->stack.push_back(initially_incomplete);
    RecursiveResult value{};
    try {
        value = recursive_impl(board, player, opp, main_player, temp, branch,
                               ctx_branch, cache, trace, indent, path_w);
    } catch (...) {
        root_pass_->stack.pop_back();
        throw;
    }
    const bool complete = root_pass_->stack.back();
    root_pass_->stack.pop_back();
    if (complete) {
        root_pass_->complete[key] = value;
        save_tree_result(node, result_key_value, value);
    } else {
        root_pass_->incomplete.insert(key);
        if (!root_pass_->stack.empty()) root_pass_->stack.back() = false;
    }
    return value;
}

RecursiveResult DeepSearch::recursive_impl(
    Board& board, int player, int opp, int main_player, double temp,
    std::vector<BranchStep>& branch, std::vector<StepContext>& ctx_branch,
    std::unordered_map<PathKey, RecursiveResult, PathKeyHash>& cache,
    bool trace, int indent, double path_w) {
    (void)trace;
    (void)indent;
    const PathKey key = point_path_key(branch);
    auto cached = cache.find(key);
    if (cached != cache.end()) return cached->second;

    SearchCancellation::check();
    TreeNodePtr entry_node = position_node(board);
    const int tactical_count = tactical_count_of(ctx_branch, entry_node.get());
    temp = resume_temperature(entry_node, player, temp,
                              static_cast<int>(branch.size()), true);
    if (temperature_exhausted(board, player, temp, tactical_count,
                              resume_blocked(entry_node, player, true),
                              extension_state(ctx_branch, entry_node.get())[0],
                              static_cast<int>(branch.size()))) {
        const double value = cutoff_leaf(board, entry_node, branch, ctx_branch,
                                         player, player, temp, path_w, true);
        RecursiveResult result{value, 0, 0, 0, 1, 0, {}};
        cache[key] = result;
        return result;
    }
    if (entry_node) entry_node->frontier.reset();
    std::vector<Candidate> cands = candidate_points(board, player, 5,
                                                    static_cast<int>(branch.size()));
    // A miss at entry may have become a proof during candidate repair.
    if (auto proof=tactical_proof(search_,player)) {
        const bool won=proof->winner==player;
        store_proven_move(entry_node,proof->winner,main_player);
        return {proof->winner==main_player ? WIN_SCORE : -WIN_SCORE,
                won ? STATE_WIN : STATE_LOSE,int(won),int(!won),1,
                won ? STATE_WIN : STATE_LOSE,{}};
    }
    if (cands.empty()) {
        const auto score = no_defense_leaf(board, entry_node, branch, ctx_branch,
                                           main_player, player, temp, path_w);
        RecursiveResult result;
        if (score.has_value()) {
            result = RecursiveResult{*score, -1, 0, 1, 1, -1, {}};
        } else {
            result = RecursiveResult{0.0, 0, 0, 0, 1, 0, {}};
        }
        cache[key] = result;
        return result;
    }
    std::vector<double> cand_ws;
    cand_ws.reserve(cands.size());
    for (const auto& cand : cands) cand_ws.push_back(cand.w);
    std::vector<WeightedBranch> raw;
    raw.reserve(cands.size());
    for (const auto& cand : cands) {
        const double q = step_quality(cand.w, cand_ws);
        raw.push_back(WeightedBranch{path_w * q, cand.r, cand.c, cand.w});
    }
    std::vector<WeightedBranch> kept = prune_branches(raw);
    kept = cache_edges(board, entry_node, player, kept, temp, main_player);

    std::vector<std::pair<double, double>> weighted;
    std::vector<int> cand_states;
    std::vector<int> new_cand_states;
    std::vector<int> cand_wins;
    std::vector<int> cand_losses;
    std::vector<int> cand_totals;
    const auto [tactical_reason, tactical_points] = tactical_result(board, player);

    for (const auto& item : kept) {
        const int r = item.r;
        const int c = item.c;
        const double w = item.weight;
        const double candidate_path_w = item.path_weight;
        if (board[r][c] != EMPTY) continue;
        const bool is_tactical = contains_point(tactical_points, r, c);
        StepContext ctx = make_ctx(board, player, main_player, w, cand_ws, cands,
                                   is_tactical, temp, static_cast<int>(branch.size()));
        ctx.tactical_count = advance_tactical_count(tactical_count, is_tactical);
        prepare_extension_step(ctx, board, player, temp, is_tactical,
                               extension_state(ctx_branch, entry_node.get()));

        branch.push_back(BranchStep{r, c, player, w});
        ctx_branch.push_back(ctx);
        double score = 0.0;
        int branch_state = 0;
        int new_branch_state = 0;
        int cw = 0;
        int cl = 0;
        int c_total = 0;
        try {
            LineScope line_scope(*this, {r, c});
            with_simulated_move(search_, board, r, c, player, [&]() {
                finish_extension_step(ctx_branch.back(), board, player, is_tactical && (tactical_reason == "my-vcf-proof" || tactical_reason == "my-vct-proof"));
                TreeNodePtr tree_node = remember_position(board, branch);
                save_extension_state(tree_node, ctx_branch.back());
                if (tree_node) tree_node->tactical_count = ctx_branch.back().tactical_count;
                double temp_after = temp - path_temperature_cost(
                    w, is_tactical, tactical_count, temp);
                temp_after = resume_temperature(tree_node, player, temp_after,
                                                static_cast<int>(branch.size()));
                const bool direct = check_win(board,r,c,player) ||
                    (is_tactical && (tactical_reason=="my-vcf-proof" || tactical_reason=="my-vct-proof"));
                const auto proof = direct ? std::nullopt : tactical_proof(search_,opp);
                if (direct || proof) {
                    const int winner=direct ? player : proof->winner;
                    ctx_branch.back().fatal=winner==player;
                    score=winner==main_player ? WIN_SCORE : -WIN_SCORE;
                    branch_state=new_branch_state=winner==player ? STATE_WIN : STATE_LOSE;
                    cw=int(winner==main_player);
                    cl=1-cw;
                    c_total=1;
                    store_proven_move(tree_node,winner,main_player);
                    return;
                } else if (temperature_exhausted(
                               board, opp, temp_after, ctx_branch.back().tactical_count,
                               resume_blocked(tree_node, player),
                               ctx_branch.back().extension_state[0],
                               static_cast<int>(branch.size()))) {
                    ctx_branch.back().fatal = has_forcing_threat(player) ? 1 : 0;
                    score = cutoff_leaf(board, tree_node, branch, ctx_branch,
                                        player, opp, temp_after, candidate_path_w);
                    branch_state = new_branch_state = 0;
                    cw = cl = 0;
                    c_total = 1;
                } else {
                    if (tree_node) tree_node->frontier.reset();
                    ctx_branch.back().fatal = has_forcing_threat(player) ? 1 : 0;
                    std::vector<Candidate> opp_pts = candidate_points(
                        board, opp, 5, static_cast<int>(branch.size()));
                    if (opp_pts.empty()) {
                        const auto proof_score = no_defense_leaf(
                            board, tree_node, branch, ctx_branch, main_player, opp,
                            temp_after, candidate_path_w);
                        if (!proof_score.has_value()) {
                            score = cutoff_leaf(board, tree_node, branch, ctx_branch,
                                                player, opp, temp_after,
                                                candidate_path_w);
                        } else {
                            score = *proof_score;
                        }
                        branch_state = new_branch_state = proof_score.has_value() ? 1 : 0;
                        cw = proof_score.has_value() ? 1 : 0;
                        cl = 0;
                        c_total = 1;
                    } else {
                        const auto [opp_reason, opp_tactical_points] =
                            tactical_result(board, opp);
                        std::vector<double> opp_cand_ws;
                        for (const auto& p : opp_pts) opp_cand_ws.push_back(p.w);
                        std::vector<WeightedBranch> opp_raw;
                        for (const auto& p : opp_pts) {
                            const double oq = step_quality(p.w, opp_cand_ws);
                            opp_raw.push_back(WeightedBranch{
                                candidate_path_w * oq, p.r, p.c, p.w});
                        }
                        std::vector<WeightedBranch> opp_kept = prune_branches(opp_raw);
                        opp_kept = cache_edges(board, tree_node, opp, opp_kept,
                                               temp_after, main_player);
                        std::vector<std::pair<double, double>> opp_weighted;
                        std::vector<int> opp_states;
                        std::vector<int> grandchild_states;
                        cw = 0;
                        cl = 0;
                        c_total = 0;
                        for (const auto& opp_item : opp_kept) {
                            const int or_ = opp_item.r;
                            const int oc = opp_item.c;
                            const double ow = opp_item.weight;
                            const double reply_path_w = opp_item.path_weight;
                            if (board[or_][oc] != EMPTY) continue;
                            const bool opp_is_tactical =
                                contains_point(opp_tactical_points, or_, oc);
                            const double temp2 = temp_after - path_temperature_cost(
                                ow, opp_is_tactical,
                                ctx_branch.back().tactical_count, temp_after);
                            StepContext ctx_b = make_ctx(
                                board, opp, main_player, ow, opp_cand_ws, opp_pts,
                                opp_is_tactical, temp2,
                                static_cast<int>(branch.size()));
                            ctx_b.tactical_count = advance_tactical_count(
                                ctx_branch.back().tactical_count, opp_is_tactical);
                            prepare_extension_step(
                                ctx_b, board, opp, temp_after, opp_is_tactical,
                                extension_state(ctx_branch, tree_node.get()));
                            branch.push_back(BranchStep{or_, oc, opp, ow});
                            ctx_branch.push_back(ctx_b);
                            double child = 0.0;
                            try {
                                LineScope line_scope(*this, {or_, oc});
                                with_simulated_move(search_, board, or_, oc, opp, [&]() {
                                    finish_extension_step(ctx_branch.back(), board, opp, opp_is_tactical && (opp_reason == "my-vcf-proof" || opp_reason == "my-vct-proof"));
                                    TreeNodePtr reply_node =
                                        remember_position(board, branch);
                                    save_extension_state(reply_node, ctx_branch.back());
                                    if (reply_node) {
                                        reply_node->tactical_count =
                                            ctx_branch.back().tactical_count;
                                    }
                                    const bool opp_won = check_win(board, or_, oc, opp) ||
                                        (opp_is_tactical && (opp_reason == "my-vcf-proof" || opp_reason == "my-vct-proof"));
                                    ctx_branch.back().fatal =
                                        (opp_won || has_forcing_threat(opp)) ? 1 : 0;
                                    if (opp_won) {
                                        child = leaf_score_cached(
                                            board, branch, "lose", player, ctx_branch);
                                        const int st = 1;
                                        opp_states.push_back(st);
                                        store_proven_move(reply_node,opp,main_player);
                                        cw += 0;
                                        cl += st == 1 ? 1 : 0;
                                        c_total += 1;
                                    } else {
                                        const RecursiveResult child_res = recursive(
                                            board, player, opp, main_player, temp2,
                                            branch, ctx_branch, cache, trace,
                                            indent + 1, reply_path_w);
                                        child = child_res.score;
                                        opp_states.push_back(-child_res.state);
                                        grandchild_states.insert(
                                            grandchild_states.end(),
                                            child_res.next_states.begin(),
                                            child_res.next_states.end());
                                        cw += child_res.wins;
                                        cl += child_res.losses;
                                        c_total += child_res.total;
                                    }
                                });
                            } catch (...) {
                                ctx_branch.pop_back();
                                branch.pop_back();
                                throw;
                            }
                            ctx_branch.pop_back();
                            branch.pop_back();
                            opp_weighted.push_back({reply_path_w, child});
                            if (!opp_states.empty() && opp_states.back() == 1) {
                                mark_state_cut(tree_node, "opponent_winning_reply");
                                break;
                            }
                        }
                        score = weighted_average(opp_weighted);
                        opp_states = pending_state(tree_node, std::move(opp_states));
                        const int opp_layer = merge_fatal_states(opp_states);
                        if (opp_layer == 1) cl += 1;
                        else if (opp_layer == -1) cw += 1;
                        c_total += 1;
                        new_branch_state =
                            merge_child_states(opp_states, grandchild_states);
                        branch_state = state_forced(new_branch_state);
                    }
                }
                score = hard_score(new_branch_state, player, main_player, score);
                update_frontier(tree_node, score, new_branch_state);
                store_cached_move(tree_node, score, new_branch_state, cw, cl,
                                  c_total, main_player);
                if (tree_node) {
                    new_branch_state = tree_node->move_result->state;
                    branch_state = state_forced(new_branch_state);
                    score = tree_node->move_result->score;
                }
            });
        } catch (...) {
            ctx_branch.pop_back();
            branch.pop_back();
            throw;
        }
        ctx_branch.pop_back();
        branch.pop_back();
        weighted.push_back({candidate_path_w, score});
        cand_states.push_back(branch_state);
        new_cand_states.push_back(new_branch_state);
        cand_wins.push_back(cw);
        cand_losses.push_back(cl);
        cand_totals.push_back(c_total);
        if (branch_state == 1) {
            mark_state_cut(entry_node, "winning_choice");
            break;
        }
    }

    double val = weighted_average(weighted);
    cand_states = pending_state(entry_node, std::move(cand_states));
    new_cand_states = pending_state(entry_node, std::move(new_cand_states));
    const int node_state = merge_fatal_states(cand_states);
    const int new_node_state = node_state;
    val = hard_score(node_state, player, main_player, val);
    int n_win = 0;
    int n_lose = 0;
    int n_total = 1;
    for (int v : cand_wins) n_win += v;
    for (int v : cand_losses) n_lose += v;
    for (int v : cand_totals) n_total += v;
    if (node_state == 1) n_win += 1;
    if (node_state == -1) n_lose += 1;
    RecursiveResult result{val, node_state, n_win, n_lose, n_total,
                           new_node_state, new_cand_states};
    cache[key] = result;
    return result;
}

// ===========================================================================
// Cached continuation
// ===========================================================================

std::optional<MoveResult> DeepSearch::continue_cached_move(
    Board& board, const TreeNodePtr& node, int main_player,
    std::vector<BranchStep>& branch, std::vector<StepContext>& contexts,
    double temperature, double path_weight) {
    if (!node) return std::nullopt;
    if (!branch.empty()) {
        if (auto proof=tactical_proof(search_,3-node->mover)) {
            store_proven_move(node,proof->winner,main_player);
            return node->move_result;
        }
    }
    auto value = node->move_result;
    if (value.has_value()) {
        if (node->continued_epoch == tree_epoch
            || (value->complete && state_forced(value->state) != 0)) {
            ++cache_stats.subtree_hits;
            return value;
        }
    }
    SearchCancellation::check();
    CompetitionClock* clock = competition_.get();
    if (clock != nullptr && clock->first_pass && branch.size() >= 8
        && ((node->edges.has_value() && !node->edges->empty())
            || node->frontier.has_value())
        && !clock->settling()) {
        clock->paused.insert(node.get());
        return std::nullopt;
    }
    if (node->edges.has_value() && !node->edges->empty()) {
        walk_cached_edges(board, node, main_player, branch, contexts);
        return node->move_result;
    }
    const auto frontier = node->frontier;
    if (frontier.has_value()) {
        if (frontier->epoch >= tree_epoch) return value;
        temperature = resume_temperature(node, frontier->player, frontier->temperature,
                                         static_cast<int>(branch.size()),
                                         frontier->before_move);
        if (resume_blocked(node, frontier->player, frontier->before_move)) {
            if (!value && assist_root_) {
                const double score = cutoff_leaf(board, node, branch, contexts, main_player,
                    3-node->mover, frontier->temperature, frontier->path_weight, frontier->before_move);
                store_cached_move(node, score, STATE_NONE, 0, 0, 1, main_player);
                return node->move_result;
            }
            node->continued_epoch = tree_epoch;
            return value;
        }
        path_weight = frontier->path_weight;
    } else if (value.has_value() && value->complete) {
        node->continued_epoch = tree_epoch;
        return value;
    }
    const int mover = node->mover;
    if (!branch.empty() && check_win(board, branch.back().r, branch.back().c, mover)) {
        const std::string status = mover == main_player ? "win" : "lose";
        const double score = leaf_score_cached(board, branch, status, main_player,
                                               contexts);
        store_cached_move(node, score, STATE_WIN, mover == main_player ? 1 : 0,
                          mover != main_player ? 1 : 0, 1, main_player);
    } else if (mover != main_player && clock == nullptr) {
        std::unordered_map<PathKey, RecursiveResult, PathKeyHash> local_cache;
        recursive(board, main_player, 3 - main_player, main_player, temperature,
                  branch, contexts, local_cache, false, 0, path_weight);
    } else {
        expand_cached_leaf(board, node, main_player, temperature, path_weight,
                           branch, contexts);
    }
    if (clock != nullptr && clock->paused.find(node.get()) != clock->paused.end()) {
        return std::nullopt;
    }
    if (!node->move_result.has_value()) {
        throw std::runtime_error("叶子续推未保存完整落子结果");
    }
    return node->move_result;
}

void DeepSearch::walk_cached_edges(Board& board, const TreeNodePtr& node,
                                   int main_player,
                                   std::vector<BranchStep>& branch,
                                   std::vector<StepContext>& contexts) {
    if (!node) throw std::runtime_error("旧子树回传时缺少节点");
    if (!branch.empty()) {
        if (auto proof=tactical_proof(search_,3-node->mover)) {
            store_proven_move(node,proof->winner,main_player);
            return;
        }
    }
    if (node->assist_source) import_assist_children(node, main_player);
    activate_tactical_batch(node);
    CompetitionClock* clock = competition_.get();
    bool deferred = false;
    const std::vector<Edge> edges = node->edges.has_value() ? *node->edges
                                                            : std::vector<Edge>{};
    std::unordered_set<int> pending_codes;
    for (const auto& edge : node->pending_edges) {
        pending_codes.insert(move_code(edge.r, edge.c, edge.player));
    }
    bool broke = false;
    for (const auto& edge : edges) {
        if (pending_codes.find(move_code(edge.r, edge.c, edge.player))
            != pending_codes.end()) {
            continue;
        }
        if (clock != nullptr) clock->settling();
        TreeNodePtr child;
        auto cit = node->children.find(move_key(edge));
        if (cit != node->children.end()) child = cit->second;
        const auto value = child ? child->move_result : std::nullopt;
        // A newly inherited proof must be checked on the actual child
        // position even if the old tree already has a complete value.
        const bool ready=value && value->complete &&
            (state_forced(value->state)!=0 || child->continued_epoch==tree_epoch);
        if (board[edge.r][edge.c] != EMPTY) {
            throw std::runtime_error("缓存分支包含已占点");
        }
        if (ready) {
            if (!child->terminal && search_.threat_graph) {
                with_simulated_move(search_,board,edge.r,edge.c,edge.player,[&] {
                    if (auto proof=tactical_proof(search_,3-edge.player))
                        store_proven_move(child,proof->winner,main_player);
                });
            }
            ++cache_stats.subtree_hits;
            if (child->move_result->state==STATE_WIN) {
                mark_state_cut(node,"cached_winning_reply");
                broke=true;
                break;
            }
            continue;
        }
        const WeightedPoints tactical_points = tactical_result(board, edge.player).second;
        const bool is_tactical = contains_point(tactical_points, edge.r, edge.c);
        const int count = child
            ? child->tactical_count
            : advance_tactical_count(node->tactical_count, is_tactical);
        StepContext context{};
        context.camp = edge.player == main_player ? 1 : 0;
        context.move_w = edge.weight;
        context.temp = edge.temperature;
        context.depth = static_cast<int>(branch.size());
        context.fatal = 0;
        context.tactical_count = count;
        if (child && value.has_value()) {
            context.extension_state = child->extension_state;
        } else {
            const double before_temperature = node->branch_temperature.has_value()
                ? *node->branch_temperature : edge.temperature;
            prepare_extension_step(context, board, edge.player, before_temperature,
                                   is_tactical, extension_state(contexts, node.get()));
        }
        branch.push_back(BranchStep{edge.r, edge.c, edge.player, edge.weight});
        contexts.push_back(context);
        TreeNodePtr current_child;
        try {
            LineScope line_scope(*this, {edge.r, edge.c});
            with_simulated_move(search_, board, edge.r, edge.c, edge.player, [&]() {
                const bool five=check_win(board,edge.r,edge.c,edge.player);
                if (!five) finish_extension_step(contexts.back(), board, edge.player);
                current_child = remember_position(board, branch);
                if (current_child) current_child->tactical_count = count;
                save_extension_state(current_child, contexts.back());
                if (current_child != nullptr) {
                    if (five) {
                        store_proven_move(current_child,edge.player,main_player);
                        return;
                    }
                    if (auto proof=tactical_proof(search_,3-edge.player)) {
                        store_proven_move(current_child,proof->winner,main_player);
                        return;
                    }
                    const bool vcf_proof = node->selection_reason.has_value()
                        && *node->selection_reason == "my-vcf-proof";
                    if (vcf_proof) {
                        auto tit = node->pos->tactical.find(edge.player);
                        const bool in_tactical = tit != node->pos->tactical.end()
                            && contains_point(tit->second.second, edge.r, edge.c);
                        if (in_tactical) {
                            store_proven_move(current_child,edge.player,main_player);
                        } else {
                            continue_cached_move(board, current_child, main_player,
                                                 branch, contexts, edge.temperature,
                                                 edge.path_weight);
                        }
                    } else {
                        continue_cached_move(board, current_child, main_player,
                                             branch, contexts, edge.temperature,
                                             edge.path_weight);
                    }
                }
            });
        } catch (...) {
            contexts.pop_back();
            branch.pop_back();
            throw;
        }
        contexts.pop_back();
        branch.pop_back();
        if (clock != nullptr && current_child
            && clock->paused.find(current_child.get()) != clock->paused.end()) {
            deferred = true;
            continue;
        }
        if (current_child && current_child->move_result.has_value()
            && current_child->move_result->state == STATE_WIN) {
            mark_state_cut(node, "cached_winning_reply");
            broke = true;
            break;
        }
    }
    if (!broke && deferred) {
        if (clock != nullptr) clock->paused.insert(node.get());
        return;
    }
    if (!aggregate_cached_move(node, main_player).has_value()) {
        throw std::runtime_error("旧子树回传时没有任何可用分支结果");
    }
}

void DeepSearch::expand_cached_leaf(Board& board, const TreeNodePtr& node,
                                    int main_player, double temperature,
                                    double path_weight,
                                    std::vector<BranchStep>& branch,
                                    std::vector<StepContext>& contexts) {
    if (!node) return;
    CompetitionClock* clock = competition_.get();
    const int opp = 3 - (clock != nullptr ? node->mover : main_player);
    const bool exhausted = temperature_exhausted(
        board, opp, temperature, node->tactical_count, false,
        extension_state(contexts, node.get())[0],
        static_cast<int>(branch.size()));
    if (!exhausted && clock != nullptr && !clock->settling()
        && clock->first_pass && branch.size() >= 8) {
        clock->paused.insert(node.get());
        return;
    }
    std::vector<Candidate> cands;
    if (exhausted || (clock != nullptr && clock->settling())) {
        if (node->move_result.has_value() && node->move_result->complete) {
            node->continued_epoch = tree_epoch;
            return;
        }
    } else {
        cands = candidate_points(board, opp, CAND_N_FULL,
                                 static_cast<int>(branch.size()));
    }
    if (cands.empty()) {
        if (no_defense_leaf(board, node, branch, contexts, main_player, opp,
                            temperature, path_weight).has_value()) {
            return;
        }
        const double score = cutoff_leaf(board, node, branch, contexts, main_player,
                                         opp, temperature, path_weight,
                                         opp == main_player);
        store_cached_move(node, score, 0, 0, 0, 1, main_player);
        return;
    }
    std::vector<double> weights;
    for (const auto& cand : cands) weights.push_back(cand.w);
    std::vector<WeightedBranch> raw;
    for (const auto& cand : cands) {
        raw.push_back(WeightedBranch{path_weight * step_quality(cand.w, weights),
                                     cand.r, cand.c, cand.w});
    }
    std::vector<WeightedBranch> kept = prune_branches(raw);
    cache_edges(board, node, opp, kept, temperature, main_player);
    walk_cached_edges(board, node, main_player, branch, contexts);
}

std::vector<Ranked> DeepSearch::competition_rows(Board& board, int player) {
    CompetitionClock* clock = competition_.get();
    if (!clock) return {};
    TreeNodePtr root = tree_root;
    reset_leaf_eval_stats();
    try {
        std::vector<BranchStep> branch;
        std::vector<StepContext> contexts;
        walk_cached_edges(board, root, player, branch, contexts);
        if (clock->paused.find(root.get()) != clock->paused.end()) {
            clock->first_pass = false;
            clock->paused.clear();
            branch.clear();
            contexts.clear();
            walk_cached_edges(board, root, player, branch, contexts);
        }
        clock->first_pass = false;
        while (!root->pending_edges.empty() && !root->batch_moves.empty()) {
            bool all_lose = true;
            for (const auto& key : root->batch_moves) {
                auto it = root->children.find(key);
                if (it == root->children.end() || !it->second
                    || !it->second->move_result.has_value()
                    || it->second->move_result->state != STATE_LOSE) {
                    all_lose = false;
                    break;
                }
            }
            if (!all_lose) break;
            open_pending_root_batch(root);
            branch.clear();
            contexts.clear();
            walk_cached_edges(board, root, player, branch, contexts);
        }
    } catch (const ReturnMove&) {
        clock->interrupted = true;
    }
    std::vector<Ranked> rows;
    std::optional<Point> unknown;
    // 正常建树时 edges 已含待展开批次。按原顺序只取一个合法兜底，
    // 不让坐标排序、重复出现的边或未开放批次覆盖已有选择。
    auto legal = [&](const Edge& edge) {
        return edge.player == player && edge.r >= 0 && edge.r < SIZE
            && edge.c >= 0 && edge.c < SIZE && board[edge.r][edge.c] == EMPTY;
    };
    if (root->edges) {
        for (const auto& edge : *root->edges) {
            if (!legal(edge)) continue;
            auto it = root->children.find(move_key(edge));
            TreeNodePtr child = it == root->children.end() ? nullptr : it->second;
            if (!child || !child->move_result.has_value()
                || (clock->interrupted && child->continued_epoch != tree_epoch
                    && state_forced(child->move_result->state) == 0)) {
                if (!unknown) unknown = Point{edge.r, edge.c};
                continue;
            }
            const MoveResult& value = *child->move_result;
            Ranked row = candidate_result(edge.r, edge.c, value.score, value.state);
            row.score_complete = value.complete;
            rows.push_back(row);
        }
    }
    if (clock->interrupted && std::all_of(rows.begin(), rows.end(),
            [](const Ranked& row) { return row.state == STATE_LOSE; })) {
        if (!unknown) {
            for (const auto& edge : root->pending_edges) {
                if (!legal(edge) || root->children.count(move_key(edge))) continue;
                unknown = Point{edge.r, edge.c};
                break;
            }
        }
        if (unknown) {
            Ranked fallback = candidate_result(unknown->first, unknown->second, 0.0);
            fallback.score_complete = false;
            rows.push_back(fallback);
        }
    }
    return sort_ranked(std::move(rows));
}

// ===========================================================================
// Cached turn (cross-turn continuation)
// ===========================================================================

std::optional<CachedTurnResult> DeepSearch::cached_turn(
    Board& board, int player,
    const std::optional<std::vector<RootConstraint>>& required_roots) {
    TreeNodePtr node = tree_root;
    if (!node) return std::nullopt;
    if (node->board != position_key(board)) return std::nullopt;
    if (node->main_player != player) return std::nullopt;
    if (competition_ && !(node->edges.has_value() && !node->edges->empty())) {
        return std::nullopt;
    }
    if (required_roots.has_value()) {
        std::vector<RootConstraint> actual;
        if (node->edges.has_value()) {
            for (const auto& edge : *node->edges) {
                actual.push_back(RootConstraint{edge.r, edge.c, edge.player, edge.weight});
            }
        }
        if (!(actual == *required_roots)) return std::nullopt;
    }
    if (node->edges && tactical_proof(search_,player)) {
        CachedTurnResult hit;
        for (const auto& e : *node->edges)
            if (e.player==player && board[e.r][e.c]==EMPTY)
                hit.points.push_back({{e.r,e.c},e.weight});
        hit.rows=proven_rows(player,hit.points);
        if (!hit.rows.empty()) {
            hit.reason=node->selection_reason;
            return hit;
        }
    }
    const GearContext current_gear = gear_context_impl(search_);
    if (node->gear_context.has_value() && *node->gear_context != current_gear) {
        return std::nullopt;
    }
    if (!node->edges.has_value() && !node->frontier.has_value()) return std::nullopt;
    if (!tree_signature.has_value() || *tree_signature != reuse_signature()) {
        return std::nullopt;
    }
    begin_search_cache(board, false);
    auto cleanup = [&]() {
        reuse_active = false;
        cache_positions_.clear();
        cache_paths_.clear();
        cold_results_.reset();
    };
    CachedTurnResult output{};
    try {
        reset_leaf_eval_stats();
        if (competition_) {
            output.rows = competition_rows(board, player);
            if (node->edges.has_value()) {
                for (const auto& edge : *node->edges) {
                    output.points.push_back({{edge.r, edge.c}, edge.weight});
                }
            }
            output.reason = node->selection_reason;
            refresh_root_contribution_report(output.rows);
            cleanup();
            return output;
        }
        std::vector<BranchStep> branch;
        std::vector<StepContext> contexts;
        continue_cached_move(board, node, player, branch, contexts, T0, 1.0);
        const std::vector<Edge> edges = node->edges.has_value() ? *node->edges
                                                                : std::vector<Edge>{};
        while (!node->pending_edges.empty()) {
            std::unordered_set<int> pending_codes;
            for (const auto& edge : node->pending_edges) {
                pending_codes.insert(move_code(edge.r, edge.c, edge.player));
            }
            std::vector<TreeNodePtr> available;
            for (const auto& edge : edges) {
                if (pending_codes.find(move_code(edge.r, edge.c, edge.player))
                    != pending_codes.end()) continue;
                auto it = node->children.find(move_key(edge));
                available.push_back(it == node->children.end() ? nullptr : it->second);
            }
            if (available.empty()) break;
            bool all_lose = true;
            for (const auto& child : available) {
                if (!child || !child->move_result.has_value()
                    || child->move_result->state != STATE_LOSE) {
                    all_lose = false;
                    break;
                }
            }
            if (!all_lose) break;
            open_pending_root_batch(node);
            branch.clear();
            contexts.clear();
            walk_cached_edges(board, node, player, branch, contexts);
        }
        for (const auto& edge : edges) {
            if (edge.player == player) {
                output.points.push_back({{edge.r, edge.c}, edge.weight});
            }
        }
        std::vector<Ranked> rows;
        for (const auto& edge : edges) {
            if (edge.player != player || board[edge.r][edge.c] != EMPTY) continue;
            auto child_it = node->children.find(move_key(edge));
            TreeNodePtr child = child_it == node->children.end() ? nullptr : child_it->second;
            if (!child || !child->move_result.has_value()) {
                const bool forced = node->move_result.has_value()
                    && state_forced(node->move_result->state) != 0;
                bool pending = false;
                for (const auto& pending_edge : node->pending_edges) {
                    if (pending_edge.r == edge.r && pending_edge.c == edge.c
                        && pending_edge.player == edge.player) {
                        pending = true;
                        break;
                    }
                }
                if (forced || pending) continue;
                throw std::runtime_error("缓存候选缺少落子节点结果");
            }
            const MoveResult& value = *child->move_result;
            const double ratio = state_forced(value.state) != 0
                ? 0.0 : fatal_ratio(value.wins, value.losses, value.total);
            Ranked row = candidate_result(edge.r, edge.c, value.score,
                                          value.state, ratio);
            row.score_complete = value.complete;
            rows.push_back(row);
        }
        if (rows.empty()) {
            if (!node->move_result.has_value()) {
                throw std::runtime_error("缓存候选缺少根结果");
            }
            const MoveResult& value = *node->move_result;
            if (node->frontier.has_value()
                && node->frontier->leaf_end_reason == "no_common_defense") {
                const auto point = defense_fallback_impl(
                    search_, board, player,
                    node->selection_reason.value_or(""));
                if (point.has_value()) {
                    rows.push_back(candidate_result(point->first, point->second,
                                                    value.score, STATE_LOSE));
                }
            } else {
                const std::vector<Candidate> cands = candidate_points(
                    board, player, CAND_N_FULL);
                output.points.clear();
                for (const auto& cand : cands) {
                    output.points.push_back({{cand.r, cand.c}, cand.w});
                    rows.push_back(candidate_result(cand.r, cand.c, value.score));
                }
            }
        }
        output.rows = sort_ranked(std::move(rows));
        ++cache_stats.subtree_hits;
        refresh_root_contribution_report(output.rows);
        cleanup();
        return output;
    } catch (...) {
        clear_search_cache();
        cleanup();
        throw;
    }
}

// ===========================================================================
// Root ranking
// ===========================================================================

std::vector<Ranked> DeepSearch::rank_candidates_impl(
    Board& board, WeightedPoints points, int player, bool trace,
    bool complete_scores, std::optional<double> temperature) {
    (void)complete_scores;
    if (root_pass_.has_value()) {
        return rank_candidates_pass(board, std::move(points), player, trace);
    }
    RootPass pass{};
    pass.mode = "full";
    pass.t0 = temperature.has_value() ? *temperature : initial_temperature();
    root_pass_ = std::move(pass);
    try {
        auto result = rank_candidates_pass(board, std::move(points), player, trace);
        root_pass_.reset();
        return result;
    } catch (...) {
        root_pass_.reset();
        throw;
    }
}

std::vector<Ranked> DeepSearch::rank_candidates_pass(Board& board, WeightedPoints cands,
                                                     int player, bool trace) {
    (void)trace;
    reset_leaf_eval_stats();
    if (cands.empty()) return {};
    const double t0 = root_pass_.has_value() ? root_pass_->t0 : initial_temperature();
    std::unordered_map<PathKey, RecursiveResult, PathKeyHash> local_cache;
    std::unordered_map<PathKey, RecursiveResult, PathKeyHash>* cache_ptr = &local_cache;
    if (root_pass_.has_value()) {
        cache_ptr = root_pass_->mode == "proof" ? &root_pass_->proof
                                                : &root_pass_->complete;
    }
    auto& cache = *cache_ptr;
    const int opp = 3 - player;
    const int main_player = player;
    std::vector<Ranked> results;
    auto root_tactical = tactical_result(board, player);
    const std::string tactical_reason = std::move(root_tactical.first);
    const WeightedPoints tactical_points = std::move(root_tactical.second);

    for (std::size_t index = 0; index < cands.size(); ++index) {
        const int r = cands[index].first.first;
        const int c = cands[index].first.second;
        const double w = cands[index].second;
        if (root_pass_.has_value()) root_pass_->root = Point{r, c};
        if (board[r][c] != EMPTY) continue;
        const bool is_tactical = contains_point(tactical_points, r, c);
        SearchCancellation::check();
        TreeNodePtr entry_node = position_node(board);
        const double entry_temp = resume_temperature(entry_node, player, t0, 0, true);
        const int tactical_count = tactical_count_of({}, entry_node.get());
        const bool direct_win = is_tactical
            && ((tactical_reason == "my-vcf-proof" || tactical_reason == "my-vct-proof")
                || (TACTICAL_FREE_PLIES.has_value() && tactical_reason == "my-five"));
        if (!direct_win
            && (extension_limit_reached(extension_state({}, entry_node.get())[0])
                || (entry_temp <= 0.0
                    && (resume_blocked(entry_node, player, true)
                        || (path_temperature_cost(w, is_tactical, tactical_count,
                                                  entry_temp) > 0.0
                            && !minimum_depth_pending(0)))))) {
            std::vector<BranchStep> empty_branch;
            std::vector<StepContext> empty_ctx;
            const double value = cutoff_leaf(board, entry_node, empty_branch, empty_ctx,
                                             player, player, entry_temp, 1.0, true);
            store_cached_move(entry_node, value, 0, 0, 0, 1, main_player);
            results.push_back(candidate_result(r, c, value));
            continue;
        }
        if (entry_node) entry_node->frontier.reset();
        const std::vector<Candidate> root_cands = candidate_points(board, player, 5);
        std::vector<double> cand_ws;
        for (const auto& cand : root_cands) cand_ws.push_back(cand.w);
        StepContext ctx = make_ctx(board, player, main_player, w, cand_ws,
                                   root_cands, is_tactical, entry_temp, 0);
        ctx.tactical_count = advance_tactical_count(tactical_count, is_tactical);
        prepare_extension_step(ctx, board, player, entry_temp, is_tactical,
                               extension_state({}, entry_node.get()));
        std::vector<BranchStep> branch{{r, c, player, w}};
        std::vector<StepContext> ctx_branch{ctx};
        double val = 0.0;
        int root_state = 0;
        int new_root_state = 0;
        int cw = 0;
        int cl = 0;
        int c_total = 0;
        TreeNodePtr tree_node;
        try {
            LineScope line_scope(*this, {r, c});
            with_simulated_move(search_, board, r, c, player, [&]() {
                finish_extension_step(ctx_branch.back(), board, player, is_tactical && (tactical_reason == "my-vcf-proof" || tactical_reason == "my-vct-proof"));
                tree_node = remember_position(board, branch);
                save_extension_state(tree_node, ctx_branch.back());
                if (tree_node) tree_node->tactical_count =
                    ctx_branch.back().tactical_count;
                double temp_after = entry_temp - path_temperature_cost(
                    w, is_tactical, tactical_count, entry_temp);
                temp_after = resume_temperature(tree_node, player, temp_after,
                                                static_cast<int>(branch.size()));
                const bool direct = check_win(board,r,c,player) ||
                    (is_tactical && (tactical_reason=="my-vcf-proof" || tactical_reason=="my-vct-proof"));
                const auto proof = direct ? std::nullopt : tactical_proof(search_,opp);
                if (direct || proof) {
                    const int winner=direct ? player : proof->winner;
                    ctx_branch.back().fatal=winner==player;
                    val=winner==main_player ? WIN_SCORE : -WIN_SCORE;
                    root_state=new_root_state=winner==player ? STATE_WIN : STATE_LOSE;
                    cw=int(winner==main_player);
                    cl=1-cw;
                    c_total=1;
                    store_proven_move(tree_node,winner,main_player);
                    return;
                } else if (temperature_exhausted(
                               board, opp, temp_after,
                               ctx_branch.back().tactical_count,
                               resume_blocked(tree_node, player),
                               ctx_branch.back().extension_state[0],
                               static_cast<int>(branch.size()))) {
                    ctx_branch.back().fatal = has_forcing_threat(player) ? 1 : 0;
                    val = cutoff_leaf(board, tree_node, branch, ctx_branch, player,
                                      opp, temp_after, 1.0);
                    root_state = new_root_state = 0;
                    cw = cl = 0;
                    c_total = 1;
                } else {
                    if (tree_node) tree_node->frontier.reset();
                    ctx_branch.back().fatal = has_forcing_threat(player) ? 1 : 0;
                    const std::vector<Candidate> opp_pts = candidate_points(
                        board, opp, 5, static_cast<int>(branch.size()));
                    if (opp_pts.empty()) {
                        const auto proof_score = no_defense_leaf(
                            board, tree_node, branch, ctx_branch, main_player, opp,
                            temp_after, 1.0);
                        if (!proof_score.has_value()) {
                            val = cutoff_leaf(board, tree_node, branch, ctx_branch,
                                              player, opp, temp_after, 1.0);
                        } else {
                            val = *proof_score;
                        }
                        root_state = new_root_state = proof_score.has_value() ? 1 : 0;
                        cw = proof_score.has_value() ? 1 : 0;
                        cl = 0;
                        c_total = 1;
                    } else {
                        const auto [opp_reason, opp_tactical_points] = tactical_result(board, opp);
                        std::vector<double> opp_cand_ws;
                        for (const auto& p : opp_pts) opp_cand_ws.push_back(p.w);
                        std::vector<WeightedBranch> opp_raw;
                        for (const auto& p : opp_pts) {
                            const double oq = step_quality(p.w, opp_cand_ws);
                            opp_raw.push_back(WeightedBranch{oq, p.r, p.c, p.w});
                        }
                        std::vector<WeightedBranch> opp_kept = prune_branches(opp_raw);
                        opp_kept = cache_edges(board, tree_node, opp, opp_kept,
                                               temp_after, main_player);
                        std::vector<std::pair<double, double>> opp_weighted;
                        std::vector<int> opp_states;
                        std::vector<int> grandchild_states;
                        cw = 0;
                        cl = 0;
                        c_total = 0;
                        for (const auto& opp_item : opp_kept) {
                            const int or_ = opp_item.r;
                            const int oc = opp_item.c;
                            const double ow = opp_item.weight;
                            const double oq = opp_item.path_weight;
                            if (board[or_][oc] != EMPTY) continue;
                            const bool opp_is_tactical =
                                contains_point(opp_tactical_points, or_, oc);
                            const double temp2 = temp_after - path_temperature_cost(
                                ow, opp_is_tactical,
                                ctx_branch.back().tactical_count, temp_after);
                            StepContext ctx_b = make_ctx(
                                board, opp, main_player, ow, opp_cand_ws, opp_pts,
                                opp_is_tactical, temp2,
                                static_cast<int>(branch.size()));
                            ctx_b.tactical_count = advance_tactical_count(
                                ctx_branch.back().tactical_count, opp_is_tactical);
                            prepare_extension_step(
                                ctx_b, board, opp, temp_after, opp_is_tactical,
                                extension_state(ctx_branch, tree_node.get()));
                            branch.push_back(BranchStep{or_, oc, opp, ow});
                            ctx_branch.push_back(ctx_b);
                            double child = 0.0;
                            try {
                                LineScope line_scope(*this, {or_, oc});
                                with_simulated_move(search_, board, or_, oc, opp, [&]() {
                                    finish_extension_step(ctx_branch.back(), board, opp, opp_is_tactical && (opp_reason == "my-vcf-proof" || opp_reason == "my-vct-proof"));
                                    TreeNodePtr reply_node =
                                        remember_position(board, branch);
                                    save_extension_state(reply_node, ctx_branch.back());
                                    if (reply_node) {
                                        reply_node->tactical_count =
                                            ctx_branch.back().tactical_count;
                                    }
                                    const bool opp_won = check_win(board, or_, oc, opp) ||
                                        (opp_is_tactical && (opp_reason == "my-vcf-proof" || opp_reason == "my-vct-proof"));
                                    ctx_branch.back().fatal =
                                        (opp_won || has_forcing_threat(opp)) ? 1 : 0;
                                    if (opp_won) {
                                        child = leaf_score_cached(
                                            board, branch, "lose", player, ctx_branch);
                                        const int st = 1;
                                        opp_states.push_back(st);
                                        store_proven_move(reply_node,opp,main_player);
                                        cl += 1;
                                        c_total += 1;
                                    } else {
                                        const RecursiveResult child_res = recursive(
                                            board, player, opp, main_player, temp2,
                                            branch, ctx_branch, cache, trace, 1, oq);
                                        child = child_res.score;
                                        opp_states.push_back(-child_res.state);
                                        grandchild_states.insert(
                                            grandchild_states.end(),
                                            child_res.next_states.begin(),
                                            child_res.next_states.end());
                                        cw += child_res.wins;
                                        cl += child_res.losses;
                                        c_total += child_res.total;
                                    }
                                });
                            } catch (...) {
                                ctx_branch.pop_back();
                                branch.pop_back();
                                throw;
                            }
                            ctx_branch.pop_back();
                            branch.pop_back();
                            opp_weighted.push_back({oq, child});
                            if (!opp_states.empty() && opp_states.back() == 1) {
                                mark_state_cut(tree_node, "opponent_winning_reply");
                                break;
                            }
                        }
                        val = weighted_average(opp_weighted);
                        opp_states = pending_state(tree_node, std::move(opp_states));
                        const int opp_layer = merge_fatal_states(opp_states);
                        if (opp_layer == 1) cl += 1;
                        else if (opp_layer == -1) cw += 1;
                        c_total += 1;
                        new_root_state =
                            merge_child_states(opp_states, grandchild_states);
                        root_state = state_forced(new_root_state);
                    }
                }
                val = hard_score(new_root_state, player, main_player, val);
                update_frontier(tree_node, val, new_root_state);
                store_cached_move(tree_node, val, new_root_state, cw, cl, c_total,
                                  main_player);
                if (tree_node) {
                    new_root_state = tree_node->move_result->state;
                    root_state = state_forced(new_root_state);
                    val = tree_node->move_result->score;
                }
            });
        } catch (...) {
            ctx_branch.pop_back();
            branch.pop_back();
            throw;
        }
        ctx_branch.pop_back();
        branch.pop_back();
        const double ratio = root_state == 0
            ? fatal_ratio(cw, cl, c_total) : 0.0;
        Ranked row = candidate_result(r, c, val, new_root_state, ratio);
        if (tree_node && tree_node->move_result.has_value()) {
            row.score_complete = tree_node->move_result->complete;
        }
        results.push_back(row);
        if (new_root_state == STATE_WIN) {
            mark_state_cut(entry_node, "winning_root");
            break;
        }
        if (results.size() == cands.size()) {
            bool all_lose = true;
            for (const auto& result : results) {
                if (result.state != STATE_LOSE) { all_lose = false; break; }
            }
            if (all_lose) {
                const std::vector<Edge> extra = open_pending_root_batch(entry_node);
                for (const auto& edge : extra) {
                    cands.push_back({{edge.r, edge.c}, edge.weight});
                }
            }
        }
    }
    return sort_ranked(std::move(results));
}

std::vector<Ranked> DeepSearch::rank_candidates_impl_trace(
    Board& board, const WeightedPoints& points, int player, bool trace,
    bool complete_scores) {
    tactical_work_left_ = 256;
    discovery_left_ = 128;
    const PosKey root_key = position_key(board);
    if (root_relief_ && root_relief_key_ == root_key && root_relief_player_ == player && tree_root) {
        clear_search_cache();
    }
    if (root_vcf_.has_value() && tree_root
        && !(tree_root->selection_reason.has_value()
             && *tree_root->selection_reason == "my-vcf-proof")) {
        clear_search_cache();
    }
    WeightedPoints filtered;
    for (const auto& item : points) {
        if (board[item.first.first][item.first.second] == EMPTY) {
            filtered.push_back(item);
        }
    }
    if (auto rows=proven_rows(player,filtered); !rows.empty()) return rows;
    std::vector<Candidate> ordered = ordered_candidates(board, player, filtered);
    WeightedPoints ordered_points;
    ordered_points.reserve(ordered.size());
    std::vector<RootConstraint> requested;
    for (const auto& cand : ordered) {
        ordered_points.push_back({{cand.r, cand.c}, cand.w});
        requested.push_back(RootConstraint{cand.r, cand.c, player, cand.w});
    }
    // Regenerate the root candidates for the new side, then join by move.
    // Descendants use the normal continuation walker with fresh evaluations.
    if (assist_root_ && !trace && !tree_root && assist_root_->board == root_key &&
        !ordered.empty() && !root_vcf_) {
        tree_root = new_tree_node(root_key);
        tree_signature = reuse_signature();
        tree_root->assist_source = assist_root_;
        tree_root->main_player = player;
        tree_root->mover = 3-player;
        tree_root->gear_context = gear_context_impl(search_);
        tree_root->branch_temperature = initial_temperature();
        tree_root->edges.emplace();
        const auto [reason, tactical] = tactical_result(board, player);
        if (!reason.empty()) tree_root->selection_reason = reason;
        for (const auto& cand : ordered) {
            const bool active = contains_point(tactical, cand.r, cand.c);
            const double t = *tree_root->branch_temperature;
            tree_root->edges->push_back({cand.r,cand.c,player,cand.w,
                t-path_temperature_cost(cand.w,active,0,t),1.0});
        }
    }
    TreeNodePtr old = tree_root;
    bool compatible = old && old->board == root_key && old->edges.has_value();
    if (compatible) {
        std::vector<RootConstraint> actual;
        for (const auto& edge : *old->edges) {
            actual.push_back(RootConstraint{edge.r, edge.c, edge.player, edge.weight});
        }
        compatible = actual == requested;
    }
    // proven_rows already handled every usable proof for the requested roots.
    if (compatible && !trace && !root_pass_.has_value()) {
        auto cached = cached_turn(board, player);
        if (cached.has_value()) {
            last_temperature_kind = "continuation";
            return cached->rows;
        }
    }
    pending_verified_key_ = root_key;
    try {
        begin_search_cache(board, trace);
    } catch (...) {
        pending_verified_key_.reset();
        throw;
    }
    pending_verified_key_.reset();
    const bool persistent = reuse_active;
    if (!persistent && trace) {
        reuse_active = true;
        tree_root = new_tree_node(root_key);
        cache_positions_[root_key] = tree_root;
        cache_paths_[PathKey{}] = tree_root;
    }
    auto cleanup = make_scope_exit([&]() {
        if (!persistent) tree_root = old;
        reuse_active = false;
        cache_positions_.clear();
        cache_paths_.clear();
        cold_results_.reset();
    });
    try {
        double temperature = initial_temperature();
        TreeNodePtr node = reuse_active ? tree_root : nullptr;
        WeightedPoints effective_points = ordered_points;
        if (node) {
            const auto frontier = node->frontier;
            const bool inherit_debt = (node == old && node->main_player == player
                && !node->edges.has_value() && frontier.has_value()
                && frontier->before_move && !frontier->terminal);
            // Only cached_turn can resume existing edges with their original
            // path weights and temperature. A fresh expansion needs a fresh root.
            if ((node->main_player != 0 && node->main_player != player)
                || (node == old && !inherit_debt)) {
                tree_root = new_tree_node(root_key);
                node = tree_root;
                node->gear_context = gear_context_impl(search_);
                cache_positions_.clear();
                cache_positions_[root_key] = node;
                cache_paths_.clear();
                cache_paths_[PathKey{}] = node;
                cold_results_.emplace();
            }
            node->mover = 3 - player;
            if (inherit_debt) {
                temperature = resume_temperature(node, player, frontier->temperature,
                                                 0, true);
                last_temperature_kind = "continuation";
                if (temperature_exhausted(
                        board, player, temperature, node->tactical_count,
                        resume_blocked(node, player, true),
                        extension_state({}, node.get())[0], 0)) {
                    auto value = node->move_result;
                    if (!value.has_value() || node->continued_epoch != tree_epoch) {
                        std::vector<BranchStep> empty_branch;
                        std::vector<StepContext> empty_ctx;
                        const double score = cutoff_leaf(
                            board, node, empty_branch, empty_ctx, player, player,
                            temperature, frontier->path_weight, true);
                        store_cached_move(node, score, STATE_NONE, 0, 0, 1, player);
                        value = node->move_result;
                    }
                    std::vector<Ranked> result;
                    for (const auto& cand : ordered) {
                        result.push_back(candidate_result(
                            cand.r, cand.c, value.has_value() ? value->score : 0.0));
                    }
                    refresh_root_contribution_report(result);
                    return result;
                }
            }
            std::vector<WeightedBranch> items;
            for (const auto& cand : ordered) {
                items.push_back(WeightedBranch{1.0, cand.r, cand.c, cand.w});
            }
            std::vector<WeightedBranch> selected = cache_edges(
                board, node, player, items, temperature, player);
            effective_points.clear();
            for (const auto& item : selected) {
                effective_points.push_back({{item.r, item.c}, item.weight});
            }
        }
        std::vector<Ranked> result;
        if (competition_ && node && node->edges.has_value() && !node->edges->empty()) {
            result = competition_rows(board, player);
        } else {
            result = rank_candidates_impl(board, effective_points, player, trace,
                                          complete_scores, temperature);
            if (node) aggregate_cached_move(node, player);
        }
        refresh_root_contribution_report(result);
        return result;
    } catch (...) {
        if (persistent) clear_search_cache();
        throw;
    }
}

std::vector<Ranked> DeepSearch::rank_candidates(Board& board, const WeightedPoints& points,
                                                int player, bool complete_scores) {
    return rank_candidates_impl_trace(board, points, player, false, complete_scores);
}

Point DeepSearch::deep_search(Board& board, const WeightedPoints& points, int player,
                              bool trace) {
    std::vector<Ranked> ranked = rank_candidates_impl_trace(
        board, points, player, trace, false);
    if (ranked.empty()) return {SIZE / 2, SIZE / 2};
    return {ranked.front().r, ranked.front().c};
}

// ===========================================================================
// Reroot / external configuration
// ===========================================================================

void DeepSearch::advance_search_cache(const Board& board, int r, int c, int player) {
    const PosKey key = position_key(board);
    TreeNodePtr previous = tree_root;
    TreeNodePtr node;
    if (previous) {
        auto it = previous->children.find(MoveKey{r, c, player});
        if (it != previous->children.end()) node = it->second;
    }
    bool hit = false;
    if (node && node->selection_reason == "vcf-prefix") node.reset();
    if (node) {
        const GearContext current = gear_context_impl(search_);
        const bool gear_ok = !node->gear_context.has_value()
            || *node->gear_context == current;
        if (node->board == key && gear_ok) {
            double old_weight = previous->edges.has_value() ? 0.0 : 1.0;
            if (previous->edges.has_value()) {
                for (const auto& edge : *previous->edges) {
                    if (edge.r == r && edge.c == c && edge.player == player) {
                        old_weight = edge.weight;
                        break;
                    }
                }
            }
            if (!std::isfinite(old_weight) || old_weight <= 0.0) {
                node.reset();
            } else {
                if (old_weight != 1.0) normalize_subtree_weights(node, old_weight);
                hit = true;
            }
        } else {
            node.reset();
        }
    }
    (void)hit;
    tree_root = node ? node : new_tree_node(key);
    tree_root->mover = player;
    ++tree_epoch;
    cache_positions_.clear();
    cache_paths_.clear();
}

void DeepSearch::set_temperature(double temperature) {
    T0 = temperature;
    OPENING_COLD_T0 = temperature;
    MIDDLE_COLD_T0 = temperature;
}

void DeepSearch::set_cold_temperature(std::optional<double> temperature) {
    cold_temperature = temperature;
}

void DeepSearch::set_competition(bool enabled) { competition_enabled_ = enabled; }

void DeepSearch::set_root_vcf(std::optional<RootVcf> proof) {
    root_vcf_ = std::move(proof);
}

void DeepSearch::set_root_relief(std::optional<PosKey> key, int player, VcfPlan plan) {
    available_lines_.reset();
    root_relief_key_ = std::move(key);
    root_relief_player_ = player;
    root_relief_ = std::move(plan);
}

void DeepSearch::begin_competition_turn(double started, double seconds) {
    competition_ = std::make_unique<CompetitionClock>(started, seconds);
    set_vcf_deadline_impl(search_, competition_->settle_at());
}

void DeepSearch::begin_competition_turn(double seconds) {
    begin_competition_turn(monotonic_now(), seconds);
}

void DeepSearch::end_competition_turn() {
    if (!competition_) return;
    const bool interrupted = competition_->interrupted;
    competition_.reset();
    set_vcf_deadline_impl(search_, std::nullopt);
    if (interrupted) clear_search_cache();
}

CompetitionGuard DeepSearch::competition_turn(double started, double seconds) {
    return CompetitionGuard(*this, started, seconds);
}

void DeepSearch::begin_search_cache(Board& board, bool trace) {
    cold_results_.reset();
    cache_stats = CacheStats{};
    cache_credit = CONTINUE_BASE;
    reuse_active = !trace;
    if (!reuse_active) return;
    const std::string signature = reuse_signature();
    PosKey key;
    if (pending_verified_key_.has_value()) key = *pending_verified_key_;
    else key = position_key(board);
    pending_verified_key_.reset();
    if (!tree_signature.has_value() || *tree_signature != signature) {
        tree_root.reset();
        tree_signature = signature;
    }
    const GearContext current_gear = gear_context_impl(search_);
    if (!tree_root || tree_root->board != key
        || (tree_root->gear_context.has_value()
            && *tree_root->gear_context != current_gear)) {
        tree_root = new_tree_node(key);
    }
    tree_root->gear_context = current_gear;
    cache_positions_.clear();
    cache_positions_[key] = tree_root;
    cache_paths_.clear();
    cache_paths_[PathKey{}] = tree_root;
    const TreeNodePtr root = tree_root;
    if (root->main_player == 0 && root->children.empty() && !root->edges.has_value()
        && !root->frontier.has_value()) {
        cold_results_.emplace();
    }
}

}  // namespace gomoku
