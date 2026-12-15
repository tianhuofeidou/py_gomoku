#pragma once

#include "state/state.hpp"
#include "types.hpp"

#include <array>
#include <utility>
#include <vector>

namespace gomoku {

// 普通候选池上限；根层与内部共用，战术候选不受此限制。
inline constexpr int ORDINARY_CANDIDATE_LIMIT = 4;

// 对应 ordinary_selector.py::_side_scores 的单侧结果。
// grades 中 17 表示该坐标不在本侧普通集合（与 Python 字典缺失的 .get(i, 17) 等价）。
struct OrdinarySideScores {
    std::array<int, SIZE * SIZE> grades{};
    std::array<int, SIZE * SIZE> scores{};
    Search::Bits weak{};

    OrdinarySideScores();
};

// 对应 ordinary_selector.py::_ranked 产出的单条记录（已按 Python 排序顺序排列）。
struct OrdinaryRanked {
    int r = 0;
    int c = 0;
    int index = 0;
    int side = 0;       // 强侧角色（player 或 3-player），参与去重签名
    double score = 0.0; // 正叫权分（未应用 max(1.0, ...) 边权下限）
};

// 显式移植 ordinary_selector.py 的各个纯步骤，便于集成测试与核对。
OrdinarySideScores ordinary_side_scores(Search& search, const Board& board, int side);
double ordinary_bid(int attack_score, int defend_score, bool both_threats);
int ordinary_sparse_tie(int index, const Search::Bits& weak);
std::vector<OrdinaryRanked> ordinary_ranked(Search& search, const Board& board, int player);

// ordinary_selector.py::select_candidates：五档叫权、强侧签名去重、最多 4 点、
// 边权下限 1.0。只读 Search 当前增量状态和棋盘，不落子、不写表。
WeightedPoints ordinary_select_candidates(Search& search, Board& board, int player);

// 本模块对外主入口（search.py::_ordinary_candidates 的 with_score=True 形态）。
WeightedPoints ordinary_candidates(Search& search, Board& board, int player);

// search.py::_fallback_by_count 的可选输入，保留同名参数语义。
struct OrdinaryFallbackOptions {
    // 对应 Python prescored[player]；下标 player - 1（0=BLACK, 1=WHITE），
    // 每个 vector 保持调用方给定顺序（对应 dict.items()），空指针表示未启用。
    const std::array<std::vector<std::pair<Point, double>>, 2>* prescored = nullptr;
    // 对应 symmetries 参数；空指针时本函数重新调用 board_symmetries。
    const std::vector<Search::Symmetry>* symmetries = nullptr;
    // 对应 dedup_cache 参数；空指针时每次重新计算签名。
    Search::DedupCache* dedup_cache = nullptr;
};

// search.py::_fallback_by_count 的带权形态（等价 with_score=True）。
// 攻击列表使用 player 的状态表与 attack/dual 模式；防守列表使用对方状态表与
// defend/dual 模式，并排除已入选的攻击坐标。公开路径中普通选点不调用本兜底。
WeightedPoints ordinary_fallback_by_count(Search& search, Board& board, int attack_n,
                                          int defend_n, int player,
                                          const OrdinaryFallbackOptions& options);
WeightedPoints ordinary_fallback_by_count(Search& search, Board& board, int attack_n,
                                          int defend_n, int player = WHITE);

} // namespace gomoku
