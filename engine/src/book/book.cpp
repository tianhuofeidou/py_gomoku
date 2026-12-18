#include "book/book.hpp"

#include "utils/utils.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace gomoku::book_data {
struct PackedMove {
    std::uint32_t offset;
    std::uint8_t black_count, white_count, player, r, c;
};
struct PackedFront {
    PackedMove move;
    FrontKind kind;
    std::optional<int> score;
    const char* score_kind;
    const char* view;
    const char* source;
};
}  // namespace gomoku::book_data

#if !__has_include("book/book_data.inc")
#error "engine/data/book/book_data.inc is missing; run engine/tools/generate_book_data.py before building"
#endif
#include "book/book_data.inc"

namespace gomoku {
namespace {

using MoveMap = std::unordered_map<PositionKey, Point, PositionKeyHash>;
using FrontMap = std::unordered_map<PositionKey, std::vector<FrontRecord>, PositionKeyHash>;

bool contains_cell(const std::vector<int>& cells, int cell) {
    return std::find(cells.begin(), cells.end(), cell) != cells.end();
}

bool cells_intersect(const std::vector<int>& a, const std::vector<int>& b) {
    for (const int cell : a) {
        if (contains_cell(b, cell)) return true;
    }
    return false;
}

int total_stones(const Board& board) {
    int count = 0;
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] != EMPTY) ++count;
        }
    }
    return count;
}

int own_stones(const Board& board, int player) {
    int count = 0;
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] == player) ++count;
        }
    }
    return count;
}

bool valid_front_kind(FrontKind kind) {
    switch (kind) {
        case FrontKind::Primary:
        case FrontKind::Policy:
        case FrontKind::Coverage:
        case FrontKind::Unrated:
            return true;
    }
    return false;
}

bool key_less(const PositionKey& a, const PositionKey& b) {
    if (a.player != b.player) return a.player < b.player;
    if (a.black != b.black) return a.black < b.black;
    return a.white < b.white;
}

int python_floor_div(int value, int divisor) {
    int quotient = value / divisor;
    const int remainder = value % divisor;
    if (remainder != 0 && ((remainder < 0) != (divisor < 0))) --quotient;
    return quotient;
}

int python_mod(int value, int divisor) {
    int remainder = value % divisor;
    if (remainder != 0 && ((remainder < 0) != (divisor < 0))) remainder += divisor;
    return remainder;
}

// 数组中每行的黑子和白子连续存放。默认建索引时逐行解码，避免常驻两套记录。
OpeningRecord unpack(const book_data::PackedMove& row) {
    const auto size = book_data::kStones.size();
    if (row.offset > size || static_cast<std::size_t>(row.black_count + row.white_count) > size - row.offset) {
        throw std::invalid_argument("invalid packed opening range");
    }
    const auto first = book_data::kStones.begin() + row.offset;
    const auto split = first + row.black_count;
    return {row.player, {first, split}, {split, split + row.white_count}, row.r, row.c};
}

FrontRecord unpack(const book_data::PackedFront& row) {
    auto move = unpack(row.move);
    auto text = [](const char* s) -> std::optional<std::string> {
        if (s) return std::string(s);
        return std::nullopt;
    };
    return {move.player, std::move(move.black), std::move(move.white), move.r, move.c,
            row.kind, row.score, text(row.score_kind), text(row.view), row.source};
}

// 自定义开局库已是原格式，复用同一套校验和索引逻辑。
const OpeningRecord& unpack(const OpeningRecord& row) { return row; }
const FrontRecord& unpack(const FrontRecord& row) { return row; }

template<class Rows>
auto unpack_all(const Rows& rows) {
    std::vector<decltype(unpack(rows.front()))> result;
    result.reserve(rows.size());
    for (const auto& row : rows) result.push_back(unpack(row));
    return result;
}

MoveMap index_records(const auto& records) {
    MoveMap moves;
    moves.reserve(records.size() * 2 + 1);
    for (const auto& raw : records) {
        const auto& record = unpack(raw);
        if (record.player != BLACK && record.player != WHITE) {
            throw std::invalid_argument("invalid opening record");
        }
        if (record.r < 0 || record.r >= SIZE || record.c < 0 || record.c >= SIZE) {
            throw std::invalid_argument("invalid opening record");
        }
        const int move_cell = record.r * SIZE + record.c;
        if (contains_cell(record.black, move_cell) || contains_cell(record.white, move_cell)
                || cells_intersect(record.black, record.white)) {
            throw std::invalid_argument("invalid opening record");
        }
        PositionKey key{record.player, record.black, record.white};
        const Point move{record.r, record.c};
        const auto existing = moves.find(key);
        if (existing != moves.end() && existing->second != move) {
            throw std::invalid_argument("conflicting opening records");
        }
        moves.insert_or_assign(std::move(key), move);
    }
    return moves;
}

FrontMap index_front_rows(const auto& rows) {
    FrontMap data;
    data.reserve(rows.size() * 2 + 1);
    for (const auto& raw : rows) {
        const auto& row = unpack(raw);
        if (row.player != BLACK && row.player != WHITE) {
            throw std::invalid_argument("invalid front player");
        }
        if (!valid_front_kind(row.kind)) {
            throw std::invalid_argument("invalid front kind");
        }
        if (row.r < 0 || row.r >= SIZE || row.c < 0 || row.c >= SIZE) {
            throw std::invalid_argument("invalid front move");
        }
        const int move_cell = row.r * SIZE + row.c;
        if (contains_cell(row.black, move_cell) || contains_cell(row.white, move_cell)
                || cells_intersect(row.black, row.white)) {
            throw std::invalid_argument("occupied front move");
        }
        if (row.kind == FrontKind::Coverage && !row.score.has_value()) {
            throw std::invalid_argument("scored coverage candidate must carry its score");
        }
        if (row.score.has_value()) {
            const bool score_kind_ok = row.score_kind.has_value()
                && (*row.score_kind == "cp" || *row.score_kind == "mate");
            const bool view_ok = row.view.has_value()
                && (*row.view == "black" || *row.view == "white");
            if (!score_kind_ok || !view_ok) {
                throw std::invalid_argument("invalid front evaluation");
            }
        }
        if (row.source.empty()) {
            throw std::invalid_argument("front candidate must carry its source");
        }
        PositionKey key{row.player, row.black, row.white};
        auto& bucket = data[key];
        for (const auto& existing : bucket) {
            if (existing.r == row.r && existing.c == row.c) {
                throw std::invalid_argument("conflicting front candidates");
            }
        }
        bucket.push_back(row);
    }
    return data;
}

void validate_alternatives(const MoveMap& moves, const MoveMap& alternatives) {
    for (const auto& [key, move] : alternatives) {
        const auto primary = moves.find(key);
        if (primary == moves.end() || primary->second == move) {
            throw std::invalid_argument("alternative must have a distinct primary opening move");
        }
    }
}

void validate_study_candidates(const MoveMap& candidates) {
    for (const auto& [key, move] : candidates) {
        (void)move;
        if (key.black.size() + key.white.size() < 6) {
            throw std::invalid_argument("study candidates must follow both players first three moves");
        }
    }
}

int compute_max_stones(const MoveMap& moves, const MoveMap& candidates) {
    int maximum = -1;
    const auto visit = [&maximum](const MoveMap& map) {
        for (const auto& [key, move] : map) {
            (void)move;
            const int stones = static_cast<int>(key.black.size() + key.white.size());
            maximum = std::max(maximum, stones);
        }
    };
    visit(moves);
    visit(candidates);
    return maximum;
}

std::vector<FrontRecord> derive_custom_front(const std::vector<OpeningRecord>& records) {
    std::vector<FrontRecord> rows;
    rows.reserve(records.size());
    for (const auto& record : records) {
        rows.push_back(FrontRecord{
            record.player, record.black, record.white, record.r, record.c,
            FrontKind::Primary, std::nullopt, std::nullopt, std::nullopt, "custom-book"
        });
    }
    return rows;
}

}  // namespace

std::size_t PositionKeyHash::operator()(const PositionKey& key) const noexcept {
    std::size_t seed = std::hash<int>{}(key.player);
    const auto combine = [&seed](std::size_t value) {
        seed ^= value + static_cast<std::size_t>(0x9e3779b97f4a7c15ULL)
            + (seed << 6U) + (seed >> 2U);
    };
    combine(key.black.size());
    for (const int cell : key.black) combine(std::hash<int>{}(cell));
    combine(key.white.size());
    for (const int cell : key.white) combine(std::hash<int>{}(cell));
    return seed;
}

std::string_view front_kind_name(const FrontKind kind) noexcept {
    switch (kind) {
        case FrontKind::Primary: return "primary";
        case FrontKind::Policy: return "policy";
        case FrontKind::Coverage: return "coverage";
        case FrontKind::Unrated: return "unrated";
    }
    return "";
}

std::optional<FrontKind> parse_front_kind(const std::string_view name) noexcept {
    if (name == "primary") return FrontKind::Primary;
    if (name == "policy") return FrontKind::Policy;
    if (name == "coverage") return FrontKind::Coverage;
    if (name == "unrated") return FrontKind::Unrated;
    return std::nullopt;
}

Point transform_point(const Point point, const int symmetry) noexcept {
    return transform_point(point.first, point.second, symmetry);
}

Point inverse_point(const Point point, const int symmetry) noexcept {
    return inverse_point(point.first, point.second, symmetry);
}

CanonicalPosition canonical_position(const Board& board, const int player) {
    if (player != BLACK && player != WHITE) {
        throw std::invalid_argument("bad player");
    }
    struct Stone {
        int r;
        int c;
        int color;
    };
    std::vector<Stone> stones;
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            const int color = board[r][c];
            if (color == EMPTY) continue;
            if (color != BLACK && color != WHITE) {
                throw std::invalid_argument("bad board cell");
            }
            stones.push_back(Stone{r, c, color});
        }
    }

    bool have_best = false;
    PositionKey best_key;
    int best_symmetry = 0;
    for (int symmetry = 0; symmetry < 8; ++symmetry) {
        PositionKey key{player, {}, {}};
        key.black.reserve(stones.size());
        key.white.reserve(stones.size());
        for (const auto& stone : stones) {
            const Point point = transform_point(stone.r, stone.c, symmetry);
            const int cell = point.first * SIZE + point.second;
            if (stone.color == BLACK) key.black.push_back(cell);
            else key.white.push_back(cell);
        }
        std::sort(key.black.begin(), key.black.end());
        std::sort(key.white.begin(), key.white.end());
        if (!have_best || key_less(key, best_key)) {
            have_best = true;
            best_key = std::move(key);
            best_symmetry = symmetry;
        }
    }
    return CanonicalPosition{std::move(best_key), best_symmetry};
}

bool front_phase(const Board& board) noexcept {
    return total_stones(board) <= FRONT_STONES_BEFORE;
}

bool front_takeover_eligible(const Board& board, const int player) noexcept {
    return total_stones(board) <= FRONT_STONES_BEFORE && own_stones(board, player) < 3;
}

const std::vector<OpeningRecord>& packaged_opening_records() noexcept {
    static const auto rows = unpack_all(book_data::kOpeningRecords);
    return rows;
}

const std::vector<OpeningRecord>& packaged_opening_alternatives() noexcept {
    static const auto rows = unpack_all(book_data::kOpeningAlternatives);
    return rows;
}

const std::vector<OpeningRecord>& packaged_study_candidates() noexcept {
    static const auto rows = unpack_all(book_data::kStudyCandidates);
    return rows;
}

const std::vector<FrontRecord>& packaged_front_records() noexcept {
    static const auto rows = unpack_all(book_data::kFrontRecords);
    return rows;
}

const BookProvenance& packaged_book_provenance() noexcept {
    return book_data::kBookProvenance;
}

const FrontProvenance& packaged_front_provenance() noexcept {
    return book_data::kFrontProvenance;
}

struct OpeningBook::Impl {
    MoveMap moves;
    MoveMap candidates;
    MoveMap alternatives;
    FrontMap front;
    int max_stones = -1;
    FrontProvenance front_provenance;

    std::vector<Point> lookup_choices(const Board& board, int player) const {
        if (total_stones(board) > max_stones) return {};
        const CanonicalPosition canonical = canonical_position(board, player);
        const auto primary = moves.find(canonical.key);
        if (primary == moves.end()) return {};
        std::vector<Point> choices;
        choices.reserve(2);
        choices.push_back(inverse_point(primary->second, canonical.symmetry));
        const auto alternative = alternatives.find(canonical.key);
        if (alternative != alternatives.end()) {
            choices.push_back(inverse_point(alternative->second, canonical.symmetry));
        }
        for (const Point& point : choices) {
            if (board[point.first][point.second] != EMPTY) {
                throw std::invalid_argument("occupied opening move");
            }
        }
        return choices;
    }

    std::optional<Point> lookup(const Board& board, int player) const {
        const std::vector<Point> choices = lookup_choices(board, player);
        if (!choices.empty()) return choices.front();
        if (own_stones(board, player) < 3 || total_stones(board) > max_stones) {
            return std::nullopt;
        }
        const CanonicalPosition canonical = canonical_position(board, player);
        const auto move = candidates.find(canonical.key);
        if (move == candidates.end()) return std::nullopt;
        const Point point = inverse_point(move->second, canonical.symmetry);
        if (board[point.first][point.second] != EMPTY) {
            throw std::invalid_argument("occupied study move");
        }
        return point;
    }

    std::vector<FrontChoice> front_choices(const Board& board, int player) const {
        if (total_stones(board) > FRONT_STONES_BEFORE) return {};
        const CanonicalPosition canonical = canonical_position(board, player);
        const auto rows = front.find(canonical.key);
        if (rows == front.end()) return {};
        std::vector<FrontChoice> result;
        result.reserve(rows->second.size());
        for (const auto& row : rows->second) {
            const Point point = inverse_point(row.r, row.c, canonical.symmetry);
            if (board[point.first][point.second] != EMPTY) {
                throw std::invalid_argument("occupied front move");
            }
            result.push_back(FrontChoice{
                point, row.kind, row.score, row.score_kind, row.view, row.source
            });
        }
        return result;
    }

    FrontMove front_move(const Board& board, int player, int symmetry) const {
        if (total_stones(board) > FRONT_STONES_BEFORE) return {};
        const CanonicalPosition canonical = canonical_position(board, player);
        const auto rows = front.find(canonical.key);
        if (rows == front.end()) return {};

        std::vector<const FrontRecord*> policies;
        for (const auto& row : rows->second) {
            if (row.kind == FrontKind::Policy) policies.push_back(&row);
        }
        const FrontRecord* chosen = nullptr;
        if (!policies.empty()) {
            const int quotient = python_floor_div(symmetry, 4);
            const int index = python_mod(quotient, static_cast<int>(policies.size()));
            chosen = policies[static_cast<std::size_t>(index)];
        } else {
            for (const auto& row : rows->second) {
                if (row.kind == FrontKind::Primary) {
                    chosen = &row;
                    break;
                }
            }
            if (chosen == nullptr) return {};
        }
        const Point point = inverse_point(chosen->r, chosen->c, canonical.symmetry);
        if (board[point.first][point.second] != EMPTY) {
            throw std::invalid_argument("occupied front move");
        }
        return FrontMove{std::optional<Point>{point},
                         std::optional<std::string>{chosen->source}};
    }
};

OpeningBook::OpeningBook() {
    auto data = std::make_shared<Impl>();
    data->moves = index_records(book_data::kOpeningRecords);
    data->candidates = index_records(book_data::kStudyCandidates);
    validate_study_candidates(data->candidates);
    data->alternatives = index_records(book_data::kOpeningAlternatives);
    validate_alternatives(data->moves, data->alternatives);
    data->front = index_front_rows(book_data::kFrontRecords);
    data->max_stones = compute_max_stones(data->moves, data->candidates);
    data->front_provenance = packaged_front_provenance();
    impl_ = std::move(data);
}

OpeningBook::OpeningBook(const std::vector<OpeningRecord>& records,
                         std::optional<std::vector<OpeningRecord>> alternatives,
                         std::optional<std::vector<FrontRecord>> front) {
    auto data = std::make_shared<Impl>();
    data->moves = index_records(records);
    // 自定义记录时研究线固定为空，与 Python `records is RECORDS` 分支一致。
    data->candidates.clear();
    validate_study_candidates(data->candidates);
    const std::vector<OpeningRecord> no_alternatives;
    data->alternatives = index_records(alternatives ? *alternatives : no_alternatives);
    validate_alternatives(data->moves, data->alternatives);
    if (front.has_value()) {
        data->front = index_front_rows(*front);
    } else {
        data->front = index_front_rows(derive_custom_front(records));
    }
    data->max_stones = compute_max_stones(data->moves, data->candidates);
    data->front_provenance = FrontProvenance{};
    impl_ = std::move(data);
}

std::optional<Point> OpeningBook::lookup(const Board& board, const int player) const {
    return impl_->lookup(board, player);
}

std::vector<Point> OpeningBook::lookup_choices(const Board& board, const int player) const {
    return impl_->lookup_choices(board, player);
}

std::vector<FrontChoice> OpeningBook::front_choices(const Board& board, const int player) const {
    return impl_->front_choices(board, player);
}

FrontMove OpeningBook::front_move(const Board& board, const int player, const int symmetry) const {
    return impl_->front_move(board, player, symmetry);
}

const FrontProvenance& OpeningBook::front_provenance() const noexcept {
    return impl_->front_provenance;
}

int OpeningBook::max_stones() const noexcept {
    return impl_->max_stones;
}

OpeningMove opening_move(const OpeningBook& book, const Board& board,
                         const int player, const int symmetry) {
    Board view{};
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            const int color = board[r][c];
            if (color == EMPTY) continue;
            const Point point = transform_point(r, c, symmetry);
            view[point.first][point.second] = color;
        }
    }
    FrontMove move = book.front_move(view, player, symmetry);
    if (!move.point.has_value()) return {};
    const Point original = inverse_point(*move.point, symmetry);
    return OpeningMove{std::optional<Point>{original}, move.source};
}

OpeningMove opening_move(const OpeningBook& book, const Board& board,
                         const int player, const WeightedPoints& tactical,
                         const int symmetry) {
    (void)tactical;
    return opening_move(book, board, player, symmetry);
}

std::optional<Point> opening_fallback(const Board& board, const int player,
                                      const WeightedPoints& tactical) {
    struct Occupied {
        int r;
        int c;
        int color;
    };
    std::vector<Occupied> occupied;
    std::vector<Point> mine;
    std::vector<Point> other;
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            const int color = board[r][c];
            if (color == EMPTY) continue;
            occupied.push_back(Occupied{r, c, color});
            if (color == player) mine.emplace_back(r, c);
            else other.emplace_back(r, c);
        }
    }
    if (occupied.empty()) return Point{SIZE / 2, SIZE / 2};

    using GeometryKey = std::tuple<int, int, int, int, int, int>;
    const auto geometry = [&](const Point point) -> GeometryKey {
        const int r = point.first;
        const int c = point.second;
        int near_mine = 0;
        int near_other = 0;
        for (const auto& [rr, cc] : mine) {
            if (std::max(std::abs(r - rr), std::abs(c - cc)) == 1) ++near_mine;
        }
        for (const auto& [rr, cc] : other) {
            if (std::max(std::abs(r - rr), std::abs(c - cc)) == 1) ++near_other;
        }
        int distance = std::numeric_limits<int>::max();
        for (const auto& stone : occupied) {
            distance = std::min(distance,
                std::max(std::abs(r - stone.r), std::abs(c - stone.c)));
        }
        const int center_distance = std::max(
            std::abs(r - SIZE / 2), std::abs(c - SIZE / 2));
        return GeometryKey{
            (near_mine > 0 && near_other > 0) ? 1 : 0,
            near_mine + near_other,
            -distance,
            -center_distance,
            -r,
            -c
        };
    };

    if (!tactical.empty()) {
        bool have_best = false;
        Point best_point{0, 0};
        double best_weight = 0.0;
        GeometryKey best_geometry{};
        for (const auto& [point, weight] : tactical) {
            const GeometryKey key = geometry(point);
            if (!have_best || weight > best_weight
                    || (weight == best_weight && key > best_geometry)) {
                have_best = true;
                best_point = point;
                best_weight = weight;
                best_geometry = key;
            }
        }
        return have_best ? std::optional<Point>{best_point} : std::nullopt;
    }

    bool have_best = false;
    Point best_point{0, 0};
    GeometryKey best_geometry{};
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] != EMPTY) continue;
            const Point point{r, c};
            const GeometryKey key = geometry(point);
            if (!have_best || key > best_geometry) {
                have_best = true;
                best_point = point;
                best_geometry = key;
            }
        }
    }
    if (!have_best) return std::nullopt;
    return best_point;
}

}  // namespace gomoku
