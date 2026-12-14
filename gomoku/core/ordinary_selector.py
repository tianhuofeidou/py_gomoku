"""普通候选叫权。使用当前状态表，不模拟下一手，也不重复扫描棋型。"""
from .utils import BLACK, SIZE
from . import search as policy


def _rings(r, c):
    near, far = [], []
    for i in range(max(0, r - 2), min(SIZE, r + 3)):
        for j in range(max(0, c - 2), min(SIZE, c + 3)):
            distance = max(abs(i-r), abs(j-c))
            if distance:
                (near if distance == 1 else far).append(i * SIZE + j)
    return tuple(near), tuple(far)


_RINGS = tuple(_rings(r, c) for r in range(SIZE) for c in range(SIZE))
_MASKS = tuple(tuple(sum(1 << i for i in ring) for ring in rings) for rings in _RINGS)


def _side_scores(search, board, side):
    """正基础分点向邻域分发接应。零分点只接收，避免逐个扫描大量单潜力点。"""
    table = search.sb if side == BLACK else search.sw
    grades = {}
    scores = [0] * (SIZE * SIZE)
    sources = [0] * (SIZE * SIZE)
    weak = 0
    for r, c in search._ordinary_points(board, side):
        grade = table[r][c]
        if grade == 3:
            grade = search._decision_subclass(board, r, c, side, grade)
        if not 5 <= grade <= 16:
            continue
        i = r * SIZE + c
        grades[i] = grade
        if grade == 16:
            weak |= 1 << i
        elif grade <= 12:
            sources[i] = search.threat_source(side, i, grade)

    for i, grade in grades.items():
        if grade == 16:
            continue
        base = policy.ORDINARY_VALUES[grade]
        scores[i] += base
        source = sources[i]
        near, far = _RINGS[i]
        # 普通候选两格取30%，一格取60%。基础分均为10的倍数，整数计算避免同分误差。
        unit = base * 3 // 10
        for j in near:
            if not source or sources[j] != source:
                scores[j] += 2 * unit
        for j in far:
            if not source or sources[j] != source:
                scores[j] += unit
    return grades, scores, weak


def _bid(a, d, both_threats):
    """双方输入以十分之一分为单位，保留攻防一体奖励的半分精度。"""
    high, low = (a, d) if a >= d else (d, a)
    return (2 * high + (low if both_threats else 0)) / 20.0


def _sparse_tie(i, weak):
    near, far = _MASKS[i]
    return 2 * (near & weak).bit_count() + (far & weak).bit_count()


def _ranked(search, board, player):
    ga, sa, wa = _side_scores(search, board, player)
    gd, sd, wd = _side_scores(search, board, 3 - player)
    attack = policy.BID_TENTHS[search._ordinary_gear(player) - 1]
    defend = 20 - attack
    high, low = [], []
    for i in ga.keys() | gd.keys():
        g, h = ga.get(i, 17), gd.get(i, 17)
        a = sa[i] * attack if g != 17 else 0
        d = sd[i] * defend if h != 17 else 0
        score = _bid(a, d, g <= 12 and h <= 12)
        side = player if a >= d else 3 - player
        if g <= 15 or h <= 15:
            high.append((-score, 0, i, side))
        else:
            low.append((-score, i, side))
    yield from sorted(high)
    # 高级点去重后不足四个时才会走到这里。特殊邻近只破同分，不进入权重。
    yield from sorted((score, -max(_sparse_tie(i, wa) if i in ga else 0,
                                   _sparse_tie(i, wd) if i in gd else 0), i, side)
                      for score, i, side in low)


def select_candidates(search, board, player):
    """每个坐标仅按叫权强侧判重，同分优先进攻。保留既有非零边权下限。"""
    syms = search._board_symmetries(board)
    selected, seen = [], set()
    for negative, _, i, side in _ranked(search, board, player):
        r, c = divmod(i, SIZE)
        signature = side, search._dedup_sig(board, syms, r, c, side)
        if signature in seen:
            continue
        seen.add(signature)
        selected.append((r, c, max(1.0, -negative)))
        if len(selected) == 4:
            break
    return selected
