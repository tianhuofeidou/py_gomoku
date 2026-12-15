#include "tactical/tactical.hpp"

#include "pattern/pattern.hpp"
#include "tree/tree.hpp"
#include "state/state.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

using namespace gomoku;

namespace {

int failures = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

bool near(double a, double b) {
    return std::abs(a - b) < 1e-9;
}

std::unique_ptr<Search> make_search() {
    if constexpr (std::is_default_constructible_v<Search>) {
        return std::make_unique<Search>();
    } else if constexpr (std::is_constructible_v<Search, PatternAnalyzer>) {
        return std::make_unique<Search>(PatternAnalyzer{});
    } else {
        PatternAnalyzer pattern;
        return std::make_unique<Search>(pattern);
    }
}

Board empty_board() {
    Board board{};
    for (auto& row : board) {
        row.fill(EMPTY);
    }
    return board;
}

Point rc(std::string_view token) {
    const int row = std::stoi(std::string(token.substr(1))) - 1;
    const int col = static_cast<int>(token[0]) - static_cast<int>('A');
    return Point{row, col};
}

void play(Search& search, Board& board, int r, int c, int player) {
    check(board[r][c] == EMPTY, "test move must target an empty cell");
    board[r][c] = player;
    Journal journal;
    if constexpr (requires { search.on_move(board, r, c, player, journal, true); }) {
        search.on_move(board, r, c, player, journal, true);
    } else {
        search.on_move(board, r, c, player, journal);
    }
}

void play_token(Search& search, Board& board, std::string_view token, int player) {
    const Point point = rc(token);
    play(search, board, point.first, point.second, player);
}

Board copy_table(const auto& table) {
    Board out{};
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            out[r][c] = table[r][c];
        }
    }
    return out;
}

bool table_equals(const auto& table, const Board& snapshot) {
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (table[r][c] != snapshot[r][c]) {
                return false;
            }
        }
    }
    return true;
}

std::optional<double> weight_at(const WeightedPoints& points, Point point) {
    for (const auto& [p, weight] : points) {
        if (p == point) {
            return weight;
        }
    }
    return std::nullopt;
}

struct Snapshot {
    Board board;
    Board sb;
    Board sw;

    static Snapshot take(const Search& search, const Board& board) {
        return Snapshot{board, copy_table(search.sb()), copy_table(search.sw())};
    }

    bool matches(const Search& search, const Board& current) const {
        return current == board
            && table_equals(search.sb(), sb)
            && table_equals(search.sw(), sw);
    }
};

void test_d34_game_35_and_symmetry() {
    const char* game_tokens[] = {
        "H8", "G7", "F6", "H6", "F8", "F7", "E7", "G6", "G5", "D8",
        "H4", "I3", "J6", "G9", "I5", "G3", "K7", "L8", "K5", "G8",
        "G10", "J5", "I7", "L4", "J7", "H7", "I6", "I8", "J9", "H5",
        "I4", "D9", "E8", "F9", "E9", "D11", "E10", "E6", "E11",
    };
    const Point d11{10, 3};
    const Point e10{9, 4};

    auto search = make_search();
    Board board = empty_board();
    search->rebuild_all(board);
    for (int i = 0; i < 35; ++i) {
        play_token(*search, board, game_tokens[i], (i % 2 == 0) ? BLACK : WHITE);
    }
    const Snapshot before = Snapshot::take(*search, board);
    check(d34_is_defensible(*search, board, d11.first, d11.second, WHITE),
          "D11 must be detected as defensible d34");
    check(search->sw()[d11.first][d11.second] == 3,
          "D11 raw subclass in white state table must stay 3");

    const auto [reason, points] = tactical_candidates(*search, board, WHITE);
    check(reason == "opp-vcf", "game 35 must yield opp-vcf after d34 downgrade");
    // E10 兼防不再排除共同防点和其他有效冲四入口。
    const std::array<Point, 4> expected{e10, rc("E6"), rc("E4"), rc("F5")};
    check(points.size() == expected.size(), "game 35 defense count");
    for (auto p : expected)
        check(weight_at(points, p) == 100.0, "game 35 defense and weight");
    check(before.matches(*search, board), "tactical_candidates must roll back board/state");

    // 90 度旋转 + 黑白互换的对称局。
    auto rotated_search = make_search();
    Board rotated = empty_board();
    rotated_search->rebuild_all(rotated);
    for (int i = 0; i < 35; ++i) {
        const Point point = rc(game_tokens[i]);
        const int player = (i % 2 == 0) ? BLACK : WHITE;
        // 旋转换色： (r,c,player) -> (c, 14-r, 3-player)。Search 增量不依赖手番。
        const int rr = point.second;
        const int cc = SIZE - 1 - point.first;
        const int rp = 3 - player;
        play(*rotated_search, rotated, rr, cc, rp);
    }
    // 旋转公式 (r,c)->(c,14-r)。
    const auto [rotated_reason, rotated_points] =
        tactical_candidates(*rotated_search, rotated, BLACK);
    check(rotated_reason == "opp-vcf", "rotated game must keep opp-vcf");
    check(rotated_points.size() == expected.size(), "rotated defense count");
    for (auto p : expected)
        check(weight_at(rotated_points, {p.second, SIZE - 1 - p.first}) == 100.0,
              "rotated defense must preserve point and weight");
}

void test_d34_live4_and_no_counter() {
    {
        auto search = make_search();
        Board board = empty_board();
        search->rebuild_all(board);
        const std::array<std::array<int, 3>, 8> stones = {{
            {7, 4, WHITE}, {7, 5, WHITE}, {7, 6, WHITE}, {7, 7, BLACK},
            {4, 3, WHITE}, {5, 3, WHITE}, {6, 3, WHITE}, {3, 3, BLACK},
        }};
        for (const auto& stone : stones) {
            play(*search, board, stone[0], stone[1], stone[2]);
        }
        check(search->sw()[7][3] == 2, "d44 raw subclass must be 2");
        check(!d34_is_defensible(*search, board, 7, 3, WHITE),
              "live4/d44 with two win points must not downgrade");
    }
    {
        auto search = make_search();
        Board board = empty_board();
        search->rebuild_all(board);
        const std::array<std::array<int, 3>, 6> stones = {{
            {7, 4, WHITE}, {7, 5, WHITE}, {7, 6, WHITE}, {7, 7, BLACK},
            {5, 3, WHITE}, {6, 3, WHITE},
        }};
        for (const auto& stone : stones) {
            play(*search, board, stone[0], stone[1], stone[2]);
        }
        check(search->sw()[7][3] == 3, "d34 raw subclass must be 3");
        check(!d34_is_defensible(*search, board, 7, 3, WHITE),
              "unique block with no counter-four must keep d34");
    }
}

void build_ecd_prefix(Search& search, Board& board, bool swap,
                      const std::vector<std::string_view>& black_moves,
                      const std::vector<std::string_view>& white_moves) {
    board = empty_board();
    search.rebuild_all(board);
    std::vector<std::pair<std::string_view, int>> moves;
    if (swap) {
        moves.emplace_back("A1", WHITE);
    }
    for (std::size_t i = 0; i < black_moves.size(); ++i) {
        moves.emplace_back(black_moves[i], BLACK);
        moves.emplace_back(white_moves[i], WHITE);
    }
    for (const auto& [token, side] : moves) {
        const int actual = swap ? 3 - side : side;
        play_token(search, board, token, actual);
    }
}

void test_vcf_proof_and_root_proof() {
    const std::vector<std::string_view> black_setup = {
        "D8", "E8", "F8", "G9", "G10", "E11", "F11"};
    const std::vector<std::string_view> white_setup = {
        "C8", "G7", "I7", "K3", "L3", "M3", "A15"};
    const Point g8 = rc("G8");

    for (const bool swap : {false, true}) {
        auto search = make_search();
        Board board = empty_board();
        build_ecd_prefix(*search, board, swap, black_setup, white_setup);
        const int player = swap ? WHITE : BLACK;
        const auto& state = (player == BLACK) ? search->sb() : search->sw();
        check(is_four_grade(state[g8.first][g8.second]),
              "G8 must be predicted as a four grade before placement");
        const Snapshot before = Snapshot::take(*search, board);
        const std::optional<Point> proof = vcf_proof(*search, board, player);
        check(proof.has_value() && *proof == g8,
              "VCF proof must find G8 for both colors");
        check(before.matches(*search, board),
              "vcf_proof must restore board and state tables");

        if (!swap) {
            const auto [nonroot_reason, nonroot_points] =
                tactical_candidates(*search, board, player, false);
            check(nonroot_reason == "opp-vcf",
                  "non-root tactical candidates must hit opp-vcf");
            (void)nonroot_points;
            const auto [root_reason, root_points] =
                tactical_candidates(*search, board, player, true);
            check(root_reason == "my-vcf-proof",
                  "root tactical candidates must prefer my-vcf-proof");
            check(root_points.size() == 1 && root_points[0].first == g8
                      && near(root_points[0].second, 100.0),
                  "root proof must return only G8 with weight 100");
            check(before.matches(*search, board),
                  "root tactical candidates must restore board and state");

            DeepSearch deep(*search);
            {
                auto turn = deep.competition_turn(DeepSearch::monotonic_now(), 0.0);
                check(search->vcf_deadline.has_value(), "turn propagates settle deadline");
                check(!vcf_proof(*search, board, player).has_value(),
                      "expired competition deadline stops proven VCF attack");
                const auto [expired_reason, expired_points] =
                    tactical_candidates(*search, board, player, false);
                check(expired_reason == "opp-vcf" && weight_at(expired_points, g8).has_value(),
                      "deadline retains the original threat and unresolved G8");
                check(before.matches(*search, board), "expired VCF restores board and tables");
            }
            check(!deep.competition_active() && !search->vcf_deadline.has_value(),
                  "normal turn exit clears tree clock and tactical deadline");
            check(vcf_proof(*search, board, player) == std::optional<Point>{g8},
                  "VCF attack works again after timed turn");
        }
    }

    // 反四堵点续冲：黑 G8，白 H8，黑 G11，白 G12 后，黑冲四应手 H11。
    auto search = make_search();
    Board board = empty_board();
    const std::vector<std::string_view> black2 = {
        "D8", "E8", "F8", "G9", "G10", "E11", "F11", "A1", "O1", "O15"};
    const std::vector<std::string_view> white2 = {
        "C8", "G7", "I7", "K3", "L3", "M3", "A15", "D15", "E14", "F13"};
    build_ecd_prefix(*search, board, false, black2, white2);
    check(vcf_proof(*search, board, BLACK) == std::optional<Point>{g8},
          "counter-four prefix proof must start at G8");
    play_token(*search, board, "G8", BLACK);
    play_token(*search, board, "H8", WHITE);
    play_token(*search, board, "G11", BLACK);
    play_token(*search, board, "G12", WHITE);
    check(vcf_proof(*search, board, BLACK) == std::optional<Point>{rc("H11")},
          "forced block continuation must find H11");
}

void fill_picture(Board& board, const char* black_list, const char* white_list) {
    board = empty_board();
    auto place_list = [&](const char* text, int player) {
        std::string input(text);
        std::size_t pos = 0;
        while (pos < input.size()) {
            const std::size_t end = input.find(' ', pos);
            const std::string token = input.substr(
                pos, end == std::string::npos ? std::string::npos : end - pos);
            if (!token.empty()) {
                const Point p = rc(token);
                board[p.first][p.second] = player;
            }
            if (end == std::string::npos) {
                break;
            }
            pos = end + 1;
        }
    };
    place_list(black_list, BLACK);
    place_list(white_list, WHITE);
}

void test_compound_defense_pictures() {
    {
        auto search = make_search();
        Board board = empty_board();
        fill_picture(board,
            "H8 J8 M8 I9 L9 M9 J10 K10 I11 N11 M12 L13 H14",
            "I8 K9 H10 L10 J11 K11 L11 M11 J12 K12 L12 I13 J15");
        search->rebuild_all(board);
        const Snapshot before = Snapshot::take(*search, board);
        const auto [reason, points] = tactical_candidates(*search, board, BLACK);
        check(reason == "opp-vcf", "two-four-three picture must hit opp-vcf");
        check(points.size() == 2, "two-four-three picture must have two common points");
        if (points.size() == 2) {
            check(points[0].first == rc("J13") && near(points[0].second, 100.0),
                  "first common defense must be J13 at 100");
            check(points[1].first == rc("J14") && near(points[1].second, 100.0),
                  "second common defense must be J14 at 100");
        }
        check(before.matches(*search, board), "compound picture must roll back");
    }
    {
        auto search = make_search();
        Board board = empty_board();
        fill_picture(board,
            "H8 J8 I9 L9 M9 J10 K10 I11 N11 M12 H14",
            "I8 K9 L10 K11 L11 M11 J12 K12 L12 I13 K13");
        search->rebuild_all(board);
        const auto [reason, points] = tactical_candidates(*search, board, BLACK);
        check(reason == "opp-vcf", "disjoint picture must preserve opp-vcf reason");
        check(points.empty(), "disjoint picture must return empty defense");
    }
    // 旋转与黑白互换保持两点集合。
    {
        auto search = make_search();
        Board source = empty_board();
        fill_picture(source,
            "H8 J8 M8 I9 L9 M9 J10 K10 I11 N11 M12 L13 H14",
            "I8 K9 H10 L10 J11 K11 L11 M11 J12 K12 L12 I13 J15");
        for (const bool swap : {false, true}) {
            Board rotated = empty_board();
            for (int r = 0; r < SIZE; ++r) {
                for (int c = 0; c < SIZE; ++c) {
                    int value = source[r][c];
                    if (swap && value != EMPTY) {
                        value = 3 - value;
                    }
                    rotated[c][SIZE - 1 - r] = value;
                }
            }
            search->rebuild_all(rotated);
            const int player = swap ? WHITE : BLACK;
            const auto [reason, points] =
                tactical_candidates(*search, rotated, player);
            check(reason == "opp-vcf", "rotated compound picture must stay opp-vcf");
            check(points.size() == 2, "rotated compound picture must keep two points");
            for (const std::string_view token : {"J13", "J14"}) {
                const Point src = rc(token);
                const Point expected{src.second, SIZE - 1 - src.first};
                const auto weight = weight_at(points, expected);
                check(weight.has_value() && near(*weight, 100.0),
                      "rotated compound point/weight mismatch");
            }
        }
    }
}

void test_defense_near_end_and_rollback() {
    const char* game_tokens[] = {
        "H8", "G8", "G7", "H7", "I6", "F9", "F6", "I9",
        "E5", "D4", "H6", "G6", "G9", "J9", "F5", "I10",
    };
    auto search = make_search();
    Board board = empty_board();
    search->rebuild_all(board);
    for (int i = 0; i < 16; ++i) {
        play_token(*search, board, game_tokens[i], (i % 2 == 0) ? BLACK : WHITE);
    }
    const Snapshot before = Snapshot::take(*search, board);
    const auto [reason, points] = tactical_candidates(*search, board, BLACK);
    check(reason == "opp-vcf", "near-end game must hit opp-vcf");
    const std::array<Point, 4> expected_points = {
        Point{7, 8}, Point{6, 8}, Point{10, 8}, Point{9, 10}};
    const std::array<double, 4> expected_weights = {100.0, 80.0, 80.0, 80.0};
    for (std::size_t i = 0; i < expected_points.size(); ++i) {
        const auto weight = weight_at(points, expected_points[i]);
        check(weight.has_value() && near(*weight, expected_weights[i]),
              "near-end defense point/weight mismatch");
    }
    for (const auto& [point, weight] : points) {
        (void)weight;
        check(point.first >= 0 && point.first < SIZE && point.second >= 0
                  && point.second < SIZE,
              "defense point must be inside board");
        check(board[point.first][point.second] == EMPTY,
              "defense point must be empty");
    }
    check(before.matches(*search, board), "near-end tactical candidates must roll back");

    // 活四、眠四、活三防守近端与边界。
    {
        auto s = make_search();
        Board b = empty_board();
        s->rebuild_all(b);
        play(*s, b, 7, 4, BLACK);
        play(*s, b, 7, 5, BLACK);
        play(*s, b, 7, 6, BLACK);
        const WeightedPoints live4 = defense_candidates(*s, b, 7, 7, true, BLACK);
        const auto c = weight_at(live4, Point{7, 7});
        const auto near_end = weight_at(live4, Point{7, 8});
        const auto far_end = weight_at(live4, Point{7, 3});
        check(c.has_value() && near(*c, 100.0), "live4 center defense must be 100");
        check(near_end.has_value() && near(*near_end, 80.0),
              "live4 near endpoint d=1 must be 80");
        check(far_end.has_value() && near(*far_end, 80.0),
              "live4 far endpoint must be 80");
        check(b[7][7] == EMPTY, "live4 defense probe must restore board");
    }
    {
        auto s = make_search();
        Board b = empty_board();
        s->rebuild_all(b);
        play(*s, b, 7, 3, WHITE);
        play(*s, b, 7, 4, BLACK);
        play(*s, b, 7, 5, BLACK);
        play(*s, b, 7, 6, BLACK);
        const WeightedPoints sleep4 = defense_candidates(*s, b, 7, 7, true, BLACK);
        check(weight_at(sleep4, Point{7, 8}).has_value(),
              "sleep4 near endpoint must be included");
        check(!weight_at(sleep4, Point{7, 3}).has_value(),
              "occupied endpoint must not be a defense candidate");
    }
    {
        auto s = make_search();
        Board b = empty_board();
        s->rebuild_all(b);
        play(*s, b, 7, 5, BLACK);
        play(*s, b, 7, 6, BLACK);
        const WeightedPoints live3 = defense_candidates(*s, b, 7, 7, true, BLACK);
        const auto left = weight_at(live3, Point{7, 4});
        const auto right = weight_at(live3, Point{7, 8});
        check(left.has_value() && near(*left, 80.0), "live3 far endpoint must be 80");
        check(right.has_value() && near(*right, 80.0), "live3 near endpoint must be 80");
    }

    // 双方候选与显式防守调用均不得改动棋盘/状态表；重复结果一致。
    const Snapshot before_all = Snapshot::take(*search, board);
    const auto first = tactical_candidates(*search, board, BLACK).second;
    (void)tactical_candidates(*search, board, WHITE);
    (void)defense_candidates(*search, board, 7, 8, true, WHITE);
    const auto second = tactical_candidates(*search, board, BLACK).second;
    check(before_all.matches(*search, board),
          "both-color tactical and defense probes must roll back");
    check(first.size() == second.size() && std::equal(
              first.begin(), first.end(), second.begin(),
              [](const auto& a, const auto& b) {
                  return a.first == b.first && near(a.second, b.second);
              }),
          "repeated tactical candidates must be deterministic");
}

void test_defense_fallback_and_helper() {
    auto search = make_search();
    Board board = empty_board();
    // 黑方 (5,5) 为双活三 (d33, 4 档)；黑方 (10,4..6) 使 (10,3) 为活四 (1 档)。
    for (const Point& stone : std::vector<Point>{
             {5, 3}, {5, 4}, {3, 5}, {4, 5},
             {10, 4}, {10, 5}, {10, 6}}) {
        play(*search, board, stone.first, stone.second, BLACK);
    }
    std::optional<Point> expected_vcf;
    std::optional<Point> expected_d33;
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] != EMPTY) continue;
            const int grade = search->sb()[r][c];
            if (!expected_vcf.has_value() && (grade == 1 || grade == 2 || grade == 3)) {
                expected_vcf = Point{r, c};
            }
            if (!expected_d33.has_value() && grade == 4) {
                expected_d33 = Point{r, c};
            }
        }
    }
    check(expected_vcf.has_value(), "fixture must contain an opponent grade 1/2/3 point");
    check(expected_d33.has_value(), "fixture must contain an opponent d33 point");
    const auto fallback = defense_fallback(*search, board, WHITE, "opp-vcf");
    check(expected_vcf.has_value() && fallback == expected_vcf,
          "opp-vcf fallback must pick opponent state grade 1/2/3");
    const auto fallback_other = defense_fallback(*search, board, WHITE, "opp-d33");
    check(expected_d33.has_value() && fallback_other == expected_d33,
          "opp-d33 fallback must pick opponent state grade 4");
    Board full{};
    for (auto& row : full) {
        row.fill(BLACK);
    }
    check(!defense_fallback(*search, full, WHITE, "opp-vcf").has_value(),
          "full board fallback must return nullopt");

    for (const int grade : {0, 1, 2, 3, 5, 6, 7, 8}) {
        check(is_four_grade(grade), "is_four_grade must include four-grade set");
    }
    for (const int grade : {4, 9, 12, 13, 16, 17}) {
        check(!is_four_grade(grade), "is_four_grade must exclude non-four grades");
    }
}

void test_forcing_unblock_start_is_kept_with_real_move() {
    const std::array<std::string_view, 14> moves = {
        "H8", "G8", "F8", "G7", "G9", "F10", "H10", "E7",
        "I7", "H9", "I9", "F7", "J6", "K5"};
    for (const bool swap : {false, true}) {
        auto search = make_search();
        Board board = empty_board();
        search->rebuild_all(board);
        for (std::size_t i = 0; i < moves.size(); ++i) {
            const Point p = rc(moves[i]);
            const int side = (i % 2 == 0) ? BLACK : WHITE;
            play(*search, board, p.first, p.second, swap ? 3 - side : side);
        }
        const Snapshot before = Snapshot::take(*search, board);
        const int player = swap ? WHITE : BLACK;
        // 截止时保留 I11，但不能继续求出 J12、I10，也不能把未决入口判成无解。
        {
            DeepSearch timed(*search);
            auto turn = timed.competition_turn(DeepSearch::monotonic_now(), 0.0);
            VcfPlan partial;
            const auto [reason, pending] = tactical_candidates(*search, board, player, false, &partial);
            const Point start = rc("I11");
            check(reason == "opp-vcf" && weight_at(pending, start).has_value(),
                  "expired K5 retains the unresolved I11 defense");
            check(partial && partial->moves.count(start) && !partial->moves.at(start),
                  "expired K5 must not extend I11 to J12");
            check(before.matches(*search, board), "expired K5 restores board and state");
        }
        VcfPlan plan;
        const auto [reason, points] = tactical_candidates(*search, board, player, false, &plan);
        check(reason == "opp-vcf", "K5 must be a defense position");
        const Point expected = rc("I11");
        auto follow = [&](Point move) {
            if (!plan || !plan->moves.count(move)) return false;
            plan = plan->moves.at(move);
            return true;
        };
        check(follow(expected) && plan && plan->moves.size() == 1 &&
              follow(rc("J12")) && follow(rc("I10")) && !plan,
              "I11-J12-I10 must end the forced prefix at I10");
        check(weight_at(points, expected).has_value(),
              "forcing unblock must preserve the real I11 starting move");
        check(before.matches(*search, board),
              "forcing unblock proof must restore board and state tables");
        DeepSearch deep(*search);
        deep.set_temperature(1.0);
        deep.rank_candidates(board, {{expected, 100.0}}, player);
        auto node = deep.tree_root;
        int depth = 0;
        for (auto move : {"I11", "J12", "I10", "I8"}) {
            const auto [r, c] = rc(move);
            const MoveKey key{r, c, depth % 2 ? 3 - player : player};
            if (!node || !node->children.count(key)) {
                check(false, "missing actual prefix node");
                break;
            }
            node = node->children.at(key);
            check(node->tactical_count == ++depth, "each actual move counts once");
            if (depth < 3) check(node->children.size() == 1, "prefix must be single-line");
        }
        const auto [dr, dc] = rc("D7");
        check(node && node->children.count({dr, dc, player}), "D7 missing after I8");
        check(before.matches(*search, board), "prefix search must roll back");
        const int defender = swap ? WHITE : BLACK;
        play_token(*search, board, "I11", defender);
        const auto [reply_reason, reply_points] =
            tactical_candidates(*search, board, 3 - defender);
        check(reply_reason == "opp-five" && weight_at(reply_points, rc("J12")).has_value(),
              "real I11 position must generate forced J12 response");
        play_token(*search, board, "J12", 3 - defender);
        const auto [continuation_reason, continuation_points] =
            tactical_candidates(*search, board, defender);
        check(continuation_reason == "opp-vcf"
                  && weight_at(continuation_points, rc("I10")).has_value(),
              "after J12 the real continuation must generate black I10");
        play_token(*search, board, "I10", defender);
        const auto [last_reason, last_points] =
            tactical_candidates(*search, board, 3 - defender);
        check(last_reason == "opp-five" && weight_at(last_points, rc("I8")).has_value(),
              "after I10 the real position must generate white I8 block");
        play_token(*search, board, "I8", 3 - defender);
        check(board[rc("I8").first][rc("I8").second] == 3 - defender,
              "I8 continuation is applied as an actual board move");
    }
}

} // namespace

int main() {
    test_d34_game_35_and_symmetry();
    test_d34_live4_and_no_counter();
    test_vcf_proof_and_root_proof();
    test_compound_defense_pictures();
    test_defense_near_end_and_rollback();
    test_defense_fallback_and_helper();
    test_forcing_unblock_start_is_kept_with_real_move();
    if (failures != 0) {
        std::cerr << failures << " tactical test(s) failed\n";
        return 1;
    }
    std::cout << "tactical tests passed\n";
    return 0;
}
