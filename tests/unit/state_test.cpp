#include "state/state.hpp"

#include <algorithm>
#include <numeric>
#include <random>
#include <stdexcept>

using namespace gomoku;

namespace {

void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

void equal_state(const Search& a, const Search& b, const Board& board, bool exact_restore) {
    check(a.position_bits() == b.position_bits(), "position key");
    check(a.symmetry_mismatches() == b.symmetry_mismatches(), "symmetry counter");
    check(a.board_symmetries(board) == b.board_symmetries(board), "symmetries");
    if (exact_restore) check(a.gear_context() == b.gear_context(), "restored gear context");
    for (const int p : {BLACK, WHITE}) {
        check(a.state(p) == b.state(p), "raw grade table");
        check(a.subclass_counts(p) == b.subclass_counts(p), "raw grade counts");
        check(a.ordinary_bits(p) == b.ordinary_bits(p), "ordinary bits");
        check(a.gear_active(p) == b.gear_active(p), "gear threat identities");
        for (const auto kind : {Search::Tactical::Five, Search::Tactical::Vcf, Search::Tactical::D33}) {
            check(a.tactical_bits(p, kind) == b.tactical_bits(p, kind), "tactical bits");
        }
        for (int i = 0; i < Search::cell_count; ++i) {
            const int r = i/SIZE, c = i%SIZE;
            const int grade = b.subclass(p,r,c);
            bool fork = false;
            if (grade >= 1 && grade <= 3) {
                Board probe = board;
                probe[r][c] = p;
                const auto exits = Search::five_points(probe,r,c,p);
                fork = exits.size() > 1;
                Search::Bits blocks;
                blocks.set(i);
                for (auto [x,y] : exits) blocks.set(x*SIZE+y);
                check(a.fork_blocks(p,i) == blocks, "window mask matches simulated defenses");
            }
            check(a.fork_bits(p)[i] == fork, "fork bitmap matches explicit winning exits");
            check(a.vct_three_bits(p)[i] == (grade == 4 || (grade >= 9 && grade <= 12)),
                  "incremental VCT threes match rebuilt grades");
            check(a.proximity(board, r, c, p) == b.proximity(board, r, c, p), "proximity table");
            check(a.proximity(board, r, c, p) == a.proximity_scan(board, r, c, p), "proximity scan reference");
            if (exact_restore || board[r][c] == EMPTY) {
                check(a.direction_levels(p, i) == b.direction_levels(p, i), "axis levels");
                check(a.direction_sources(p, i) == b.direction_sources(p, i), "axis sources");
            }
        }
    }
}

void test_incremental_and_rollback() {
    Board board{};
    Search incremental;
    Search rebuilt;
    std::array<int, Search::cell_count> order{};
    std::iota(order.begin(), order.end(), 0);
    std::mt19937 rng(20261019);
    for (int round = 0; round < 3; ++round) {
        board = {};
        incremental.rebuild_all(board);
        std::shuffle(order.begin(), order.end(), rng);
        for (int turn = 0; turn < 60; ++turn) {
            const int i = order[turn], r = i/SIZE, c = i%SIZE, player = 1 + (turn + round) % 2;
            board[r][c] = player;
            incremental.on_move(board, r, c, player);
            rebuilt.rebuild_all(board);
            equal_state(incremental, rebuilt, board, false);
            check(incremental.gear(BLACK) + incremental.gear(WHITE) == 6, "complementary gears");
            check(incremental.gear_progress(BLACK) == -incremental.gear_progress(WHITE), "opposite progress");
        }
    }

    const auto base_board = board;
    const auto base = incremental;
    const int x = order[60], y = order[61];
    struct ProbeException {};
    {
        const auto parent = incremental.simulate(board, x/SIZE, x%SIZE, BLACK);
        const auto parent_state = incremental;
        const auto parent_board = board;
        try {
            const auto child = incremental.simulate(board, y/SIZE, y%SIZE, WHITE);
            rebuilt.rebuild_all(board);
            equal_state(incremental, rebuilt, board, false);
            throw ProbeException{};
        } catch (const ProbeException&) {
            check(board == parent_board, "board after exceptional child rollback");
            equal_state(incremental, parent_state, board, true);
        }
    }
    check(board == base_board, "board after parent rollback");
    equal_state(incremental, base, board, true);

    Search::Journal journal;
    for (int turn = 60; turn < 65; ++turn) {
        const int i = order[turn], player = 1 + turn % 2;
        board[i/SIZE][i%SIZE] = player;
        incremental.on_move(board, i/SIZE, i%SIZE, player, journal, false);
    }
    incremental.restore(journal);
    board = base_board;
    equal_state(incremental, base, board, true);
}

void test_same_level_changes_source() {
    constexpr int i = 7 * SIZE + 7;
    for (const int p : {BLACK, WHITE}) {
        Board board{};
        board[7][5] = board[7][8] = p;
        Search search;
        search.rebuild_all(board);
        Search::Bits before;
        before.set(i-2).set(i+1);
        check(search.direction_levels(p, i)[0] == 3, "initial live three");
        check(search.threat_source(p, i, 12) == before, "two required source stones");
        {
            const auto move = search.simulate(board, 7, 10, p);
            before.reset(i-2);
            check(search.direction_levels(p, i)[0] == 3, "unchanged level after added support");
            check(search.threat_source(p, i, 12) == before, "intersection of two source windows");
            before.set(i-2);
        }
        check(search.threat_source(p, i, 12) == before, "source rollback without level change");
    }
}

void test_defensible_d34() {
    for (const int attacker : {BLACK, WHITE}) {
        Board board{};
        const int defender = 3-attacker;
        for (const int c : {4, 5, 6}) board[7][c] = attacker;
        board[5][3] = board[6][3] = attacker;
        board[7][7] = defender;
        Search search;
        search.rebuild_all(board);
        check(search.subclass(attacker, 7, 3) == 3, "raw d34");
        check(!search.d34_is_defensible(board, 7, 3, attacker), "d34 without counter four");
        for (const int r : {4, 5, 6}) board[r][2] = defender;
        search.rebuild_all(board);
        const auto snapshot = search;
        const auto root_board = board;
        check(search.d34_is_defensible(board, 7, 3, attacker), "d34 with opposing live four");
        const int grade = search.decision_subclass(board, 7, 3, attacker, 3);
        check(grade >= 5 && grade <= 7, "downgrade live three to B");
        check(board == root_board, "d34 is read-only");
        equal_state(search, snapshot, board, true);
    }
}

void test_same_axis_double_four() {
    for (const int p : {BLACK, WHITE}) {
        Board board{};
        for (const int c : {3, 4, 7, 9, 10}) board[7][c] = p;
        Search search;
        search.rebuild_all(board);
        check(search.direction_levels(p, 7*SIZE+6)[0] == DIR_DOUBLE_FOUR, "two distinct wins on one axis");
        check(search.subclass(p, 7, 6) == 2, "same-axis raw double four");
        check(search.tactical_bits(p, Search::Tactical::Vcf)[7*SIZE+6], "VCF index includes double four");
        check(!search.ordinary_bits(p)[7*SIZE+6], "ordinary index excludes double four");
        const auto move = search.simulate(board, 7, 6, p);
        const std::vector<Point> wins{{7, 5}, {7, 8}};
        check(Search::five_points(board, 7, 6, p, 0) == wins, "same-axis window order");
        check(search.tactical_points(board, p, Search::Tactical::Five) == wins, "row-first five bitmap");
    }
}

void test_fork_exits_change_without_regrading() {
    for (int p : {BLACK,WHITE}) {
        Board board{};
        Search s;
        board[7][6] = board[7][8] = p;
        s.rebuild_all(board);
        const int center = 7*SIZE+7;
        Search::Bits added;
        check(!s.three_supports(p,center).derived(added), "opening three is independent");
        added.set(center-1).set(center+1);
        check(s.three_supports(p,center).derived(added), "two added supports produce a three");
        {
            auto left = s.simulate(board,7,5,3-p);
            auto right = s.simulate(board,7,9,3-p);
            check(!s.three_supports(p,center).derived(added), "blocked windows lose both supports");
        }
        check(s.three_supports(p,center).derived(added), "undo restores multi-root dependency");
        board[7][5] = board[7][6] = board[7][8] = p;
        board[5][7] = board[6][7] = p;
        s.rebuild_all(board);
        const int i = 7*SIZE+7;
        const auto before = s.fork_blocks(p,i);
        check(s.subclass(p,7,7)==1 && before.count()==3, "horizontal fork");
        {
            const auto move = s.simulate(board,8,7,p);
            auto expected = before;
            expected.set(4*SIZE+7).set(9*SIZE+7);
            check(s.subclass(p,7,7)==1 && s.fork_bits(p)[i] && s.fork_blocks(p,i)==expected,
                  "second axis adds exits without changing live-four grade");
        }
        check(s.fork_blocks(p,i)==before, "rollback restores original exits");
    }
}

void test_gears_and_dedup() {
    for (const int p : {BLACK, WHITE}) {
        const int opp = 3-p;
        Search search;
        Board board{};
        board[7][6] = board[7][7] = p;
        search.rebuild_all(board);
        {
            const auto first = search.simulate(board, 7, 8, p);
            check(search.gear_progress(p) == 40 && search.gear_progress(opp) == -40, "one live three, not two endpoints");
            check(search.gear_active(p).size() == 1, "single live three identity");
            const auto second = search.simulate(board, 0, 0, opp);
            check(search.gear_progress(p) == 40, "opponent cannot move our progress by preserving the threat");
        }
        check(search.gear_context() == Search::GearContext{3, 3, 0, 0}, "branch gear restored");

        board = {};
        for (const int k : {5, 6, 8}) board[7][k] = board[k][7] = p;
        board[7][4] = board[4][7] = opp;
        board[7][5] = EMPTY;
        search.rebuild_all(board);
        {
            const auto move = search.simulate(board, 7, 5, p);
            // The same placement also creates a separate single-line threat; the identity
            // of the center and its 100-point contribution must not disappear.
            check(search.gear_active(p).contains({2, -1, 7*SIZE+7, {}}), "double-four compound identity");
            check(search.gear(p) >= 4 && search.gear(opp) <= 2, "full 100 points shifts both gears");
            search.gear_enabled = false;
            check(search.ordinary_gear(p) == DEFAULT_GEAR, "disabled bid gear uses balance");
        }

        board = {};
        board[7][7] = p;
        search.rebuild_all(board);
        const auto syms = search.board_symmetries(board);
        check(syms.size() == 8, "D4 at center");
        check(search.dedup_sig(board, syms, 6, 7, p) == search.dedup_sig(board, syms, 7, 8, opp), "strict orbit key");
        check(search.dedup_sig(board, syms, 6, 7, p) != search.dedup_sig(board, syms, 6, 6, p), "different orbit");
        const auto move = search.simulate(board, 0, 1, opp);
        const auto asymmetric = search.board_symmetries(board);
        check(asymmetric.size() == 1, "no D4 beyond identity");
        Search::DedupCache cache;
        const auto sig = search.cached_dedup_sig(board, asymmetric, 7, 8, p, &cache);
        check(std::holds_alternative<Search::PatternSignature>(sig), "asymmetric approximate key");
        check(sig == search.cached_dedup_sig(board, asymmetric, 7, 8, p, &cache) && cache.size() == 1, "per-round dedup cache");
        search.prox_dir_w[0] = 9.;
        check(search.proximity(board, 7, 8, p) == 9., "non-default proximity scan");
    }
}

} // namespace

int main() {
    test_incremental_and_rollback();
    test_same_level_changes_source();
    test_defensible_d34();
    test_same_axis_double_four();
    test_fork_exits_change_without_regrading();
    test_gears_and_dedup();
}
