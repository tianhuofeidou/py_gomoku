#pragma once

#include <array>
#include <utility>
#include <vector>

namespace gomoku {

inline constexpr int SIZE = 15;
inline constexpr int EMPTY = 0;
inline constexpr int BLACK = 1;
inline constexpr int WHITE = 2;

using Board = std::array<std::array<int, 15>, 15>;
using Point = std::pair<int, int>;  // 零基 (行, 列)
using WeightedPoints = std::vector<std::pair<Point, double>>;  // 保留候选顺序

}  // namespace gomoku
