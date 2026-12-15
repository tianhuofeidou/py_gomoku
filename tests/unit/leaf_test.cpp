#include "leaf/leaf.hpp"

#include <cassert>
#include <cmath>

using namespace gomoku;

int main() {
    assert(leaf_compress(0.0) == 0.0);
    assert(leaf_compress(-180.0) < 0.0);
    assert(leaf_threat_discount_loss(160.0) == 0.0);
    LeafFeatures features;
    features.mine.base_total = 320.0;
    features.opponent.base_total = 140.0;
    assert(std::abs(leaf_static_score(features, WHITE, EMPTY)
                    - leaf_compress(180.0)) < 1e-12);
    features.mine.kill_tier = 3;
    features.opponent.kill_tier = 3;
    assert(leaf_static_score(features, BLACK, EMPTY) == 920.0);
    return 0;
}
