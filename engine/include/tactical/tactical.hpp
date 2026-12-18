#pragma once

#include "types.hpp"

#include <bitset>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace gomoku {

class Search;

// 攻防路线的公共表示。解杀前缀与经过复核的胜树由不同的容器持有。
// Derived only when the search closes a winning strategy. A mixed tree
// may have forced exchanges before or after a free defensive choice.
struct ProofRequirements {
    using Mask = std::bitset<SIZE*SIZE>;
    Mask replies;       // possible defender stones, never attacker stones
    Mask before_choice; // defender stones preceding a later choice
    int attacker = 0;
    bool choice = false;
    bool operator==(const ProofRequirements&) const = default;
};

struct VcfLine {
    bool free_replies = false; // no compulsory block: prove every legal reply
    std::shared_ptr<const ProofRequirements> requirements;
    // Only closed plans populate this union. Never inherit a search prefix.
    std::bitset<SIZE*SIZE> footprint;
    std::map<Point, std::shared_ptr<const VcfLine>> moves;
};
using VcfPlan = std::shared_ptr<const VcfLine>;

inline constexpr int VCT_PATH_BUDGET = 9;

// Only complete positive evidence. An absent move means the player to
// move is defending against a certified win by the other side.
struct TacticalProof {
    int winner = 0;
    std::optional<Point> move;
    VcfPlan strategy;
    int remaining = VCT_PATH_BUDGET; // at this position, before playing move
};
// Read-only, no allocation of a graph or search on a miss.
std::optional<TacticalProof> tactical_proof(const Search&, int turn,
                                            std::optional<Point> forbidden = {});

// Exact task evidence only. A relief prefix is never a winning certificate.
struct TacticalRelief {
    Point move;
    VcfPlan prefix;
    int level, remaining, baseline;
    bool extended;
};
std::vector<TacticalRelief> tactical_reliefs(const Search&, int side);
std::vector<TacticalProof> tactical_wins(const Search&, int side);
// Inspect the most recent delta only. Scores are never inferred from a seed.
struct DiscoveryStats {
    int nodes = 0, examined = 0, wins = 0, reliefs = 0;
    int resumed = 0, cached = 0, verifications = 0, remaining = 0;
    int shared_replies = 0;
    bool incomplete = false;
};
DiscoveryStats discover_tactical_proofs(Search&, Board&, int nodes = 128, int ms = 4);

struct RepairStats {
    std::bitset<SIZE*SIZE> setup_moves;
    int nodes = 0, reused = 0, repaired = 0, added_replies = 0;
};
RepairStats refresh_tactical_proofs(Search&, Board&, int turn, int nodes = 64, int ms = 4);

enum class VcfState : int {
    Risk = 0,
    Invalid = 1,
    Relief = 2,
    Win = 3,
    Incomplete = -1,
};

// 长度按己方连续冲四次数计，不含对方的堵四。
struct FourChains {
    std::map<Point, int> lengths;
    bool complete = true;
    VcfState state = VcfState::Invalid;
};

// Recover legal tactical continuations before declaring an empty defense.
void recover_defenses(Search&, Board&, int player, const std::string& reason,
                      WeightedPoints& points);

// 统一威胁查询。每个已完成的起手独立保存，截断的起手不进入策略树。
struct VctResult {
    VcfState state = VcfState::Incomplete;
    std::map<Point, VcfState> starts;
    VcfPlan strategy;
    VcfPlan relief_prefix;
    int derived_threes = 0, paid_threes = 0, relief_nodes = 0, wins_after_relief = 0;
    bool proof_incomplete = false;
    int setup43 = 0, setup33 = 0, setup_replies = 0, shared_replies = 0;
    int numbered_nodes = 0;
    int resume_hits = 0;
    int exchange_hits = 0, three_to_four = 0, three_to_three = 0;
    // 首轮较窄搜索的证据只用于候选和解杀前缀，不作为扩展搜索的精确四态。
    std::map<Point,VcfState> initial_starts;
    int nodes = 0, attacks = 0, replies = 0, counters = 0, depth = 0;
    int cache_hits = 0, local_hits = 0, bf_checks = 0, bf_skipped = 0, bf_three_links = 0, counter_wins = 0;
    // 先前未命中当前防点，因后续胜线补查的反冲及其实际降级次数。
    int mirror_checks = 0, mirror_refutations = 0;
    int proof_hits = 0, proof_searches = 0;
    int forced_line_hits = 0; // exact positive suffixes from the shared threat graph
    int no_win_hits = 0;
    int alpha_cuts = 0, beta_cuts = 0, bound_hits = 0;
    double elapsed_ms = 0;
};
VctResult vct_search(Search&, Board&, int player, int node_limit = 4096,
                     int time_ms = 100, std::optional<Point> forbidden = {},
                     int active_threes = VCT_PATH_BUDGET, bool reuse = true, int minimum_level = 2);

// 根层或提供 plan 的深推调用在防守档检验 VCF/B(F)，纯棋型查询跳过。
// 返回 (reason, weighted_points)；无战术命中时 reason 为空字符串 ""、points 为空。
// points 保留候选顺序：成五/VCF/双三按位图行优先顺序；防守档按 priority 稳定排序。
std::pair<std::string, WeightedPoints> tactical_candidates(
    Search& search, Board& board, int player, bool root = false, VcfPlan* plan = nullptr,
    FourChains* chains = nullptr);

// 普通根候选全部硬败时才补查。已有 ECD 结果的根直接复用 chains。
std::optional<Point> collect_four_chains(Search& search, Board& board, int player,
                                         FourChains& chains);
std::optional<Point> forcing_fallback(Search& search, Board& board, int player,
                                      std::optional<Point> forbidden, const FourChains& chains);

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
