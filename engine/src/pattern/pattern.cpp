#include "pattern/pattern.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gomoku {
namespace {

enum class CellState {
    Stone,
    Open,
    Close,
};

bool in_board(int r, int c) {
    return r >= 0 && r < SIZE && c >= 0 && c < SIZE;
}

// assumed_base 只用于把“视为已落子”的基子补进棋盘读取结果；
// Python 的 analyze_direction/_eval 调用方会先把基子写入棋盘，这里用只读覆盖保持等价。
CellState cell_state(const Board& board, int r, int c, int player,
                     const Point* assumed_base) {
    if (!in_board(r, c)) return CellState::Close;
    int value = board[r][c];
    if (assumed_base != nullptr && r == assumed_base->first && c == assumed_base->second) {
        value = player;
    }
    if (value == player) return CellState::Stone;
    if (value == EMPTY) return CellState::Open;
    return CellState::Close;
}

ScanResult scan_two_impl(const Board& board, int r, int c, int player,
                         int dr, int dc, const Point* assumed_base) {
    int stones = 1;
    int l_gap_count = 0;
    int r_gap_count = 0;
    int l_gap_location = 0;
    int r_gap_location = 0;
    int l_contig = 0;
    int r_contig = 0;
    bool l_gap_seen = false;
    bool r_gap_seen = false;

    int i = 1;
    bool r_bull = true;
    bool l_bull = true;
    bool r_gap = false;
    bool l_gap = false;
    PatternEdge l_edge{0, 0};
    PatternEdge r_edge{0, 0};

    while (r_bull || l_bull) {
        const int rr = r + i * dr;
        const int cr = c + i * dc;
        const int rl = r - i * dr;
        const int cl = c - i * dc;

        // 向右/正向扫描。
        if (r_bull && r_gap_count < 2) {
            const CellState st = cell_state(board, rr, cr, player, assumed_base);
            if (st == CellState::Stone) {
                stones += 1;
                if (!r_gap_seen) r_contig += 1;
                if (r_gap) {
                    r_gap_count += 1;
                    if (r_gap_location == 0) r_gap_location = i - 1;
                    r_gap = false;
                    // 4连截断：连续段（两侧缝前子 + 落点）已 >=4 时，
                    // 缝外侧子不再并入本段，避免把活四误判成带缝眠四。
                    if (r_gap_count >= 2 || (l_contig + r_contig + 1 >= 4)) {
                        r_edge = PatternEdge{i - 1, 4};
                        if (r_gap_count >= 2) {
                            r_gap_count = 1;
                        } else {
                            r_gap_count = 0;
                            r_gap_location = 0;
                        }
                        stones -= 1;
                        r_bull = false;
                    }
                }
            } else if (st == CellState::Open) {
                if (r_gap) {
                    // 双空！看第三个位置区分端1(__) / 端5(__x)。
                    const CellState st2 = cell_state(
                        board, r + (i + 1) * dr, c + (i + 1) * dc, player, assumed_base);
                    r_bull = false;
                    r_edge = PatternEdge{i - 1, st2 == CellState::Stone ? 5 : 1};
                } else {
                    r_gap = true;
                    r_gap_seen = true;
                }
            } else {
                r_bull = false;
                if (r_gap) {
                    r_edge = PatternEdge{i - 1, 3};
                } else {
                    r_edge = PatternEdge{i, 2};
                }
            }
        }

        // 向左/反向扫描。
        if (l_bull && l_gap_count < 2) {
            const CellState st = cell_state(board, rl, cl, player, assumed_base);
            if (st == CellState::Stone) {
                stones += 1;
                if (!l_gap_seen) l_contig += 1;
                if (l_gap) {
                    l_gap_count += 1;
                    if (l_gap_location == 0) l_gap_location = i - 1;
                    l_gap = false;
                    // 与右侧完全对称。
                    if (l_gap_count >= 2 || (l_contig + r_contig + 1 >= 4)) {
                        l_edge = PatternEdge{i - 1, 4};
                        if (l_gap_count >= 2) {
                            l_gap_count = 1;
                        } else {
                            l_gap_count = 0;
                            l_gap_location = 0;
                        }
                        stones -= 1;
                        l_bull = false;
                    }
                }
            } else if (st == CellState::Open) {
                if (l_gap) {
                    const CellState st2 = cell_state(
                        board, r - (i + 1) * dr, c - (i + 1) * dc, player, assumed_base);
                    l_bull = false;
                    l_edge = PatternEdge{i - 1, st2 == CellState::Stone ? 5 : 1};
                } else {
                    l_gap = true;
                    l_gap_seen = true;
                }
            } else {
                l_bull = false;
                if (l_gap) {
                    l_edge = PatternEdge{i - 1, 3};
                } else {
                    l_edge = PatternEdge{i, 2};
                }
            }
        }

        i += 1;
    }

    // 短侧可能先计入跨缝子，长侧随后才补齐连续四/五，错过扫描中的 4 连截断。
    // 收尾优先保留基子所在连续段：连续四按紧邻两端判活四/眠四，连续五即成五。
    const int contiguous = l_contig + r_contig + 1;
    if (contiguous >= 4 && (l_gap_count != 0 || r_gap_count != 0)) {
        stones = contiguous;
        if (l_gap_count != 0) l_edge = PatternEdge{l_contig + 1, 4};
        if (r_gap_count != 0) r_edge = PatternEdge{r_contig + 1, 4};
        l_gap_count = 0;
        r_gap_count = 0;
        l_gap_location = 0;
        r_gap_location = 0;
    }

    ScanResult out;
    out.stones = stones;
    out.l_gap = l_gap_count;
    out.r_gap = r_gap_count;
    out.l_gap_locations = l_gap_location;
    out.r_gap_locations = r_gap_location;
    out.l_edge = l_edge;
    out.r_edge = r_edge;
    return out;
}

std::vector<Point> five_points_in_direction_impl(const Board& board, int r, int c,
                                                 int player, int dr, int dc) {
    std::vector<Point> out;
    for (int start = -4; start <= 0; ++start) {
        std::array<Point, 5> cells{};
        bool valid = true;
        for (int k = 0; k < 5; ++k) {
            const int rr = r + (start + k) * dr;
            const int cc = c + (start + k) * dc;
            if (!in_board(rr, cc)) {
                valid = false;
                break;
            }
            cells[static_cast<std::size_t>(k)] = Point{rr, cc};
        }
        if (!valid) continue;

        int player_count = 0;
        int empty_count = 0;
        Point empty_point{-1, -1};
        for (const auto& cell : cells) {
            int value = board[cell.first][cell.second];
            if (cell.first == r && cell.second == c) value = player;
            if (value == player) {
                ++player_count;
            } else if (value == EMPTY) {
                ++empty_count;
                empty_point = cell;
            }
        }
        if (player_count == 4 && empty_count == 1) {
            if (std::find(out.begin(), out.end(), empty_point) == out.end()) {
                out.push_back(empty_point);
            }
        }
    }
    return out;
}

} // namespace

PatternAnalyzer::PatternAnalyzer(bool use_subclass_value)
    : use_subclass(use_subclass_value) {
    _build_subclass_table();
}

void PatternAnalyzer::_build_subclass_table() {
    parent_names.clear();
    parent_id_of.clear();
    for (auto& table : subclass_table) table.clear();

    parent_names = {
        "FIVE", "LIVE4", "SLEEP4", "LIVE3", "SLEEP3",
        "LIVE2", "SLEEP2", "DEAD", "SINGLE", "NONE",
    };
    for (std::size_t i = 0; i < parent_names.size(); ++i) {
        parent_id_of[parent_names[i]] = static_cast<int>(i);
    }

    subclass_table[0] = {"five"};
    subclass_table[1] = {
        "live4_11", "live4_13", "live4_14", "live4_15",
        "live4_33", "live4_34", "live4_35",
        "live4_44", "live4_45",
        "live4_55",
    };
    subclass_table[2] = {
        "sleep4_c_12", "sleep4_c_23", "sleep4_c_24", "sleep4_c_25",
        "sleep4_e_11", "sleep4_e_12", "sleep4_e_13", "sleep4_e_14", "sleep4_e_15",
        "sleep4_e_21", "sleep4_e_22", "sleep4_e_23", "sleep4_e_24", "sleep4_e_25",
        "sleep4_e_31", "sleep4_e_32", "sleep4_e_33", "sleep4_e_34", "sleep4_e_35",
        "sleep4_e_41", "sleep4_e_42", "sleep4_e_43", "sleep4_e_44", "sleep4_e_45",
        "sleep4_e_51", "sleep4_e_52", "sleep4_e_53", "sleep4_e_54", "sleep4_e_55",
        "sleep4_m_11", "sleep4_m_12", "sleep4_m_13", "sleep4_m_14", "sleep4_m_15",
        "sleep4_m_22", "sleep4_m_23", "sleep4_m_24", "sleep4_m_25",
        "sleep4_m_33", "sleep4_m_34", "sleep4_m_35",
        "sleep4_m_44", "sleep4_m_45",
        "sleep4_m_55",
    };
    subclass_table[3] = {
        "live3_c_11", "live3_c_13", "live3_c_14", "live3_c_15",
        "live3_c_34", "live3_c_35",
        "live3_c_44", "live3_c_45",
        "live3_c_55",
        "live3_j_11", "live3_j_13", "live3_j_14", "live3_j_15",
        "live3_j_31", "live3_j_33", "live3_j_34", "live3_j_35",
        "live3_j_41", "live3_j_43", "live3_j_44", "live3_j_45",
        "live3_j_51", "live3_j_53", "live3_j_54", "live3_j_55",
    };
    subclass_table[4] = {
        "sleep3_c_12", "sleep3_c_23", "sleep3_c_24", "sleep3_c_25",
        "sleep3_33",
        "sleep3_d_11", "sleep3_d_12", "sleep3_d_13", "sleep3_d_14", "sleep3_d_15",
        "sleep3_d_22", "sleep3_d_23", "sleep3_d_24", "sleep3_d_25",
        "sleep3_d_33", "sleep3_d_34", "sleep3_d_35",
        "sleep3_d_44", "sleep3_d_45",
        "sleep3_d_55",
        "sleep3_s_21", "sleep3_s_23", "sleep3_s_24", "sleep3_s_25",
        "sleep3_s_12", "sleep3_s_32", "sleep3_s_42", "sleep3_s_52",
    };
    subclass_table[5] = {
        "live2_c_11", "live2_c_13", "live2_c_14", "live2_c_15",
        "live2_c_34", "live2_c_35",
        "live2_c_44", "live2_c_45",
        "live2_c_55",
        "live2_j_11", "live2_j_13", "live2_j_14", "live2_j_15",
        "live2_j_34", "live2_j_35",
        "live2_j_44", "live2_j_45",
        "live2_j_55",
        "live2_j2_11", "live2_j2_13", "live2_j2_14", "live2_j2_15",
        "live2_j2_33", "live2_j2_34", "live2_j2_35",
        "live2_j2_44", "live2_j2_45",
        "live2_j2_55",
    };
    subclass_table[6] = {
        "sleep2_c_12", "sleep2_c_23", "sleep2_c_24", "sleep2_c_25",
        "sleep2_j_12", "sleep2_j_23", "sleep2_j_24", "sleep2_j_25", "sleep2_j_33",
        "sleep2_j2_12", "sleep2_j2_23", "sleep2_j2_24", "sleep2_j2_25",
    };
    subclass_table[7] = {"dead"};
    subclass_table[8] = {"single"};
    subclass_table[9] = {"none"};

    int total = 0;
    for (const auto& table : subclass_table) total += static_cast<int>(table.size());
    if (total != 152) {
        throw std::logic_error("子类总数应为 152，实际 " + std::to_string(total));
    }
}

ScanResult PatternAnalyzer::_scan_two(const Board& board, int r, int c, int player,
                                      int dr, int dc) const {
    return scan_two_impl(board, r, c, player, dr, dc, nullptr);
}

std::optional<OverallJudgeResult> PatternAnalyzer::_overall_judge(
    const ScanResult& res) const {
    if (!(res.stones == 3 && res.l_gap == 1 && res.r_gap == 1)) return std::nullopt;
    return OverallJudgeResult{"SLEEP3"};
}

std::vector<NormalizedPattern> PatternAnalyzer::_normalize(const ScanResult& res) const {
    const int stones = res.stones;
    const int l_gap = res.l_gap;
    const int r_gap = res.r_gap;
    const int l_loc = res.l_gap_locations;
    const int r_loc = res.r_gap_locations;
    const PatternEdge l_edge = res.l_edge;
    const PatternEdge r_edge = res.r_edge;

    if (l_gap + r_gap <= 1) {
        NormalizedPattern item;
        item.stones = stones;
        item.gap_location = l_gap ? l_loc : (r_gap ? r_loc : 0);
        item.l_edge = l_edge;
        item.r_edge = r_edge;
        return {item};
    }

    // 双缝：拆两份，基子端=缝（断裂端，标记为 4）。
    const int left_seg = (l_edge[0] - 1) - l_loc;
    const int right_seg = (r_edge[0] - 1) - r_loc;
    const int mid = stones - left_seg - right_seg;

    NormalizedPattern first;
    first.stones = left_seg + mid;
    first.gap_location = l_loc;
    first.gap_sides = std::pair<int, int>{left_seg, mid};
    first.l_edge = l_edge;
    first.r_edge = PatternEdge{r_loc, 4};

    NormalizedPattern second;
    second.stones = mid + right_seg;
    second.gap_location = r_loc;
    second.gap_sides = std::pair<int, int>{mid, right_seg};
    second.l_edge = PatternEdge{l_loc, 4};
    second.r_edge = r_edge;

    return {first, second};
}

std::string PatternAnalyzer::_classify(const NormalizedPattern& item) const {
    const int stones = item.stones;
    const int gap = item.gap_location != 0 ? 1 : 0;
    const int l0 = item.l_edge[0];
    const int lt = item.l_edge[1];
    const int r0 = item.r_edge[0];
    const int rt = item.r_edge[1];

    // 段长（墙到墙，类型 3 的墙在空后 +1）。
    const int wall_l = l0 + (lt == 3 ? 1 : 0);
    const int wall_r = r0 + (rt == 3 ? 1 : 0);
    const int seg_len = wall_l + wall_r - 1;

    const auto is_open_end = [](int type) {
        return type == 1 || type == 3 || type == 4 || type == 5;
    };
    const auto is_strong_open_end = [](int type) {
        return type == 1 || type == 4 || type == 5;
    };

    // 1. DEAD
    if ((lt == 2 || lt == 3) && (rt == 2 || rt == 3) && seg_len < 5) {
        return "DEAD";
    }
    // 2. SINGLE
    if (stones == 1) return "SINGLE";
    // 3. FIVE
    if (stones >= 5 && gap == 0) return "FIVE";
    // 4/5. 四连级
    if (stones == 4) {
        if (gap == 0 && is_open_end(lt) && is_open_end(rt)) return "LIVE4";
        return "SLEEP4";
    }
    if (stones > 4) return "SLEEP4"; // 带缝 5 子+：缝唯一补点 → 眠四
    // 6/7. 三连级
    if (stones == 3) {
        if (gap == 0) {
            if ((is_strong_open_end(lt) && is_open_end(rt)) ||
                (is_strong_open_end(rt) && is_open_end(lt))) {
                return "LIVE3";
            }
        } else if (is_open_end(lt) && is_open_end(rt)) {
            return "LIVE3";
        }
        return "SLEEP3";
    }
    // 8/9. 二连级
    if (stones == 2) {
        if ((is_strong_open_end(lt) && is_open_end(rt)) ||
            (is_strong_open_end(rt) && is_open_end(lt))) {
            return "LIVE2";
        }
        return "SLEEP2";
    }
    // 10. NONE
    return "NONE";
}

std::string PatternAnalyzer::_ordered_pair(int a, int b) {
    return std::to_string(a) + std::to_string(b);
}

std::string PatternAnalyzer::_unordered_pair(int a, int b) {
    return std::to_string(std::min(a, b)) + std::to_string(std::max(a, b));
}

std::optional<std::pair<int, int>> PatternAnalyzer::_gap_sides(const ScanResult& res) {
    if (res.l_gap == 1 && res.r_gap == 0) {
        const int right_edge_pos = res.r_edge[0] - 1;
        const int right = right_edge_pos + res.l_gap_locations;
        const int left = res.stones - right;
        return std::pair<int, int>{left, right};
    }
    if (res.l_gap == 0 && res.r_gap == 1) {
        const int left_edge_pos = res.l_edge[0] - 1;
        const int left = left_edge_pos + res.r_gap_locations;
        const int right = res.stones - left;
        return std::pair<int, int>{left, right};
    }
    return std::nullopt;
}

std::optional<std::string> PatternAnalyzer::_gap_pos_class(const ScanResult& res) {
    const auto sides = PatternAnalyzer::_gap_sides(res);
    if (!sides.has_value()) return std::nullopt;
    if (std::min(sides->first, sides->second) <= 1) return std::string("edge");
    return std::string("mid");
}

int PatternAnalyzer::table_index(const std::string& parent,
                                 const std::string& name) const {
    const auto parent_it = parent_id_of.find(parent);
    if (parent_it == parent_id_of.end()) {
        throw std::invalid_argument("未知父类: " + parent);
    }
    const auto& table = subclass_table[parent_it->second];
    const auto it = std::find(table.begin(), table.end(), name);
    if (it == table.end()) {
        throw std::out_of_range("未知子类: " + name);
    }
    return static_cast<int>(it - table.begin());
}

int PatternAnalyzer::subclass_impl(
    const std::string& parent, int stones, int gap_location, PatternEdge l_edge,
    PatternEdge r_edge, const std::optional<std::pair<int, int>>& gap_sides,
    bool overall, bool double_gap) const {
    (void)stones;
    const int gap = gap_location != 0 ? 1 : 0;
    const int lt = l_edge[1];
    const int rt = r_edge[1];

    if (parent == "FIVE") return table_index(parent, "five");
    if (parent == "DEAD") return table_index(parent, "dead");
    if (parent == "SINGLE") return table_index(parent, "single");
    if (parent == "NONE") return table_index(parent, "none");

    if (parent == "LIVE4") {
        return table_index(parent, std::string("live4_") + _unordered_pair(lt, rt));
    }
    if (parent == "SLEEP4") {
        if (gap == 0) {
            return table_index(parent, std::string("sleep4_c_") + _unordered_pair(lt, rt));
        }
        if (gap_sides.has_value() && std::min(gap_sides->first, gap_sides->second) > 1) {
            return table_index(parent, std::string("sleep4_m_") + _unordered_pair(lt, rt));
        }
        return table_index(parent, std::string("sleep4_e_") + _ordered_pair(lt, rt));
    }
    if (parent == "LIVE3") {
        if (gap == 0) {
            return table_index(parent, std::string("live3_c_") + _unordered_pair(lt, rt));
        }
        return table_index(parent, std::string("live3_j_") + _ordered_pair(lt, rt));
    }
    if (parent == "SLEEP3") {
        if (overall) {
            return table_index(parent, std::string("sleep3_d_") + _unordered_pair(lt, rt));
        }
        if (gap == 0) {
            if (lt == 3 && rt == 3) return table_index(parent, "sleep3_33");
            return table_index(parent, std::string("sleep3_c_") + _unordered_pair(lt, rt));
        }
        return table_index(parent, std::string("sleep3_s_") + _ordered_pair(lt, rt));
    }
    if (parent == "LIVE2") {
        if (double_gap) {
            return table_index(parent, std::string("live2_j2_") + _unordered_pair(lt, rt));
        }
        if (gap == 0) {
            return table_index(parent, std::string("live2_c_") + _unordered_pair(lt, rt));
        }
        return table_index(parent, std::string("live2_j_") + _unordered_pair(lt, rt));
    }
    if (parent == "SLEEP2") {
        if (double_gap) {
            return table_index(parent, std::string("sleep2_j2_") + _unordered_pair(lt, rt));
        }
        if (gap == 0) {
            return table_index(parent, std::string("sleep2_c_") + _unordered_pair(lt, rt));
        }
        if (lt == 3 && rt == 3) return table_index(parent, "sleep2_j_33");
        return table_index(parent, std::string("sleep2_j_") + _unordered_pair(lt, rt));
    }
    throw std::invalid_argument("未知父类: " + parent);
}

int PatternAnalyzer::_subclass(const std::string& parent,
                               const NormalizedPattern& item) const {
    return subclass_impl(parent, item.stones, item.gap_location, item.l_edge,
                         item.r_edge, item.gap_sides, false, false);
}

int PatternAnalyzer::_subclass(const std::string& parent,
                               const PatternRecord& item) const {
    return subclass_impl(parent, item.stones, item.gap_location, item.l_edge,
                         item.r_edge, item.gap_sides, item.overall, item.double_gap);
}

std::vector<PatternRecord> PatternAnalyzer::analyze_direction(
    const Board& board, int r, int c, int player, int dr, int dc) const {
    const ScanResult res = _scan_two(board, r, c, player, dr, dc);
    const auto gap_sides = _gap_sides(res);
    const auto overall = _overall_judge(res);

    if (overall.has_value()) {
        PatternRecord rec;
        rec.stones = res.stones;
        rec.gap_location = 1;
        rec.l_edge = res.l_edge;
        rec.r_edge = res.r_edge;
        rec.parent = overall->overall;
        rec.dir = {dr, dc};
        rec.overall = true;
        rec.gap_sides = gap_sides;
        rec.sub_id = _subclass(rec.parent, rec);
        rec.parent_id = parent_id_of.at(rec.parent);
        rec.sub_name = subclass_table[rec.parent_id][static_cast<std::size_t>(rec.sub_id)];
        return {rec};
    }

    const auto items = _normalize(res);
    std::vector<PatternRecord> out;
    out.reserve(items.size());
    for (const auto& item : items) {
        PatternRecord rec;
        rec.stones = item.stones;
        rec.gap_location = item.gap_location;
        rec.l_edge = item.l_edge;
        rec.r_edge = item.r_edge;
        rec.parent = _classify(item);
        rec.dir = {dr, dc};
        rec.gap_sides = item.gap_sides.has_value() ? item.gap_sides : gap_sides;
        rec.sub_id = _subclass(rec.parent, rec);
        rec.parent_id = parent_id_of.at(rec.parent);
        rec.sub_name = subclass_table[rec.parent_id][static_cast<std::size_t>(rec.sub_id)];
        out.push_back(rec);
    }

    // 端 5 缝合（后处理，不动 _scan_two）：SINGLE 不是真单子，而是双空跳链节点。
    if (out.size() == 1 && out[0].parent == "SINGLE") {
        const int lt5 = out[0].l_edge[1];
        const int rt5 = out[0].r_edge[1];
        if (lt5 == 5 || rt5 == 5) {
            out.clear();
            if (lt5 == 5) {
                const auto synth = _synth_double_gap(board, r, c, player, dr, dc, "l");
                out.insert(out.end(), synth.begin(), synth.end());
            }
            if (rt5 == 5) {
                const auto synth = _synth_double_gap(board, r, c, player, dr, dc, "r");
                out.insert(out.end(), synth.begin(), synth.end());
            }
        }
    }
    return out;
}

std::vector<PatternRecord> PatternAnalyzer::_synth_double_gap(
    const Board& board, int r, int c, int player, int dr, int dc,
    std::string_view side) const {
    const ScanResult res = _scan_two(board, r, c, player, dr, dc);
    const Point assumed_base{r, c};

    PatternEdge l_edge{0, 0};
    PatternEdge r_edge{0, 0};

    if (side == "r") {
        const int d = res.r_edge[0];
        const int t = res.r_edge[1];
        if (t != 5) return {};
        const int er = r + (d + 2) * dr;
        const int ec = c + (d + 2) * dc;
        if (!in_board(er, ec) || board[er][ec] != player) return {};
        const ScanResult res2 =
            scan_two_impl(board, er, ec, player, dr, dc, &assumed_base);
        l_edge = res.l_edge;
        r_edge = res2.r_edge;
    } else {
        const int d = res.l_edge[0];
        const int t = res.l_edge[1];
        if (t != 5) return {};
        const int el = r - (d + 2) * dr;
        const int ec = c - (d + 2) * dc;
        if (!in_board(el, ec) || board[el][ec] != player) return {};
        const ScanResult res2 =
            scan_two_impl(board, el, ec, player, dr, dc, &assumed_base);
        l_edge = res2.l_edge;
        r_edge = res.r_edge;
    }

    const int lt = l_edge[1];
    const int rt = r_edge[1];
    std::string parent;
    if (lt == 2 && rt == 2) {
        parent = "DEAD";
    } else if (lt == 2 || rt == 2) {
        parent = "SLEEP2";
    } else {
        parent = "LIVE2";
    }

    PatternRecord item;
    item.stones = 2;
    item.gap_location = 2;
    item.l_edge = l_edge;
    item.r_edge = r_edge;
    item.parent = parent;
    item.dir = {dr, dc};
    item.gap_sides = std::nullopt;
    item.double_gap = true;
    item.sub_id = _subclass(item.parent, item);
    item.parent_id = parent_id_of.at(item.parent);
    item.sub_name = subclass_table[item.parent_id][static_cast<std::size_t>(item.sub_id)];
    return {item};
}

std::vector<PatternRecord> PatternAnalyzer::analyze_point(
    const Board& board, int r, int c, int player) const {
    std::vector<PatternRecord> records;
    for (const auto& dir : DIRECTIONS) {
        const auto part = analyze_direction(board, r, c, player, dir.first, dir.second);
        records.insert(records.end(), part.begin(), part.end());
    }
    return records;
}

std::vector<double> PatternAnalyzer::encode_features(
    const std::vector<PatternRecord>& records, bool direction_split, bool attack) const {
    (void)records;
    (void)direction_split;
    (void)attack;
    throw std::logic_error("特征编码待实现");
}

int PatternAnalyzer::parent_level(const std::string& parent) {
    if (parent == "FIVE") return 0;
    if (parent == "LIVE4") return 1;
    if (parent == "SLEEP4") return 2;
    if (parent == "LIVE3") return 3;
    if (parent == "SLEEP3" || parent == "LIVE2") return 4;
    if (parent == "SLEEP2" || parent == "DEAD" || parent == "SINGLE" || parent == "NONE") {
        return 5;
    }
    throw std::invalid_argument("未知父类: " + parent);
}

std::vector<Point> PatternAnalyzer::five_points_in_direction(
    const Board& board, int r, int c, int player, int dr, int dc) const {
    return five_points_in_direction_impl(board, r, c, player, dr, dc);
}

std::vector<Point> PatternAnalyzer::five_points(const Board& board, int r, int c,
                                                int player) const {
    std::vector<Point> out;
    for (const auto& dir : DIRECTIONS) {
        const auto part = five_points_in_direction_impl(
            board, r, c, player, dir.first, dir.second);
        for (const auto& point : part) {
            if (std::find(out.begin(), out.end(), point) == out.end()) {
                out.push_back(point);
            }
        }
    }
    return out;
}

int PatternAnalyzer::direction_level(const Board& board, int r, int c, int player,
                                     int dr, int dc) const {
    const ScanResult res = _scan_two(board, r, c, player, dr, dc);
    const auto overall = _overall_judge(res);
    if (overall.has_value()) {
        return parent_level(overall->overall);
    }

    const auto items = _normalize(res);
    int best = 5;
    for (const auto& item : items) {
        const int lv = parent_level(_classify(item));
        if (lv < best) best = lv;
    }
    if (items.size() > 1 && best == parent_level("SLEEP4")) {
        if (five_points_in_direction_impl(board, r, c, player, dr, dc).size() > 1) {
            return DIR_DOUBLE_FOUR;
        }
    }
    if (items.size() == 1 && _classify(items[0]) == "SINGLE") {
        const int lt5 = items[0].l_edge[1];
        const int rt5 = items[0].r_edge[1];
        if (lt5 == 5 || rt5 == 5) {
            best = 5;
            std::vector<PatternRecord> synth;
            if (lt5 == 5) {
                const auto part = _synth_double_gap(board, r, c, player, dr, dc, "l");
                synth.insert(synth.end(), part.begin(), part.end());
            }
            if (rt5 == 5) {
                const auto part = _synth_double_gap(board, r, c, player, dr, dc, "r");
                synth.insert(synth.end(), part.begin(), part.end());
            }
            for (const auto& item : synth) {
                const int lv = parent_level(item.parent);
                if (lv < best) best = lv;
            }
        }
    }
    return best;
}

int PatternAnalyzer::direction_level_scan(const Board& board, int r, int c,
                                          int player, int dr, int dc) const {
    return direction_level(board, r, c, player, dr, dc);
}

std::array<int, 4> PatternAnalyzer::point_levels(const Board& board, int r, int c,
                                                 int player) const {
    std::array<int, 4> levels{};
    for (std::size_t i = 0; i < DIRECTIONS.size(); ++i) {
        levels[i] = direction_level(board, r, c, player,
                                    DIRECTIONS[i].first, DIRECTIONS[i].second);
    }
    return levels;
}

int PatternAnalyzer::classify_levels(const std::array<int, 4>& levels) {
    int n0 = 0;
    int n1 = 0;
    int n2 = 0;
    int n3 = 0;
    int bcnt = 0;
    bool has_double_four = false;
    for (int level : levels) {
        if (level == 0) ++n0;
        else if (level == 1) ++n1;
        else if (level == 2) ++n2;
        else if (level == 3) ++n3;
        else if (level == 4) ++bcnt;
        if (level == DIR_DOUBLE_FOUR) has_double_four = true;
    }
    if (n0 >= 1) return 0;
    if (n1 >= 1) return 1;
    if (n2 >= 2 || has_double_four) return 2;
    if (n2 >= 1 && n3 >= 1) return 3;
    if (n3 >= 2) return 4;
    if (n2 == 1) return 5 + (3 - bcnt);
    if (n3 == 1) return 9 + (3 - bcnt);
    return 17 - bcnt;
}

int PatternAnalyzer::eval_point(const Board& board, int r, int c, int player) const {
    return classify_levels(point_levels(board, r, c, player));
}

int PatternAnalyzer::point_subclass(const Board& board, int r, int c, int player) const {
    return eval_point(board, r, c, player);
}

} // namespace gomoku
