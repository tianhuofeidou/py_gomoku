#include "utils/utils.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <string>

namespace gomoku {

CellState cell_state(const Board& board, int r, int c, int player) noexcept {
    if (!in_board(r, c)) {
        return CellState::Close;
    }
    const int value = board[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)];
    if (value == player) {
        return CellState::Stone;
    }
    if (value == EMPTY) {
        return CellState::Open;
    }
    return CellState::Close;
}

Board empty_board() noexcept {
    Board board{};
    return board;
}

bool place(Board& board, int r, int c, int player) noexcept {
    if (!in_board(r, c) ||
        board[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] != EMPTY) {
        return false;
    }
    board[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] = player;
    return true;
}

std::vector<Point> neighbors(int r, int c, int radius) {
    std::vector<Point> result;
    for (int dr = -radius; dr <= radius; ++dr) {
        for (int dc = -radius; dc <= radius; ++dc) {
            if (dr == 0 && dc == 0) {
                continue;
            }
            const int rr = r + dr;
            const int cc = c + dc;
            if (in_board(rr, cc)) {
                result.emplace_back(rr, cc);
            }
        }
    }
    return result;
}

bool has_stone_nearby(const Board& board, int r, int c, int radius) noexcept {
    for (int dr = -radius; dr <= radius; ++dr) {
        for (int dc = -radius; dc <= radius; ++dc) {
            if (dr == 0 && dc == 0) {
                continue;
            }
            const int rr = r + dr;
            const int cc = c + dc;
            if (in_board(rr, cc) &&
                board[static_cast<std::size_t>(rr)][static_cast<std::size_t>(cc)] != EMPTY) {
                return true;
            }
        }
    }
    return false;
}

bool check_win(const Board& board, int r, int c, int player) noexcept {
    for (const auto& direction : DIRECTIONS) {
        const int dr = direction.first;
        const int dc = direction.second;
        int count = 1;
        for (int step = 1; step <= 4; ++step) {
            const int rr = r + dr * step;
            const int cc = c + dc * step;
            if (!in_board(rr, cc) ||
                board[static_cast<std::size_t>(rr)][static_cast<std::size_t>(cc)] != player) {
                break;
            }
            ++count;
        }
        for (int step = 1; step <= 4; ++step) {
            const int rr = r - dr * step;
            const int cc = c - dc * step;
            if (!in_board(rr, cc) ||
                board[static_cast<std::size_t>(rr)][static_cast<std::size_t>(cc)] != player) {
                break;
            }
            ++count;
        }
        if (count >= 5) {
            return true;
        }
    }
    return false;
}

int current_player(std::size_t move_count) noexcept {
    return move_count % 2 == 0 ? BLACK : WHITE;
}

bool is_draw(std::size_t move_count) noexcept {
    return move_count >= static_cast<std::size_t>(SIZE * SIZE);
}

bool is_legal_move(const Board& board, int r, int c) noexcept {
    return in_board(r, c) &&
           board[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] == EMPTY;
}

std::string coord(int r, int c) {
    if (!in_board(r, c)) {
        throw std::out_of_range("coord out of board");
    }
    std::string result;
    result.reserve(3);
    result.push_back(COLUMNS[static_cast<std::size_t>(c)]);
    result += std::to_string(r + 1);
    return result;
}

std::optional<Point> parse_coord(std::string_view text) noexcept {
    if (text.size() < 2 || text.size() > 3) {
        return std::nullopt;
    }
    const char column = text[0];
    if (column < 'A' || column > 'O') {
        return std::nullopt;
    }
    int row = 0;
    for (std::size_t i = 1; i < text.size(); ++i) {
        const char ch = text[i];
        if (ch < '0' || ch > '9') {
            return std::nullopt;
        }
        row = row * 10 + (ch - '0');
    }
    if (row < 1 || row > SIZE) {
        return std::nullopt;
    }
    return Point{row - 1, column - 'A'};
}

Point transform_point(int r, int c, int symmetry) noexcept {
    if (symmetry >= 4) {
        c = SIZE - 1 - c;
    }
    const int rotations = symmetry % 4;
    for (int i = 0; i < rotations; ++i) {
        const int next_r = c;
        const int next_c = SIZE - 1 - r;
        r = next_r;
        c = next_c;
    }
    return {r, c};
}

Point inverse_point(int r, int c, int symmetry) noexcept {
    const int rotations = symmetry % 4;
    for (int i = 0; i < rotations; ++i) {
        const int next_r = SIZE - 1 - c;
        const int next_c = r;
        r = next_r;
        c = next_c;
    }
    if (symmetry >= 4) {
        c = SIZE - 1 - c;
    }
    return {r, c};
}

Point canonical_point(int r, int c) noexcept {
    Point best{r, c};
    for (int symmetry = 0; symmetry < 8; ++symmetry) {
        const Point transformed = transform_point(r, c, symmetry);
        if (transformed < best) {
            best = transformed;
        }
    }
    return best;
}

std::pair<CanonicalKey, int> canonical_position_key(const Board& board, int player) {
    if (player != BLACK && player != WHITE) {
        throw std::invalid_argument("canonical_position_key: bad player");
    }
    struct Stone {
        int r;
        int c;
        int color;
    };
    std::vector<Stone> stones;
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            const int color = board[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)];
            if (color == EMPTY) {
                continue;
            }
            if (color != BLACK && color != WHITE) {
                throw std::invalid_argument("canonical_position_key: bad cell");
            }
            stones.push_back(Stone{r, c, color});
        }
    }

    std::optional<CanonicalKey> best;
    int best_symmetry = 0;
    for (int symmetry = 0; symmetry < 8; ++symmetry) {
        CanonicalKey key;
        key.player = player;
        for (const Stone& stone : stones) {
            const Point point = transform_point(stone.r, stone.c, symmetry);
            const int index = point.first * SIZE + point.second;
            if (stone.color == BLACK) {
                key.black.push_back(index);
            } else {
                key.white.push_back(index);
            }
        }
        std::sort(key.black.begin(), key.black.end());
        std::sort(key.white.begin(), key.white.end());
        if (!best.has_value() || key < *best) {
            best = std::move(key);
            best_symmetry = symmetry;
        }
    }
    return {*best, best_symmetry};
}

}  // namespace gomoku
