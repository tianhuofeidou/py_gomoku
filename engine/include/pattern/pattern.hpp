#pragma once

#include "types.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gomoku {

inline constexpr bool USE_SUBCLASS = true;

// Python pattern.py 的端标记 [位置, 类型]：1=__，2=|，3=_|，4=第二个 _X（断裂端），5=__x。
using PatternEdge = std::array<int, 2>;

struct ScanResult {
    int stones = 1;
    int l_gap = 0;
    int r_gap = 0;
    int l_gap_locations = 0;
    int r_gap_locations = 0;
    PatternEdge l_edge{0, 0};
    PatternEdge r_edge{0, 0};
};

struct OverallJudgeResult {
    std::string overall;
};

struct NormalizedPattern {
    int stones = 0;
    int gap_location = 0;
    PatternEdge l_edge{0, 0};
    PatternEdge r_edge{0, 0};
    std::optional<std::pair<int, int>> gap_sides;
};

struct PatternRecord {
    int stones = 0;
    int gap_location = 0;
    PatternEdge l_edge{0, 0};
    PatternEdge r_edge{0, 0};
    std::string parent;
    std::pair<int, int> dir{0, 0};
    std::optional<std::pair<int, int>> gap_sides;
    bool overall = false;
    bool double_gap = false;
    int sub_id = 0;
    std::string sub_name;
    int parent_id = -1;
};

class PatternAnalyzer {
public:
    static constexpr int SUBCLASS_COUNT = 18;
    static constexpr int DIR_DOUBLE_FOUR = 6;

    inline static constexpr std::array<Point, 4> DIRECTIONS{
        Point{0, 1}, Point{1, 0}, Point{1, 1}, Point{1, -1}};

    // Search 状态表使用的 18 个整点子类名（0..17）。
    inline static constexpr std::array<std::string_view, SUBCLASS_COUNT> SUBCLASS_NAMES{
        "five", "live4", "d44", "d34", "d33",
        "a1_bbb", "a1_bbc", "a1_bcc", "a1_ccc",
        "a2_bbb", "a2_bbc", "a2_bcc", "a2_ccc",
        "b_bbb", "b_bbc", "b_bcc", "b_ccc",
        "none"};

    // Python: PatternAnalyzer(use_subclass=USE_SUBCLASS)
    explicit PatternAnalyzer(bool use_subclass = USE_SUBCLASS);

    // 与 pattern.py 同名的方法。所有接口只读，不修改棋盘或全局状态；
    // 基子 (r,c) 一律按“已落该玩家一子”处理，是否已写入 board 均可。
    ScanResult _scan_two(const Board& board, int r, int c, int player,
                         int dr, int dc) const;
    std::optional<OverallJudgeResult> _overall_judge(const ScanResult& res) const;
    std::vector<NormalizedPattern> _normalize(const ScanResult& res) const;
    std::string _classify(const NormalizedPattern& item) const;
    std::vector<PatternRecord> analyze_direction(const Board& board, int r, int c,
                                                 int player, int dr, int dc) const;
    std::vector<PatternRecord> _synth_double_gap(const Board& board, int r, int c,
                                                 int player, int dr, int dc,
                                                 std::string_view side) const;
    std::vector<PatternRecord> analyze_point(const Board& board, int r, int c,
                                             int player) const;

    void _build_subclass_table();
    static std::string _ordered_pair(int a, int b);
    static std::string _unordered_pair(int a, int b);
    static std::optional<std::pair<int, int>> _gap_sides(const ScanResult& res);
    static std::optional<std::string> _gap_pos_class(const ScanResult& res);
    int _subclass(const std::string& parent, const NormalizedPattern& item) const;
    int _subclass(const std::string& parent, const PatternRecord& item) const;

    // 与源码一致：特征编码尚未实现，调用抛出 std::logic_error。
    std::vector<double> encode_features(const std::vector<PatternRecord>& records,
                                        bool direction_split = true,
                                        bool attack = true) const;

    // ===== 整点 18 子类与方向档位辅助接口 =====
    // 父类名 → 方向档位：FIVE=0, LIVE4=1, SLEEP4=2, LIVE3=3,
    // SLEEP3/LIVE2=4, SLEEP2/DEAD/SINGLE/NONE=5。
    static int parent_level(const std::string& parent);

    // 单方向完整档位扫描（0..5，同轴双四返回 6），不修改棋盘。
    int direction_level(const Board& board, int r, int c, int player,
                        int dr, int dc) const;
    int direction_level_scan(const Board& board, int r, int c, int player,
                             int dr, int dc) const;

    // 四方向档位（顺序同 DIRECTIONS）与 Search._classify_levels 同口径的 18 子类。
    std::array<int, 4> point_levels(const Board& board, int r, int c, int player) const;
    static int classify_levels(const std::array<int, 4>& levels);

    // 模拟在 (r,c) 落 player 后的整点 18 子类编号（0..17），不写 board。
    int eval_point(const Board& board, int r, int c, int player) const;
    int point_subclass(const Board& board, int r, int c, int player) const;

    // (r,c) 已落 player 后，能补成五的空点（去重）。
    std::vector<Point> five_points(const Board& board, int r, int c, int player) const;
    std::vector<Point> five_points_in_direction(const Board& board, int r, int c,
                                                int player, int dr, int dc) const;

    bool use_subclass = USE_SUBCLASS;
    std::vector<std::string> parent_names;
    std::unordered_map<std::string, int> parent_id_of;
    std::array<std::vector<std::string>, 10> subclass_table;

private:
    int table_index(const std::string& parent, const std::string& name) const;
    int subclass_impl(const std::string& parent, int stones, int gap_location,
                      PatternEdge l_edge, PatternEdge r_edge,
                      const std::optional<std::pair<int, int>>& gap_sides,
                      bool overall, bool double_gap) const;
};

} // namespace gomoku
