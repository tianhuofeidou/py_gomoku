// engine 公共接口冒烟/回归用例。由 integration 与全部模块源码一起编译运行。
#include "engine/engine.hpp"
#include "types.hpp"

#include <cmath>
#include <chrono>
#include <initializer_list>
#include <iostream>
#include <sstream>
#include <vector>

using namespace gomoku;

namespace {

int g_failures = 0;

void check(bool condition, const char* text, int line) {
    if (!condition) {
        ++g_failures;
        std::cerr << "FAIL line " << line << ": " << text << '\n';
    }
}

#define CHECK(...) check(static_cast<bool>(__VA_ARGS__), #__VA_ARGS__, __LINE__)

Board empty_board() {
    Board board{};
    return board;
}

void install(Engine& engine, Board& board,
             std::initializer_list<EngineMove> moves) {
    for (const auto& move : moves) {
        board[move.r][move.c] = move.player;
        engine.on_move(board, move.r, move.c, move.player);
    }
}

bool legal_move(const Board& board, const std::optional<Point>& move) {
    if (!move) return false;
    const int r = move->first;
    const int c = move->second;
    return r >= 0 && r < SIZE && c >= 0 && c < SIZE && board[r][c] == EMPTY;
}

void test_root_vcf_ranks_as_win() {
    const auto verify = [](const char* record, Point expected) {
        Engine engine;
        Board board{};
        std::vector<EngineMove> moves;
        std::istringstream stream(record);
        int player = BLACK;
        char column;
        int row;
        while (stream >> column >> row) {
            moves.push_back({row - 1, column - 'A', player});
            board[row - 1][column - 'A'] = player;
            player = 3 - player;
        }
        engine.reset(moves);
        for (bool complete : {false, true}) {
            const auto turn = engine.analyze_turn(board, player, complete, std::nullopt, 1.25);
            CHECK(turn.part3_candidates.reason == "my-vcf-proof");
            CHECK(turn.part4_result.move == expected);
            const auto& ranked = turn.part4_result.ranked;
            CHECK(ranked.size() == 1);
            if (!ranked.empty()) CHECK(ranked.front().state == DeepSearch::STATE_WIN);
        }
    };
    verify("H8 G8 I10 H7 F9 G10 G9 I8 F10 E11 E9 D9 G11 D8 F11 F12", {5, 9}); // J6
    verify("H8 I8 I11 G7 G6 I7 I5 F7 H7 H9 G10 I10 J11 F9 G9 H11 F8 H10 G12 G11 "
           "I9 E6 G8 E7 D8 E8 E5 H12 H13 F10 I13 D7 C7 E10 E9 F5 C8 C6 B5 B6 F6 "
           "D5 J12", {3, 2}); // C4
}

void test_shared_winning_lines() {
    const auto verify = [](const char* record, Point winning) {
        for (int k = 0; k < 8; ++k) {
            auto transform = [k](Point p) {
                if (k & 1) std::swap(p.first, p.second);
                if (k & 2) p.first = SIZE-1-p.first;
                if (k & 4) p.second = SIZE-1-p.second;
                return p;
            };
            Board b{};
            Engine engine;
            std::istringstream input(record);
            std::vector<EngineMove> moves;
            char col;
            int row, side = BLACK;
            while (input >> col >> row) {
                auto [r,c] = transform({row-1,col-'A'});
                b[r][c] = side;
                moves.push_back({r,c,side});
                side = 3-side;
            }
            engine.reset(moves);
            auto before = b;
            auto turn = engine.analyze_turn(b,side);
            CHECK(turn.part4_result.move == transform(winning));
            CHECK(!turn.part4_result.ranked.empty());
            if (!turn.part4_result.ranked.empty())
                CHECK(turn.part4_result.ranked.front().state == DeepSearch::STATE_WIN);
            CHECK(b == before);
            if (winning == Point{7,6}) {
                for (auto [p,color] : std::vector<std::pair<Point,int>>{
                        {transform({7,6}),side}, {transform({5,6}),3-side}}) {
                    b[p.first][p.second] = color;
                    engine.on_move(b,p.first,p.second,color);
                }
                auto next = engine.analyze_turn(b,side);
                CHECK(next.part4_result.move == transform({8,9}));
                CHECK(!next.part4_result.ranked.empty() &&
                      next.part4_result.ranked.front().state == DeepSearch::STATE_WIN);
            }
        }
    };
    // G8 forces G6, then J9 wins. Reversing the exchange loses.
    verify("I12 H11 K10 I10 I9 G10 G9 K8 J8 H8 J7 I7 G7 H7 H6 F7 G5 E7", {7,6});
    // K11 forces M13, then I8 wins. M12 allows I8 H7 K11.
    verify("L12 L11 N10 J11 J10 G11 H10 K10 L9 F10 I9 M9 G9 J9 J8 M8 "
           "G8 L8 M7 H8 L7 K7 J7 I7 K6 M6 H6 L6 K5 J6 I5 I6", {10,10});
}


void test_last_resort_chain() {
    Engine engine;
    Board board{};
    std::vector<EngineMove> moves;
    auto play = [&](int r, int c) {
        const int player = moves.size() % 2 ? WHITE : BLACK;
        moves.push_back({r,c,player});
        board[r][c] = player;
        engine.on_move(board,r,c,player);
    };
    // White threatens two independent open fours. Black can force two blocks.
    for (int i : {0,1}) {
        for (int j : {0,1,2}) {
            play(7 + 3*i, 7 + j);
            play(1 + 3*i, 1 + j);
        }
    }
    play(14,0); play(7,6); play(14,14); play(10,6);
    const Board before = board;
    auto first = engine.analyze_turn(board, BLACK);
    CHECK(first.part3_candidates.reason == "last-resort-four");
    CHECK(first.part4_result.move == Point{7,10});
    CHECK(!first.part4_result.ranked.empty());
    if (!first.part4_result.ranked.empty()) {
        CHECK(!first.part4_result.ranked.front().score_complete);
        CHECK(first.part4_result.ranked.front().state == STATE_NONE);
    }
    auto alt = engine.analyze_turn(board, BLACK, false, Point{7,10});
    CHECK(alt.part4_result.move == Point{7,11});
    CHECK(before == board);
    play(7,10); play(7,11);
    CHECK(engine.compute_move(board, BLACK) == Point{10,10});
    play(10,10); play(10,11);
    const auto exhausted = engine.analyze_turn(board, BLACK);
    CHECK(exhausted.part3_candidates.reason == "opp-vcf");
    CHECK(legal_move(board, exhausted.part4_result.move));
}

void test_empty_analysis_and_compute_move() {
    Engine engine;
    Board board = empty_board();
    const TurnAnalysis analysis = engine.analyze_turn(board, BLACK);
    CHECK(analysis.turn == "black");
    CHECK(analysis.part1_opp_threat[0].empty());
    CHECK(analysis.part1_opp_threat[1].empty());
    CHECK(analysis.part1_opp_threat[2].empty());
    CHECK(analysis.part1_opp_threat[3].size() == 225);
    CHECK(analysis.part2_my_threat[3].size() == 225);
    CHECK(analysis.part4_result.type == "searched");
    CHECK(analysis.part4_result.move.has_value());
    CHECK(*analysis.part4_result.move == Point{7, 7});
    CHECK(!analysis.part4_result.ranked.empty());
    CHECK(board[7][7] == EMPTY);

    Board board2 = empty_board();
    const Point move = engine.compute_move(board2, BLACK);
    CHECK(move == Point{7, 7});
    CHECK(board2[7][7] == EMPTY);
}

void test_competition_entry_and_disabled_mode() {
    Engine engine;
    Board board = empty_board();
    engine.set_competition(false);
    const Point normal = engine.compute_move(board, BLACK, 0.0, 30.0);
    CHECK(normal == Point{7, 7});
    engine.set_competition(true);
    board = empty_board();
    const auto started = std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    const Point timed = engine.compute_move(board, BLACK, started, 0.0);
    CHECK(timed == Point{7, 7});
    CHECK(board[7][7] == EMPTY);
}

void test_on_move_and_side_turn() {
    for (const int player : {BLACK, WHITE}) {
        Engine engine;
        Board board = empty_board();
        const int other = 3 - player;
        // 两个子后由 player 分析：保证盘面与状态表通过真实 on_move 同步。
        install(engine, board, {{7, 7, player}, {6, 7, other}});
        const TurnAnalysis analysis = engine.analyze_turn(board, player);
        CHECK(analysis.turn == (player == BLACK ? "black" : "white"));
        CHECK(legal_move(board, analysis.part4_result.move));
        CHECK(!analysis.part4_result.ranked.empty());
        CHECK(analysis.part4_result.type == "searched");
        // 分析不落子。
        CHECK(board[7][7] == player);
        CHECK(board[6][7] == other);
    }
}

void test_immediate_five_is_direct_for_both_colors() {
    for (const int player : {BLACK, WHITE}) {
        const int other = 3 - player;
        Engine engine;
        Board board = empty_board();
        install(engine, board, {
            {0, 0, other},
            {7, 3, player},
            {7, 2, other},
            {7, 4, player},
            {7, 5, player},
            {7, 6, player},
        });
        const TurnAnalysis analysis = engine.analyze_turn(board, player);
        CHECK(analysis.part3_candidates.type == "direct");
        CHECK(analysis.part3_candidates.reason == "my-five");
        CHECK(analysis.part4_result.type == "direct");
        CHECK(analysis.part4_result.move.has_value());
        CHECK(*analysis.part4_result.move == Point{7, 7});
        CHECK(analysis.part4_result.ranked.size() == 1);
        if (!analysis.part4_result.ranked.empty()) {
            const Ranked& row = analysis.part4_result.ranked.front();
            CHECK(row.r == 7 && row.c == 7);
            CHECK(row.state == 1);
            CHECK(row.state_name == "必胜");
            CHECK(row.forced == 1);
            CHECK(row.child_state == "none");
            CHECK(row.score_complete);
            CHECK(std::abs(row.score - 1000.0) < 1e-9);
        }
        CHECK(board[7][7] == EMPTY);
    }
}

void test_block_opponent_five_searches_fixed_point_for_both_colors() {
    for (const int player : {BLACK, WHITE}) {
        const int other = 3 - player;
        Engine engine;
        Board board = empty_board();
        install(engine, board, {
            {0, 0, player},
            {7, 3, other},
            {7, 2, player},
            {7, 4, other},
            {7, 5, other},
            {7, 6, other},
        });
        const TurnAnalysis analysis = engine.analyze_turn(board, player);
        CHECK(analysis.part3_candidates.type == "direct");
        CHECK(analysis.part3_candidates.reason == "opp-five");
        CHECK(analysis.part4_result.type == "searched");
        CHECK(analysis.part4_result.move.has_value());
        CHECK(*analysis.part4_result.move == Point{7, 7});
        CHECK(!analysis.part4_result.ranked.empty());
        CHECK(board[7][7] == EMPTY);
    }
}

void test_restricted_win_after_reroot() {
    // Warm the same tree through the recorded turns. Rebuilding the final
    // position alone would miss the inherited H3 edge and competing F5 proof.
    Engine engine;
    Board board{};
    const std::vector<EngineMove> opening{{7,7,BLACK},{7,8,WHITE},{7,10,BLACK}};
    engine.reset(opening);
    for (auto m : opening) board[m.r][m.c] = m.player;
    const std::vector<Point> line{{4,7},{4,8},{5,9},{6,9},{5,6},{6,6},
                                  {5,7},{5,8},{6,7},{8,9},{8,11},{3,8},{1,8},{6,11}};
    int player = WHITE;
    for (auto [r,c] : line) {
        if (player == WHITE) {
            const auto move = engine.compute_move(board, player);
            CHECK(legal_move(board, move));
        }
        install(engine, board, {{r,c,player}});
        player = 3-player;
    }
    CHECK(engine.compute_move(board, WHITE) == Point{2,7});
}

void test_reset_configuration_and_rebuild() {
    Engine engine;
    engine.set_temperature(12.0);
    engine.set_competition(true);
    std::vector<EngineMove> moves = {{7, 7, BLACK}, {6, 7, WHITE}};
    engine.reset(std::span<const EngineMove>(moves));
    Board board = empty_board();
    board[7][7] = BLACK;
    board[6][7] = WHITE;
    const TurnAnalysis analysis = engine.analyze_turn(board, BLACK);
    CHECK(legal_move(board, analysis.part4_result.move));

    engine.reset();
    Board fresh = empty_board();
    const Point move = engine.compute_move(fresh, BLACK);
    CHECK(move == Point{7, 7});
    CHECK(fresh[7][7] == EMPTY);
}

}  // namespace

int main() {
    test_shared_winning_lines();
    test_last_resort_chain();
    test_root_vcf_ranks_as_win();
    test_competition_entry_and_disabled_mode();
    test_empty_analysis_and_compute_move();
    test_on_move_and_side_turn();
    test_immediate_five_is_direct_for_both_colors();
    test_block_opponent_five_searches_fixed_point_for_both_colors();
    test_reset_configuration_and_rebuild();
    test_restricted_win_after_reroot();
    if (g_failures != 0) {
        std::cerr << g_failures << " engine test(s) failed\n";
        return 1;
    }
    std::cout << "engine tests passed\n";
    return 0;
}
