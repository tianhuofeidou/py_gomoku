#include "leaf/leaf.hpp"

#include "state/state.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace gomoku {
namespace {

thread_local LeafEvalStats g_stats;
constexpr double kWinScore = 1000.0;
constexpr double kKillWin = 920.0;
constexpr double kKillStrong = 850.0;
constexpr double kKillStrongOpponent = -700.0;
constexpr double kKillWeak = 650.0;
constexpr double kKillWeakOpponent = -500.0;
constexpr double kKillWinOpponent = -920.0;
constexpr double kHighThreat = 160.0;
constexpr double kTaxR = 0.05;
constexpr double kTaxS = 500.0;

double sum_support(const std::unordered_map<Point, LeafPointValue, LeafPointHash>& points) {
    double total = 0.0;
    for (const auto& [point, value] : points) {
        (void)point;
        total += value.support;
    }
    return total;
}

double sum_points(const std::unordered_map<Point, LeafPointValue, LeafPointHash>& points) {
    double total = 0.0;
    for (const auto& [point, value] : points) {
        (void)point;
        if (value.subclass >= 0 && value.subclass < static_cast<int>(LEAF_SUPPORT_VALUE.size())) {
            total += LEAF_SUPPORT_VALUE[static_cast<std::size_t>(value.subclass)];
        }
    }
    return total;
}

double top_value(const LeafSideFeatures& side) {
    double top = 0.0;
    for (std::size_t i = 0; i < side.ordinary_counts.size(); ++i) {
        if (side.ordinary_counts[i] != 0) {
            top = std::max(top, LEAF_SUB_VALUE[i + 5]);
        }
    }
    return top;
}

} // namespace

LeafEvalStats& leaf_eval_stats() noexcept { return g_stats; }

void reset_leaf_eval_stats() noexcept { g_stats = {}; }

double leaf_compress(const double diff) {
    const double magnitude = std::abs(diff);
    const double value = kTaxR * magnitude
        + (1.0 - kTaxR) * kTaxS * (1.0 - std::exp(-magnitude / kTaxS));
    return diff < 0.0 ? -value : value;
}

double leaf_threat_discount_loss(const double score) {
    if (score >= kHighThreat) {
        return 0.0;
    }
    return 0.5 * score * (1.0 - (score / kHighThreat) * (score / kHighThreat));
}

double leaf_static_score(const LeafFeatures& features, const int player, const int turn) {
    const auto& mine = features.mine;
    const auto& opponent = features.opponent;
    if (mine.kill_tier == 3) return kKillWin;
    if (opponent.kill_tier == 3) return kKillWinOpponent;
    if (mine.kill_tier == 2) return kKillStrong;
    if (opponent.kill_tier == 2) return kKillStrongOpponent;
    if (mine.kill_tier == 1) return kKillWeak;
    if (opponent.kill_tier == 1) return kKillWeakOpponent;

    const bool known_turn = turn == BLACK || turn == WHITE;
    const bool contested = known_turn && !mine.threats.empty() && !opponent.threats.empty();
    if (!contested) {
        double tempo = 0.0;
        if (known_turn) {
            const double top = turn == player ? top_value(mine) : top_value(opponent);
            tempo = 100.0 * (top / 325.0) * (top / 325.0);
            if (turn != player) tempo = -tempo;
        }
        return leaf_compress(mine.base_total - opponent.base_total
            + sum_support(mine.threats) - sum_support(opponent.threats) + tempo);
    }

    // 共同威胁：只让实际行棋方计入共同点；等待方独立点逐点折价。
    const auto& active = turn == player ? mine : opponent;
    const auto& waiting = turn == player ? opponent : mine;
    double active_base = sum_points(active.threats);
    double waiting_independent = 0.0;
    double waiting_loss = 0.0;
    for (const auto& [point, value] : waiting.threats) {
        if (active.threats.find(point) != active.threats.end()) continue;
        const double raw = (value.subclass >= 0
            && value.subclass < static_cast<int>(LEAF_SUPPORT_VALUE.size())
            ? LEAF_SUPPORT_VALUE[static_cast<std::size_t>(value.subclass)] : 0.0)
            + value.support;
        waiting_independent += raw;
        waiting_loss += leaf_threat_discount_loss(raw);
    }
    const double active_support = sum_support(active.threats);
    // waiting 表中的折价只适用于其独立威胁；共同点已由活跃方计入。
    const double diff = active_base + active_support - waiting_independent;
    const double sign = turn == player ? 1.0 : -1.0;
    return leaf_compress(sign * (diff + waiting_loss));
}

LeafFeatures leaf_features(Search& search, const Board& board, const int player) {
    LeafFeatures features;
    if (player != BLACK && player != WHITE) {
        return features;
    }
    if (search.tactical_bits(player, Search::Tactical::Five).any()) {
        features.mine.kill_tier = 3;
        return features;
    }

    auto build_side = [&](const int side, LeafSideFeatures& result) {
        const auto& counts = search.subclass_counts(side);
        std::array<int, 12> ordinary{};
        double total = 0.0;
        for (int grade = 5; grade <= 16; ++grade) {
            ordinary[static_cast<std::size_t>(grade - 5)] = counts[grade];
            total += static_cast<double>(counts[grade])
                * LEAF_SUPPORT_VALUE[static_cast<std::size_t>(grade)];
        }

        const auto five = search.tactical_bits(side, Search::Tactical::Five);
        const auto d33 = search.tactical_bits(side, Search::Tactical::D33);
        auto vcf = search.tactical_bits(side, Search::Tactical::Vcf);
        int tier = five.any() ? 3 : (d33.any() ? 1 : 0);
        if (vcf.any() && (counts[3] == 0 || counts[1] != 0 || counts[2] != 0)) {
            tier = std::max(tier, 2);
        }

        std::unordered_map<int, int> downgraded;
        if (counts[3] != 0) {
            for (int index = 0; index < Search::cell_count; ++index) {
                if (!vcf.test(static_cast<std::size_t>(index))) continue;
                const int r = index / SIZE;
                const int c = index % SIZE;
                if (search.state(side)[r][c] != 3) continue;
                const int grade = search.decision_subclass(board, r, c, side, 3);
                if (grade == 3) {
                    tier = std::max(tier, 2);
                } else {
                    downgraded[index] = grade;
                    if (grade >= 0
                        && grade < static_cast<int>(LEAF_SUPPORT_VALUE.size())) {
                        total += LEAF_SUPPORT_VALUE[static_cast<std::size_t>(grade)];
                    }
                    if (grade >= 5 && grade <= 16) {
                        ordinary[static_cast<std::size_t>(grade - 5)] += 1;
                    }
                }
            }
        }

        result.kill_tier = tier;
        result.base_total = total;
        result.ordinary_counts = ordinary;

        bool has_ordinary_threats = false;
        for (std::size_t i = 0; i < 8; ++i) {
            if (ordinary[i] != 0) {
                has_ordinary_threats = true;
                break;
            }
        }
        if (!has_ordinary_threats) return;

        std::unordered_map<int, Search::Bits> threat_sources;
        for (const Point& point : search.ordinary_points(board, side)) {
            const int index = point.first * SIZE + point.second;
            int grade = search.state(side)[point.first][point.second];
            if (auto it = downgraded.find(index); it != downgraded.end()) {
                grade = it->second;
            }
            if (grade >= 5 && grade <= 12) {
                threat_sources[index] = search.threat_source(side, index, grade);
            }
        }
        for (const auto& [index, source] : threat_sources) {
            const int r = index / SIZE;
            const int c = index % SIZE;
            double bonus = 0.0;
            for (int i = std::max(0, r - 2); i < std::min(SIZE, r + 3); ++i) {
                for (int j = std::max(0, c - 2); j < std::min(SIZE, c + 3); ++j) {
                    const int dr = i - r;
                    const int dc = j - c;
                    const int distance = std::max(std::abs(dr), std::abs(dc));
                    if (distance == 0 || board[i][j] != EMPTY) continue;
                    const int neighbor_index = i * SIZE + j;
                    if (source.any()) {
                        if (auto it = threat_sources.find(neighbor_index);
                            it != threat_sources.end() && it->second == source) {
                            continue;
                        }
                    }
                    int grade = search.state(side)[i][j];
                    if (auto it = downgraded.find(neighbor_index); it != downgraded.end()) {
                        grade = it->second;
                    }
                    if (grade >= 0
                        && grade < static_cast<int>(LEAF_SUPPORT_VALUE.size())) {
                        bonus += LEAF_SUPPORT_VALUE[static_cast<std::size_t>(grade)]
                            * (distance == 1 ? 0.4 : 0.2);
                    }
                }
            }
            int own_grade = search.state(side)[r][c];
            if (auto it = downgraded.find(index); it != downgraded.end()) {
                own_grade = it->second;
            }
            result.threats[Point{r, c}] = LeafPointValue{own_grade, bonus};
        }
    };

    build_side(player, features.mine);
    build_side(3 - player, features.opponent);
    return features;
}

double leaf_score(Search& search, Board& board, const int player, const int turn) {
    return leaf_static_score(leaf_features(search, board, player), player, turn);
}

double leaf_score(Search& search, Board& board, const int player, const int turn,
                  const std::string& status) {
    if (status == "win") return kWinScore;
    if (status == "lose") return -kWinScore;
    ++g_stats.total;
    ++g_stats.heuristic;
    g_stats.reason = "纯算法";
    return leaf_score(search, board, player, turn);
}

} // namespace gomoku
