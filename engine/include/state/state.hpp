#pragma once

#include "types.hpp"

#include <bitset>
#include <chrono>
#include <compare>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <variant>

namespace gomoku {

class PatternAnalyzer;

inline constexpr int KILL = 0, THREAT = 1, POTEN = 2, USELESS = 3;
inline constexpr int DIR_DOUBLE_FOUR = 6, NO_SUBCLASS = 17;
inline constexpr std::array<std::string_view, 18> SUBCLASS_NAMES{
    "five", "live4", "d44", "d34", "d33", "a1_bbb", "a1_bbc", "a1_bcc", "a1_ccc",
    "a2_bbb", "a2_bbc", "a2_bcc", "a2_ccc", "b_bbb", "b_bbc", "b_bcc", "b_ccc", "none"};
inline constexpr std::array<int, 18> SUBCLASS_PARENT{
    KILL, KILL, KILL, KILL, KILL, THREAT, THREAT, THREAT, THREAT,
    THREAT, THREAT, THREAT, THREAT, POTEN, POTEN, POTEN, POTEN, USELESS};
inline constexpr std::array FOUR_GRADES{0, 1, 2, 3, 5, 6, 7, 8};
inline constexpr bool has_four_grade(int g) noexcept {
    return (0 <= g && g <= 3) || (5 <= g && g <= 8);
}
inline constexpr bool GEAR_ENABLED = true;
inline constexpr int DEFAULT_GEAR = 3, GEAR_PROGRESS_LIMIT = 100;
inline constexpr std::array<Point, 6> ORDINARY_GEAR_PROFILE{{{}, {0,4}, {1,3}, {2,2}, {3,1}, {4,0}}};
inline constexpr std::array GEAR_THREAT_POINTS{30, 40, 100, 80, 60};
inline constexpr std::array BID_TENTHS{8, 9, 10, 11, 12};
inline constexpr std::array ORDINARY_VALUES{0, 0, 0, 0, 0, 320, 220, 140, 80, 320, 220, 140, 80, 140, 80, 40, 0, 0};
inline constexpr std::array TYPE_SCORE{0, 0, 0, 0, 0, 190, 160, 120, 70, 200, 170, 130, 80, 120, 90, 60, 30, 0};
inline constexpr double W_NEIGHBOR = 30., NEIGHBOR_NORM = 600., DUAL_BONUS = 30., SCORE_MAX = 260.;
inline constexpr std::string_view ORDINARY_POLICY = "bid-gear-support-v2";
inline constexpr std::string_view DEFENSE_POLICY = "counter-in-union-else-intersection-v1";

class Search {
public:
    static constexpr int cell_count = SIZE * SIZE;
    using Bits = std::bitset<cell_count>;
    using PositionKey = std::array<Bits, 2>; // index player - 1, exact key
    using GearContext = std::array<int, 4>; // black gear, white gear, black progress, white progress
    using Levels = std::array<int, 4>; // horizontal, vertical, down-right, down-left
    using Sources = std::array<Bits, 4>;
    using Counts = std::array<int, 17>;
    using Table = Board;
    enum class Tactical { Five, Vcf, D33 };
    enum class Symmetry { Identity, Rot90, Rot180, Rot270, MirrorH, MirrorV, MirrorD1, MirrorD2 };
    enum class ScoreMode { Attack, Defend, Dual };
    using Symmetries = std::vector<Symmetry>;
    using PatternEntry = std::tuple<std::string, int, int, int, int, int, int>;
    using PatternSignature = std::vector<PatternEntry>;
    using DedupSignature = std::variant<std::vector<Point>, PatternSignature>;
    using DedupCache = std::map<std::tuple<int, int, int>, DedupSignature>;

    struct GearThreat {
        int grade;
        // 单线：axis=0..3，center=-1，stones 按轴从负到正。复合：axis=-1，center 为行优先索引。
        int axis;
        int center;
        std::vector<Point> stones;
        auto operator<=>(const GearThreat&) const = default;
    };
    using GearThreats = std::set<GearThreat>;

    class Journal {
    public:
        Journal() = default;
        Journal(const Journal&) = delete;
        Journal& operator=(const Journal&) = delete;
    private:
        friend class Search;
        struct Grade { int p, i, old; };
        struct Direction { int p, i, axis, old_level; Bits old_source; };
        struct Proximity { int p, i; double old; };
        Search* owner = nullptr;
        std::array<Bits, 2> grades_seen{}, proximity_seen{};
        std::array<std::array<Bits, 4>, 2> directions_seen{};
        std::vector<Grade> grades;
        std::vector<Direction> directions;
        std::vector<Proximity> proximities;
        PositionKey position;
        std::array<int, 6> mismatches{};
        GearContext gears{};
        std::array<GearThreats, 2> active;
    };

    class ScopedMove {
    public:
        ~ScopedMove() noexcept;
        ScopedMove(const ScopedMove&) = delete;
        ScopedMove& operator=(const ScopedMove&) = delete;
    private:
        friend class Search;
        ScopedMove(Search&, Board&, int r, int c, int player);
        Search& search_;
        Board& board_;
        int r_, c_;
        Journal journal_;
    };

    Search();
    explicit Search(const PatternAnalyzer& pattern); // 借用；调用方保证 analyzer 生命周期
    Search(PatternAnalyzer&&) = delete;
    [[nodiscard]] const PatternAnalyzer& pattern() const noexcept { return *pattern_; }

    void rebuild_all(const Board& board);
    // Board 已放下本手；journal 只恢复 Search，Board 由调用方成对恢复。支持共享 journal 批量回滚。
    void on_move(Board& board, int r, int c, int player, Journal* journal = nullptr,
                 bool record_history = true);
    void on_move(Board& board, int r, int c, int player, Journal& journal,
                 bool record_history = true) { on_move(board, r, c, player, &journal, record_history); }
    void restore(Journal& journal) noexcept;
    // 同时落板与更新状态；对象按 LIFO 析构时恢复两者。
    [[nodiscard]] ScopedMove simulate(Board& board, int r, int c, int player);

    [[nodiscard]] const Table& state(int player) const noexcept { return states_[player-1]; }
    [[nodiscard]] const Table& sb() const noexcept { return state(BLACK); }
    [[nodiscard]] const Table& sw() const noexcept { return state(WHITE); }
    [[nodiscard]] int subclass(int player, int r, int c) const noexcept { return state(player)[r][c]; }
    [[nodiscard]] const Counts& subclass_counts(int player) const noexcept { return counts_[player-1]; }
    // 占格缓存未定义（增量保留落子前的方向值），仅查询当前空点。
    [[nodiscard]] const Levels& direction_levels(int player, int index) const noexcept { return levels_[player-1][index]; }
    [[nodiscard]] const Sources& direction_sources(int player, int index) const noexcept { return sources_[player-1][index]; }
    [[nodiscard]] Bits threat_source(int player, int index, int grade) const noexcept;
    [[nodiscard]] const PositionKey& position_bits() const noexcept { return position_; }
    [[nodiscard]] static PositionKey position_key(const Board& board) noexcept;
    [[nodiscard]] const Bits& tactical_bits(int player, Tactical kind) const noexcept { return tactical_[player-1][static_cast<int>(kind)]; }
    [[nodiscard]] const Bits& ordinary_bits(int player) const noexcept { return ordinary_[player-1]; }
    [[nodiscard]] std::vector<Point> tactical_points(const Board&, int player, Tactical) const;
    [[nodiscard]] std::vector<Point> tactical_points(const Board&, std::string_view key) const;
    [[nodiscard]] std::map<std::string, std::vector<Point>> candidates(const Board&) const;
    [[nodiscard]] std::vector<Point> ordinary_points(const Board&, int player) const;
    [[nodiscard]] std::vector<Point> gear_candidate_points(const Board&, int player) const;
    [[nodiscard]] static std::vector<Point> bitmap_points(const Board&, const Bits&);

    [[nodiscard]] static int classify_levels(const Levels&) noexcept;
    // direction_level/five_points 的中心已落子；point_levels/eval 的中心是待测空点。
    [[nodiscard]] int direction_level(const Board&, int r, int c, int player, int dr, int dc) const;
    [[nodiscard]] Levels point_levels(const Board&, int r, int c, int player) const;
    [[nodiscard]] int eval(const Board&, int r, int c, int player) const;
    [[nodiscard]] static std::vector<Point> five_points(const Board&, int r, int c, int player, int axis = -1);
    [[nodiscard]] bool d34_is_defensible(const Board&, int r, int c, int player) const;
    [[nodiscard]] int decision_subclass(const Board&, int r, int c, int player, int grade) const;

    [[nodiscard]] GearContext gear_context() const noexcept { return gears_; }
    [[nodiscard]] int gear(int player) const noexcept { return gears_[player-1]; }
    [[nodiscard]] int gear_progress(int player) const noexcept { return gears_[player+1]; }
    [[nodiscard]] int ordinary_gear(int player) const noexcept { return gear_enabled ? gear(player) : DEFAULT_GEAR; }
    [[nodiscard]] const GearThreats& gear_active(int player) const noexcept { return active_[player-1]; }
    [[nodiscard]] GearThreats gear_threats(const Board&, int player) const;
    bool gear_enabled = GEAR_ENABLED;
    // 与 Python 调参口径一致；非默认权重回退到逐格扫描。配置不属于分支 journal。
    std::array<double, 2> prox_dist_w{1., .5}; // 距离 1, 2
    std::array<double, 2> prox_dir_w{2., .5};  // 同线, 异线
    std::optional<std::chrono::steady_clock::time_point> vcf_deadline;

    [[nodiscard]] double proximity(const Board&, int r, int c, int player) const noexcept;
    [[nodiscard]] double proximity_scan(const Board&, int r, int c, int player) const noexcept;
    [[nodiscard]] double neighbor_score(const Board&, int r, int c, int player, ScoreMode) const noexcept;
    [[nodiscard]] double dual_score(const Board&, int r, int c) const noexcept;
    [[nodiscard]] double candidate_score(const Board&, int r, int c, int player, ScoreMode,
                                         std::optional<int> grade = {}, std::optional<double> dual = {}) const;
    [[nodiscard]] double candidate_score(const Board&, int r, int c, int player, std::string_view mode,
                                         std::optional<int> grade = {}, std::optional<double> dual = {}) const;
    [[nodiscard]] const std::array<int, 6>& symmetry_mismatches() const noexcept { return mismatches_; }
    [[nodiscard]] static Point transform(Symmetry, Point) noexcept;
    [[nodiscard]] Symmetries board_symmetries(const Board&) const;
    [[nodiscard]] PatternSignature pattern_sig(const Board&, int r, int c, int player) const;
    [[nodiscard]] DedupSignature dedup_sig(const Board&, std::span<const Symmetry>, int r, int c, int player) const;
    [[nodiscard]] DedupSignature cached_dedup_sig(const Board&, std::span<const Symmetry>, int r, int c,
                                                  int player, DedupCache* cache = nullptr) const;
    [[nodiscard]] std::string describe(const Board&) const;

private:
    const PatternAnalyzer* pattern_;
    std::array<Table, 2> states_{};
    std::array<Counts, 2> counts_{};
    std::array<std::array<Bits, 3>, 2> tactical_{};
    std::array<Bits, 2> ordinary_{};
    std::array<std::array<Levels, cell_count>, 2> levels_{};
    std::array<std::array<Sources, cell_count>, 2> sources_{};
    std::array<std::array<double, cell_count>, 2> proximity_{};
    GearContext gears_{3, 3, 0, 0};
    std::array<GearThreats, 2> active_;
    PositionKey position_;
    std::array<int, 6> mismatches_{};

    struct Region {
        std::array<int, 4 * (SIZE - 1)> cells;
        int count = 0;
    };
    static Region both_segment_scope(const Board&, int r, int c);
    void write_grade(int player, int index, int grade, Journal*);
    void write_direction(int player, int index, int axis, int level, const Bits&, Journal*);
    void update_proximity(int r, int c, int player, Journal*);
    void update_symmetry(const Board&, int r, int c, int player) noexcept;
    [[nodiscard]] Bits source_mask(int player, int index, int axis, int level) const noexcept;
    [[nodiscard]] std::vector<std::vector<Point>> gear_line_support(const Board&, int r, int c,
                                                                   int player, int axis, std::string_view parent) const;
    void record_gear_threats(const Board&, int mover);
    void advance_gear_progress(int player, int points) noexcept;
};

using Journal = Search::Journal; // tactical 与 tree 可使用同一日志类型

} // namespace gomoku
