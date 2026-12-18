#include "state/state.hpp"

#include "pattern/pattern.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdlib>
#include <stdexcept>

namespace gomoku {
namespace {

constexpr std::array<Point, 4> axes{{{0, 1}, {1, 0}, {1, 1}, {1, -1}}};
constexpr std::array<int, 8> symmetry_slots{-1, 0, 1, 0, 2, 3, 4, 5};
constexpr std::array<std::string_view, 6> tactical_keys{
    "w_five", "b_five", "w_vcf", "b_vcf", "w_d33", "b_d33"};
constexpr std::array<double, 2> default_dist{1., .5}, default_dir{2., .5};

constexpr bool inside(int r, int c) noexcept {
    return r >= 0 && r < SIZE && c >= 0 && c < SIZE;
}
constexpr int index_of(int r, int c) noexcept { return r * SIZE + c; }
constexpr int tactical_slot(int grade) noexcept {
    return grade == 0 ? 0 : grade <= 3 ? 1 : grade == 4 ? 2 : -1;
}
constexpr bool ordinary_grade(int grade) noexcept {
    return grade == 3 || (grade >= 5 && grade <= 16);
}
double prox_weight(int dr, int dc, const std::array<double, 2>& dist,
                   const std::array<double, 2>& dir) noexcept {
    const int r = std::abs(dr), c = std::abs(dc);
    return dist[std::max(r, c)-1] * dir[(r == 0 || c == 0 || r == c) ? 0 : 1];
}

// Used only for independent probes, never updates Search state.
class Placed {
public:
    Placed(int& cell, int player) noexcept : cell_(cell), old_(cell) { cell_ = player; }
    ~Placed() { cell_ = old_; }
    Placed(const Placed&) = delete;
    Placed& operator=(const Placed&) = delete;
private:
    int& cell_;
    int old_;
};

struct SourceWindow { Search::Bits inside, ends; };
struct SourceWindows { std::array<SourceWindow, 5> windows{}; int count = 0; };
struct WindowTable {
    std::array<std::array<std::array<SourceWindows, 2>, 4>, Search::cell_count> cells{};
    WindowTable() noexcept {
        for (int i = 0; i < Search::cell_count; ++i) {
            const int r = i / SIZE, c = i % SIZE;
            for (int a = 0; a < 4; ++a) {
                const auto [dr, dc] = axes[a];
                const int stride = dr * SIZE + dc;
                for (int margin = 0; margin <= 1; ++margin) {
                    const int len = 5 - margin;
                    auto& group = cells[i][a][margin];
                    for (int start = 1 - len; start <= 0; ++start) {
                        const int end = start + len - 1;
                        if (!inside(r + (start-margin)*dr, c + (start-margin)*dc) ||
                            !inside(r + (end+margin)*dr, c + (end+margin)*dc)) continue;
                        auto& window = group.windows[group.count++];
                        for (int k = start; k <= end; ++k)
                            if (k) window.inside.set(i + k * stride);
                        if (margin) {
                            window.ends.set(i + (start-1)*stride);
                            window.ends.set(i + (end+1)*stride);
                        }
                    }
                }
            }
        }
    }
};

const auto& source_windows() noexcept {
    static const WindowTable table;
    return table.cells;
}

const PatternAnalyzer& default_pattern() {
    static const PatternAnalyzer instance;
    return instance;
}

} // namespace

namespace {
// Encode each ray in base 3: empty, friendly, blocked (including the edge).
struct PromotionTable {
    struct Masks { unsigned char four{}, three{}, double_four{}; };
    std::array<Masks,6561> entries{};
    std::array<std::array<std::array<unsigned char,8>,4>,Search::cell_count> rays{};
    std::array<std::array<Search::Bits,2>,4> starts{};
    static constexpr int delta(int j) { return j < 4 ? j-4 : j-3; }

    PromotionTable() {
        for (int q=0; q<Search::cell_count; ++q) for (int a=0; a<4; ++a) {
            const auto [dr,dc] = axes[a];
            auto offset = [&](int k) {
                const int r=q/SIZE+k*dr, c=q%SIZE+k*dc;
                return inside(r,c) ? r*SIZE+c : Search::cell_count;
            };
            for (int j=0; j<8; ++j) rays[q][a][j]=static_cast<unsigned char>(offset(delta(j)));
            for (int d : {2,3}) if (offset(4+d)<Search::cell_count) starts[a][d-2].set(q);
        }
        Board line{};
        constexpr int mid = SIZE/2;
        line[mid][mid]=BLACK;
        for (int code=0; code<static_cast<int>(entries.size()); ++code) {
            int v=code;
            for (int j=0; j<8; ++j,v/=3) line[mid][mid+delta(j)]=v%3;
            auto& m=entries[code];
            for (int j=0; j<8; ++j) {
                auto& cell=line[mid][mid+delta(j)];
                if (cell!=EMPTY) continue;
                const Placed stone(cell,BLACK);
                const int level=default_pattern().direction_level_scan(line,mid,mid,BLACK,0,1);
                const auto bit=static_cast<unsigned char>(1u<<j);
                if (level==2) m.four |= bit;
                if (level==3) m.three |= bit;
                if (level==DIR_DOUBLE_FOUR) m.double_four |= bit;
            }
        }
    }
};
} // namespace

Search::Promotions Search::promotions(int player, bool only44) const {
    static const PromotionTable table;
    Promotions result{};
    const auto& own=position_[player-1];
    const auto& other=position_[2-player];
    const Bits active=immediate_attacks(player);
    // P changes exactly one axis through Q. Reuse the other three directions.
    auto check = [&](int q,int a,int old) {
        const auto& line=table.rays[q][a];
        int code=0;
        for (int j=7;j>=0;--j) {
            const int i=line[j];
            code=code*3 + (i==cell_count || other[i] ? 2 : int(own[i]));
        }
        const auto m=table.entries[code];
        unsigned mask=m.four | m.double_four | (only44 ? 0 : m.three);
        while (mask) {
            const int j=std::countr_zero(mask);
            mask &= mask-1;
            auto levels=direction_levels(player,q);
            levels[a]=(m.four & (1u<<j)) ? 2 : (m.three & (1u<<j)) ? 3 : DIR_DOUBLE_FOUR;
            const int grade=classify_levels(levels);
            if (grade>=old) continue;
            // P and Q determine a unique axis. A second hit on P means
            // a distinct Q; use it for move ordering only.
            if (!only44 && (grade==3 || grade==4) &&
                (result.p43[line[j]] || result.p33[line[j]]))
                result.multiple.set(line[j]);
            if (grade==2) result.p44.set(line[j]);
            if (!only44 && grade==3) result.p43.set(line[j]);
            if (!only44 && grade==4) result.p33.set(line[j]);
        }
    };
    for (int q=0;q<cell_count;++q) if (active[q]) {
        const int old=subclass(player,q/SIZE,q%SIZE);
        if (old<=2) continue;
        for (int a=0;a<4;++a) check(q,a,old);
    }
    // With no initial three or four, both P and Q must belong to both
    // five-cell windows. The only double fours are X.XXX.X and XX.XX.XX.
    const Bits empty=~(own|other);
    for (int a=0;a<4;++a) for (int d : {2,3}) {
        const int step=axes[a].first*SIZE+axes[a].second;
        Bits starts=table.starts[a][d-2] & own & (own>>((4+d)*step));
        if (starts.none()) continue;
        starts &= (empty>>((d-1)*step)) & (empty>>(5*step));
        if (d==3) starts &= (own>>step) & (own>>(6*step));
        if (starts.none()) continue;
        for (int i=0;i<cell_count;++i) if (starts[i]) {
            int gaps=0, stones=0;
            for (int k=d;k<=4;++k) {
                gaps+=empty[i+k*step];
                stones+=own[i+k*step];
            }
            if (gaps!=2 || stones!=3-d) continue;
            for (int k=d;k<=4;++k) {
                const int q=i+k*step;
                if (empty[q] && !active[q]) check(q,a,subclass(player,q/SIZE,q%SIZE));
            }
        }
    }
    return result;
}

// A counter chain can supply stones for either of the two fours at Q.
// Use its union only as an upper bound. Forced replies and move order
// are verified by the ordinary MIN/MAX recursion, never by this filter.
bool Search::can_support_p44(int player, const Bits& additions, const Bits& blocks) const {
    const auto& own=position_[player-1];
    const auto& enemy=position_[2-player];
    const Bits free=~(own|enemy);
    for (int p=0;p<cell_count;++p) if (blocks[p] && free[p]) {
        Bits possible=own|additions;
        possible.set(p);
        // Q and an exit must be empty in the window where P makes a four.
        Bits seen;
        for (const auto& axis : source_windows()[p]) {
            const auto& group=axis[0];
            for (int n=0;n<group.count;++n) {
                const auto& w=group.windows[n].inside;
                if ((w & enemy).any() || (w & possible).count()<2 || (w & free).count()<2) continue;
                const Bits candidates=w & free & ~seen;
                seen |= candidates;
                if (candidates.none()) continue;
                for (int q=0;q<cell_count;++q) if (candidates[q]) {
                    Bits exits;
                    bool supported=false;
                    for (const auto& line : source_windows()[q]) {
                        const auto& windows=line[0];
                        for (int j=0;j<windows.count;++j) {
                            const auto& cells=windows.windows[j].inside;
                            if ((cells & enemy).any() || (cells & possible).count()<3) continue;
                            auto gaps=cells & free;
                            gaps.reset(p);
                            if (gaps.none()) continue;
                            const auto required=cells & ~possible;
                            exits |= required.any() ? required : gaps;
                            supported |= (cells & additions).any();
                            if (supported && exits.count()>=2) return true;
                        }
                    }
                }
            }
        }
    }
    return false;
}

Search::Search() : Search(default_pattern()) {}

Search::Search(const PatternAnalyzer& pattern) : pattern_(&pattern) {
    for (auto& table : states_) for (auto& row : table) row.fill(NO_SUBCLASS);
    for (auto& table : levels_) for (auto& entry : table) entry.fill(5);
}

Search::PositionKey Search::position_key(const Board& board) noexcept {
    PositionKey bits{};
    for (int r = 0; r < SIZE; ++r) for (int c = 0; c < SIZE; ++c) {
        const int p = board[r][c];
        if (p == BLACK || p == WHITE) bits[p-1].set(index_of(r, c));
    }
    return bits;
}

Search::Region Search::both_segment_scope(const Board& board, int r, int c) {
    Region out{};
    Bits seen;
    for (const int p : {BLACK, WHITE}) for (const auto& [dr, dc] : axes) {
        for (const int sign : {-1, 1}) {
            int empty_run = 0;
            for (int rr = r + sign*dr, cc = c + sign*dc; inside(rr, cc); rr += sign*dr, cc += sign*dc) {
                if (board[rr][cc] == p) empty_run = 0;
                else if (board[rr][cc] == EMPTY) {
                    // 段内所有缝，及连续三空终止时的第三格，均计入。
                    const int i = index_of(rr, cc);
                    if (!seen[i]) {
                        seen.set(i);
                        out.cells[out.count++] = i;
                    }
                    if (++empty_run == 3) break;
                } else break;
            }
        }
    }
    return out;
}

void Search::write_grade(int player, int index, int grade, Journal* journal) {
    const int p = player - 1;
    auto& cell = states_[p][index / SIZE][index % SIZE];
    const int old = cell;
    if (old == grade) return;
    if (journal && !journal->grades_seen[p][index]) {
        journal->grades.push_back({player, index, old});
        journal->grades_seen[p].set(index);
    }
    cell = grade;
    if (old < NO_SUBCLASS) --counts_[p][old];
    if (grade < NO_SUBCLASS) ++counts_[p][grade];
    if (ordinary_grade(old) != ordinary_grade(grade)) ordinary_[p].set(index, ordinary_grade(grade));
    if (has_four_grade(old) != has_four_grade(grade)) fours_[p].set(index, has_four_grade(grade));
    const auto three = [](int g) { return g == 4 || (g >= 9 && g <= 12); };
    if (three(old) != three(grade)) vct_threes_[p].set(index, three(grade));
    // 活四和双四有多个成五出口，四三只有一个。
    const auto fork = [](int g) { return g == 1 || g == 2; };
    if (fork(old) != fork(grade)) forks_[p].set(index, fork(grade));
    const int from = tactical_slot(old), to = tactical_slot(grade);
    if (from == to) return;
    if (from != -1) tactical_[p][from].reset(index);
    if (to != -1) tactical_[p][to].set(index);
}

void Search::write_direction(int player, int index, int axis, int level, const Bits& source, Journal* journal) {
    const int p = player - 1;
    auto& old_level = levels_[p][index][axis];
    auto& old_source = sources_[p][index][axis];
    if (old_level == level && old_source == source) return;
    if (journal && !journal->directions_seen[p][axis][index]) {
        journal->directions.push_back({player, index, axis, old_level, old_source});
        journal->directions_seen[p][axis].set(index);
    }
    old_level = level;
    old_source = source;
}

void Search::update_proximity(int r, int c, int player, Journal* journal) {
    const int p = player - 1;
    for (int dr = -2; dr <= 2; ++dr) for (int dc = -2; dc <= 2; ++dc) {
        if ((!dr && !dc) || !inside(r+dr, c+dc)) continue;
        const int index = index_of(r+dr, c+dc);
        auto& old = proximity_[p][index];
        if (journal && !journal->proximity_seen[p][index]) {
            journal->proximities.push_back({player, index, old});
            journal->proximity_seen[p].set(index);
        }
        old += prox_weight(dr, dc, default_dist, default_dir);
    }
}

void Search::on_move(Board& board, int r, int c, int player, Journal* journal, bool /*record_history*/) {
    if (!inside(r, c) || (player != BLACK && player != WHITE) || board[r][c] != player)
        throw std::invalid_argument("Search::on_move expects the move on the board");
    const int index = index_of(r, c);
    if (position_[0][index] || position_[1][index])
        throw std::logic_error("Search::on_move: move already registered");
    if (journal) {
        if (journal->owner && journal->owner != this)
            throw std::logic_error("Search journal belongs to another Search");
        if (!journal->owner) {
            journal->active = active_; // all potentially throwing copies precede state writes
            journal->gears = gears_;
            journal->position = position_;
            journal->delta = delta_;
            journal->mismatches = mismatches_;
            journal->owner = this;
        }
    }

    // The exact position key is also the version handle. Journal::position
    // restores it in O(1), including multi-move journals.
    if (threat_graph && threat_graph.use_count()==1) advance_tactical_version(index,player);
    const int opponent = 3-player;
    const auto old_fours = four_bits(opponent);
    const auto old_forks = fork_bits(opponent);
    const auto old_threes = vct_three_bits(opponent);
    const auto old_fives = tactical_bits(opponent,Tactical::Five);
    update_symmetry(board, r, c, player);
    position_[player-1].set(index);
    update_proximity(r, c, player, journal);
    write_grade(BLACK, index, NO_SUBCLASS, journal);
    write_grade(WHITE, index, NO_SUBCLASS, journal);

    const auto region = both_segment_scope(board, r, c);
    for (int n = 0; n < region.count; ++n) {
        const int i = region.cells[n];
        const int rr = i / SIZE, cc = i % SIZE;
        const int axis = rr == r ? 0 : cc == c ? 1 : rr-r == cc-c ? 2 : 3;
        const auto [dr, dc] = axes[axis];
        for (const int p : {BLACK, WHITE}) {
            int level;
            {
                const Placed probe(board[rr][cc], p);
                level = direction_level(board, rr, cc, p, dr, dc);
            }
            // 即使新旧档位相等，实际支撑棋子仍可能改变。
            write_direction(p, i, axis, level, source_mask(p, i, axis, level), journal);
            write_grade(p, i, classify_levels(levels_[p-1][i]), journal);
        }
    }
    record_gear_threats(board, player);
    // Removing a counter or a compulsory block may reactivate a remote attack.
    delta_ = {index,player, ((old_fours & ~four_bits(opponent)) |
                            (old_forks & ~fork_bits(opponent)) |
                            (old_threes & ~vct_three_bits(opponent)) |
                            (old_fives & ~tactical_bits(opponent,Tactical::Five))).any()};
}

void Search::restore(Journal& journal) noexcept {
    if (!journal.owner) return;
    assert(journal.owner == this);
    if (journal.owner != this) return;
    // 每格只记录第一次写入。派生索引由原始子类逆向同步，不另存潜在不一致的副本。
    for (const auto& item : journal.grades) write_grade(item.p, item.i, item.old, nullptr);
    for (const auto& item : journal.directions) {
        levels_[item.p-1][item.i][item.axis] = item.old_level;
        sources_[item.p-1][item.i][item.axis] = item.old_source;
    }
    for (const auto& item : journal.proximities) proximity_[item.p-1][item.i] = item.old;
    position_ = journal.position;
    delta_ = journal.delta;
    mismatches_ = journal.mismatches;
    gears_ = journal.gears;
    active_.swap(journal.active);
    for (auto& set : journal.active) set.clear();
    journal.grades_seen = {};
    journal.directions_seen = {};
    journal.proximity_seen = {};
    journal.grades.clear();
    journal.directions.clear();
    journal.proximities.clear();
    journal.owner = nullptr;
}

Search::ScopedMove::ScopedMove(Search& search, Board& board, int r, int c, int player)
    : search_(search), board_(board), r_(r), c_(c) {
    if (!inside(r, c) || board[r][c] != EMPTY || (player != BLACK && player != WHITE))
        throw std::invalid_argument("Search::simulate expects an empty point and a valid side");
    board[r][c] = player;
    try {
        search.on_move(board, r, c, player, &journal_, false);
    } catch (...) {
        search.restore(journal_);
        board[r][c] = EMPTY;
        throw;
    }
}

Search::ScopedMove::~ScopedMove() noexcept {
    search_.restore(journal_);
    board_[r_][c_] = EMPTY;
}

Search::ScopedMove Search::simulate(Board& board, int r, int c, int player) {
    return ScopedMove(*this, board, r, c, player);
}

void Search::rebuild_all(const Board& board) {
    Board probe = board;
    position_ = position_key(board);
    delta_ = {};
    mismatches_ = {};
    counts_ = {};
    ordinary_ = {};
    fours_ = {};
    vct_threes_ = {};
    forks_ = {};
    tactical_ = {};
    for (auto& state : states_) for (auto& row : state) row.fill(NO_SUBCLASS);
    for (int i = 0; i < cell_count; ++i) {
        const int r = i / SIZE, c = i % SIZE;
        for (int s = 1; s < 8; ++s) {
            if (s == 3) continue; // 90-degree directed edges already cover the four-cycle
            const auto [rr, cc] = transform(static_cast<Symmetry>(s), {r, c});
            if ((s == 1 || i < index_of(rr, cc)) && board[r][c] != board[rr][cc])
                ++mismatches_[symmetry_slots[s]];
        }
        for (const int p : {BLACK, WHITE}) {
            Levels levels{5, 5, 5, 5};
            if (board[r][c] == EMPTY) {
                const Placed placed(probe[r][c], p);
                for (int a = 0; a < 4; ++a) {
                    const auto [dr, dc] = axes[a];
                    levels[a] = direction_level(probe, r, c, p, dr, dc);
                }
            }
            levels_[p-1][i] = levels;
            for (int a = 0; a < 4; ++a) sources_[p-1][i][a] = source_mask(p, i, a, levels[a]);
            write_grade(p, i, classify_levels(levels), nullptr);

            double proximity = 0.;
            for (int dr = -2; dr <= 2; ++dr) for (int dc = -2; dc <= 2; ++dc)
                if ((dr || dc) && inside(r+dr, c+dc) && board[r+dr][c+dc] == p)
                    proximity += prox_weight(dr, dc, default_dist, default_dir);
            proximity_[p-1][i] = proximity;
        }
    }
    gears_ = {DEFAULT_GEAR, DEFAULT_GEAR, 0, 0};
    active_ = {gear_threats(board, BLACK), gear_threats(board, WHITE)};
}

// 中心尚为空。穿过中心的五格窗中，另四格恰有三枚己子和一个出口。
Search::Bits Search::fork_blocks(int player, int center) const noexcept {
    const auto& own = position_[player-1];
    const auto& other = position_[2-player];
    Bits result;
    result.set(center);
    for (const auto& axis : source_windows()[center]) {
        const auto& group = axis[0];
        for (int n=0; n<group.count; ++n) {
            const auto& window = group.windows[n].inside;
            if ((window & other).none() && (window & own).count() == 3)
                result |= window & ~own;
        }
    }
    return result;
}

// 每个两端开放的四格窗独立检查支撑组，避免不同窗口的公共子集为空。
Search::ThreeSupports Search::three_supports(int player, int center) const noexcept {
    ThreeSupports result;
    const auto& own = position_[player-1];
    const auto& other = position_[2-player];
    const auto occupied = own | other;
    for (const auto& axis : source_windows()[center]) {
        const auto& group = axis[1];
        for (int n=0;n<group.count;++n) {
            const auto& w = group.windows[n];
            const Bits support = w.inside & own;
            if (support.count()==2 && (w.inside & other).none() && (w.ends & occupied).none())
                result.groups[result.count++] = support;
        }
    }
    return result;
}

Search::Bits Search::derived_threes(int player, int attack, int block) const noexcept {
    const auto& own = position_[player-1];
    const auto& other = position_[2-player];
    Bits occupied = own | other;
    occupied.set(block);
    Bits out;
    // 四格窗隐含攻子，另需一枚己子和两个空位，两端须在堵四后仍开放。
    for (const auto& axis : source_windows()[attack]) {
        const auto& group = axis[1];
        for (int n=0; n<group.count; ++n) {
            const auto& w = group.windows[n];
            if (w.inside[block] || (w.ends & occupied).any() || (w.inside & other).any()) continue;
            if ((w.inside & own).count()==1) out |= w.inside & ~own;
        }
    }
    return out;
}

Search::Bits Search::derived_fours(int player, int attack, int block) const noexcept {
    const auto& own = position_[player - 1];
    const auto& other = position_[2 - player];
    Bits out;
    // 攻点由窗口中心隐含，排除已被唯一应手封住的窗口。
    for (const auto& axis : source_windows()[attack]) {
        const auto& group = axis[0];
        for (int n = 0; n < group.count; ++n) {
            const auto& mask = group.windows[n].inside;
            if (!mask[block] && (mask & other).none() && (mask & own).count() == 2) out |= mask & ~own;
        }
    }
    return out;
}

Search::Bits Search::source_mask(int player, int index, int axis, int level) const noexcept {
    if (level != 2 && level != 3) return {};
    const auto& own = position_[player-1];
    const auto& other = position_[2-player];
    const auto occupied = own | other;
    const auto& windows = source_windows()[index][axis][level-2];
    bool found = false;
    Bits common;
    for (int n = 0; n < windows.count; ++n) {
        const auto& w = windows.windows[n];
        const auto stones = own & w.inside;
        if (static_cast<int>(stones.count()) != 5-level || (other & w.inside).any() || (occupied & w.ends).any()) continue;
        common = found ? common & stones : stones;
        found = true;
    }
    return common;
}

Search::Bits Search::threat_source(int player, int index, int grade) const noexcept {
    const int level = grade <= 8 ? 2 : 3;
    const auto& levels = direction_levels(player, index);
    for (int a = 0; a < 4; ++a) if (levels[a] == level) return direction_sources(player, index)[a];
    return {};
}

std::vector<Point> Search::bitmap_points(const Board& board, const Bits& bits) {
    std::vector<Point> out;
    if (bits.none()) return out;
    out.reserve(bits.count());
    for (int i = 0; i < cell_count; ++i)
        if (bits[i] && board[i/SIZE][i%SIZE] == EMPTY) out.emplace_back(i/SIZE, i%SIZE);
    return out;
}

std::vector<Point> Search::tactical_points(const Board& board, int player, Tactical kind) const {
    return bitmap_points(board, tactical_bits(player, kind));
}

std::vector<Point> Search::tactical_points(const Board& board, std::string_view key) const {
    const auto it = std::find(tactical_keys.begin(), tactical_keys.end(), key);
    if (it == tactical_keys.end()) throw std::invalid_argument("unknown tactical bitmap key");
    const auto i = it - tactical_keys.begin();
    return tactical_points(board, i % 2 == 0 ? WHITE : BLACK, static_cast<Tactical>(i / 2));
}

std::map<std::string, std::vector<Point>> Search::candidates(const Board& board) const {
    std::map<std::string, std::vector<Point>> out;
    for (const auto key : tactical_keys) out.emplace(std::string(key), tactical_points(board, key));
    return out;
}

std::vector<Point> Search::ordinary_points(const Board& board, int player) const {
    return bitmap_points(board, ordinary_bits(player));
}

std::vector<Point> Search::gear_candidate_points(const Board& board, int player) const {
    const auto& bits = tactical_[player-1];
    return bitmap_points(board, bits[0] | bits[1] | bits[2]);
}

int Search::classify_levels(const Levels& levels) noexcept {
    std::array<int, 7> count{};
    for (const auto level : levels) ++count[level];
    if (count[0]) return 0;
    if (count[1]) return 1;
    if (count[2] >= 2 || count[DIR_DOUBLE_FOUR]) return 2;
    if (count[2] && count[3]) return 3;
    if (count[3] >= 2) return 4;
    if (count[2]) return 8 - count[4];
    if (count[3]) return 12 - count[4];
    return 17 - count[4];
}

std::vector<Point> Search::five_points(const Board& board, int r, int c, int player, int axis) {
    std::vector<Point> out;
    for (int a = 0; a < 4; ++a) {
        if (axis != -1 && a != axis) continue;
        const auto [dr, dc] = axes[a];
        for (int start = -4; start <= 0; ++start) {
            if (!inside(r+start*dr, c+start*dc) || !inside(r+(start+4)*dr, c+(start+4)*dc)) continue;
            int own = 0, empty = 0;
            Point point{};
            for (int k = start; k <= start+4; ++k) {
                const int rr = r+k*dr, cc = c+k*dc;
                if (board[rr][cc] == player) ++own;
                if (board[rr][cc] == EMPTY) { ++empty; point = {rr, cc}; }
            }
            if (own == 4 && empty == 1 && std::find(out.begin(), out.end(), point) == out.end())
                out.push_back(point);
        }
    }
    return out;
}

Search::Levels Search::point_levels(const Board& board, int r, int c, int player) const {
    Board probe = board;
    probe[r][c] = player;
    Levels levels{};
    for (int a = 0; a < 4; ++a) {
        const auto [dr, dc] = axes[a];
        levels[a] = direction_level(probe, r, c, player, dr, dc);
    }
    return levels;
}

int Search::eval(const Board& board, int r, int c, int player) const {
    return classify_levels(point_levels(board, r, c, player));
}

int Search::direction_level(const Board& board, int r, int c, int player, int dr, int dc) const {
    // 两侧各自三格内都没有己子时，不可能出现高于 C 的棋型；距离三格不能省（双空跳二）。
    for (const int sign : {1, -1}) for (int k = 1; k <= 3; ++k) {
        const int rr = r+sign*k*dr, cc = c+sign*k*dc;
        if (inside(rr, cc) && board[rr][cc] == player)
            return pattern().direction_level_scan(board, r, c, player, dr, dc);
    }
    return 5;
}

bool Search::d34_is_defensible(const Board& board, int r, int c, int player) const {
    if (subclass(player, r, c) != 3) return false;
    Board probe = board;
    probe[r][c] = player;
    const auto five = five_points(probe, r, c, player);
    if (five.size() != 1) return false;
    const auto [xr, xc] = five.front();
    const int defender = 3 - player;
    const int grade = eval(probe, xr, xc, defender);
    if (grade == 0) return true;
    if (!has_four_grade(grade)) return false;
    probe[xr][xc] = defender;
    const auto counter = five_points(probe, xr, xc, defender);
    if (counter.size() != 1) return counter.size() > 1;
    const auto [rr, cc] = counter.front();
    return eval(probe, rr, cc, player) > 2;
}

int Search::decision_subclass(const Board& board, int r, int c, int player, int grade) const {
    if (grade != 3 || !d34_is_defensible(board, r, c, player)) return grade;
    const auto& levels = direction_levels(player, index_of(r, c));
    return 8 - static_cast<int>(std::count_if(levels.begin(), levels.end(), [](int i) { return i == 3 || i == 4; }));
}

std::vector<std::vector<Point>> Search::gear_line_support(const Board& board, int r, int c,
                                                        int player, int axis, std::string_view parent) const {
    Board probe = board;
    probe[r][c] = player;
    const auto [dr, dc] = axes[axis];
    std::vector<std::vector<Point>> out;
    for (const auto& rec : pattern().analyze_direction(probe, r, c, player, dr, dc)) {
        if (rec.parent != parent) continue;
        std::vector<Point> stones;
        for (int k = 1 - rec.l_edge[0]; k < rec.r_edge[0]; ++k) {
            const int rr = r+k*dr, cc = c+k*dc;
            if (k && inside(rr, cc) && board[rr][cc] == player) stones.emplace_back(rr, cc);
        }
        if (!stones.empty()) out.push_back(std::move(stones));
    }
    return out;
}

Search::GearThreats Search::gear_threats(const Board& board, int player) const {
    using Line = std::pair<int, std::vector<Point>>;
    std::map<GearThreat, int> singles;
    std::set<Line> covered;
    GearThreats events;
    for (const auto& [r, c] : gear_candidate_points(board, player)) {
        const int grade = subclass(player, r, c), index = index_of(r, c);
        const auto& levels = direction_levels(player, index);
        if (grade > 4) continue;
        if (grade <= 1) {
            for (int a = 0; a < 4; ++a) {
                if (levels[a] != grade) continue;
                // 同一中心的重复记录只计一次；不同成五端点用于剔除已经存在的活四。
                const auto lines = gear_line_support(board, r, c, player, a, grade == 0 ? "FIVE" : "LIVE4");
                const std::set<std::vector<Point>> unique(lines.begin(), lines.end());
                for (const auto& stones : unique)
                    if (stones.size() == static_cast<std::size_t>(4-grade)) ++singles[{grade, a, -1, stones}];
            }
        } else {
            events.insert({grade, -1, index, {}});
            for (int a = 0; a < 4; ++a) {
                const int level = levels[a];
                if (level != 2 && level != 3 && level != DIR_DOUBLE_FOUR) continue;
                for (auto& stones : gear_line_support(board, r, c, player, a, level == 3 ? "LIVE3" : "SLEEP4"))
                    covered.emplace(a, std::move(stones));
            }
        }
    }
    for (const auto& [threat, count] : singles) {
        if ((threat.grade == 0 && count >= 2) || covered.contains({threat.axis, threat.stones})) continue;
        events.insert(threat);
    }
    return events;
}

Search::TacticalThreatLines Search::tactical_threat_lines(const Board& board, int player) const {
    TacticalThreatLines result;
    // 只统计引擎战术候选覆盖的原始复合威胁。每个方向的独立支撑线单独计数，
    // 因而四三、双四、双三会拆成两条线；普通潜力型不进入专项统计。
    for (const auto& [r, c] : gear_candidate_points(board, player)) {
        const int grade = subclass(player, r, c);
        if (grade > 4 || (grade == 3 && d34_is_defensible(board, r, c, player))) continue;
        const auto& levels = direction_levels(player, index_of(r, c));
        for (int axis = 0; axis < 4; ++axis) {
            const int level = levels[axis];
            std::string_view parent;
            bool four = false;
            std::size_t expected = 0;
            if (level == 0) {
                parent = "FIVE";
                four = true;
                expected = 4;
            } else if (level == 1) {
                parent = "LIVE4";
                expected = 3;
            } else if (level == 2 || level == DIR_DOUBLE_FOUR) {
                parent = "SLEEP4";
                expected = 3;
            } else if (level == 3) {
                parent = "LIVE3";
                expected = 2;
            } else {
                continue;
            }
            const auto lines = gear_line_support(board, r, c, player, axis, parent);
            for (auto stones : lines) {
                std::sort(stones.begin(), stones.end());
                stones.erase(std::unique(stones.begin(), stones.end()), stones.end());
                if (stones.size() == expected)
                    result[{axis, four, std::move(stones)}].set(index_of(r, c));
            }
        }
    }
    return result;
}

void Search::advance_gear_progress(int player, int points) noexcept {
    int g = gear(player), progress = gear_progress(player) + points;
    while (progress >= GEAR_PROGRESS_LIMIT && g < 5) {
        progress -= GEAR_PROGRESS_LIMIT;
        ++g;
    }
    while (progress <= -GEAR_PROGRESS_LIMIT && g > 1) {
        progress += GEAR_PROGRESS_LIMIT;
        --g;
    }
    if ((g == 5 && progress > 0) || (g == 1 && progress < 0)) progress = 0;
    gears_[player-1] = g;
    gears_[2-player] = 6-g;
    gears_[player+1] = progress;
    gears_[4-player] = -progress;
}

void Search::record_gear_threats(const Board& board, int mover) {
    std::array current{gear_threats(board, BLACK), gear_threats(board, WHITE)};
    int points = 0;
    for (const auto& event : current[mover-1])
        if (!active_[mover-1].contains(event)) points += GEAR_THREAT_POINTS[event.grade];
    advance_gear_progress(mover, points);
    active_.swap(current);
}

double Search::proximity_scan(const Board& board, int r, int c, int player) const noexcept {
    double sum = 0.;
    for (int dr = -2; dr <= 2; ++dr) for (int dc = -2; dc <= 2; ++dc)
        if ((dr || dc) && inside(r+dr, c+dc) && board[r+dr][c+dc] == player)
            sum += prox_weight(dr, dc, prox_dist_w, prox_dir_w);
    return sum;
}

double Search::proximity(const Board& board, int r, int c, int player) const noexcept {
    if (prox_dist_w == default_dist && prox_dir_w == default_dir) return proximity_[player-1][index_of(r, c)];
    return proximity_scan(board, r, c, player);
}

double Search::neighbor_score(const Board& board, int r, int c, int player, ScoreMode mode) const noexcept {
    constexpr std::array<Point, 3> weights{{{110,-10}, {30,70}, {60,40}}};
    const auto [own, other] = weights[static_cast<int>(mode)];
    return own * proximity(board, r, c, player) + other * proximity(board, r, c, 3-player);
}

double Search::dual_score(const Board&, int r, int c) const noexcept {
    return SUBCLASS_PARENT[subclass(BLACK, r, c)] == THREAT && SUBCLASS_PARENT[subclass(WHITE, r, c)] == THREAT
        ? DUAL_BONUS : 0.;
}

double Search::candidate_score(const Board& board, int r, int c, int player, ScoreMode mode,
                               std::optional<int> grade, std::optional<double> dual) const {
    const int g = grade ? *grade : decision_subclass(board, r, c, player, subclass(player, r, c));
    const double type = g >= 0 && g <= NO_SUBCLASS ? TYPE_SCORE[g] : 0.;
    const double neighbor = neighbor_score(board, r, c, player, mode) / NEIGHBOR_NORM * W_NEIGHBOR;
    return (type + neighbor + (dual ? *dual : dual_score(board, r, c))) / SCORE_MAX * 100.;
}

double Search::candidate_score(const Board& board, int r, int c, int player, std::string_view mode,
                               std::optional<int> grade, std::optional<double> dual) const {
    if (mode == "attack") return candidate_score(board, r, c, player, ScoreMode::Attack, grade, dual);
    if (mode == "defend") return candidate_score(board, r, c, player, ScoreMode::Defend, grade, dual);
    if (mode == "dual") return candidate_score(board, r, c, player, ScoreMode::Dual, grade, dual);
    throw std::invalid_argument("unknown candidate score mode");
}

Point Search::transform(Symmetry sym, Point p) noexcept {
    const auto [r, c] = p;
    const int n = SIZE - 1;
    switch (sym) {
        case Symmetry::Identity: return p;
        case Symmetry::Rot90: return {c, n-r};
        case Symmetry::Rot180: return {n-r, n-c};
        case Symmetry::Rot270: return {n-c, r};
        case Symmetry::MirrorH: return {n-r, c};
        case Symmetry::MirrorV: return {r, n-c};
        case Symmetry::MirrorD1: return {c, r};
        case Symmetry::MirrorD2: return {n-c, n-r};
    }
    return p;
}

void Search::update_symmetry(const Board& board, int r, int c, int player) noexcept {
    for (int s = 1; s < 8; ++s) {
        const auto [rr, cc] = transform(static_cast<Symmetry>(s), {r, c});
        if (r == rr && c == cc) continue;
        const int target = board[rr][cc];
        mismatches_[symmetry_slots[s]] += target == EMPTY ? 1 : target == player ? -1 : 0;
    }
}

Search::Symmetries Search::board_symmetries(const Board&) const {
    Symmetries out{Symmetry::Identity};
    for (int s = 1; s < 8; ++s) if (!mismatches_[symmetry_slots[s]]) out.push_back(static_cast<Symmetry>(s));
    return out;
}

Search::PatternSignature Search::pattern_sig(const Board& board, int r, int c, int player) const {
    Board probe = board;
    probe[r][c] = player;
    PatternSignature out;
    for (const auto& rec : pattern().analyze_point(probe, r, c, player)) {
        const auto [ld, lt] = rec.l_edge;
        const auto [rd, rt] = rec.r_edge;
        out.emplace_back(rec.parent, rec.stones, rec.gap_location, ld, lt, rd, rt);
    }
    std::sort(out.begin(), out.end());
    return out;
}

Search::DedupSignature Search::dedup_sig(const Board& board, std::span<const Symmetry> syms,
                                         int r, int c, int player) const {
    if (syms.size() <= 1) return pattern_sig(board, r, c, player);
    std::vector<Point> orbit;
    orbit.reserve(syms.size());
    for (const auto sym : syms) orbit.push_back(transform(sym, {r,c}));
    std::sort(orbit.begin(), orbit.end());
    orbit.erase(std::unique(orbit.begin(), orbit.end()), orbit.end());
    return orbit;
}

Search::DedupSignature Search::cached_dedup_sig(const Board& board, std::span<const Symmetry> syms,
                                               int r, int c, int player, DedupCache* cache) const {
    if (!cache) return dedup_sig(board, syms, r, c, player);
    const auto key = std::tuple{r, c, player};
    if (const auto it = cache->find(key); it != cache->end()) return it->second;
    return cache->emplace(key, dedup_sig(board, syms, r, c, player)).first->second;
}

std::string Search::describe(const Board& board) const {
    std::string out;
    for (const int p : {BLACK, WHITE}) {
        std::array<std::string, 3> examples;
        std::array<int, 3> counts{};
        for (int r = 0; r < SIZE; ++r) for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] != EMPTY) continue;
            const int grade = subclass(p, r, c), parent = SUBCLASS_PARENT[grade];
            if (parent == USELESS || ++counts[parent] > 10) continue;
            auto& list = examples[parent];
            if (!list.empty()) list += ", ";
            list += static_cast<char>('A' + c);
            list += std::to_string(r + 1);
            list += '(';
            list += SUBCLASS_NAMES[grade];
            list += ')';
        }
        for (int parent = 0; parent < 3; ++parent) {
            if (counts[parent] == 0) examples[parent] = "无";
            if (counts[parent] > 10) examples[parent] += " ...";
        }
        out += p == BLACK ? "黑表：必杀=" : "\n白表：必杀=";
        out += examples[KILL] + " | 威胁=" + examples[THREAT] + " | 潜力=" + examples[POTEN];
    }
    return out;
}

} // namespace gomoku
