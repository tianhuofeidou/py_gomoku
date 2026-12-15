#include "backprop/backprop.hpp"

#include <cassert>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

using namespace gomoku;

namespace {

bool near(const double a, const double b, const double eps = 1e-12) {
    return std::abs(a - b) <= eps;
}

void test_five_state_constants_and_exports() {
    const std::pair<int, std::tuple<int, std::string, std::string>> cases[] = {
        {STATE_WIN, {1, "none", "必胜"}},
        {STATE_EXISTS_WIN, {0, "exists_win", "存在必胜"}},
        {STATE_NONE, {0, "none", "无"}},
        {STATE_EXISTS_LOSE, {0, "exists_lose", "存在必败"}},
        {STATE_LOSE, {-1, "none", "必败"}},
    };
    for (const auto& [state, expected] : cases) {
        const auto& [forced, child_state, name] = expected;
        assert(state_forced(state) == forced);
        assert(state_child_state(state) == child_state);
        assert(state_name(state) == name);
    }
    assert(state_forced(99) == 0);
    assert(state_child_state(99) == "none");
    assert(state_name(99) == "无");

    // 仅硬状态翻转；软证据换层按未确定处理。
    assert(flip_state(STATE_WIN) == STATE_LOSE);
    assert(flip_state(STATE_LOSE) == STATE_WIN);
    assert(flip_state(STATE_EXISTS_WIN) == STATE_NONE);
    assert(flip_state(STATE_EXISTS_LOSE) == STATE_NONE);
    assert(flip_state(STATE_NONE) == STATE_NONE);

    assert(leaf_forced_state() == STATE_WIN);
}

void test_merge_fatal_states() {
    assert(merge_fatal_states({}) == STATE_NONE);
    assert(merge_fatal_states({STATE_WIN, STATE_NONE}) == STATE_WIN);
    assert(merge_fatal_states({STATE_WIN, STATE_LOSE}) == STATE_WIN);
    assert(merge_fatal_states({STATE_LOSE, STATE_LOSE}) == STATE_LOSE);
    assert(merge_fatal_states({STATE_LOSE, STATE_NONE}) == STATE_NONE);
    assert(merge_fatal_states({STATE_LOSE, STATE_EXISTS_WIN}) == STATE_NONE);
    assert(merge_fatal_states({STATE_EXISTS_LOSE, STATE_EXISTS_WIN}) == STATE_NONE);
    assert(merge_fatal_states({STATE_NONE, STATE_NONE}) == STATE_NONE);
    // 黑白对称：状态语义只依赖落子方视角，不依赖颜色名。
    assert(merge_fatal_states({STATE_LOSE, STATE_LOSE, STATE_LOSE}) == STATE_LOSE);
}

void test_merge_child_states() {
    assert(merge_child_states({}) == STATE_NONE);

    // 对方任一硬胜 -> 当前节点硬败。
    for (const auto& states : std::vector<std::vector<int>>{
             {1, 1}, {1, 0}, {1, 2}, {1, -2}, {1, -1}}) {
        assert(merge_child_states(states) == STATE_LOSE);
    }

    // 全部子节点硬败才当前节点硬胜。
    assert(merge_child_states({-1, -1}) == STATE_WIN);
    assert(merge_child_states({-1, -1, -1}) == STATE_WIN);
    // 对手仍可避开硬败时只是机会。
    assert(merge_child_states({-1, -2}) == STATE_EXISTS_WIN);
    assert(merge_child_states({-2, -2, -1}) == STATE_EXISTS_WIN);
    assert(merge_child_states({-2, -2}) == STATE_NONE);

    // 软证据单独存在不上传。
    assert(merge_child_states({-2, 0}) == STATE_NONE);
    assert(merge_child_states({-2, 0, 0}) == STATE_NONE);
    assert(merge_child_states({2, 2}) == STATE_NONE);
    assert(merge_child_states({2, 0}) == STATE_NONE);
    assert(merge_child_states({1, -2}) == STATE_LOSE);
    assert(merge_child_states({-2, 1}) == STATE_LOSE);
    assert(merge_child_states({-1, 2}) == STATE_EXISTS_WIN);
    assert(merge_child_states({2, -1}) == STATE_EXISTS_WIN);

    // 仅直接孙节点硬败构成自身失误风险，且风险优先于机会。
    assert(merge_child_states({0, 0}, {-1, 0}) == STATE_EXISTS_LOSE);
    assert(merge_child_states({-1, 0}, {-1, 1}) == STATE_EXISTS_LOSE);
    assert(merge_child_states({-1, -1}, {-1, 1}) == STATE_WIN);
    assert(merge_child_states({1, 0}, {-1}) == STATE_LOSE);
    assert(merge_child_states({0}, {-2, 2}) == STATE_NONE);
    assert(merge_child_states({0, 0}) == STATE_NONE);
    assert(merge_child_states({0}) == STATE_NONE);

    // 黑白同构：状态只按落子方视角解释，不因颜色名出现不同结论。
    assert(merge_child_states({STATE_NONE, STATE_NONE}, {STATE_LOSE})
           == STATE_EXISTS_LOSE);
    assert(merge_child_states({STATE_WIN, STATE_NONE}, {STATE_LOSE}) == STATE_LOSE);
    assert(merge_child_states({STATE_LOSE, STATE_LOSE}, {STATE_LOSE}) == STATE_WIN);
}

void test_pending_state() {
    const std::vector<int> base{STATE_LOSE, STATE_NONE};
    assert((pending_state(base, false) == std::vector<int>{STATE_LOSE, STATE_NONE}));
    assert((pending_state(base, true) == std::vector<int>{STATE_LOSE, STATE_NONE, STATE_NONE}));
    assert(pending_state({}, true) == std::vector<int>{STATE_NONE});
    assert(pending_state({}, false).empty());
}

void test_hard_score() {
    // 非硬态保留 fallback，不拿软状态定分。
    assert(hard_score(STATE_EXISTS_WIN, BLACK, WHITE, 12.5) == 12.5);
    assert(hard_score(STATE_EXISTS_LOSE, WHITE, WHITE, -7.0) == -7.0);
    assert(hard_score(STATE_NONE, EMPTY, EMPTY, 3.0) == 3.0);

    // 同视角直接取 +/-1000；异视角取反，黑白对称。
    for (const int mover : {BLACK, WHITE}) {
        for (const int score_player : {BLACK, WHITE}) {
            const double sign = mover == score_player ? 1.0 : -1.0;
            assert(hard_score(STATE_WIN, mover, score_player, 0.0) == 1000.0 * sign);
            assert(hard_score(STATE_LOSE, mover, score_player, 0.0) == -1000.0 * sign);
        }
    }

    bool threw = false;
    try {
        (void)hard_score(STATE_WIN, EMPTY, BLACK, 0.0);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    assert(threw);

    threw = false;
    try {
        (void)hard_score(STATE_LOSE, BLACK, 9, 0.0);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    assert(threw);
}

void test_candidate_result_and_fatal_ratio() {
    const Ranked open = candidate_result(7, 7, 42.5, STATE_NONE, 0.25);
    assert(open.r == 7 && open.c == 7);
    assert(open.score == 42.5);
    assert(open.state == STATE_NONE);
    assert(open.state_name == "无");
    assert(open.child_state == "none");
    assert(open.forced == 0);
    assert(open.fatal_ratio == 0.25);
    assert(open.score_complete);

    const Ranked win = candidate_result(1, 2, 17.0, STATE_WIN);
    assert(win.score == 1000.0);
    assert(win.state == STATE_WIN);
    assert(win.state_name == "必胜");
    assert(win.child_state == "none");
    assert(win.forced == 1);
    assert(win.fatal_ratio == 0.0);
    assert(win.score_complete);

    const Ranked lose = candidate_result(3, 4, 9999.0, STATE_LOSE, 0.5);
    assert(lose.score == -1000.0);
    assert(lose.state == STATE_LOSE);
    assert(lose.state_name == "必败");
    assert(lose.child_state == "none");
    assert(lose.forced == -1);
    assert(lose.fatal_ratio == 0.5);
    assert(lose.score_complete);

    const Ranked soft_win = candidate_result(5, 6, -5.0, STATE_EXISTS_WIN);
    assert(soft_win.score == -5.0);
    assert(soft_win.state == STATE_EXISTS_WIN);
    assert(soft_win.state_name == "存在必胜");
    assert(soft_win.child_state == "exists_win");
    assert(soft_win.forced == 0);
    assert(soft_win.score_complete);

    const Ranked soft_lose = candidate_result(5, 6, 5.0, STATE_EXISTS_LOSE);
    assert(soft_lose.score == 5.0);
    assert(soft_lose.state == STATE_EXISTS_LOSE);
    assert(soft_lose.state_name == "存在必败");
    assert(soft_lose.child_state == "exists_lose");
    assert(soft_lose.forced == 0);

    assert(near(fatal_ratio(2, 1, 10), 0.1));
    assert(near(fatal_ratio(1, 0, 4), 0.25));
    assert(fatal_ratio(0, 0, 0) == 0.0);
    assert(fatal_ratio(1, 0, 0) == 0.0);
    assert(fatal_ratio(0, 0, -3) == 0.0);
}

void test_weighted_average() {
    assert(weighted_average({}) == 0.0);
    assert(weighted_average({{0.0, 123.0}}) == 0.0);
    assert(weighted_average({{-1.0, 123.0}}) == 0.0);
    assert(near(weighted_average({{1.0, 800.0}, {0.6, 900.0}}),
                (800.0 + 0.6 * 900.0) / 1.6));
    assert(near(weighted_average({{1.0, 800.0}, {0.6, 900.0}}),
                weighted_average({{1.0, 800.0}, {0.6, 900.0}, {0.0, 99999.0}})));

    for (const double value : {-700.0, 0.0, 850.0}) {
        assert(near(weighted_average({{1.0, value}}), value));
        assert(near(weighted_average({{1.0, value}, {1.0, value},
                                      {1.0, value}, {1.0, value}}), value));
    }

    const std::vector<std::pair<double, double>> values{
        {1.0, -700.0}, {0.6, -400.0}, {0.2, 850.0}};
    const double expected = weighted_average(values);
    for (const double scale : {0.02, 0.1, 8.0, 100.0}) {
        std::vector<std::pair<double, double>> scaled;
        for (const auto& [weight, value] : values) {
            scaled.emplace_back(weight * scale, value);
        }
        assert(near(weighted_average(scaled), expected));
    }

    // 结果位于子分支取值范围内，边界不越界。
    for (const auto& rows : std::vector<std::vector<std::pair<double, double>>>{
             {{1.0, -920.0}, {0.8, -500.0}},
             {{1.0, 800.0}, {0.6, 900.0}},
             {{1.0, -920.0}, {0.5, 850.0}},
             {{0.01, 450.0}}}) {
        const double result = weighted_average(rows);
        double low = rows.front().second;
        double high = rows.front().second;
        for (const auto& [weight, value] : rows) {
            (void)weight;
            low = std::min(low, value);
            high = std::max(high, value);
        }
        assert(result >= low - 1e-12 && result <= high + 1e-12);
    }
}

void test_pick_keys_and_sort() {
    // 状态档位优先于候选分。
    assert(pick_key_state(STATE_WIN, 0.0) > pick_key_state(STATE_EXISTS_WIN, 999.0));
    assert(pick_key_state(STATE_EXISTS_WIN, 0.0) > pick_key_state(STATE_NONE, 999.0));
    assert(pick_key_state(STATE_NONE, 0.0) > pick_key_state(STATE_EXISTS_LOSE, 999.0));
    assert(pick_key_state(STATE_EXISTS_LOSE, 0.0) > pick_key_state(STATE_LOSE, 999.0));
    assert(pick_key_state(STATE_NONE, 10.0) > pick_key_state(STATE_NONE, 5.0));
    assert(pick_key_state(STATE_EXISTS_LOSE, 10.0) > pick_key_state(STATE_EXISTS_LOSE, 5.0));
    assert(pick_key_state(99, 1.0) == pick_key_state(STATE_NONE, 1.0));

    // 旧版排序键兼容口径。
    assert(pick_key(1, 0.0, 100.0) > pick_key(0, -0.6, 99999.0));
    assert(pick_key(0, -0.6, 99999.0) > pick_key(-1, 0.0, 100.0));
    assert(pick_key(0, 0.5, 1000.0) > pick_key(0, -0.6, 99999.0));
    assert(pick_key(0, -0.9, 500.0) > pick_key(0, 0.0, 100.0));
    assert(pick_key(0, -1.0, -999999.0) > pick_key(-1, 1.0, 999999.0));

    std::vector<Ranked> rows{
        candidate_result(0, 0, 999.0, STATE_NONE),
        candidate_result(0, 1, -5.0, STATE_EXISTS_WIN),
        candidate_result(0, 2, 10.0, STATE_WIN),
        candidate_result(0, 3, 100.0, STATE_EXISTS_LOSE),
        candidate_result(0, 4, -1000.0, STATE_LOSE),
        candidate_result(0, 5, -1000.0, STATE_LOSE),
    };
    sort_ranked(rows);
    assert(rows.size() == 6);
    assert(rows[0].state == STATE_WIN && rows[0].c == 2);
    assert(rows[1].state == STATE_EXISTS_WIN && rows[1].c == 1);
    assert(rows[2].state == STATE_NONE && rows[2].c == 0);
    assert(rows[3].state == STATE_EXISTS_LOSE && rows[3].c == 3);
    // 同档同分保持原候选顺序（Python sort reverse 稳定语义），全败兜底不反转。
    assert(rows[4].state == STATE_LOSE && rows[4].c == 4);
    assert(rows[5].state == STATE_LOSE && rows[5].c == 5);

    // 同档按分数降序；未完成标记不被排序改写。
    std::vector<Ranked> same_state{
        candidate_result(1, 0, 1.0, STATE_EXISTS_LOSE),
        candidate_result(1, 1, 9.0, STATE_EXISTS_LOSE),
        candidate_result(1, 2, 5.0, STATE_EXISTS_LOSE),
    };
    same_state[1].score_complete = false;
    sort_ranked(same_state);
    assert(same_state[0].c == 1 && same_state[0].score == 9.0
           && !same_state[0].score_complete);
    assert(same_state[1].c == 2 && same_state[1].score == 5.0);
    assert(same_state[2].c == 0 && same_state[2].score == 1.0);

    std::vector<Ranked> empty;
    sort_ranked(empty);
    assert(empty.empty());

    // 明确定义的极值分仍能参与同档比较。
    assert(pick_key_state(STATE_LOSE, 1.0)
           > pick_key_state(STATE_LOSE, -std::numeric_limits<double>::infinity()));
}

}  // namespace

int main() {
    test_five_state_constants_and_exports();
    test_merge_fatal_states();
    test_merge_child_states();
    test_pending_state();
    test_hard_score();
    test_candidate_result_and_fatal_ratio();
    test_weighted_average();
    test_pick_keys_and_sort();
    return 0;
}
