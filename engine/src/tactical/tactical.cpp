#include <functional>
#include "tactical/tactical.hpp"
#include "engine/cancellation.hpp"

#include "pattern/pattern.hpp"
#include "state/state.hpp"
#include "utils/utils.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <chrono>
#include <deque>
#include <list>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace gomoku {

namespace {

constexpr std::array<std::pair<int, int>, 4> kDirections = {{
    {0, 1}, {1, 0}, {1, 1}, {1, -1},
}};

const Search::Table& state_of(const Search& search, int player) {
    return search.state(player);
}

int evaluate_point(Search& search, const Board& board, int r, int c, int player) {
    return search.eval(board, r, c, player);
}

std::vector<Point> get_tactical_points(Search& search, const Board& board, const std::string& key) {
    return search.tactical_points(board, key);
}

struct BoardCellGuard {
    Board& board;
    int r;
    int c;
    int old;

    BoardCellGuard(Board& b, int row, int col, int value)
        : board(b), r(row), c(col), old(b[row][col]) {
        board[r][c] = value;
    }
    ~BoardCellGuard() { board[r][c] = old; }

    BoardCellGuard(const BoardCellGuard&) = delete;
    BoardCellGuard& operator=(const BoardCellGuard&) = delete;
};

struct OrderedScores {
    std::vector<Point> order;
    std::map<Point, double> values;

    void set(const Point& point, double value) {
        auto it = values.find(point);
        if (it == values.end()) {
            order.push_back(point);
            values.emplace(point, value);
        } else {
            it->second = value;
        }
    }

    void set_max(const Point& point, double value) {
        auto it = values.find(point);
        if (it == values.end()) {
            order.push_back(point);
            values.emplace(point, value);
        } else if (value > it->second) {
            it->second = value;
        }
    }

    bool empty() const { return order.empty(); }
};

int priority_of(const std::map<Point, int>& priority, const Point& point) {
    auto it = priority.find(point);
    return it == priority.end() ? 2 : it->second;
}

WeightedPoints ordered_defenses(const OrderedScores& points,
                                const std::map<Point, int>& priority,
                                std::map<Point, int>* merged) {
    if (merged != nullptr) {
        for (const Point& point : points.order) {
            const int value = priority_of(priority, point);
            auto it = merged->find(point);
            if (it == merged->end()) {
                merged->emplace(point, value);
            } else if (value < it->second) {
                it->second = value;
            }
        }
    }
    std::vector<Point> order = points.order;
    // Python dict(sorted(..., key=priority)) 为稳定排序：同优先级保持 pts 首次插入顺序。
    std::stable_sort(order.begin(), order.end(), [&](const Point& a, const Point& b) {
        return priority_of(priority, a) < priority_of(priority, b);
    });
    WeightedPoints out;
    out.reserve(order.size());
    for (const Point& point : order) {
        out.emplace_back(point, points.values.at(point));
    }
    return out;
}

bool parent_is(const auto& rec, std::string_view name) {
    if constexpr (std::is_convertible_v<decltype(rec.parent), std::string_view>) {
        return std::string_view(rec.parent) == name;
    } else {
        (void)name;
        return false;
    }
}

template <class Edge>
int edge_pos(const Edge& edge) {
    if constexpr (requires { edge.first; }) {
        return static_cast<int>(edge.first);
    } else {
        return static_cast<int>(edge[0]);
    }
}

template <class Edge>
int edge_type(const Edge& edge) {
    if constexpr (requires { edge.second; }) {
        return static_cast<int>(edge.second);
    } else {
        return static_cast<int>(edge[1]);
    }
}

Point record_dir(const auto& rec) {
    if constexpr (requires { rec.dir; }) {
        const auto& dir = rec.dir;
        if constexpr (requires { dir.first; dir.second; }) {
            return Point{static_cast<int>(dir.first), static_cast<int>(dir.second)};
        } else if constexpr (requires { dir[0]; dir[1]; }) {
            return Point{static_cast<int>(dir[0]), static_cast<int>(dir[1])};
        } else {
            return Point{static_cast<int>(dir.dr), static_cast<int>(dir.dc)};
        }
    } else {
        return Point{static_cast<int>(rec.dr), static_cast<int>(rec.dc)};
    }
}

int record_gap(const auto& rec) {
    if constexpr (requires { rec.gap_location(); }) {
        return static_cast<int>(rec.gap_location());
    } else if constexpr (requires { rec.gap_location; }) {
        return static_cast<int>(rec.gap_location);
    } else {
        return 0;
    }
}

std::vector<Point> five_points(const Board& board, int r, int c, int player) {
    std::vector<Point> out;
    for (const auto& [dr, dc] : kDirections) {
        for (int start = -4; start <= 0; ++start) {
            std::array<Point, 5> cells{};
            bool valid = true;
            for (int k = 0; k < 5; ++k) {
                const int rr = r + dr * (start + k);
                const int cc = c + dc * (start + k);
                if (!in_board(rr, cc)) {
                    valid = false;
                    break;
                }
                cells[static_cast<std::size_t>(k)] = Point{rr, cc};
            }
            if (!valid) {
                continue;
            }
            int own = 0;
            int empty = 0;
            Point gap{-1, -1};
            for (const Point& cell : cells) {
                const int value = board[cell.first][cell.second];
                if (value == player) {
                    ++own;
                } else if (value == EMPTY) {
                    ++empty;
                    gap = cell;
                }
            }
            if (own == 4 && empty == 1
                && std::find(out.begin(), out.end(), gap) == out.end()) {
                out.push_back(gap);
            }
        }
    }
    return out;
}

bool is_four_grade_impl(int subclass) {
    switch (subclass) {
        case 0: case 1: case 2: case 3:
        case 5: case 6: case 7: case 8:
            return true;
        default:
            return false;
    }
}

// 每个根单独建立求解器。固定发起方与防守基线，递归入口始终轮到发起方。
struct VcfResult {
    std::optional<Point> win;
    Search::Bits win_scope; // 仅包含这条胜线，不包含先前失败的兄弟分支
    VcfPlan relief;
    int length = 0;
    bool complete = true;
    bool resolved_here = false;
    VcfState state = VcfState::Invalid;
};

// 每个攻点只观察穿过它的五格窗口。两个前序只要在这些格上
// 一致，就能共用出口与派生关系。对手反冲四另由实际局面约束。
using Bits = Search::Bits;
const Bits& four_scope(int i) {
    static const auto masks = [] {
        std::array<Bits, Search::cell_count> out{};
        for (int x = 0; x < Search::cell_count; ++x)
            for (auto [dr,dc] : kDirections)
                for (int k = -4; k <= 4; ++k) {
                    const int r = x/SIZE+k*dr, c = x%SIZE+k*dc;
                    if (in_board(r,c)) out[x].set(r*SIZE+c);
                }
        return out;
    }();
    return masks[i];
}

struct Landings {
    Bits fours, threes;
};

struct Exchange {
    int block = -1; // -1 没有出口，-2 多个不同出口，非负为本分支实际应手
    Landings next;
};

struct Dependency {
    Search::PositionKey board;
    Bits mask;
    bool matches(const Search::PositionKey& now) const {
        return (((board[0]^now[0]) | (board[1]^now[1])) & mask).none();
    }
};

struct Continuation {
    Dependency dep;
    Bits choices;
    Bits required;
    VcfResult result;
};

// 原始方向威胁只能在同轴、仍包含原支撑子的窗口中延续。
// 覆盖这些潜在中心的四条整轴，包括交换后新出现的中心。
Bits task_scope(const Search::TacticalThreatLines& lines) {
    Bits scope;
    for (const auto& [line, points] : lines) {
        const auto [dr, dc] = kDirections[line.axis];
        const auto [r, c] = line.stones.front();
        for (int n = -4; n <= 4; ++n) {
            const int x = r + n*dr, y = c + n*dc;
            if (!in_board(x,y)) continue;
            for (auto [a,b] : kDirections)
                for (int j = 1-SIZE; j < SIZE; ++j)
                    if (in_board(x+j*a,y+j*b)) scope.set((x+j*a)*SIZE+y+j*b);
        }
    }
    return scope;
}

struct Suffix {
    Search::PositionKey board;
    Bits derived;
    bool assess;
    bool operator==(const Suffix&) const = default;
};

struct PositionHash {
    std::size_t operator()(const Search::PositionKey& board) const noexcept {
        const std::hash<Bits> hash;
        return hash(board[0]) ^ (hash(board[1]) << 1);
    }
};

struct SuffixHash {
    std::size_t operator()(const Suffix& key) const noexcept {
        return PositionHash{}(key.board) ^ (std::hash<Bits>{}(key.derived) << 2) ^ key.assess;
    }
};

} // namespace

struct ThreatGraph {
    static ThreatGraph& for_search(Search& search) {
        auto& g = search.threat_graph;
        if (!g || g.use_count()!=1) g = std::make_shared<ThreatGraph>();
        return *g;
    }
    // 同一张图上，查询所需证据不同。求胜可在首条胜线终止，链长和解杀需要具体路线。
    struct Fours;
    struct Threats;

    struct ThreatKey {
        Suffix position;
        Search::PositionKey origin;
        Bits carry{};
        bool operator==(const ThreatKey&) const = default;
    };
    struct ThreatHash {
        std::size_t operator()(const ThreatKey& key) const noexcept {
            return SuffixHash{}(key.position) ^ (PositionHash{}(key.origin)<<3) ^ (std::hash<Bits>{}(key.carry)<<1);
        }
    };
    // 只淘汰最早插入的局面。unordered_map 扩容不会使元素指针失效。
    template<class T, std::size_t Capacity, class Key=Suffix, class Hash=SuffixHash>
    struct Table {
        std::unordered_map<Key,T,Hash> entries;
        std::deque<const Key*> order;
        Table() = default;
        Table(const Table&) = delete;
        Table& operator=(const Table&) = delete;

        const T* find(const Key& key) const {
            auto it = entries.find(key);
            return it == entries.end() ? nullptr : &it->second;
        }
        T& get(const Key& key) {
            auto [it, inserted] = entries.try_emplace(key);
            if (inserted) {
                order.push_back(&it->first);
                if (order.size() > Capacity) {
                    const auto oldest = *order.front();
                    order.pop_front();
                    entries.erase(oldest);
                }
            }
            return it->second;
        }
    };
    // 局部威胁只依赖兑现点四轴。四态额外依赖全盘、发起方、初始防守能力和剩余次数。
    struct Fork {
        Dependency dep;
        Bits blocks;
    };
    std::array<std::array<std::vector<Fork>, Search::cell_count>, 2> forks;
    // Reply geometry is a property of the position after the attack.
    // Search may defer some counters; certification always uses all().
    // Generation is independent of traversal order. A continuation after a
    // free reply can use any forcing move, but cannot stack quiet setups.
    struct AttackOptions {
        Bits moves, p43, p33, multiple;
    };
    static AttackOptions attacks_for(const Search& search,int side,int level,int remaining,
                                     bool setups,bool following,bool threatened,const Bits& must,
                                     const Board* extended,VctResult* stats,
                                     const Search::AttackSet* prepared=nullptr) {
        AttackOptions out;
        const bool blocking=must.any();
        out.moves=blocking ? must : search.four_bits(side);
        if (level>=4) return out;
        const int after=remaining-int(!blocking);
        const bool widen=setups && after>=0 && (blocking || (!following && !threatened));
        if (!widen && (blocking || (remaining<=0 && !(threatened && remaining==0)))) return out;
        const auto attacks=prepared ? *prepared : search.attack_set(side,widen);
        if (widen) {
            out.multiple=attacks.upgrades.multiple;
            out.p43=attacks.quiet43();
            if (level==2 && after>=2) out.p33=attacks.quiet33();
        }
        if (!blocking) out.moves=attacks.forcing() | out.p43 | out.p33;
        if (extended && threatened && !blocking)
            out.moves |= replies_for(search,*extended,3-side,stats).direct;
        return out;
    }

    struct ReplySet {
        Bits exits, direct, counters, support;
        bool free = false;
        Bits all() const { return direct | counters; }
        bool forced() const { return exits.any(); }
        bool constrained() const { return !forced() && !free; }
        Bits shareable(const Bits& targets, const Bits& threes) const {
            return forced() ? Bits{} : direct & ~(targets | counters | threes);
        }
    };
    static Bits block_mask(const Search& search, int side, int i, VctResult* stats) {
        if (!stats || !search.threat_graph) return search.fork_blocks(side,i);
        auto& bucket=search.threat_graph->forks[side-1][i];
        const auto key=search.position_bits();
        for (const auto& item : bucket) if (item.dep.matches(key)) {
            ++stats->local_hits;
            return item.blocks;
        }
        const Bits mask=search.fork_blocks(side,i);
        if (bucket.size()>=8) bucket.erase(bucket.begin());
        bucket.push_back({{key,four_scope(i)},mask});
        return mask;
    }
    static ReplySet replies_for(const Search& search, const Board& board, int side,
                                VctResult* stats=nullptr) {
        ReplySet out;
        out.exits=search.tactical_bits(side,Search::Tactical::Five);
        if (out.exits.any()) {
            out.direct=out.exits;
            return out;
        }
        out.counters=search.four_bits(3-side);
        const auto& forks=search.fork_bits(side);
        out.free=forks.none();
        if (out.free) {
            const auto& pos=search.position_bits();
            out.direct=~(pos[0]|pos[1]);
        } else {
            out.direct.set();
            for (auto [r,c] : Search::bitmap_points(board,forks)) {
                const auto mask=block_mask(search,side,r*SIZE+c,stats);
                out.direct &= mask;
                out.support |= mask;
            }
        }
        return out;
    }
    // 四格窗及两个开放端都在中心四轴的 ±4 内。该邻接关系对称，反向索引
    // 可直接用 four_scope。比较两次查询的占位差，撤销和跨多个模拟手也走同一路径。
    struct SupportIndex {
        Search::PositionKey last{};
        Bits valid;
        std::array<Search::ThreeSupports,Search::cell_count> entries;
        bool derived(Search& search,int side,int center,const Bits& added) {
            const auto& now = search.position_bits();
            if (last!=now) {
                const Bits changed = (last[0]^now[0]) | (last[1]^now[1]);
                for (int i=0;i<Search::cell_count && valid.any();++i)
                    if (changed[i]) valid &= ~four_scope(i);
                last = now;
            }
            if (!valid[center]) {
                entries[center] = search.three_supports(side,center);
                valid.set(center);
            }
            return entries[center].derived(added);
        }
    };
    std::array<std::unique_ptr<SupportIndex>,2> supports;
    bool derived_three(Search& search,int side,int center,const Bits& added) {
        auto& index = supports[side-1];
        if (!index) index = std::make_unique<SupportIndex>();
        return index->derived(search,side,center,added);
    }
    // Only positive, fully forced suffixes are independent of temperature,
    // the root defense task and the set of sibling attacks.
    struct ForcedLine {
        VcfPlan plan;
        Bits points;
        std::shared_ptr<const ForcedLine> next;
    };
    using FourRef = std::shared_ptr<const ForcedLine>;
    using FourSet = std::vector<FourRef>;
    using ProofRef = std::shared_ptr<const TacticalProof>;
    using ProofSet = std::vector<ProofRef>;
    Table<FourSet,8192> forced_lines;
    struct Repair {
        ProofRef proof;
        Search::PositionKey origin;
    };
    struct Version {
        bool restored=false;
        std::array<ProofSet,2> proofs;
        std::array<FourSet,2> fours, awaiting;
        std::array<std::vector<Repair>,2> dirty;
    };
    // Delta discovery visits many transient children. Recency here follows
    // real transitions and version writes, never passive read-only probes.
    struct VersionTable {
        using Key=Search::PositionKey;
        using Order=std::list<const Key*>;
        struct Item { Version data; Order::iterator where; };
        std::unordered_map<Key,Item,PositionHash> entries;
        // A retained proof always enters versions first. This negative
        // filter only skips lookups. A positive still needs the exact key.
        std::bitset<262144> evicted;
        bool may_restore(const Key& key) const {
            return order.size()>=8192 && evicted[PositionHash{}(key)%evicted.size()];
        }
        Order order;
        const Version* find(const Key& key) const {
            auto it=entries.find(key);
            return it==entries.end() ? nullptr : &it->second.data;
        }
        const Version* visit(const Key& key) {
            auto it=entries.find(key);
            if (it==entries.end()) return nullptr;
            order.splice(order.end(),order,it->second.where);
            return &it->second.data;
        }
        Version& get(const Key& key) {
            auto [it,inserted]=entries.try_emplace(key);
            if (!inserted) order.splice(order.end(),order,it->second.where);
            else {
                it->second.where=order.insert(order.end(),&it->first);
                if (order.size()>8192) {
                    const Key oldest=*order.front();
                    evicted.set(PositionHash{}(oldest)%evicted.size());
                    order.pop_front();
                    entries.erase(oldest);
                }
            }
            return it->second.data;
        }
    } versions;
    Table<std::vector<TacticalRelief>,8192> reliefs;
    static bool same_plan(const VcfPlan& a, const VcfPlan& b) {
        if (a==b) return true;
        if (!a || !b || a->free_replies!=b->free_replies || a->footprint!=b->footprint || a->moves.size()!=b->moves.size())
            return false;
        if (bool(a->requirements)!=bool(b->requirements) ||
            (a->requirements && *a->requirements!=*b->requirements)) return false;
        auto it=b->moves.begin();
        for (const auto& [move,child] : a->moves) {
            if (move!=it->first || !same_plan(child,it->second)) return false;
            ++it;
        }
        return true;
    }
    static Point first(const FourRef& f) { return f->plan->moves.begin()->first; }
    static void keep_four(FourSet& lines, const FourRef& f) {
        for (const auto& old : lines) if (same_plan(old->plan,f->plan)) return;
        lines.push_back(f);
    }
    static void keep_proof(ProofSet& lines, ProofRef p) {
        for (auto& old : lines)
            if (old->winner==p->winner && old->move==p->move &&
                same_plan(old->strategy,p->strategy)) {
                if (p->remaining>old->remaining) old=std::move(p);
                return;
            }
        lines.push_back(std::move(p));
    }
    void remember_relief(const Search::PositionKey& board, int side, TacticalRelief entry) {
        auto& list = reliefs.get({board,{},side==BLACK});
        for (auto& old : list) {
            if (old.move==entry.move && old.level==entry.level &&
                old.remaining==entry.remaining && old.baseline==entry.baseline &&
                old.extended==entry.extended && same_plan(old.prefix,entry.prefix)) return;
        }
        list.push_back(std::move(entry));
    }

    static void include_reply(ProofRequirements& req, int reply, const VcfPlan& tail) {
        const auto& below = *tail->requirements;
        req.replies.set(reply);
        req.replies |= below.replies;
        if (below.choice) {
            req.choice = true;
            req.before_choice.set(reply);
            req.before_choice |= below.before_choice;
        }
    }

    // Ordinary search prefixes deliberately carry no proof requirements.
    static VcfPlan prepend(int i, VcfPlan tail, int attacker = 0,
                           bool block = false, Bits exits = {}) {
        auto node = std::make_shared<VcfLine>();
        node->footprint = exits;
        node->footprint.set(i);
        if (attacker) {
            if (tail && !block) node->requirements = tail->requirements;
            else {
                auto req = std::make_shared<ProofRequirements>();
                req->attacker = attacker;
                if (block) include_reply(*req,i,tail);
                node->requirements = std::move(req);
            }
        }
        if (tail) node->footprint |= tail->footprint;
        node->moves.emplace(Point{i/SIZE,i%SIZE},std::move(tail));
        return node;
    }
    FourRef forced_ref(const Search::PositionKey& board, int side,
                       std::optional<Point> ban = {}) const {
        if (auto lines = forced_lines.find({board,{},side==BLACK}))
            for (const auto& f : *lines) if (first(f)!=ban) return f;
        if (auto v = versions.find(board))
            for (const auto& f : v->fours[side-1]) if (first(f)!=ban) return f;
        return {};
    }
    const ForcedLine* forced(const Search::PositionKey& board, int side,
                             std::optional<Point> ban = {}) const {
        return forced_ref(board,side,ban).get();
    }

    // Work backwards from two distinct exits. A single block can only
    // extend an already certified suffix at the exact post-exchange board.
    void link_four(const Search::PositionKey& board, int side, int move, const Bits& ends) {
        if (ends.none()) return;
        ForcedLine line{{},ends,{}};
        line.points.set(move);
        if (ends.count()==1) {
            int block=0;
            while (!ends[block]) ++block;
            auto next=board;
            next[side-1].set(move);
            next[2-side].set(block);
            line.next = forced_ref(next,side);
            const auto* tail = line.next.get();
            if (!tail) return;
            line.points |= tail->points;
            line.plan=prepend(block,tail->plan,side,true);
        }
        line.plan=prepend(move,std::move(line.plan),side,false,ends);
        auto ref = std::make_shared<const ForcedLine>(std::move(line));
        keep_four(versions.get(board).fours[side-1],ref);
        keep_four(forced_lines.get({board,{},side==BLACK}),ref);
    }

    enum class Bound { Exact, Lower, Upper };
    static constexpr Bound classify_bound(VcfState value, VcfState alpha, VcfState beta) {
        if (value==VcfState::Risk || value==VcfState::Win) return Bound::Exact;
        if (value<=alpha) return Bound::Upper;
        if (value>=beta) return Bound::Lower;
        return Bound::Exact;
    }
    static constexpr bool usable(Bound bound, VcfState value, VcfState alpha, VcfState beta) {
        return value!=VcfState::Incomplete && (bound==Bound::Exact ||
            (bound==Bound::Upper && value<=alpha) ||
            (bound==Bound::Lower && value>=beta));
    }
    struct Branch {
        VcfState state;
        Bound bound;
        VcfPlan plan, prefix;
        Bits win_points;
    };
    // 同一盘面按攻点分开保存，未完成的兄弟分支可以在下一次查询时继续验证。
    Table<std::map<Point,Branch>,131072,ThreatKey,ThreatHash> threats;
    // 一个暂停任务保存当前递归路径。只有父节点已完成的兄弟可以进入快照。
    struct Frame {
        Search::PositionKey board;
        int side, remaining;
        bool defending;
        VcfState alpha, beta;
        std::size_t cursor{};
        std::optional<VcfState> best;
        VcfPlan plan, prefix;
        Bits win_points{}, checked_counters{};
    };
    struct NumberNode;
    struct ProofPass {
        std::shared_ptr<NumberNode> root;
        int nodes=0;
        bool closed=false;
    };
    struct Frontier {
        // The DFS cursor retains relief/risk bounds while OR/AND search
        // pursues a win. Each temperature owns an independent root.
        int prefix_nodes=0;
        bool retry_win=false, prefer_wide=false;
        std::array<ProofPass,5> passes{};

        std::vector<Frame> path;
        std::map<Point,VcfState> initial, starts;
        VcfPlan first_prefix;
        bool extended = false, setups = false;
    };
    Table<Frontier,64> pending;
    // Exact-position certificates for independent replies of any threat.
    // Eviction only disables the verifier shortcut, never drops an edge.
    struct ReplyGroup {
        VcfPlan line;
        Bits covered;
    };
    Table<ReplyGroup,8192> reply_groups;
    // Exact board and attacking colour. Only discovery writes this table,
    // so speculative VCT descendants cannot evict their caller's work.
    // A path is relative to one exact board, turn and original certificate.
    // Completed children need only their outcome, never the entire traversal.
    // A gate belongs to one immutable position and one proof obligation.
    // Rejection means that this candidate failed, never a global loss.
    struct Partition {
        Bits won, lost, unknown;
        void label(int i,bool win) {
            unknown.reset(i);
            (win ? won : lost).set(i);
        }
    };
    struct Gate : Partition {
        bool initialized=false, defending=false, closed=false;
        int attacker=0;
        VcfPlan result;
        std::shared_ptr<VcfLine> partial;
        std::shared_ptr<ProofRequirements> requirements;
        struct Parent { std::weak_ptr<Gate> gate; int move; };
        std::vector<Parent> parents;
        std::function<void(const VcfPlan&)> on_win;

        void begin(Bits moves,int side,bool is_and) {
            initialized=true;
            attacker=side;
            defending=is_and;
            unknown=moves;
        }
        void finish(VcfPlan proof) {
            if (closed) return;
            closed=true;
            result=std::move(proof);
            if (result && on_win) on_win(result);
            on_win={};
            // Every dependency adds a stone. Reverse links are weak so
            // an evicted or abandoned parent cannot keep a cycle alive.
            for (const auto& edge : parents)
                if (auto parent=edge.gate.lock()) parent->resolve(edge.move,result);
            parents.clear();
        }
        void resolve(int i,const VcfPlan& tail) {
            if (closed || !unknown[i]) return;
            label(i,bool(tail));
            if (!tail) {
                if (defending || unknown.none()) finish({});
                return;
            }
            if (!defending) {
                finish(prepend(i,tail,attacker));
                return;
            }
            include_reply(*requirements,i,tail);
            partial->footprint.set(i);
            partial->footprint |= tail->footprint;
            partial->moves.emplace(Point{i/SIZE,i%SIZE},tail);
            if (unknown.none()) finish(partial);
        }
        void watch(const std::shared_ptr<Gate>& parent,int i) {
            if (closed) { parent->resolve(i,result); return; }
            std::erase_if(parents,[](const auto& edge){return edge.gate.expired();});
            for (auto& edge : parents)
                if (edge.move==i && edge.gate.lock()==parent) return;
            parents.push_back({parent,i});
        }
    };
    // A provisional search result and a verified gate have separate
    // storage. Only the complete-counter, win-only graph can use this
    // position key: its child set is independent of the preceding move.
    struct NodeKey {
        Suffix position;
        Bits targets;
        bool operator==(const NodeKey&) const = default;
    };
    struct NodeHash {
        std::size_t operator()(const NodeKey& key) const noexcept {
            return SuffixHash{}(key.position) ^ (std::hash<Bits>{}(key.targets)<<1);
        }
    };
    struct SearchNode : Partition {
        VcfState state=VcfState::Incomplete;
        Bound bound=Bound::Exact;
        VcfPlan plan;
        Bits points;
        bool entered=false;
    };
    Table<std::shared_ptr<SearchNode>,16384,NodeKey,NodeHash> positions;
    // Downward ownership keeps an interrupted frontier alive on table eviction.
    // Backlinks are weak. Every edge adds a stone, so parents form ply layers.
    struct NumberNode : SearchNode {
        struct Edge {
            int move;
            std::shared_ptr<NumberNode> child{};
        };
        std::vector<Edge> edges;
        std::vector<std::weak_ptr<NumberNode>> parents;
        int pn=1, dn=1, best=-1, active=-1;
        Bits setups, targets, shareable;
        bool forced=false, queued=false, free=false, following=false;
        bool grouped=false;
        VcfPlan shared_plan;
        void generate(const std::vector<Point>& moves,bool force) {
            forced=force;
            edges.reserve(moves.size());
            for (auto [r,c]:moves) {
                edges.push_back({r*SIZE+c});
                unknown.set(r*SIZE+c);
            }
        }
        // Only logical closure produces a result. Numbers order open edges.
        bool update(bool defending,bool weak) {
            constexpr int inf=1000000000;
            const int old_p=pn, old_d=dn;
            int least=inf,total=0,count=0;
            best=-1;
            if (state==VcfState::Incomplete) {
                for (int j=0;j<int(edges.size());++j) {
                    const auto& [i,child]=edges[j];
                    if (!unknown[i]) continue;
                    if (child && child->state!=VcfState::Incomplete) {
                        label(i,child->state==VcfState::Win);
                        if (won[i]!=defending) {
                            state=defending ? VcfState::Invalid : VcfState::Win;
                            if (!defending) plan=prepend(i,child->plan);
                            break;
                        }
                        continue;
                    }
                    int p=child ? child->pn : 1, d=child ? child->dn : 1;
                    if (defending) std::swap(p,d);
                    if (p<least) { least=p; best=j; }
                    total=weak ? std::max(total,d) : std::min(inf-1,total+d);
                    ++count;
                }
                if (state==VcfState::Incomplete && unknown.none()) {
                    state=defending ? VcfState::Win : VcfState::Invalid;
                    if (defending) {
                        auto line=std::make_shared<VcfLine>();
                        line->free_replies=free;
                        if (shared_plan) line->moves=shared_plan->moves;
                        for (auto& [i,child]:edges)
                            if (child && child->plan) line->moves[{i/SIZE,i%SIZE}]=child->plan;
                        plan=line;
                    }
                }
            }
            if (state!=VcfState::Incomplete) {
                pn=state==VcfState::Win ? 0 : inf;
                dn=pn ? 0 : inf;
                std::vector<Edge>().swap(edges);
            } else {
                pn=least;
                dn=weak ? std::min(inf-1,total+count-1) : total;
                if (defending) std::swap(pn,dn);
            }
            return pn!=old_p || dn!=old_d;
        }
    };
    Table<std::shared_ptr<NumberNode>,16384,NodeKey,NodeHash> numbered;
    struct ProofContinuation;
    struct CheckPath {
        std::shared_ptr<ProofContinuation> continuation;
        std::shared_ptr<Gate> gate;
        bool entered=false, done=false;
        VcfPlan result;
        std::map<int,CheckPath> edges;
    };
    // Same exact board and attacker share a search frontier. Keep it
    // separate from discovery: a nested probe must not evict its caller.
    struct ProofContinuation {
        std::shared_ptr<NumberNode> root;
        std::shared_ptr<Gate> signal=std::make_shared<Gate>();
        Frontier cursor;
        Bits rejected;
        VcfPlan candidate, proof;
        Point move{};
        CheckPath validation;
        bool exhausted=false;
    };
    Table<std::shared_ptr<ProofContinuation>,8192> continuations;
    struct RepairLog {
        Repair source;
        CheckPath path;
    };
    struct Discovery {
        std::vector<RepairLog> repairs;
        Bits checked, todo, active;
        bool yield_verify = false;
        Frontier cursor;
        VcfPlan verify;
        CheckPath verification;
        void clear_verification() {
            verify.reset();
            verification={};
            yield_verify=false;
        }
        Point move{};
        ProofSet proofs;
        FourSet fours;
    };
    Table<Discovery,8192> discovery;

    // Discovery outlives speculative version writes. Restore only exact
    // board/turn evidence, never bounds or partially checked paths.
    void restore(const Search::PositionKey& pos, int turn, const Discovery& work) {
        if (work.proofs.empty() && work.fours.empty()) return;
        auto& v=versions.get(pos);
        for (auto& p : work.proofs) keep_proof(v.proofs[turn-1],p);
        for (auto& f : work.fours) keep_four(v.fours[turn-1],f);
    }
    const Version* inheritance(const Search::PositionKey& pos) {
        const auto* v=versions.visit(pos);
        if ((v && v->restored) || !versions.may_restore(pos)) return v;
        // Recreated versions can contain only part of the old evidence.
        // Merge both colours before deriving the child, never a partial path.
        for (int turn : {BLACK,WHITE}) {
            const Suffix key{pos,{},turn==BLACK};
            if (auto work=discovery.find(key)) restore(pos,turn,*work);
            if (auto lines=forced_lines.find(key)) {
                auto& slot=versions.get(pos).fours[turn-1];
                for (auto& f : *lines) keep_four(slot,f);
            }
        }
        if (!versions.find(pos)) return nullptr;
        auto& current=versions.get(pos);
        current.restored=true;
        return &current;
    }
    struct ProofPath {
        Bits scope;
        std::vector<int> moves;
    };
    Table<ProofPath,64> pending_fours;
    struct Summary {
        VcfResult result;
        FourChains chains;
        std::vector<Bits> blocks;
    };
    Table<Summary,1024> summaries;
    // 已结束的纯冲四后缀按精确盘面共享，含防守目标的后缀另按任务区分。
    Table<std::pair<VcfResult,Bits>,16384> suffixes;
    struct Route : Landings {
        Bits forced; // 该反冲及派生冲四迫使另一方占据的堵点
    };
    struct Reach {
        Dependency dep;
        Route targets; // 本组各分支的己方落点并集，仅作筛选，不作同时可达的证明。
    };
    // 按颜色和攻点索引，保留少量最近的局部版本。模拟落子不改旧版本。
    struct Node {
        Dependency dep;
        bool from_four;
        Exchange edge;
    };
    std::array<std::array<std::vector<Node>, Search::cell_count>, 2> nodes;
    std::array<std::array<std::vector<Continuation>, Search::cell_count>, 2> proofs;
    std::array<std::array<std::vector<Continuation>, Search::cell_count>, 2> defenses;
    // B(F) 与纯求胜共享阳性证据。必解提前返回时不登记“无杀”。
    std::array<std::array<std::vector<Dependency>,Search::cell_count>,2> wins;
    std::array<Bits,2> winning_starts;
    // 只回答 VCT 的布尔反杀查询，不提供链长或解杀路线。
    Table<std::vector<Dependency>,4096> no_wins;
    Search::TacticalThreatLines task[2];
    Bits scope[2];
    int baseline[2]{};
    std::array<std::array<std::vector<Reach>, Search::cell_count>, 2> reach;

    // 每条父边已经合并所有子边的依赖。反向表由破坏点直接定位所有上游起手。
    // 局部版本仍保留在 reach 中，撤销时可恢复；只刷新这次查询的活动视图。
    struct Reverse {
        Search::PositionKey last{};
        std::array<Bits,Search::cell_count> parents{};
        std::array<Reach,Search::cell_count> current{};
        Bits valid;
        void sync(const Search::PositionKey& now) {
            if (last==now) return;
            const Bits changed = (last[0]^now[0]) | (last[1]^now[1]);
            for (int j=0; j<Search::cell_count && valid.any(); ++j)
                if (changed[j]) valid &= ~parents[j];
            last = now;
        }
        void publish(int i,const Reach& entry) {
            const auto diff = current[i].dep.mask ^ entry.dep.mask;
            for (int j=0;j<Search::cell_count;++j)
                if (diff[j]) parents[j].set(i,entry.dep.mask[j]);
            current[i] = entry;
            valid.set(i);
        }
    };
    std::array<Reverse,2> reverse;

    // 纯冲四可在落子前询问唯一应手。VCT 在实际攻堵后询问同一条边，
    // 去掉本次两子以还原局部键。活三必须区分应手，远端反冲也不能串用。
    Exchange exchange(Search& search, Board& board, int side, int i,
                      int reply = -1, bool from_four = true, VctResult* stats = nullptr,
                      bool reuse = true) {
        auto key = search.position_bits();
        if (reply >= 0) {
            key[side-1].reset(i);
            key[2-side].reset(reply);
        }
        auto& bucket = nodes[side-1][i];
        if (reuse) for (const auto& node : bucket) {
            if (node.from_four != from_four || (reply >= 0 && node.edge.block != reply) ||
                !node.dep.matches(key)) continue;
            if (stats) ++stats->exchange_hits;
            return node.edge;
        }
        Exchange edge;
        if (reply >= 0) {
            edge.block = reply;
        } else {
            const int r=i/SIZE, c=i%SIZE;
            BoardCellGuard attack(board,r,c,side);
            const auto ends = Search::five_points(board,r,c,side);
            if (ends.size() > 1) edge.block = -2;
            if (ends.size() == 1) edge.block = ends[0].first*SIZE + ends[0].second;
        }
        if (edge.block >= 0) {
            // 窗口隐含攻子，显式排除堵子，交换前后两种查询等价。
            edge.next.fours = search.derived_fours(side,i,edge.block);
            edge.next.threes = search.derived_threes(side,i,edge.block);
        }
        if (reuse) {
            if (bucket.size() >= 16) bucket.erase(bucket.begin());
            bucket.push_back({{key,four_scope(i)},from_four,edge});
        }
        return edge;
    }
};

struct ThreatGraph::Fours {
    Search& search;
    Board& board;
    int side;
    bool defending = false;
    std::vector<Bits> root_blocks{};
    Search::TacticalThreatLines original{};
    int baseline = 0;
    std::unordered_map<Suffix, std::pair<VcfResult,Bits>, SuffixHash> suffixes{};
    ThreatGraph& graph() { return ThreatGraph::for_search(search); }

    static bool preserves(const Search::TacticalThreatLine& current,
                          const Search::TacticalThreatLine& original) {
        if (current.axis != original.axis || current.stones.size() < original.stones.size())
            return false;
        return std::all_of(original.stones.begin(), original.stones.end(), [&](const Point& p) {
            return std::find(current.stones.begin(), current.stones.end(), p) != current.stones.end();
        });
    }

    // 同一方向的支撑线只计一次。每条原始威胁最多继承一次身份。
    // 新成四在 Five 检查中强制处理，获得自由落子权后只需核对剩余原始威胁。
    int capacity(const Search::TacticalThreatLines& current, Bits* dependency = nullptr) {
        Search::Bits centers;
        // 支撑子扩展时可能同时覆盖两个旧来源。增广匹配避免贪心抢走唯一来源。
        using Line = Search::TacticalThreatLine;
        std::map<const Line*, const Line*> owner;
        auto assign = [&](auto&& self, const Line& line, std::set<const Line*>& seen) -> bool {
            for (const auto& [source, unused] : original) {
                if (!preserves(line, source) || !seen.insert(&source).second) continue;
                auto& previous = owner[&source];
                if (!previous || self(self, *previous, seen)) {
                    previous = &line;
                    return true;
                }
            }
            return false;
        };
        for (const auto& [line, points] : current) {
            std::set<const Line*> seen;
            if (assign(assign, line, seen)) centers |= points;
        }
        if (owner.empty()) return 3;
        if (owner.size() == 1) return 2;
        // 共同防点还会读取各防点的反击能力，保守地要求全盘一致。
        if (dependency) dependency->set();

        // 只求仍在防守任务中的战术中心的防点交集，不递归调用根层 ECD。
        Search::Bits common;
        common.set();
        for (const auto& [r,c] : Search::bitmap_points(board, centers)) {
            Search::Bits local;
            for (const auto& entry : defense_candidates(search, board, r, c, true, 3-side)) {
                const auto [pr,pc] = entry.first;
                local.set(pr * SIZE + pc);
            }
            common &= local;
            if (common.none()) return 0;
        }
        return 1;
    }

    bool expired() const {
        SearchCancellation::check();
        return search.vcf_deadline && std::chrono::steady_clock::now() >= *search.vcf_deadline;
    }

    // 只沿直接派生边建立索引。无须等到一条路线单独解杀才登记 F。
    // 实际走到分叉时重新匹配子树，绝不将兄弟节点视为同时落子。
    Route reachable(int i, Bits& touched) {
        auto& index = graph().reverse[side-1];
        index.sync(search.position_bits());
        if (!index.valid[i]) {
            Bits mask;
            const auto targets = derive(i,mask);
            touched |= mask;
            if (!expired()) index.publish(i,{{search.position_bits(),mask},targets});
            return targets;
        }
        touched |= index.current[i].dep.mask;
        return index.current[i].targets;
    }

    Route derive(int i, Bits& touched) {
        auto& g = graph();
        const auto key = search.position_bits();
        auto& bucket = g.reach[side-1][i];
        for (const auto& entry : bucket) {
            if (!entry.dep.matches(key)) continue;
            touched |= entry.dep.mask;
            return entry.targets;
        }
        Route targets;
        Bits mask = four_scope(i);
        targets.fours.set(i);
        const auto edge = g.exchange(search,board,side,i);
        // 每层冲四都可派生活三，包括末端。多应手留给真实 MIN/MAX 展开。
        targets.threes = edge.next.threes;
        if (edge.block >= 0) targets.forced.set(edge.block);
        if (edge.block >= 0 && edge.next.fours.any()) {
            const int b = edge.block;
            auto attack = search.simulate(board,i/SIZE,i%SIZE,side);
            auto reply = search.simulate(board,b/SIZE,b%SIZE,3-side);
            for (auto [r,c] : Search::bitmap_points(board,edge.next.fours)) {
                if (expired()) break;
                const auto child = derive(r*SIZE+c,mask);
                targets.fours |= child.fours;
                targets.threes |= child.threes;
                targets.forced |= child.forced;
            }
        }
        touched |= mask;
        if (!expired()) {
            if (bucket.size() == 8) bucket.erase(bucket.begin());
            bucket.push_back({{key,mask},targets});
        }
        return targets;
    }

    // 若每组仅有互逆的两个攻堵点，且任何五格窗口都不可能
    // 派生新冲四或反四，最长链恰为组数。可疑窗口保留逐手验证。
    int separate_pairs(const Bits& choices) {
        if (choices.count() < 4 || choices.count()%2) return 0;
        std::array<int,Search::cell_count> mate;
        mate.fill(-1);
        for (auto [r,c] : Search::bitmap_points(board,choices)) {
            const int i = r*SIZE+c;
            const auto edge = graph().exchange(search,board,side,i);
            if (edge.block < 0 || !choices[edge.block] || edge.next.fours.any()) return 0;
            mate[i] = edge.block;
        }
        for (int i=0; i<Search::cell_count; ++i)
            if (mate[i]>=0 && mate[mate[i]]!=i) return 0;
        const auto& key = search.position_bits();
        for (int i=0; i<Search::cell_count; ++i) {
            for (auto [dr,dc] : kDirections) {
                if (!in_board(i/SIZE+4*dr,i%SIZE+4*dc)) continue;
                Bits window;
                for (int j=0;j<5;++j) window.set(i+j*(dr*SIZE+dc));
                const Bits changed = choices & window;
                if (changed.none()) continue;
                Bits singles = changed;
                for (int j=0;j<5;++j) {
                    const int k=i+j*(dr*SIZE+dc);
                    if (changed[k] && window[mate[k]]) singles.reset(k);
                }
                // 整对未用时贡献零子，用后必有双方各一子。仍须检查其他组的单点。
                if (singles.none()) continue;
                const auto own = (window & key[side-1]).count();
                const auto opp = (window & key[2-side]).count();
                if ((!opp && own+singles.count()>=3) ||
                    (!own && opp+singles.count()>=4)) return 0;
            }
        }
        return static_cast<int>(choices.count()/2);
    }

    void remember_win(int i, const Bits& scope) {
        auto& g = graph();
        auto& bucket = g.wins[side-1][i];
        const auto key = search.position_bits();
        for (const auto& dep : bucket)
            if (dep.mask == scope && dep.matches(key)) return;
        if (bucket.size() >= 16) bucket.erase(bucket.begin());
        bucket.push_back({key,scope});
        g.winning_starts[side-1].set(i);
    }

    // 放宽约束，允许进攻方无视反冲。即使这样也造不出双出口，才可排除反杀。
    bool independent_no_win(Bits& scope) {
        using Window = std::array<int,5>;
        static const auto through = [] {
            std::array<std::vector<Window>,Search::cell_count> result;
            for (int i=0;i<Search::cell_count;++i) for (auto [dr,dc] : kDirections) {
                if (!in_board(i/SIZE+4*dr,i%SIZE+4*dc)) continue;
                Window w;
                for (int j=0;j<5;++j) w[j]=i+j*(dr*SIZE+dc);
                for (int x : w) result[x].push_back(w);
            }
            return result;
        }();
        const auto& key = search.position_bits();
        std::array<int,Search::cell_count> mate, queue;
        mate.fill(-1);
        int tail = 0;
        auto pair = [&](int a,int b) {
            mate[a]=b;
            mate[b]=a;
            queue[tail++]=a;
            queue[tail++]=b;
        };
        // 所有当前冲四必须各有唯一、互逆的应手。
        const auto& starts = search.four_bits(side);
        for (int i=0;i<Search::cell_count;++i) if (starts[i]) {
            scope |= four_scope(i);
            const int b = graph().exchange(search,board,side,i).block;
            if (b<0 || !starts[b]) return false;
            if (mate[i]>=0) {
                if (mate[i]!=b) return false;
            } else {
                if (mate[b]>=0) return false;
                pair(i,b);
            }
        }
        // 只有经过新配对端点的窗口，未配对空点数才会下降。
        for (int head=0;head<tail;++head) {
            const int x = queue[head];
            scope |= four_scope(x);
            for (const auto& w : through[x]) {
                int unpaired[5], n=0;
                bool covered=false;
                for (int y : w) {
                    if (key[2-side][y]) { covered=true; break; }
                    if (key[side-1][y]) continue;
                    if (mate[y]<0) unpaired[n++]=y;
                    else if (mate[y]>y && std::find(w.begin(),w.end(),mate[y])!=w.end()) {
                        covered=true;
                        break;
                    }
                }
                if (covered || n>2) continue;
                if (n<2) return false;
                pair(unpaired[0],unpaired[1]);
            }
        }
        return true;
    }

    // 只判断是否有连续冲四胜线。不同交换顺序得到相同双色占位时共用一次结论。
    // 入口双方均无立即成五，之后仅防方刚下的堵子能产生新的反冲。
    struct CounterSearch {
        ThreatGraph::Fours& solver;
        Bits& scope;
        ThreatGraph::ProofPath& path;
        std::unordered_set<Search::PositionKey,PositionHash> failed{};

        // 按行优先顺序逐个取置位点，避免依赖特定标准库的 bitset 内部布局。
        struct Points {
            const Bits& bits;
            int offset = -64;
            std::uint64_t word = 0;
            int next() {
                while (!word) {
                    offset += 64;
                    if (offset >= Search::cell_count) return -1;
                    word = ((bits >> offset) & Bits(~0ULL)).to_ullong();
                }
                const int index = offset + std::countr_zero(word);
                word &= word - 1;
                return index;
            }
        };

        // 窗口中心是本次落子，只需保存其余四格。每个点最多穿过 4×5 个窗口。
        static_assert(Search::cell_count <= 256);
        using Window = std::array<std::uint8_t,4>;
        static const auto& windows(int i) {
            static const auto through = [] {
                std::array<std::vector<Window>,Search::cell_count> lines;
                for (int x=0;x<Search::cell_count;++x) for (auto [dr,dc] : kDirections) {
                    if (!in_board(x/SIZE+4*dr,x%SIZE+4*dc)) continue;
                    const int stride = dr*SIZE+dc;
                    for (int j=0;j<5;++j) {
                        Window w{};
                        int n=0;
                        for (int k=0;k<5;++k) if (j!=k)
                            w[n++]=static_cast<std::uint8_t>(x+k*stride);
                        lines[x+j*stride].push_back(w);
                    }
                }
                return lines;
            }();
            return through[i];
        }

        // 己子计 1，对方计 5，四格求和可同时读出双方数量。
        std::array<std::uint8_t,Search::cell_count> cells{};
        void init(const Bits& own, const Bits& other) {
            for (int i=0;i<Search::cell_count;++i) cells[i]=own[i]+5*other[i];
        }
        int sum(const Window& w) const {
            return cells[w[0]]+cells[w[1]]+cells[w[2]]+cells[w[3]];
        }

        void publish(Search::PositionKey key,int move,const Bits& ends) {
            // CounterSearch stores own/opponent, Search always stores black/white.
            if (solver.side==WHITE) std::swap(key[0],key[1]);
            solver.graph().link_four(key,solver.side,move,ends);
        }
        // -2 超时，-1 无杀，非负值为必杀起手。
        int find(const Bits& own, const Bits& other, Bits choices, const Bits& must,
                 std::size_t depth=0) {
            if (solver.expired()) return -2;
            const Bits all = choices;
            if (must.any()) choices &= must;
            if (choices.none()) return -1;
            const Search::PositionKey key{own,other};
            if (failed.contains(key)) return -1;
            const Bits empty = ~(own | other);
            Points points{choices};
            for (int i=points.next();i>=0;i=points.next()) {
                // 路径按攻点顺序重放，已排除的兄弟分支已计入依赖范围。
                if (depth<path.moves.size() && i<path.moves[depth]) continue;
                scope |= four_scope(i);
                Bits ends, derived;
                const Bits vacant = Bits(empty).reset(i);
                for (const auto& w : windows(i)) {
                    const int n = sum(w);
                    if (n!=3 && n!=2) continue;
                    Bits& target = n==3 ? ends : derived;
                    for (auto x : w) if (!cells[x]) target.set(x);
                }
                // 旧冲四可能已经被前一次堵子封住。
                if (ends.none()) continue;
                if (ends.count()>1) {
                    publish(key,i,ends);
                    return i;
                }
                const int b = Points{ends}.next();
                scope |= four_scope(b);
                Bits next = own;
                next.set(i);
                Bits reply = other;
                reply.set(b);
                Bits counter;
                cells[i]=1;
                cells[b]=5;
                for (const auto& w : windows(b)) {
                    if (sum(w)!=15) continue;
                    for (auto x : w) if (!cells[x]) counter.set(x);
                }
                const int child = counter.count()>1 ? -1 :
                    find(next,reply,(all | derived) & vacant & ~ends,counter,depth+1);
                cells[i]=cells[b]=0;
                if (child==-2) {
                    if (path.moves.size()<=depth) path.moves.resize(depth+1);
                    path.moves[depth]=i;
                    return -2;
                }
                if (depth<path.moves.size()) path.moves.resize(depth);
                if (child>=0) {
                    publish(key,i,ends);
                    return i;
                }
            }
            failed.insert(key);
            return -1;
        }
    };

    // 查询按证据需求分流。布尔无杀不包含长度，也不能代替防守任务。
    VcfResult query(FourChains* chains = nullptr, VctResult* stats = nullptr) {
        if (expired()) {
            if (chains) {
                // 超时只列出未决起手，不能读取已缓存的长前缀来强制后续落子。
                *chains = {};
                auto unresolved = solve(chains);
                chains->complete = false;
                chains->state = unresolved.state;
                return unresolved;
            }
            VcfResult incomplete;
            incomplete.complete = false;
            incomplete.state = VcfState::Incomplete;
            return incomplete;
        }
        auto& g = graph();
        const Suffix key{search.position_bits(),Bits(defending),side==BLACK};
        if (const auto* old = g.summaries.find(key); old && old->blocks==root_blocks) {
            if (chains) *chains = old->chains;
            if (stats) {
                if (old->result.win) ++stats->proof_hits;
                else ++stats->no_win_hits;
            }
            return old->result;
        }
        if (!chains) {
            if (search.tactical_bits(side,Search::Tactical::Five).any()) return solve();
            VctResult local;
            return counter_proof(stats ? *stats : local);
        }
        *chains = {};
        auto result = solve(chains);
        chains->complete = result.complete && !result.win;
        chains->state = result.state;
        if (result.complete && !expired()) g.summaries.get(key) = {result,*chains,root_blocks};
        return result;
    }

    // 唯一应手的快速证明和完整链查询共享同一张图。
    VcfResult counter_proof(VctResult& stats) {
        auto& g = graph();
        if (const auto* line=g.forced(search.position_bits(),side)) {
            ++stats.proof_hits;
            ++stats.forced_line_hits;
            VcfResult result;
            result.win=line->plan->moves.begin()->first;
            result.state=VcfState::Win;
            result.win_scope.set(); // Exact-board reuse only.
            return result;
        }
        Bits starts = g.winning_starts[side-1] & search.four_bits(side);
        const auto& must = search.tactical_bits(3-side,Search::Tactical::Five);
        if (must.count() > 1) starts.reset();
        else if (must.any()) starts &= must;
        for (auto [r,c] : Search::bitmap_points(board,starts)) {
            for (const auto& dep : g.wins[side-1][r*SIZE+c]) {
                if (!dep.matches(search.position_bits())) continue;
                ++stats.proof_hits;
                VcfResult result;
                result.win = Point{r,c};
                result.state = VcfState::Win;
                result.win_scope = dep.mask;
                return result;
            }
        }
        // 无杀要求全部入口仍一致，且每条交换链的攻堵窗口都未改变。
        const Suffix query{{search.four_bits(side),must},{},side == BLACK};
        const bool cacheable = search.tactical_bits(side,Search::Tactical::Five).none();
        if (cacheable) {
            if (const auto* bucket = g.no_wins.find(query)) {
                for (const auto& dep : *bucket) {
                    if (!dep.matches(search.position_bits())) continue;
                    ++stats.no_win_hits;
                    return {};
                }
            }
        }
        ++stats.proof_searches;
        Bits scope;
        VcfResult result;
        if (!cacheable || search.four_bits(side).count() < 4 || !independent_no_win(scope)) {
            scope.reset();
            if (!cacheable || must.any()) {
                result = solve(nullptr,true,{},&scope);
            } else {
                const auto& key = search.position_bits();
                const Suffix task{key,{},side==BLACK};
                ThreatGraph::ProofPath path;
                if (const auto* old=g.pending_fours.find(task); old && !old->moves.empty()) {
                    path=*old;
                    scope=path.scope;
                    ++stats.resume_hits;
                }
                CounterSearch probe{*this,scope,path};
                probe.init(key[side-1],key[2-side]);
                const int start = probe.find(key[side-1],key[2-side],search.four_bits(side),{});
                if (start==-2) {
                    path.scope=scope;
                    g.pending_fours.get(task)=std::move(path);
                    result.complete=false;
                } else if (start>=0) {
                    result.win = Point{start/SIZE,start%SIZE};
                    result.state = VcfState::Win;
                    result.win_scope = scope;
                    remember_win(start,scope);
                }
                if (start!=-2 && g.pending_fours.find(task)) g.pending_fours.get(task)={};
            }
        }
        if (cacheable && result.complete && !result.win && !expired()) {
            auto& bucket = g.no_wins.get(query);
            if (bucket.size() >= 16) bucket.erase(bucket.begin());
            bucket.push_back({search.position_bits(),scope});
        }
        return result;
    }

    VcfResult solve(FourChains* roots = nullptr, bool proof_only = false,
                    Bits derived = {}, Bits* dependency = nullptr) {
        using Tactical = Search::Tactical;
        const int opp = 3 - side;
        const auto key = search.position_bits();
        auto& g = graph();
        const bool task = defending && !proof_only;
        VcfResult result;
        if (search.tactical_bits(side, Tactical::Five).any()) {
            result.win = search.tactical_points(board, side, Tactical::Five).front();
            result.win_scope = four_scope(result.win->first*SIZE+result.win->second);
            result.state = VcfState::Win;
            return result;
        }
        const auto& must = search.tactical_bits(opp, Tactical::Five);
        const bool forced = must.any();
        if (must.count() > 1) {
            result.state = VcfState::Risk;
            return result;
        }

        // 无法续冲时才采用此终值。它不参与有合法分支时的 MAX。
        VcfState exhausted = forced ? VcfState::Risk : VcfState::Invalid;
        if (defending && !proof_only && !forced && !expired()) {
            if (roots) {
                original = search.tactical_threat_lines(board, opp);
                baseline = capacity(original);
                if (g.task[side-1] != original || g.baseline[side-1] != baseline) {
                    g.task[side-1] = original;
                    g.scope[side-1] = task_scope(original);
                    g.baseline[side-1] = baseline;
                    for (auto& bucket : g.defenses[side-1]) bucket.clear();
                }
            } else {
                *dependency |= g.scope[side-1];
                // 四三降级会读取交叉方向的反四，不能只比较原威胁所在轴。
                for (const auto& [r,c] : search.tactical_points(board, opp, Tactical::Vcf))
                    if (search.subclass(opp,r,c) == 3 && (*dependency)[r*SIZE+c])
                        dependency->set();
                const int now = capacity(search.tactical_threat_lines(board, opp), dependency);
                if (!expired() && now > baseline) {
                    // 首次必解只截断前缀，纯求胜继续使用同一张冲四图。
                    auto continuation = solve(nullptr,true,{},dependency);
                    continuation.resolved_here = true;
                    if (continuation.win) return continuation;
                    result.complete = continuation.complete;
                    result.length = continuation.length;
                    result.state = VcfState::Relief;
                    return result;
                }
                if (now < baseline) exhausted = VcfState::Risk;
            }
        }
        const Bits choices = search.four_bits(side);
        const Bits required = must;
        if (!task && !forced && !expired() && choices.count() >= 4) {
            if (const int length = separate_pairs(choices)) {
                if (dependency) dependency->set();
                result.length = length;
                if (roots) for (auto p : Search::bitmap_points(board,choices))
                    roots->lengths.emplace(p,length);
                return result;
            }
        }
        // 逐个威胁查询。每次真实交换后按新盘面重新生成，不沿用旧交集。
        std::vector<Bits> targets;
        if (task && !roots && !forced && !expired() && (choices & ~derived).any()) {
            if (dependency) dependency->set();
            Bits centers;
            for (const auto& [line,points] : search.tactical_threat_lines(board,opp))
                for (const auto& [source,unused] : original)
                    if (preserves(line,source)) { centers |= points; break; }
            for (auto [r,c] : Search::bitmap_points(board,centers)) {
                Bits local;
                for (const auto& [p,w] : defense_candidates(search,board,r,c,true,opp))
                    local.set(p.first*SIZE+p.second);
                targets.push_back(local);
            }
        }
        const Bits group = derived & choices;
        std::optional<VcfState> best;
        std::shared_ptr<VcfLine> lines;
        auto keep = [&](Point move, VcfPlan next = {}) {
            if (!lines) lines = std::make_shared<VcfLine>();
            lines->moves.emplace(move, std::move(next));
        };
        if (expired()) result.complete = false;
        for (int i = 0; i < SIZE * SIZE; ++i) {
            const int r = i / SIZE, c = i % SIZE;
            if (!choices[i] || (forced && !required[i])) continue;
            const Point start{r, c};
            if (expired()) {
                result.complete = false;
                if (roots && defending) keep(start);
                if (!roots) break;
                continue;
            }
            // 交集只筛选入口，是否必解仍由真实交换后的防守能力决定。
            const auto& blocks = roots ? root_blocks : targets;
            bool independent = task && !group[i];
            if (independent && !forced && !blocks.empty()) {
                Bits mask;
                const auto landings = reachable(i,mask);
                if (dependency) *dependency |= mask;
                if (std::any_of(blocks.begin(),blocks.end(),[&](const Bits& local) {
                        return (local & landings.fours).any();
                    })) independent = false;
            }
            const bool assess = task && !independent;
            const auto edge = g.exchange(search, board, side, i);
            if (dependency) *dependency |= four_scope(i);
            if (edge.block == -1) continue;
            if (edge.block == -2) {
                result.win = start;
                result.win_scope = four_scope(i);
                g.link_four(key,side,i,search.fork_blocks(side,i).reset(i));
                if (result.complete && !expired()) remember_win(i,result.win_scope);
                result.state = VcfState::Win;
                return result;
            }
            const Point block{edge.block/SIZE, edge.block%SIZE};
            auto& bucket = (assess ? g.defenses : g.proofs)[side-1][i];
            Bits touched = four_scope(i) | four_scope(edge.block);
            VcfResult child;
            bool reused = false;
            for (const auto& entry : bucket) {
                if (entry.choices != choices || entry.required != required ||
                    !entry.dep.matches(key)) continue;
                child = entry.result;
                touched |= entry.dep.mask;
                reused = true;
                break;
            }
            if (!reused) {
                Suffix after{key, assess ? edge.next.fours : Bits{}, side==BLACK};
                after.board[side-1].set(i);
                after.board[opp-1].set(edge.block);
                const auto* saved = assess ? nullptr : g.suffixes.find(after);
                if (assess) {
                    const auto it = suffixes.find(after);
                    if (it!=suffixes.end()) saved = &it->second;
                }
                if (saved) {
                    child = saved->first;
                    touched |= saved->second;
                } else {
                    auto attack = search.simulate(board, r, c, side);
                    auto reply = search.simulate(board, block.first, block.second, opp);
                    Bits below;
                    child = solve(nullptr, !assess, edge.next.fours, &below);
                    touched |= below;
                    if (child.complete) {
                        if (assess) suffixes.emplace(after, std::pair{child,below});
                        else g.suffixes.get(after) = {child,below};
                    }
                }
                if (child.complete) {
                    if (bucket.size() == 16) bucket.erase(bucket.begin());
                    bucket.push_back({{key,touched},choices,required,child});
                }
            }
            if (dependency) *dependency |= touched;
            if (child.win) {
                result.win = start;
                if (child.resolved_here || child.relief) {
                    if (child.relief) {
                        auto reply = std::make_shared<VcfLine>();
                        reply->moves.emplace(block,child.relief);
                        keep(start,reply);
                    } else keep(start);
                    result.relief = lines;
                }
                result.win_scope = four_scope(i) | four_scope(edge.block) | child.win_scope;
                g.link_four(key,side,i,Bits{}.set(edge.block));
                if (result.complete && child.complete && !expired()) remember_win(i,result.win_scope);
                result.state = VcfState::Win;
                return result;
            }
            if (!child.complete) {
                result.complete = false;
                if (roots && defending) keep(start);
                continue;
            }
            result.length = std::max(result.length, 1 + child.length);
            if (roots) roots->lengths.emplace(start, 1 + child.length);
            // 未命中防点的起手仍提供反四风险和最长链证据。
            if (independent && !roots) continue;
            best = best ? std::max(*best, child.state) : child.state;
            if (child.state == VcfState::Relief) {
                if (roots && defending && !expired()) {
                    auto tail = child.relief ? ThreatGraph::prepend(edge.block,child.relief) : VcfPlan{};
                    g.remember_relief(key,side,{start,ThreatGraph::prepend(i,tail),4,-1,baseline,false});
                }
                if (child.relief) {
                    auto forced_reply = std::make_shared<VcfLine>();
                    forced_reply->moves.emplace(block, child.relief);
                    keep(start, forced_reply);
                } else {
                    keep(start);
                }
            }
        }
        result.relief = lines;
        result.state = result.complete ? best.value_or(exhausted) : VcfState::Incomplete;
        return result;
    }
};

// 固定发起方视角。威胁降到三以后，防方可以选择堵点，也可以在别处反冲。
// 各等级共用攻堵边，不能复用忽略新增低级威胁的 VCF 终值。
struct ThreatGraph::Threats {
    using State = VcfState;
    static_assert(classify_bound(State::Relief,State::Relief,State::Win)==Bound::Upper);
    static_assert(classify_bound(State::Invalid,State::Risk,State::Invalid)==Bound::Lower);
    static_assert(!usable(Bound::Upper,State::Relief,State::Risk,State::Win));
    static_assert(!usable(Bound::Lower,State::Invalid,State::Risk,State::Win));
    static_assert(!usable(Bound::Exact,State::Incomplete,State::Risk,State::Win));
    using Clock = std::chrono::steady_clock;
    using Tactical = Search::Tactical;
    struct Value {
        State state;
        VcfPlan plan{}, prefix{};
        bool at_relief = false;
        Bits win_points{}; // 仅本次胜证的攻堵、兑现及出口，不混入其他必解路线
    };
    Search& search;
    Board& board;
    int side;
    int limit;
    Clock::time_point deadline;
    std::optional<Point> forbidden;
    VctResult& stats;
    int level;
    Search::PositionKey origin;
    bool extended = false;
    bool win_only = false;
    NumberNode* generating=nullptr;
    bool all_counters = false;
    bool allow_setups = false;
    ThreatGraph::Fours four{search, board, side};
    int baseline = 3;

    bool timed_out() const {
        return Clock::now() >= deadline || four.expired();
    }
    ThreatGraph::Frontier* pending = nullptr;
    const Bits* focus = nullptr;
    Bits* completed = nullptr;
    RepairStats* repair_stats = nullptr;
    // 保存游标所指的未完成边。回放时只重做路径落子，不重复扣除已进入的节点。
    struct Cursor {
        ThreatGraph::Frontier* pending;
        std::size_t ply;
        ThreatGraph::Frame frame;
        bool restored = false;

        Cursor(ThreatGraph::Threats& solver,int depth,int remaining,bool defending,State alpha,State beta,
               SearchNode* memo)
            : pending(solver.pending), ply(depth),
              frame{solver.search.position_bits(),solver.side,remaining,defending,alpha,beta} {
            if (memo) {
                // Different parents can order the same edges differently.
                // Resume by point masks, never by the sibling ordinal.
                pending=nullptr;
                restored=memo->entered;
                if (restored) {
                    ++solver.stats.resume_hits;
                    frame.plan=memo->plan;
                    frame.win_points=memo->points;
                }
                return;
            }
            if (!pending || pending->path.size()<=ply) return;
            auto& old = pending->path[ply];
            if (old.board!=frame.board || old.side!=frame.side || old.remaining!=remaining ||
                old.defending!=defending) {
                pending->path.resize(ply);
                return;
            }
            frame = old;
            restored = true;
            ++solver.stats.resume_hits;
        }
        void save(std::optional<State> best,VcfPlan plan,VcfPlan prefix) {
            if (!pending) return;
            frame.best = best;
            frame.plan = std::move(plan);
            frame.prefix = std::move(prefix);
            if (pending->path.size()<=ply) pending->path.resize(ply+1);
            pending->path[ply] = frame;
        }
        void advance() {
            if (pending && pending->path.size()>ply+1) pending->path.resize(ply+1);
        }
        static std::shared_ptr<VcfLine> copy(const VcfPlan& p) {
            return p ? std::make_shared<VcfLine>(*p) : nullptr;
        }
    };

    bool enter(int ply) {
        if (stats.nodes >= limit || timed_out()) return false;
        ++stats.nodes;
        stats.depth = std::max(stats.depth, ply);
        return true;
    }
    Bits five(int p) const { return search.tactical_bits(p, Tactical::Five); }

    // 存在一手能产生两个不同成五出口（活四、双四）。防方若不反冲，
    // 必须消除所有这样的落点。落在任一出口附近也要实际模拟复核。
    const Bits& forks(int p) const { return search.fork_bits(p); }

    int capacity() {
        const auto current = search.tactical_threat_lines(board,3-side);
        four.original = current;
        return four.capacity(current);
    }

    // 双方共用路径预算。零温仍可完成一次堵三，欠温后只能冲四或堵四。
    static int cost(bool blocks_four, bool makes_four) {
        return blocks_four || makes_four ? 0 : 1;
    }
    static int after_move(int remaining,bool blocks_four,bool makes_four) {
        // At zero a defensive three may incur one point of debt.
        // Rechecking a closed line never replenishes that debt.
        return std::max(-1,remaining-cost(blocks_four,makes_four));
    }
    using Setup=Search::SetupSnapshot;
    enum class AttackOutcome { Refuted, Quiet, Threat };
    AttackOutcome classify(const Setup& setup,int remaining,Bits& upgrades,int move) const {
        if (five(side).any()) return AttackOutcome::Threat;
        if (level==4) return AttackOutcome::Quiet;
        if (forks(3-side).any()) return AttackOutcome::Refuted;
        if (forks(side).any()) return AttackOutcome::Threat;
        upgrades=setup.targets(search,side,level,remaining);
        if (upgrades.any()) {
            if (repair_stats) repair_stats->setup_moves.set(move);
            return AttackOutcome::Threat;
        }
        return setup.active ? AttackOutcome::Refuted : AttackOutcome::Quiet;
    }
    static bool implicit_reply(bool constrained,bool counter,const Bits& surviving) {
        return constrained && !counter && surviving.any();
    }
    bool reuse = true;
    // 冲四和造三记录直接派生边，两步布局另带实际升级点用于续招排序。
    struct Source {
        int point;
        int level; // 0 表示普通应手，仍需作为另一方的分支键
    };
    Bits continuations(int player, Source source, int reply, int remaining) {
        if (!source.level) return {};
        const auto next = four.graph().exchange(search,board,player,source.point,reply,
                                                source.level==4,&stats,reuse).next;
        const Bits fours = next.fours & search.four_bits(player);
        Bits threes;
        if (level<=3 && remaining>=0)
            threes = next.threes & search.vct_three_bits(player);
        if (source.level==3) {
            stats.three_to_four += static_cast<int>(fours.count());
            stats.three_to_three += static_cast<int>(threes.count());
        }
        return fours | threes;
    }

    NodeKey position_key(int remaining,bool defending,const Bits* follow) const {
        Bits mode(2*(remaining+1)+int(defending));
        mode.set(10,follow!=nullptr);
        mode.set(11,allow_setups);
        mode.set(12,level==2);
        mode.set(13,search.proof_order==Search::ProofOrder::WPNS);
        return {{search.position_bits(),mode,side==BLACK},follow ? *follow : Bits{}};
    }

    // 根起手独立求值。内部窗口只裁掉不可能进入解杀策略的兄弟分支。
    // 保留所有必解路线，因此不能用已找到的必解排除另一个同级方案。
    template<class F>
    Value shared(int ply,int remaining,bool defending,const Bits* follow,State alpha,State beta,F&& expand) {
        if (!all_counters || !ply) return expand(nullptr);
        auto key=position_key(remaining,defending,follow);
        // Partial move masks also depend on the window that pruned siblings.
        // Keep them separate even before a completed bound is published.
        key.position.derived.set(14+static_cast<int>(alpha));
        key.position.derived.set(18+static_cast<int>(beta));
        auto& cache=four.graph().positions;
        auto saved=cache.find(key);
        auto node=saved ? *saved : nullptr;
        if (node && usable(node->bound,node->state,alpha,beta)) {
            ++stats.cache_hits;
            return {node->state,node->plan,{},false,node->points};
        }
        if (!node) {
            if (stats.nodes>=limit || timed_out()) return {State::Incomplete};
            node=std::make_shared<SearchNode>();
            cache.get(key)=node;
        }
        auto result=expand(node.get());
        if (result.state!=State::Incomplete && !stats.proof_incomplete) {
            node->state=result.state;
            node->bound=classify_bound(result.state,alpha,beta);
            node->plan=result.plan;
            node->points=result.win_points;
        }
        return result;
    }

    using NodePtr=std::shared_ptr<NumberNode>;
    int rewind_ply=SIZE*SIZE+1;
    void propagate(NodePtr start,bool defending) {
        const bool weak=search.proof_order==Search::ProofOrder::WPNS;
        std::vector<NodePtr> layer{start},next;
        while (!layer.empty()) {
            for (auto& node:layer) {
                node->queued=false;
                const int old=node->best;
                bool changed=node->update(defending,weak);
                if (node->active>=0 && (node->best!=old || node->state!=State::Incomplete))
                    rewind_ply=std::min(rewind_ply,node->active);
                if (!changed) continue;
                for (auto& link:node->parents) {
                    auto p=link.lock();
                    if (p && !p->queued && p->state==State::Incomplete) {
                        p->queued=true;
                        next.push_back(p);
                    }
                }
                if (node->state!=State::Incomplete) node->parents.clear();
            }
            layer.swap(next);
            next.clear();
            defending=!defending;
        }
    }

    // Keep journals on the common prefix until a selected edge changes.
    void visit_numbered(NodePtr node,int ply,int remaining) {
        while (node->state==State::Incomplete && stats.nodes<limit && !timed_out()) {
            if (rewind_ply<ply) return;
            rewind_ply=SIZE*SIZE+1;
            node->active=ply;
            step_numbered(node,ply,remaining);
            node->active=-1;
        }
    }

    void step_numbered(const NodePtr& node,int ply,int remaining) {
        const bool defending=ply%2;
        if (!node->entered) {
            generating=node.get();
            auto result=defending
                ? expand_defense(ply,remaining,State::Relief,State::Win,{-1,0},{-1,0},node->targets,nullptr)
                : expand_attack(ply,remaining,State::Relief,State::Win,{-1,0},{-1,0},node->following ? &node->targets : nullptr,nullptr);
            generating=nullptr;
            if (result.state==State::Incomplete && node->edges.empty() && timed_out()) return;
            node->entered=true;
            node->state=result.state;
            node->plan=result.plan;
            propagate(node,defending);
            return;
        }
        if (timed_out()) return;
        // The same independently checked reply groups as DFS. Never
        // close a free AND just because most of its replies look alike.
        if (defending && node->free && !node->grouped && node->won.any() &&
            limit-stats.nodes>=2) {
            const Bits eligible=node->unknown & node->shareable;
            for (const auto& e:node->edges) {
                if (!node->won[e.move] || !node->shareable[e.move] ||
                    !e.child || !e.child->plan) continue;
                auto line=std::make_shared<VcfLine>();
                line->free_replies=true;
                Bits footprint;
                group_replies(*line,footprint,e.child->plan,eligible,e.move);
                node->grouped=true;
                if (!line->moves.empty()) {
                    for (const auto& [p,tail]:line->moves) node->label(p.first*SIZE+p.second,true);
                    node->shared_plan=line;
                    propagate(node,true);
                }
                return;
            }
        }
        auto& edge=node->edges[node->best];
        const int i=edge.move,player=defending ? 3-side : side;
        const int pay=cost(node->forced,search.four_bits(player)[i]);
        const Bits* carry=!defending && !edge.child && node->forced && node->following
                          ? &node->targets : nullptr;
        const Setup setup(search,side,!defending && !edge.child && node->setups[i],carry);
        auto played=search.simulate(board,i/SIZE,i%SIZE,player);
        if (!edge.child) {
            Bits targets;
            if (!defending && classify(setup,remaining-pay,targets,i)!=AttackOutcome::Threat) {
                node->label(i,false);
                propagate(node,false);
                return;
            }
            const bool counter=defending && five(player).any();
            if (defending && implicit_reply(!node->forced && !node->free,counter,forks(side))) {
                node->label(i,true);
                propagate(node,true);
                return;
            }
            if (pay && remaining<0) {
                if (defending) node->state=State::Invalid;
                else node->label(i,false);
                propagate(node,defending);
                return;
            }
            const bool follow=defending && node->free;
            if (follow) targets=node->targets & search.immediate_attacks(side);
            auto& slot=four.graph().numbered.get(position_key(remaining-pay,!defending,follow || targets.any() ? &targets : nullptr));
            const bool hit=bool(slot);
            if (!slot) {
                slot=std::make_shared<NumberNode>();
                slot->following=follow;
                slot->targets=targets;
            }
            edge.child=slot;
            if (slot->state==State::Incomplete) {
                std::erase_if(slot->parents,[](auto& p){return p.expired();});
                slot->parents.push_back(node);
            }
            if (hit && slot->entered) {
                ++stats.cache_hits;
                propagate(node,defending);
                return;
            }
        }
        visit_numbered(edge.child,ply+1,remaining-pay);
    }

    Value numbered_search(int remaining,NodePtr& root) {
        pending=nullptr;
        if (!root) root=std::make_shared<NumberNode>();
        while (root->state==State::Incomplete) {
            if (stats.nodes>=limit || timed_out()) return {State::Incomplete};
            visit_numbered(root,0,remaining);
        }
        if (root->state==State::Win && root->plan)
            stats.starts[root->plan->moves.begin()->first]=State::Win;
        Value result{root->state,root->plan};
        root.reset(); // a rejected candidate changes the root mask
        return result;
    }

    Value attack(int ply, int remaining, State alpha = State::Risk, State beta = State::Win,
                 Source previous = {-1,0}, Source opposing = {-1,0}, const Bits* follow = nullptr) {
        return shared(ply,remaining,false,follow,alpha,beta,[&](SearchNode* memo){
            return expand_attack(ply,remaining,alpha,beta,previous,opposing,follow,memo);
        });
    }
    Value expand_attack(int ply,int remaining,State alpha,State beta,
                        Source previous,Source opposing,const Bits* follow,SearchNode* memo) {
        Cursor cursor(*this,ply,remaining,false,alpha,beta,memo);
        if (!cursor.restored && !enter(ply)) return {State::Incomplete};
        if (memo) memo->entered=true;
        const int opp = 3-side;
        auto wins = five(side);
        if (!ply && forbidden) wins.reset(forbidden->first*SIZE+forbidden->second);
        if (wins.any()) {
            const auto move = Search::bitmap_points(board,wins).front();
            if (!ply) stats.starts[move] = State::Win;
            auto plan = std::make_shared<VcfLine>();
            plan->moves[move] = {};
            return {State::Win,plan,{},false,wins};
        }
        const auto must = five(opp);
        if (must.count() > 1) return {State::Risk};
        // This is a lookup only. A miss never starts a second search.
        if (reuse && (ply || !focus) && !cursor.restored && search.four_bits(side).any()) {
            if (const auto* line=four.graph().forced(search.position_bits(),side,ply ? std::nullopt : forbidden)) {
                const auto move=line->plan->moves.begin()->first;
                const int i=move.first*SIZE+move.second;
                if ((ply || !forbidden || move!=*forbidden) && (must.none() || must[i])) {
                    if (!ply) stats.starts[move]=State::Win;
                    ++stats.forced_line_hits;
                    ++stats.cache_hits;
                    return {State::Win,line->plan,{},false,line->points};
                }
            }
        }
        const bool threatened = level <= 3 && forks(opp).any();
        bool relieved = false;
        State exhausted = State::Risk;
        if (must.none() && !threatened) {
            const int now = ply && !win_only ? capacity() : baseline;
            if (now > baseline) {
                if (!extended) return {State::Relief,{}, {},true};
                relieved = true;
                ++stats.relief_nodes;
            }
            exhausted = now < baseline ? State::Risk : State::Invalid;
        }

        // 先看四，再看双三、单活三。被反冲时只允许占唯一堵点。
        const bool blocking=must.any();
        auto [choices,p43,p33,multiple]=attacks_for(search,side,level,remaining,
            allow_setups,follow!=nullptr,threatened,must,extended ? &board : nullptr,
            reuse ? &stats : nullptr);
        if (!ply && focus) choices &= *focus;
        if (!ply && forbidden && in_board(forbidden->first,forbidden->second))
            choices.reset(forbidden->first*SIZE+forbidden->second);
        if (memo) {
            memo->unknown=choices & ~(memo->won | memo->lost);
            choices=memo->unknown;
        }
        // A setup target orders the continuation; it is not a forced move.
        const Bits added = search.position_bits()[side-1] & ~origin[side-1];
        const Bits linked = continuations(side,previous,opposing.point,remaining) & choices;
        auto moves = Search::bitmap_points(board,choices);
        auto grade = [&](Point p) {
            const int i=p.first*SIZE+p.second;
            if (follow && (*follow)[i]) return -1;
            if (p43[i]) return multiple[i] ? 18 : 19;
            if (p33[i]) return multiple[i] ? 20 : 21;
            return search.subclass(side,p.first,p.second);
        };
        std::stable_sort(moves.begin(),moves.end(),[&](Point a, Point b) {
            if (grade(a)!=grade(b)) return grade(a)<grade(b);
            return linked[a.first*SIZE+a.second] && !linked[b.first*SIZE+b.second];
        });
        if (generating) {
            generating->setups=p43 | p33;
            generating->generate(moves,blocking);
            return {State::Incomplete};
        }
        std::optional<State> best;
        if (relieved) best = State::Relief;
        std::shared_ptr<VcfLine> plan, prefix;
        // The unrestricted certificate pass has more path budget than
        // empty cells. Origin only affects ordering there. A transposition
        // may therefore reuse the same per-move bound across repair roots.
        const bool full=all_counters && win_only && extended && !allow_setups &&
                        level==3 && remaining>=Search::cell_count-int(
                            search.position_bits()[0].count()+search.position_bits()[1].count());
        const auto mode=full ? 0 : (remaining+1)*128+64*int(win_only)+
            baseline*16+8*int(allow_setups)+4*int(extended)+(level-2);
        Bits context(mode);
        context.set(Search::cell_count-1,all_counters);
        context.set(Search::cell_count-2,allow_setups && follow);
        const ThreatGraph::ThreatKey key{{search.position_bits(),context,side==BLACK},
                                        full ? Search::PositionKey{} : origin,blocking && follow ? *follow : Bits{}};
        if (cursor.restored) {
            best = cursor.frame.best;
            plan = Cursor::copy(cursor.frame.plan);
            prefix = Cursor::copy(cursor.frame.prefix);
            alpha = cursor.frame.alpha;
            beta = cursor.frame.beta;
        }
        auto interrupted = [&]() -> Value {
            cursor.frame.alpha = alpha;
            cursor.frame.beta = beta;
            cursor.save(best,plan,prefix);
            stats.proof_incomplete = true;
            if (best && *best>=State::Relief) return {*best,plan,relieved ? nullptr : prefix};
            return {State::Incomplete};
        };
        auto& cache = four.graph().threats;
        for (auto& n=cursor.frame.cursor;n<moves.size();++n) {
            const Point move = moves[n];
            if (!ply && move == forbidden) continue;
            if (timed_out()) return interrupted();
            const int index = move.first*SIZE+move.second;
            const bool active = must.none() && !threatened && !search.four_bits(side)[index];
            const bool derived = extended && active && search.vct_three_bits(side)[index] && added.any() &&
                (reuse ? four.graph().derived_three(search,side,index,added)
                       : search.three_supports(side,index).derived(added));
            const int pay = cost(must.any(),search.four_bits(side)[index]);
            if (pay && (remaining<0 || (!remaining && !threatened))) {
                if (remaining<0 && threatened) exhausted = State::Invalid;
                continue;
            }
            Value child{State::Incomplete};
            if (reuse) {
                if (const auto* moves_at_key = cache.find(key)) {
                    if (auto hit = moves_at_key->find(move); hit != moves_at_key->end()) {
                        const auto& entry = hit->second;
                        using Bound = ThreatGraph::Bound;
                        if (usable(entry.bound,entry.state,alpha,beta)) {
                            child = {entry.state,entry.plan,entry.prefix,false,entry.win_points};
                            ++stats.cache_hits;
                            if (entry.bound != Bound::Exact) ++stats.bound_hits;
                        }
                    }
                }
            }
            if (child.state == State::Incomplete) {
                auto [r,c] = move;
                const Bits prior_forks = forks(side);
                const Setup setup(search,side,p43[index] || p33[index],blocking ? follow : nullptr);
                auto played = search.simulate(board,r,c,side);
                const auto ends = five(side);
                Bits upgrades;
                const auto outcome=classify(setup,remaining-pay,upgrades,index);
                if (outcome==AttackOutcome::Refuted) continue;
                if (upgrades.any()) {
                    if (p43[index]) ++stats.setup43; else if (p33[index]) ++stats.setup33;
                }
                if (outcome==AttackOutcome::Quiet) {
                    // 普通堵手的结果只能是风险或无效，无法证明发起方必杀。
                    if (win_only || !extended || level==4 || (!threatened && must.none())) continue;
                    // 此时普通堵手最高为无效。已有同级保证时无法改善 MAX。
                    if (ply && best && *best>=State::Invalid) continue;
                    // 普通堵手交还进攻权。对方有胜证才记风险，不能把其无杀当成我方胜证。
                    ThreatGraph::Threats reply{search,board,opp,limit,deadline,{},stats,level,origin,true,true};
                    reply.reuse = reuse;
                    reply.allow_setups = allow_setups;
                    reply.pending = pending;
                    stats.paid_threes += pay;
                    const auto response = reply.attack(ply+1,remaining-pay,State::Relief,State::Win,
                                                       opposing,{index,0});
                    if (response.state==State::Incomplete || stats.proof_incomplete)
                        return interrupted();
                    child = {response.state==State::Win ? State::Risk : State::Invalid};
                } else {
                    stats.derived_threes += derived;
                    stats.paid_threes += pay;
                    ++stats.attacks;
                    const bool new_fork = (forks(side) & ~prior_forks).any();
                    const Source source{index,ends.any() ? 4 : new_fork ? 3 : 0};
                    child = defend(ply+1,remaining-pay,alpha,beta,source,opposing,upgrades);
                }
                if (reuse && !stats.proof_incomplete && child.state != State::Incomplete && !timed_out()) {
                    const auto bound = classify_bound(child.state,alpha,beta);
                    cache.get(key).insert_or_assign(move,ThreatGraph::Branch{
                        child.state,bound,child.plan,child.prefix,child.win_points});
                }
            }
            if (child.state == State::Incomplete || stats.proof_incomplete) return interrupted();
            if (memo) memo->label(index,child.state==State::Win);
            cursor.advance();
            if (!ply) stats.starts[move] = child.state;
            // Keep each finished root independently, even if a later sibling times out.
            if (reuse && !ply && child.state==State::Relief && !timed_out())
                four.graph().remember_relief(origin,side,
                    {move,ThreatGraph::prepend(index,child.prefix),level,remaining,baseline,extended});
            if (!best || child.state > *best) best = child.state;
            if (child.state >= State::Relief) {
                if (!plan) plan = std::make_shared<VcfLine>();
                plan->moves.emplace(move,child.plan);
                if (!relieved && (child.prefix || child.state==State::Relief)) {
                    if (!prefix) prefix = std::make_shared<VcfLine>();
                    prefix->moves.emplace(move,child.prefix);
                }
            }
            if (child.state == State::Win) {
                if (reuse && search.four_bits(side)[index] && !five(side)[index]) {
                    Bits exits=search.fork_blocks(side,index);
                    exits.reset(index);
                    four.graph().link_four(search.position_bits(),side,index,exits);
                }
                if (relieved) ++stats.wins_after_relief;
                // Earlier moves include filtered edges which never produced
                // a child state. The winning move itself still needs proof.
                if (!ply && completed) for (std::size_t j=0;j<n;++j) {
                    const auto earlier=moves[j];
                    if (!stats.starts.contains(earlier))
                        completed->set(earlier.first*SIZE+earlier.second);
                }
                // MAX 只需一条已证胜线。兄弟起手不能向它贡献破坏点。
                child.win_points.set(index);
                return {State::Win,plan,prefix,relieved,child.win_points};
            }
            if (ply) {
                if (child.state >= beta) {
                    ++stats.beta_cuts;
                    break;
                }
                alpha = std::max(alpha,std::min(child.state,State::Invalid));
            }
        }
        return {best.value_or(exhausted),plan,prefix,relieved};
    }

    void group_replies(VcfLine& plan, Bits& footprint, const VcfPlan& seed, Bits eligible, int reply);

    // Every attack enters this MIN node, including a forced single block.
    // The cursor, counter search, reply validation and cache have one owner.
    Value defend(int ply, int remaining, State alpha, State beta,
                 Source source, Source opposing, const Bits& upgrades) {
        return shared(ply,remaining,true,upgrades.any() ? &upgrades : nullptr,alpha,beta,[&](SearchNode* memo){
            return expand_defense(ply,remaining,alpha,beta,source,opposing,upgrades,memo);
        });
    }
    Value expand_defense(int ply,int remaining,State alpha,State beta,
                         Source source,Source opposing,const Bits& upgrades,SearchNode* memo) {
        const int opp=3-side;
        Cursor cursor(*this,ply,remaining,true,alpha,beta,memo);
        if (!cursor.restored && !enter(ply)) return {State::Incomplete};
        if (memo) memo->entered=true;
        if (five(opp).any()) return {State::Risk};
        const auto policy=replies_for(search,board,side,reuse ? &stats : nullptr);
        if (policy.free) {
            if (upgrades.none() || policy.direct.none()) return {State::Invalid};
            // A free reply requires a closed win, never a relief bound.
            alpha=State::Risk;
            cursor.frame.beta=State::Win;
        }
        if (policy.exits.count()>1) return {State::Win,{},{},false,policy.exits};
        struct Deferred { int start; Bits footprint, attacks; };
        std::vector<Deferred> deferred;
        auto& proof=cursor.frame.win_points;
        proof |= policy.support;
        Bits moves=policy.direct;
        const auto& targets=policy.support;
        const auto& counters=policy.counters;
        // Certification must test every counter anyway. Build that union
        // directly, without rediscovering reachability on each resume.
        if (policy.constrained() && all_counters) {
            moves |= counters;
        } else if (policy.constrained() && counters.any()) {
            // 独立 VCF 可直接否决当前进攻，不能先按防点筛掉。
            ThreatGraph::Fours counter{search,board,opp};
            const auto counter_win = counter.query(nullptr,&stats);
            if (timed_out() || !counter_win.complete) return {State::Incomplete};
            if (counter_win.win) {
                ++stats.counter_wins;
                return {State::Risk};
            }
            for (auto [r,c] : Search::bitmap_points(board,counters & ~moves)) {
                Bits touched;
                ++stats.bf_checks;
                const auto chain = counter.reachable(r*SIZE+c,touched);
                if ((chain.fours & targets).any()) {
                    moves.set(r*SIZE+c);
                } else if (remaining >= 0 && (chain.threes & targets).any()) {
                    // 零温可堵三兼活三。仅保留入口，后续仍须逐手验证兼防与反冲。
                    moves.set(r*SIZE+c);
                    ++stats.bf_three_links;
                } else {
                    ++stats.bf_skipped;
                    deferred.push_back({r*SIZE+c,chain.fours | chain.forced,chain.fours});
                }
                if (timed_out()) return {State::Incomplete};
            }
        }
        auto plan = Cursor::copy(cursor.frame.plan);
        auto prefix = Cursor::copy(cursor.frame.prefix);
        State worst = cursor.frame.best.value_or(State::Win);
        beta = cursor.frame.beta;
        if (memo) {
            memo->unknown=moves & ~(memo->won | memo->lost);
            moves=memo->unknown;
        }
        auto replies = Search::bitmap_points(board,moves);
        const Bits threes=search.vct_three_bits(opp);
        Bits eligible=policy.shareable(upgrades,threes) & moves;
        if (policy.free) {
            auto priority=[&](Point move) {
                const int i=move.first*SIZE+move.second;
                return counters[i] ? 0 : upgrades[i] ? 1 : threes[i] ? 2 : 3;
            };
            std::stable_sort(replies.begin(),replies.end(),[&](Point a,Point b) {
                return priority(a)<priority(b);
            });
        } else if (policy.constrained() && opposing.level && !replies.empty()) {
            const auto linked = continuations(opp,opposing,source.point,remaining) & moves;
            if (linked.any()) std::stable_partition(replies.begin(),replies.end(),[&](Point p) {
                return linked.test(p.first*SIZE+p.second);
            });
        }
        if (generating) {
            generating->free=policy.free;
            generating->shareable=eligible;
            generating->generate(replies,policy.forced());
            return {State::Incomplete};
        }
        auto pause = [&]() -> Value {
            if (memo) {
                memo->plan=plan;
                memo->points=proof;
            }
            cursor.frame.beta = beta;
            cursor.save(worst,plan,prefix);
            return {State::Incomplete};
        };
        // MIN 先核对直接应手。只有暂时全胜才启动补查；补查产生的新胜线
        // 可能再暴露破坏点。已降级时仍完成已命中的同批应手，不再扩张胜证。
        auto& n = cursor.frame.cursor;
        auto& checked = cursor.frame.checked_counters;
        // A resumed node must never fold an already processed reply into
        // another group, even when its plan was discarded by a bound.
        bool seeded=false;
        for (std::size_t j=0;j<n;++j) {
            const auto [r,c]=replies[j];
            seeded |= eligible[r*SIZE+c];
        }
        for (;;) {
            const bool extra = n == replies.size();
            int start = -1;
            if (extra) {
                if (worst != State::Win && checked.none()) break;
                for (const auto& candidate : deferred) {
                    if (checked[candidate.start]) continue;
                    // P44 can connect two axes. Check this wider dependency only
                    // while verifying a provisional win, outside the VCF cache.
                    if ((candidate.footprint & proof).any() ||
                        (remaining>=0 && search.can_support_p44(opp,candidate.attacks,targets))) {
                        start = candidate.start;
                        break;
                    }
                }
                if (start < 0) break;
            }
            const auto move = extra ? Point{start/SIZE,start%SIZE} : replies[n];
            if (timed_out()) return pause();
            const auto [r,c] = move;
            if (board[r][c] != EMPTY) {
                if (extra) checked.set(start); else ++n;
                continue;
            }
            const int reply=r*SIZE+c;
            if (!extra && plan && plan->moves.contains(move)) { ++n; continue; }
            Value child{State::Invalid};
            {
                const Bits prior=forks(opp);
                auto played=search.simulate(board,r,c,opp);
                const bool counter=five(opp).any();
                if (implicit_reply(policy.constrained(),counter,forks(side))) {
                    eligible.reset(reply);
                    if (memo) memo->label(reply,true);
                    if (extra) checked.set(start); else ++n;
                    continue;
                }
                ++stats.replies;
                stats.setup_replies+=policy.free;
                stats.counters+=counter;
                const int pay=cost(policy.forced(),counter);
                if (!pay || remaining>=0) {
                    stats.paid_threes+=pay;
                    const int kind=counter ? 4 : (forks(opp) & ~prior).any() ? 3 : 0;
                    const Bits next=upgrades & search.immediate_attacks(side);
                    child=attack(ply+1,remaining-pay,alpha,beta,source,{reply,kind},
                                 policy.free ? &next : nullptr);
                }
            }
            if (child.state==State::Incomplete || stats.proof_incomplete) return pause();
            if (memo) memo->label(reply,child.state==State::Win);
            cursor.advance();
            if (extra) {
                checked.set(start);
                ++stats.mirror_checks;
                if (child.state != State::Win) ++stats.mirror_refutations;
            } else ++n;
            if (policy.free && child.state!=State::Win) return {State::Invalid};
            worst = std::min(worst,child.state);
            if (worst == State::Win) {
                proof |= child.win_points;
                proof.set(reply);
            }
            if (worst == State::Risk) return {worst};
            if (worst <= alpha) {
                ++stats.alpha_cuts;
                return {worst};
            }
            // 只要还有机会保留完整解杀树，就继续枚举有效续招。
            if (worst < State::Relief) beta = std::min(beta,worst);
            if (worst >= State::Relief) {
                if (!plan) plan = std::make_shared<VcfLine>();
                plan->free_replies=policy.free;
                plan->moves.emplace(move,child.plan);
                if (reuse && !seeded && eligible[reply] && worst==State::Win && child.plan) {
                    seeded=true;
                    eligible.reset(reply);
                    if (eligible.any() && !timed_out())
                        group_replies(*plan,proof,child.plan,eligible,reply);
                    if (memo) for (const auto& [p,tail] : plan->moves)
                        memo->label(p.first*SIZE+p.second,true);
                }
                if (!policy.free && (child.prefix || child.state==State::Relief || child.at_relief)) {
                    if (!prefix) prefix = std::make_shared<VcfLine>();
                    prefix->moves.emplace(move,child.prefix);
                }
            } else { plan.reset(); prefix.reset(); }
        }
        return {worst,plan,prefix,false,worst==State::Win ? proof : Bits{}};
    }
};

namespace {
// Only windows through an added stone can introduce a new counter.
// Original support stones cannot disappear on an additive path. A rollback
// restores the exact earlier version rather than applying this predicate.
bool independent(const Search::PositionKey& board, int index, int player,
                 const VcfPlan& plan) {
    if (!plan || !plan->requirements || plan->footprint[index]) return false;
    const auto& req = *plan->requirements;
    const auto& mine = board[player-1];
    const auto& theirs = board[2-player];
    if (player==req.attacker) {
        // Keep the forcing order stable if a new support touches a future
        // reply, or changes the exits of a future attack.
        const auto possible = mine | plan->footprint;
        for (const auto& w : ThreatGraph::Fours::CounterSearch::windows(index)) {
            int n=0;
            bool reply=false;
            for (auto j : w) {
                n+=possible[j];
                reply |= req.replies[j];
            }
            if (n>=3 || (reply && n>=2)) return false;
        }
        return true;
    }
    const auto forced = mine | req.replies;
    const auto free = mine | req.before_choice;
    for (const auto& w : ThreatGraph::Fours::CounterSearch::windows(index)) {
        int n=0, m=0;
        bool blocked=false;
        for (auto j : w) {
            if (theirs[j]) { blocked=true; break; }
            n+=forced[j];
            if (req.choice) m+=free[j];
        }
        // Three others plus this stone can give an immediate winning
        // point, including a counter from a mandatory block. Two suffice
        // for a new counter-four only where the defender has a choice.
        if (!blocked && (n>=3 || m>=2)) return false;
    }
    return true;
}
} // namespace

void Search::advance_tactical_version(int index, int player) {
    auto& versions = threat_graph->versions;
    if (versions.entries.empty()) return;
    const auto* parent = threat_graph->inheritance(position_);
    if (!parent) return;
    auto child = position_;
    child[player-1].set(index);
    // Insertion can evict the parent. Copy handles only, never the subtrees.
    const auto* known = versions.find(child);
    ThreatGraph::Version delta;
    const Point played{index/SIZE,index%SIZE};
    bool changed=false;
    for (int s : {0,1}) {
        for (const auto& four : parent->fours[s]) {
            if (independent(position_,index,player,four->plan)) {
                delta.fours[s].push_back(four);
                changed=true;
            }
            if (player==s+1 && four->next && ThreatGraph::first(four)==played) {
                const auto& must=tactical_bits(3-player,Tactical::Five);
                if (must.none() || (must.count()==1 && must[index])) {
                    delta.awaiting[s].push_back(four);
                    changed=true;
                }
            }
        }
        for (const auto& edge : parent->awaiting[s]) {
            if (player!=s+1 && edge->plan->moves.begin()->second->moves.contains(played)) {
                delta.fours[s].push_back(edge->next);
                changed=true;
            }
        }
        auto queue = [&](const ThreatGraph::ProofRef& p, const PositionKey& origin) {
            if (p->move==played || p->strategy->moves.empty()) return;
            if (known) {
                for (auto& q : known->proofs[s]) if (p->move==q->move) return;
                for (auto& r : known->dirty[s]) if (r.proof==p && r.origin==origin) return;
            }
            delta.dirty[s].push_back({p,origin});
            changed=true;
        };
        for (const auto& proof : parent->proofs[s]) {
            if (independent(position_,index,player,proof->strategy)) {
                delta.proofs[s].push_back(proof);
                changed=true;
            } else if (player!=s+1 || !proof->strategy->moves.contains(played)) {
                queue(proof,position_);
            }
            if (player!=s+1) continue;
            auto it=proof->strategy->moves.find(played);
            if (it==proof->strategy->moves.end() || !it->second) continue;
            const auto& tail=it->second;
            std::optional<Point> move;
            if (proof->winner!=player) {
                if (tail->moves.empty()) continue;
                move=tail->moves.begin()->first;
            }
            delta.proofs[1-s].push_back(std::make_shared<const TacticalProof>(
                TacticalProof{proof->winner,move,tail,ThreatGraph::Threats::after_move(
                    proof->remaining,tactical_bits(3-player,Tactical::Five).any(),
                    four_bits(player)[index])}));
            changed=true;
        }
        for (const auto& r : parent->dirty[s]) queue(r.proof,r.origin);
    }
    if (!changed) return;
    auto& v=versions.get(child);
    for (int s : {0,1}) {
        for (auto& p : delta.proofs[s]) ThreatGraph::keep_proof(v.proofs[s],p);
        for (auto& f : delta.fours[s]) ThreatGraph::keep_four(v.fours[s],f);
        for (auto& f : delta.awaiting[s]) ThreatGraph::keep_four(v.awaiting[s],f);
        for (auto& r : delta.dirty[s]) v.dirty[s].push_back(std::move(r));
    }
}

std::vector<TacticalRelief> tactical_reliefs(const Search& search, int turn) {
    if (search.threat_graph)
        if (auto list=search.threat_graph->reliefs.find({search.position_bits(),{},turn==BLACK}))
            return *list;
    return {};
}

std::optional<TacticalProof> tactical_proof(const Search& search, int turn,
                                            std::optional<Point> forbidden) {
    if (!search.threat_graph) return {};
    const auto& graph=*search.threat_graph;
    if (auto v=graph.versions.find(search.position_bits()))
        for (auto& p : v->proofs[turn-1])
            if (!forbidden || p->move!=forbidden) return *p;
    const auto* retained=graph.discovery.find({search.position_bits(),{},turn==BLACK});
    if (retained) for (const auto& p : retained->proofs)
        if (!forbidden || p->move!=forbidden) return *p;
    if (search.four_bits(turn).any() && search.tactical_bits(turn,Search::Tactical::Five).none()) {
        const auto must=search.tactical_bits(3-turn,Search::Tactical::Five);
        if (auto line=graph.forced(search.position_bits(),turn,forbidden)) {
            const auto move=line->plan->moves.begin()->first;
            if (must.none() || (must.count()==1 && must[move.first*SIZE+move.second]))
                return TacticalProof{turn,move,line->plan};
        }
        if (retained) for (const auto& f : retained->fours) {
            const auto m=ThreatGraph::first(f);
            if (m!=forbidden && (must.none() || (must.count()==1 && must[m.first*SIZE+m.second])))
                return TacticalProof{turn,m,f->plan};
        }
    }
    return {};
}

std::vector<TacticalProof> tactical_wins(const Search& search, int turn) {
    std::vector<TacticalProof> out;
    if (!search.threat_graph) return out;
    const auto& g=*search.threat_graph;
    auto v=g.versions.find(search.position_bits());
    if (v) for (const auto& p : v->proofs[turn-1]) if (p->move) {
        out.push_back(*p);
    }
    const auto must=search.tactical_bits(3-turn,Search::Tactical::Five);
    auto append=[&](const auto& lines) {
        for (auto& f : lines) {
            auto m=ThreatGraph::first(f);
            int i=m.first*SIZE+m.second;
            if (must.any() && (must.count()!=1 || !must[i])) continue;
            if (std::any_of(out.begin(),out.end(),[&](const auto& p) {
                return p.move==m && ThreatGraph::same_plan(p.strategy,f->plan);
            })) continue;
            out.push_back({turn,m,f->plan});
        }
    };
    if (auto work=g.discovery.find({search.position_bits(),{},turn==BLACK})) {
        for (auto& p : work->proofs) if (p->move &&
            std::none_of(out.begin(),out.end(),[&](const auto& q) {
                return p->move==q.move && ThreatGraph::same_plan(p->strategy,q.strategy);
            })) out.push_back(*p);
        append(work->fours);
    }
    if (v) append(v->fours[turn-1]);
    if (auto lines=g.forced_lines.find({search.position_bits(),{},turn==BLACK})) append(*lines);
    return out;
}

namespace {
// Verify the selected attack, not every sibling in a plan (some only relieve).
// The checker never calls vct_search. Missing counter lines have a bounded
// repair allowance and are otherwise left unknown.
struct ProofCheck {
    Search& search;
    Board& board;
    int side;
    int left;
    std::chrono::steady_clock::time_point deadline;

    Bits five(int p) const { return search.tactical_bits(p,Search::Tactical::Five); }
    using Path=ThreatGraph::CheckPath;
    Path* path=nullptr;
    bool interrupted=false;
    template<class F>
    VcfPlan visit(Path* node,F&& body) {
        if (node && node->done) return node->result;
        if (node && node->gate && node->gate->closed) return node->gate->result;
        if (std::chrono::steady_clock::now()>=deadline ||
            ((!node || !node->entered) && left<=0)) {
            interrupted=true;
            return {};
        }
        if (!node || !node->entered) --left;
        if (node) node->entered=true;
        auto* parent=std::exchange(path,node);
        auto result=body();
        path=parent;
        if (node && !interrupted) {
            if (node->gate) node->gate->finish(result);
            node->done=true;
            node->result=result;
            node->edges.clear();
            node->continuation.reset();
        }
        return result;
    }
    // Subscribe only on suspension. Synchronous edges return directly
    // and do not allocate reverse links.
    void suspend(int i,ThreatGraph::Gate& current) {
        if (!path) return;
        // Only a suspended path needs a heap identity and reverse links.
        if (!path->gate) path->gate=std::make_shared<ThreatGraph::Gate>(std::move(current));
        auto& child=path->edges[i];
        if (child.gate) child.gate->watch(path->gate,i);
    }
    bool publish = true;
    int budget=VCT_PATH_BUDGET;
    void save(int turn, std::optional<Point> move, VcfPlan plan,int remaining) {
        if (!publish) return;
        auto& v = ThreatGraph::for_search(search).versions.get(search.position_bits());
        ThreatGraph::keep_proof(v.proofs[turn-1],std::make_shared<const TacticalProof>(
            TacticalProof{side,move,std::move(plan),remaining}));
    }

    RepairStats* repair = nullptr;
    Search::PositionKey additions{};

    bool intact(const VcfPlan& plan,const Search::PositionKey& post) const {
        for (int p : {BLACK,WHITE}) {
            if ((plan->footprint & additions[p-1]).any()) return false;
            for (int i=0;i<Search::cell_count;++i)
                if (additions[p-1][i] && !independent(post,i,p,plan))
                    return false;
        }
        return true;
    }

    VcfPlan attack(const VcfPlan& hint, std::optional<Point> required = {}, bool aligned=false) {
        return visit(path,[&]{return check_attack(hint,required,aligned,budget);});
    }
    VcfPlan check_attack(const VcfPlan& hint,std::optional<Point> required,bool aligned,int remaining) {
        if (auto old = publish ? tactical_proof(search,side) : std::nullopt;
            old && old->winner == side && (!required || old->move == required))
            return old->strategy;
        const int defender = 3-side;
        const auto wins = five(side), must = five(defender);
        Bits candidates;
        if (required) candidates.set(required->first*SIZE+required->second);
        else if (wins.any()) candidates = wins;
        else if (must.count() > 1) return {};
        else if (must.any()) candidates = must;
        else if (!publish && hint && hint->moves.size()==1) {
            // Replaying the seed on the pre-defense board may expose the
            // original fork again. Follow the actual suffix to avoid adding
            // that fork's block points to an independent continuation.
            const auto [r,c]=hint->moves.begin()->first;
            candidates.set(r*SIZE+c);
        } else if (search.fork_bits(side).any()) candidates = search.fork_bits(side);
        else if (hint) {
            for (const auto& [m,child] : hint->moves)
                candidates.set(m.first*SIZE+m.second);
        } else {
            // The checker only follows evidence. A hypothetical pass
            // cannot start a real continuation search or publish a proof.
            return publish ? complete_continuation(remaining) : VcfPlan{};
        }
        ThreatGraph::Gate scratch;
        auto& gate=path && path->gate ? *path->gate : scratch;
        if (!gate.initialized) gate.begin(candidates,side,false);
        candidates &= gate.unknown;
        auto ordered=Search::bitmap_points(board,candidates);
        for (auto move : ordered) {
            const auto [r,c] = move;
            const int i = r*SIZE+c;
            VcfPlan replies;
            if (!wins[i]) {
                if (must.any() && (!must[i] || must.count()>1)) {
                    if (path) gate.resolve(i,{});
                    continue;
                }
                VcfPlan branch;
                if (hint) {
                    const auto it = hint->moves.find(move);
                    if (it != hint->moves.end()) branch = it->second;
                }
                // After a remote counter-four, the forced block can restore
                // the same threat. Recheck that reply map on the new board.
                const bool follows = aligned && bool(branch);
                if (!branch && must.any() && !required) branch = hint;
                const int next=ThreatGraph::Threats::after_move(
                    remaining,must.any(),search.four_bits(side)[i]);
                auto guard = search.simulate(board,r,c,side);
                replies=visit(path ? &path->edges[i] : nullptr,
                              [&]{return check_defense(branch,follows,next);});
                if (!replies) {
                    if (interrupted) { suspend(i,gate); return {}; }
                    if (path) gate.resolve(i,{});
                    else if (left<=0) return {};
                    continue;
                }
                save(defender,{},replies,next);
            }
            gate.label(i,true);
            auto plan = ThreatGraph::prepend(i,replies,side);
            save(side,move,plan,remaining);
            return plan;
        }
        return {};
    }

    VcfPlan complete_continuation(int remaining);

    VcfPlan defend(const VcfPlan& hint, bool aligned=false) {
        return visit(path,[&]{return check_defense(hint,aligned,budget);});
    }
    VcfPlan check_defense(const VcfPlan& hint,bool aligned,int remaining) {
        const int defender=3-side;
        if (five(defender).any()) return {};
        const auto policy=ThreatGraph::replies_for(search,board,side);
        if (policy.free && (!hint || !hint->free_replies || policy.direct.none())) return {};
        ThreatGraph::Gate scratch;
        auto& gate=path && path->gate ? *path->gate : scratch;
        if (!gate.initialized) {
            gate.begin(policy.all(),side,true);
            gate.partial=std::make_shared<VcfLine>();
            gate.requirements=std::make_shared<ProofRequirements>();
            gate.requirements->attacker=side;
            gate.requirements->choice=!policy.forced();
            gate.partial->requirements=gate.requirements;
            gate.partial->free_replies=policy.free;
            gate.partial->footprint=policy.exits | policy.support;
            if (policy.exits.count()>1) return gate.partial;
            if (aligned && hint) {
                // Intersect the old certified edges with this version.
                // Removed replies never enter the new gate. Recheck the
                // dependencies on the exact post-reply occupancy without
                // pushing a simulation for an unaffected child.
                Bits previous;
                for (const auto& [m,tail] : hint->moves)
                    previous.set(m.first*SIZE+m.second);
                const Bits retained=previous & gate.unknown;
                repair->added_replies+=int((gate.unknown & ~previous).count());
                auto post=search.position_bits();
                for (auto m : Search::bitmap_points(board,retained)) {
                    const int i=m.first*SIZE+m.second;
                    const auto& tail=hint->moves.at(m);
                    if (!tail) continue;
                    post[defender-1].set(i);
                    if (intact(tail,post)) {
                        gate.resolve(i,tail);
                        ++repair->reused;
                    }
                    post[defender-1].reset(i);
                }
            }
        }
        const auto& req=gate.requirements;
        const Bits replies=gate.unknown;
        // The group belongs to the exact board BEFORE this reply. A
        // repair on a different board must check the new dependency set.
        ThreatGraph::ReplyGroup group{};
        if (publish && hint && req->choice && search.threat_graph) {
            if (auto hit=search.threat_graph->reply_groups.find(
                    {search.position_bits(),{},side==BLACK})) group=*hit;
        }
        for (auto move : Search::bitmap_points(board,replies)) {
            const auto [r,c] = move;
            const int index=r*SIZE+c;
            if (group.covered[index]) {
                const auto edge=hint->moves.find(move);
                if (edge!=hint->moves.end() && edge->second==group.line) {
                    gate.resolve(index,group.line);
                    continue;
                }
            }
            auto guard = search.simulate(board,r,c,defender);
            if (ThreatGraph::Threats::implicit_reply(policy.constrained(),five(defender).any(),
                                                     search.fork_bits(side))) {
                // Implicit defense: the original double exit still wins.
                gate.unknown.reset(index);
                continue;
            }
            VcfPlan child;
            if (hint) {
                const auto it = hint->moves.find(move);
                if (it != hint->moves.end()) child = it->second;
            }
            const int next=ThreatGraph::Threats::after_move(
                remaining,policy.forced(),five(defender).any());
            VcfPlan line;
            // Trust only a closed child reached by the same attack AND reply.
            // New counters and shifted hints always require a fresh proof.
            const bool follows = aligned && bool(child);
            if (publish && req->choice && !aligned) {
                // A repeated certificate check may reuse individual Q wins
                // already proved on this exact post-reply board.
                auto hit=tactical_proof(search,side);
                if (hit && hit->winner==side) line=hit->strategy;
            }
            if (!line) {
                if (!child && five(defender).any()) child = hint;
                line=visit(path ? &path->edges[index] : nullptr,
                           [&]{return check_attack(child,{},follows,next);});
            }
            if (interrupted) { suspend(index,gate); return {}; }
            gate.resolve(index,line);
            if (!line) return {};
        }
        return gate.partial;
    }
};

// Extend a broken certificate with the normal graph's attack/defend,
// ordering, bounds, exchange masks and resumable frontier. Inherit
// the clock, node allowance and the budget left on this specific path.
// A provisional search win is never itself evidence.
VcfPlan ProofCheck::complete_continuation(int remaining) {
    auto& graph=ThreatGraph::for_search(search);
    const auto pos=search.position_bits();
    auto job=path ? path->continuation : nullptr;
    if (!job) {
        auto& slot=graph.continuations.get({pos,Bits(remaining+1+1024*int(search.proof_order)),side==BLACK});
        if (!slot) slot=std::make_shared<ThreatGraph::ProofContinuation>();
        job=slot;
        if (path) path->continuation=job;
    }
    if (path) path->gate=job->signal;
    using Clock=std::chrono::steady_clock;
    struct RestoreDeadline {
        Search& search;
        std::optional<Clock::time_point> saved;
        ~RestoreDeadline() { search.vcf_deadline=saved; }
    } restore{search,search.vcf_deadline};
    if (!restore.saved || deadline<*restore.saved) search.vcf_deadline=deadline;
    while (!job->proof && !job->exhausted) {
        if (left<=0 || Clock::now()>=deadline) { interrupted=true; return {}; }
        if (!job->candidate) {
            VctResult stats;
            ThreatGraph::Threats solver{search,board,side,left,deadline,{},stats,2,pos,true,true};
            solver.allow_setups=true;
            solver.all_counters=true;
            solver.repair_stats=repair;
            solver.pending=&job->cursor;
            // Only exclude rejected candidates. expand_attack owns the rules.
            const Bits choices=~job->rejected;
            solver.focus=&choices;
            stats.starts=job->cursor.starts;
            // Only a closed win can repair this edge. Use the same
            // null window as a mirrored counterattack.
            auto value=search.proof_order==Search::ProofOrder::DepthFirst
                ? solver.attack(0,remaining,VcfState::Relief,VcfState::Win)
                : solver.numbered_search(remaining,job->root);
            left-=stats.nodes;
            if (value.state==VcfState::Incomplete || stats.proof_incomplete) {
                job->cursor.starts=std::move(stats.starts);
                interrupted=true;
                return {};
            }
            job->cursor={};
            auto it=std::find_if(stats.starts.begin(),stats.starts.end(),
                [](const auto& pair){return pair.second==VcfState::Win;});
            if (value.state!=VcfState::Win || !value.plan || it==stats.starts.end()) {
                job->exhausted=true;
                job->signal->finish({});
                return {};
            }
            job->move=it->first;
            job->candidate=value.plan;
        }
        ProofCheck checker{search,board,side,left,deadline};
        checker.budget=remaining;
        checker.path=&job->validation;
        job->proof=checker.attack(job->candidate,job->move);
        left=checker.left;
        if (checker.interrupted) { interrupted=true; return {}; }
        if (!job->proof) job->rejected.set(job->move.first*SIZE+job->move.second);
        job->candidate.reset();
        job->validation={};
    }
    if (job->proof) {
        job->signal->finish(job->proof);
        save(side,job->move,job->proof,remaining);
    }
    return job->proof;
}
} // namespace


void ThreatGraph::Threats::group_replies(VcfLine& plan, Bits& footprint,
                                          const VcfPlan& seed, Bits eligible, int reply) {
    // Removing the seed defense can open new replies. Prove the continuation
    // again on the pre-reply board, without publishing a fictitious pass.
    if (eligible.none() || seed->moves.empty()) return;
    const auto pos=search.position_bits();
    auto& graph=four.graph();
    const auto first=seed->moves.begin()->first;
    VcfPlan base;
    if (auto old=graph.reply_groups.find({pos,{},side==BLACK});
        old && old->line && old->line->moves.begin()->first==first) base=old->line;
    if (!base) {
        // Removing a defender stone preserves every mandatory block of
        // a closed four-only suffix (or gives the attacker an earlier win).
        // A choice node can gain replies, so it still needs verification.
        auto child=pos;
        child[2-side].set(reply);
        auto line=graph.forced_ref(child,side);
        if (line && ThreatGraph::first(line)==first && line->plan->requirements &&
            !line->plan->requirements->choice && !line->plan->footprint[reply])
            base=line->plan;
    }
    if (!base) {
        const int allowance=std::min(32,limit-stats.nodes);
        if (allowance<2) return;
        ProofCheck check{search,board,side,allowance,
                         std::min(deadline,search.vcf_deadline.value_or(deadline))};
        check.publish=false;
        std::optional<Point> required;
        if (!plan.free_replies) required=first;
        base=check.attack(seed,required);
        stats.nodes+=allowance-std::max(0,check.left);
    }
    if (!base || !base->requirements || timed_out()) return;
    eligible &= ~base->footprint;
    for (int i=0;i<Search::cell_count;++i) {
        if (eligible[i] && !independent(pos,i,3-side,base)) eligible.reset(i);
    }
    if (eligible.none() || timed_out()) return;
    four.graph().reply_groups.get({pos,{},side==BLACK})={base,eligible};
    footprint |= eligible | base->footprint;
    for (auto move : Search::bitmap_points(board,eligible)) plan.moves.emplace(move,base);
    stats.shared_replies+=static_cast<int>(eligible.count());
}

RepairStats refresh_tactical_proofs(Search& search, Board& board, int turn, int nodes, int ms) {
    RepairStats stats;
    using Clock=std::chrono::steady_clock;
    if (!search.threat_graph || search.threat_graph.use_count()!=1 || nodes<=0 || ms<=0) return stats;
    auto& versions=search.threat_graph->versions;
    const auto key=search.position_bits();
    auto v=versions.find(key);
    if (!v || v->dirty[turn-1].empty()) return stats;
    // Keep references locally: descendant insertions may evict this version.
    auto pending=std::exchange(versions.get(key).dirty[turn-1],{});
    auto& graph=*search.threat_graph;
    auto& work=graph.discovery.get({key,{},turn==BLACK});
    graph.restore(key,turn,work);
    const auto known=tactical_wins(search,turn);
    auto end=Clock::now()+std::chrono::milliseconds(ms);
    end=std::min(end,search.vcf_deadline.value_or(end));
    for (auto& task : pending) {
        const auto& p=*task.proof;
        if (auto now=versions.find(key); now && std::any_of(now->proofs[turn-1].begin(),
                now->proofs[turn-1].end(),[&](const auto& q){return q->move==p.move;})) continue;
        if (p.move && std::any_of(known.begin(),known.end(),
                [&](const auto& win){return win.move==p.move;})) continue;
        auto entry=std::find_if(work.repairs.begin(),work.repairs.end(),[&](const auto& log){
            const auto& src=log.source;
            return src.origin==task.origin && src.proof->remaining==p.remaining &&
                   src.proof->winner==p.winner &&
                   src.proof->move==p.move && ThreatGraph::same_plan(src.proof->strategy,p.strategy);
        });
        // Failure only rejects this hint. Never publish it as a position loss.
        if (entry!=work.repairs.end() && (entry->path.done ||
            (entry->path.gate && entry->path.gate->closed && !entry->path.gate->result))) continue;
        int remaining=nodes-stats.nodes;
        if (remaining<=0 || Clock::now()>=end) {
            versions.get(key).dirty[turn-1].push_back(std::move(task));
            continue;
        }
        ProofCheck check{search,board,p.winner,remaining,end};
        if (entry==work.repairs.end()) {
            work.repairs.push_back({task,{}});
            entry=std::prev(work.repairs.end());
        }
        check.budget=p.remaining;
        check.path=&entry->path;
        check.repair=&stats;
        for (int c : {0,1}) check.additions[c]=key[c]^task.origin[c];
        VcfPlan plan;
        if (p.move) {
            if (board[p.move->first][p.move->second]!=EMPTY) {
                entry->path.done=true;
                continue;
            }
            plan=check.attack(p.strategy,p.move,true);
        } else {
            plan=check.defend(p.strategy,true);
            if (plan) check.save(turn,{},plan,p.remaining);
        }
        stats.nodes+=remaining-std::max(0,check.left);
        if (plan) {
            ++stats.repaired;
            ThreatGraph::keep_proof(work.proofs,std::make_shared<const TacticalProof>(
                TacticalProof{p.winner,p.move,plan,p.remaining}));
            work.repairs.erase(entry);
        } else if (check.interrupted) {
            // A transposed child can close this root during another
            // branch. Publish only to this exact board, never the active one.
            auto& gate=entry->path.gate;
            if (gate && !gate->on_win) {
                gate->on_win=[&graph,key,turn,winner=p.winner,move=p.move,budget=p.remaining]
                    (const VcfPlan& result) {
                    auto proof=std::make_shared<const TacticalProof>(
                        TacticalProof{winner,move,result,budget});
                    ThreatGraph::keep_proof(graph.versions.get(key).proofs[turn-1],proof);
                    auto it=graph.discovery.entries.find({key,{},turn==BLACK});
                    if (it!=graph.discovery.entries.end())
                        ThreatGraph::keep_proof(it->second.proofs,proof);
                };
            }
            versions.get(key).dirty[turn-1].push_back(std::move(task));
        }
    }
    return stats;
}

// If the compound filter leaves no move, only a fully checked refutation
// of every immediate defense justifies the old no-defense terminal.
void recover_defenses(Search& search, Board& board, int player,
                      const std::string& reason, WeightedPoints& points) {
    if (!points.empty() || (reason != "opp-vcf" && reason != "opp-d33")) return;
    if (auto proof=tactical_proof(search,player)) {
        if (proof->move) points.emplace_back(*proof->move,100.0);
        return;
    }
    const int attacker=3-player;
    Bits moves;
    if (search.fork_bits(attacker).any()) {
        moves=ThreatGraph::replies_for(search,board,attacker).all();
        if (moves.none()) return;
        // A delaying counter is not necessarily a defense.
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4);
        ProofCheck check{search,board,attacker,64,std::min(deadline,search.vcf_deadline.value_or(deadline))};
        if (auto plan = check.defend({})) {
            check.save(player,{},plan,check.budget);
            return;
        }
    } else {
        moves=search.tactical_bits(attacker,Search::Tactical::D33) |
              search.four_bits(player);
        moves |= search.four_bits(attacker);
    }
    for (auto p : Search::bitmap_points(board,moves)) points.emplace_back(p,100.0);
}


static VctResult run_vct(Search& search, Board& board, int player, int node_limit,
                     int time_ms, std::optional<Point> forbidden, int active_threes, bool reuse, int minimum_level, const Bits* focus,
                     ThreatGraph::Frontier* resume = nullptr, Bits* completed = nullptr,
                     ThreatGraph::CheckPath* certification = nullptr) {
    using Clock = ThreatGraph::Threats::Clock;
    const auto start = Clock::now();
    VctResult result;
    ThreatGraph::Threats solver{search,board,player,node_limit,start+std::chrono::milliseconds(time_ms),
                     forbidden,result,std::clamp(minimum_level,2,4),search.position_bits()};
    struct RestoreDeadline {
        Search& search;
        std::optional<Clock::time_point> saved;
        ~RestoreDeadline() { search.vcf_deadline = saved; }
    } restore{search,search.vcf_deadline};
    if (!restore.saved || solver.deadline < *restore.saved) search.vcf_deadline = solver.deadline;
    solver.reuse = reuse;
    solver.focus = focus;
    solver.completed = completed;
    solver.baseline = solver.capacity();
    const int budget = std::clamp(active_threes,0,Search::cell_count);
    // 先覆盖根起手，再用同一份节点和时间预算补查派生变化，防止首个长分支吃掉全部预算。
    const int ban = forbidden && in_board(forbidden->first,forbidden->second)
        ? forbidden->first*SIZE+forbidden->second+1 : 0;
    const int order=static_cast<int>(search.proof_order);
    const Suffix task{search.position_bits(),Bits(((budget*3+(solver.level-2))*3+order)*
                      (Search::cell_count+1)+ban),player==BLACK};
    ThreatGraph::Frontier pending;
    auto& tasks = solver.four.graph().pending;
    if (resume) {
        pending = std::exchange(*resume,{});
        solver.pending = &pending;
    } else if (reuse && !focus) {
        if (tasks.find(task)) pending = std::exchange(tasks.get(task),{});
        solver.pending = &pending;
    }
    // A focused pass uses the extended graph immediately. Its root cursor
    // must not consume or overwrite the unrestricted search frontier.
    const int requested_level=solver.level;
    const bool schedule=reuse && requested_level<4 && search.proof_order!=Search::ProofOrder::DepthFirst;
    const int prefix=focus ? 8 : 256;
    using State=VcfState;
    ThreatGraph::Threats::Value value{State::Incomplete};
    constexpr int verification_slice=512;
    VcfPlan certified;
    auto certify=[&](const VcfPlan& plan) {
        for (const auto& [move,state] : result.starts) {
            if (state!=State::Win || move==forbidden) continue;
            const int allowance=std::clamp(node_limit-result.nodes,0,verification_slice);
            ProofCheck check{search,board,player,allowance,*search.vcf_deadline};
            check.budget=budget;
            check.path=certification;
            auto checked=check.attack(plan,move);
            result.nodes+=allowance-std::max(0,check.left);
            return checked;
        }
        return VcfPlan{};
    };
    auto depth_first=[&] {
        solver.level=requested_level;
        result.proof_incomplete=false;
        solver.extended = focus || solver.level==4 || pending.extended;
        solver.allow_setups=focus || pending.setups;
        if (!solver.allow_setups && solver.level==2) solver.level=3;
        result.initial_starts = pending.initial;
        result.starts = pending.starts;
        // Give short forcing wins a chance before a deeper sibling consumes
        // the whole node allowance. The widened pass and certificate still
        // use the requested path budget. A resumed setup never restarts here.
        const int forcing_budget=requested_level==2 && !solver.allow_setups
            ? std::min(budget,3) : budget;
        value = solver.attack(0,forcing_budget);
        if (!solver.extended && value.state!=VcfState::Incomplete && !result.proof_incomplete &&
            (result.attacks || result.cache_hits || !result.starts.empty() ||
             solver.forks(3-player).any() || solver.five(3-player).any()) && !solver.timed_out()) {
            result.initial_starts.swap(result.starts);
            pending.path.clear();
            pending.first_prefix = value.prefix;
            solver.extended = true;
            value = solver.attack(0,forcing_budget);
        }
        // Exhaust the forcing graph before widening. Separate cache keys and
        // cursors keep partial bounds from the narrower pass out of this pass.
        if (!solver.allow_setups && requested_level<4 && budget>0 &&
            (budget>1 || search.four_bits(player).any() || solver.five(3-player).any() ||
             search.promotions(player).p43.any()) &&
            value.state!=VcfState::Win && value.state!=VcfState::Incomplete &&
            !result.proof_incomplete && !solver.timed_out()) {
            if (!solver.extended) result.initial_starts=result.starts;
            result.starts.clear();
            pending.path.clear();
            pending.first_prefix=value.prefix;
            solver.extended=true;
            solver.allow_setups=true;
            solver.level=requested_level;
            value=solver.attack(0,budget);
        }
        // A provisional DFS line can omit remote counter-fours. If it
        // does not certify, spend the remaining budget on all replies.
        if (schedule && !focus && value.state==State::Win && value.plan &&
            !result.proof_incomplete && !solver.timed_out() && result.nodes<node_limit) {
            certified=certify(value.plan);
            if (!certified && node_limit-result.nodes>=verification_slice && !solver.timed_out()) {
                pending.retry_win=true;
                value={State::Incomplete};
                result.starts.clear();
                result.proof_incomplete=true;
            }
        }
        if (result.proof_incomplete || value.state==State::Incomplete) {
            pending.extended=solver.extended;
            pending.setups=solver.allow_setups;
            pending.initial=result.initial_starts;
            pending.starts=result.starts;
        }
    };
    bool resume_dfs=true;
    if (schedule) {
        if (!pending.retry_win && pending.prefix_nodes<prefix) {
            solver.limit=std::min(node_limit,prefix-pending.prefix_nodes);
            depth_first();
            pending.prefix_nodes+=result.nodes;
            resume_dfs=result.proof_incomplete || value.state==State::Incomplete;
        } else {
            result.starts=pending.starts;
            result.initial_starts=pending.initial;
            solver.extended=pending.extended;
            solver.allow_setups=pending.setups;
        }
        solver.limit=node_limit;
        // Narrow failure is not a refutation. Only a closed win replaces
        // the suspended four-state search. All passes share one deadline.
        // Negative slots resume the four-state DFS. Nonnegative slots
        // identify persistent numbered roots. Targets are cumulative.
        struct Stage { int slot, temperature, target; };
        const Stage stages[]={{0,3,256},{1,0,256},{-1,0,3584},
                              {1,0,24000},{0,3,12000},{-1,0,24000},{2,1,12000},
                              {3,5,12000},{1,0,150000},{2,1,64000},{2,1,200000},
                              {0,3,128000},{2,1,220000},{4,budget,150000}};
        for (auto [slot,temp,target] : stages) {
            if (!resume_dfs || result.nodes>=node_limit || solver.timed_out()) break;
            if (slot<0) {
                if (!focus && !pending.retry_win && pending.prefix_nodes<target) {
                    const int before=result.nodes;
                    solver.limit=std::min(node_limit,before+target-pending.prefix_nodes);
                    depth_first();
                    solver.limit=node_limit;
                    pending.prefix_nodes+=result.nodes-before;
                    resume_dfs=result.proof_incomplete || value.state==State::Incomplete;
                }
                continue;
            }
            if (temp>budget) continue;
            // Compare only open roots after the same initial allocations.
            // Keep the choice across slices. It changes order, never legality.
            if (slot==2 && target==200000 && pending.prefer_wide) continue;
            auto& pass=pending.passes[slot];
            if (pass.closed || pass.nodes>=target) continue;
            const int cap=std::min(node_limit-result.nodes,target-pass.nodes);
            VctResult stats;
            ThreatGraph::Threats proof{search,board,player,cap,solver.deadline,forbidden,
                stats,requested_level,solver.origin,true,true};
            proof.all_counters=true;
            proof.allow_setups=focus || slot==4;
            proof.focus=focus;
            if (pass.root) ++result.resume_hits;
            auto attempt=proof.numbered_search(temp,pass.root);
            pass.nodes+=stats.nodes;
            result.nodes+=stats.nodes;
            result.numbered_nodes+=stats.nodes;
            result.cache_hits+=stats.cache_hits;
            result.shared_replies+=stats.shared_replies;
            result.depth=std::max(result.depth,stats.depth);
            pass.closed=attempt.state!=State::Incomplete;
            if (slot==2 && target==64000 && pass.nodes>=target && pass.root &&
                pending.passes[0].root)
                pending.prefer_wide=pass.root->pn>pending.passes[0].root->pn;
            if (attempt.state==State::Win && attempt.plan) {
                result.starts=std::move(stats.starts);
                result.proof_incomplete=false;
                value=std::move(attempt);
                resume_dfs=false;
                break;
            }
        }
    }
    // No alternative closed. Do not retain a zero-work frontier forever.
    if (resume_dfs && pending.retry_win && result.nodes<node_limit && !solver.timed_out()) {
        pending={};
        resume_dfs=false;
        result.proof_incomplete=true;
        value={State::Incomplete};
    }
    if (resume_dfs && !pending.retry_win && (!schedule || (result.nodes<node_limit && !solver.timed_out())))
        depth_first();
    result.proof_incomplete |= solver.timed_out() || value.state==VcfState::Incomplete;
    if (result.proof_incomplete) {
        pending.extended = solver.extended;
        pending.setups = solver.allow_setups;
        pending.initial = result.initial_starts;
        pending.starts = result.starts;
        if (!value.prefix) value.prefix = pending.first_prefix;
        if (resume) *resume = std::move(pending);
        else if (reuse && !focus) tasks.get(task) = std::move(pending);
    }
    result.state = result.proof_incomplete ? VcfState::Incomplete : value.state;
    result.relief_prefix = value.prefix;
    result.strategy = value.plan;
    if (reuse && !certified && result.state==State::Win && result.strategy)
        certified=certify(result.strategy);
    // The verified branch includes replies added during certification.
    if (certified && result.state==State::Win) result.strategy=std::move(certified);
    result.elapsed_ms = std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    return result;
}

VctResult vct_search(Search& search, Board& board, int player, int node_limit,
                     int time_ms, std::optional<Point> forbidden, int active_threes, bool reuse, int minimum_level) {
    return run_vct(search,board,player,node_limit,time_ms,forbidden,active_threes,reuse,minimum_level,nullptr);
}

DiscoveryStats discover_tactical_proofs(Search& search, Board& board, int nodes, int ms) {
    using Clock = std::chrono::steady_clock;
    DiscoveryStats stats;
    const auto delta = search.threat_delta();
    if (delta.point<0 || nodes<=0 || ms<=0 ||
        check_win(board,delta.point/SIZE,delta.point%SIZE,delta.mover)) return stats;
    auto end=Clock::now()+std::chrono::milliseconds(ms);
    end=std::min(end,search.vcf_deadline.value_or(end));
    const auto& local=four_scope(delta.point);
    const auto position=search.position_bits();
    // A line for the mover is conditional on regaining the turn. It can
    // never settle the defender's position without checking their replies.
    for (int side : {3-delta.mover,delta.mover}) {
        if (position[side-1].count()<3) continue;
        const auto& must=search.tactical_bits(3-side,Search::Tactical::Five);
        if (must.count()>1 || search.tactical_bits(side,Search::Tactical::Five).any()) continue;
        const auto attacks=search.attack_set(side,true);
        Bits affected=local;
        if (side==delta.mover && delta.released) affected.set();
        if (search.threat_graph)
            affected |= search.threat_graph->reverse[side-1].parents[delta.point];
        // An existing start can connect to a changed continuation even
        // when its own grade did not change.
        for (auto [r,c] : Search::bitmap_points(board,attacks.immediate & local))
            affected |= four_scope(r*SIZE+c);
        const bool threatened=search.fork_bits(3-side).any();
        auto options=ThreatGraph::attacks_for(search,side,2,VCT_PATH_BUDGET,true,false,
                                              threatened,must,&board,nullptr,&attacks);
        Bits focus=options.moves & affected;
        // A new stone can change Q on a second axis, outside the local mask.
        if (side==delta.mover) focus |= attacks.upgrades.all() & options.moves;
        if (focus.none() && !search.threat_graph) continue;
        auto& g=ThreatGraph::for_search(search);
        const Suffix key{position,{},side==BLACK};
        if (focus.none() && !g.discovery.find(key)) continue;
        auto& work=g.discovery.get(key);
        // Keep shared references, not copies of proof trees. A version
        // can be evicted independently during other branches' repairs.
        g.restore(position,side,work);
        auto retain=[&] {
            if (auto v=g.versions.find(position)) {
                work.proofs=v->proofs[side-1];
                work.fours=v->fours[side-1];
            }
        };
        retain();
        if (auto lines=g.forced_lines.find(key))
            for (auto& f : *lines) ThreatGraph::keep_four(work.fours,f);
        Bits known;
        for (auto& proof : tactical_wins(search,side))
            known.set(proof.move->first*SIZE+proof.move->second);
        work.todo=(work.todo | focus) & ~(work.checked | known | work.active);
        // Never shrink a suspended root's move list: its cursor is an
        // ordinal into that exact list. New arrivals wait in todo.
        if (work.verify) work.todo.reset(work.move.first*SIZE+work.move.second);
        if (work.verify && known[work.move.first*SIZE+work.move.second]) work.clear_verification();
        focus=work.todo;
        if (focus.none() && work.active.none() && !work.verify) {
            ++stats.cached;
            continue;
        }
        // An open four or double four already has all the evidence needed.
        for (auto [r,c] : Search::bitmap_points(board,focus & search.fork_bits(side))) {
            if (stats.nodes>=nodes || Clock::now()>=end) { stats.incomplete=true; return stats; }
            const int i=r*SIZE+c;
            auto exits=search.fork_blocks(side,i);
            exits.reset(i);
            if (exits.count()<2) continue;
            g.link_four(position,side,i,exits);
            focus.reset(i);
            work.todo.reset(i);
            ++stats.nodes;
            ++stats.examined;
            ++stats.wins;
        }
        retain();
        if (focus.none() && work.active.none() && !work.verify) continue;
        const auto left=end-Clock::now();
        if (stats.nodes>=nodes || left<=Clock::duration::zero()) { stats.incomplete=true; break; }
        const int cap=side==delta.mover ? nodes-stats.nodes :
            std::min(nodes-stats.nodes,(nodes+1)/2);
        const int slice=int(std::chrono::ceil<std::chrono::milliseconds>(
                side==delta.mover ? left : left/2).count());
        if (work.verify && (!work.yield_verify || (work.todo.none() && work.active.none()))) {
            // Resume the very first certificate check, including finished
            // AND children. The path belongs only to this move and strategy.
            ProofCheck check{search,board,side,cap,
                std::min(end,Clock::now()+std::chrono::milliseconds(slice))};
            ++stats.verifications;
            work.yield_verify=true;
            check.path=&work.verification;
            auto proof=check.attack(work.verify,work.move);
            stats.nodes+=cap-std::max(0,check.left);
            if (proof) {
                ++stats.wins;
                work.clear_verification();
                retain();
            } else if (check.interrupted) {
                stats.incomplete=true;
            } else {
                // A failed hint is not a negative result for ordinary VCT.
                work.checked.set(work.move.first*SIZE+work.move.second);
                work.clear_verification();
            }
            stats.remaining+=int(work.todo.count())+int(bool(work.verify))+int((work.active & ~work.checked).count());
            continue;
        }
        work.yield_verify=false;
        if (work.active.none()) work.active=std::exchange(work.todo,{});
        ThreatGraph::CheckPath certification;
        auto result=run_vct(search,board,side,cap,slice,{},VCT_PATH_BUDGET,true,2,&work.active,
                            &work.cursor,&work.checked,work.verify ? nullptr : &certification);
        stats.nodes+=result.nodes;
        stats.resumed+=result.resume_hits;
        stats.shared_replies+=result.shared_replies;
        stats.incomplete |= result.proof_incomplete;
        bool won=false;
        for (const auto& [move,state] : result.starts) {
            const int index=move.first*SIZE+move.second;
            if (work.checked[index]) continue;
            ++stats.examined;
            if (state==VcfState::Win) {
                won=true;
                const auto wins=tactical_wins(search,side);
                if (std::none_of(wins.begin(),wins.end(),[&](const auto& p){return p.move==move;})) {
                    stats.incomplete=true;
                    if (result.strategy && !work.verify) {
                        work.verification=std::move(certification);
                        work.verify=result.strategy;
                        work.move=move;
                    }
                    continue;
                }
                ++stats.wins;
            } else if (state!=VcfState::Incomplete) {
                if (state==VcfState::Relief) ++stats.reliefs;
                work.checked.set(index);
            }
        }
        if (!result.proof_incomplete || won) {
            // An exhausted pass also covers legal filters that skipped
            // an edge without producing an entry in result.starts.
            if (!won) work.checked |= work.active;
            else {
                work.todo |= work.active & ~work.checked;
                for (auto& proof : tactical_wins(search,side))
                    work.todo.reset(proof.move->first*SIZE+proof.move->second);
                if (work.verify) work.todo.reset(work.move.first*SIZE+work.move.second);
            }
            work.active.reset();
            work.cursor={};
        }
        retain();
        stats.remaining+=int((work.todo | (work.active & ~work.checked)).count())+int(bool(work.verify));
    }
    return stats;
}

bool is_four_grade(const int subclass) noexcept {
    return is_four_grade_impl(subclass);
}

bool d34_is_defensible(Search& search, Board& board, int r, int c, int player) {
    const auto& my_state = state_of(search, player);
    if (my_state[r][c] != 3) {
        return false;
    }
    BoardCellGuard attack_guard(board, r, c, player);
    const std::vector<Point> five_pts = five_points(board, r, c, player);
    if (five_pts.size() != 1) {
        return false;
    }
    const int xr = five_pts[0].first;
    const int xc = five_pts[0].second;
    const int defender = 3 - player;
    const int grade = evaluate_point(search, board, xr, xc, defender);
    if (grade == 0) {
        return true;
    }
    if (!is_four_grade_impl(grade)) {
        return false;
    }
    BoardCellGuard block_guard(board, xr, xc, defender);
    const std::vector<Point> counter_points = five_points(board, xr, xc, defender);
    if (counter_points.size() != 1) {
        return counter_points.size() > 1;
    }
    const int rr = counter_points[0].first;
    const int cc = counter_points[0].second;
    const int counter_grade = evaluate_point(search, board, rr, cc, player);
    return counter_grade != 0 && counter_grade != 1 && counter_grade != 2;
}

std::optional<Point> vcf_proof(Search& search, Board& board, int player) {
    const auto immediate = search.tactical_points(board, player, Search::Tactical::Five);
    if (!immediate.empty()) return immediate.front();
    return ThreatGraph::Fours{search, board, player}.query().win;
}

std::optional<Point> collect_four_chains(Search& search, Board& board, int player,
                                         FourChains& chains) {
    return ThreatGraph::Fours{search, board, player}.query(&chains).win;
}

std::optional<Point> forcing_fallback(Search& search, Board& board, int player,
                                      std::optional<Point> forbidden, const FourChains& chains) {
    // 不得用一般冲四代替堵五或直接成五。
    if (search.tactical_bits(player, Search::Tactical::Five).any() ||
        search.tactical_bits(3 - player, Search::Tactical::Five).any()) return {};
    if (!chains.complete) return {};
    std::optional<Point> best;
    int longest = 0;
    for (const auto& [point, length] : chains.lengths) {
        if (point != forbidden && length > longest) {
            longest = length;
            best = point;
        }
    }
    return best;
}

WeightedPoints defense_candidates(Search& search, Board& board, int r, int c,
                                  bool is_kill, int player,
                                  std::map<Point, int>* priorities) {
    const double center_w = is_kill ? 100.0 : 60.0;
    const double end_w = is_kill ? 80.0 : 60.0;
    OrderedScores pts;
    pts.set(Point{r, c}, center_w);
    std::map<Point, int> priority;
    priority[Point{r, c}] = 2;

    {
        BoardCellGuard threat_guard(board, r, c, player);
        const auto recs = search.pattern().analyze_point(board, r, c, player);
        for (const auto& rec : recs) {
            if (!parent_is(rec, "LIVE4") && !parent_is(rec, "SLEEP4")
                && !parent_is(rec, "LIVE3")) {
                continue;
            }
            const Point dir = record_dir(rec);
            const int dr = dir.first;
            const int dc = dir.second;
            const auto& left = rec.l_edge;
            const auto& right = rec.r_edge;
            // ① 端点提取：每条线取两端空位；d=1 近端同样是有效防守点。
            {
                const int d = edge_pos(left);
                const int t = edge_type(left);
                const int sign = -1;
                if (t == 1 || t == 3 || t == 4 || t == 5) {
                    const int pr = r + sign * d * dr;
                    const int pc = c + sign * d * dc;
                    if (in_board(pr, pc) && board[pr][pc] == EMPTY) {
                        pts.set(Point{pr, pc}, end_w);
                        priority.try_emplace(Point{pr, pc}, 2);
                    }
                }
            }
            {
                const int d = edge_pos(right);
                const int t = edge_type(right);
                const int sign = 1;
                if (t == 1 || t == 3 || t == 4 || t == 5) {
                    const int pr = r + sign * d * dr;
                    const int pc = c + sign * d * dc;
                    if (in_board(pr, pc) && board[pr][pc] == EMPTY) {
                        pts.set(Point{pr, pc}, end_w);
                        priority.try_emplace(Point{pr, pc}, 2);
                    }
                }
            }
            if (parent_is(rec, "LIVE3") && record_gap(rec) == 0) {
                // 半活端只能留作活四的成五点。封住另一侧第二空也能阻止成活四。
                const int ld = edge_pos(left);
                const int lt = edge_type(left);
                const int rd = edge_pos(right);
                const int rt = edge_type(right);
                struct SideCase {
                    int d;
                    int t;
                    int other;
                    int sign;
                };
                const std::array<SideCase, 2> cases = {{
                    {ld, lt, rt, -1},
                    {rd, rt, lt, 1},
                }};
                for (const SideCase& item : cases) {
                    if (item.other == 3 && (item.t == 1 || item.t == 5)) {
                        const int pr = r + item.sign * (item.d + 1) * dr;
                        const int pc = c + item.sign * (item.d + 1) * dc;
                        if (in_board(pr, pc) && board[pr][pc] == EMPTY) {
                            pts.set(Point{pr, pc}, end_w);
                            priority.try_emplace(Point{pr, pc}, 2);
                        }
                    }
                }
            }
            // ② gap 提取：两个 player 子之间的空位（xx_xx 中间格）。
            const int gl = record_gap(rec);
            if (gl != 0) {
                for (const int sign : {-1, 1}) {
                    const int pr = r + sign * gl * dr;
                    const int pc = c + sign * gl * dc;
                    if (!in_board(pr, pc) || board[pr][pc] != EMPTY) {
                        continue;
                    }
                    const int lr = r + sign * (gl - 1) * dr;
                    const int lc = c + sign * (gl - 1) * dc;
                    const int rr2 = r + sign * (gl + 1) * dr;
                    const int rc2 = c + sign * (gl + 1) * dc;
                    if (in_board(lr, lc) && board[lr][lc] == player
                        && in_board(rr2, rc2) && board[rr2][rc2] == player) {
                        pts.set(Point{pr, pc}, end_w);
                        auto it = priority.find(Point{pr, pc});
                        priority[Point{pr, pc}] =
                            it == priority.end() ? 1 : std::min(it->second, 1);
                    }
                }
            }
        }
    }

    // 只约束实际必杀来源；单活三等几何查询保留原候选含义。
    const int source_grade = is_kill ? evaluate_point(search, board, r, c, player) : 17;
    if (source_grade == 2 || source_grade == 3 || source_grade == 4) {
        priority[Point{r, c}] = 0;
    }
    if (source_grade != 1 && source_grade != 2 && source_grade != 3
        && source_grade != 4) {
        return ordered_defenses(pts, priority, priorities);
    }
    const bool was_defensible =
        source_grade == 3 && d34_is_defensible(search, board, r, c, player);
    const int defender = 3 - player;
    OrderedScores valid;
    valid.set(Point{r, c}, center_w);
    for (const Point& point : pts.order) {
        if (point == Point{r, c}) {
            continue;
        }
        const int pr = point.first;
        const int pc = point.second;
        bool weakened = false;
        {
            BoardCellGuard block_guard(board, pr, pc, defender);
            const int after_grade = evaluate_point(search, board, r, c, player);
            weakened = after_grade > source_grade;
            if (!weakened && source_grade == after_grade && source_grade == 3
                && !was_defensible) {
                weakened = d34_is_defensible(search, board, r, c, player);
            }
        }
        // 防点可以是本方低档点；原杀型完全未变时至少要有冲四反击。
        if (weakened
            || is_four_grade_impl(evaluate_point(search, board, pr, pc, defender))) {
            valid.set(point, pts.values.at(point));
        }
    }
    return ordered_defenses(valid, priority, priorities);
}

std::pair<std::string, WeightedPoints> tactical_candidates(
    Search& search, Board& board, int player, bool root, VcfPlan* plan, FourChains* chains) {
    if (chains) *chains = {};
    if (plan) plan->reset();
    const char mine = player == BLACK ? 'b' : 'w';
    const char other = player == BLACK ? 'w' : 'b';
    struct Stage {
        bool is_mine;
        char prefix;
        const char* kind;
    };
    const std::array<Stage, 6> stages = {{
        {true, mine, "five"},
        {false, other, "five"},
        {true, mine, "vcf"},
        {false, other, "vcf"},
        {true, mine, "d33"},
        {false, other, "d33"},
    }};

    for (const Stage& stage : stages) {
        std::string key;
        key.push_back(stage.prefix);
        key.push_back('_');
        key += stage.kind;
        std::vector<Point> points = get_tactical_points(search, board, key);
        if (std::string_view(stage.kind) == "vcf") {
            const int attacker = stage.is_mine ? player : 3 - player;
            std::vector<Point> filtered;
            filtered.reserve(points.size());
            for (const Point& point : points) {
                if (!d34_is_defensible(search, board, point.first, point.second,
                                       attacker)) {
                    filtered.push_back(point);
                }
            }
            points = std::move(filtered);
        }
        if (points.empty()) {
            continue;
        }
        const std::string reason =
            std::string(stage.is_mine ? "my-" : "opp-") + stage.kind;
        if (stage.is_mine || std::string_view(stage.kind) == "five") {
            WeightedPoints out;
            out.reserve(points.size());
            for (const Point& point : points) {
                out.emplace_back(point, 100.0);
            }
            return {reason, out};
        }
        OrderedScores defense;
        std::map<Point, int> priority;
        std::set<Point> common;
        std::vector<Bits> blocks;
        bool have_common = false;
        for (const Point& source : points) {
            const WeightedPoints local = defense_candidates(
                search, board, source.first, source.second,
                true, 3 - player, &priority);
            std::set<Point> local_points;
            for (const auto& [point, weight] : local) {
                local_points.insert(point);
                defense.set_max(point, weight);
            }
            Bits legal;
            for (auto [r,c] : local_points) legal.set(r*SIZE+c);
            blocks.push_back(legal);
            if (!have_common) {
                common = std::move(local_points);
                have_common = true;
            } else {
                std::set<Point> intersection;
                for (const Point& point : common) {
                    if (local_points.count(point) != 0) {
                        intersection.insert(point);
                    }
                }
                common = std::move(intersection);
            }
        }
        VcfPlan lines;
        if ((root || plan) && search.four_bits(player).any()) {
            FourChains local;
            auto& starts = chains ? *chains : local;
            auto solver = ThreatGraph::Fours{search, board, player, true, std::move(blocks)};
            const auto result = solver.query(&starts);
            lines = result.relief;
            if (plan) *plan = lines;
            if (result.win) return {"my-vcf-proof", WeightedPoints{{*result.win, 100.0}}};
        }
        std::vector<Point> selected;
        for (const auto& point : defense.order) {
            if (common.count(point) || (lines && lines->moves.count(point)))
                selected.push_back(point);
        }
        if (lines) {
            for (const auto& [point, continuation] : lines->moves) {
                if (defense.values.count(point)) continue;
                selected.push_back(point);
                defense.set_max(point, 100.0);
            }
        }
        std::stable_sort(selected.begin(), selected.end(),
                         [&](const Point& a, const Point& b) {
                             return priority_of(priority, a)
                                 < priority_of(priority, b);
                         });
        WeightedPoints out;
        out.reserve(selected.size());
        for (const Point& point : selected) {
            out.emplace_back(point, defense.values.at(point));
        }
        return {reason, out};
    }
    return {"", {}};
}

std::optional<Point> defense_fallback(const Search& search, const Board& board,
                                      int player, const std::string& reason) {
    const auto& other = state_of(search, 3 - player);
    const bool vcf_reason = reason == "opp-vcf";
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] != EMPTY) {
                continue;
            }
            const int grade = other[r][c];
            if ((vcf_reason && (grade == 1 || grade == 2 || grade == 3))
                || (!vcf_reason && grade == 4)) {
                return Point{r, c};
            }
        }
    }
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] == EMPTY) {
                return Point{r, c};
            }
        }
    }
    return std::nullopt;
}

} // namespace gomoku
