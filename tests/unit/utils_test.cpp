#include "utils/utils.hpp"

#include <array>
#include <cassert>
#include <initializer_list>
#include <stdexcept>
#include <string>

using namespace gomoku;

namespace {

void test_board_helpers() {
    assert(in_board(0, 0));
    assert(in_board(14, 14));
    assert(!in_board(-1, 0));
    assert(!in_board(0, 15));

    Board board = empty_board();
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            assert(board[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] == EMPTY);
        }
    }

    assert(cell_state(board, 7, 7, BLACK) == CellState::Open);
    assert(cell_state(board, -1, 7, BLACK) == CellState::Close);
    assert(place(board, 7, 7, BLACK));
    assert(!place(board, 7, 7, WHITE));
    assert(!place(board, 15, 7, BLACK));
    assert(cell_state(board, 7, 7, BLACK) == CellState::Stone);
    assert(cell_state(board, 7, 7, WHITE) == CellState::Close);
    assert(cell_state_name(CellState::Stone) == "stone");
    assert(cell_state_name(CellState::Open) == "open");
    assert(cell_state_name(CellState::Close) == "close");

    // neighbors 不含自身，顺序为 dr 外层、dc 内层。
    const auto center_neighbors = neighbors(7, 7);
    assert(center_neighbors.size() == 24);
    assert(center_neighbors.front() == Point(5, 5));
    assert(center_neighbors.back() == Point(9, 9));
    const auto corner_neighbors = neighbors(0, 0, 2);
    assert(corner_neighbors.size() == 8);
    assert(corner_neighbors.front() == Point(0, 1));

    Board near = empty_board();
    assert(!has_stone_nearby(near, 7, 7, 2));
    near[7][7] = BLACK;
    assert(!has_stone_nearby(near, 7, 7, 2));  // 不含自身
    assert(has_stone_nearby(near, 7, 9, 2));
    assert(!has_stone_nearby(near, 7, 10, 2));
}

void test_check_win() {
    // 横向、纵向、两条斜线、黑白双方。
    for (int player : {BLACK, WHITE}) {
        for (const auto& direction : DIRECTIONS) {
            Board board = empty_board();
            const int dr = direction.first;
            const int dc = direction.second;
            for (int k = 0; k < 5; ++k) {
                board[static_cast<std::size_t>(5 + k * dr)]
                     [static_cast<std::size_t>(5 + k * dc)] = player;
            }
            const int center_r = 5 + 2 * dr;
            const int center_c = 5 + 2 * dc;
            assert(check_win(board, center_r, center_c, player));
            // 多一子长连仍成立。
            board[static_cast<std::size_t>(5 + 5 * dr)]
                 [static_cast<std::size_t>(5 + 5 * dc)] = player;
            assert(check_win(board, center_r, center_c, player));
        }
    }

    // 与 game.py 一致：中心可以是空点（假设落子），四邻子即可成五。
    Board completion = empty_board();
    completion[7][4] = BLACK;
    completion[7][5] = BLACK;
    completion[7][7] = BLACK;
    completion[7][8] = BLACK;
    assert(completion[7][6] == EMPTY);
    assert(check_win(completion, 7, 6, BLACK));
    assert(!check_win(completion, 7, 6, WHITE));

    // 有缝、被堵、越界不成五。
    Board split = empty_board();
    for (int c : {3, 4, 6, 7, 9}) split[7][c] = BLACK;
    assert(!check_win(split, 7, 8, BLACK));

    Board blocked = empty_board();
    for (int c = 4; c <= 7; ++c) blocked[7][c] = BLACK;
    blocked[7][3] = WHITE;
    blocked[7][8] = WHITE;
    assert(!check_win(blocked, 7, 4, BLACK));

    Board edge = empty_board();
    for (int c = 0; c < 5; ++c) edge[0][c] = WHITE;
    assert(check_win(edge, 0, 2, WHITE));
}

void test_game_coords_and_turn() {
    assert(current_player(0) == BLACK);
    assert(current_player(1) == WHITE);
    assert(current_player(224) == BLACK);
    assert(current_player(225) == WHITE);
    assert(!is_draw(224));
    assert(is_draw(225));

    Board board = empty_board();
    assert(is_legal_move(board, 7, 7));
    assert(!is_legal_move(board, -1, 7));
    board[7][7] = BLACK;
    assert(!is_legal_move(board, 7, 7));

    assert(coord(0, 0) == "A1");
    assert(coord(7, 7) == "H8");
    assert(coord(14, 14) == "O15");
    bool threw = false;
    try {
        (void)coord(15, 0);
    } catch (const std::out_of_range&) {
        threw = true;
    }
    assert(threw);

    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            const auto parsed = parse_coord(coord(r, c));
            assert(parsed.has_value());
            assert(*parsed == Point(r, c));
        }
    }
    assert(!parse_coord("").has_value());
    assert(!parse_coord("H").has_value());
    assert(!parse_coord("P1").has_value());
    assert(!parse_coord("A0").has_value());
    assert(!parse_coord("A16").has_value());
    assert(!parse_coord("H1x").has_value());
    assert(!parse_coord("h8").has_value());
}

void test_symmetry() {
    assert(ident(3, 5) == Point(3, 5));
    assert(rot90(3, 5) == Point(5, 11));
    assert(rot180(3, 5) == Point(11, 9));
    assert(rot270(3, 5) == Point(9, 3));
    assert(mir_h(3, 5) == Point(11, 5));
    assert(mir_v(3, 5) == Point(3, 9));
    assert(mir_d1(3, 5) == Point(5, 3));
    assert(mir_d2(3, 5) == Point(9, 11));

    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            Point p{r, c};
            for (int i = 0; i < 4; ++i) p = rot90(p.first, p.second);
            assert(p == Point(r, c));
            assert(mir_h(mir_h(r, c).first, mir_h(r, c).second) == Point(r, c));
            assert(mir_v(mir_v(r, c).first, mir_v(r, c).second) == Point(r, c));
            assert(mir_d1(mir_d1(r, c).first, mir_d1(r, c).second) == Point(r, c));
            assert(mir_d2(mir_d2(r, c).first, mir_d2(r, c).second) == Point(r, c));
            for (int symmetry = 0; symmetry < 8; ++symmetry) {
                const Point t = transform_point(r, c, symmetry);
                const Point back = inverse_point(t.first, t.second, symmetry);
                assert(back == Point(r, c));
            }
        }
    }
    // opening_book.py 的编号顺序与 search.py 不同：4..7 分别是
    // mir_v, mir_d2, mir_h, mir_d1。
    assert(transform_point(3, 5, 4) == mir_v(3, 5));
    assert(transform_point(3, 5, 5) == mir_d2(3, 5));
    assert(transform_point(3, 5, 6) == mir_h(3, 5));
    assert(transform_point(3, 5, 7) == mir_d1(3, 5));

    // (8,6) 落在对角对称轨道上，8 变换的最小坐标是 (6,6)。
    assert(canonical_point(8, 6) == Point(6, 6));
    assert(canonical_point(6, 6) == Point(6, 6));
    // 非对角点至少有一个变换把较大坐标翻到较小一侧。
    assert(canonical_point(9, 3) == Point(3, 5));
    assert(canonical_point(7, 7) == Point(7, 7));

    Board empty = empty_board();
    const auto [empty_key, empty_sym] = canonical_position_key(empty, BLACK);
    assert(empty_sym == 0);
    assert(empty_key.player == BLACK);
    assert(empty_key.black.empty() && empty_key.white.empty());

    Board board = empty_board();
    board[7][7] = BLACK;
    board[6][8] = WHITE;
    board[10][3] = BLACK;
    const auto [key, symmetry] = canonical_position_key(board, WHITE);
    assert(key.player == WHITE);
    assert(symmetry >= 0 && symmetry < 8);
    for (int candidate = 0; candidate < 8; ++candidate) {
        Board view = empty_board();
        for (int r = 0; r < SIZE; ++r) {
            for (int c = 0; c < SIZE; ++c) {
                if (board[r][c] == EMPTY) continue;
                const Point p = transform_point(r, c, candidate);
                view[p.first][p.second] = board[r][c];
            }
        }
        const auto [view_key, view_sym] = canonical_position_key(view, WHITE);
        assert(view_key == key);
        assert(view_sym >= 0 && view_sym < 8);
    }
    assert(canonical_position_key(board, BLACK).first != key);

    bool threw = false;
    try {
        (void)canonical_position_key(board, EMPTY);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    assert(threw);
}

}  // namespace

int main() {
    test_board_helpers();
    test_check_win();
    test_game_coords_and_turn();
    test_symmetry();
    return 0;
}
