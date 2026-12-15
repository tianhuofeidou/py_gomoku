#pragma once

#include "types.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace gomoku {

class Search;

// 叶子评分只读 Search 的当前增量状态；落子和 journal 回滚由调用方负责。
// turn 为实际下一手方（BLACK/WHITE）；EMPTY 表示旧诊断兼容口径：不加先手分。
struct LeafEvalStats {
    std::size_t total = 0;
    std::size_t heuristic = 0;
    std::size_t tactical_cutoffs = 0;
    std::size_t tactical_probe_moves = 0;
    std::string reason;
};

struct LeafPointValue {
    int subclass = 17;
    double support = 0.0;
};

struct LeafPointHash {
    std::size_t operator()(const Point& point) const noexcept {
        return (static_cast<std::size_t>(static_cast<unsigned>(point.first)) << 8U)
             ^ static_cast<std::size_t>(static_cast<unsigned>(point.second));
    }
};

struct LeafSideFeatures {
    int kill_tier = 0; // 0 无，1 弱必杀，2 强必杀，3 已成五
    double base_total = 0.0;
    std::array<int, 12> ordinary_counts{}; // 子类5..16
    std::unordered_map<Point, LeafPointValue, LeafPointHash> threats;
};

struct LeafFeatures {
    LeafSideFeatures mine;
    LeafSideFeatures opponent;
};

inline constexpr std::array<double, 18> LEAF_SUB_VALUE = {
    0, 0, 0, 0, 0, 325, 275, 230, 185, 275, 230, 170, 115, 90, 67.5, 45, 22.5, 0
};
inline constexpr std::array<double, 18> LEAF_SUPPORT_VALUE = {
    0, 0, 0, 0, 0, 320, 220, 140, 80, 320, 220, 140, 80, 140, 80, 40, 0, 0
};

// 从 Search 和当前 Board 读取静态叶子依赖的特征。具体实现应只查询状态表，
// 对原始四三使用 Search 的正式降级判据，不写入状态表/计数/战术位图。
LeafFeatures leaf_features(Search&, const Board&, int player);

// 兼容旧参数：status 为 "win"/"lose" 时返回终局常量，否则执行 stale 静态评分。
// turn 可为 EMPTY，禁据历史分支或候选池猜测。
double leaf_score(Search&, Board&, int player, int turn);
double leaf_score(Search&, Board&, int player, int turn, const std::string& status);

double leaf_compress(double diff);
double leaf_threat_discount_loss(double score);
double leaf_static_score(const LeafFeatures&, int player, int turn);
LeafEvalStats& leaf_eval_stats() noexcept;
void reset_leaf_eval_stats() noexcept;

} // namespace gomoku
