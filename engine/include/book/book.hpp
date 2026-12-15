#pragma once

#include "types.hpp"

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gomoku {

// 整盘前5手指双方合计的第1-5手：第5手落子前盘面最多4子。
inline constexpr int FRONT_STONES_BEFORE = 4;

// 候选种类。primary=暂定主着；policy=白二每局视角策略；coverage=已评分保留候选；
// unrated=待评候选（无同口径评分，不得当作最高分或零分）。
enum class FrontKind {
    Primary,
    Policy,
    Coverage,
    Unrated,
};

std::string_view front_kind_name(FrontKind kind) noexcept;
std::optional<FrontKind> parse_front_kind(std::string_view name) noexcept;

struct OpeningRecord {
    int player = EMPTY;
    std::vector<int> black;
    std::vector<int> white;
    int r = -1;
    int c = -1;
};

struct FrontRecord {
    int player = EMPTY;
    std::vector<int> black;
    std::vector<int> white;
    int r = -1;
    int c = -1;
    FrontKind kind = FrontKind::Primary;
    std::optional<int> score;
    std::optional<std::string> score_kind;
    std::optional<std::string> view;
    std::string source;
};

// front_choices 返回的完整候选条目，坐标为当前传入盘面坐标。
struct FrontChoice {
    Point point;
    FrontKind kind = FrontKind::Primary;
    std::optional<int> score;
    std::optional<std::string> score_kind;
    std::optional<std::string> view;
    std::string source;
};

// front_move 返回本次接管落点与数据来源；未命中时两者均为空。
struct FrontMove {
    std::optional<Point> point;
    std::optional<std::string> source;
};

// opening_move 返回当前盘面坐标落点与数据来源；未命中时两者均为空。
struct OpeningMove {
    std::optional<Point> point;
    std::optional<std::string> source;
};

struct BookProvenance {
    std::string rule;
    std::string source_rule;
    std::string selection;
    int positions = 0;
    int alternative_moves = 0;
    int candidate_positions = 0;
    bool proven = false;
};

struct FrontProvenance {
    std::string rule;
    std::string scope;
    std::string first_move;
    int positions = 0;
    int candidate_moves = 0;
    int primary_moves = 0;
    int policy_moves = 0;
    int unrated_moves = 0;
    std::array<int, 5> positions_by_stones{};
    int black_three_confirmed = 0;
    int white_four_full_candidates = 0;
    int white_four_confirmed = 0;
    std::string white_four_dropped;
    int black_five_original = 0;
    int black_five_confirmed = 0;
    int black_five_unique = 0;
    int black_five_duplicates = 0;
    int black_five_merged_positions_count = 0;
    int black_five_score_conflicts_count = 0;
    bool proven = false;
};

// 完整盘面及行棋方键；黑/白格索引保留记录原顺序，与 Python tuple 键一致。
struct PositionKey {
    int player = EMPTY;
    std::vector<int> black;
    std::vector<int> white;

    bool operator==(const PositionKey& other) const noexcept {
        return player == other.player && black == other.black && white == other.white;
    }
};

struct PositionKeyHash {
    std::size_t operator()(const PositionKey& key) const noexcept;
};

struct CanonicalPosition {
    PositionKey key;
    int symmetry = 0;
};

// 棋盘的八种旋转/镜像，不交换颜色、不平移边界。
Point transform_point(int r, int c, int symmetry) noexcept;
Point transform_point(Point point, int symmetry) noexcept;
Point inverse_point(int r, int c, int symmetry) noexcept;
Point inverse_point(Point point, int symmetry) noexcept;

// 盘面及行棋方作为键，避免棋盘输入次序影响查谱；同键时取最小 symmetry。
CanonicalPosition canonical_position(const Board& board, int player);

// 整盘前5手阶段判定：着手前盘面最多4子。
bool front_phase(const Board& board) noexcept;
// 引擎接管入口的阶段条件（不含战术优先级判定）：前5手且本方已落子不足3枚。
bool front_takeover_eligible(const Board& board, int player) noexcept;

// 打包数据只读访问；数据由 engine/tools/generate_book_data.py 从 Python 纯数据清单生成。
const std::vector<OpeningRecord>& packaged_opening_records() noexcept;
const std::vector<OpeningRecord>& packaged_opening_alternatives() noexcept;
const std::vector<OpeningRecord>& packaged_study_candidates() noexcept;
const std::vector<FrontRecord>& packaged_front_records() noexcept;
const BookProvenance& packaged_book_provenance() noexcept;
const FrontProvenance& packaged_front_provenance() noexcept;

class OpeningBook {
public:
    // 默认构造使用打包数据（RECORDS、ALTERNATIVES、CANDIDATES、FRONT_RECORDS）。
    OpeningBook();
    // 自定义记录入口：与 Python 传入自定义 records 时一致，研究线为空，
    // alternatives 缺省为空，front 缺省将每条 records 退化为一条 custom-book 主着。
    explicit OpeningBook(const std::vector<OpeningRecord>& records,
                         std::optional<std::vector<OpeningRecord>> alternatives = std::nullopt,
                         std::optional<std::vector<FrontRecord>> front = std::nullopt);

    ~OpeningBook() = default;
    OpeningBook(const OpeningBook&) = default;
    OpeningBook& operator=(const OpeningBook&) = default;
    OpeningBook(OpeningBook&&) noexcept = default;
    OpeningBook& operator=(OpeningBook&&) noexcept = default;

    // 保持单点返回；推荐优先，未评级研究线仅在本方第四手起提供根候选。
    std::optional<Point> lookup(const Board& board, int player) const;

    // 可靠推荐的全部根候选（主着在前，备选在后）；超出库范围返回空。
    std::vector<Point> lookup_choices(const Board& board, int player) const;

    // 整盘前5手稀疏库的全部保留候选（盘面坐标），只含第1-5手。
    std::vector<FrontChoice> front_choices(const Board& board, int player) const;

    // 整盘前5手接管落点；白二按每局视角前半取正邻、后半取斜邻，其他局面只取主着。
    FrontMove front_move(const Board& board, int player, int symmetry) const;

    const FrontProvenance& front_provenance() const noexcept;
    int max_stones() const noexcept;

private:
    struct Impl;
    std::shared_ptr<const Impl> impl_;
};

// 对应 Python 的 _opening_move：先按 symmetry 生成观察盘面查前5手库，
// 再把落点逆变换回原盘面；不改写真实盘面，也不产生五态结论。
OpeningMove opening_move(const OpeningBook& book, const Board& board,
                         int player, int symmetry);
// 兼容 Python 参数顺序 (book, board, player, tactical, symmetry)；tactical 不参与选点。
OpeningMove opening_move(const OpeningBook& book, const Board& board,
                         int player, const WeightedPoints& tactical, int symmetry);

// 候选池为空时的合法点工具：优先战术候选原始权重，其余按邻接双方、
// 局部连片和靠近中心选点；不提供开局标签，也不替代正常多候选搜索。
std::optional<Point> opening_fallback(const Board& board, int player,
                                      const WeightedPoints& tactical = {});

}  // namespace gomoku
