#pragma once

#include "types.hpp"

#include <compare>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gomoku {

// ============================================================
// utils.py 常量与棋盘访问
// 注意：核心扫描方向顺序沿用 gomoku/core/utils.py：
// 0=横 (0,1), 1=竖 (1,0), 2=右下降斜线 (1,1), 3=左下降斜线 (1,-1)。
// 方向编号是 pattern / search / deep_search 的公共约定，不可重排。
// ============================================================
inline constexpr std::array<Point, 4> DIRECTIONS = {
    Point{0, 1}, Point{1, 0}, Point{1, 1}, Point{1, -1}
};

// game.py 的显示列名（15 列）；utils.py 的 A-Z 字符串在本 15×15 棋盘上
// 只有前 15 列可用，显示/解析统一按 game.py 的 A-O。
inline constexpr std::string_view COLUMNS = "ABCDEFGHIJKLMNO";

inline constexpr bool in_board(int r, int c) noexcept {
    return 0 <= r && r < SIZE && 0 <= c && c < SIZE;
}

// cell_state 的 C++ 表示；cell_state_name 返回与 Python 相同的
// "stone" / "open" / "close" 文本，便于调试和差分核对。
enum class CellState : int {
    Close = 0,
    Open = 1,
    Stone = 2,
};

inline constexpr std::string_view cell_state_name(CellState state) noexcept {
    switch (state) {
        case CellState::Stone: return "stone";
        case CellState::Open: return "open";
        case CellState::Close: return "close";
    }
    return "close";
}

// 扫描状态：越界或对方子/非空非己方子为 Close；空位为 Open；己方子为 Stone。
// 与 utils.py 完全一致：不校验 player 是否为黑白。
CellState cell_state(const Board& board, int r, int c, int player) noexcept;

// 生成 15×15 全 EMPTY 棋盘。
Board empty_board() noexcept;

// 直接修改 board：越界或目标非空返回 false；否则落子并返回 true。
// 与 utils.py 一致，不校验 player 取值。
bool place(Board& board, int r, int c, int player) noexcept;

// (r,c) 周围 radius 格内所有合法坐标，不含自身；遍历顺序为 dr 外层、dc 内层，
// 与 utils.py 的 neighbors 完全一致。
std::vector<Point> neighbors(int r, int c, int radius = 2);

// 该点周围 radius 格内是否存在任意棋子（不含自身）。
bool has_stone_nearby(const Board& board, int r, int c, int radius = 2) noexcept;

// ============================================================
// game.py 核心棋规、坐标与成五
// ============================================================

// 假设 player 已在 (r,c) 落子后，四方向是否形成连续 >=5。
// 与 game.py 完全一致：不要求 board[r][c] == player，也不修改棋盘；
// 用于判断空点落子是否成五。
bool check_win(const Board& board, int r, int c, int player) noexcept;

// 黑先：偶数手轮到 BLACK，奇数手轮到 WHITE。
int current_player(std::size_t move_count) noexcept;

// 棋盘已下满（225 子）视为和棋条件；是否成五由调用方优先用 check_win 判断。
bool is_draw(std::size_t move_count) noexcept;

// 空点合法性：在棋盘内且当前位置为空。
bool is_legal_move(const Board& board, int r, int c) noexcept;

// 零基 (r,c) → 显示坐标，如 (7,7) → "H8"（列 A-O，行 1-15）。
// 越界抛出 std::out_of_range，避免静默生成非法坐标。
std::string coord(int r, int c);

// 显示坐标（大写 A-O + 1-15）→ 零基 (r,c)；解析失败返回 nullopt。
std::optional<Point> parse_coord(std::string_view text) noexcept;

// ============================================================
// 对称：search.py 的 D4 变换与 opening_book.py 的 0..7 编号
// ============================================================

inline Point ident(int r, int c) noexcept { return {r, c}; }
inline Point rot90(int r, int c) noexcept { return {c, SIZE - 1 - r}; }
inline Point rot180(int r, int c) noexcept { return {SIZE - 1 - r, SIZE - 1 - c}; }
inline Point rot270(int r, int c) noexcept { return {SIZE - 1 - c, r}; }
inline Point mir_h(int r, int c) noexcept { return {SIZE - 1 - r, c}; }
inline Point mir_v(int r, int c) noexcept { return {r, SIZE - 1 - c}; }
inline Point mir_d1(int r, int c) noexcept { return {c, r}; }
inline Point mir_d2(int r, int c) noexcept { return {SIZE - 1 - c, SIZE - 1 - r}; }

// opening_book.py 的 transform_point / inverse_point：
// symmetry 有效范围 0..7，顺序为恒等、rot90、rot180、rot270，
// 随后先做水平镜像（c 轴翻转）再按 symmetry%4 旋转；
// 注意该顺序与 search.py 的 _SYMMETRY_TRANSFORMS 不同，各按源码保留。
// symmetry >= 4 时先翻转 c，再旋转 symmetry % 4 次： (r,c) -> (c,SIZE-1-r)。
Point transform_point(int r, int c, int symmetry) noexcept;
Point inverse_point(int r, int c, int symmetry) noexcept;

// memory.py 的单点 8 对称归一化：8 个等价坐标中字典序最小者。
Point canonical_point(int r, int c) noexcept;

// 盘面与行棋方的规范键，字段顺序与 Python 元组
// (player, (black...), (white...)) 一致；可比较、排序。
struct CanonicalKey {
    int player = EMPTY;
    std::vector<int> black;  // 排序后的 r*15+c 下标
    std::vector<int> white;

    bool operator==(const CanonicalKey&) const = default;
    auto operator<=>(const CanonicalKey&) const = default;
};

// 返回 (最小规范键, 对应 symmetry)；相同键时保留最小 symmetry，与 Python 的
// min(choices) 一致。player 非 BLACK/WHITE 或盘面含非法子时抛出
// std::invalid_argument。
std::pair<CanonicalKey, int> canonical_position_key(const Board& board, int player);

}  // namespace gomoku
