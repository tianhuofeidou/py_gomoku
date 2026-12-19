#include "engine/cancellation.hpp"
#include "tactical/tactical.hpp"

#include "pattern/pattern.hpp"
#include "state/state.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gomoku {

namespace {

constexpr std::array<std::pair<int, int>, 4> kDirections = {{
    {0, 1}, {1, 0}, {1, 1}, {1, -1},
}};

inline bool in_board(int r, int c) {
    return r >= 0 && r < SIZE && c >= 0 && c < SIZE;
}

const Search::Table& state_of(const Search& search, int player) {
    return search.state(player);
}

int evaluate_point(Search& search, const Board& board, int r, int c, int player) {
    return search.eval(board, r, c, player);
}

std::vector<Point> get_tactical_points(Search& search, const Board& board, const std::string& key) {
    return search.tactical_points(board, key);
}

template <class JournalT>
void call_on_move(Search& search, Board& board, int r, int c, int player,
                  JournalT& journal, bool record_history) {
    if constexpr (requires { search.on_move(board, r, c, player, journal, record_history); }) {
        search.on_move(board, r, c, player, journal, record_history);
    } else {
        search.on_move(board, r, c, player, journal);
    }
}

struct BoardCellGuard {
    Board& board;
    int r;
    int c;
    int old;

    BoardCellGuard(Board& b, int row, int col, int value)
        : board(b), r(row), c(col), old(b[row][col]) {
        board[r][c] = value;
    }
    ~BoardCellGuard() { board[r][c] = old; }

    BoardCellGuard(const BoardCellGuard&) = delete;
    BoardCellGuard& operator=(const BoardCellGuard&) = delete;
};

struct OrderedScores {
    std::vector<Point> order;
    std::map<Point, double> values;

    void set(const Point& point, double value) {
        auto it = values.find(point);
        if (it == values.end()) {
            order.push_back(point);
            values.emplace(point, value);
        } else {
            it->second = value;
        }
    }

    void set_max(const Point& point, double value) {
        auto it = values.find(point);
        if (it == values.end()) {
            order.push_back(point);
            values.emplace(point, value);
        } else if (value > it->second) {
            it->second = value;
        }
    }

    bool empty() const { return order.empty(); }
};

int priority_of(const std::map<Point, int>& priority, const Point& point) {
    auto it = priority.find(point);
    return it == priority.end() ? 2 : it->second;
}

WeightedPoints ordered_defenses(const OrderedScores& points,
                                const std::map<Point, int>& priority,
                                std::map<Point, int>* merged) {
    if (merged != nullptr) {
        for (const Point& point : points.order) {
            const int value = priority_of(priority, point);
            auto it = merged->find(point);
            if (it == merged->end()) {
                merged->emplace(point, value);
            } else if (value < it->second) {
                it->second = value;
            }
        }
    }
    std::vector<Point> order = points.order;
    // Python dict(sorted(..., key=priority)) 为稳定排序：同优先级保持 pts 首次插入顺序。
    std::stable_sort(order.begin(), order.end(), [&](const Point& a, const Point& b) {
        return priority_of(priority, a) < priority_of(priority, b);
    });
    WeightedPoints out;
    out.reserve(order.size());
    for (const Point& point : order) {
        out.emplace_back(point, points.values.at(point));
    }
    return out;
}

bool parent_is(const auto& rec, std::string_view name) {
    if constexpr (std::is_convertible_v<decltype(rec.parent), std::string_view>) {
        return std::string_view(rec.parent) == name;
    } else {
        (void)name;
        return false;
    }
}

template <class Edge>
int edge_pos(const Edge& edge) {
    if constexpr (requires { edge.first; }) {
        return static_cast<int>(edge.first);
    } else {
        return static_cast<int>(edge[0]);
    }
}

template <class Edge>
int edge_type(const Edge& edge) {
    if constexpr (requires { edge.second; }) {
        return static_cast<int>(edge.second);
    } else {
        return static_cast<int>(edge[1]);
    }
}

Point record_dir(const auto& rec) {
    if constexpr (requires { rec.dir; }) {
        const auto& dir = rec.dir;
        if constexpr (requires { dir.first; dir.second; }) {
            return Point{static_cast<int>(dir.first), static_cast<int>(dir.second)};
        } else if constexpr (requires { dir[0]; dir[1]; }) {
            return Point{static_cast<int>(dir[0]), static_cast<int>(dir[1])};
        } else {
            return Point{static_cast<int>(dir.dr), static_cast<int>(dir.dc)};
        }
    } else {
        return Point{static_cast<int>(rec.dr), static_cast<int>(rec.dc)};
    }
}

int record_gap(const auto& rec) {
    if constexpr (requires { rec.gap_location(); }) {
        return static_cast<int>(rec.gap_location());
    } else if constexpr (requires { rec.gap_location; }) {
        return static_cast<int>(rec.gap_location);
    } else {
        return 0;
    }
}

int line_count(const Board& board, int r, int c, int player, int dr, int dc) {
    int count = 1;
    for (const int sign : {-1, 1}) {
        int rr = r + sign * dr;
        int cc = c + sign * dc;
        while (in_board(rr, cc) && board[rr][cc] == player) {
            ++count;
            rr += sign * dr;
            cc += sign * dc;
        }
    }
    return count;
}

std::vector<Point> five_points(const Board& board, int r, int c, int player) {
    std::vector<Point> out;
    for (const auto& [dr, dc] : kDirections) {
        for (int start = -4; start <= 0; ++start) {
            std::array<Point, 5> cells{};
            bool valid = true;
            for (int k = 0; k < 5; ++k) {
                const int rr = r + dr * (start + k);
                const int cc = c + dc * (start + k);
                if (!in_board(rr, cc)) {
                    valid = false;
                    break;
                }
                cells[static_cast<std::size_t>(k)] = Point{rr, cc};
            }
            if (!valid) {
                continue;
            }
            int own = 0;
            int empty = 0;
            Point gap{-1, -1};
            for (const Point& cell : cells) {
                const int value = board[cell.first][cell.second];
                if (value == player) {
                    ++own;
                } else if (value == EMPTY) {
                    ++empty;
                    gap = cell;
                }
            }
            if (own == 4 && empty == 1
                && std::find(out.begin(), out.end(), gap) == out.end()) {
                out.push_back(gap);
            }
        }
    }
    return out;
}

bool is_four_grade_impl(int subclass) {
    switch (subclass) {
        case 0: case 1: case 2: case 3:
        case 5: case 6: case 7: case 8:
            return true;
        default:
            return false;
    }
}

struct VcfSolver {
    Search& search;
    Board& board;
    std::unordered_map<std::string, std::optional<Point>> memo;
    std::unordered_map<std::string, VcfPlan> relief_cache;

    // 同一次 ECD 的目标防点固定。保留每个有效续冲，绝不拼接互斥路线。
    VcfPlan relief(int side, const std::map<Point, double>& targets,
                   const std::vector<Point>& required = {}) {
        if (required.size() > 1) return {};
        const auto key = board_key(board, side);
        if (auto it = relief_cache.find(key); it != relief_cache.end()) return it->second;
        auto lines = std::make_shared<VcfLine>();
        const auto& state = state_of(search, side);
        for (int r = 0; r < SIZE; ++r) {
            for (int c = 0; c < SIZE; ++c) {
                const Point start{r, c};
                if (board[r][c] != EMPTY || !is_four_grade_impl(state[r][c])) continue;
                if (!required.empty() && required.front() != start) continue;
                // 计时中断时保留未决入口交给正常搜索，不能据此收口硬败。
                if (deadline_hit()) {
                    lines->moves.emplace(start, nullptr);
                    continue;
                }
                SimMove attack(*this, r, c, side);
                if (!wins_now(3 - side).empty()) continue;
                const auto ends = wins_now(side);
                if (ends.empty()) continue;
                // 真正占到防点即交还深推；双成五点也交由原终局逻辑处理。
                if (targets.count(start) || ends.size() > 1) {
                    lines->moves.emplace(start, nullptr);
                    continue;
                }
                const Point block = ends.front();
                SimMove reply(*this, block.first, block.second, 3 - side);
                auto next = relief(side, targets, wins_now(3 - side));
                if (!next) continue;
                auto forced = std::make_shared<VcfLine>();
                forced->moves.emplace(block, next);
                lines->moves.emplace(start, forced);
            }
        }
        VcfPlan result = lines->moves.empty() ? nullptr : lines;
        if (!deadline_hit()) relief_cache.emplace(key, result);
        return result;
    }

    static std::string board_key(const Board& board, int side) {
        std::string key;
        key.resize(static_cast<std::size_t>(SIZE * SIZE + 1));
        for (int r = 0; r < SIZE; ++r) {
            for (int c = 0; c < SIZE; ++c) {
                key[static_cast<std::size_t>(r * SIZE + c)] =
                    static_cast<char>(board[r][c]);
            }
        }
        key[static_cast<std::size_t>(SIZE * SIZE)] = static_cast<char>(side);
        return key;
    }

    bool deadline_hit() const {
        SearchCancellation::check();
        if constexpr (requires { search.vcf_deadline.has_value(); }) {
            if (!search.vcf_deadline.has_value()) {
                return false;
            }
            return std::chrono::steady_clock::now() >= *search.vcf_deadline;
        } else {
            return false;
        }
    }

    std::vector<Point> wins_now(int side) {
        const auto& state = state_of(search, side);
        std::vector<Point> found;
        for (int r = 0; r < SIZE; ++r) {
            for (int c = 0; c < SIZE; ++c) {
                if (board[r][c] != EMPTY || state[r][c] != 0) {
                    continue;
                }
                bool won = false;
                {
                    BoardCellGuard guard(board, r, c, side);
                    for (const auto& [dr, dc] : kDirections) {
                        if (line_count(board, r, c, side, dr, dc) >= 5) {
                            won = true;
                            break;
                        }
                    }
                }
                if (won) {
                    found.emplace_back(r, c);
                }
            }
        }
        return found;
    }

    struct SimMove {
        VcfSolver& solver;
        int r;
        int c;
        Journal journal;
        bool active = false;

        SimMove(VcfSolver& owner, int row, int col, int side)
            : solver(owner), r(row), c(col) {
            solver.board[r][c] = side;
            try {
                call_on_move(solver.search, solver.board, r, c, side, journal, false);
                active = true;
            } catch (...) {
                solver.search.restore(journal);
                solver.board[r][c] = EMPTY;
                throw;
            }
        }

        ~SimMove() {
            if (!active) {
                return;
            }
            solver.search.restore(journal);
            solver.board[r][c] = EMPTY;
        }

        SimMove(const SimMove&) = delete;
        SimMove& operator=(const SimMove&) = delete;

        bool ok() const { return active; }
    };

    template <class Visitor>
    bool play(int r, int c, int side, Visitor&& visit) {
        if (board[r][c] != EMPTY) {
            return false;
        }
        SimMove move(*this, r, c, side);
        return move.ok() && visit();
    }

    std::optional<Point> solve_turn(int side, const std::vector<Point>& required) {
        // 对方已有两个不同成五点无法同时堵，连续冲四路线不成立。
        if (required.size() > 1) {
            return std::nullopt;
        }
        const std::string key = board_key(board, side);
        if (auto it = memo.find(key); it != memo.end()) {
            return it->second;
        }
        const int opponent = 3 - side;
        std::vector<Point> starts;
        if (!required.empty()) {
            starts = required;
        } else {
            const auto& state = state_of(search, side);
            for (int r = 0; r < SIZE; ++r) {
                for (int c = 0; c < SIZE; ++c) {
                    if (board[r][c] == EMPTY && is_four_grade_impl(state[r][c])) {
                        starts.emplace_back(r, c);
                    }
                }
            }
        }
        for (const Point& start : starts) {
            const int r = start.first;
            const int c = start.second;
            if (deadline_hit()) {
                return std::nullopt;
            }
            if (!in_board(r, c) || !is_four_grade_impl(state_of(search, side)[r][c])) {
                continue;
            }

            auto after_attack = [&]() -> bool {
                const auto endpoints = five_points(board, r, c, side);
                if (endpoints.size() != 1) {
                    return !endpoints.empty();
                }
                const int br = endpoints[0].first;
                const int bc = endpoints[0].second;
                auto after_block = [&]() -> bool {
                    const auto counter = five_points(board, br, bc, opponent);
                    return solve_turn(side, counter).has_value();
                };
                return play(br, bc, opponent, after_block);
            };

            if (play(r, c, side, after_attack)) {
                memo[key] = Point{r, c};
                return Point{r, c};
            }
        }
        memo[key] = std::nullopt;
        return std::nullopt;
    }
};

} // namespace

bool is_four_grade(const int subclass) noexcept {
    return is_four_grade_impl(subclass);
}

bool d34_is_defensible(Search& search, Board& board, int r, int c, int player) {
    const auto& my_state = state_of(search, player);
    if (my_state[r][c] != 3) {
        return false;
    }
    BoardCellGuard attack_guard(board, r, c, player);
    const std::vector<Point> five_pts = five_points(board, r, c, player);
    if (five_pts.size() != 1) {
        return false;
    }
    const int xr = five_pts[0].first;
    const int xc = five_pts[0].second;
    const int defender = 3 - player;
    const int grade = evaluate_point(search, board, xr, xc, defender);
    if (grade == 0) {
        return true;
    }
    if (!is_four_grade_impl(grade)) {
        return false;
    }
    BoardCellGuard block_guard(board, xr, xc, defender);
    const std::vector<Point> counter_points = five_points(board, xr, xc, defender);
    if (counter_points.size() != 1) {
        return counter_points.size() > 1;
    }
    const int rr = counter_points[0].first;
    const int cc = counter_points[0].second;
    const int counter_grade = evaluate_point(search, board, rr, cc, player);
    return counter_grade != 0 && counter_grade != 1 && counter_grade != 2;
}

std::optional<Point> vcf_proof(Search& search, Board& board, int player) {
    VcfSolver solver{search, board, {}};
    // ECD 之前已排除双方直接成五；独立调用时也保持相同优先级。
    const std::vector<Point> immediate = solver.wins_now(player);
    if (!immediate.empty()) {
        return immediate[0];
    }
    const std::vector<Point> required = solver.wins_now(3 - player);
    return solver.solve_turn(player, required);
}

WeightedPoints defense_candidates(Search& search, Board& board, int r, int c,
                                  bool is_kill, int player,
                                  std::map<Point, int>* priorities) {
    const double center_w = is_kill ? 100.0 : 60.0;
    const double end_w = is_kill ? 80.0 : 60.0;
    OrderedScores pts;
    pts.set(Point{r, c}, center_w);
    std::map<Point, int> priority;
    priority[Point{r, c}] = 2;

    {
        BoardCellGuard threat_guard(board, r, c, player);
        const auto recs = search.pattern().analyze_point(board, r, c, player);
        for (const auto& rec : recs) {
            if (!parent_is(rec, "LIVE4") && !parent_is(rec, "SLEEP4")
                && !parent_is(rec, "LIVE3")) {
                continue;
            }
            const Point dir = record_dir(rec);
            const int dr = dir.first;
            const int dc = dir.second;
            const auto& left = rec.l_edge;
            const auto& right = rec.r_edge;
            // ① 端点提取：每条线取两端空位；d=1 近端同样是有效防守点。
            {
                const int d = edge_pos(left);
                const int t = edge_type(left);
                const int sign = -1;
                if (t == 1 || t == 3 || t == 4 || t == 5) {
                    const int pr = r + sign * d * dr;
                    const int pc = c + sign * d * dc;
                    if (in_board(pr, pc) && board[pr][pc] == EMPTY) {
                        pts.set(Point{pr, pc}, end_w);
                        priority.try_emplace(Point{pr, pc}, 2);
                    }
                }
            }
            {
                const int d = edge_pos(right);
                const int t = edge_type(right);
                const int sign = 1;
                if (t == 1 || t == 3 || t == 4 || t == 5) {
                    const int pr = r + sign * d * dr;
                    const int pc = c + sign * d * dc;
                    if (in_board(pr, pc) && board[pr][pc] == EMPTY) {
                        pts.set(Point{pr, pc}, end_w);
                        priority.try_emplace(Point{pr, pc}, 2);
                    }
                }
            }
            if (parent_is(rec, "LIVE3") && record_gap(rec) == 0) {
                // 半活端只能留作活四的成五点。封住另一侧第二空也能阻止成活四。
                const int ld = edge_pos(left);
                const int lt = edge_type(left);
                const int rd = edge_pos(right);
                const int rt = edge_type(right);
                struct SideCase {
                    int d;
                    int t;
                    int other;
                    int sign;
                };
                const std::array<SideCase, 2> cases = {{
                    {ld, lt, rt, -1},
                    {rd, rt, lt, 1},
                }};
                for (const SideCase& item : cases) {
                    if (item.other == 3 && (item.t == 1 || item.t == 5)) {
                        const int pr = r + item.sign * (item.d + 1) * dr;
                        const int pc = c + item.sign * (item.d + 1) * dc;
                        if (in_board(pr, pc) && board[pr][pc] == EMPTY) {
                            pts.set(Point{pr, pc}, end_w);
                            priority.try_emplace(Point{pr, pc}, 2);
                        }
                    }
                }
            }
            // ② gap 提取：两个 player 子之间的空位（xx_xx 中间格）。
            const int gl = record_gap(rec);
            if (gl != 0) {
                for (const int sign : {-1, 1}) {
                    const int pr = r + sign * gl * dr;
                    const int pc = c + sign * gl * dc;
                    if (!in_board(pr, pc) || board[pr][pc] != EMPTY) {
                        continue;
                    }
                    const int lr = r + sign * (gl - 1) * dr;
                    const int lc = c + sign * (gl - 1) * dc;
                    const int rr2 = r + sign * (gl + 1) * dr;
                    const int rc2 = c + sign * (gl + 1) * dc;
                    if (in_board(lr, lc) && board[lr][lc] == player
                        && in_board(rr2, rc2) && board[rr2][rc2] == player) {
                        pts.set(Point{pr, pc}, end_w);
                        auto it = priority.find(Point{pr, pc});
                        priority[Point{pr, pc}] =
                            it == priority.end() ? 1 : std::min(it->second, 1);
                    }
                }
            }
        }
    }

    // 只约束实际必杀来源；单活三等几何查询保留原候选含义。
    const int source_grade = is_kill ? evaluate_point(search, board, r, c, player) : 17;
    if (source_grade == 2 || source_grade == 3 || source_grade == 4) {
        priority[Point{r, c}] = 0;
    }
    if (source_grade != 1 && source_grade != 2 && source_grade != 3
        && source_grade != 4) {
        return ordered_defenses(pts, priority, priorities);
    }
    const bool was_defensible =
        source_grade == 3 && d34_is_defensible(search, board, r, c, player);
    const int defender = 3 - player;
    OrderedScores valid;
    valid.set(Point{r, c}, center_w);
    for (const Point& point : pts.order) {
        if (point == Point{r, c}) {
            continue;
        }
        const int pr = point.first;
        const int pc = point.second;
        bool weakened = false;
        {
            BoardCellGuard block_guard(board, pr, pc, defender);
            const int after_grade = evaluate_point(search, board, r, c, player);
            weakened = after_grade > source_grade;
            if (!weakened && source_grade == after_grade && source_grade == 3
                && !was_defensible) {
                weakened = d34_is_defensible(search, board, r, c, player);
            }
        }
        // 防点可以是本方低档点；原杀型完全未变时至少要有冲四反击。
        if (weakened
            || is_four_grade_impl(evaluate_point(search, board, pr, pc, defender))) {
            valid.set(point, pts.values.at(point));
        }
    }
    return ordered_defenses(valid, priority, priorities);
}

std::pair<std::string, WeightedPoints> tactical_candidates(
    Search& search, Board& board, int player, bool root, VcfPlan* plan) {
    if (plan) plan->reset();
    const char mine = player == BLACK ? 'b' : 'w';
    const char other = player == BLACK ? 'w' : 'b';
    struct Stage {
        bool is_mine;
        char prefix;
        const char* kind;
    };
    const std::array<Stage, 6> stages = {{
        {true, mine, "five"},
        {false, other, "five"},
        {true, mine, "vcf"},
        {false, other, "vcf"},
        {true, mine, "d33"},
        {false, other, "d33"},
    }};

    for (const Stage& stage : stages) {
        std::string key;
        key.push_back(stage.prefix);
        key.push_back('_');
        key += stage.kind;
        std::vector<Point> points = get_tactical_points(search, board, key);
        if (std::string_view(stage.kind) == "vcf") {
            const int attacker = stage.is_mine ? player : 3 - player;
            std::vector<Point> filtered;
            filtered.reserve(points.size());
            for (const Point& point : points) {
                if (!d34_is_defensible(search, board, point.first, point.second,
                                       attacker)) {
                    filtered.push_back(point);
                }
            }
            points = std::move(filtered);
        }
        if (points.empty()) {
            continue;
        }
        const std::string reason =
            std::string(stage.is_mine ? "my-" : "opp-") + stage.kind;
        if (stage.is_mine || std::string_view(stage.kind) == "five") {
            WeightedPoints out;
            out.reserve(points.size());
            for (const Point& point : points) {
                out.emplace_back(point, 100.0);
            }
            return {reason, out};
        }
        if (root) {
            const std::optional<Point> proof = vcf_proof(search, board, player);
            if (proof.has_value()) {
                return {"my-vcf-proof", WeightedPoints{{*proof, 100.0}}};
            }
        }
        OrderedScores defense;
        std::map<Point, int> priority;
        std::set<Point> common;
        bool have_common = false;
        for (const Point& source : points) {
            const WeightedPoints local = defense_candidates(
                search, board, source.first, source.second,
                true, 3 - player, &priority);
            std::set<Point> local_points;
            for (const auto& [point, weight] : local) {
                local_points.insert(point);
                defense.set_max(point, weight);
            }
            if (!have_common) {
                common = std::move(local_points);
                have_common = true;
            } else {
                std::set<Point> intersection;
                for (const Point& point : common) {
                    if (local_points.count(point) != 0) {
                        intersection.insert(point);
                    }
                }
                common = std::move(intersection);
            }
        }
        VcfPlan lines;
        if (root) {
            VcfSolver solver{search, board, {}, {}};
            lines = solver.relief(player, defense.values);
            if (plan) *plan = lines;
        }
        std::vector<Point> selected;
        for (const auto& point : defense.order) {
            if (common.count(point) || (lines && lines->moves.count(point)))
                selected.push_back(point);
        }
        if (lines) {
            for (const auto& [point, continuation] : lines->moves) {
                if (defense.values.count(point)) continue;
                selected.push_back(point);
                defense.set_max(point, 100.0);
            }
        }
        std::stable_sort(selected.begin(), selected.end(),
                         [&](const Point& a, const Point& b) {
                             return priority_of(priority, a)
                                 < priority_of(priority, b);
                         });
        WeightedPoints out;
        out.reserve(selected.size());
        for (const Point& point : selected) {
            out.emplace_back(point, defense.values.at(point));
        }
        return {reason, out};
    }
    return {"", {}};
}

std::optional<Point> defense_fallback(const Search& search, const Board& board,
                                      int player, const std::string& reason) {
    const auto& other = state_of(search, 3 - player);
    const bool vcf_reason = reason == "opp-vcf";
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] != EMPTY) {
                continue;
            }
            const int grade = other[r][c];
            if ((vcf_reason && (grade == 1 || grade == 2 || grade == 3))
                || (!vcf_reason && grade == 4)) {
                return Point{r, c};
            }
        }
    }
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] == EMPTY) {
                return Point{r, c};
            }
        }
    }
    return std::nullopt;
}

} // namespace gomoku
