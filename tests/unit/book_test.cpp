#include "book/book.hpp"

#include <algorithm>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace gomoku;

namespace {

int g_failures = 0;

#define CHECK(...)                                                              \
    do {                                                                        \
        if (!(__VA_ARGS__)) {                                                   \
            std::cerr << __FILE__ << ':' << __LINE__ << ": CHECK failed: "      \
                      << #__VA_ARGS__ << '\n';                                  \
            ++g_failures;                                                       \
        }                                                                       \
    } while (false)

#define CHECK_THROWS(expression)                                                \
    do {                                                                        \
        bool threw_invalid_argument = false;                                    \
        try {                                                                   \
            (void)(expression);                                                 \
        } catch (const std::invalid_argument&) {                                \
            threw_invalid_argument = true;                                      \
        } catch (...) {                                                         \
        }                                                                       \
        if (!threw_invalid_argument) {                                          \
            std::cerr << __FILE__ << ':' << __LINE__                           \
                      << ": expected std::invalid_argument from "               \
                      << #expression << '\n';                                   \
            ++g_failures;                                                       \
        }                                                                       \
    } while (false)

Board empty_board() {
    Board board{};
    for (auto& row : board) row.fill(EMPTY);
    return board;
}

Board board_of(const std::vector<int>& black, const std::vector<int>& white) {
    Board board = empty_board();
    for (const int cell : black) board[cell / SIZE][cell % SIZE] = BLACK;
    for (const int cell : white) board[cell / SIZE][cell % SIZE] = WHITE;
    return board;
}

Board rotate_board(const Board& board, int symmetry) {
    Board changed = empty_board();
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] == EMPTY) continue;
            const Point point = transform_point(r, c, symmetry);
            changed[point.first][point.second] = board[r][c];
        }
    }
    return changed;
}

OpeningRecord make_record(const Board& board, int player, Point move) {
    const CanonicalPosition canonical = canonical_position(board, player);
    const Point stored = transform_point(move, canonical.symmetry);
    return OpeningRecord{
        canonical.key.player, canonical.key.black, canonical.key.white,
        stored.first, stored.second
    };
}

void test_symmetry_and_canonical() {
    for (int symmetry = 0; symmetry < 8; ++symmetry) {
        for (int r = 0; r < SIZE; ++r) {
            for (int c = 0; c < SIZE; ++c) {
                CHECK(inverse_point(transform_point(r, c, symmetry), symmetry)
                      == Point{r, c});
                CHECK(inverse_point(transform_point(Point{r, c}, symmetry), symmetry)
                      == Point{r, c});
            }
        }
    }
    CHECK(transform_point(0, 0, 4) == Point{0, 14});
    CHECK(transform_point(3, 5, 1) == Point{5, 11});

    Board board = empty_board();
    const std::vector<std::tuple<int, int, int>> stones = {
        {7, 7, BLACK}, {6, 7, WHITE}, {5, 9, BLACK}, {8, 5, WHITE},
        {9, 8, BLACK}, {4, 6, WHITE}
    };
    for (const auto& [r, c, color] : stones) board[r][c] = color;
    const CanonicalPosition canonical = canonical_position(board, BLACK);
    for (int symmetry = 0; symmetry < 8; ++symmetry) {
        const Board changed = rotate_board(board, symmetry);
        const CanonicalPosition rotated = canonical_position(changed, BLACK);
        CHECK(rotated.key == canonical.key);
    }
    CHECK_THROWS(canonical_position(board, EMPTY));
}

void test_custom_lookup_and_validation() {
    Board board = empty_board();
    const std::vector<std::tuple<int, int, int>> stones = {
        {7, 7, BLACK}, {6, 7, WHITE}, {5, 9, BLACK}, {8, 5, WHITE},
        {9, 8, BLACK}, {4, 6, WHITE}
    };
    for (const auto& [r, c, color] : stones) board[r][c] = color;
    const Point move{1, 2};
    const OpeningRecord record = make_record(board, BLACK, move);
    const OpeningBook book(std::vector<OpeningRecord>{record});
    for (int symmetry = 0; symmetry < 8; ++symmetry) {
        const Board changed = rotate_board(board, symmetry);
        const auto found = book.lookup(changed, BLACK);
        CHECK(found.has_value());
        if (found) CHECK(*found == transform_point(move, symmetry));
        CHECK(!book.lookup(changed, WHITE).has_value());
    }
    Board extra = board;
    extra[14][14] = WHITE;
    CHECK(!book.lookup(extra, BLACK).has_value());

    CHECK_THROWS(OpeningBook(std::vector<OpeningRecord>{
        OpeningRecord{BLACK, {0}, {}, 0, 0}
    }));
    CHECK_THROWS(OpeningBook(std::vector<OpeningRecord>{
        OpeningRecord{BLACK, {}, {}, 0, 0},
        OpeningRecord{BLACK, {}, {}, 1, 1}
    }));

    const OpeningRecord primary{BLACK, {}, {}, 7, 7};
    CHECK_THROWS(OpeningBook(std::vector<OpeningRecord>{primary},
                             std::vector<OpeningRecord>{primary}));
    CHECK_THROWS(OpeningBook(std::vector<OpeningRecord>{primary},
                             std::vector<OpeningRecord>{
                                 OpeningRecord{WHITE, {112}, {}, 6, 7}
                             }));
    CHECK_THROWS(OpeningBook(std::vector<OpeningRecord>{primary},
                             std::vector<OpeningRecord>{
                                 OpeningRecord{BLACK, {}, {}, 15, 0}
                             }));

    const OpeningRecord alternate{BLACK, {}, {}, 7, 8};
    const OpeningBook with_alt(std::vector<OpeningRecord>{primary},
                               std::vector<OpeningRecord>{alternate});
    const std::vector<Point> choices = with_alt.lookup_choices(empty_board(), BLACK);
    CHECK(choices.size() == 2);
    if (choices.size() == 2) {
        CHECK(choices[0] == Point{7, 7});
        CHECK(choices[1] == Point{7, 8});
    }
    const auto best = with_alt.lookup(empty_board(), BLACK);
    CHECK(best.has_value() && *best == Point{7, 7});

    const FrontMove custom_front = with_alt.front_move(empty_board(), BLACK, 0);
    CHECK(custom_front.point.has_value() && *custom_front.point == Point{7, 7});
    CHECK(custom_front.source.has_value() && *custom_front.source == "custom-book");

    CHECK_THROWS(OpeningBook(
        std::vector<OpeningRecord>{},
        std::nullopt,
        std::vector<FrontRecord>{
            FrontRecord{BLACK, {}, {}, 7, 7, FrontKind::Coverage,
                        std::nullopt, std::nullopt, std::nullopt, "bad"}
        }));
}

void test_packaged_opening_book() {
    const BookProvenance& provenance = packaged_book_provenance();
    CHECK(provenance.rule == "freestyle15");
    CHECK(!provenance.proven);
    CHECK(provenance.positions ==
          static_cast<int>(packaged_opening_records().size()));
    CHECK(provenance.alternative_moves ==
          static_cast<int>(packaged_opening_alternatives().size()));
    CHECK(provenance.candidate_positions ==
          static_cast<int>(packaged_study_candidates().size()));
    CHECK(!packaged_opening_records().empty());

    const OpeningBook book;
    for (const OpeningRecord& record : packaged_opening_records()) {
        const Board board = board_of(record.black, record.white);
        CHECK(board[record.r][record.c] == EMPTY);
        const auto move = book.lookup(board, record.player);
        CHECK(move.has_value());
        if (move) CHECK(*move == Point{record.r, record.c});
    }

    for (const OpeningRecord& record : packaged_opening_alternatives()) {
        const Board board = board_of(record.black, record.white);
        const std::vector<Point> choices = book.lookup_choices(board, record.player);
        CHECK(choices.size() == 2);
        if (choices.size() == 2) {
            CHECK(choices[1] == Point{record.r, record.c});
            CHECK(choices[0] != choices[1]);
            CHECK(book.lookup(board, record.player) ==
                  std::optional<Point>{choices[0]});
        }
        CHECK(board[record.r][record.c] == EMPTY);
    }

    for (const OpeningRecord& record : packaged_study_candidates()) {
        CHECK(record.black.size() + record.white.size() >= 6);
        const Board board = board_of(record.black, record.white);
        CHECK(book.lookup_choices(board, record.player).empty());
        const auto move = book.lookup(board, record.player);
        CHECK(move.has_value());
        if (move) CHECK(*move == Point{record.r, record.c});
        CHECK(board[record.r][record.c] == EMPTY);
    }

    Board line = empty_board();
    const std::vector<std::pair<int, int>> points = {
        {7, 7}, {6, 7}, {5, 9}, {6, 8}, {6, 6}
    };
    for (std::size_t i = 0; i < points.size(); ++i) {
        line[points[i].first][points[i].second] =
            static_cast<int>(i % 2) + BLACK;
    }
    const auto white_six = book.lookup(line, WHITE);
    CHECK(white_six.has_value() && *white_six == Point{8, 8});
    line[6][6] = EMPTY;
    line[14][14] = BLACK;
    CHECK(!book.lookup(line, WHITE).has_value());
}

void test_packaged_front_book() {
    const FrontProvenance& provenance = packaged_front_provenance();
    CHECK(provenance.rule == "freestyle15");
    CHECK(!provenance.proven);
    CHECK(provenance.positions == 103);
    CHECK(provenance.candidate_moves ==
          static_cast<int>(packaged_front_records().size()));
    CHECK(provenance.primary_moves == 102);
    CHECK(provenance.policy_moves == 2);
    CHECK(provenance.unrated_moves == 7);
    CHECK((provenance.positions_by_stones ==
           std::array<int, 5>{1, 1, 5, 27, 69}));
    CHECK(provenance.black_three_confirmed == 27);
    CHECK(provenance.white_four_full_candidates == 75);
    CHECK(provenance.white_four_confirmed == 74);
    CHECK(provenance.white_four_dropped == "I10/G9/H11");
    CHECK(provenance.black_five_original == 820);
    CHECK(provenance.black_five_confirmed == 429);
    CHECK(provenance.black_five_unique == 407);
    CHECK(provenance.black_five_duplicates == 0);

    const OpeningBook book;
    CHECK(book.max_stones() >= 6);
    CHECK(book.front_provenance().positions == provenance.positions);

    using GroupKey = std::tuple<int, std::vector<int>, std::vector<int>>;
    std::map<GroupKey, std::vector<const FrontRecord*>> groups;
    for (const FrontRecord& row : packaged_front_records()) {
        CHECK(!row.source.empty());
        groups[GroupKey{row.player, row.black, row.white}].push_back(&row);
    }
    CHECK(static_cast<int>(groups.size()) == provenance.positions);

    for (const auto& [key, rows] : groups) {
        const int player = std::get<0>(key);
        const std::vector<int>& black = std::get<1>(key);
        const std::vector<int>& white = std::get<2>(key);
        const Board board = board_of(black, white);
        std::set<Point> stored;
        bool has_policy = false;
        for (const FrontRecord* row : rows) {
            CHECK(row->player == player);
            CHECK(row->r >= 0 && row->r < SIZE && row->c >= 0 && row->c < SIZE);
            stored.insert(Point{row->r, row->c});
            CHECK(!row->source.empty());
            if (row->kind == FrontKind::Policy) has_policy = true;
        }
        const std::vector<FrontChoice> choices = book.front_choices(board, player);
        std::set<Point> actual;
        for (const FrontChoice& choice : choices) actual.insert(choice.point);
        CHECK(choices.size() == rows.size());
        CHECK(actual == stored);

        if (!has_policy) {
            std::set<Point> picks;
            for (int symmetry = 0; symmetry < 8; ++symmetry) {
                const FrontMove pick = book.front_move(board, player, symmetry);
                CHECK(pick.point.has_value());
                if (pick.point) picks.insert(*pick.point);
                CHECK(pick.source.has_value() && !pick.source->empty());
            }
            CHECK(picks.size() == 1);
        }

        for (int symmetry = 0; symmetry < 8; ++symmetry) {
            const Board view = rotate_board(board, symmetry);
            const std::vector<FrontChoice> view_choices =
                book.front_choices(view, player);
            const CanonicalPosition canonical = canonical_position(view, player);
            std::set<Point> mapped;
            for (const FrontChoice& choice : view_choices) {
                mapped.insert(transform_point(choice.point, canonical.symmetry));
            }
            CHECK(mapped == stored);
            CHECK(view_choices.size() == rows.size());

            const FrontMove view_move = book.front_move(view, player, symmetry);
            CHECK(view_move.point.has_value());
            if (view_move.point) {
                CHECK(view_choices.end() != std::find_if(
                    view_choices.begin(), view_choices.end(),
                    [&](const FrontChoice& choice) {
                        return choice.point == *view_move.point;
                    }));
                CHECK(view[view_move.point->first][view_move.point->second] == EMPTY);
            }
            const OpeningMove opening = opening_move(book, board, player, symmetry);
            CHECK(opening.point.has_value());
            if (opening.point && view_move.point) {
                CHECK(*opening.point == inverse_point(*view_move.point, symmetry));
                CHECK(board[opening.point->first][opening.point->second] == EMPTY);
            }
        }
    }

    // 白二只允许正邻/斜邻，八种视角各取一个方向。
    Board one_stone = empty_board();
    one_stone[7][7] = BLACK;
    const std::vector<FrontChoice> white_two = book.front_choices(one_stone, WHITE);
    CHECK(white_two.size() == 2);
    for (const FrontChoice& choice : white_two) {
        CHECK(choice.kind == FrontKind::Policy);
        CHECK(std::max(std::abs(choice.point.first - 7),
                       std::abs(choice.point.second - 7)) == 1);
    }
    std::set<Point> white_moves;
    for (int symmetry = 0; symmetry < 8; ++symmetry) {
        const OpeningMove move = opening_move(book, one_stone, WHITE, symmetry);
        CHECK(move.point.has_value());
        if (move.point) {
            CHECK(std::max(std::abs(move.point->first - 7),
                           std::abs(move.point->second - 7)) == 1);
            white_moves.insert(*move.point);
        }
    }
    std::set<Point> expected_white_moves;
    for (int r = 6; r <= 8; ++r) {
        for (int c = 6; c <= 8; ++c) {
            if (r == 7 && c == 7) continue;
            expected_white_moves.insert(Point{r, c});
        }
    }
    CHECK(white_moves == expected_white_moves);

    // 完整盘面匹配，平移不命中。
    Board board = empty_board();
    board[7][7] = BLACK;
    board[8][7] = WHITE;
    board[6][8] = BLACK;
    CHECK(!book.front_choices(board, WHITE).empty());
    Board shifted = empty_board();
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] != EMPTY && r + 1 < SIZE && c + 1 < SIZE) {
                shifted[r + 1][c + 1] = board[r][c];
            }
        }
    }
    CHECK(book.front_choices(shifted, WHITE).empty());

    // 第5手只认完整前四手盘面；第6手起退出接管。
    Board four_stones = empty_board();
    four_stones[7][7] = BLACK;
    four_stones[8][7] = WHITE;
    four_stones[6][8] = BLACK;
    four_stones[8][6] = WHITE;
    CHECK(!book.front_choices(four_stones, BLACK).empty());
    Board five_stones = four_stones;
    five_stones[0][0] = BLACK;
    five_stones[0][1] = WHITE;
    CHECK(book.front_choices(five_stones, BLACK).empty());
}

void test_front_phase_and_first_five_plies() {
    CHECK(front_phase(empty_board()));
    CHECK(front_takeover_eligible(empty_board(), BLACK));
    CHECK(front_takeover_eligible(empty_board(), WHITE));

    Board three_black = empty_board();
    three_black[0][0] = BLACK;
    three_black[0][1] = BLACK;
    three_black[0][2] = BLACK;
    CHECK(front_takeover_eligible(three_black, BLACK) == false);

    const OpeningBook book;
    for (const int symmetry : {0, 3}) {
        Board board = empty_board();
        std::set<Point> taken;
        for (int ply = 1; ply <= 5; ++ply) {
            const int player = (ply % 2 == 1) ? BLACK : WHITE;
            CHECK(front_phase(board));
            CHECK(front_takeover_eligible(board, player));
            const OpeningMove move = opening_move(book, board, player, symmetry);
            CHECK(move.point.has_value());
            CHECK(move.source.has_value() && !move.source->empty());
            if (!move.point) continue;
            const Point point = *move.point;
            CHECK(board[point.first][point.second] == EMPTY);
            CHECK(taken.insert(point).second);
            board[point.first][point.second] = player;
        }
        CHECK(taken.size() == 5);
        CHECK(!front_phase(board));
        CHECK(!front_takeover_eligible(board, WHITE));
        CHECK(book.front_choices(board, WHITE).empty());
        CHECK(!book.front_move(board, WHITE, symmetry).point.has_value());
        CHECK(!opening_move(book, board, WHITE, symmetry).point.has_value());
    }
}

void test_front_kind_helpers() {
    CHECK(front_kind_name(FrontKind::Primary) == "primary");
    CHECK(front_kind_name(FrontKind::Policy) == "policy");
    CHECK(front_kind_name(FrontKind::Coverage) == "coverage");
    CHECK(front_kind_name(FrontKind::Unrated) == "unrated");
    for (const FrontKind kind : {FrontKind::Primary, FrontKind::Policy,
                                 FrontKind::Coverage, FrontKind::Unrated}) {
        const auto parsed = parse_front_kind(front_kind_name(kind));
        CHECK(parsed.has_value() && *parsed == kind);
    }
    CHECK(!parse_front_kind("unknown").has_value());
}

void test_opening_fallback() {
    const auto center = opening_fallback(empty_board(), WHITE);
    CHECK(center.has_value() && *center == Point{7, 7});
    const auto black_center = opening_fallback(empty_board(), BLACK);
    CHECK(black_center.has_value() && *black_center == Point{7, 7});

    Board full = empty_board();
    for (auto& row : full) row.fill(BLACK);
    CHECK(!opening_fallback(full, WHITE).has_value());

    Board corner = empty_board();
    corner[0][0] = BLACK;
    const auto near_corner = opening_fallback(corner, WHITE);
    CHECK(near_corner.has_value() && *near_corner == Point{1, 1});
    CHECK(near_corner.has_value() && near_corner->first <= 1 && near_corner->second <= 1);

    Board center_stone = empty_board();
    center_stone[7][7] = BLACK;
    const WeightedPoints tactical = {
        {{7, 8}, 10.0},
        {{5, 5}, 10.0},
        {{8, 8}, 20.0},
    };
    const auto tactical_pick = opening_fallback(center_stone, BLACK, tactical);
    CHECK(tactical_pick.has_value() && *tactical_pick == Point{8, 8});

    Board pair = empty_board();
    pair[7][7] = BLACK;
    pair[8][8] = WHITE;
    const WeightedPoints tied = {
        {{7, 8}, 10.0},
        {{7, 6}, 10.0},
    };
    const auto tied_pick = opening_fallback(pair, BLACK, tied);
    CHECK(tied_pick.has_value() && *tied_pick == Point{7, 8});
}

}  // namespace

int main() {
    test_symmetry_and_canonical();
    test_custom_lookup_and_validation();
    test_packaged_opening_book();
    test_packaged_front_book();
    test_front_phase_and_first_five_plies();
    test_front_kind_helpers();
    test_opening_fallback();
    if (g_failures != 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "book_test: all checks passed\n";
    return 0;
}
