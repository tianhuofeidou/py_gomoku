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

    const auto [reason, points] = tactical_candidates(*search, board, WHITE, true);
    check(reason == "opp-vcf", "game 35 must yield opp-vcf after d34 downgrade");
    // E10 兼防不再排除共同防点和其他有效冲四入口。
    const std::array<Point, 2> expected{e10, rc("E6")};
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
        tactical_candidates(*rotated_search, rotated, BLACK, true);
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
                    tactical_candidates(*search, board, player, true);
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

void test_four_graph() {
    auto s = make_search();
    Board b{};
    const char* mine = "H8 J6 I9 K7 K9 K6 J11 M8 I5 H5 G8 E7 G10 K4 L5 L6";
    const char* theirs = "H9 I7 J10 J8 M9 K8 I6 J5 H4 E5 E8 F8 G11 K5 J3 L4";
    auto idx = [](const char* t) { auto [r,c] = rc(t); return r*SIZE+c; };
    for (int side : {BLACK, WHITE}) {
        fill_picture(b, side == BLACK ? mine : theirs, side == BLACK ? theirs : mine);
        s->rebuild_all(b);
        const auto original = s->four_bits(side);
        const auto proof = vcf_proof(*s,b,side);
        check(proof.has_value(), "long VCF has a proof");
        const auto first = s->derived_fours(side,idx("M6"),idx("N6"));
        check(first[idx("N7")] && first[idx("O8")] && !first[idx("L9")],
              "M6 creates both orders of N7/O8, not L9");
        for (auto token : {"M6","N6","N7","O8","M7","J7","A15"}) {
            for (int mover : {side,3-side}) {
                auto [r,c] = rc(token);
                auto guard = s->simulate(b,r,c,mover);
                auto cold = make_search();
                cold->rebuild_all(b);
                check(s->four_bits(side) == cold->four_bits(side) &&
                      s->four_bits(3-side) == cold->four_bits(3-side), "four index agrees with rebuild");
                FourChains a, z;
                const auto warm = collect_four_chains(*s,b,side,a);
                const auto fresh = collect_four_chains(*cold,b,side,z);
                check(warm == fresh && a.state == z.state && a.lengths == z.lengths,
                      "changed branch agrees with cold graph");
            }
            check(s->four_bits(side) == original && vcf_proof(*s,b,side) == proof,
                  "rollback restores long proof");
        }
        int turn = side;
        for (auto token : {"M6","N6","N7","O8","L9","K10"}) {
            play_token(*s,b,token,turn);
            turn = 3-turn;
        }
        const auto forks = s->derived_fours(side,idx("L7"),idx("L8"));
        check(forks[idx("J7")] && forks[idx("M7")], "L7 branches into J7 and M7");
    }
}

void test_vcf_exchange_states() {
    for (int side : {BLACK, WHITE}) {
        auto search = make_search();
        Board board{};
        FourChains chains;
        VcfPlan plan;
        // Three independent exchanges commute. Reusing a shared suffix must
        // preserve both possible starts on each row and restore the root.
        const char* attacks = "B2 C2 D2 B8 C8 D8 B14 C14 D14";
        const char* blocks = "A2 A8 A14";
        fill_picture(board, side == BLACK ? attacks : blocks, side == BLACK ? blocks : attacks);
        search->rebuild_all(board);
        const auto before_exchange = Snapshot::take(*search, board);
        const auto root_key = search->position_bits();
        check(!collect_four_chains(*search, board, side, chains) && chains.complete &&
              chains.lengths.size() == 6, "keep all independent starts");
        for (auto token : {"E2", "F2", "E8", "F8", "E14", "F14"})
            check(chains.lengths.count(rc(token)) && chains.lengths.at(rc(token)) == 3,
                  "each order must retain its full chain length");
        check(before_exchange.matches(*search, board) && root_key == search->position_bits(),
              "reusing a transposition must preserve the root");
        board = empty_board();
        for (int row : {0,3,6,9,12,14}) {
            for (int k=0; k<=3; ++k)
                board[row][k] = board[row][SIZE-1-k] = k ? side : 3-side;
        }
        search->rebuild_all(board);
        check(!collect_four_chains(*search,board,side,chains) && chains.complete &&
              chains.lengths.size() == 24, "twelve independent pairs preserve both starts");
        for (const auto& [point,length] : chains.lengths)
            check(length == 12, "each independent pair contributes exactly once");
        auto run = [&](const char* own, const char* opp, bool win = false) {
            fill_picture(board, side == BLACK ? own : opp, side == BLACK ? opp : own);
            search->rebuild_all(board);
            const auto before = Snapshot::take(*search, board);
            const auto key = search->position_bits();
            tactical_candidates(*search, board, side, true, &plan, &chains);
            check((win ? chains.state == VcfState::Win : chains.complete) && before.matches(*search, board) &&
                  key == search->position_bits(), "exchange must complete and roll back");
        };
        // 同组的 E8、F8 两种顺序只能兑现一个，不能把对方的堵点算成己方落子。
        run("B8 C8 D8", "A8 E9 E10 E11 F9 F10 F11 G3 H3 I3");
        check(!plan && chains.state != VcfState::Relief,
              "opposite orders of a single exchange cannot supply both targets");
        // 三条分离的白活三。E8 和 K8 各破一条，单走一组仍无共同防点。
        run("B8 C8 D8 L8 M8 N8", "A8 O8 E9 E10 E11 K9 K10 K11 G3 H3 I3");
        check(chains.state == VcfState::Relief, "two distinct groups improve defense");
        const auto defenses=tactical_reliefs(*search,side);
        for (auto start : {rc("E8"),rc("K8")})
            check(std::any_of(defenses.begin(),defenses.end(),[&](const auto& entry) {
                return entry.move==start && entry.prefix && entry.prefix->moves.contains(start);
            }),"both confirmed relief orders are retained");
        check(tactical_reliefs(*search,3-side).empty(), "relief is side-specific");
        {
            auto occupied = search->simulate(board,7,10,3-side);
            check(tactical_reliefs(*search,side).empty(),"changed target cannot borrow relief");
            VcfPlan changed;
            tactical_candidates(*search,board,side,true,&changed);
            check(!changed || !changed->moves.count(rc("K8")), "occupied root cannot be reused");
        }
        tactical_candidates(*search,board,side,true,&plan,&chains);
        for (auto sequence : {std::array{"E8","F8","K8"}, std::array{"K8","J8","E8"}}) {
            VcfPlan branch = plan;
            for (auto token : sequence) {
                if (!branch || !branch->moves.count(rc(token))) {
                    check(false,"two independent hits must compose in either order");
                    break;
                }
                branch = branch->moves.at(rc(token));
            }
            check(!branch, "combined plan ends at the second own move");
        }
        run("B8 C8 D8 F4 E4 A1 O15", "A8 F5 F6 F7 E5 E6 E7");
        check(chains.lengths.size() == 2 && chains.state == VcfState::Risk && !plan,
              "MAX(risk, risk) must be risk");
        // Both E8 and F9 are already fours. Neither order can prove relief.
        run("B8 C8 D8 F4 G8 H7 I6 A1", "A8 F5 F6 F7 E5 E6 E7 J5");
        check(!plan && chains.state == VcfState::Invalid &&
              chains.lengths.at(rc("E8")) == 2 && chains.lengths.at(rc("F9")) == 2,
              "independent exchanges count toward length but are separate relief groups");
        // This time E8 creates F9. It can answer F8 and force I12.
        run("B8 C8 D8 F4 G10 H11 A1 O15", "A8 F5 F6 F7 E9 E10 E11 D7");
        check(chains.state == VcfState::Relief && chains.lengths.at(rc("E8")) == 2 &&
              plan && plan->moves.count(rc("E8")), "allow newly created counter-four");
        for (auto token : {"E8", "F8", "F9"}) {
            if (!plan || !plan->moves.count(rc(token))) {
                check(false, "missing counter-four prefix");
                break;
            }
            plan = plan->moves.at(rc(token));
        }
        check(!plan, "ordinary search must supply I12");
        run("B8 C8 D8", "A8 E9 E10 E11 K10 L10 M10 J11 J12 J13");
        check(chains.state == VcfState::Relief && plan && plan->moves.count(rc("E8")),
              "two surviving lines now share J10");
        run("B8 C8 D8", "A8 K10 L10 M10 J11 J12 J13");
        check(chains.state == VcfState::Invalid && !plan,
              "unchanged common defense at J10 is not relief");
        run("B8 C8 D8", "A8 K10 L10 M10 J12 K12 L12");
        check(chains.state == VcfState::Invalid && !plan,
              "unchanged disjoint threats are invalid, not risk");
        // A separate winning VCF can use another initial four.
        run("H8 I11 J9 I9 K11 H11 H10 I10 G10 K6 J14 F10",
            "I8 J12 K10 K9 J10 J11 H9 K8 K7 J13 L9 E10", true);
        check(chains.state == VcfState::Win && plan && !plan->moves.empty(),
              "VCF win retains the earlier relief prefix");
        check(vcf_proof(*search, board, side).has_value(),
              "unrestricted VCF search can still prove the later win");
        DeepSearch deep(*search);
        deep.set_root_relief(DeepSearch::position_key(board), side, plan);
        const auto rows = deep.rank_candidates(board, {{rc("I12"), 100.0}}, side);
        check(!rows.empty() && rows.front().state == DeepSearch::STATE_WIN,
              "normal search must recover the I12 win");
        for (auto opp : {"A8 F7 F9 E9 E10 E11 J13 K13 L13",
                         "A8 A4 F9 E9 E10 E11 J13 K13 L13"}) {
            run("B8 C8 D8 A1 O15 A15 N1 K3 N10", opp);
            check(chains.state == VcfState::Relief && plan && plan->moves.count(rc("E8"))
                  && !plan->moves.at(rc("E8")), "new live three at F8 must not cancel E8 relief");
        }
    }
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
            FourChains unfinished;
            const auto [reason, pending] = tactical_candidates(*search, board, player, true,
                                                                &partial, &unfinished);
            check(!unfinished.complete && unfinished.state == VcfState::Incomplete &&
                  !forcing_fallback(*search, board, player, std::nullopt, unfinished),
                  "an interrupted proof cannot trigger the fallback");
            const Point start = rc("I11");
            check(reason == "opp-vcf" && weight_at(pending, start).has_value(),
                  "expired K5 retains the unresolved I11 defense");
            check(partial && partial->moves.count(start) && !partial->moves.at(start),
                  "expired K5 must not extend I11 to J12");
            check(before.matches(*search, board), "expired K5 restores board and state");
        }
        // 深推传入 plan 接收本局面的解杀前缀。
        {
            VcfPlan non_root_plan;
            const auto [nr_reason, nr_points] = tactical_candidates(*search, board, player, false, &non_root_plan);
            check(nr_reason == "opp-vcf" && non_root_plan &&
                  non_root_plan->moves.count(rc("I11")) && weight_at(nr_points, rc("I11")),
                  "internal defense restores the I11 relief route");
            check(before.matches(*search, board), "non-root call restores board and state");
        }
        VcfPlan plan;
        FourChains chains;
        const auto [reason, points] = tactical_candidates(*search, board, player, true, &plan, &chains);
        check(reason == "opp-vcf", "K5 must be a defense position");
        const Point expected = rc("I11");
        {
            const auto before = Snapshot::take(*search, board);
            VcfPlan indexed;
            const auto [cached_reason, cached_points] =
                tactical_candidates(*search, board, player, false, &indexed);
            check(cached_reason == "opp-vcf" && indexed &&
                  indexed->moves.count(expected) &&
                  indexed->moves.at(expected) &&
                  indexed->moves.at(expected)->moves.count(rc("J12")) &&
                  indexed->moves.at(expected)->moves.at(rc("J12")) &&
                  indexed->moves.at(expected)->moves.at(rc("J12"))->moves.count(rc("I10")),
                  "cached I10 target intersects this threat's legal block points");
            check(weight_at(cached_points, expected).has_value(),
                  "indexed B(F) root remains a defense candidate");
            check(before.matches(*search, board), "indexed query restores state");
        }
        check(chains.complete && chains.lengths.at(expected) == 3 &&
              chains.lengths.at(rc("J12")) == 1, "continue past I10 and still examine sibling J12");
        FourChains unrestricted;
        check(!collect_four_chains(*search, board, player, unrestricted) &&
              unrestricted.lengths.at(expected) == 3, "a third four exists beyond relief");
        check(forcing_fallback(*search, board, player, std::nullopt, chains) == expected,
              "prefer the longest chain");
        check(forcing_fallback(*search, board, player, expected, chains) == rc("J12"),
              "skip forbidden chain start");
        DeepSearch deep(*search);
        deep.set_root_relief(DeepSearch::position_key(board), player, plan);
        deep.set_temperature(1.0);
        deep.rank_candidates(board, points, player);
        auto node = deep.tree_root;
        int depth = 0;
        for (auto token : {"I11", "J12", "I10", "I8"}) {
            const auto [r, c] = rc(token);
            const MoveKey key{r, c, depth % 2 ? 3 - player : player};
            if (!node || !node->children.count(key)) {
                check(false, "missing real move in B(F) prefix");
                break;
            }
            node = node->children.at(key);
            check(node->tactical_count == ++depth, "each real move counts once");
            if (depth <= 2) check(node->selection_reason == "vcf-prefix", "follow saved prefix");
            if (depth == 3) check(node->selection_reason == "opp-five", "ordinary block after I10");
        }
        check(before.matches(*search, board), "ranking restores board and state");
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
        const int defender = swap ? WHITE : BLACK;
        play_token(*search, board, "I11", defender);
        const auto [reply_reason, reply_points] =
            tactical_candidates(*search, board, 3 - defender);
        check(reply_reason == "opp-five" && weight_at(reply_points, rc("J12")).has_value(),
              "real I11 position must generate forced J12 response");
        play_token(*search, board, "J12", 3 - defender);
        const auto [continuation_reason, continuation_points] =
            tactical_candidates(*search, board, defender, true);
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

void test_vct() {
    for (int side : {BLACK, WHITE}) {
        auto s = make_search();
        Board b = empty_board();
        b[7][6] = b[7][8] = side;
        s->rebuild_all(b);
        const auto saved = b;
        const auto key = s->position_bits();
        auto short_run = vct_search(*s,b,side,1,1000);
        check(short_run.state == VcfState::Incomplete && short_run.starts.empty(),
              "cutoff inside MIN cannot certify an attack");
        auto other_task = vct_search(*s,b,side,1,1000,rc("H8"));
        check(!other_task.resume_hits, "forbidden opening has its own frontier");
        auto single = vct_search(*s,b,side,4096,1000);
        check(single.resume_hits>0, "resume the original MAX after a different query");
        check(single.state == VcfState::Invalid && single.replies >= 2,
              "one open three has multiple defenses");
        const auto last = vct_search(*s,b,side,4096,1000,{},1,false);
        // 每轮 F8/H8/J8 三个起手，各自有 3/2/3 个堵点。堵后仍可免费续冲。
        check(last.state == VcfState::Invalid && last.starts.size()==3 &&
              last.paid_threes == 2*(3+3+2+3) && last.depth > 2,
              "last paid three still admits all paid defenses at zero budget");
        {
            auto stone = s->simulate(b,7,7,side);
            const auto free = vct_search(*s,b,side,4096,1000,{},0,false);
            check(free.state==VcfState::Win && free.paid_threes==0,
                  "zero temperature still permits a winning four");
        }
        check(b == saved && key == s->position_bits(), "VCT rollback after cutoff and completion");
        b[6][7] = b[8][7] = side;
        s->rebuild_all(b);
        auto fork = vct_search(*s,b,side,4096,1000);
        check(fork.state == VcfState::Win && fork.strategy && fork.strategy->moves.count(rc("H8")),
              "double three without counter wins");
        auto fours = vct_search(*s,b,side,4096,1000,{},3,true,4);
        check(fours.state==VcfState::Invalid && fours.starts.empty(),
              "level four cannot reuse a level-three win");
        b[1][0] = side;
        b[1][1] = b[1][2] = b[1][3] = 3-side;
        s->rebuild_all(b);
        auto counter = vct_search(*s,b,side,4096,1000);
        check(counter.bf_skipped > 0 && counter.state == VcfState::Win,
              "independent non-winning four cannot defend the double three");
        {
            auto far = s->simulate(b,14,14,side);
            const auto remote = vct_search(*s,b,side,4096,1000,{},3,false);
            check(remote.no_win_hits && remote.starts == counter.starts,
                  "remote move preserves the independent no-win proof");
        }
        {
            auto axis = s->simulate(b,2,4,3-side);
            auto support = s->simulate(b,3,4,3-side);
            const auto changed = vct_search(*s,b,side,4096,1000,{},3,false);
            check(changed.counter_wins && changed.starts.at(rc("H8")) == VcfState::Risk,
                  "new axis invalidates negative proof without a precomputed win");
            // F1/F3/F5 使唯一堵点 F2 兼冲四，反杀方必须在 F4 续冲。
            auto f1 = s->simulate(b,0,5,side);
            auto f3 = s->simulate(b,2,5,side);
            auto f5 = s->simulate(b,4,5,side);
            const auto refuted = vct_search(*s,b,side,4096,1000,{},3,false);
            check(refuted.starts.contains(rc("H8")) && refuted.starts.at(rc("H8")) == VcfState::Win,
                  "a counter-four on the forced block stops the cached E2 attack");
        }
        const auto undo = vct_search(*s,b,side,4096,1000,{},3,false);
        check(undo.no_win_hits && undo.starts == counter.starts, "restore no-win after rollback");
        const auto warm = vct_search(*s,b,side,4096,1000);
        check(warm.cache_hits && warm.starts == counter.starts && warm.state == counter.state,
              "complete VCT attack reused");
        check(vct_search(*s,b,side,4096,1000,{},0).starts.empty(),
              "zero budget cannot reuse a paid double three");
        // Give the counter a second axis. E2 now threatens a vertical open four.
        b[2][4] = b[3][4] = 3-side;
        s->rebuild_all(b);
        FourChains chains;
        check(collect_four_chains(*s,b,3-side,chains).has_value() &&
              chains.state == VcfState::Win, "precompute independent counter win");
        auto kill = vct_search(*s,b,side,4096,1000);
        check(kill.counter_wins && kill.proof_hits && kill.starts.contains(rc("H8")) &&
              kill.starts.at(rc("H8")) == VcfState::Risk,
              "independent winning VCF refutes H8 before BF filtering");
        auto fresh = make_search();
        fresh->rebuild_all(b);
        auto cold = vct_search(*fresh,b,side,4096,1000,{},3,false);
        check(kill.state == cold.state && kill.starts == cold.starts && !s->vcf_deadline,
              "new counter invalidates warm proof and restores deadline");
        {
            auto block = s->simulate(b,4,4,side);
            auto broken = vct_search(*s,b,side,4096,1000,{},3,false);
            check(!broken.counter_wins && broken.state == VcfState::Win,
                  "occupying E5 invalidates the cached E2 continuation");
        }
        auto restored = vct_search(*s,b,side,4096,1000,{},3,false);
        check(restored.proof_hits && restored.starts == kill.starts,
              "undo restores the independent proof");

        // H8 活三。堵左端仅可向右冲四，堵右端反之；H6 同时支撑纵向活三。
        {
            Board pos = empty_board();
            pos[7][6] = pos[7][8] = pos[5][7] = side;
            auto q = make_search();
            q->rebuild_all(pos);
            const auto before = pos;
            const int h8 = 7*SIZE+7, h7 = h8-SIZE;
            for (int sign : {-1,1}) {
                const int reply = h8+2*sign;
                auto fours = q->derived_fours(side,h8,reply);
                auto threes = q->derived_threes(side,h8,reply);
                check(fours.count()==2 && fours[h8-2*sign] && fours[h8-3*sign] &&
                      !fours[reply] && threes[h7], "each H8 defense has its own four and three successors");
                auto a = q->simulate(pos,7,7,side);
                auto d = q->simulate(pos,7,7+2*sign,3-side);
                check(q->derived_fours(side,h8,reply)==fours && q->derived_threes(side,h8,reply)==threes &&
                      (q->four_bits(side)&fours)==fours && q->vct_three_bits(side)[h7],
                      "precomputed successors agree with actual exchange");
            }
            const auto linked = vct_search(*q,pos,side,16384,2000);
            check(!linked.proof_incomplete && linked.three_to_four>0 && linked.three_to_three>0 &&
                  linked.exchange_hits>0, "both open-three links used and shared across phases");
            const auto raw = vct_search(*q,pos,side,16384,2000,{},VCT_PATH_BUDGET,false);
            check(raw.exchange_hits==0 && !raw.proof_incomplete && raw.starts==linked.starts &&
                  raw.state==linked.state, "branch cache agrees with uncached transitions");
            const auto four = vct_search(*q,pos,side,16384,2000,{},3,true,4);
            check(four.starts.empty() && !four.three_to_four && !four.three_to_three,
                  "level four ignores cached open-three branches");
            check(pos==before && q->position_bits()==Search::position_key(before), "VCT graph restores both colors");
        }

        // G5 跳三后，E2 冲四逼 F2，回到 E5 堵三兼双三。E5 原先已有斜向活三。
        {
            Board pos = empty_board();
            for (auto p : {"A2","D5","F5","O12","M15","O15"}) {
                auto [r,c] = rc(p);
                pos[r][c] = side;
            }
            for (auto p : {"B2","C2","D2","E4","D6","C7"}) {
                auto [r,c] = rc(p);
                pos[r][c] = 3-side;
            }
            auto q = make_search();
            q->rebuild_all(pos);
            const auto before = pos;
            const auto linked = vct_search(*q,pos,side,65536,2000);
            check(linked.bf_three_links>0 && linked.starts.contains(rc("G5")),
                  "counter four retained through its derived blocking three");
            check(pos==before && q->position_bits()==Search::position_key(before), "linked three rollback");
            // B5 封住 C5 的开放端，排除 E5 起手，只留 G5。最后一份温度后仍可反冲兼堵三。
            {
                auto wall = q->simulate(pos,4,1,3-side);
                auto probe = [&] { return vct_search(*q,pos,side,4096,2000,rc("E5"),1); };
                const auto one = probe();
                check(one.starts.size()==1 && one.starts.contains(rc("G5")) &&
                      one.starts.at(rc("G5"))==VcfState::Risk &&
                      one.bf_three_links>0 && !one.proof_incomplete, "G5 alone retains E2 at zero temperature");
                {
                    auto stop = q->simulate(pos,0,4,side);
                    const auto closed = probe();
                    check(closed.starts.contains(rc("G5")) && closed.bf_three_links==0 &&
                          !closed.proof_incomplete, "E1 invalidates the E2 to E5 link");
                }
                const auto restored = probe();
                check(restored.starts==one.starts && !restored.proof_incomplete,
                      "undo E1 restores the G5 result");
            }
            auto g5 = q->simulate(pos,4,6,side);
            const int e2=SIZE+4, f2=SIZE+5, e5=4*SIZE+4;
            check(q->derived_threes(3-side,e2,f2)[e5] &&
                  !q->derived_fours(3-side,e2,f2)[e5], "E5 is a three-only successor of E2");
            auto a = q->simulate(pos,1,4,3-side);
            auto d = q->simulate(pos,1,5,side);
            check(q->subclass(3-side,4,4)==4, "E5 becomes a double three after E2 F2");
            auto e = q->simulate(pos,4,4,3-side);
            check(q->fork_bits(side).none() && q->fork_bits(3-side).count()>=2,
                  "E5 defends G5 and takes the initiative");
        }

        // E8 must stop A4-D7. It also forces F8, after which the
        // continuation depends on the other axes, not on the first move.
        {
            Board pos{};
            auto q=make_search();
            for (auto move : {"A4","B5","C6","D7","A8"}) play_token(*q,pos,move,3-side);
            for (auto move : {"B8","C8","D8","E6","E7"}) play_token(*q,pos,move,side);
            const auto before=pos;
            const auto original=q->position_bits();
            const auto cut=vct_search(*q,pos,side,1,1000,{},3,true,4);
            check(cut.proof_incomplete && !cut.forced_line_hits,"incomplete edge has no proof");
            const auto fresh=vct_search(*q,pos,side,1,1000,{},2,true,3);
            check(fresh.proof_incomplete && !fresh.forced_line_hits,"partial line cannot leak across levels");
            auto proof=vcf_proof(*q,pos,side);
            check(proof==rc("E8"),"forced block E8 continues a four");
            const auto cached=vct_search(*q,pos,side,1,1000,{},0,true,4);
            check(cached.state==VcfState::Win && cached.forced_line_hits==1 &&
                  cached.strategy && cached.strategy->moves.contains(rc("E8")) &&
                  cached.strategy->moves.at(rc("E8")) &&
                  cached.strategy->moves.at(rc("E8"))->moves.contains(rc("F8")),
                  "index returns full forced reply at zero temperature");
            auto ban=vct_search(*q,pos,side,48,1000,rc("E8"),0,true,4);
            check(!ban.forced_line_hits && ban.state!=VcfState::Win,"root ban excludes stored E8");
            {
                auto p=q->simulate(pos,7,4,side);
                auto d=q->simulate(pos,7,5,3-side);
                auto suffix=vct_search(*q,pos,side,1,1000,{},0,true,4);
                check(suffix.forced_line_hits && suffix.state==VcfState::Win,"forced suffix indexed separately");
            }
            {
                auto blocked=q->simulate(pos,7,5,3-side);
                auto miss=vct_search(*q,pos,side,64,1000,{},0,true,4);
                check(!miss.forced_line_hits && miss.state!=VcfState::Win,"occupying F8 invalidates the route");
            }
            {
                auto original_line = tactical_proof(*q,side);
                auto quiet = q->simulate(pos,14,14,3-side);
                auto reused = tactical_proof(*q,side);
                check(reused && original_line && reused->strategy==original_line->strategy,
                      "quiet stone shares VCF suffix without another search");
                auto attack=q->simulate(pos,7,4,side);
                auto answer=q->simulate(pos,7,5,3-side);
                auto next=vct_search(*q,pos,side,1,1000,{},0,true,4);
                check(next.forced_line_hits && next.state==VcfState::Win,
                      "inherited VCF keeps its unique-block suffix");
            }
            {
                auto source=tactical_proof(*q,side);
                check(source && source->strategy->requirements &&
                      !source->strategy->requirements->choice &&
                      source->strategy->requirements->replies[7*SIZE+5],
                      "VCF records the forced F8 and no free reply");
                auto a=q->simulate(pos,1,1,3-side);
                auto b2=q->simulate(pos,1,2,3-side);
                auto c=q->simulate(pos,1,3,3-side);
                auto reused=tactical_proof(*q,side);
                check(source && reused && source->strategy==reused->strategy &&
                      q->four_bits(3-side)[1*SIZE+4],
                      "remote open three cannot interrupt continuous fours");
                auto d=q->simulate(pos,1,4,3-side);
                check(!tactical_proof(*q,side),"remote immediate five prevents forced reuse");
            }
            {
                auto a=q->simulate(pos,4,5,3-side);
                auto b2=q->simulate(pos,5,5,3-side);
                check(bool(tactical_proof(*q,side)), "F5 F6 do not yet turn F8 into a counter");
                auto c=q->simulate(pos,6,5,3-side);
                check(!tactical_proof(*q,side), "F5 F6 F7 turn the forced F8 into a counter");
                auto attack=q->simulate(pos,7,4,side);
                auto block=q->simulate(pos,7,5,3-side);
                check(q->tactical_bits(3-side,Search::Tactical::Five).count()>=2 &&
                      !tactical_proof(*q,side), "two counter exits forbid the old suffix");
            }
            {
                auto source=tactical_proof(*q,side);
                if (source) {
                    auto end=source->strategy->moves.begin()->second;
                    auto last=end->moves.begin()->second;
                    auto center=last->moves.begin()->first;
                    auto exits=last->footprint;
                    exits.reset(center.first*SIZE+center.second);
                    check(exits.count()>=2,"terminal VCF reserves both exits");
                    for (auto [r,c] : Search::bitmap_points(pos,exits)) {
                        auto blocked=q->simulate(pos,r,c,3-side);
                        check(!tactical_proof(*q,side),"taking a terminal exit invalidates the plan");
                    }
                }
            }
            check(before==pos && original==q->position_bits(),"forced route replay rolls back");
            auto again=vct_search(*q,pos,side,2,1000,{},3);
            check(again.state==VcfState::Win && again.forced_line_hits,"undo and cross-level reuse");
            auto other=make_search();
            other->rebuild_all(pos);
            const auto cold=vct_search(*other,pos,side,128,1000,{},0,true,4);
            auto cross=vct_search(*other,pos,side,2,1000,{},3);
            check(cold.state==VcfState::Win && cross.forced_line_hits &&
                  cross.state==VcfState::Win && vcf_proof(*other,pos,side)==rc("E8"),
                  "return from unified search publishes a forced chain");

            pos={};
            auto mixed=make_search();
            for (auto move : {"A4","B5","C6","D7","A8"}) play_token(*mixed,pos,move,3-side);
            for (auto move : {"B8","C8","D8","E10","F9","G9"}) play_token(*mixed,pos,move,side);
            const auto tree=vct_search(*mixed,pos,side,8192,2000);
            const auto only=vct_search(*mixed,pos,side,8192,2000,{},3,true,4);
            check(tree.state==VcfState::Win && tree.starts.contains(rc("E8")) &&
                  only.state!=VcfState::Win && !vcf_proof(*mixed,pos,side),
                  "E8 F8 switches to threes without marking the parent as pure");
        }

        // A8 must answer the vertical threat and forces E4 diagonally.
        // The two same-axis double fours at C8 are then a quiet continuation.
        {
            Board pos{};
            auto q=make_search();
            for (auto move : {"A4","A5","A6","A7","C5"}) play_token(*q,pos,move,3-side);
            for (auto move : {"A3","B7","C6","D5","D8","G8","C9","C12"})
                play_token(*q,pos,move,side);
            const auto v=vct_search(*q,pos,side,8192,2000,{},1);
            auto plan=v.strategy;
            for (auto move : {"A8","E4","C8"}) {
                if (!plan || !plan->moves.contains(rc(move))) {
                    check(false,"forced A8 E4 keeps the quiet C8 P44 continuation");
                    break;
                }
                plan=plan->moves.at(rc(move));
            }
            const auto four=vct_search(*q,pos,side,8192,2000,{},1,true,4);
            check(v.state==VcfState::Win && four.state!=VcfState::Win &&
                  !vcf_proof(*q,pos,side),"P44 continuation must not certify a pure four chain");
        }

        // Two same-axis double fours, each with a different target and exits.
        {
            Board pos{};
            auto q=make_search();
            for (auto move : {"A8","D8","G8","C6","C9","C12"})
                play_token(*q,pos,move,side);
            play_token(*q,pos,"C5",3-side); // close the vertical jump three, outside C6-C12
            const auto idx=[](const char* token) {
                auto [r,c]=rc(token);
                return r*SIZE+c;
            };
            const int p=idx("C8");
            check(!q->four_bits(side)[p] && !q->vct_three_bits(side)[p] &&
                  q->promotions(side).p44[p], "C8 is a pure P44 setup");
            const auto before=pos;
            const auto v=vct_search(*q,pos,side,4096,2000,{},1);
            check(v.state==VcfState::Win && v.starts.contains(rc("C8")) &&
                  v.starts.at(rc("C8"))==VcfState::Win,"P44 can start a win at temperature one");
            const auto cold=vct_search(*q,pos,side,4096,2000,{},0);
            const auto pure=vct_search(*q,pos,side,4096,2000,{},3,true,4);
            check(!cold.starts.contains(rc("C8")) && !pure.starts.contains(rc("C8")),
                  "P44 cannot bypass temperature or the VCF threshold");
            {
                auto setup=q->simulate(pos,7,2,side);
                check(q->fork_bits(side)[idx("E8")] && q->fork_bits(side)[idx("C10")] &&
                      (q->fork_blocks(side,idx("E8")) & q->fork_blocks(side,idx("C10"))).none(),
                      "P44 creates disjoint defense sets");
                const auto defense=vct_search(*q,pos,3-side,4096,2000);
                check(defense.state==VcfState::Risk,"mirror sees both P44 threats");
            }
            check(before==pos && q->promotions(side,true).p44[p],"P44 restored after undo");
            // A forced block passes the initiative to a quiet P44 attack.
            play_token(*q,pos,"G2",3-side);
            for (auto move : {"H2","I2","J2","K2"}) play_token(*q,pos,move,side);
            const auto response=vct_search(*q,pos,3-side,4096,2000);
            check(response.state==VcfState::Risk && response.starts.contains(rc("L2")) &&
                  response.starts.at(rc("L2"))==VcfState::Risk,
                  "P44 win after forced L2 refutes the defender");
            const auto vcf=vct_search(*q,pos,3-side,4096,2000,{},3,true,4);
            check(vcf.state!=VcfState::Win,"defender has no four-only win");
        }
        // 1519, after the immediate L9 counter. K10 creates a second exit at I10.
        {
            Board pos{};
            auto q=make_search();
            int mover=side;
            for (auto token : {"H8","I9","J10","J8","H10","H9","G9","G10","I8","F8","F9",
                               "F10","I11","K9","J12","K13","I12","J13","J11","L11","I13","I14",
                               "K12","L9","J9","H12","H11","K11","G12","K8"}) {
                if (std::string_view(token)=="G12") {
                    Search::Bits attacks, blocks;
                    attacks.set(11*SIZE+6);
                    blocks.set(9*SIZE+10);
                    check(q->can_support_p44(side,attacks,blocks) &&
                          !q->can_support_p44(side,{},blocks),
                          "G12 can supply the other axis of a K10 setup at I10");
                }
                play_token(*q,pos,token,mover);
                mover=3-mover;
            }
            const auto promo=q->promotions(side);
            check(promo.p44[9*SIZE+10] && promo.p43[9*SIZE+4] && promo.p33[9*SIZE+4] &&
                  promo.p44==q->promotions(side,true).p44,"1519: K10 P44 and E10 P43/P33");
            check(q->subclass(side,9,8)==6,"1519: I10 initially has one four");
            auto setup=q->simulate(pos,9,10,side);
            Search::Bits blocks;
            for (auto token : {"F13","I10","L10"}) {
                const auto [r,c]=rc(token);
                blocks.set(r*SIZE+c);
            }
            check(q->subclass(side,9,8)==2 && q->fork_blocks(side,9*SIZE+8)==blocks,
                  "1519: K10 makes I10 a double four with both exits covered");
        }
        // 1536 belongs to the same game as 1519. The winning root is a pure P44.
        {
            Board pos{};
            auto q=make_search();
            int mover=3-side;
            for (auto token : {"H8","I9","J10","J8","H10","H9","G9","G10","I8","F8","F9",
                               "F10","I11","K9","J12","K13","I12","J13","J11","L11","I13","I14",
                               "K12","H12","L9","K10","M11","M14","K11","L10","M10","M12",
                               "J9","K8","K7","H7","I7","J6","H13"}) {
                play_token(*q,pos,token,mover);
                mover=3-mover;
            }
            const int p=12*SIZE+11;
            check(!q->four_bits(side)[p] && !q->vct_three_bits(side)[p] &&
                  q->promotions(side,true).p44[p],"1536: L13 only enters via P44");
            auto win=vct_search(*q,pos,side,4096,2000);
            check(win.state==VcfState::Win && win.starts.contains(rc("L13")) &&
                  win.starts.at(rc("L13"))==VcfState::Win,"1536: L13 wins within default node limit");
            const auto plain=vct_search(*q,pos,side,50000,5000,{},3,false);
            check(plain.state==win.state && plain.starts==win.starts,"1536: P44 with and without branch reuse");
        }

        // 1519：K12 后白可立刻 L9，也可先堵 H12，在黑 L10 后用独立反冲占 L9。
        // 此时 L9 不命中 L10 的直接防点，须由后续胜证触发镜像补查。
        {
            Board pos = empty_board();
            int mover = side;
            for (auto token : {"H8","I9","J10","J8","H10","H9","G9","G10","I8","F8","F9",
                               "F10","I11","K9","J12","K13","I12","J13","J11","L11","I13","I14"}) {
                auto [r,c] = rc(token);
                pos[r][c] = mover;
                mover = 3-mover;
            }
            const auto before = pos;
            auto run = make_search();
            run->rebuild_all(pos);
            // Keep the historical 3-point mirror result and independently
            // exercise the default deeper pass with the same node ceiling.
            auto deep=make_search();
            deep->rebuild_all(pos);
            const auto wider=vct_search(*deep,pos,side,100000,10000);
            check(wider.nodes<=100000 && wider.mirror_refutations>0 &&
                  !tactical_proof(*deep,side) && pos==before &&
                  (wider.proof_incomplete ? wider.state==VcfState::Incomplete :
                   wider.state==VcfState::Relief && wider.starts.at(rc("K12"))==VcfState::Relief),
                  "1519: default search preserves the counter and never certifies a partial result");
            const auto full = vct_search(*run,pos,side,100000,10000,{},3);
            check(!full.proof_incomplete && full.state==VcfState::Relief &&
                  full.starts.at(rc("K12"))==VcfState::Relief && full.mirror_refutations>0,
                  "1519: independent counters refute provisional wins for either color");
            auto has_line = [](VcfPlan plan) {
                for (auto token : {"K12","H12","L12","M12","L10","L9"}) {
                    if (!plan || !plan->moves.contains(rc(token))) return false;
                    plan = plan->moves.at(rc(token));
                }
                return true;
            };
            check(has_line(full.strategy), "1519: delayed L9 in verified reply tree");
            auto warm = vct_search(*run,pos,side,100000,10000,{},3);
            check(warm.cache_hits && warm.starts==full.starts && has_line(warm.strategy),
                  "1519: cached attack retains mirrored replies");
            auto sliced = make_search();
            sliced->rebuild_all(pos);
            VctResult part;
            int checked = 0, resumed = 0;
            for (int i=0;i<256;++i) {
                part = vct_search(*sliced,pos,side,257,10000,{},3);
                checked += part.mirror_checks;
                resumed += part.resume_hits;
                check(pos==before && sliced->position_bits()==Search::position_key(before),
                      "1519: interrupted checks restore both boards");
                if (!part.proof_incomplete) break;
            }
            check(checked && resumed && !part.proof_incomplete && part.starts==full.starts &&
                  part.state==full.state && has_line(part.strategy), "1519: sliced proof agrees");
        }

        // 1948：H9 普通堵四后换对方求胜。F8 攻势可被 I5 反冲打断。
        {
            Board pos = empty_board();
            int mover = side;
            for (auto token : {"H8","G8","I10","I9","F9","F10","G11","H11","F7","F5","I7","H7",
                               "E8","G6","E4","E7","G5","H6","E6","J6","I6","J9","I8","K9","L9","G9"}) {
                auto [r,c] = rc(token);
                pos[r][c] = mover;
                mover = 3-mover;
            }
            auto q = make_search();
            q->rebuild_all(pos);
            auto deep=make_search();
            deep->rebuild_all(pos);
            const auto wider=vct_search(*deep,pos,side,32768,10000);
            check(wider.nodes<=32768 && wider.mirror_refutations>0 &&
                  !tactical_proof(*deep,side) && deep->position_bits()==Search::position_key(pos) &&
                  (wider.proof_incomplete ? wider.state==VcfState::Incomplete :
                   wider.state==VcfState::Invalid && wider.starts.at(rc("H9"))==VcfState::Invalid),
                  "1948: default budget checks counters without publishing a partial proof");
            const auto response = vct_search(*q,pos,side,32768,10000,{},3);
            check(!response.proof_incomplete && response.mirror_refutations>0 &&
                  response.starts.at(rc("H9"))==VcfState::Invalid && response.state==VcfState::Invalid,
                  "1948: apply the same counter checks when the initiative switches");
        }

        // 历史局面 266。H2 后防方有多种应手，全部应手都要有解。
        b = empty_board();
        int turn = side;
        for (auto token : {"H8","I9","H9","G8","I6","J6","K7","J7","J5","K5",
                           "G5","I5","F8","H10","G11","F10","G10","F11","E10","K3",
                           "L4","L3","J4","K2","K4","M4","N5","H4","I3","N3","M3",
                           "G3","F2","E3","E5","F5","J9","F3","D3","H3","I2","H5"}) {
            auto [r,c] = rc(token);
            b[r][c] = turn;
            turn = 3-turn;
        }
        s->rebuild_all(b);
        const auto original = b;
        auto relief = vct_search(*s,b,side,4096,1000);
        check(relief.initial_starts.at(rc("H2")) == VcfState::Relief && relief.relief_prefix &&
              relief.relief_prefix->moves.contains(rc("H2")) &&
              relief.relief_prefix->moves.at(rc("H2")) &&
              relief.relief_prefix->moves.at(rc("H2"))->moves.size() >= 2,
              "VCT relief preserves multiple replies to H2");
        auto stored=tactical_reliefs(*s,side);
        check(std::any_of(stored.begin(),stored.end(),[](const auto& line) {
            return line.move==rc("H2") && line.level==3 && line.prefix &&
                   line.prefix->moves.at(line.move) && line.prefix->moves.at(line.move)->moves.size()>=2;
        }),"multi-reply VCT relief retained independently of the final result");
        check(b == original, "historical VCT board restored");

        // Historical position 456 exercises both cutoffs and a transposed bound.
        b = empty_board();
        turn = 3-side;
        for (auto token : {"H8","I8","G7","F6","H7","H6","G5"}) {
            auto [r,c] = rc(token);
            b[r][c] = turn;
            turn = 3-turn;
        }
        s->rebuild_all(b);
        const std::map<Point,VcfState> expected{
            {rc("E6"),VcfState::Risk}, {rc("G6"),VcfState::Invalid}, {rc("I6"),VcfState::Risk}};
        auto pruned = vct_search(*s,b,side,4096,2000,{},3);
        check(pruned.initial_starts == expected && pruned.derived_threes>0 &&
              pruned.alpha_cuts && pruned.beta_cuts && pruned.bound_hits,
              "VCT bounds preserve exact results for each root move");
        auto unshared = vct_search(*s,b,side,4096,2000,{},3,false);
        check(unshared.initial_starts == expected && unshared.state == pruned.state &&
              unshared.proof_incomplete == (unshared.state==VcfState::Incomplete),
              "VCT window bounds agree with unshared search");
        auto slices = make_search();
        slices->rebuild_all(b);
        const auto before = b;
        VctResult part;
        int resumes = 0;
        for (int i=0;i<4096;++i) {
            part = vct_search(*slices,b,side,1,2000,{},3);
            resumes += part.resume_hits;
            check(b==before && slices->position_bits()==s->position_bits(),
                  "suspended query restores the caller's board");
            if (!part.proof_incomplete) break;
        }
        check(resumes>1 && !part.proof_incomplete && part.state==pruned.state &&
              part.starts==pruned.starts && part.initial_starts==pruned.initial_starts,
              "single-node slices resume both players and both phases");
    }
}

void test_common_reply_graph() {
    for (int side : {BLACK,WHITE}) {
        auto s=make_search();
        Board b{};
        for (int i : {173,145,128,126,114,99,96,82,66}) b[i/15][i%15]=side;
        for (int i : {157,143,141,115,112,98,97,95,94}) b[i/15][i%15]=3-side;
        s->rebuild_all(b);
        vct_search(*s,b,side,4096,1000);
        auto root=tactical_proof(*s,side);
        check(root && root->move==rc("G8") && root->remaining==9,"G8 proof before L4");
        {
            auto g8=s->simulate(b,7,6,side);
            auto first=tactical_proof(*s,3-side);
            auto g6=s->simulate(b,5,6,3-side);
            auto second=tactical_proof(*s,side);
            auto j9=s->simulate(b,8,9,side);
            auto third=tactical_proof(*s,3-side);
            auto h9=s->simulate(b,8,7,3-side);
            auto counter=tactical_proof(*s,side);
            check(counter && counter->remaining==8,"H9 counter-four spends no path budget");
            check(first && second && third && first->remaining==9 &&
                  second->remaining==9 && third->remaining==8,
                  "G8 G6 are free and J9 spends one path point");
        }
        // An interrupted repair must not enumerate its retained edges
        // again on every slice. Use a separate graph so the parent and
        // the multi-parent cases below remain untouched.
        {
            auto split=make_search();
            split->rebuild_all(b);
            vct_search(*split,b,side,4096,1000);
            int kept=0;
            for (int step=0;step<4;++step) {
                auto guard=split->simulate(b,1,6,side);
                auto w=refresh_tactical_proofs(*split,b,side,1,1000);
                check(w.nodes<=1,"AND/OR update respects a one-node slice");
                kept+=w.reused;
            }
            auto guard=split->simulate(b,1,6,side);
            auto rest=refresh_tactical_proofs(*split,b,side,64,1000);
            auto win=tactical_proof(*split,side);
            check(kept+rest.reused>0 && win && win->move==rc("G8"),
                  "a retained reply and a repaired reply close the same AND node");
            check(!refresh_tactical_proofs(*split,b,side).nodes,
                  "a closed gate needs no traversal");
        }
        // Swapped J3/H5 counters converge after G8 G6 J9. Neither a
        // suspended graph nor a partially verified AND is a certificate.
        for (auto point : {rc("J3"),rc("H5")}) {
            for (int step=0;step<3;++step) {
                auto guard=s->simulate(b,point.first,point.second,3-side);
                auto part=refresh_tactical_proofs(*s,b,side,16,1000);
                check(part.nodes>0 && part.nodes<=16 && !part.repaired &&
                      !tactical_proof(*s,side),"incomplete counter stays local and within budget");
            }
            auto parent=tactical_proof(*s,side);
            check(parent && root && parent->strategy==root->strategy && !s->vcf_deadline,
                  "continuation restores parent proof and deadline");
        }
        // An invalidated certificate is not a proof of loss. Re-entering
        // the same branch must not repeat a completed failed repair.
        for (int pass=0;pass<2;++pass) {
            auto g=s->simulate(b,3,4,3-side);
            auto work=refresh_tactical_proofs(*s,b,side,64,1000);
            check(!tactical_proof(*s,side) && (pass ? !work.nodes : work.nodes>0 && work.nodes<64),
                  "E4 rejects only this certificate and remembers the rejection");
        }
        for (auto order:{Search::ProofOrder::DepthFirst,Search::ProofOrder::PNS,Search::ProofOrder::WPNS}) {
            auto sliced=make_search();
            sliced->proof_order=order;
            sliced->rebuild_all(b);
            vct_search(*sliced,b,side,4096,1000);
            int steps=0;
            for (;steps<64;++steps) {
                auto g=sliced->simulate(b,3,11,3-side);
                auto work=refresh_tactical_proofs(*sliced,b,side,1,1000);
                check(work.nodes<=1,"repair slice respects the requested limit");
                auto hit=tactical_proof(*sliced,side);
                if (hit && hit->winner==side && hit->move==rc("G8")) break;
            }
            check(steps>0 && steps<64 && sliced->position_bits()==s->position_bits(),
                  "L4 repair continues across one-node slices and rollback");
        }
        for (int i=0;i<2;++i) {
            auto g=s->simulate(b,3,11,3-side);
            auto work=refresh_tactical_proofs(*s,b,side,64,1000);
            auto hit=tactical_proof(*s,side);
            check(hit && hit->winner==side && hit->move==rc("G8") &&
                  (!i || work.nodes==0),"repair G8 after L4 and reuse its proof");
        }
    }
    // E2 blocks a four and makes a three. E1/E5/E6 all leave the same
    // K10 L10 K7 forced continuation. No P43/P33 is needed for sharing.
    for (int side : {BLACK,WHITE}) {
        auto s=make_search();
        Board b{};
        for (auto m : {"A2","B2","C2","D2","G10"}) play_token(*s,b,m,3-side);
        for (auto m : {"E3","E4","H10","I10","J10","K8","K9"}) play_token(*s,b,m,side);
        const auto initial=b;
        const auto key=s->position_bits();
        const auto raw=vct_search(*s,b,side,4096,1000,{},3,false);
        const auto result=vct_search(*s,b,side,4096,1000);
        check(raw.state==VcfState::Win && result.state==raw.state &&
              result.starts==raw.starts && result.shared_replies==2 &&
              result.replies<raw.replies && !result.setup43 && !result.setup33,
              "an ordinary three uses the same reply sharing as free setups");
        auto win=tactical_proof(*s,side);
        check(win && win->move==rc("E2") && !vcf_proof(*s,b,side),
              "forced block leading to a three is not a pure VCF");
        if (!win || win->move!=rc("E2")) continue;
        auto replies=win->strategy->moves.at(rc("E2"));
        check(replies && !replies->free_replies && replies->moves.size()==3,
              "all direct blocks survive grouping");
        if (!replies) continue;
        {
            auto e2=s->simulate(b,1,4,side);
            for (auto m : {"E1","E5","E6"}) {
                const auto point=rc(m);
                auto reply=s->simulate(b,point.first,point.second,3-side);
                auto suffix=tactical_proof(*s,side);
                check(replies->moves.contains(point) && suffix && suffix->move==rc("K10"),
                      "real block selects a verified forced suffix");
            }
        }
        check(b==initial && s->position_bits()==key,"shared ordinary replies roll back");
        auto sliced=make_search();
        sliced->rebuild_all(b);
        VctResult part;
        int resumes=0;
        for (int i=0;i<64;++i) {
            part=vct_search(*sliced,b,side,1,1000);
            resumes+=part.resume_hits;
            if (!part.proof_incomplete) break;
        }
        check(resumes && !part.proof_incomplete && part.state==raw.state &&
              part.starts==raw.starts && b==initial && sliced->position_bits()==key,
              "mixed forced and intersection edges resume without sharing budget");
    }
}

void test_numbered_dispatch() {
    // A winning start whose first DFS continuation used to spend 300k nodes.
    for (int side : {BLACK,WHITE}) {
        Board b{};
        for (auto m : {"E6","G6","I7","H8","J8","H10","I10","J10","E11"}) {
            const auto [r,c]=rc(m);
            b[r][c]=side;
        }
        for (auto m : {"F6","H6","M7","F8","K8","I9","K9","G10","I11"}) {
            const auto [r,c]=rc(m);
            b[r][c]=3-side;
        }
        const auto before=b;
        for (auto order : {Search::ProofOrder::WPNS,Search::ProofOrder::PNS}) {
            auto s=make_search();
            s->rebuild_all(b);
            s->proof_order=order;
            auto start=vct_search(*s,b,side,257,2000);
            check(start.proof_incomplete && start.numbered_nodes && start.nodes<=257,
                  "ordinary VCT hands suspended DFS to proof numbers");
            auto win=vct_search(*s,b,side,4096,2000);
            check(win.state==VcfState::Win && win.numbered_nodes && win.resume_hits &&
                  win.nodes<=4096 && b==before && s->position_bits()==Search::position_key(b),
                  "ordinary VCT resumes a numbered root and rolls back");
            const auto proof=tactical_proof(*s,side);
            check(proof && proof->winner==side && proof->move && win.starts.contains(*proof->move) &&
                  win.strategy==proof->strategy,
                  "numbered win is certified for the main tree");
            if (proof && proof->move) {
                auto other=vct_search(*s,b,side,4096,2000,proof->move);
                check(!other.starts.contains(*proof->move),"numbered root honors excluded move");
            }
        }
        auto s=make_search();
        s->rebuild_all(b);
        s->proof_order=Search::ProofOrder::DepthFirst;
        check(!vct_search(*s,b,side,512,2000).numbered_nodes,"DFS control bypasses numbered search");
    }
}

void test_repair_setup() {
    for (int side : {BLACK,WHITE}) {
        auto s=make_search();
        s->proof_order=Search::ProofOrder::WPNS;
        Board b{};
        for (int i : {173,145,128,126,114,99,96,82,66}) b[i/SIZE][i%SIZE]=side;
        for (int i : {157,143,141,115,112,98,97,95,94}) b[i/SIZE][i%SIZE]=3-side;
        s->rebuild_all(b);
        const auto before=b;
        const auto key=s->position_bits();
        vct_search(*s,b,side,4096,1000);
        check(bool(tactical_proof(*s,side)), "G8 proof before K9");
        RepairStats seen;
        for (int n=0;n<24;++n) {
            auto guard=s->simulate(b,8,10,3-side);
            auto work=refresh_tactical_proofs(*s,b,side,64,1000);
            check(work.nodes<=64,"K9 repair respects slice");
            seen.setup_moves |= work.setup_moves;
            if (tactical_proof(*s,side)) break;
        }
        check(seen.setup_moves[172],"K9 repair explores H12");
        // Isolate this continuation from the order in which WPNS visits siblings.
        {
            auto k9=s->simulate(b,8,10,3-side);
            auto g8=s->simulate(b,7,6,side);
            auto g6=s->simulate(b,5,6,3-side);
            auto j9=s->simulate(b,8,9,side);
            auto j10=s->simulate(b,9,9,3-side);
            auto h10=s->simulate(b,9,7,side);
            auto k7=s->simulate(b,6,10,3-side);
            Search::SetupSnapshot start(*s,side,true,nullptr);
            auto h12=s->simulate(b,11,7,side);
            auto targets=start.targets(*s,side,2,4);
            auto k5=s->simulate(b,4,10,3-side);
            targets &= s->immediate_attacks(side);
            Search::SetupSnapshot block(*s,side,false,&targets);
            auto k6=s->simulate(b,5,10,side);
            auto kept=block.targets(*s,side,2,3);
            check(kept[170] && kept[174],"F12 and J12 survive K5 K6");
            check(!block.targets(*s,side,3,3)[174],"level 3 excludes J12 double three");
        }
        check(b==before && s->position_bits()==key,"K9 repair restores root");
    }
}

void test_setup_graph() {
    for (int side : {BLACK,WHITE}) {
        for (bool p43 : {true,false}) {
            auto s=make_search();
            Board b{};
            for (int i : {65,66,79,94,97}) b[i/SIZE][i%SIZE]=side;
            if (p43) {
                b[4][4]=side;
                b[3][4]=b[4][3]=3-side;
            }
            s->rebuild_all(b);
            const auto before=b;
            {
                auto guard=s->simulate(b,7,6,side);
                const auto key=s->position_bits();
                const auto all=s->attack_set(side,true);
                const auto& p=all.upgrades;
                check((all.forcing() & (all.quiet43() | all.quiet33())).none() &&
                      (all.quiet43() & all.quiet33()).none() &&
                      all.all()==(all.forcing() | all.quiet43() | all.quiet33()) &&
                      all.forcing()==s->attack_set(side,false).all(),
                      "overlapping grades partition into disjoint attack sets");
                check(!p.p44[112] && p.p43[112]==p43 && (p43 || p.p33[112]) &&
                      !s->four_bits(side)[112] && !s->vct_three_bits(side)[112],
                      "H8 is a quiet setup at the expected level");
                // Make interruption deterministic even when 128 nodes
                // now suffice for the entire shared reply group.
                auto first=discover_tactical_proofs(*s,b,1,1000);
                check(first.incomplete && !tactical_proof(*s,side),
                      "single-node slice cannot certify a free-response setup");
                int resumed=0, shared=0;
                VcfPlan plan;
                for (int n=0;n<100 && !plan;++n) {
                    auto part=discover_tactical_proofs(*s,b,128,1000);
                    resumed+=part.resumed;
                    shared+=part.shared_replies;
                    for (auto& proof : tactical_wins(*s,side))
                        if (proof.move==rc("H8")) plan=proof.strategy->moves.at(rc("H8"));
                    if (!n) check(!plan,"partial free replies never certify H8");
                    check(s->position_bits()==key,"sliced setup restores exact position");
                }
                check(resumed && plan && plan->free_replies &&
                      plan->moves.size()==(p43 ? 215u : 218u),
                      "every legal reply to P43/P33 has a certified continuation");
                check(shared>0,"discovery used independently checked reply groups");
                std::map<const VcfLine*,int> counts;
                if (plan) for (int i=0;i<SIZE*SIZE;++i) {
                    if (i==112 || b[i/SIZE][i%SIZE]) continue;
                    const auto it=plan->moves.find({i/SIZE,i%SIZE});
                    check(it!=plan->moves.end() && it->second && it->second->requirements,
                          "no unchecked reply in setup proof");
                    if (it!=plan->moves.end() && it->second) ++counts[it->second.get()];
                }
                if (plan && !counts.empty()) {
                    auto best=std::max_element(counts.begin(),counts.end(),
                        [](auto a,auto b){return a.second<b.second;});
                    check(best->second>100,"unrelated replies share one continuation");
                    auto setup=s->simulate(b,7,7,side);
                    const auto counters=s->four_bits(3-side) | s->vct_three_bits(3-side);
                    bool inherited=false;
                    for (auto& [move,line] : plan->moves) {
                        if (line.get()!=best->first) continue;
                        const int i=move.first*SIZE+move.second;
                        check(!line->footprint[i] && !counters[i],
                              "no covered defense cuts the line or creates a counter");
                        if (inherited) continue;
                        auto reply=s->simulate(b,move.first,move.second,3-side);
                        for (const auto& proof : tactical_wins(*s,side))
                            inherited |= proof.move==line->moves.begin()->first;
                    }
                    check(inherited,"actual quiet reply inherits its certified continuation");
                }
            }
            check(before==b && s->position_bits()==Search::position_key(before),
                  "setup discovery rolls back to its parent");
        }
        auto s=make_search();
        Board b{};
        for (auto m : {"E8","F8","G8","H7"}) {
            auto [r,c]=rc(m); b[r][c]=side;
        }
        for (auto m : {"D8","I5","I6"}) {
            auto [r,c]=rc(m); b[r][c]=3-side;
        }
        s->rebuild_all(b);
        const auto before=b;
        const auto four=vct_search(*s,b,side,4096,1000,{},3,true,4);
        const auto three=vct_search(*s,b,side,4096,1000,{},3,true,3);
        check(!four.setup43 && !four.setup33 && three.setup43 && !three.setup33 &&
              three.starts.contains(rc("H9")) && three.starts.at(rc("H9"))!=VcfState::Win,
              "P43 is a level-three candidate, not an automatic win");
        check(!tactical_proof(*s,side) && b==before,"no speculative setup proof");
    }
}

void test_discovery() {
    for (int side : {BLACK,WHITE}) {
        auto s=make_search();
        Board b{};
        b[7][6]=b[7][8]=b[6][7]=side;
        s->rebuild_all(b);
        const auto key=s->position_bits();
        const auto delta=s->threat_delta();
        check(!tactical_proof(*s,side), "no inherited proof in parent");
        {
            auto sliced=make_search();
            sliced->rebuild_all(b);
            int checks=0;
            bool certified=false;
            for (int step=0;step<256 && !certified;++step) {
                auto guard=sliced->simulate(b,8,7,side);
                auto part=discover_tactical_proofs(*sliced,b,1,1000);
                checks+=part.verifications;
                check(part.nodes<=1,"verification stays inside the discovery slice");
                auto proof=tactical_proof(*sliced,side);
                certified=proof && proof->winner==side && proof->move==rc("H8");
            }
            check(checks>1 && certified && sliced->position_bits()==key &&
                  !tactical_proof(*sliced,side),"certificate resumes across one-node slices and rollback");
        }
        {
            auto g=s->simulate(b,8,7,side);
            auto first=discover_tactical_proofs(*s,b,1,1000);
            check(!tactical_proof(*s,side) && first.incomplete,"budget cannot certify a partial attack");
            auto update=discover_tactical_proofs(*s,b,128,1000);
            check(update.resumed>0,"discovery resumes its own interrupted root");
            auto proof=tactical_proof(*s,side);
            check(update.wins && proof && proof->move==rc("H8"),
                  "add H9: discover H8 double three without a parent proof");
            check(!tactical_proof(*s,3-side),"hypothetical attack is not a win on opponent turn");
        }
        check(s->position_bits()==key && s->threat_delta()==delta && !tactical_proof(*s,side),
              "discovery rolls back with its branch");
        {
            auto g=s->simulate(b,8,7,side);
            check(bool(tactical_proof(*s,side)),"revisit discovered line without expanding");
            for (int i=0;i<Search::cell_count;++i) {
                auto step=discover_tactical_proofs(*s,b,128,1000);
                if (!step.remaining && !step.incomplete) break;
            }
            auto hot=discover_tactical_proofs(*s,b,128,1000);
            check(hot.cached && !hot.nodes && !hot.incomplete && !hot.remaining,
                  "all discovered starts remain covered on repeat");
            check(tactical_wins(*s,side).size()>1,"other starts survive the first win");
        }
        b={};
        b[7][6]=b[7][8]=side;
        s->rebuild_all(b);
        {
            auto g=s->simulate(b,7,7,side);
            auto update=discover_tactical_proofs(*s,b,64,1000);
            check(update.wins>=2 && tactical_wins(*s,side).size()>=2,
                  "both newly opened fours recorded");
        }
        // Opponent forces E1. Blocking it frees the existing remote H8 attack.
        b={};
        for (int j=0;j<4;++j) b[0][j]=3-side;
        b[7][6]=b[7][8]=b[6][7]=b[8][7]=side;
        s->rebuild_all(b);
        {
            auto g=s->simulate(b,0,4,side);
            auto update=discover_tactical_proofs(*s,b,128,1000);
            auto proof=tactical_proof(*s,side);
            check(s->threat_delta().released && update.wins && proof && proof->move==rc("H8"),
                  "blocking E1 reactivates remote H8 without changing its grade");
        }
        check(!tactical_proof(*s,side),"remote proof does not leak to forced parent");
    }
}

void test_multiple_proofs() {
    for (int side : {BLACK,WHITE}) {
        auto s=make_search();
        Board b{};
        for (int r : {4,10}) for (int c : {3,4,5}) b[r][c]=side;
        s->rebuild_all(b);
        vct_search(*s,b,side,4096,1000,{},3,true,4);
        const auto first=tactical_proof(*s,side);
        check(first && first->move,"first independent four");
        if (!first || !first->move) continue;
        vct_search(*s,b,side,4096,1000,first->move,3,true,4);
        auto alt=tactical_proof(*s,side,first->move);
        check(alt && alt->move && alt->move!=first->move,"second independent four");
        if (!alt) continue;
        check(tactical_wins(*s,side).size()>=2 && tactical_proof(*s,side,alt->move),
              "second proof cannot overwrite first");
        {
            auto g=s->simulate(b,14,14,3-side);
            check(tactical_wins(*s,side).size()>=2,"quiet move shares multiple wins");
        }
        check(tactical_wins(*s,side).size()>=2,"rollback retains both proofs");

        b={};
        for (int center : {3,11}) for (int step : {-1,1}) {
            b[center+step][center]=side;
            b[center][center+step]=side;
        }
        s->rebuild_all(b);
        vct_search(*s,b,side,4096,1000);
        const auto a=tactical_proof(*s,side);
        check(a && a->move,"first double three");
        if (!a || !a->move) continue;
        vct_search(*s,b,side,4096,1000,a->move);
        auto other=tactical_proof(*s,side,a->move);
        check(other && other->move && tactical_wins(*s,side).size()>=2,
              "alternate VCT survives a root exclusion");
        {
            auto [r,c]=*a->move;
            auto blocked=s->simulate(b,r,c,3-side);
            auto survivor=tactical_proof(*s,side);
            check(survivor && other && survivor->move==other->move,
                  "occupying one attack preserves the unrelated double three");
        }
    }
}

void test_shared_proofs() {
    for (int side : {BLACK,WHITE}) {
        auto s = make_search();
        Board b{};
        for (int i : {173,145,128,126,114,99,96,82,66}) b[i/SIZE][i%SIZE] = side;
        for (int i : {157,143,141,115,112,98,97,95,94}) b[i/SIZE][i%SIZE] = 3-side;
        s->rebuild_all(b);
        const auto key = s->position_bits();
        const Board before = b;
        check(!tactical_proof(*s,side), "lookup does not launch proof search");
        vct_search(*s,b,side,1,1000);
        check(!tactical_proof(*s,side), "incomplete root remains unknown");
        vct_search(*s,b,side,4096,1000);
        auto root = tactical_proof(*s,side);
        check(root && root->winner == side && root->move == Point{7,6}, "G8 proof");
        check(root && root->strategy->requirements && root->strategy->requirements->choice &&
              root->strategy->requirements->before_choice[5*SIZE+6],
              "G6 precedes a free VCT response, so a new counter matters");
        check(!tactical_proof(*s,side,Point{7,6}), "respect excluded root");
        check(!tactical_proof(*s,3-side), "turn is part of the key");
        {
            auto g = s->simulate(b,1,6,side);
            check(!tactical_proof(*s,side), "dirty root cannot resolve before checking replies");
            auto cut = refresh_tactical_proofs(*s,b,side,1,1000);
            check(cut.nodes==1 && !tactical_proof(*s,side), "unfinished AND stays unknown");
            auto fixed = refresh_tactical_proofs(*s,b,side,64,1000);
            auto proof = tactical_proof(*s,side);
            check(fixed.reused && fixed.repaired && proof && proof->move==Point{7,6},
                  "repair reuses unchanged child and closes parent");
            check(!refresh_tactical_proofs(*s,b,side).nodes, "closed version needs no extra work");
        }
        {
            auto g=s->simulate(b,2,3,3-side);
            auto fixed=refresh_tactical_proofs(*s,b,side,64,1000);
            check(fixed.added_replies>0,"new counter is verified on changed board");
        }
        {
            auto g = s->simulate(b,7,6,side);
            auto loss = tactical_proof(*s,3-side);
            check(loss && loss->winner == side && !loss->move, "forced defense node");
            auto h = s->simulate(b,5,6,3-side);
            auto suffix = tactical_proof(*s,side);
            check(suffix && suffix->move == Point{8,9}, "G8 G6 inherits J9");
        }
        {
            auto g = s->simulate(b,8,9,side);
            auto counter = tactical_proof(*s,3-side);
            check(counter && counter->winner == 3-side && counter->move == Point{8,7},
                  "J9 sibling has its own opposite H9 counter, not G8's proof");
        }
        {
            auto g = s->simulate(b,0,0,side);
            check(!tactical_proof(*s,3-side), "unrelated sibling remains unknown");
            auto h = s->simulate(b,14,14,3-side);
            auto copy = tactical_proof(*s,side);
            check(copy && root && copy->strategy==root->strategy, "quiet pair shares VCT plan");
            check(!tactical_proof(*s,side,Point{7,6}), "ban survives inheritance");
            auto attack = s->simulate(b,7,6,side);
            auto defense = tactical_proof(*s,3-side);
            check(defense && defense->winner==side && !defense->move,"inherited forced defense");
            auto reply = s->simulate(b,5,6,3-side);
            auto next = tactical_proof(*s,side);
            check(next && next->move==Point{8,9},"inherited VCT advances to J9");
        }
        {
            auto g = s->simulate(b,5,6,3-side);
            check(!tactical_proof(*s,side), "occupied G6 breaks inherited plan");
        }
        {
            Search::Journal journal;
            for (int c : {0,1,2}) {
                b[0][c]=3-side;
                s->on_move(b,0,c,3-side,journal);
                check(bool(tactical_proof(*s,side)) == (c<2),
                      "remote third stone disables inheritance before counter-four");
            }
            s->restore(journal);
            b=before;
            auto again = s->simulate(b,0,0,3-side);
            auto shared = tactical_proof(*s,side);
            check(shared && root && shared->strategy==root->strategy, "revisit saved version");
        }
        check(b == before && key == s->position_bits() && tactical_proof(*s,side),
              "rollback preserves original proof");
    }
}


} // namespace

int main() {
    test_common_reply_graph();
    test_setup_graph();
    test_numbered_dispatch();
    test_repair_setup();
    test_discovery();
    test_multiple_proofs();
    test_shared_proofs();
    test_vct();
    test_four_graph();
    test_vcf_exchange_states();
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
