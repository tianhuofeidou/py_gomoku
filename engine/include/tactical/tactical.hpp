#pragma once

#include "types.hpp"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace gomoku {

class Search;

// 只保存解杀前缀。空后继表示本手之后恢复正常选点。
struct VcfLine {
    std::map<Point, std::shared_ptr<const VcfLine>> moves;
};
using VcfPlan = std::shared_ptr<const VcfLine>;

// 战术候选入口：对应 gomoku/core/search.py Search.tactical_candidates。
// 返回 (reason, weighted_points)；无战术命中时 reason 为空字符串 ""、points 为空。
// points 保留候选顺序：成五/VCF/双三按位图行优先顺序；防守档按 priority 稳定排序。
std::pair<std::string, WeightedPoints> tactical_candidates(
    Search& search, Board& board, int player, bool root = false, VcfPlan* plan = nullptr);

// 强制连续冲四证明：对应 Search._vcf_proof。
// 找到一条胜线返回起手点，否则返回 nullopt；所有模拟必须经 journal 完整回滚。
std::optional<Point> vcf_proof(Search& search, Board& board, int player);

// 四三反四检测：对应 Search._d34_is_defensible。
// 只临时落子并在返回前恢复棋盘，不写状态表/计数/位图。
bool d34_is_defensible(Search& search, Board& board, int r, int c, int player);

// 防守候选带权列表：对应 Search._defense_candidates。
// is_kill=true 时中心 100、端点/缝 80；is_kill=false 时中心 60、端点/缝 60。
// priorities 非空时记录各点来源优先级（0 复合杀中心、1 缝、2 其他），用于复合防守合并。
WeightedPoints defense_candidates(
    Search& search, Board& board, int r, int c,
    bool is_kill = true, int player = BLACK,
    std::map<Point, int>* priorities = nullptr);

// 无共同防点时的合法败势兜底：对应 Search._defense_fallback。
// reason=="opp-vcf" 取对方状态表 (1,2,3)，否则取 (4)；再退化为行优先首个空点。
std::optional<Point> defense_fallback(
    const Search& search, const Board& board,
    int player, const std::string& reason);

// 含四子类：0成五/1活四/2双眠四/3四三/5-8 单眠四（A1 系）。
bool is_four_grade(int subclass) noexcept;

} // namespace gomoku
