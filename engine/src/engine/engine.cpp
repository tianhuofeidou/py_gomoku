#include "engine/engine.hpp"

#include "book/book.hpp"
#include "leaf/leaf.hpp"
#include "ordinary/ordinary.hpp"
#include "pattern/pattern.hpp"
#include "state/state.hpp"
#include "tactical/tactical.hpp"
#include "tree/tree.hpp"
#include "types.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace gomoku {
namespace {

// 18 子类的输出模式。决策与增量维护属于 state；engine 只在这里把状态编号
// 转成 analyze_turn 的 part1/part2 展示字段，必须与 search.py 保持一致。
inline constexpr std::array<const char*, 18> kSubclassNames = {
    "five", "live4", "d44", "d34", "d33",
    "a1_bbb", "a1_bbc", "a1_bcc", "a1_ccc",
    "a2_bbb", "a2_bbc", "a2_bcc", "a2_ccc",
    "b_bbb", "b_bbc", "b_bcc", "b_ccc",
    "none",
};
inline constexpr std::array<int, 18> kSubclassParent = {
    0, 0, 0, 0, 0,
    1, 1, 1, 1,
    1, 1, 1, 1,
    2, 2, 2, 2,
    3,
};

template <typename>
inline constexpr bool always_false_v = false;

template <typename T>
struct is_optional : std::false_type {};
template <typename T>
struct is_optional<std::optional<T>> : std::true_type {};

template <typename T>
std::optional<Point> to_optional_point(const T& value) {
    using V = std::decay_t<T>;
    if constexpr (is_optional<V>::value) {
        using Inner = typename V::value_type;
        if (!value.has_value()) return std::nullopt;
        if constexpr (std::is_same_v<Inner, Point>) {
            Point p = *value;
            if (p.first < 0 || p.second < 0) return std::nullopt;
            return p;
        } else if constexpr (requires(const Inner& item) { item.first; item.second; }) {
            Point p{static_cast<int>(value->first), static_cast<int>(value->second)};
            if (p.first < 0 || p.second < 0) return std::nullopt;
            return p;
        } else if constexpr (std::is_convertible_v<Inner, std::pair<int, int>>) {
            Point p = static_cast<std::pair<int, int>>(*value);
            if (p.first < 0 || p.second < 0) return std::nullopt;
            return p;
        } else {
            return std::nullopt;
        }
    } else if constexpr (std::is_same_v<V, Point>) {
        if (value.first < 0 || value.second < 0) return std::nullopt;
        return value;
    } else if constexpr (requires(const V& item) { item.first; item.second; }) {
        Point p{static_cast<int>(value.first), static_cast<int>(value.second)};
        if (p.first < 0 || p.second < 0) return std::nullopt;
        return p;
    } else {
        return std::nullopt;
    }
}

template <typename T>
std::optional<std::string> to_optional_string(const T& value) {
    using V = std::decay_t<T>;
    if constexpr (is_optional<V>::value) {
        using Inner = typename V::value_type;
        if (!value.has_value()) return std::nullopt;
        if constexpr (std::is_same_v<Inner, std::string>) {
            if (value->empty()) return std::nullopt;
            return *value;
        } else if constexpr (std::is_convertible_v<Inner, std::string_view>) {
            if constexpr (std::is_pointer_v<Inner>) {
                if (*value == nullptr) return std::nullopt;
            }
            std::string text(*value);
            if (text.empty()) return std::nullopt;
            return text;
        } else {
            return std::nullopt;
        }
    } else if constexpr (std::is_same_v<V, std::string>) {
        if (value.empty()) return std::nullopt;
        return value;
    } else if constexpr (std::is_convertible_v<V, std::string_view>) {
        if constexpr (std::is_pointer_v<V>) {
            if (value == nullptr) return std::nullopt;
        }
        std::string text(value);
        if (text.empty()) return std::nullopt;
        return text;
    } else {
        return std::nullopt;
    }
}

struct OpeningPick {
    std::optional<Point> move;
    std::optional<std::string> source;
};

template <typename R>
OpeningPick parse_opening_result(const R& result) {
    using V = std::decay_t<R>;
    OpeningPick pick;
    if constexpr (std::is_same_v<V, Point>) {
        pick.move = to_optional_point(result);
    } else if constexpr (is_optional<V>::value) {
        pick.move = to_optional_point(result);
    } else if constexpr (requires(const V& item) { item.point; }) {
        pick.move = to_optional_point(result.point);
        if constexpr (requires(const V& item) { item.source; }) {
            pick.source = to_optional_string(result.source);
        }
    } else if constexpr (requires(const V& item) { item.first; item.second; }) {
        pick.move = to_optional_point(result.first);
        pick.source = to_optional_string(result.second);
    } else {
        pick.move = to_optional_point(result);
    }
    return pick;
}

// 同伴尚未落盘的接口按契约/原 Python 同名方法做前置探测；存在则使用，
// 不存在时在不改变公共头文件的前提下走安全回退，缺口统一记在 HANDOFF.md。
template <typename Book>
bool call_opening_move(const Book& book, Board& board, int player,
                       const WeightedPoints& points, int symmetry,
                       OpeningPick& out, int) {
    if constexpr (requires { opening_move(book, board, player, points, symmetry); }) {
        out = parse_opening_result(opening_move(book, board, player, points, symmetry));
        return true;
    } else {
        (void)book;
        (void)board;
        (void)player;
        (void)points;
        (void)symmetry;
        (void)out;
        return false;
    }
}

template <typename Book>
bool call_opening_move(const Book& book, Board& board, int player,
                       const WeightedPoints& points, int symmetry,
                       OpeningPick& out, long) {
    if constexpr (requires { _opening_move(book, board, player, points, symmetry); }) {
        out = parse_opening_result(_opening_move(book, board, player, points, symmetry));
        return true;
    } else {
        (void)book;
        (void)board;
        (void)player;
        (void)points;
        (void)symmetry;
        (void)out;
        return false;
    }
}

template <typename Book>
bool call_front_move(Book& book, Board& view, int player, int symmetry,
                     OpeningPick& out, int) {
    if constexpr (requires { book.front_move(view, player, symmetry); }) {
        out = parse_opening_result(book.front_move(view, player, symmetry));
        return true;
    } else {
        (void)book;
        (void)view;
        (void)player;
        (void)symmetry;
        (void)out;
        return false;
    }
}

Point transform_point(int r, int c, int symmetry) {
    if (symmetry >= 4) c = SIZE - 1 - c;
    for (int i = 0; i < (symmetry % 4); ++i) {
        const int nr = c;
        const int nc = SIZE - 1 - r;
        r = nr;
        c = nc;
    }
    return {r, c};
}

Point inverse_point(int r, int c, int symmetry) {
    for (int i = 0; i < (symmetry % 4); ++i) {
        const int nr = SIZE - 1 - c;
        const int nc = r;
        r = nr;
        c = nc;
    }
    if (symmetry >= 4) c = SIZE - 1 - c;
    return {r, c};
}

template <typename Book>
OpeningPick pick_opening_move(Book& book, Board& board, int player,
                              const WeightedPoints& points, int symmetry) {
    OpeningPick pick;
    if (call_opening_move(book, board, player, points, symmetry, pick, 0)) {
        return pick;
    }
    if (call_opening_move(book, board, player, points, symmetry, pick, 1L)) {
        return pick;
    }
    Board view{};
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] == EMPTY) continue;
            const Point p = transform_point(r, c, symmetry);
            view[p.first][p.second] = board[r][c];
        }
    }
    OpeningPick front;
    if (call_front_move(book, view, player, symmetry, front, 0)) {
        if (!front.move) return front;
        const Point p = inverse_point(front.move->first, front.move->second, symmetry);
        return OpeningPick{p, front.source};
    }
    if constexpr (requires { book.lookup(board, player); }) {
        pick.move = to_optional_point(book.lookup(board, player));
    }
    return pick;
}

template <typename S>
int subclass_at(S& search, int player, int r, int c) {
    if constexpr (requires { search.sb[r][c]; search.sw[r][c]; }) {
        return static_cast<int>(player == BLACK ? search.sb[r][c] : search.sw[r][c]);
    } else if constexpr (requires { search.sb[r * SIZE + c]; search.sw[r * SIZE + c]; }) {
        return static_cast<int>(player == BLACK
            ? search.sb[r * SIZE + c] : search.sw[r * SIZE + c]);
    } else if constexpr (requires { search.state[player][r][c]; }) {
        return static_cast<int>(search.state[player][r][c]);
    } else if constexpr (requires { search.subclass(player, r, c); }) {
        return static_cast<int>(search.subclass(player, r, c));
    } else if constexpr (requires { search.get_subclass(player, r, c); }) {
        return static_cast<int>(search.get_subclass(player, r, c));
    } else if constexpr (requires { search.state_at(player, r, c); }) {
        return static_cast<int>(search.state_at(player, r, c));
    } else {
        static_assert(always_false_v<S>,
            "Search must expose sb/sw arrays or subclass(player, r, c)");
        return 17;
    }
}

template <typename S>
void state_on_move(S& search, Board& board, int r, int c, int player) {
    if constexpr (requires { search.on_move(board, r, c, player); }) {
        search.on_move(board, r, c, player);
    } else if constexpr (requires { search.on_move(board, r, c, player, nullptr); }) {
        search.on_move(board, r, c, player, nullptr);
    } else if constexpr (requires {
        search.on_move(board, r, c, player, nullptr, false);
    }) {
        search.on_move(board, r, c, player, nullptr, false);
    } else {
        static_assert(always_false_v<S>,
            "Search must expose on_move(Board&, r, c, player)");
    }
}

template <typename P>
std::unique_ptr<Search> make_search(P& pattern) {
    if constexpr (requires { Search(pattern); }) {
        return std::make_unique<Search>(pattern);
    } else if constexpr (requires { Search(&pattern); }) {
        return std::make_unique<Search>(&pattern);
    } else if constexpr (std::is_default_constructible_v<Search>) {
        return std::make_unique<Search>();
    } else {
        static_assert(always_false_v<P>,
            "Search must be constructible from PatternAnalyzer or default-constructible");
        return nullptr;
    }
}

template <typename S>
double dual_score_of(S& search, Board& board, int r, int c) {
    if constexpr (requires { search._dual_score(board, r, c); }) {
        return static_cast<double>(search._dual_score(board, r, c));
    } else if constexpr (requires { search.dual_score(board, r, c); }) {
        return static_cast<double>(search.dual_score(board, r, c));
    } else {
        static_assert(always_false_v<S>,
            "Search must expose dual_score(Board&, r, c)");
        return 0.0;
    }
}

template <typename S>
double candidate_score_of(S& search, Board& board, int r, int c, int player,
                          const char* mode) {
    if constexpr (requires { search._candidate_score(board, r, c, player, mode); }) {
        return static_cast<double>(search._candidate_score(board, r, c, player, mode));
    } else if constexpr (requires { search.candidate_score(board, r, c, player, mode); }) {
        return static_cast<double>(search.candidate_score(board, r, c, player, mode));
    } else if constexpr (requires {
        search._candidate_score(board, r, c, player, std::string(mode));
    }) {
        return static_cast<double>(search._candidate_score(
            board, r, c, player, std::string(mode)));
    } else if constexpr (requires {
        search.candidate_score(board, r, c, player, std::string(mode));
    }) {
        return static_cast<double>(search.candidate_score(
            board, r, c, player, std::string(mode)));
    } else {
        static_assert(always_false_v<S>,
            "Search must expose candidate_score(Board&, r, c, player, mode)");
        return 0.0;
    }
}

template <typename D>
void set_temperature_kind_of(D& deep, const char* kind) {
    if constexpr (requires { deep.last_temperature_kind = std::string(kind); }) {
        deep.last_temperature_kind = std::string(kind);
    } else if constexpr (requires { deep.last_temperature_kind = kind; }) {
        deep.last_temperature_kind = kind;
    } else if constexpr (requires { deep.last_temperature_kind = std::string_view(kind); }) {
        deep.last_temperature_kind = std::string_view(kind);
    } else {
        (void)deep;
        (void)kind;
    }
}

template <typename D>
void clear_root_report_of(D& deep) {
    if constexpr (requires { deep.root_contribution_report = std::nullopt; }) {
        deep.root_contribution_report = std::nullopt;
    } else if constexpr (requires { deep.root_contribution_report = nullptr; }) {
        deep.root_contribution_report = nullptr;
    } else if constexpr (requires { deep.root_contribution_report.reset(); }) {
        deep.root_contribution_report.reset();
    } else {
        (void)deep;
    }
}

template <typename D>
void reset_deep_stats_of(D& deep) {
    if constexpr (requires { deep.reset_leaf_eval_stats(); }) {
        deep.reset_leaf_eval_stats();
    }
    reset_leaf_eval_stats();
}

template <typename D>
void advance_cache_of(D& deep, Board& board, int r, int c, int player) {
    if constexpr (requires { deep.advance_search_cache(board, r, c, player); }) {
        deep.advance_search_cache(board, r, c, player);
    } else if constexpr (requires { deep.advance_cache(board, r, c, player); }) {
        deep.advance_cache(board, r, c, player);
    } else if constexpr (requires { deep.clear_search_cache(); }) {
        deep.clear_search_cache();
    } else {
        (void)deep;
        (void)board;
        (void)r;
        (void)c;
        (void)player;
    }
}

template <typename D>
void apply_competition_to(D& deep, bool enabled) {
    if constexpr (requires { deep.set_competition(enabled); }) {
        deep.set_competition(enabled);
    } else if constexpr (requires { deep.set_competition_mode(enabled); }) {
        deep.set_competition_mode(enabled);
    } else if constexpr (requires { deep.competition = enabled; }) {
        deep.competition = enabled;
    } else if constexpr (requires { deep.competition_enabled = enabled; }) {
        deep.competition_enabled = enabled;
    } else {
        (void)deep;
        (void)enabled;
    }
}

template <typename D>
void apply_temperature_to(D& deep, double temperature) {
    if constexpr (requires { deep.set_temperature(temperature); }) {
        deep.set_temperature(temperature);
        return;
    }
    if constexpr (requires { deep.T0 = temperature; }) deep.T0 = temperature;
    if constexpr (requires { deep.OPENING_COLD_T0 = temperature; }) {
        deep.OPENING_COLD_T0 = temperature;
    }
    if constexpr (requires { deep.MIDDLE_COLD_T0 = temperature; }) {
        deep.MIDDLE_COLD_T0 = temperature;
    }
}

template <typename D>
double opening_cold_of(const D& deep) {
    if constexpr (requires { static_cast<double>(deep.OPENING_COLD_T0); }) {
        return static_cast<double>(deep.OPENING_COLD_T0);
    } else {
        (void)deep;
        return 160.0;
    }
}

template <typename D>
double middle_cold_of(const D& deep) {
    if constexpr (requires { static_cast<double>(deep.MIDDLE_COLD_T0); }) {
        return static_cast<double>(deep.MIDDLE_COLD_T0);
    } else {
        (void)deep;
        return 120.0;
    }
}

template <typename D>
std::function<void()> begin_cold_temperature(D& deep, double cold) {
    if constexpr (requires { deep.set_cold_temperature(std::optional<double>{cold}); }) {
        deep.set_cold_temperature(std::optional<double>{cold});
        return [&deep]() {
            if constexpr (requires {
                deep.set_cold_temperature(std::optional<double>{});
            }) {
                deep.set_cold_temperature(std::optional<double>{});
            }
        };
    } else if constexpr (requires {
        deep._cold_temperature = std::optional<double>{cold};
    }) {
        deep._cold_temperature = std::optional<double>{cold};
        return [&deep]() { deep._cold_temperature = std::optional<double>{}; };
    } else if constexpr (requires {
        deep.cold_temperature = std::optional<double>{cold};
    }) {
        deep.cold_temperature = std::optional<double>{cold};
        return [&deep]() { deep.cold_temperature = std::optional<double>{}; };
    } else if constexpr (requires {
        deep.set_cold_temperature(cold);
        static_cast<double>(deep.T0);
    }) {
        const double restore_value = static_cast<double>(deep.T0);
        deep.set_cold_temperature(cold);
        return [&deep, restore_value]() { deep.set_cold_temperature(restore_value); };
    } else if constexpr (requires { deep.T0 = cold; }) {
        const double old = static_cast<double>(deep.T0);
        deep.T0 = cold;
        return [&deep, old]() { deep.T0 = old; };
    } else {
        (void)deep;
        (void)cold;
        return []() {};
    }
}

struct RootVcfGuard {
    DeepSearch& deep;

    ~RootVcfGuard() {
        deep.set_root_vcf(std::nullopt);
        deep.set_root_relief(std::nullopt, 0, {});
    }
};

template <typename D>
bool call_no_defense(D& deep, Board& board, int player, const std::string& reason,
                     std::vector<Ranked>& out, int) {
    if constexpr (requires { out = deep.no_defense_turn(board, player, reason); }) {
        out = deep.no_defense_turn(board, player, reason);
        return true;
    } else {
        (void)deep;
        (void)board;
        (void)player;
        (void)reason;
        (void)out;
        return false;
    }
}

template <typename D>
bool call_no_defense(D& deep, Board& board, int player, const std::string& reason,
                     std::vector<Ranked>& out, long) {
    if constexpr (requires { out = deep._no_defense_turn(board, player, reason); }) {
        out = deep._no_defense_turn(board, player, reason);
        return true;
    } else {
        (void)deep;
        (void)board;
        (void)player;
        (void)reason;
        (void)out;
        return false;
    }
}

template <typename S>
bool call_defense_fallback(S& search, Board& board, int player,
                           const std::string& reason, std::optional<Point>& out, int) {
    if constexpr (requires { search._defense_fallback(board, player, reason); }) {
        out = to_optional_point(search._defense_fallback(board, player, reason));
        return true;
    } else {
        (void)search;
        (void)board;
        (void)player;
        (void)reason;
        (void)out;
        return false;
    }
}

template <typename S>
bool call_defense_fallback(S& search, Board& board, int player,
                           const std::string& reason, std::optional<Point>& out, long) {
    if constexpr (requires { search.defense_fallback(board, player, reason); }) {
        out = to_optional_point(search.defense_fallback(board, player, reason));
        return true;
    } else {
        (void)search;
        (void)board;
        (void)player;
        (void)reason;
        (void)out;
        return false;
    }
}

bool call_opening_fallback(Board& board, int player, const WeightedPoints& tactical,
                           std::optional<Point>& out, int) {
    if constexpr (requires { opening_fallback(board, player, tactical); }) {
        out = to_optional_point(opening_fallback(board, player, tactical));
        return true;
    } else {
        (void)board;
        (void)player;
        (void)tactical;
        (void)out;
        return false;
    }
}

bool call_opening_fallback(Board& board, int player, const WeightedPoints& tactical,
                           std::optional<Point>& out, long) {
    if constexpr (requires { opening_fallback(board, player); }) {
        out = to_optional_point(opening_fallback(board, player));
        return true;
    } else {
        (void)board;
        (void)player;
        (void)tactical;
        (void)out;
        return false;
    }
}

std::optional<Point> local_opening_fallback(const Board& board, int player,
                                            const WeightedPoints& tactical) {
    struct Stone {
        int r, c, player;
    };
    std::vector<Stone> occupied;
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] != EMPTY) occupied.push_back({r, c, board[r][c]});
        }
    }
    if (occupied.empty()) return Point{SIZE / 2, SIZE / 2};

    auto geometry = [&](Point point) {
        const int r = point.first;
        const int c = point.second;
        int near_mine = 0;
        int near_other = 0;
        int distance = std::numeric_limits<int>::max();
        for (const auto& stone : occupied) {
            const int cheb = std::max(std::abs(r - stone.r), std::abs(c - stone.c));
            if (cheb == 1) {
                if (stone.player == player) ++near_mine;
                else ++near_other;
            }
            distance = std::min(distance, cheb);
        }
        return std::tuple<bool, int, int, int, int, int>{
            near_mine > 0 && near_other > 0,
            near_mine + near_other,
            -distance,
            -std::max(std::abs(r - SIZE / 2), std::abs(c - SIZE / 2)),
            -r,
            -c,
        };
    };

    if (!tactical.empty()) {
        bool have_best = false;
        double best_weight = 0.0;
        std::tuple<bool, int, int, int, int, int> best_geometry{};
        Point best{0, 0};
        for (const auto& [point, weight] : tactical) {
            const auto geom = geometry(point);
            if (!have_best || weight > best_weight ||
                    (weight == best_weight && geom > best_geometry)) {
                have_best = true;
                best_weight = weight;
                best_geometry = geom;
                best = point;
            }
        }
        if (have_best) return best;
    }

    bool have_best = false;
    std::tuple<bool, int, int, int, int, int> best_geometry{};
    Point best{0, 0};
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] != EMPTY) continue;
            const Point point{r, c};
            const auto geom = geometry(point);
            if (!have_best || geom > best_geometry) {
                have_best = true;
                best_geometry = geom;
                best = point;
            }
        }
    }
    if (!have_best) return std::nullopt;
    return best;
}

std::optional<Point> opening_fallback_safe(Board& board, int player,
                                           const WeightedPoints& tactical) {
    std::optional<Point> point;
    if (call_opening_fallback(board, player, tactical, point, 0)) return point;
    if (call_opening_fallback(board, player, tactical, point, 1L)) return point;
    return local_opening_fallback(board, player, tactical);
}

std::optional<Point> local_defense_fallback(Search& search, const Board& board,
                                            int player, const std::string& reason) {
    const int opponent = 3 - player;
    const bool vcf = reason == "opp-vcf";
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] != EMPTY) continue;
            const int grade = subclass_at(search, opponent, r, c);
            if (vcf) {
                if (grade >= 1 && grade <= 3) return Point{r, c};
            } else if (grade == 4) {
                return Point{r, c};
            }
        }
    }
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] == EMPTY) return Point{r, c};
        }
    }
    return std::nullopt;
}

std::string state_name_of(int state) {
    switch (state) {
        case 1: return "必胜";
        case 2: return "存在必胜";
        case 0: return "无";
        case -2: return "存在必败";
        case -1: return "必败";
        default: return "无";
    }
}

std::string child_state_of(int state) {
    if (state == 2) return "exists_win";
    if (state == -2) return "exists_lose";
    return "none";
}

int forced_of(int state) {
    return (state == 1 || state == -1) ? state : 0;
}

double adjusted_score(double score, int state) {
    if (state == 1) return WIN_SCORE;
    if (state == -1) return -WIN_SCORE;
    return score;
}

Ranked make_candidate(int r, int c, double score, int state, double fatal_ratio = 0.0) {
    Ranked row{};
    row.r = r;
    row.c = c;
    row.state = state;
    row.score = adjusted_score(score, state);
    row.state_name = state_name_of(state);
    row.child_state = child_state_of(state);
    row.forced = forced_of(state);
    row.fatal_ratio = fatal_ratio;
    row.score_complete = true;
    return row;
}

std::string normalize_reason(const std::string& reason) {
    if (reason == "none") return {};
    return reason;
}

bool has_point(const WeightedPoints& points, Point point) {
    for (const auto& entry : points) {
        if (entry.first == point) return true;
    }
    return false;
}

void put_weight(WeightedPoints& points, Point point, double weight) {
    for (auto& entry : points) {
        if (entry.first == point) {
            entry.second = weight;
            return;
        }
    }
    points.push_back({point, weight});
}

double tactical_weight_of(const WeightedPoints& points, Point point, double fallback) {
    for (const auto& entry : points) {
        if (entry.first == point) return entry.second;
    }
    return fallback;
}

}  // namespace

struct Engine::Impl {
    std::shared_ptr<PatternAnalyzer> pattern;
    std::shared_ptr<OpeningBook> book;
    std::mt19937 rng;
    int opening_symmetry = 0;
    std::unique_ptr<Search> search;
    std::unique_ptr<DeepSearch> deep;
    std::vector<EngineMove> moves;
    std::array<bool, 3> searched_sides{};
    bool loaded_position = false;
    std::optional<std::string> opening_source;
    std::optional<std::string> opening_detail;
    // A verified tactical cutoff may have removed the live node's edges.
    // Snapshot only the exact root moves already proved before this fork.
    std::array<std::optional<Point>,3> assist_wins{};
    std::optional<Search::PositionKey> assist_position;
    bool competition = false;
    std::optional<double> temperature_override;

    Impl()
        : pattern(std::make_unique<PatternAnalyzer>()),
          book(std::make_unique<OpeningBook>()) {
        std::random_device rd;
        std::seed_seq seed{rd(), rd(), rd(), rd()};
        rng.seed(seed);
        std::uniform_int_distribution<int> distribution(0, 7);
        opening_symmetry = distribution(rng);
        build_search();
    }

    // Copy the small incremental state, never the live search tree. The pattern
    // tables and opening book are immutable during analysis.
    Impl(const Impl& live, const Board& board)
        : pattern(live.pattern), book(live.book), rng(live.rng),
          opening_symmetry(live.opening_symmetry),
          search(std::make_unique<Search>(*live.search)),
          deep(std::make_unique<DeepSearch>(*search)), moves(live.moves),
          searched_sides(live.searched_sides), loaded_position(live.loaded_position),
          competition(live.competition), temperature_override(live.temperature_override) {
        assist_position=live.search->position_bits();
        for (int side : {BLACK,WHITE}) {
            // The first cached line may be a longer chain. Prefer an
            // already proved open four or double four on this exact board.
            for (const auto& proof : tactical_wins(*live.search,side)) {
                if (!proof.move || proof.winner!=side) continue;
                if (!assist_wins[side]) assist_wins[side]=proof.move;
                const auto [r,c]=*proof.move;
                if (live.search->fork_bits(side)[r*SIZE+c]) {
                    assist_wins[side]=proof.move;
                    break;
                }
            }
        }
        deep->borrow_for_assist(*live.deep, board);
    }

    void build_search() {
        search = make_search(*pattern);
        deep = std::make_unique<DeepSearch>(*search);
        apply_competition_to(*deep, competition);
        if (temperature_override) apply_temperature_to(*deep, *temperature_override);
    }

    void reset(std::span<const EngineMove> replay) {
        assist_position.reset();
        assist_wins={};
        searched_sides.fill(false);
        loaded_position = !replay.empty();
        build_search();
        moves.clear();
        opening_source.reset();
        opening_detail.reset();
        Board board{};
        for (const auto& move : replay) {
            if (move.r < 0 || move.r >= SIZE || move.c < 0 || move.c >= SIZE) {
                throw std::out_of_range("Engine::reset move out of board");
            }
            if (move.player != BLACK && move.player != WHITE) {
                throw std::invalid_argument("Engine::reset bad player");
            }
            board[move.r][move.c] = move.player;
            on_move(board, move.r, move.c, move.player);
        }
    }

    void on_move(Board& board, int r, int c, int player) {
        state_on_move(*search, board, r, c, player);
        moves.push_back(EngineMove{r, c, player});
        advance_cache_of(*deep, board, r, c, player);
    }

    void set_temperature_kind(const char* kind) {
        set_temperature_kind_of(*deep, kind);
    }

    std::optional<Point> opening_candidates(Board& board, int player,
                                            const std::string& reason,
                                            const WeightedPoints& tactical) {
        int stones = 0;
        int mine = 0;
        for (int r = 0; r < SIZE; ++r) {
            for (int c = 0; c < SIZE; ++c) {
                if (board[r][c] == EMPTY) continue;
                ++stones;
                if (board[r][c] == player) ++mine;
            }
        }
        if (stones > FRONT_STONES_BEFORE || mine >= 3) return std::nullopt;
        if (reason == "my-five" || reason == "opp-five") return std::nullopt;
        OpeningPick pick = pick_opening_move(*book, board, player, tactical,
                                             opening_symmetry);
        opening_detail = pick.source;
        if (pick.move) {
            opening_source = std::string("book");
            return pick.move;
        }
        opening_source.reset();
        return std::nullopt;
    }

    ThreatStats threat_stats(const Board& board, int perspective) {
        ThreatStats stats{};
        for (int r = 0; r < SIZE; ++r) {
            for (int c = 0; c < SIZE; ++c) {
                if (board[r][c] != EMPTY) continue;
                int sub = subclass_at(*search, perspective, r, c);
                if (sub < 0 || sub >= 18) sub = 17;
                const int parent = kSubclassParent[static_cast<std::size_t>(sub)];
                stats[static_cast<std::size_t>(parent)].push_back(
                    ThreatPoint{r, c, std::string(kSubclassNames[static_cast<std::size_t>(sub)])});
            }
        }
        return stats;
    }

    double opening_weight(Board& board, Point move, int player) {
        const double dual = dual_score_of(*search, board, move.first, move.second);
        const char* mode = dual > 0.0 ? "dual" : "attack";
        const double score = candidate_score_of(*search, board, move.first, move.second,
                                                player, mode);
        return std::min(std::max(score, 1.0), 100.0);
    }

    std::vector<Ranked> rank_search(Board& board, const WeightedPoints& points,
                                    int player, bool complete_scores, bool proven_vcf,
                                    double temp_scale = 1.0, VcfPlan relief = {}) {
        const bool middle = loaded_position || searched_sides[player];
        set_temperature_kind(middle ? "middle_cold" : "opening_cold");
        const double cold = temperature_override.value_or(
            middle ? middle_cold_of(*deep) : opening_cold_of(*deep));
        auto cold_guard = begin_cold_temperature(*deep, cold * temp_scale);

        // 证明只对本次排序有效，异常退出时也要清除。
        RootVcfGuard vcf_guard{*deep};
        if (relief) deep->set_root_relief(DeepSearch::position_key(board), player, std::move(relief));
        if (proven_vcf && !points.empty()) {
            deep->set_root_vcf(RootVcf{DeepSearch::position_key(board), player,
                                       points.front().first});
        }

        std::vector<Ranked> ranked =
            deep->rank_candidates(board, points, player, complete_scores);
        searched_sides[player] = true;
        return ranked;
    }

    std::vector<Ranked> no_defense_turn(Board& board, int player,
                                        const std::string& reason) {
        std::vector<Ranked> ranked;
        if (call_no_defense(*deep, board, player, reason, ranked, 0)) return ranked;
        if (call_no_defense(*deep, board, player, reason, ranked, 1L)) return ranked;
        ranked.clear();
        std::optional<Point> point;
        if (!call_defense_fallback(*search, board, player, reason, point, 0)) {
            if (!call_defense_fallback(*search, board, player, reason, point, 1L)) {
                point = local_defense_fallback(*search, board, player, reason);
            }
        }
        if (point) {
            ranked.push_back(make_candidate(point->first, point->second, -WIN_SCORE, -1));
        }
        return ranked;
    }

    TurnAnalysis analyze_turn(Board& board, int player, bool complete_scores,
                               std::optional<Point> forbidden_root_move, double temp_scale) {
        if (player != BLACK && player != WHITE) {
            throw std::invalid_argument("Engine::analyze_turn bad player");
        }
        const double effective_scale = (temp_scale > 0.0 && std::isfinite(temp_scale)) ? temp_scale : 1.0;
        if (forbidden_root_move) {
            deep->clear_search_cache();
        }
        opening_source.reset();
        opening_detail.reset();
        clear_root_report_of(*deep);
        reset_deep_stats_of(*deep);

        TurnAnalysis result;
        result.turn = player == BLACK ? "black" : "white";
        result.part1_opp_threat = threat_stats(board, 3 - player);
        result.part2_my_threat = threat_stats(board, player);

        // Preserve absolute win/block priority even when an old line exists.
        if (!forbidden_root_move && !complete_scores &&
            search->tactical_bits(player, Search::Tactical::Five).none() &&
            search->tactical_bits(3-player, Search::Tactical::Five).none()) {
            auto win=deep->inherited_win(board, player);
            if (assist_position && assist_wins[player] &&
                *assist_position==search->position_bits() && *assist_position==Search::position_key(board)) {
                const auto [r,c]=*assist_wins[player];
                if (board[r][c]==EMPTY) win=make_candidate(r,c,WIN_SCORE,STATE_WIN);
            }
            if (win) {
                const Point move{win->r,win->c};
                result.part3_candidates.type = "direct";
                result.part3_candidates.reason = "inherited-win";
                result.part3_candidates.points = WeightedPoints{{move,100.0}};
                result.part4_result.type = "searched";
                result.part4_result.move = move;
                result.part4_result.ranked = {*win};
                return result;
            }
        }
        FourChains chains;
        VcfPlan root_relief;
        auto tactical_pair = tactical_candidates(*search, board, player, true,
                                                  &root_relief, &chains);
        const std::string reason = normalize_reason(tactical_pair.first);
        WeightedPoints tactical = std::move(tactical_pair.second);
        const bool ecd = reason == "opp-vcf" || reason == "opp-d33";
        // 仅在没有正常解法时改选。备用着法不参与正常候选的胜负回传。
        auto last_resort = [&](std::vector<Ranked>& rows) {
            if (reason == "opp-five" || reason == "my-five" || !chains.complete) return;
            if (!ecd) {
                // 普通候选漏掉的强制胜线仍优先于拖延。
                auto proof = collect_four_chains(*search, board, player, chains);
                if (proof && proof != forbidden_root_move) {
                    result.part3_candidates = {"direct", "my-vcf-proof", std::vector<Point>{*proof}};
                    rows = {make_candidate(proof->first, proof->second, WIN_SCORE, STATE_WIN)};
                    return;
                }
            }
            const auto move = forcing_fallback(*search, board, player, forbidden_root_move, chains);
            if (!move) return;
            const auto [r, c] = *move;
            auto it = std::find_if(rows.begin(), rows.end(), [&](const Ranked& row) {
                return row.r == r && row.c == c;
            });
            if (it != rows.end()) {
                std::rotate(rows.begin(), it, it + 1);
            } else {
                // 旧候选全部硬败，未参与评分的新起手不能继承别的着法的分数。
                auto row = make_candidate(r, c, 0.0, STATE_NONE);
                row.score_complete = false;
                rows.insert(rows.begin(), row);
                result.part4_result.all_candidates_checked = false;
            }
            const auto* original = std::get_if<WeightedPoints>(&result.part3_candidates.points);
            result.part3_candidates.reason = "last-resort-four";
            result.part3_candidates.type = "defense";
            WeightedPoints choices{{*move, 100.0}};
            for (const auto& row : rows) {
                const Point point{row.r, row.c};
                if (point != *move)
                    choices.emplace_back(point, original ? tactical_weight_of(*original, point, 100.0) : 100.0);
            }
            result.part3_candidates.points = std::move(choices);
        };
        // 已闭合的胜证优先。解杀前缀和未完成的专项结果只能补充候选。
        auto add_vct = [&](WeightedPoints& points) {
            auto use_proof = [&]() {
                auto proof = tactical_proof(*search,player,forbidden_root_move);
                if (!proof || !proof->move) return false;
                if (!has_point(points,*proof->move)) points.emplace_back(*proof->move,100.0);
                return true;
            };
            if (use_proof()) return;
            const auto start = std::chrono::steady_clock::now();
            const auto repair = refresh_tactical_proofs(*search,board,player);
            if (repair.repaired && use_proof()) return;
            const int spent = int(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now()-start).count());
            const auto vct = vct_search(*search,board,player,4096-repair.nodes,
                                        std::max(0,100-spent),forbidden_root_move);
            use_proof();
            for (const auto& line : tactical_reliefs(*search,player)) {
                if (auto now=vct.starts.find(line.move);
                    now!=vct.starts.end() && now->second<VcfState::Relief) continue;
                if (line.move!=forbidden_root_move && !has_point(points,line.move))
                    points.emplace_back(line.move,100.0);
            }
            for (const auto& [move,state] : vct.initial_starts) {
                if (!vct.starts.contains(move) && state >= VcfState::Relief && !has_point(points,move))
                    points.emplace_back(move,100.0);
            }
            for (const auto& [move,state] : vct.starts) {
                if (state >= VcfState::Relief && !has_point(points,move))
                    points.emplace_back(move,100.0);
            }
        };
        if (ecd) {
            add_vct(tactical);
            recover_defenses(*search,board,player,reason,tactical);
        }
        const bool had_tactical = !tactical.empty();
        if (forbidden_root_move) {
            tactical.erase(std::remove_if(tactical.begin(), tactical.end(), [&](const auto& item) {
                return item.first == *forbidden_root_move;
            }), tactical.end());
            // 绝对战术规则（必须成五/必须堵五/唯一防点）不得因禁着而绕过
            if (had_tactical && tactical.empty() && !reason.empty()) {
                result.part3_candidates.type = (reason == "opp-vcf" || reason == "opp-d33") ? "defense" : "direct";
                result.part3_candidates.reason = reason;
                result.part3_candidates.points = WeightedPoints{};
                result.part4_result.type = "direct";
                result.part4_result.move.reset();
                result.part4_result.all_candidates_checked = true;
                result.part4_result.no_alternative = true;
                return result;
            }
        }

        std::optional<Point> opening =
            opening_candidates(board, player, reason, tactical);
        if (opening && forbidden_root_move && *opening == *forbidden_root_move) {
            opening.reset();
            opening_source.reset();
            opening_detail.reset();
        }

        std::optional<Point> book_move;
        if (reason.empty() && !opening) {
            book_move = to_optional_point(book->lookup(board, player));
            if (book_move && forbidden_root_move && *book_move == *forbidden_root_move) {
                book_move.reset();
            }
        }

        if ((reason == "opp-vcf" || reason == "opp-d33") && tactical.empty()) {
            std::vector<Ranked> ranked = no_defense_turn(board, player, reason);
            searched_sides[player] = true;
            set_temperature_kind("hard_terminal");
            result.part3_candidates.type = "defense";
            result.part3_candidates.reason = reason;
            result.part3_candidates.points = WeightedPoints{};
            result.part4_result.type = "searched";
            if (forbidden_root_move) {
                std::erase_if(ranked, [&](const Ranked& row) {
                    return Point{row.r, row.c} == *forbidden_root_move;
                });
            }
            result.part4_result.all_candidates_checked = true;
            last_resort(ranked);
            result.part4_result.no_alternative = ranked.empty();
            if (!ranked.empty()) {
                result.part4_result.move = Point{ranked[0].r, ranked[0].c};
            }
            result.part4_result.ranked = std::move(ranked);
            return result;
        }

        if (opening) {
            const Point move = *opening;
            result.part3_candidates.type = "direct";
            result.part3_candidates.reason = "opening-book";
            result.part3_candidates.points = std::vector<Point>{move};
            const double weight = opening_weight(board, move, player);
            WeightedPoints points;
            put_weight(points, move, weight);
            std::vector<Ranked> ranked =
                rank_search(board, points, player, complete_scores, false, effective_scale);
            result.part4_result.type = "searched";
            result.part4_result.move = move;
            result.part4_result.all_candidates_checked = true;
            result.part4_result.no_alternative = false;
            result.part4_result.ranked = std::move(ranked);
            return result;
        }

        TurnCandidates cand;
        if (!reason.empty()) {
            const bool defense = reason == "opp-vcf" || reason == "opp-d33";
            cand.type = defense ? "defense" : "direct";
            cand.reason = reason;
            if (defense) {
                cand.points = tactical;
            } else {
                std::vector<Point> list;
                list.reserve(tactical.size());
                for (const auto& entry : tactical) list.push_back(entry.first);
                cand.points = std::move(list);
            }
        } else {
            WeightedPoints points;
            const WeightedPoints ordinary = ordinary_candidates(*search, board, player);
            for (const auto& entry : ordinary) {
                if (forbidden_root_move && entry.first == *forbidden_root_move) continue;
                put_weight(points, entry.first, entry.second);
            }
            add_vct(points);
            if (book_move && (!forbidden_root_move || *book_move != *forbidden_root_move)) {
                opening_source = std::string("candidate");
                if (!has_point(points, *book_move)) {
                    const double weight = opening_weight(board, *book_move, player);
                    points.push_back({*book_move, weight});
                }
            }
            if (points.empty()) {
                const std::optional<Point> legal =
                    opening_fallback_safe(board, player, WeightedPoints{});
                if (legal && (!forbidden_root_move || *legal != *forbidden_root_move)) {
                    const double raw = candidate_score_of(
                        *search, board, legal->first, legal->second, player, "attack");
                    const double weight = std::min(std::max(raw, 1.0), 100.0);
                    points.push_back({*legal, weight});
                }
            }
            cand.type = "fallback";
            cand.reason = "none";
            cand.points = std::move(points);
        }
        result.part3_candidates = cand;

        if (cand.type == "direct" && reason == "my-five") {
            set_temperature_kind("hard_terminal");
            std::optional<Point> first;
            if (const auto* list = std::get_if<std::vector<Point>>(&cand.points)) {
                if (!list->empty()) first = list->front();
            } else if (const auto* weighted = std::get_if<WeightedPoints>(&cand.points)) {
                if (!weighted->empty()) first = weighted->front().first;
            }
            result.part4_result.type = "direct";
            result.part4_result.all_candidates_checked = true;
            if (forbidden_root_move && (!first || *first == *forbidden_root_move)) {
                result.part4_result.no_alternative = true;
                first.reset();
            }
            if (first) {
                result.part4_result.move = *first;
                result.part4_result.ranked.push_back(
                    make_candidate(first->first, first->second, 1e9, 1));
            }
            return result;
        }

        WeightedPoints points;
        if (cand.type == "direct") {
            if (const auto* list = std::get_if<std::vector<Point>>(&cand.points)) {
                if (reason == "opp-five") {
                    if (!list->empty()) {
                        const Point first = list->front();
                        points.push_back(
                            {first, tactical_weight_of(tactical, first, 100.0)});
                    }
                } else {
                    for (const Point point : *list) points.push_back({point, 100.0});
                }
            } else if (const auto* weighted = std::get_if<WeightedPoints>(&cand.points)) {
                points = *weighted;
            }
        } else if (const auto* weighted = std::get_if<WeightedPoints>(&cand.points)) {
            points = *weighted;
        } else if (const auto* list = std::get_if<std::vector<Point>>(&cand.points)) {
            for (const Point point : *list) points.push_back({point, 100.0});
        }

        if (forbidden_root_move) {
            points.erase(std::remove_if(points.begin(), points.end(), [&](const auto& item) {
                return item.first == *forbidden_root_move;
            }), points.end());
            if (points.empty()) {
                result.part4_result.type = "searched";
                result.part4_result.move.reset();
                result.part4_result.all_candidates_checked = true;
                result.part4_result.no_alternative = true;
                return result;
            }
        }

        if (!complete_scores && (reason.empty() || ecd)) {
            auto proof = tactical_proof(*search,player,forbidden_root_move);
            if (proof && proof->move && has_point(points,*proof->move)) {
                const auto [r,c] = *proof->move;
                set_temperature_kind("hard_terminal");
                result.part4_result.type = "searched";
                result.part4_result.move = *proof->move;
                result.part4_result.ranked.push_back(make_candidate(r,c,1e9,1));
                result.part4_result.all_candidates_checked = points.size() == 1;
                return result;
            }
        }
        const std::size_t expected_count = points.size();
        std::vector<Ranked> ranked = rank_search(
            board, points, player, complete_scores, reason == "my-vcf-proof",
            effective_scale, std::move(root_relief));
        result.part4_result.type = "searched";
        result.part4_result.all_candidates_checked = (expected_count > 0 && ranked.size() >= expected_count);
        if (result.part4_result.all_candidates_checked &&
            std::all_of(ranked.begin(), ranked.end(), [](const Ranked& row) {
                return row.state == STATE_LOSE && row.score_complete;
            })) {
            last_resort(ranked);
        }
        if (!ranked.empty()) {
            result.part4_result.move = Point{ranked[0].r, ranked[0].c};
        }
        result.part4_result.no_alternative = forbidden_root_move.has_value() && ranked.empty();
        result.part4_result.ranked = std::move(ranked);
        return result;
    }
};

Engine::Engine() : impl_(std::make_unique<Impl>()) {}
Engine::Engine(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Engine::~Engine() = default;

std::unique_ptr<Engine> Engine::fork_assist(const Board& board) const {
    return std::unique_ptr<Engine>(new Engine(std::make_unique<Impl>(*impl_, board)));
}

void Engine::reset() {
    impl_->reset(std::span<const EngineMove>{});
}

void Engine::reset(std::span<const EngineMove> moves) {
    impl_->reset(moves);
}

void Engine::on_move(Board& board, int r, int c, int player) {
    impl_->on_move(board, r, c, player);
    discover_tactical_proofs(*impl_->search,board);
}

Point Engine::compute_move(Board& board, int player) {
    const TurnAnalysis result = impl_->analyze_turn(board, player, false, std::nullopt, 1.0);
    if (result.part4_result.move) return *result.part4_result.move;
    return Point{-1, -1};
}

Point Engine::compute_move(Board& board, int player, double started, double seconds) {
    if (!impl_->competition) return compute_move(board, player);
    auto turn = impl_->deep->competition_turn(started, seconds);
    return compute_move(board, player);
}

TurnAnalysis Engine::analyze_turn(Board& board, int player, bool complete_scores,
                                  std::optional<Point> forbidden_root_move,
                                  double temp_scale) {
    return impl_->analyze_turn(board, player, complete_scores, forbidden_root_move, temp_scale);
}

void Engine::set_competition(bool enabled) {
    impl_->competition = enabled;
    apply_competition_to(*impl_->deep, enabled);
}

void Engine::set_temperature(double temperature) {
    impl_->temperature_override = temperature;
    apply_temperature_to(*impl_->deep, temperature);
}

std::optional<std::string> Engine::opening_source() const {
    return impl_->opening_source;
}

LeafEvalStatus Engine::leaf_eval_status() const {
    return impl_->deep->leaf_eval_status();
}

}  // namespace gomoku
