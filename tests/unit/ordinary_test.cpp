#include "ordinary/ordinary.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

using namespace gomoku;

namespace {

Board empty_board() {
    Board board{};
    for (auto& row : board) row.fill(EMPTY);
    return board;
}

Board board_of(const std::vector<std::tuple<int, int, int>>& stones) {
    Board board = empty_board();
    for (const auto& [r, c, player] : stones) {
        board[r][c] = player;
    }
    return board;
}

void check_legal_unique(const Board& board, const WeightedPoints& points, std::size_t limit) {
    assert(points.size() <= limit);
    std::set<Point> seen;
    for (const auto& [point, weight] : points) {
        const auto [r, c] = point;
        assert(0 <= r && r < SIZE);
        assert(0 <= c && c < SIZE);
        assert(board[r][c] == EMPTY);
        assert(std::isfinite(weight));
        assert(weight >= 1.0);
        assert(seen.insert(point).second);
    }
}

bool parent_is_ordinary(int grade) {
    const int parent = SUBCLASS_PARENT[static_cast<std::size_t>(grade)];
    return parent == THREAT || parent == POTEN;
}

void replay(Search& search, Board& board, int r, int c, int player) {
    board[r][c] = player;
    search.on_move(board, r, c, player);
}

const std::vector<std::tuple<int, int, int>> SYM_STONES = {
    {5, 5, BLACK}, {6, 7, BLACK}, {4, 8, BLACK},
    {9, 9, WHITE}, {8, 7, WHITE}, {10, 6, WHITE},
};

const std::vector<std::tuple<int, int, int>> M10 = {
    {7, 7, BLACK}, {6, 6, WHITE}, {5, 5, BLACK}, {6, 8, WHITE},
    {5, 6, BLACK}, {7, 6, WHITE}, {4, 6, BLACK}, {8, 8, WHITE},
    {5, 8, BLACK}, {6, 7, WHITE},
};

void test_bid_and_sparse_tie() {
    assert(ORDINARY_VALUES[5] == 320);
    assert(BID_TENTHS[0] == 8 && BID_TENTHS[4] == 12);

    assert(ordinary_bid(2200, 1400, true) == 290.0);
    assert(ordinary_bid(2200, 1400, false) == 220.0);
    assert(ordinary_bid(3200, 3200, true) == 480.0);

    const double expected[5] = {224.0, 217.0, 210.0, 217.0, 224.0};
    for (int gear = 1; gear <= 5; ++gear) {
        const int attack = BID_TENTHS[static_cast<std::size_t>(gear - 1)];
        const int defend = 20 - attack;
        assert(ordinary_bid(140 * attack, 140 * defend, true) == expected[gear - 1]);
    }
    assert(std::max(1.0, ordinary_bid(0, 0, false)) == 1.0);

    Search::Bits weak;
    weak.set(7 * SIZE + 8);
    weak.set(7 * SIZE + 9);
    assert(ordinary_sparse_tie(7 * SIZE + 7, weak) == 3);
}

void test_side_scores_matches_independent_scan() {
    Board board = board_of(SYM_STONES);
    Search search;
    search.rebuild_all(board);

    for (int side : {BLACK, WHITE}) {
        const OrdinarySideScores result = ordinary_side_scores(search, board, side);

        // 独立核对普通初筛、四三降级及 membership。
        for (int index = 0; index < SIZE * SIZE; ++index) {
            const int r = index / SIZE;
            const int c = index % SIZE;
            const int raw = search.state(side)[r][c];
            const bool indexed = board[r][c] == EMPTY
                && (raw == 3 || (raw >= 5 && raw <= 16));
            int grade = raw;
            if (indexed && raw == 3) {
                grade = search.decision_subclass(board, r, c, side, raw);
            }
            const bool present = indexed && grade >= 5 && grade <= 16;
            assert((result.grades[static_cast<std::size_t>(index)] != 17) == present);
            if (present) {
                assert(result.grades[static_cast<std::size_t>(index)] == grade);
            }
        }

        // 独立复算基础分 + 非递归接应；同源非空威胁互不接应。
        for (int i = 0; i < SIZE * SIZE; ++i) {
            const int g = result.grades[static_cast<std::size_t>(i)];
            if (g == 17) continue;
            const int r = i / SIZE;
            const int c = i % SIZE;
            int expected = ORDINARY_VALUES[static_cast<std::size_t>(g)];
            Search::Bits source;
            if (g <= 12) source = search.threat_source(side, i, g);
            for (int j = 0; j < SIZE * SIZE; ++j) {
                const int h = result.grades[static_cast<std::size_t>(j)];
                if (h == 17) continue;
                const int rr = j / SIZE;
                const int cc = j % SIZE;
                const int distance = std::max(std::abs(r - rr), std::abs(c - cc));
                if (distance != 1 && distance != 2) continue;
                if (source.any() && h <= 12
                    && source == search.threat_source(side, j, h)) {
                    continue;
                }
                const int unit = ORDINARY_VALUES[static_cast<std::size_t>(h)] * 3 / 10;
                expected += distance == 1 ? 2 * unit : unit;
            }
            assert(result.scores[static_cast<std::size_t>(i)] == expected);
            assert(result.weak[static_cast<std::size_t>(i)] == (g == 16));
        }
    }
}

void test_candidates_are_legal_unique_and_read_only() {
    Board board = board_of(SYM_STONES);
    Search search;
    search.rebuild_all(board);

    const Board board_before = board;
    const auto gear_before = search.gear_context();
    const auto mismatch_before = search.symmetry_mismatches();
    const auto position_before = search.position_bits();
    const Board sb_before = search.state(BLACK);
    const Board sw_before = search.state(WHITE);

    for (int side : {BLACK, WHITE}) {
        const WeightedPoints points = ordinary_candidates(search, board, side);
        check_legal_unique(board, points, ORDINARY_CANDIDATE_LIMIT);
        assert(points == ordinary_select_candidates(search, board, side));
    }

    assert(board == board_before);
    assert(search.gear_context() == gear_before);
    assert(search.symmetry_mismatches() == mismatch_before);
    assert(search.position_bits() == position_before);
    assert(search.state(BLACK) == sb_before);
    assert(search.state(WHITE) == sw_before);
}

void test_empty_and_sparse_boards() {
    Board empty = empty_board();
    Search empty_search;
    empty_search.rebuild_all(empty);
    assert(ordinary_candidates(empty_search, empty, BLACK).empty());

    Board one_stone = board_of({{7, 7, BLACK}});
    Search sparse_search;
    sparse_search.rebuild_all(one_stone);
    const WeightedPoints sparse = ordinary_candidates(sparse_search, one_stone, WHITE);
    assert(!sparse.empty());
    check_legal_unique(one_stone, sparse, ORDINARY_CANDIDATE_LIMIT);
}

void test_symmetry_and_frozen_weights() {
    Board board = board_of(SYM_STONES);
    Search search;
    search.rebuild_all(board);

    const WeightedPoints black = ordinary_candidates(search, board, BLACK);
    const WeightedPoints white = ordinary_candidates(search, board, WHITE);
    assert(black.size() == 4);
    assert((black[0].first == Point{5, 7}));
    assert(std::abs(black[0].second - 368.0) < 1e-12);
    assert((black[1].first == Point{9, 7}));
    assert(std::abs(black[1].second - 368.0) < 1e-12);
    assert((black[2].first == Point{5, 6}));
    assert(std::abs(black[2].second - 352.0) < 1e-12);
    assert((black[3].first == Point{9, 8}));
    assert(std::abs(black[3].second - 352.0) < 1e-12);

    std::vector<double> black_weights;
    std::vector<double> white_weights;
    for (const auto& item : black) black_weights.push_back(item.second);
    for (const auto& item : white) white_weights.push_back(item.second);
    std::sort(black_weights.begin(), black_weights.end());
    std::sort(white_weights.begin(), white_weights.end());
    assert(black_weights.size() == white_weights.size());
    for (std::size_t i = 0; i < black_weights.size(); ++i) {
        assert(std::abs(black_weights[i] - white_weights[i]) < 1e-12);
    }
}

void test_m10_white_order_and_overlap_bid() {
    Board board = empty_board();
    Search search;
    search.rebuild_all(board);
    for (const auto& [r, c, player] : M10) replay(search, board, r, c, player);

    const WeightedPoints points = ordinary_candidates(search, board, WHITE);
    assert(points.size() == 4);
    const std::vector<std::pair<Point, double>> expected = {
        {Point{5, 4}, 272.0}, {Point{6, 4}, 264.0},
        {Point{3, 6}, 256.0}, {Point{4, 5}, 256.0},
    };
    for (std::size_t i = 0; i < expected.size(); ++i) {
        assert(points[i].first == expected[i].first);
        assert(std::abs(points[i].second - expected[i].second) < 1e-12);
    }

    const auto ranked = ordinary_ranked(search, board, WHITE);
    bool found = false;
    for (const auto& entry : ranked) {
        if (entry.r == 6 && entry.c == 4) {
            assert(std::abs(entry.score - 264.0) < 1e-12);
            found = true;
            break;
        }
    }
    assert(found);
}

void test_fallback_by_count() {
    Board board = board_of(SYM_STONES);
    Search search;
    search.rebuild_all(board);

    assert(ordinary_fallback_by_count(search, board, 0, 0, BLACK).empty());
    const WeightedPoints points = ordinary_fallback_by_count(search, board, 2, 2, BLACK);
    assert(points.size() <= 4);
    std::set<Point> seen;
    for (const auto& [point, weight] : points) {
        const auto [r, c] = point;
        assert(0 <= r && r < SIZE && 0 <= c && c < SIZE);
        assert(board[r][c] == EMPTY);
        assert(seen.insert(point).second);
        const bool dual = search.dual_score(board, r, c) > 0.0;
        const double attack_score = search.candidate_score(
            board, r, c, BLACK, dual ? Search::ScoreMode::Dual : Search::ScoreMode::Attack);
        const double defend_score = search.candidate_score(
            board, r, c, WHITE, dual ? Search::ScoreMode::Dual : Search::ScoreMode::Defend);
        assert(std::abs(weight - attack_score) < 1e-12
               || std::abs(weight - defend_score) < 1e-12);
    }

    Search::DedupCache cache;
    OrdinaryFallbackOptions options;
    options.dedup_cache = &cache;
    const WeightedPoints cached =
        ordinary_fallback_by_count(search, board, 2, 2, BLACK, options);
    assert(cached == points);
    if (!points.empty()) assert(!cache.empty());
}

void test_fallback_prescored_order_and_weights() {
    Board board = board_of(SYM_STONES);
    Search search;
    search.rebuild_all(board);

    Point attack_point{-1, -1};
    Point defend_point{-1, -1};
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] != EMPTY) continue;
            if (attack_point.first < 0 && parent_is_ordinary(search.subclass(BLACK, r, c))) {
                attack_point = Point{r, c};
            }
            const bool same_as_attack = attack_point.first == r && attack_point.second == c;
            if (!same_as_attack && defend_point.first < 0
                && parent_is_ordinary(search.subclass(WHITE, r, c))) {
                defend_point = Point{r, c};
            }
        }
    }
    assert(attack_point.first >= 0);
    assert(defend_point.first >= 0);

    std::array<std::vector<std::pair<Point, double>>, 2> prescored;
    prescored[BLACK - 1].push_back({attack_point, 91.5});
    prescored[WHITE - 1].push_back({defend_point, 82.25});

    OrdinaryFallbackOptions options;
    options.prescored = &prescored;
    const WeightedPoints points =
        ordinary_fallback_by_count(search, board, 1, 1, BLACK, options);
    assert(points.size() == 2);
    assert(points[0].first == attack_point);
    assert(points[0].second == 91.5);
    assert(points[1].first == defend_point);
    assert(points[1].second == 82.25);
}

} // namespace

int main() {
    test_bid_and_sparse_tie();
    test_side_scores_matches_independent_scan();
    test_candidates_are_legal_unique_and_read_only();
    test_empty_and_sparse_boards();
    test_symmetry_and_frozen_weights();
    test_m10_white_order_and_overlap_bid();
    test_fallback_by_count();
    test_fallback_prescored_order_and_weights();
    return 0;
}
