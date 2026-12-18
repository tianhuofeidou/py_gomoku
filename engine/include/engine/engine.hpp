#pragma once

#include "backprop/backprop.hpp"
#include "tree/tree.hpp"
#include "types.hpp"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace gomoku {

struct EngineMove {
    int r, c, player;
};

struct ThreatPoint {
    int r, c;
    std::string subclass;
};
using ThreatStats = std::array<std::vector<ThreatPoint>, 4>;

struct TurnCandidates {
    std::string type, reason;
    std::variant<std::vector<Point>, WeightedPoints> points;
};

struct TurnResult {
    std::string type;
    std::optional<Point> move;
    std::vector<Ranked> ranked;
    bool all_candidates_checked = false;
    bool no_alternative = false;
};

struct TurnAnalysis {
    std::string turn;
    ThreatStats part1_opp_threat, part2_my_threat;
    TurnCandidates part3_candidates;
    TurnResult part4_result;
};

class Engine {
public:
    Engine();
    // An analysis branch is valid only until the live position changes.
    std::unique_ptr<Engine> fork_assist(const Board& board) const;
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // 新局清空真实着法和搜索树，保留配置。带棋谱的重建视为中途冷启动。
    void reset();
    void reset(std::span<const EngineMove> moves);
    // 调用方先写 board[r][c]，本接口只登记真实着法。
    void on_move(Board& board, int r, int c, int player);
    // 不落子；无候选时返回 {-1, -1}，分析接口则返回 nullopt。
    Point compute_move(Board& board, int player);
    Point compute_move(Board& board, int player, double started, double seconds);
    TurnAnalysis analyze_turn(Board& board, int player, bool complete_scores = false,
                           std::optional<Point> forbidden_root_move = std::nullopt,
                           double temp_scale = 1.0);
    void set_competition(bool enabled);
    void set_temperature(double temperature);
    // 最近一次 analyze_turn 的开局来源与叶子评估状态；供 bridge 协议如实上报。
    std::optional<std::string> opening_source() const;
    LeafEvalStatus leaf_eval_status() const;

private:
    struct Impl;
    explicit Engine(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace gomoku
