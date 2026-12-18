#include "tree/tree.hpp"

#include "pattern/pattern.hpp"
#include "state/state.hpp"

#include <cassert>
#include <chrono>
#include <cmath>
#include <memory>
#include <optional>
#include <vector>

using namespace gomoku;

namespace {

std::unique_ptr<Search> make_search(PatternAnalyzer& pattern) {
    return std::make_unique<Search>(pattern);
}

bool near(double a, double b, double eps = 1e-9) {
    return std::abs(a - b) <= eps;
}

Board empty_board() {
    Board board{};
    return board;
}

void test_assist_frontier_is_private(PatternAnalyzer& pattern) {
    auto state = make_search(pattern);
    Board board{};
    board[7][7] = BLACK;
    state->rebuild_all(board);
    DeepSearch live(*state);
    auto root = live.new_tree_node(DeepSearch::position_key(board));
    live.tree_root = root;
    root->main_player = BLACK;
    root->mover = BLACK;
    root->edges = std::vector<Edge>{{7,8,WHITE,100,0,1}};
    const MoveKey key{7,8,WHITE};
    Board after = board;
    after[7][8] = WHITE;
    auto leaf = live.new_tree_node(DeepSearch::position_key(after));
    root->children.emplace(key, leaf);
    leaf->mover = WHITE;
    leaf->main_player = BLACK;
    leaf->frontier.emplace();
    leaf->frontier->player = BLACK;
    leaf->frontier->before_move = true;
    leaf->frontier->path_weight = 1;
    leaf->frontier->temperature = -1;
    leaf->frontier->score = 98765;
    leaf->move_result = MoveResult{98765,0,0,0,1,true};
    const auto old_edges = *root->edges;
    const auto old_result = leaf->move_result;
    const Board original = board;
    for (double weight : {1.0,0.01}) {
        leaf->frontier->path_weight = weight;
        auto shadow_state = std::make_unique<Search>(*state);
        DeepSearch hint(*shadow_state);
        hint.borrow_for_assist(live,board);
        assert(!hint.inherited_win(board,WHITE));
        const auto rows = hint.rank_candidates(board,{{{7,8},100}},WHITE,false);
        assert(rows.size()==1 && std::abs(rows[0].score)<98765);
        assert(hint.cache_stats.frontier_resumes==1);
        assert(hint.tree_root!=root && hint.tree_root->pos!=root->pos);
        const auto branch = hint.tree_root->children.at(key);
        assert(branch!=leaf && branch->pos!=leaf->pos && branch->main_player==WHITE);
        assert(live.tree_root==root && *root->edges==old_edges && root->children.at(key)==leaf);
        assert(leaf->move_result==old_result && leaf->main_player==BLACK && !leaf->edges);
        assert(leaf->frontier->score==98765 && leaf->frontier->temperature==-1);
        assert(leaf->frontier->path_weight==weight && leaf->frontier->before_move);
        assert(leaf->pos->values.empty() && root->pos->tactical.empty() && board==original);
    }
}

void test_proof_cutoffs(PatternAnalyzer& pattern) {
    for (int side : {BLACK,WHITE}) {
        const int other=3-side;
        auto s=make_search(pattern);
        DeepSearch deep(*s);
        Board board{};
        for (int i : {173,145,128,126,114}) board[i/SIZE][i%SIZE]=side;
        for (int i : {157,143,141,115,112}) board[i/SIZE][i%SIZE]=other;
        s->rebuild_all(board);
        const auto before=board;
        const auto key=s->position_bits();
        const Point j9{8,9};
        // Each reply to J9 gives the turn back to a certified winner.
        // Seed the three actual reply boards, not a certificate for J9.
        {
            auto g=s->simulate(board,8,9,side);
            for (int i : {125,127,130}) {
                auto reply=s->simulate(board,i/SIZE,i%SIZE,other);
                vct_search(*s,board,side,4096,1000);
                auto proof=tactical_proof(*s,side);
                assert(proof && proof->winner==side && proof->move);
                auto stale=deep.new_tree_node(DeepSearch::position_key(board));
                stale->mover=other;
                stale->move_result=MoveResult{0,0,0,0,1,true};
                stale->continued_epoch=deep.tree_epoch;
                stale->edges=std::vector<Edge>{{0,0,side,100,0,1}};
                stale->pending_edges=*stale->edges;
                std::vector<BranchStep> path{{8,9,side,100},{i/SIZE,i%SIZE,other,100}};
                std::vector<StepContext> contexts;
                auto result=deep.continue_cached_move(board,stale,side,path,contexts,0,1);
                assert(result && result->complete && result->state==DeepSearch::STATE_LOSE);
                assert(result->score==DeepSearch::WIN_SCORE && stale->pending_edges.empty());
                assert(!stale->edges && !stale->frontier);
                auto root=deep.rank_candidates(board,{{*proof->move,100}},side);
                assert(root.size()==1 && root.front().state==DeepSearch::STATE_WIN);
                assert(!deep.cache_stats.discovery_nodes && deep.cache_stats.proof_cutoffs==1);
            }
        }
        assert(!tactical_proof(*s,side));
        auto rows=deep.rank_candidates(board,{{j9,100}},side);
        assert(rows.size()==1 && rows.front().state==DeepSearch::STATE_WIN);
        const auto attack=deep.tree_root->children.at({8,9,side});
        assert(attack->move_result && attack->move_result->complete);
        assert(attack->children.size()==3);
        for (auto& [edge,reply] : attack->children) {
            assert(reply->move_result && reply->move_result->complete);
            assert(reply->move_result->state==DeepSearch::STATE_LOSE);
            assert(reply->terminal==side && !reply->edges);
        }
        assert(board==before && s->position_bits()==key);
    }
}

void test_five_states() {
    using D = DeepSearch;
    assert(D::merge_child_states({}) == D::STATE_NONE);
    for (const auto& states : std::vector<std::vector<int>>{{1, 1}, {1, 0}, {1, 2},
                                                            {1, -2}, {1, -1}}) {
        assert(D::merge_child_states(states) == D::STATE_LOSE);
    }
    assert(D::merge_child_states({-1, -1}) == D::STATE_WIN);
    assert(D::merge_child_states({-1, -1, -1}) == D::STATE_WIN);
    assert(D::merge_child_states({-1, -2}) == D::STATE_EXISTS_WIN);
    assert(D::merge_child_states({-2, -2, -1}) == D::STATE_EXISTS_WIN);
    assert(D::merge_child_states({-2, -2}) == D::STATE_NONE);
    assert(D::merge_child_states({-2, 0}) == D::STATE_NONE);
    assert(D::merge_child_states({2, 2}) == D::STATE_NONE);
    assert(D::merge_child_states({0, 0}, {-1, 0}) == D::STATE_EXISTS_LOSE);
    assert(D::merge_child_states({-1, 0}, {-1, 1}) == D::STATE_EXISTS_LOSE);
    assert(D::merge_child_states({-1, -1}, {-1, 1}) == D::STATE_WIN);
    assert(D::merge_child_states({1, 0}, {-1}) == D::STATE_LOSE);
    assert(D::merge_child_states({0}, {-2, 2}) == D::STATE_NONE);

    assert(D::flip_state(1) == -1);
    assert(D::flip_state(-1) == 1);
    assert(D::flip_state(2) == 0);
    assert(D::flip_state(-2) == 0);

    assert(D::state_forced(1) == 1);
    assert(D::state_forced(-1) == -1);
    assert(D::state_forced(2) == 0);
    assert(D::state_forced(-2) == 0);
    assert(D::state_child_state(2) == "exists_win");
    assert(D::state_child_state(-2) == "exists_lose");
    assert(D::state_child_state(0) == "none");
    assert(D::state_name(1) == "必胜");
    assert(D::state_name(2) == "存在必胜");
    assert(D::state_name(0) == "无");
    assert(D::state_name(-2) == "存在必败");
    assert(D::state_name(-1) == "必败");

    assert(D::pick_key_state(1, 0.0) > D::pick_key_state(2, 999.0));
    assert(D::pick_key_state(2, 0.0) > D::pick_key_state(0, 999.0));
    assert(D::pick_key_state(0, 0.0) > D::pick_key_state(-2, 999.0));
    assert(D::pick_key_state(-2, 0.0) > D::pick_key_state(-1, 999.0));

    assert(D::merge_fatal_states({}) == 0);
    assert(D::merge_fatal_states({1, -1}) == 1);
    assert(D::merge_fatal_states({-1, -1}) == -1);
    assert(D::merge_fatal_states({-2, 0}) == 0);
    assert(D::fatal_ratio(1, 1, 4) == 0.0);
    assert(D::fatal_ratio(2, 1, 4) == 0.25);
    assert(D::weighted_average({{1.0, 10.0}, {3.0, 2.0}}) == 4.0);
    assert(D::weighted_average({}) == 0.0);
}

void test_candidate_result_and_sort() {
    using D = DeepSearch;
    Ranked win = D::candidate_result(3, 4, 12.5, D::STATE_WIN, 0.25);
    assert(win.r == 3 && win.c == 4);
    assert(win.score == 1000.0);
    assert(win.state == 1 && win.state_name == "必胜" && win.child_state == "none");
    assert(win.forced == 1 && win.fatal_ratio == 0.25 && win.score_complete);

    Ranked soft = D::candidate_result(5, 6, 7.0, D::STATE_EXISTS_WIN);
    assert(soft.score == 7.0 && soft.forced == 0
           && soft.child_state == "exists_win" && soft.state_name == "存在必胜");

    Ranked lose = D::candidate_result(1, 2, 999.0, D::STATE_LOSE);
    assert(lose.score == -1000.0 && lose.forced == -1);

    std::vector<Ranked> rows{
        D::candidate_result(0, 0, 999.0, D::STATE_NONE),
        D::candidate_result(0, 1, 5.0, D::STATE_WIN),
        D::candidate_result(0, 2, 10.0, D::STATE_EXISTS_LOSE),
        D::candidate_result(0, 3, 20.0, D::STATE_EXISTS_WIN),
        D::candidate_result(0, 4, 1.0, D::STATE_LOSE),
    };
    rows = D::sort_ranked(rows);
    assert(rows[0].state == D::STATE_WIN);
    assert(rows[1].state == D::STATE_EXISTS_WIN);
    assert(rows[2].state == D::STATE_NONE);
    assert(rows[3].state == D::STATE_EXISTS_LOSE);
    assert(rows[4].state == D::STATE_LOSE);
}

void test_temperature_and_pruning(Search& search) {
    using D = DeepSearch;
    DeepSearch deep(search);
    assert(near(D::dt(0.0), 3.0 + 200.0));
    assert(near(D::dt(150.0), 3.0 + 100.0));
    assert(near(D::dt(-5.0), 3.0 + 200.0));

    // 战术前 8 手免费，之后 2/4/8 梯度；正温普通步按 dt；非正温战术不扣温。
    assert(near(deep.path_temperature_cost(100.0, true, 0, 1.0), 0.0));
    assert(near(deep.path_temperature_cost(100.0, true, 7, 1.0), 0.0));
    assert(near(deep.path_temperature_cost(100.0, true, 8, 1.0), 2.0));
    assert(near(deep.path_temperature_cost(100.0, true, 16, 1.0), 4.0));
    assert(near(deep.path_temperature_cost(100.0, true, 24, 1.0), 8.0));
    assert(near(deep.path_temperature_cost(100.0, true, 30, -1.0), 0.0));
    assert(near(deep.path_temperature_cost(100.0, false, 0, 1.0), D::dt(100.0)));

    assert(deep.minimum_depth_pending(2));
    assert(!deep.minimum_depth_pending(3));
    assert(!deep.minimum_depth_pending(std::nullopt));

    assert(near(D::step_quality(50.0, {100.0, 50.0}), 0.5));
    assert(near(D::step_quality(10.0, {}), 1.0));
    std::vector<WeightedBranch> branches{
        {1.0, 1, 1, 100.0}, {0.005, 2, 2, 50.0}, {0.5, 3, 3, 25.0}};
    auto kept = deep.prune_branches(branches);
    assert(kept.size() == 2);
    assert(kept[0].r == 1 && kept[1].r == 3);
    auto kept_weak = deep.prune_branches(
        {{0.01, 1, 1, 100.0}, {0.005, 2, 2, 50.0}});
    assert(kept_weak.size() == 1 && kept_weak[0].r == 1);

    // 续温参数：软状态同公式，硬状态/终局/低权重/延伸上限拦截。
    Frontier frontier{};
    frontier.temperature = -15.0;
    frontier.path_weight = 0.8;
    frontier.state = 0;
    auto [normal, blocked] = deep.continuation_temperature(frontier, 4);
    assert(!blocked && near(normal, 27.0));
    frontier.state = 2;
    auto [soft_win, soft_blocked] = deep.continuation_temperature(frontier, 4);
    assert(!soft_blocked && near(soft_win, 27.0));
    frontier.state = -2;
    auto [soft_lose, soft_lose_blocked] = deep.continuation_temperature(frontier, 4);
    assert(!soft_lose_blocked && near(soft_lose, 27.0));
    frontier.state = 1;
    auto [hard, hard_blocked] = deep.continuation_temperature(frontier, 4);
    assert(hard_blocked && hard == 0.0);
    frontier.state = 0;
    frontier.path_weight = D::CONTINUE_W_MIN / 2.0;
    auto [low, low_blocked] = deep.continuation_temperature(frontier, 4);
    assert(low_blocked && low == 0.0);
    for (const auto& [distance, expected] :
         std::vector<std::pair<int, double>>{{0, 64.0}, {4, 28.0}, {8, 8.0},
                                             {12, -4.0}, {16, -8.0}}) {
        Frontier f{};
        f.temperature = -12.0;
        f.path_weight = 1.0;
        auto [value, b] = deep.continuation_temperature(f, distance);
        assert(!b && near(value, expected));
    }
}

void test_position_key_and_frontier_resume(Search& search) {
    using D = DeepSearch;
    Board board = empty_board();
    board[0][0] = BLACK;
    board[7][7] = WHITE;
    board[14][14] = BLACK;
    const PosKey key = D::position_key(board);
    assert((key.black[0] & 1ULL) != 0);
    assert((key.white[112 / 64] & (1ULL << (112 % 64))) != 0);
    assert((key.black[224 / 64] & (1ULL << (224 % 64))) != 0);
    const PosKey same = D::position_key(board);
    assert(key == same);
    board[7][7] = EMPTY;
    assert(!(key == D::position_key(board)));

    DeepSearch deep(search);
    auto node = deep.new_tree_node(key);
    assert(node->board == key);
    assert(node->result_epoch == -1 && node->batch_epoch == -1);
    for (int side : {BLACK, WHITE}) {
        for (bool phase : {false, true}) {
            auto n = deep.new_tree_node(key);
            deep.tree_epoch = 0;
            deep.remember_frontier(n, side, -61.22, 1.0, phase);
            assert(near(deep.resume_temperature(n, side, -7.0, 0, phase), -7.0));
            deep.tree_epoch = 1;
            assert(near(deep.resume_temperature(n, side, -7.0, 0, !phase), -7.0));
            assert(near(deep.resume_temperature(n, 3 - side, -7.0, 0, phase), -7.0));
            assert(near(deep.resume_temperature(n, side, -7.0, 0, phase), 64.0));
            assert(near(deep.resume_temperature(n, side, 999.0, 0, phase), 64.0));
        }
    }
    // 第一次续温后同 epoch 同相位不重复领取。
    DeepSearch deep2(search);
    auto n2 = deep2.new_tree_node(key);
    deep2.tree_epoch = 0;
    deep2.remember_frontier(n2, BLACK, -15.0, 1.0, false, 4);
    deep2.tree_epoch = 1;
    assert(near(deep2.resume_temperature(n2, BLACK, -7.0, 4, false), 27.0));
    assert(near(deep2.resume_temperature(n2, BLACK, -7.0, 4, false), 27.0));
    assert(deep2.cache_stats.frontier_resumes == 1);
    assert(n2->frontier.has_value());
    assert(n2->frontier->depth == 4 && near(n2->frontier->temperature, 27.0));
}

void test_keys_and_signature(Search& search) {
    using D = DeepSearch;
    DeepSearch deep(search);
    const auto k1 = deep.result_key(BLACK, BLACK, 1.0, 1.0, 0, {0, 0, 0}, 1);
    const auto k2 = deep.result_key(BLACK, BLACK, 1.0, 1.0, 0, {0, 0, 0}, 2);
    const auto k3 = deep.result_key(BLACK, BLACK, 1.0, 1.0, 0, {0, 0, 0}, 3);
    const auto k4 = deep.result_key(BLACK, BLACK, 1.0, 1.0, 0, {0, 0, 0}, 8);
    const auto k5 = deep.result_key(BLACK, BLACK, 1.0, 1.0, 0, {8, 4, 0}, 3);
    const auto k6 = deep.result_key(BLACK, BLACK, 1.0, 1.0, 0, {8, 0, 4}, 3);
    assert(!(k1 == k2));
    assert(k3 == k4);
    assert(!(k3 == k5));
    assert(!(k5 == k6));

    Board board = empty_board();
    const PosKey key = D::position_key(board);

    deep.tree_root = deep.new_tree_node(key);
    deep.tree_root->children[MoveKey{1, 1, BLACK}] = deep.new_tree_node(key);
    const std::string sig_before = deep.reuse_signature();
    const double old_t0 = D::T0;
    D::T0 = old_t0 + 10.0;
    assert(deep.reuse_signature() != sig_before);
    D::T0 = old_t0;
    assert(deep.reuse_signature() == sig_before);

    // 冷结果拷贝必须共享纯局面缓存、独立路径字段与子树。
    auto source = deep.new_tree_node(key);
    source->frontier = Frontier{};
    source->frontier->temperature = -12.0;
    source->frontier->path_weight = 0.5;
    auto child = deep.new_tree_node(key);
    child->mover = WHITE;
    child->move_result = MoveResult{100.0, 0, 0, 0, 1, true};
    source->children[MoveKey{1, 2, WHITE}] = child;
    auto target = deep.new_tree_node(key);
    deep.copy_cold_subtree(target, source);
    assert(target.get() != source.get());
    assert(target->pos == source->pos);
    assert(target->children.size() == 1);
    assert(target->children.begin()->second.get() != child.get());
    assert(target->move_result == source->move_result);
    assert(target->frontier.has_value() && near(target->frontier->temperature, -12.0));
    target->frontier->temperature = 3.0;
    assert(near(source->frontier->temperature, -12.0));
    target->children.begin()->second->move_result->score = 7.0;
    assert(source->children.begin()->second->move_result->score == 100.0);
}

void test_root_contribution(Search& search) {
    using D = DeepSearch;
    DeepSearch deep(search);
    auto make_leaf = [&](double score, bool complete = true) {
        auto node = deep.new_tree_node(PosKey{});
        node->edges = std::vector<Edge>{};
        node->move_result = MoveResult{score, 0, 0, 0, 1, complete};
        node->contribution_unit = score;
        node->contribution_complete = complete;
        node->contribution_leaves = 1;
        return node;
    };
    auto root = deep.new_tree_node(PosKey{});
    root->edges = std::vector<Edge>{
        Edge{0, 0, BLACK, 100.0, 0.0, 1.0},
        Edge{0, 1, BLACK, 60.0, 0.0, 1.0},
        Edge{0, 2, BLACK, 40.0, 0.0, 1.0},
    };
    root->children[MoveKey{0, 0, BLACK}] = make_leaf(100.0);
    root->children[MoveKey{0, 1, BLACK}] = make_leaf(-100.0);
    root->children[MoveKey{0, 2, BLACK}] = make_leaf(0.0);
    for (const auto& entry : root->children) deep.refresh_node_contribution(entry.second);
    deep.refresh_node_contribution(root);
    assert(root->contribution_complete);
    auto [value, complete, leaves] = deep.subtree_contribution(root, 40.0);
    assert(root->contribution_unit.has_value() && near(*root->contribution_unit, 20.0));
    assert(complete && leaves == 3 && value.has_value() && near(*value, 8.0));
    deep.tree_root = root;
    std::vector<Ranked> ranked{
        D::candidate_result(0, 0, 7.0, 0),
        D::candidate_result(0, 1, -3.0, -1),
        D::candidate_result(0, 2, 1.0, 0),
    };
    deep.refresh_root_contribution_report(ranked);
    assert(deep.root_contribution_report.has_value());
    const auto& report = *deep.root_contribution_report;
    assert(report.complete);
    assert(near(report.root_share, 100.0));
    assert(report.roots.size() == 3);
    assert(near(report.roots[0].share, 50.0) && near(*report.roots[0].contribution, 50.0));
    assert(near(report.roots[1].share, 30.0) && near(*report.roots[1].contribution, -30.0));
    assert(near(report.roots[2].share, 20.0) && near(*report.roots[2].contribution, 0.0));
    assert(report.total.has_value() && near(*report.total, 20.0));
    assert(report.leaf_count == 3);

    // 未知分支保持未知。
    auto root2 = deep.new_tree_node(PosKey{});
    root2->edges = std::vector<Edge>{
        Edge{0, 0, BLACK, 1.0, 0.0, 1.0},
        Edge{0, 1, BLACK, 1.0, 0.0, 1.0},
    };
    root2->children[MoveKey{0, 0, BLACK}] = make_leaf(100.0);
    root2->children[MoveKey{0, 1, BLACK}] = make_leaf(0.0, false);
    for (const auto& entry : root2->children) deep.refresh_node_contribution(entry.second);
    deep.refresh_node_contribution(root2);
    auto [v2, c2, l2] = deep.subtree_contribution(root2, 100.0);
    assert(!c2 && !v2.has_value() && l2 == 2);

    // 无树报告。
    deep.tree_root = nullptr;
    deep.refresh_root_contribution_report({});
    assert(deep.root_contribution_report.has_value());
    assert(deep.root_contribution_report->reason.has_value()
           && *deep.root_contribution_report->reason == "no_tree");
}

void test_competition_clock(Search& search) {
    using D = DeepSearch;
    DeepSearch deep(search);
    double now = 0.0;
    D::monotonic_override = [&]() { return now; };
    {
        auto turn = deep.competition_turn(10.0, 30.0);
        assert(search.vcf_deadline.has_value());
        const auto expected = std::chrono::steady_clock::time_point{} + std::chrono::seconds(38);
        assert(*search.vcf_deadline == expected);
    }
    assert(!deep.competition_active() && !search.vcf_deadline.has_value());
    CompetitionClock clock(0.0, 30.0);
    assert(near(clock.settle_at(), 28.0));
    assert(near(clock.return_at(), 29.8));
    now = 27.9;
    assert(!clock.settling());
    now = 28.0;
    assert(clock.settling());
    now = 29.8;
    bool threw = false;
    try {
        (void)clock.settling();
    } catch (const ReturnMove&) {
        threw = true;
    }
    assert(threw);
    now = 100.0;
    try {
        (void)clock.settling();
    } catch (const ReturnMove&) {
        // expected
    }
    D::monotonic_override = {};
    (void)search;
}

std::vector<Ranked> competition_pending_rows(Search& search, int state,
                                              bool pending, bool non_pending_unknown = false,
                                              int pending_count = 3, bool full_edges = false) {
    using D = DeepSearch;
    Board board{};
    board[1][0] = WHITE;
    D deep(search);
    auto turn = deep.competition_turn(D::monotonic_now(), 0.0);
    auto root = deep.new_tree_node(D::position_key(board));
    deep.tree_root = root;
    deep.tree_signature = deep.reuse_signature();
    root->main_player = BLACK;
    root->batch_epoch = deep.tree_epoch;
    root->mover = WHITE;
    root->edges = std::vector<Edge>{{0, 0, BLACK, 100, 0, 1}};
    const MoveKey opened{0, 0, BLACK};
    root->batch_moves = {opened};
    auto child = deep.new_tree_node(PosKey{});
    child->continued_epoch = deep.tree_epoch;
    child->move_result = MoveResult{};
    child->move_result->state = state;
    child->move_result->complete = true;
    root->children.emplace(opened, child);
    if (non_pending_unknown) {
        root->edges->push_back(Edge{0, 2, BLACK, 100, 0, 1});
        root->batch_moves.push_back(MoveKey{0, 2, BLACK});
    }
    if (pending) {
        root->pending_edges = {{1, 0, BLACK, 100, 0, 1},
                               {2, 2, BLACK, 100, 0, 1},
                               {1, 1, BLACK, 100, 0, 1}};
        root->pending_edges.resize(static_cast<std::size_t>(pending_count));
    }
    if (full_edges) {
        root->edges->insert(root->edges->end(), root->pending_edges.begin(), root->pending_edges.end());
    }
    const auto queued = root->pending_edges;
    const Board before = board;
    const auto output = deep.cached_turn(board, BLACK);
    assert(turn.clock().interrupted && output.has_value());
    assert(board == before && root->pending_edges == queued);
    assert(root->children.size() == 1
           && root->batch_moves.size() == (non_pending_unknown ? 2u : 1u));
    return output->rows;
}

}  // namespace

int main() {
    PatternAnalyzer pattern;
    auto search = make_search(pattern);
    test_assist_frontier_is_private(pattern);
    test_proof_cutoffs(pattern);
    test_five_states();
    test_candidate_result_and_sort();
    test_temperature_and_pruning(*search);
    test_position_key_and_frontier_resume(*search);
    test_keys_and_signature(*search);
    test_root_contribution(*search);
    test_competition_clock(*search);
    const auto fallback = competition_pending_rows(*search, DeepSearch::STATE_LOSE, true);
    // (1,0) 已占，合法待选的原始优先级是 (2,2) 在 (1,1) 前。
    assert(fallback.size() == 2 && fallback[1].state == DeepSearch::STATE_LOSE);
    assert(fallback[0].r == 2 && fallback[0].c == 2
           && fallback[0].state == DeepSearch::STATE_NONE);
    assert(!fallback[0].score_complete && fallback[0].forced == 0);
    const auto full = competition_pending_rows(*search, DeepSearch::STATE_LOSE, true, false, 3, true);
    assert(full.size() == 2 && full[0].r == 2 && full[0].c == 2);
    assert(!full[0].score_complete && full[1].state == DeepSearch::STATE_LOSE);
    const auto occupied = competition_pending_rows(*search, DeepSearch::STATE_LOSE, true, false, 1);
    assert(occupied.size() == 1 && occupied[0].state == DeepSearch::STATE_LOSE);
    const auto known_non_loss = competition_pending_rows(*search, DeepSearch::STATE_NONE, true);
    assert(known_non_loss.size() == 1 && known_non_loss.front().state == DeepSearch::STATE_NONE);
    const auto no_pending = competition_pending_rows(*search, DeepSearch::STATE_LOSE, false);
    assert(no_pending.size() == 1 && no_pending.front().state == DeepSearch::STATE_LOSE);
    const auto opened_unknown = competition_pending_rows(
        *search, DeepSearch::STATE_LOSE, true, true);
    assert(opened_unknown.size() == 2);
    assert(opened_unknown.front().r == 0 && opened_unknown.front().c == 2
           && opened_unknown.front().state == DeepSearch::STATE_NONE);
    assert(opened_unknown.back().state == DeepSearch::STATE_LOSE);
    const auto empty_batch = competition_pending_rows(
        *search, DeepSearch::STATE_LOSE, true, false, 0);
    assert(empty_batch.size() == 1 && empty_batch.front().state == DeepSearch::STATE_LOSE);
    return 0;
}
