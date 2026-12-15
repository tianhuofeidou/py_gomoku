#pragma once

#include "types.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace gomoku {

// 五态编码：+1 必胜 / +2 存在必胜 / 0 无 / -2 存在必败 / -1 必败。
// 每个实际落子节点的状态描述该节点落子方；硬结论才可跨层传播。
inline constexpr int STATE_WIN = 1;
inline constexpr int STATE_EXISTS_WIN = 2;
inline constexpr int STATE_NONE = 0;
inline constexpr int STATE_EXISTS_LOSE = -2;
inline constexpr int STATE_LOSE = -1;

// 实际成五以及已证明硬胜败的固定分；与静态叶子估值分离。
inline constexpr double WIN_SCORE = 1000.0;

// 根候选对外结果。state/state_name/child_state/forced 必须来自同一套五态判定；
// score 仅由加权回溯或硬态定分产生，score_complete 表示该分是否已完成定分。
struct Ranked {
    int r = 0;
    int c = 0;
    double score = 0.0;
    int state = STATE_NONE;
    std::string state_name = "无";
    std::string child_state = "none";
    int forced = 0;
    double fatal_ratio = 0.0;
    bool score_complete = true;
};

// ---------- 五态聚合与字段导出（对应 deep_search.py 同名辅助方法） ----------

// 同一行棋方在若干候选中选择：有硬胜选硬胜，全部硬败才认硬败。
// 传入状态均为该选择方视角；软状态按未确定处理，不能删除分支。
int merge_fatal_states(const std::vector<int>& child_states);

// 由直接子节点（对方应手）与直接孙节点（本方下一手）汇总当前落子方五态。
// 硬结论按双方最优选择回传；未定时先查孙节点硬败风险(-2)，再查子节点硬败机会(+2)。
int merge_child_states(const std::vector<int>& child_states,
                       const std::vector<int>& grandchild_states = {});

// 仅翻转硬状态；软证据局限于原落子节点，换层按未确定处理。
int flip_state(int state) noexcept;

// 导出兼容硬结论字段：只能取 -1 / 0 / +1。
int state_forced(int state) noexcept;

// 导出软证据字段：none / exists_win / exists_lose。
std::string state_child_state(int state);

// 五态中文名；未知状态按“无”处理。
std::string state_name(int state);

// 仅在已确认实际成五后调用，返回胜方视角的硬必胜。
constexpr int leaf_forced_state() noexcept { return STATE_WIN; }

// 硬态是节点落子方视角，分数必须转换到本次主评分方视角；
// 非硬态原样返回 fallback。硬态缺少明确落子方/主评分方时抛出 invalid_argument。
double hard_score(int state, int mover, int score_player, double fallback);

// 未展开的 pending 点是未知应手，聚合状态时追加 0，不能当作已查全败。
std::vector<int> pending_state(const std::vector<int>& states, bool has_pending);

// ---------- 候选结果、兼容统计与排序 ----------

// 由实际落子节点的单一五态结论导出候选结果；硬态分数固定为 WIN_SCORE * state。
Ranked candidate_result(int r, int c, double score, int state = STATE_NONE,
                        double fatal_ratio = 0.0);

// 旧版胜败比（兼容保留）：分母为全部子节点数（含未判定子节点），非正取 0。
double fatal_ratio(int n_win, int n_lose, int n_total) noexcept;

// 旧版排序键（兼容保留）：必胜 > 正胜败比 > 候选分 > 必败。
std::tuple<int, double, double> pick_key(int forced, double ratio, double score);

// 状态档位：必胜 4 > 存在必胜 3 > 无 2 > 存在必败 1 > 必败 0；未知状态按“无”。
int state_order(int state) noexcept;

// 决策排序键：先比状态档位，同档比候选分；两项均为越大越优先。
std::pair<int, double> pick_key_state(int state, double score);

// 本层保留分支的加权均值：先归一权重再相乘，总权重非正取 0。
// 绝对路径权重仍供剪枝使用，分数回传只保留本层相对权重。
double weighted_average(const std::vector<std::pair<double, double>>& items);

// 按“状态档位优先、同档候选分降序”比较；相等时返回 false 以保持稳定顺序。
bool ranked_before(const Ranked& a, const Ranked& b);

// 稳定降序排序，对应 Python list.sort(key=_pick_key_state, reverse=True)。
// 同档同分保持原候选顺序，确保全败时仍按原候选顺序兜底。
void sort_ranked(std::vector<Ranked>& ranked);

// ============================================================
// 实现
// ============================================================

inline int merge_fatal_states(const std::vector<int>& child_states) {
    if (child_states.empty()) {
        return STATE_NONE;
    }
    bool any_win = false;
    bool all_lose = true;
    for (const int state : child_states) {
        const int forced = state_forced(state);
        if (forced == STATE_WIN) {
            any_win = true;
        }
        if (forced != STATE_LOSE) {
            all_lose = false;
        }
    }
    if (any_win) {
        return STATE_WIN;
    }
    if (all_lose) {
        return STATE_LOSE;
    }
    return STATE_NONE;
}

inline int merge_child_states(const std::vector<int>& child_states,
                              const std::vector<int>& grandchild_states) {
    if (child_states.empty()) {
        return STATE_NONE;
    }
    bool any_child_win = false;
    bool all_child_lose = true;
    bool any_child_lose = false;
    for (const int state : child_states) {
        if (state == STATE_WIN) {
            any_child_win = true;
        }
        if (state != STATE_LOSE) {
            all_child_lose = false;
        }
        if (state == STATE_LOSE) {
            any_child_lose = true;
        }
    }
    if (any_child_win) {
        return STATE_LOSE;
    }
    if (all_child_lose) {
        return STATE_WIN;
    }
    for (const int state : grandchild_states) {
        if (state == STATE_LOSE) {
            return STATE_EXISTS_LOSE;
        }
    }
    if (any_child_lose) {
        return STATE_EXISTS_WIN;
    }
    return STATE_NONE;
}

inline int flip_state(const int state) noexcept {
    return (state == STATE_WIN || state == STATE_LOSE) ? -state : STATE_NONE;
}

inline int state_forced(const int state) noexcept {
    return (state == STATE_WIN || state == STATE_LOSE) ? state : STATE_NONE;
}

inline std::string state_child_state(const int state) {
    if (state == STATE_EXISTS_WIN) {
        return "exists_win";
    }
    if (state == STATE_EXISTS_LOSE) {
        return "exists_lose";
    }
    return "none";
}

inline std::string state_name(const int state) {
    switch (state) {
        case STATE_WIN:
            return "必胜";
        case STATE_EXISTS_WIN:
            return "存在必胜";
        case STATE_NONE:
            return "无";
        case STATE_EXISTS_LOSE:
            return "存在必败";
        case STATE_LOSE:
            return "必败";
        default:
            return "无";
    }
}

inline double hard_score(const int state, const int mover, const int score_player,
                         const double fallback) {
    if (!state_forced(state)) {
        return fallback;
    }
    if ((mover != BLACK && mover != WHITE)
        || (score_player != BLACK && score_player != WHITE)) {
        throw std::invalid_argument("硬态评分缺少明确落子方/主评分方");
    }
    return WIN_SCORE * static_cast<double>(state)
        * (mover == score_player ? 1.0 : -1.0);
}

inline std::vector<int> pending_state(const std::vector<int>& states,
                                      const bool has_pending) {
    std::vector<int> result = states;
    if (has_pending) {
        result.push_back(STATE_NONE);
    }
    return result;
}

inline Ranked candidate_result(const int r, const int c, const double score,
                               const int state, const double fatal_ratio_value) {
    Ranked row;
    row.r = r;
    row.c = c;
    const int forced = state_forced(state);
    row.score = forced != 0 ? WIN_SCORE * static_cast<double>(forced) : score;
    row.state = state;
    row.state_name = state_name(state);
    row.child_state = state_child_state(state);
    row.forced = forced;
    row.fatal_ratio = fatal_ratio_value;
    row.score_complete = true;
    return row;
}

inline double fatal_ratio(const int n_win, const int n_lose, const int n_total) noexcept {
    if (n_total <= 0) {
        return 0.0;
    }
    return static_cast<double>(n_win - n_lose) / static_cast<double>(n_total);
}

inline std::tuple<int, double, double> pick_key(const int forced, const double ratio,
                                                const double score) {
    if (forced == 1) {
        return {3, 0.0, score};
    }
    if (forced == -1) {
        return {0, 0.0, score};
    }
    if (ratio > 0.0) {
        return {2, ratio, score};
    }
    return {1, 0.0, score};
}

inline int state_order(const int state) noexcept {
    switch (state) {
        case STATE_WIN:
            return 4;
        case STATE_EXISTS_WIN:
            return 3;
        case STATE_NONE:
            return 2;
        case STATE_EXISTS_LOSE:
            return 1;
        case STATE_LOSE:
            return 0;
        default:
            return 2;
    }
}

inline std::pair<int, double> pick_key_state(const int state, const double score) {
    return {state_order(state), score};
}

inline double weighted_average(const std::vector<std::pair<double, double>>& items) {
    double total = 0.0;
    for (const auto& [weight, value] : items) {
        (void)value;
        total += weight;
    }
    if (total <= 0.0) {
        return 0.0;
    }
    double result = 0.0;
    for (const auto& [weight, value] : items) {
        result += (weight / total) * value;
    }
    return result;
}

inline bool ranked_before(const Ranked& a, const Ranked& b) {
    return pick_key_state(a.state, a.score) > pick_key_state(b.state, b.score);
}

inline void sort_ranked(std::vector<Ranked>& ranked) {
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const Ranked& a, const Ranked& b) {
                         return ranked_before(a, b);
                     });
}

}  // namespace gomoku
