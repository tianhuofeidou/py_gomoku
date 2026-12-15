#include "pattern/pattern.hpp"

#include <array>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace gomoku;

namespace {

int g_failures = 0;

void check_impl(bool ok, const char* text, int line) {
    if (!ok) {
        ++g_failures;
        std::cerr << "FAIL line " << line << ": " << text << '\n';
    }
}

#define CHECK(expr) check_impl(static_cast<bool>(expr), #expr, __LINE__)

Board empty_board() {
    Board board{};
    return board;
}

bool contains_point(const std::vector<Point>& points, Point target) {
    for (const auto& point : points) {
        if (point == target) return true;
    }
    return false;
}

void test_subclass_table() {
    PatternAnalyzer pa;
    CHECK(pa.parent_names.size() == 10);
    CHECK(pa.parent_id_of.at("FIVE") == 0);
    CHECK(pa.parent_id_of.at("LIVE4") == 1);
    CHECK(pa.parent_id_of.at("SLEEP4") == 2);
    CHECK(pa.parent_id_of.at("LIVE3") == 3);
    CHECK(pa.parent_id_of.at("SLEEP3") == 4);
    CHECK(pa.parent_id_of.at("LIVE2") == 5);
    CHECK(pa.parent_id_of.at("SLEEP2") == 6);
    CHECK(pa.parent_id_of.at("DEAD") == 7);
    CHECK(pa.parent_id_of.at("SINGLE") == 8);
    CHECK(pa.parent_id_of.at("NONE") == 9);

    CHECK(pa.subclass_table[0].size() == 1);
    CHECK(pa.subclass_table[1].size() == 10);
    CHECK(pa.subclass_table[2].size() == 44);
    CHECK(pa.subclass_table[3].size() == 25);
    CHECK(pa.subclass_table[4].size() == 28);
    CHECK(pa.subclass_table[5].size() == 28);
    CHECK(pa.subclass_table[6].size() == 13);
    CHECK(pa.subclass_table[7].size() == 1);
    CHECK(pa.subclass_table[8].size() == 1);
    CHECK(pa.subclass_table[9].size() == 1);
    int total = 0;
    for (const auto& table : pa.subclass_table) total += static_cast<int>(table.size());
    CHECK(total == 152);

    CHECK(pa._ordered_pair(4, 3) == "43");
    CHECK(pa._unordered_pair(4, 3) == "34");
    CHECK(PatternAnalyzer::SUBCLASS_NAMES.size() == 18);
    CHECK(PatternAnalyzer::SUBCLASS_NAMES[0] == "five");
    CHECK(PatternAnalyzer::SUBCLASS_NAMES[4] == "d33");
    CHECK(PatternAnalyzer::SUBCLASS_NAMES[17] == "none");

    bool threw = false;
    try {
        pa.encode_features({});
    } catch (const std::logic_error&) {
        threw = true;
    }
    CHECK(threw);
}

void test_scan_primitives() {
    PatternAnalyzer pa;
    Board board = empty_board();
    board[7][10] = WHITE;

    const ScanResult res = pa._scan_two(board, 7, 7, WHITE, 0, 1);
    CHECK(res.stones == 1);
    CHECK(res.l_gap == 0);
    CHECK(res.r_gap == 0);
    CHECK(res.l_edge[0] == 1 && res.l_edge[1] == 1);
    CHECK(res.r_edge[0] == 1 && res.r_edge[1] == 5);
    CHECK(!pa._overall_judge(res).has_value());

    const auto items = pa._normalize(res);
    CHECK(items.size() == 1);
    if (items.size() == 1) {
        CHECK(pa._classify(items[0]) == "SINGLE");
    }

    ScanResult mid;
    mid.stones = 4;
    mid.l_gap = 0;
    mid.r_gap = 1;
    mid.r_gap_locations = 1;
    mid.l_edge = PatternEdge{2, 1};
    mid.r_edge = PatternEdge{5, 1};
    const auto sides = PatternAnalyzer::_gap_sides(mid);
    CHECK(sides.has_value());
    if (sides.has_value()) {
        CHECK(sides->first == 2 && sides->second == 2);
    }
    const auto mid_class = PatternAnalyzer::_gap_pos_class(mid);
    CHECK(mid_class.has_value() && *mid_class == "mid");

    ScanResult edge;
    edge.stones = 4;
    edge.l_gap = 0;
    edge.r_gap = 1;
    edge.r_gap_locations = 1;
    edge.l_edge = PatternEdge{3, 1};
    edge.r_edge = PatternEdge{5, 1};
    const auto edge_sides = PatternAnalyzer::_gap_sides(edge);
    CHECK(edge_sides.has_value());
    if (edge_sides.has_value()) {
        CHECK(edge_sides->first == 3 && edge_sides->second == 1);
    }
    const auto edge_class = PatternAnalyzer::_gap_pos_class(edge);
    CHECK(edge_class.has_value() && *edge_class == "edge");

    ScanResult left_mid;
    left_mid.stones = 4;
    left_mid.l_gap = 1;
    left_mid.r_gap = 0;
    left_mid.l_gap_locations = 1;
    left_mid.l_edge = PatternEdge{5, 1};
    left_mid.r_edge = PatternEdge{2, 1};
    const auto left_sides = PatternAnalyzer::_gap_sides(left_mid);
    CHECK(left_sides.has_value());
    if (left_sides.has_value()) {
        CHECK(left_sides->first == 2 && left_sides->second == 2);
    }

    ScanResult no_gap;
    CHECK(!PatternAnalyzer::_gap_sides(no_gap).has_value());
    CHECK(!PatternAnalyzer::_gap_pos_class(no_gap).has_value());
}

void test_direction_patterns_for_player(int player) {
    PatternAnalyzer pa;
    const int opponent = 3 - player;

    // 连续五 + 外围跳子：仍为 FIVE，0 档，18 子类 0。
    {
        Board board = empty_board();
        for (int c = 3; c <= 7; ++c) board[7][c] = player;
        board[7][9] = player;
        const auto recs = pa.analyze_direction(board, 7, 5, player, 0, 1);
        CHECK(recs.size() == 1);
        if (recs.size() == 1) {
            CHECK(recs[0].parent == "FIVE");
            CHECK(recs[0].sub_name == "five");
        }
        CHECK(pa.direction_level(board, 7, 5, player, 0, 1) == 0);
        CHECK(pa.eval_point(board, 7, 5, player) == 0);
    }

    // 连续四 + 两端各有一个空的延伸外围子：仍为 LIVE4。
    {
        Board board = empty_board();
        for (int c = 3; c <= 6; ++c) board[7][c] = player;
        board[7][1] = player;
        board[7][8] = player;
        const auto recs = pa.analyze_direction(board, 7, 4, player, 0, 1);
        CHECK(recs.size() == 1);
        if (recs.size() == 1) {
            CHECK(recs[0].parent == "LIVE4");
        }
        CHECK(pa.direction_level(board, 7, 4, player, 0, 1) == 1);
        CHECK(pa.eval_point(board, 7, 4, player) == 1);
    }

    // 堵端跳四：SLEEP4，2 档；整点为 a1_ccc(8)。
    {
        Board board = empty_board();
        for (int offset : {-3, -2, -1, 0, 2}) board[7][7 + offset] = player;
        board[7][3] = opponent;
        const auto recs = pa.analyze_direction(board, 7, 7, player, 0, 1);
        CHECK(recs.size() == 1);
        if (recs.size() == 1) {
            CHECK(recs[0].parent == "SLEEP4");
        }
        CHECK(pa.direction_level(board, 7, 7, player, 0, 1) == 2);
        CHECK(pa.eval_point(board, 7, 7, player) == 8);
    }

    // 边界的单空端 / 半活端四。
    {
        struct Case {
            std::array<int, 5> columns;
            int pivot;
            const char* expected;
        };
        const Case cases[] = {
            {{1, 2, 3, 4, 6}, 4, "LIVE4"},
            {{8, 10, 11, 12, 13}, 10, "LIVE4"},
            {{0, 1, 2, 3, 5}, 3, "SLEEP4"},
            {{9, 11, 12, 13, 14}, 11, "SLEEP4"},
        };
        for (const auto& item : cases) {
            Board board = empty_board();
            for (int c : item.columns) board[7][c] = player;
            const auto recs = pa.analyze_direction(board, 7, item.pivot, player, 0, 1);
            CHECK(recs.size() == 1);
            if (recs.size() == 1) {
                CHECK(recs[0].parent == item.expected);
            }
        }
    }

    // 连续活三：LIVE3，3 档，18 子类 a2_ccc(12)，且不修改棋盘。
    {
        Board board = empty_board();
        for (int c = 5; c <= 7; ++c) board[7][c] = player;
        const Board before = board;
        const auto levels = pa.point_levels(board, 7, 6, player);
        CHECK(levels[0] == 3);
        CHECK(levels[1] == 5 && levels[2] == 5 && levels[3] == 5);
        const auto recs = pa.analyze_direction(board, 7, 6, player, 0, 1);
        CHECK(recs.size() == 1);
        if (recs.size() == 1) {
            CHECK(recs[0].parent == "LIVE3");
            CHECK(recs[0].sub_name == "live3_c_11");
        }
        CHECK(pa.eval_point(board, 7, 6, player) == 12);
        const auto all = pa.analyze_point(board, 7, 6, player);
        CHECK(all.size() == 4);
        CHECK(board == before);
    }

    // 双缝跳三 x_x_x：整体 SLEEP3，4 档，18 子类 b_ccc(16)。
    {
        Board board = empty_board();
        board[7][4] = player;
        board[7][6] = player;
        board[7][8] = player;
        const auto recs = pa.analyze_direction(board, 7, 6, player, 0, 1);
        CHECK(recs.size() == 1);
        if (recs.size() == 1) {
            CHECK(recs[0].parent == "SLEEP3");
            CHECK(recs[0].overall);
            CHECK(recs[0].gap_location == 1);
            CHECK(recs[0].sub_name == "sleep3_d_11");
        }
        CHECK(pa.direction_level(board, 7, 6, player, 0, 1) == 4);
        CHECK(pa.eval_point(board, 7, 6, player) == 16);
    }

    // 端 5 缝合：基子 (7,7) 与远处 (7,10) 形成双空跳二 LIVE2，非 SINGLE。
    {
        Board board = empty_board();
        board[7][10] = player;
        const auto recs = pa.analyze_direction(board, 7, 7, player, 0, 1);
        CHECK(recs.size() == 1);
        if (recs.size() == 1) {
            CHECK(recs[0].parent == "LIVE2");
            CHECK(recs[0].double_gap);
            CHECK(recs[0].stones == 2);
            CHECK(recs[0].gap_location == 2);
            CHECK(recs[0].sub_name == "live2_j2_11");
        }
        CHECK(pa.direction_level(board, 7, 7, player, 0, 1) == 4);
        CHECK(pa.eval_point(board, 7, 7, player) == 16);
    }
    {
        Board board = empty_board();
        board[7][4] = player;
        const auto recs = pa.analyze_direction(board, 7, 7, player, 0, 1);
        CHECK(recs.size() == 1);
        if (recs.size() == 1) {
            CHECK(recs[0].parent == "LIVE2");
            CHECK(recs[0].double_gap);
            CHECK(recs[0].sub_name == "live2_j2_11");
        }
    }
}

void test_whole_point_and_split_gaps() {
    PatternAnalyzer pa;

    // 两个独立缝隙：拆成两条 SLEEP4，且各自 gap_sides=(2,2)。
    {
        Board board = empty_board();
        for (int c : {3, 4, 6, 7, 9, 10}) board[7][c] = BLACK;
        const auto recs = pa.analyze_direction(board, 7, 6, BLACK, 0, 1);
        CHECK(recs.size() == 2);
        for (const auto& rec : recs) {
            CHECK(rec.parent == "SLEEP4");
            CHECK(rec.gap_sides.has_value());
            if (rec.gap_sides.has_value()) {
                CHECK(rec.gap_sides->first == 2 && rec.gap_sides->second == 2);
            }
        }
    }

    // 同轴双四：direction_level 返回 6，整点 d44(2)，两个不同的成五点。
    for (int player : {BLACK, WHITE}) {
        Board board = empty_board();
        for (int c : {4, 6, 8, 10}) board[7][c] = player;
        const auto levels = pa.point_levels(board, 7, 7, player);
        CHECK(levels[0] == PatternAnalyzer::DIR_DOUBLE_FOUR);
        CHECK(levels[1] == 5 && levels[2] == 5 && levels[3] == 5);
        CHECK(pa.direction_level(board, 7, 7, player, 0, 1) ==
              PatternAnalyzer::DIR_DOUBLE_FOUR);
        const auto wins = pa.five_points_in_direction(board, 7, 7, player, 0, 1);
        CHECK(wins.size() == 2);
        CHECK(contains_point(wins, Point{7, 5}));
        CHECK(contains_point(wins, Point{7, 9}));
        const auto all_wins = pa.five_points(board, 7, 7, player);
        CHECK(contains_point(all_wins, Point{7, 5}));
        CHECK(contains_point(all_wins, Point{7, 9}));
        CHECK(pa.eval_point(board, 7, 7, player) == 2);
        CHECK(pa.point_subclass(board, 7, 7, player) == 2);
    }

    // 双活三交叉：18 子类 d33(4)。
    for (int player : {BLACK, WHITE}) {
        Board board = empty_board();
        for (int k = -1; k <= 1; ++k) {
            board[7 + k][7] = player;
            board[7][7 + k] = player;
        }
        const Board before = board;
        const auto levels = pa.point_levels(board, 7, 7, player);
        CHECK(levels[0] == 3 && levels[1] == 3);
        CHECK(levels[2] == 5 && levels[3] == 5);
        CHECK(pa.eval_point(board, 7, 7, player) == 4);
        int live3_count = 0;
        for (const auto& rec : pa.analyze_point(board, 7, 7, player)) {
            if (rec.parent == "LIVE3") ++live3_count;
        }
        CHECK(live3_count == 2);
        CHECK(board == before);
    }

    // Search._classify_levels 组合规则。
    CHECK(pa.classify_levels({0, 5, 5, 5}) == 0);
    CHECK(pa.classify_levels({1, 5, 5, 5}) == 1);
    CHECK(pa.classify_levels({2, 2, 5, 5}) == 2);
    CHECK(pa.classify_levels({PatternAnalyzer::DIR_DOUBLE_FOUR, 5, 5, 5}) == 2);
    CHECK(pa.classify_levels({2, 3, 5, 5}) == 3);
    CHECK(pa.classify_levels({3, 3, 5, 5}) == 4);
    CHECK(pa.classify_levels({2, 5, 5, 5}) == 8);
    CHECK(pa.classify_levels({2, 4, 5, 5}) == 7);
    CHECK(pa.classify_levels({3, 5, 5, 5}) == 12);
    CHECK(pa.classify_levels({3, 4, 4, 4}) == 9);
    CHECK(pa.classify_levels({4, 5, 5, 5}) == 16);
    CHECK(pa.classify_levels({4, 4, 4, 4}) == 13);
    CHECK(pa.classify_levels({5, 5, 5, 5}) == 17);

    // 空盘任意空点均为 none(17)。
    Board empty = empty_board();
    CHECK(pa.eval_point(empty, 7, 7, BLACK) == 17);
    CHECK(pa.eval_point(empty, 7, 7, WHITE) == 17);
}

} // namespace

int main() {
    test_subclass_table();
    test_scan_primitives();
    test_direction_patterns_for_player(BLACK);
    test_direction_patterns_for_player(WHITE);
    test_whole_point_and_split_gaps();
    if (g_failures != 0) {
        std::cerr << g_failures << " pattern test(s) failed\n";
        return 1;
    }
    return 0;
}
