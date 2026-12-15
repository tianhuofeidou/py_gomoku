#include "ordinary/ordinary.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <span>
#include <utility>
#include <vector>

namespace gomoku {
namespace {

struct RingEntry {
    std::array<int, 8> near{};
    int near_count = 0;
    std::array<int, 16> far{};
    int far_count = 0;
    Search::Bits near_mask{};
    Search::Bits far_mask{};
};

// 预计算每个格点的切比雪夫一格/两格邻域，顺序与 Python _rings 的行优先遍历一致。
const std::array<RingEntry, SIZE * SIZE>& ring_table() {
    static const std::array<RingEntry, SIZE * SIZE> table = [] {
        std::array<RingEntry, SIZE * SIZE> entries{};
        for (int r = 0; r < SIZE; ++r) {
            for (int c = 0; c < SIZE; ++c) {
                RingEntry& entry = entries[static_cast<std::size_t>(r * SIZE + c)];
                for (int i = std::max(0, r - 2); i < std::min(SIZE, r + 3); ++i) {
                    for (int j = std::max(0, c - 2); j < std::min(SIZE, c + 3); ++j) {
                        const int distance = std::max(std::abs(i - r), std::abs(j - c));
                        if (distance == 0) continue;
                        const int index = i * SIZE + j;
                        if (distance == 1) {
                            entry.near[static_cast<std::size_t>(entry.near_count++)] = index;
                            entry.near_mask.set(static_cast<std::size_t>(index));
                        } else {
                            entry.far[static_cast<std::size_t>(entry.far_count++)] = index;
                            entry.far_mask.set(static_cast<std::size_t>(index));
                        }
                    }
                }
            }
        }
        return entries;
    }();
    return table;
}

struct RankedKey {
    double neg_score = 0.0;
    int tie = 0;
    int index = 0;
    int side = 0;
};

bool ranked_key_less(const RankedKey& a, const RankedKey& b) {
    if (a.neg_score < b.neg_score) return true;
    if (b.neg_score < a.neg_score) return false;
    if (a.tie != b.tie) return a.tie < b.tie;
    if (a.index != b.index) return a.index < b.index;
    return a.side < b.side;
}

} // namespace

OrdinarySideScores::OrdinarySideScores() {
    grades.fill(17);
    scores.fill(0);
}

OrdinarySideScores ordinary_side_scores(Search& search, const Board& board, int side) {
    OrdinarySideScores result;
    const Search::Table& table = search.state(side);
    std::array<Search::Bits, SIZE * SIZE> sources{};

    for (const auto& [r, c] : search.ordinary_points(board, side)) {
        int grade = table[r][c];
        if (grade == 3) {
            grade = search.decision_subclass(board, r, c, side, grade);
        }
        if (grade < 5 || grade > 16) continue;

        const int index = r * SIZE + c;
        result.grades[static_cast<std::size_t>(index)] = grade;
        if (grade == 16) {
            result.weak.set(static_cast<std::size_t>(index));
        } else if (grade <= 12) {
            sources[static_cast<std::size_t>(index)] = search.threat_source(side, index, grade);
        }
    }

    const auto& rings = ring_table();
    for (int index = 0; index < SIZE * SIZE; ++index) {
        const int grade = result.grades[static_cast<std::size_t>(index)];
        if (grade == 17) continue;
        if (grade == 16) continue;

        const int base = ORDINARY_VALUES[static_cast<std::size_t>(grade)];
        result.scores[static_cast<std::size_t>(index)] += base;
        const Search::Bits& source = sources[static_cast<std::size_t>(index)];
        const RingEntry& ring = rings[static_cast<std::size_t>(index)];
        // 基础分均为 10 的倍数：unit = 30%，一格取 2*unit=60%，两格取 unit=30%。
        const int unit = base * 3 / 10;
        for (int k = 0; k < ring.near_count; ++k) {
            const int j = ring.near[static_cast<std::size_t>(k)];
            if (source.none() || sources[static_cast<std::size_t>(j)] != source) {
                result.scores[static_cast<std::size_t>(j)] += 2 * unit;
            }
        }
        for (int k = 0; k < ring.far_count; ++k) {
            const int j = ring.far[static_cast<std::size_t>(k)];
            if (source.none() || sources[static_cast<std::size_t>(j)] != source) {
                result.scores[static_cast<std::size_t>(j)] += unit;
            }
        }
    }
    return result;
}

double ordinary_bid(int attack_score, int defend_score, bool both_threats) {
    const int high = attack_score >= defend_score ? attack_score : defend_score;
    const int low = attack_score >= defend_score ? defend_score : attack_score;
    return (2 * high + (both_threats ? low : 0)) / 20.0;
}

int ordinary_sparse_tie(int index, const Search::Bits& weak) {
    const RingEntry& ring = ring_table()[static_cast<std::size_t>(index)];
    const int near_count = static_cast<int>((ring.near_mask & weak).count());
    const int far_count = static_cast<int>((ring.far_mask & weak).count());
    return 2 * near_count + far_count;
}

std::vector<OrdinaryRanked> ordinary_ranked(Search& search, const Board& board, int player) {
    const OrdinarySideScores attack = ordinary_side_scores(search, board, player);
    const OrdinarySideScores defend = ordinary_side_scores(search, board, 3 - player);
    const int attack_gear = search.ordinary_gear(player);
    const int attack_tenths = BID_TENTHS[static_cast<std::size_t>(attack_gear - 1)];
    const int defend_tenths = 20 - attack_tenths;

    std::vector<RankedKey> high;
    std::vector<RankedKey> low;
    high.reserve(SIZE * SIZE);
    low.reserve(SIZE * SIZE);

    for (int index = 0; index < SIZE * SIZE; ++index) {
        const std::size_t slot = static_cast<std::size_t>(index);
        const int g = attack.grades[slot];
        const int h = defend.grades[slot];
        if (g == 17 && h == 17) continue;

        const int a = g != 17 ? attack.scores[slot] * attack_tenths : 0;
        const int d = h != 17 ? defend.scores[slot] * defend_tenths : 0;
        const double score = ordinary_bid(a, d, g <= 12 && h <= 12);
        const int side = a >= d ? player : 3 - player;

        if (g <= 15 || h <= 15) {
            high.push_back(RankedKey{-score, 0, index, side});
        } else {
            const int tie_a = g != 17 ? ordinary_sparse_tie(index, attack.weak) : 0;
            const int tie_d = h != 17 ? ordinary_sparse_tie(index, defend.weak) : 0;
            const int tie = std::max(tie_a, tie_d);
            low.push_back(RankedKey{-score, -tie, index, side});
        }
    }

    std::sort(high.begin(), high.end(), ranked_key_less);
    std::sort(low.begin(), low.end(), ranked_key_less);

    std::vector<OrdinaryRanked> output;
    output.reserve(high.size() + low.size());
    for (const RankedKey& item : high) {
        output.push_back(OrdinaryRanked{
            item.index / SIZE,
            item.index % SIZE,
            item.index,
            item.side,
            -item.neg_score,
        });
    }
    for (const RankedKey& item : low) {
        output.push_back(OrdinaryRanked{
            item.index / SIZE,
            item.index % SIZE,
            item.index,
            item.side,
            -item.neg_score,
        });
    }
    return output;
}

WeightedPoints ordinary_select_candidates(Search& search, Board& board, int player) {
    const std::vector<Search::Symmetry> syms = search.board_symmetries(board);
    const std::span<const Search::Symmetry> syms_span(syms);

    struct SeenSignature {
        int side;
        Search::DedupSignature signature;
    };
    std::vector<SeenSignature> seen;
    WeightedPoints selected;

    for (const OrdinaryRanked& entry : ordinary_ranked(search, board, player)) {
        Search::DedupSignature signature =
            search.dedup_sig(board, syms_span, entry.r, entry.c, entry.side);
        bool duplicate = false;
        for (const SeenSignature& existing : seen) {
            if (existing.side == entry.side && existing.signature == signature) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) continue;

        seen.push_back(SeenSignature{entry.side, std::move(signature)});
        selected.push_back(WeightedPoints::value_type{
            Point{entry.r, entry.c},
            std::max(1.0, entry.score),
        });
        if (static_cast<int>(selected.size()) == ORDINARY_CANDIDATE_LIMIT) break;
    }
    return selected;
}

WeightedPoints ordinary_candidates(Search& search, Board& board, int player) {
    return ordinary_select_candidates(search, board, player);
}

WeightedPoints ordinary_fallback_by_count(Search& search, Board& board, int attack_n,
                                          int defend_n, int player,
                                          const OrdinaryFallbackOptions& options) {
    const std::vector<Search::Symmetry> computed_syms =
        options.symmetries != nullptr ? std::vector<Search::Symmetry>{}
                                      : search.board_symmetries(board);
    const std::span<const Search::Symmetry> syms_span =
        options.symmetries != nullptr
            ? std::span<const Search::Symmetry>(*options.symmetries)
            : std::span<const Search::Symmetry>(computed_syms);

    auto top_points = [&](int side, int n, Search::ScoreMode mode,
                          const std::vector<Point>& exclude) -> WeightedPoints {
        if (n <= 0) return {};

        std::vector<std::pair<Point, double>> ranked;
        if (options.prescored != nullptr) {
            const auto& source = (*options.prescored)[static_cast<std::size_t>(side - 1)];
            ranked.assign(source.begin(), source.end());
        } else {
            for (int r = 0; r < SIZE; ++r) {
                for (int c = 0; c < SIZE; ++c) {
                    if (board[r][c] != EMPTY) continue;
                    const Point point{r, c};
                    if (std::find(exclude.begin(), exclude.end(), point) != exclude.end()) {
                        continue;
                    }
                    const int grade = search.subclass(side, r, c);
                    const int parent = SUBCLASS_PARENT[static_cast<std::size_t>(grade)];
                    if (parent != THREAT && parent != POTEN) continue;
                    const Search::ScoreMode chosen_mode =
                        search.dual_score(board, r, c) > 0.0 ? Search::ScoreMode::Dual : mode;
                    const double score = search.candidate_score(board, r, c, side, chosen_mode);
                    ranked.emplace_back(point, score);
                }
            }
            std::stable_sort(ranked.begin(), ranked.end(),
                             [](const auto& a, const auto& b) { return a.second > b.second; });
        }

        WeightedPoints chosen;
        std::vector<Search::DedupSignature> seen;
        for (const auto& [point, score] : ranked) {
            if (options.prescored != nullptr) {
                if (std::find(exclude.begin(), exclude.end(), point) != exclude.end()) continue;
                const int grade = search.subclass(side, point.first, point.second);
                const int parent = SUBCLASS_PARENT[static_cast<std::size_t>(grade)];
                if (parent != THREAT && parent != POTEN) continue;
            }
            Search::DedupSignature signature = search.cached_dedup_sig(
                board, syms_span, point.first, point.second, side, options.dedup_cache);
            bool duplicate = false;
            for (const Search::DedupSignature& existing : seen) {
                if (existing == signature) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) continue;
            seen.push_back(std::move(signature));
            chosen.push_back(WeightedPoints::value_type{point, score});
            if (static_cast<int>(chosen.size()) >= n) break;
        }
        return chosen;
    };

    const int attack_player = player == WHITE ? WHITE : BLACK;
    const int defend_player = 3 - attack_player;
    WeightedPoints attack = top_points(attack_player, attack_n, Search::ScoreMode::Attack, {});
    std::vector<Point> used;
    used.reserve(attack.size());
    for (const auto& item : attack) used.push_back(item.first);
    WeightedPoints defend = top_points(defend_player, defend_n, Search::ScoreMode::Defend, used);
    attack.insert(attack.end(), defend.begin(), defend.end());
    return attack;
}

WeightedPoints ordinary_fallback_by_count(Search& search, Board& board, int attack_n,
                                          int defend_n, int player) {
    return ordinary_fallback_by_count(search, board, attack_n, defend_n, player,
                                      OrdinaryFallbackOptions{});
}

} // namespace gomoku
