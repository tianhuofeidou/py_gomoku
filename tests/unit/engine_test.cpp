// engine 公共接口冒烟/回归用例。由 integration 与全部模块源码一起编译运行。
#include "engine/engine.hpp"
#include "engine/cancellation.hpp"
#include "types.hpp"

#include <cmath>
#include <chrono>
#include <initializer_list>
#include <iostream>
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

void test_assist_interrupt_and_recovery() {
    Engine live;
    Board board{};
    install(live, board, {{7,7,BLACK},{7,8,WHITE},{10,8,BLACK},{9,7,WHITE},
                          {8,6,BLACK},{6,8,WHITE},{5,8,BLACK},{8,8,WHITE}});
    const Board original = board;
    auto branch = live.fork_assist(board);
    std::atomic_bool cancelled{true};
    bool stopped = false;
    try {
        SearchCancellation guard(cancelled);
        Board scratch = board;
        (void)branch->analyze_turn(scratch, BLACK);
    } catch (const SearchCancelled&) {
        stopped = true;
    }
    CHECK(stopped);
    branch.reset();
    CHECK(board == original);
    auto next = live.fork_assist(board);
    const auto hint = next->analyze_turn(board, BLACK);
    CHECK(legal_move(board, hint.part4_result.move));
    CHECK(board == original);
    const auto play = live.analyze_turn(board, BLACK);
    CHECK(legal_move(board, play.part4_result.move));
    CHECK(board == original);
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
    test_assist_interrupt_and_recovery();
    test_competition_entry_and_disabled_mode();
    test_empty_analysis_and_compute_move();
    test_on_move_and_side_turn();
    test_immediate_five_is_direct_for_both_colors();
    test_block_opponent_five_searches_fixed_point_for_both_colors();
    test_reset_configuration_and_rebuild();
    if (g_failures != 0) {
        std::cerr << g_failures << " engine test(s) failed\n";
        return 1;
    }
    std::cout << "engine tests passed\n";
    return 0;
}
