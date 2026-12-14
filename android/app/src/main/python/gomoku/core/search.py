# ============================================================
# search.py —— 搜索层（决策主流程 + 状态表维护）
# 职责：
#   1. 维护黑白状态表（全量 15×15，每格 18 子类编号 0-17）
#   2. 落子后按棋段区做局部增量更新
#   3. 候选点生成：按检测优先级分类（5连/活四/VCF/双三）+ 防守反推
#   4. 无必杀时兜底：五档动态攻防、普通池最多4点（同一评分/去重策略）
#
# 依赖：pattern（棋型分析）、utils（棋盘常量）
# 被 deep_search（取候选/应手）与 engine（决策编排）依赖
#
# 【状态表】
#   父类 4 种：KILL(必杀) / THREAT(威胁) / POTEN(潜力) / USELESS(无用)
#   子类 18 种：必杀5(five/live4/d44/d34/d33) + 威胁8(A1眠四系4+A2活三系4)
#             + 潜力4(b系) + 无用1(none)
#
# 【局部增量更新】：每次落子后，用 SearchScope 的棋段区（段内缝 + 两端尾部空位全取）
# 刷新黑白两张表。两端尾部取满后与全盘重算逐格一致，无需状态区兜底。
# ============================================================

from time import monotonic

from .utils import SIZE, EMPTY, BLACK, WHITE, DIRECTIONS, in_board
from .pattern import PatternAnalyzer

# 格子状态：黑白分离的状态表（sb/sw），实现为 15×15 二维数组，
# 每格存 18 子类编号 0-17（见下方 SUBCLASS_NAMES）：
#   0-4   必杀（five/live4/d44/d34/d33）
#   5-12  威胁（a1 眠四系 + a2 活三系）
#   13-16 潜力（b 系）
#   17    无用（none）
# 以下三个常量是旧版「三态」残留（1/2/3），已无任何引用，勿再使用。
STATE_STRONG = 1
STATE_POTENTIAL = 2
STATE_NONE = 3

# ============================================================
# 格子威胁分类：父类 4 种 + 子类 18 种（按 4 方向最高级组合）
#
# 方向档位：
#   A1 = 眠四(冲四)   A2 = 活三
#   B  = 眠三/活二（等价合并）
#   C  = 眠二/无（合并）
#
# 父类（4 种）：
#   KILL    = 必杀（落子后对手无解）
#   THREAT  = 威胁（单 A，对手必应但可防）
#   POTEN   = 潜力（无 A，有发展价值）
#   USELESS = 无用（全弱/无，无价值）
#
# 子类（18 种）：
#   必杀 5：五连 / 活四 / 44(双眠四) / 34·43(眠四+活三) / 33(双三)
#   威胁 8：A1系4（A1+3维B/C无序）+ A2系4
#   潜力 4：(B,B,B,B) (B,B,B,C) (B,B,C,C) (B,C,C,C)
#   无用 1：(C,C,C,C) 全弱/无
# ============================================================

KILL = 0       # 必杀
THREAT = 1     # 威胁
POTEN = 2      # 潜力
USELESS = 3    # 无用

# 子类名（18 个，全局编号 0-17）
SUBCLASS_NAMES = [
    # 必杀 5（0-4）
    'five', 'live4', 'd44', 'd34', 'd33',
    # 威胁 8（5-12）：A1 系 4 + A2 系 4
    'a1_bbb', 'a1_bbc', 'a1_bcc', 'a1_ccc',
    'a2_bbb', 'a2_bbc', 'a2_bcc', 'a2_ccc',
    # 潜力 4（13-16）
    'b_bbb', 'b_bbc', 'b_bcc', 'b_ccc',
    # 无用 1（17）
    'none',
]

# 子类 → 父类
SUBCLASS_PARENT = [
    KILL, KILL, KILL, KILL, KILL,          # five, live4, d44, d34, d33
    THREAT, THREAT, THREAT, THREAT,        # a1 系
    THREAT, THREAT, THREAT, THREAT,        # a2 系
    POTEN, POTEN, POTEN, POTEN,            # b 系
    USELESS,                               # none
]

assert len(SUBCLASS_NAMES) == 18 and len(SUBCLASS_PARENT) == 18

# 含四的档位：成五(0)/活四(1)/双眠四(2)/四三(3) + A1 系单眠四·冲四(5-8)。
# 用于识别堵四兼反击的着法；四三能否继续强制链见 _d34_is_defensible。
FOUR_GRADES = frozenset((0, 1, 2, 3, 5, 6, 7, 8))

# 缓存身份包含候选合并政策；不是可调参数。
DEFENSE_POLICY = 'counter-in-union-else-intersection-v1'

# 父类威胁优先级（数值越大越优先）—— search 分派依据
# 进攻侧 / 防守侧交错，由 owner 定稿后锁定
THREAT_PRIORITY = {
    # 我方进攻
    'FIVE':   100,
    'LIVE4':  90,
    'SLEEP4': 70,
    'LIVE3':  60,
    'SLEEP3': 40,
    'LIVE2':  25,
    'SLEEP2': 10,
    # 对方防守（同父类对方级略低于我方级，实际穿插规则 TODO 确认）
}

# ============================================================
# 方向档位（每方向最高级）：
#   0 = 五连    1 = 活四
#   2 = 眠四(A1)  3 = 活三(A2)
#   4 = 眠三/活二(B)   5 = 眠二/无(C)
# ============================================================
DIR_LEVEL = {
    'FIVE': 0, 'LIVE4': 1,
    'SLEEP4': 2, 'LIVE3': 3,
    'SLEEP3': 4, 'LIVE2': 4,
    'SLEEP2': 5, 'DEAD': 5, 'SINGLE': 5, 'NONE': 5,
}
# 同轴两条冲四仍占一个方向槽，但有两个不同的成五点。
DIR_DOUBLE_FOUR = 6


def _source_windows(index, axis, length):
    """含假设落点的四格或五格窗口。四格须同时有两端，才可能补成活四。"""
    r, c = divmod(index, SIZE)
    dr, dc = DIRECTIONS[axis]
    stride = dr * SIZE + dc
    margin = 1 if length == 4 else 0
    for start in range(1 - length, 1):
        end = start + length - 1
        if not (in_board(r + (start-margin)*dr, c + (start-margin)*dc)
                and in_board(r + (end+margin)*dr, c + (end+margin)*dc)):
            continue
        inside = sum(1 << (index + k * stride) for k in range(start, end+1) if k)
        ends = ((1 << (index + (start-1)*stride)) | (1 << (index + (end+1)*stride))
                if margin else 0)
        yield inside, ends


# 只存几何信息，不含局面。内格掩码不含假设落点。
_SOURCE_WINDOWS = tuple(
    tuple(tuple(tuple(_source_windows(index, axis, length)) for length in (5, 4))
          for axis in range(len(DIRECTIONS)))
    for index in range(SIZE * SIZE))


# ============================================================
# 候选点评分常量（占位值，待调优——集中管理，为遗传算法留接口）
# ============================================================
# 邻近度：距离衰减（1格/2格）与方向价值（同线/异线）
PROX_DIST_W = {1: 1.0, 2: 0.5}      # 距离衰减：紧贴子权重高
PROX_DIR_W = {'line': 2.0, 'other': 0.5}  # 方向：同线可连价值高
_DEFAULT_PROX_OFFSETS = tuple(
    (dr, dc, PROX_DIST_W[max(abs(dr), abs(dc))] *
     (PROX_DIR_W['line'] if (dr == 0 or dc == 0 or abs(dr) == abs(dc))
      else PROX_DIR_W['other']))
    for dr in range(-2, 3) for dc in range(-2, 3)
    if (dr, dc) != (0, 0)
)
_DEFAULT_PROX_DIST_W = dict(PROX_DIST_W)
_DEFAULT_PROX_DIR_W = dict(PROX_DIR_W)

def ident(r, c): return r, c
def rot90(r, c): return c, SIZE - 1 - r
def rot180(r, c): return SIZE - 1 - r, SIZE - 1 - c
def rot270(r, c): return SIZE - 1 - c, r
def mir_h(r, c): return SIZE - 1 - r, c
def mir_v(r, c): return r, SIZE - 1 - c
def mir_d1(r, c): return c, r
def mir_d2(r, c): return SIZE - 1 - c, SIZE - 1 - r


_SYMMETRY_TRANSFORMS = (ident, rot90, rot180, rot270,
                        mir_h, mir_v, mir_d1, mir_d2)
# 每个落点只保存可能受影响的配对：槽0（四元旋转环）有两个相邻点，
# 其余五个不动点变换各至多一个；槽号映射按变换序号固定。
_SYMMETRY_NEIGHBORS = tuple(
    tuple((slot, rr, cc) for slot, transform in
          ((0, rot90), (1, rot180), (0, rot270), (2, mir_h),
           (3, mir_v), (4, mir_d1), (5, mir_d2))
          for rr, cc in (transform(r, c),) if (rr, cc) != (r, c))
    for r in range(SIZE) for c in range(SIZE))

# 邻近度综合：自家/对家权重（进攻 vs 防守 vs 攻防一体）
NEIGHBOR_W = {
    'attack': (110, -10),   # 纯攻：自家×110 + 对家×(-10)
    'defend': (30, 70),     # 纯防：自家×30  + 对家×70
    'dual':   (60, 40),     # 攻防一体：自家×60 + 对家×40（自家更高）
}

# 候选点综合分（棋型分基准 + 邻近 + 攻防一体），标准化到满分 100
# 棋型分：TYPE_SCORE 原生值（30~200）
# 邻近：归一化 score/600 × W_NEIGHBOR（保留负值）→ 约 -∞~30
# 攻防一体：黑白双 1 固定 +DUAL_BONUS
# 满分 = 200 + 30 + 30 = 260 → 综合分 / 260 × 100
# 全部占位，待遗传算法调优
W_NEIGHBOR = 30.0     # 邻近权重（等效威胁 30 分）
NEIGHBOR_NORM = 600.0 # 邻近归一化分母
DUAL_BONUS = 30.0     # 攻防一体加分
SCORE_MAX = 260.0     # 综合分满分（200+30+30），用于标准化到 100

# 棋型基础分（占位待调：a2 活三系 9-12、a1 眠四系 5-8、b 潜力系 13-16）
TYPE_SCORE = {
    9: 200, 10: 170, 11: 130, 12: 80,     # a2_bbb/bbc/bcc/ccc
    5: 190, 6: 160, 7: 120, 8: 70,        # a1_bbb/bbc/bcc/ccc
    13: 120, 14: 90, 15: 60, 16: 30,      # b_bbb/bbc/bcc/ccc
}

# ============================================================
# 普通候选五档策略，关闭时采用均衡叫权。
GEAR_ENABLED = True
DEFAULT_GEAR = 3

# 普通位图的固定原始子类范围；四三是否降级仍按当前盘面判断。
_ordinary_index_grades = frozenset((3, *range(5, 17)))

ORDINARY_GEAR_PROFILE = {1: (0, 4), 2: (1, 3), 3: (2, 2), 4: (3, 1), 5: (4, 0)}
GEAR_PROGRESS_LIMIT = 100
# 状态表描述“下一空点落下后的棋型”：0对应已有冲四，1对应已有活三。
GEAR_THREAT_POINTS = {0: 30, 1: 40, 2: 100, 3: 80, 4: 60}
# 叫权倍率用十分位整数表示。普通点与叶子接应共用同一份基础表。
BID_TENTHS = (8, 9, 10, 11, 12)
ORDINARY_VALUES = (0, 0, 0, 0, 0, 320, 220, 140, 80, 320, 220, 140, 80, 140, 80, 40, 0, 0)
ORDINARY_POLICY = 'bid-gear-support-v2'


class SearchScope:
    """搜索范围（黑白对称）。

    状态表 state[player]：15×15 二维数组，每格 18 子类编号 0-17（由更新逻辑维护，本类只读取）。
    每段返回候选点集合（空位坐标），供状态更新逻辑消费。

    搜索规则（定稿）：
      棋段区 = 落子点所在棋段（close/三空为界，单双空 gap 不限量）
               + 段【两端】外侧的尾部空位【全取】

    这是增量更新的唯一范围来源：把两端尾部取满之后与全盘重算逐格一致
    （理由见 _segment_scope），因此既不需要状态区兜底，也不需要定点邻域。
    """

    # ---------- 基础：棋段提取（close / 连续三空 为界，gap 不限量） ----------

    def _scan_side(self, board, r, c, player, dr, dc, sign):
        """从 (r,c) 沿 (dr,dc) 的 sign 方向扫描棋段。
        返回 (段内己方子, 段内 gap 空位, 段尾外侧连续空位, 终止原因)
        终止：越界(wall) / 对方子(close) / 连续三空(triple-gap)
        """
        stones = []
        gaps = []
        tail = []
        empty_run = 0
        step = 1
        while True:
            nr = r + sign * step * dr
            nc = c + sign * step * dc
            if not in_board(nr, nc):
                return stones, gaps, tail, 'wall'
            v = board[nr][nc]
            if v == player:
                gaps.extend(tail)       # 之前的空位成为段内 gap
                tail = []
                empty_run = 0
                stones.append((nr, nc))
            elif v == EMPTY:
                empty_run += 1
                tail.append((nr, nc))
                if empty_run >= 3:
                    return stones, gaps, tail, 'triple-gap'
            else:
                return stones, gaps, tail, 'close'
            step += 1

    # ---------- ② 棋段搜索：段内 gap（不限量）+ 两端尾部空位全取 ----------

    def _segment_scope(self, board, r, c, player, extend=3):
        """落子点所在棋段的搜索区（含 player 一方的棋段）：
        a. 段内所有 gap（不限量）——被己方子夹住的空位
        b. 段【两端】外侧的尾部空位，取前 extend 格

        与旧实现的三点关键差别：
        1. 不排除孤立子。落子点自身也是一段（两侧都没扫到同色子）时照样延伸；
           旧实现用 `len(stones) <= 1: continue` 跳过，导致"贴着的 8 格"整块漏掉
           ——那部分原本是由定点邻域兜住的。
        2. 两端都延伸，不再只延伸"有子的那一侧"。
        3. extend 必须取 3。_scan_two 的双空前瞻最多往落子点方向看 2 格，
           所以"被本手影响、却可能落在尾部第 3 格"的格子有两类：
             ● _ _ □        （□ 的双空跳搭档就是本手）
             □ _ _ x ●      （□ 的双空跳搭档是 x，本手贴着搭档外侧，
                              改的是搭档的外侧端口）
           两者在落子点视角下都是尾部的第 3 格。而 _scan_side 遇"连续三空"
           即停，尾部最多就是 3 格 —— 所以取 3 等于【尾部全取】，到此为止。
           取 2 会漏这两类；取 4 及以上不会再多扫到任何格子（尾部本身就 ≤3）。
        """
        pts = set()
        for (dr, dc) in DIRECTIONS:
            neg_s, neg_g, neg_t, _ = self._scan_side(board, r, c, player, dr, dc, -1)
            pos_s, pos_g, pos_t, _ = self._scan_side(board, r, c, player, dr, dc, +1)
            for g in neg_g + pos_g:
                pts.add(g)
            for e in neg_t[:extend]:
                pts.add(e)
            for e in pos_t[:extend]:
                pts.add(e)
        return pts

    def _both_segment_scope(self, board, r, c):
        """落子点 4 条线上【双方】棋段的并集（段内缝 + 两端尾部空位全取）。
        落子会同时改变己方棋段与对方棋段上各点的威胁，
        只刷一方会导致另一方棋段上的点状态过期（如对方棋段被新子堵端）。"""
        pts = self._segment_scope(board, r, c, BLACK)
        pts |= self._segment_scope(board, r, c, WHITE)
        return pts

class Search:
    """搜索器：状态表维护 + 候选点生成 + 威胁分类 + 评分兜底。
    持有黑白状态表（sb/sw，18 子类编号）与 PatternAnalyzer，
    供 engine（决策编排）与 deep_search（候选/应手来源）使用。"""

    def __init__(self, pattern):
        self.vcf_deadline = None  # 协议比赛本手的结算时间，日常搜索不设限。
        self.pattern = pattern                # PatternAnalyzer 实例
        self.scope = SearchScope()            # 棋段区计算（增量更新的唯一范围来源）
        self.sb = [[17] * SIZE for _ in range(SIZE)]   # 黑状态表（none=17）
        self.sw = [[17] * SIZE for _ in range(SIZE)]   # 白状态表
        # 只统计双方原始子类 0..16；占点和无用空点均为 17，不入索引。
        self._subclass_counts = {BLACK: [0] * 17, WHITE: [0] * 17}
        # 六类战术候选的增量位图。第 r*SIZE+c 位对应 (r,c)，最低位先取，
        # 只由黑白 18 子类状态表维护，不能从四方向缓存反推子类。
        self._tactical_bits = {
            'w_five': 0, 'b_five': 0,
            'w_vcf': 0, 'b_vcf': 0,
            'w_d33': 0, 'b_d33': 0,
        }
        # 黑白各一张普通初筛位图，与战术位图使用相同坐标编码；四三可同时入两图。
        self._ordinary_bits = {BLACK: 0, WHITE: 0}
        # 每个空点的四方向档位，按 r*SIZE+c 索引；黑白缓存独立。
        # 空盘均为档位 5。占点的旧档位不参与判定，撤销时由 journal 恢复。
        self._direction_levels = {
            BLACK: [[5] * len(DIRECTIONS) for _ in range(SIZE * SIZE)],
            WHITE: [[5] * len(DIRECTIONS) for _ in range(SIZE * SIZE)],
        }
        # 按方向保存威胁依赖的实际棋子位图，非威胁方向为零。
        self._direction_sources = {
            p: [[0] * len(DIRECTIONS) for _ in range(SIZE * SIZE)]
            for p in (BLACK, WHITE)
        }
        # 黑白独立的默认邻近度缓存；保存到已占格，落点自身不计入。
        self._proximity_tables = {
            BLACK: [0.0] * (SIZE * SIZE),
            WHITE: [0.0] * (SIZE * SIZE),
        }
        # 五档状态属于当前路径；黑白视角互补，不能各自漂移。
        self.gear = {BLACK: DEFAULT_GEAR, WHITE: DEFAULT_GEAR}
        self.gear_progress = {BLACK: 0, WHITE: 0}
        self._gear_active = {BLACK: frozenset(), WHITE: frozenset()}
        # 精确局面键：黑、白各用225位整数，低位对应行优先格点。
        self._position_bits = (0, 0)
        # 恒等变换恒成立；其余六个槽依次为旋转四元环、180度及四种镜像。
        self._symmetry_mismatches = [0] * 6

    # ---------- 增量刷新状态表 ----------

    def on_move(self, board, r, c, player, journal=None, record_history=True):
        """任意方落子后的状态更新（增量，不重扫全盘）。

        清除落子点自身后，仍只刷新棋段区（段内缝 + 两端尾部全取）。
        对区内每个空点，新落子只改变与它共线的一个方向；复用其余三方向
        的档位，再合成同一套 18 子类。黑白双方使用相同的更新路径。

        journal：可选哈希表，记录格子和派生索引首次修改前的旧值，
                 用于深推模拟后的成对回滚。
        record_history 为已有调用保留，五档状态更新不依赖该参数。
                        五档进度在真实/模拟路径均推进，模拟必须用journal恢复。
        """
        # 模拟也推进本分支的档位，restore时恢复；不能把真实根档位套给后代。
        if journal is not None:
            journal.setdefault((id(self), -1, -1),
                               (self.gear.copy(), self.gear_progress.copy(),
                                 self._gear_active.copy()))
            journal.setdefault((id(self), -5, -5), self._position_bits)
        bit = 1 << (r * SIZE + c)
        self._update_symmetry_counts(board, r, c, player, journal)
        black, white = self._position_bits
        self._position_bits = ((black | bit, white) if player == BLACK
                               else (black, white | bit))
        self._update_proximity(r, c, player, journal)
        # 落子点已占：双方状态表立即置无用，日志保留旧值供模拟回滚。
        self._write_tactical_state(self.sb, BLACK, r, c, 17, journal)
        self._write_tactical_state(self.sw, WHITE, r, c, 17, journal)
        region = self.scope._both_segment_scope(board, r, c)
        self._update(board, region, r, c, journal)
        self._record_gear_threats(board, player)

    def _write_state(self, state, r, c, new_val, journal=None):
        """写状态表；若传入 journal，首次修改该格时记录旧值。"""
        old = state[r][c]
        if old == new_val:
            return
        if journal is not None:
            key = (id(state), r, c)
            if key not in journal:
                journal[key] = old
        state[r][c] = new_val

    @staticmethod
    def _tactical_key(player, subclass):
        """返回子类对应的战术位图键；方向档位不参与此映射。"""
        prefix = 'b' if player == BLACK else 'w'
        if subclass == 0:
            return prefix + '_five'
        if subclass in (1, 2, 3):
            return prefix + '_vcf'
        if subclass == 4:
            return prefix + '_d33'
        return None

    def _write_tactical_state(self, state, player, r, c, new_val, journal=None):
        """写入原始子类并同步计数、普通位图和战术位图；不用于方向档位。"""
        old = state[r][c]
        if old == new_val:
            return
        self._write_state(state, r, c, new_val, journal)
        counts = self._subclass_counts[player]
        if journal is not None:
            key = (id(self), -3, player)
            if key not in journal:
                journal[key] = counts.copy()
        if old < 17:
            counts[old] -= 1
        if new_val < 17:
            counts[new_val] += 1
        # 普通资格独立于战术档；例如 17↔16 不进战术更新，仍要改普通位图。
        ordinary = new_val in _ordinary_index_grades
        if ordinary != (old in _ordinary_index_grades):
            bits = self._ordinary_bits[player]
            if journal is not None:
                journal.setdefault((id(self), -4, player), bits)
            bit = 1 << (r * SIZE + c)
            self._ordinary_bits[player] = bits | bit if ordinary else bits & ~bit
        if old > 4 and new_val > 4:
            return
        old_key = self._tactical_key(player, old)
        new_key = self._tactical_key(player, new_val)
        if old_key == new_key:
            return
        if journal is not None:
            key = (id(self), -2, -2)
            if key not in journal:
                journal[key] = self._tactical_bits.copy()
        bit = 1 << (r * SIZE + c)
        if old_key is not None:
            self._tactical_bits[old_key] &= ~bit
        if new_key is not None:
            self._tactical_bits[new_key] |= bit

    def restore(self, journal):
        """成对恢复子类表及其索引、方向缓存和五档进度。"""
        tables = {id(table): table for table in (
            self.sb, self.sw,
            self._direction_levels[BLACK], self._direction_levels[WHITE],
            self._direction_sources[BLACK], self._direction_sources[WHITE])}
        tables.update({id(table): table for table in self._proximity_tables.values()})
        for (sid, r, c), old in journal.items():
            if sid == id(self):
                if (r, c) == (-1, -1):
                    self.gear, self.gear_progress, self._gear_active = old
                elif (r, c) == (-2, -2):
                    self._tactical_bits = old.copy()
                elif (r, c) == (-5, -5):
                    self._position_bits = old
                elif (r, c) == (-6, -6):
                    self._symmetry_mismatches[:] = old
                elif r == -3:
                    self._subclass_counts[c][:] = old
                elif r == -4:
                    self._ordinary_bits[c] = old
            else:
                if c == -4:
                    tables[sid][r] = old
                else:
                    tables[sid][r][c] = old

    def _write_proximity(self, player, index, value, journal=None):
        table = self._proximity_tables[player]
        if table[index] == value:
            return
        if journal is not None:
            key = (id(table), index, -4)
            if key not in journal:
                journal[key] = table[index]
        table[index] = value

    def _update_proximity(self, r, c, player, journal=None):
        """落子色对周围两格的增量，最多24个点且不含自身。"""
        table = self._proximity_tables[player]
        for dr, dc, weight in _DEFAULT_PROX_OFFSETS:
            rr, cc = r + dr, c + dc
            if in_board(rr, cc):
                index = rr * SIZE + cc
                self._write_proximity(player, index, table[index] + weight, journal)

    def _source_mask(self, player, index, axis, level):
        """旧试删语义：只有所有可延续窗口都需要的棋子，移除后才会改变档位。"""
        own = self._position_bits[player - 1]
        other = self._position_bits[2 - player]
        # 冲四在五格内已有三颗支撑子；活三在两端开放的四格内已有两颗。
        required = 5 - level
        common = None
        for inside, ends in _SOURCE_WINDOWS[index][axis][level - 2]:
            stones = own & inside
            if (stones.bit_count() == required and not other & inside
                    and not (own | other) & ends):
                common = stones if common is None else common & stones
        return common or 0

    def threat_source(self, player, index, grade):
        """仅读取当前空点的有效威胁轴。反四降级后的四三取冲四轴。"""
        axis = 2 if grade <= 8 else 3
        levels = self._direction_levels[player][index]
        return self._direction_sources[player][index][levels.index(axis)] if axis in levels else 0

    def _update(self, board, region, move_r, move_c, journal=None):
        """棋段区只重算受本手影响的方向，其他方向沿用上次同步后的档位。"""
        for r, c in region:
            if board[r][c] != EMPTY:
                self._write_tactical_state(self.sb, BLACK, r, c, 17, journal)
                self._write_tactical_state(self.sw, WHITE, r, c, 17, journal)
                continue
            # 棋段区由落子点的四条线构成；除落点自身外，每点只共享一条线。
            if r == move_r:
                axis = 0
            elif c == move_c:
                axis = 1
            elif r - move_r == c - move_c:
                axis = 2
            else:
                axis = 3
            dr, dc = DIRECTIONS[axis]
            index = r * SIZE + c
            for player, state in ((BLACK, self.sb), (WHITE, self.sw)):
                board[r][c] = player
                try:
                    level = self._direction_level(board, r, c, player, dr, dc)
                finally:
                    board[r][c] = EMPTY
                levels = self._direction_levels[player]
                # 同档位也可能换了支撑子。退出威胁档时同步清零。
                if level in (2, 3) or levels[index][axis] in (2, 3):
                    source = self._source_mask(player, index, axis, level) if level in (2, 3) else 0
                    self._write_state(self._direction_sources[player], index, axis, source, journal)
                # 子类没变时方向档位也可能已变，仍须独立记录并回滚。
                self._write_state(levels, index, axis, level, journal)
                self._write_tactical_state(
                    state, player, r, c,
                    self._classify_levels(levels[index]), journal)

    # ---------- 单点评估（模拟落子 → 18 子类） ----------

    def rebuild_all(self, board):
        """全盘重建黑白子类表及其索引、四方向缓存，并重置五档进度。
        悔棋或载入棋盘后不能复用旧方向；全量扫描也不读取方向缓存，
        因此可以作为增量更新的独立对照。
        """
        black_bits = white_bits = 0
        self._symmetry_mismatches[:] = self._count_board_symmetries(board)
        for r in range(SIZE):
            for c in range(SIZE):
                if board[r][c] == BLACK:
                    black_bits |= 1 << (r * SIZE + c)
                elif board[r][c] == WHITE:
                    white_bits |= 1 << (r * SIZE + c)
        self._position_bits = (black_bits, white_bits)
        for r in range(SIZE):
            for c in range(SIZE):
                index = r * SIZE + c
                for player, state in ((BLACK, self.sb), (WHITE, self.sw)):
                    levels = (self._point_levels(board, r, c, player)
                              if board[r][c] == EMPTY else [5] * len(DIRECTIONS))
                    self._direction_levels[player][index][:] = levels
                    self._direction_sources[player][index][:] = [
                        self._source_mask(player, index, axis, lv) if lv in (2, 3) else 0
                        for axis, lv in enumerate(levels)]
                    state[r][c] = (self._classify_levels(levels)
                                   if board[r][c] == EMPTY else 17)
        self._rebuild_subclass_indexes(board)
        for player, table in self._proximity_tables.items():
            for r in range(SIZE):
                for c in range(SIZE):
                    table[r * SIZE + c] = sum(
                        weight for dr, dc, weight in _DEFAULT_PROX_OFFSETS
                        if in_board(r + dr, c + dc) and
                        board[r + dr][c + dc] == player)
        self.gear = {BLACK: DEFAULT_GEAR, WHITE: DEFAULT_GEAR}
        self.gear_progress = {BLACK: 0, WHITE: 0}
        # 只有静态棋盘时没有逐手进度，不为载入时已经存在的威胁追补积分。
        self._gear_active = {p: frozenset(self._gear_threats(board, p))
                             for p in (BLACK, WHITE)}

    def _rebuild_subclass_indexes(self, board):
        """从两张原始子类表重建空点计数及战术、普通位图，不读取方向档位。"""
        self._tactical_bits = dict.fromkeys(self._tactical_bits, 0)
        self._ordinary_bits = {BLACK: 0, WHITE: 0}
        sides = ((BLACK, self.sb), (WHITE, self.sw))
        for player, _state in sides:
            self._subclass_counts[player][:] = [0] * 17
        for r in range(SIZE):
            for c in range(SIZE):
                if board[r][c] != EMPTY:
                    continue
                bit = 1 << (r * SIZE + c)
                for player, state in sides:
                    grade = state[r][c]
                    if grade < 17:
                        self._subclass_counts[player][grade] += 1
                    if grade <= 4:
                        key = self._tactical_key(player, grade)
                        self._tactical_bits[key] |= bit
                    if grade in _ordinary_index_grades:
                        self._ordinary_bits[player] |= bit

    @staticmethod
    def _count_board_symmetries(board):
        counts = [0] * 6
        transforms = ((rot90, 0), (rot180, 1), (rot270, 0),
                      (mir_h, 2), (mir_v, 3), (mir_d1, 4), (mir_d2, 5))
        for r in range(SIZE):
            for c in range(SIZE):
                value = board[r][c]
                rr, cc = rot90(r, c)
                if value != board[rr][cc]:
                    counts[0] += 1
                index = r * SIZE + c
                for transform, slot in transforms[1:2] + transforms[3:]:
                    rr, cc = transform(r, c)
                    if index < rr * SIZE + cc and value != board[rr][cc]:
                        counts[slot] += 1
        return counts

    def _update_symmetry_counts(self, board, r, c, player, journal=None):
        if journal is not None:
            journal.setdefault((id(self), -6, -6), self._symmetry_mismatches.copy())
        for slot, rr, cc in _SYMMETRY_NEIGHBORS[r * SIZE + c]:
            target = board[rr][cc]
            # 落点原为空：与目标原先不等、落后变等时-1；目标空则+1。
            if target == EMPTY:
                self._symmetry_mismatches[slot] += 1
            elif target == player:
                self._symmetry_mismatches[slot] -= 1

    def _direction_level(self, board, r, c, player, dr, dc):
        """单方向档位（0 五连 … 5 无，6 同轴双四），不构造棋型记录和子类名。
        同轴的多个五格窗口按不同空点去重。

        改这里之前必须读完下面两条，否则会静默改变状态表编号（进而改变候选分、
        攻防档位与叶子评估）：

        1. 落子点在该方向【两侧】3 格内都没有己方子 → 该方向必为档位 5，
           直接返回、不做扫描。
           依据：_scan_two 从基子向两侧扫描，遇「连续 3 空 / 对方子 / 边界」即停，
           stones 初值为 1（落子点自身）。某侧 3 格内无己方子时该侧必在 i<=3 内
           结束、stones 保持 1，而 _classify 对 stones==1 只会返回 SINGLE 或
           DEAD，两者 DIR_LEVEL 都是 5；同时该侧端类型不可能是 5，端 5 缝合分支
           也不会触发。
           - 必须查两侧：_scan_two 是双向扫描（只查单侧会在随机局面上错约 5%）。
           - 必须查到第 3 格：双空前瞻会读距离 3，那里有己方子会合成 LIVE2（档位 4）。

        2. 完整路径见 _direction_level_scan，与 analyze_direction 对档位的影响
           逐条对齐（overall 早返回 / normalize / classify / 端 5 缝合）。
           端 5 缝合【不能省】：它把 SINGLE(5) 换成 LIVE2(4)，而档位 4 在
           _classify_levels 里要计入 B 的数量。
        """
        for sgn in (1, -1):
            rr, cc = r + sgn * dr, c + sgn * dc
            for _ in range(3):
                if in_board(rr, cc) and board[rr][cc] == player:
                    return self._direction_level_scan(board, r, c, player, dr, dc)
                rr += sgn * dr
                cc += sgn * dc
        return 5

    def _direction_level_scan(self, board, r, c, player, dr, dc):
        """_direction_level 的完整路径：复刻 analyze_direction 对档位的影响，
        只是不产出记录、子类名与 gap_sides。"""
        res = self.pattern._scan_two(board, r, c, player, dr, dc)
        overall = self.pattern._overall_judge(res)
        if overall is not None:
            return DIR_LEVEL[overall['overall']]
        items = self.pattern._normalize(res)
        best = 5
        for item in items:
            lv = DIR_LEVEL[self.pattern._classify(item)]
            if lv < best:
                best = lv
        if len(items) > 1 and best == DIR_LEVEL['SLEEP4']:
            if len(self._five_points(board, r, c, player, directions=((dr, dc),))) > 1:
                return DIR_DOUBLE_FOUR
        if len(items) == 1 and self.pattern._classify(items[0]) == 'SINGLE':
            lt5 = items[0]['l_edge'][1]
            rt5 = items[0]['r_edge'][1]
            if lt5 == 5 or rt5 == 5:
                best = 5        # 与 analyze_direction 一致：此处丢弃 SINGLE 记录
                synth = []
                if lt5 == 5:
                    synth += self.pattern._synth_double_gap(board, r, c, player, dr, dc, 'l')
                if rt5 == 5:
                    synth += self.pattern._synth_double_gap(board, r, c, player, dr, dc, 'r')
                for it in synth:    # 合成可能为空 → 档位保持 5
                    lv = DIR_LEVEL[it['parent']]
                    if lv < best:
                        best = lv
        return best

    def _point_levels(self, board, r, c, player):
        """独立扫描一个空点的四方向档位，不读取或写入增量缓存。"""
        board[r][c] = player
        try:
            return [self._direction_level(board, r, c, player, dr, dc)
                    for dr, dc in DIRECTIONS]
        finally:
            board[r][c] = EMPTY

    def _eval(self, board, r, c, player):
        """完整模拟 player 落子并合成 18 子类，返回前恢复棋盘。
        战术检测等独立查询仍走四方向扫描，不读取增量缓存，避免把临时棋盘
        与真实状态表混用；on_move 的热路径只重算受影响方向。
        """
        return self._classify_levels(self._point_levels(board, r, c, player))

    @staticmethod
    def _classify_levels(levels):
        """4 方向档位列表 → 18 子类编号。
        判定顺序（组合优先于单档）：
          n0>=1 → five(0)      ：任一方向成五
          n1>=1 → live4(1)     ：任一方向活四
          n2>=2 或同轴双四 → d44(2)：存在两个不同的成五点
          n2>=1且n3>=1 → d34(3)：眠四+活三（三四）
          n3>=2 → d33(4)       ：双三（两个方向活三）
          恰 1 个眠四 → a1 系(5-8)：按其余方向 B(眠三/活二)数量细分
          恰 1 个活三 → a2 系(9-12)：同上
          无 A → b 系(13-16)/none(17)：按 B 数量 4/3/2/1/0
        """
        n0 = levels.count(0)   # 五连
        n1 = levels.count(1)   # 活四
        n2 = levels.count(2)   # 眠四
        n3 = levels.count(3)   # 活三
        if n0 >= 1:
            return 0                    # five
        if n1 >= 1:
            return 1                    # live4
        if n2 >= 2 or DIR_DOUBLE_FOUR in levels:
            return 2                    # d44
        if n2 >= 1 and n3 >= 1:
            return 3                    # d34
        if n3 >= 2:
            return 4                    # d33
        if n2 == 1:
            # 单眠四：其余 3 维 B/C → a1 系 4 个（索引 5-8）
            bcnt = sum(1 for l in levels if l == 4)
            return 5 + (3 - bcnt)
        if n3 == 1:
            # 单活三：其余 3 维 B/C → a2 系 4 个（索引 9-12）
            bcnt = sum(1 for l in levels if l == 4)
            return 9 + (3 - bcnt)
        # 无 A：4 维 B/C → 潜力 4 / 无用 1（索引 13-17）
        bcnt = sum(1 for l in levels if l == 4)
        return 17 - bcnt      # 4B→13, 3B→14, 2B→15, 1B→16, 0B→17

    # ---------- 候选点分类（检测优先级） ----------

    def candidates(self, board):
        """返回白黑双方成五、VCF（活四、双眠四、四三）、双三的六档完整列表。

        每档独立、按行列排序；不按行棋方提前返回，也不做四三降级。
        """
        return {
            key: self._tactical_points(board, key)
            for key in ('w_five', 'b_five', 'w_vcf', 'b_vcf', 'w_d33', 'b_d33')
        }

    def _tactical_points(self, board, key):
        """按单个战术档提取位图坐标；空位图不调用坐标提取。"""
        bits = self._tactical_bits[key]
        if not bits:
            return []
        return self._bitmap_points(board, bits)

    def _ordinary_points(self, board, player):
        """按行优先取普通初筛空点；原始四三须由调用方再检查反四。"""
        return self._bitmap_points(board, self._ordinary_bits[player])

    @staticmethod
    def _bitmap_points(board, bits):
        """按最低置位优先提取位图坐标；忽略当前已占点。"""
        out = []
        while bits:
            low = bits & -bits
            index = low.bit_length() - 1
            r, c = divmod(index, SIZE)
            if board[r][c] == EMPTY:
                out.append((r, c))
            bits ^= low
        return out

    def _gear_candidate_points(self, board, player):
        """取该方已有成五、VCF、双三位图的并集坐标，不引入持久缓存。"""
        prefix = 'b' if player == BLACK else 'w'
        bits = (self._tactical_bits[prefix + '_five']
                | self._tactical_bits[prefix + '_vcf']
                | self._tactical_bits[prefix + '_d33'])
        return self._bitmap_points(board, bits)

    def tactical_candidates(self, board, player, *, root=False):
        """顶层与深推共用的强制攻防优先级；返回 (原因, 带权候选)。

        按优先级逐档从位图取点；空位图跳过，命中有效档后不再提取低档。
        双方 VCF 档里的四三（d34）先过反四检测；被化解则从当前档移除，
        不改状态表。整档为空则继续检查后续档。判据见 _d34_is_defensible。
        仅真实决策根（root=True）在防守前查连续冲四证明。深推或根节点未证明时用E交C（非空），否则用D；无解仍返回原防守reason与空字典。"""
        mine, other = ('b', 'w') if player == BLACK else ('w', 'b')
        for owner, prefix, kind in (
                ('my', mine, 'five'), ('opp', other, 'five'),
                ('my', mine, 'vcf'), ('opp', other, 'vcf'),
                ('my', mine, 'd33'), ('opp', other, 'd33')):
            points = self._tactical_points(board, prefix + '_' + kind)
            if kind == 'vcf':
                points = [p for p in points
                          if not self._d34_is_defensible(board, *p, player if owner == 'my' else 3 - player)]
            if not points:
                continue
            if owner == 'my' or kind == 'five':
                return owner + '-' + kind, {p: 100.0 for p in points}
            # 只在原本进入 ECD 防守合并的两个入口尝试证明；证明不受常规深推预算限制。
            if root:
                proof = self._vcf_proof(board, player)
                if proof is not None:
                    return 'my-vcf-proof', {proof: 100.0}
            # E是各来源防点并集，D是交集。先找E中我方能成四的点；
            # 非空只展开E交C，否则只展开D。E外纯冲四不额外补入。
            defense = {}
            priority = {}
            common = None
            for r, col in points:
                local = self._defense_candidates(board, r, col, player=3-player, _priorities=priority)
                common = set(local) if common is None else common.intersection(local)
                for point, weight in local.items():
                    defense[point] = max(defense.get(point, 0), weight)
            my_state = self.sb if player == BLACK else self.sw
            counters = {point: weight for point, weight in defense.items()
                        if my_state[point[0]][point[1]] in FOUR_GRADES}
            selected = counters if counters else {
                point: weight for point, weight in defense.items() if point in common}
            # 保留reason：空字典表示本政策下防守无解，不是普通候选池为空。
            selected = dict(sorted(selected.items(), key=lambda item: priority.get(item[0], 2)))
            return owner + '-' + kind, selected
        return None, {}

    def _vcf_proof(self, board, player):
        """在真实双状态表上穷尽连续冲四路线；有证明时返回第一手，否则None。

        只在调用方已确认进入 opp-vcf/opp-d33 时使用。每个分支都同步模拟棋盘与
        Search 状态并 journal 回滚；memo 仅属于本次检测，日常无上限，比赛到结算时间放弃未完成的证明。
        """
        memo = {}

        def state_for(side):
            return self.sb if side == BLACK else self.sw

        def wins_now(side):
            """用当前真实状态表的成五点，并以临时落子核实连续五。"""
            state = state_for(side)
            found = []
            for r in range(SIZE):
                for c in range(SIZE):
                    if board[r][c] != EMPTY or state[r][c] != 0:
                        continue
                    board[r][c] = side
                    try:
                        if any(self._line_count(board, r, c, side, dr, dc) >= 5
                               for dr, dc in DIRECTIONS):
                            found.append((r, c))
                    finally:
                        board[r][c] = EMPTY
            return tuple(found)

        def play(r, c, side, visit):
            if board[r][c] != EMPTY:
                return False
            journal = {}
            board[r][c] = side
            try:
                self.on_move(board, r, c, side, journal=journal, record_history=False)
                return visit()
            finally:
                self.restore(journal)
                board[r][c] = EMPTY

        def solve_turn(side, required):
            # 每次进入时，攻方上次唯一成五点已被堵住。防方只能靠刚落下的堵子
            # 新增反四；有唯一反四则必须在同一格续冲，双成五点无法兼防。
            if len(required) > 1:
                return None
            key = (tuple(map(tuple, board)), side)
            if key in memo:
                return memo[key]
            opponent = 3 - side
            state = state_for(side)
            starts = required or ((r, c) for r in range(SIZE) for c in range(SIZE)
                                  if board[r][c] == EMPTY and state[r][c] in FOUR_GRADES)
            for r, c in starts:
                if self.vcf_deadline is not None and monotonic() >= self.vcf_deadline:
                    return None
                if state[r][c] not in FOUR_GRADES:
                    continue

                def after_attack():
                    # 若有待堵威胁，当前着已占其唯一成五点。攻方落子无法新增防方成五点。
                    endpoints = self._five_points(board, r, c, side)
                    if len(endpoints) != 1:
                        return bool(endpoints)
                    br, bc = endpoints[0]

                    def after_block():
                        counter = self._five_points(board, br, bc, opponent)
                        return solve_turn(side, counter) is not None

                    return play(br, bc, opponent, after_block)

                if play(r, c, side, after_attack):
                    memo[key] = (r, c)
                    return memo[key]
            memo[key] = None
            return None

        # ECD 之前已排除双方直接成五；独立调用时也保持相同优先级。
        immediate = wins_now(player)
        return immediate[0] if immediate else solve_turn(player, wins_now(3 - player))

    @staticmethod
    def _line_count(board, r, c, player, dr, dc):
        """落子点所在方向的连续同色总数。"""
        count = 1
        for sign in (-1, 1):
            rr, cc = r + sign * dr, c + sign * dc
            while in_board(rr, cc) and board[rr][cc] == player:
                count += 1
                rr += sign * dr
                cc += sign * dc
        return count

    def _defense_fallback(self, board, player, reason):
        """无共同防点时保留合法败势落子；不将该兜底重新送入搜索树。"""
        other = self.sw if player == BLACK else self.sb
        grades = (1, 2, 3) if reason == 'opp-vcf' else (4,)
        for r in range(SIZE):
            for c in range(SIZE):
                if board[r][c] == EMPTY and other[r][c] in grades:
                    return r, c
        return next(((r, c) for r in range(SIZE) for c in range(SIZE)
                     if board[r][c] == EMPTY), None)

    # ---------- 四三「反四」特例（状态表不动，只降本次决策身份） ----------

    def _d34_is_defensible(self, board, r, c, player):
        """四三（d34）能否被对手的"反四"防住。

        对手堵住唯一成五点时，反活四或双四直接夺先。反单冲四还有一手必应，
        该应手能立即成五或再造两个成五点时，原进攻方仍能续杀。
        棋盘在 finally 恢复，棋型状态表全程不写。"""
        my_state = self.sw if player == WHITE else self.sb
        if my_state[r][c] != 3:
            return False
        board[r][c] = player
        try:
            five_pts = self._five_points(board, r, c, player)
            if len(five_pts) != 1:
                return False
            xr, xc = five_pts[0]
            defender = 3 - player
            grade = self._eval(board, xr, xc, defender)
            if grade == 0:
                return True
            if grade not in FOUR_GRADES:
                return False
            board[xr][xc] = defender
            try:
                counter_points = self._five_points(board, xr, xc, defender)
                if len(counter_points) != 1:
                    return len(counter_points) > 1
                rr, cc = counter_points[0]
                return self._eval(board, rr, cc, player) not in (0, 1, 2)
            finally:
                board[xr][xc] = EMPTY
        finally:
            board[r][c] = EMPTY

    @staticmethod
    def _five_points(board, r, c, player, *, directions=DIRECTIONS):
        """(r,c) 已落 player 子后，能补成五的空点（= 本手"四"的成五点）。

        以 (r,c) 为基准枚举 4 个方向所有含它的 5 连窗口：窗口内 4 己方 + 1 空，
        该空位即成五点。返回去重列表；长度 ≥2 表示活四或双眠四（对手一手堵不完）。"""
        out = []
        for dr, dc in directions:
            for start in range(-4, 1):
                cells = [(r + dr * (start + k), c + dc * (start + k)) for k in range(5)]
                if any(not in_board(x, y) for x, y in cells):
                    continue
                vals = [board[x][y] for x, y in cells]
                if vals.count(player) == 4 and vals.count(EMPTY) == 1:
                    point = cells[vals.index(EMPTY)]
                    if point not in out:
                        out.append(point)
        return out

    @staticmethod
    def _ordered_defenses(points, priority, merged):
        """来源顺序：复合杀中心0、跳型中缝1、活三端点等2；权重原样保留。"""
        if merged is not None:
            for point in points:
                merged[point] = min(merged.get(point, 2), priority.get(point, 2))
        return dict(sorted(points.items(), key=lambda item: priority.get(item[0], 2)))

    def _defense_candidates(self, board, r, c, is_kill=True, player=BLACK, *, _priorities=None):
        """防守候选（带权重）——模拟落子反推必杀点 (r,c) 的堵法。
        player 指定“被模拟落子的一方”（即对方威胁方）：
          - 白方防守黑方威胁时 player=BLACK（默认，保持旧行为）
          - 黑方防守白方威胁时 player=WHITE（机机对战对称）
        1. 临时模拟 player 落 (r,c)，analyze_point 得各方向棋型记录
        2. 中心 (r,c) = 100 分（is_kill=True，占掉落点即破坏杀型）或 60 分（活三）
        3. 对必杀级记录（LIVE4/SLEEP4/LIVE3）的每条线，按 l_edge/r_edge
           提取合法线端空位（类型 1/3/4/5，包含距离为 1 的近端）作为端点候选 = 80 分
           （is_kill）或 60 分；再按 gap_location 提取缝（两个 player 子之间的空位，
           xx_xx 中间格）作为候选，同样 = 80/60 分。数据与 scan_two 一致。
        4. 必杀来源的端点/缝须模拟防守后削弱该来源，或本身形成冲四反击；
           不按距离排除近端，也不把跳冲四的无效外端当作免费防点。
        返回 {(r, c): score}（score 用于深度推演的温度分配/排序）。
        """
        center_w = 100.0 if is_kill else 60.0
        end_w = 80.0 if is_kill else 60.0
        pts = {(r, c): center_w}
        priority = {(r, c): 2}
        board[r][c] = player
        try:
            recs = self.pattern.analyze_point(board, r, c, player)
            for rec in recs:
                parent = rec['parent']
                if parent not in ('LIVE4', 'SLEEP4', 'LIVE3'):
                    continue
                dr, dc = rec['dir']
                # ① 端点提取：每条线取两端空位，l_edge 用负方向(减)、r_edge 用正方向(加)，
                #    距离 d 与方向 (dr,dc) 结合得端空位坐标。
                #    d=1 仍是有效近端：例如假设 I8 成 I8-I10 活三，I7 与 I11 都可封端。
                #    只按端类型、边界与空位筛选，不能因近端紧邻假设落点就排除。
                #    端类型与 pattern._classify 的 OPEN_END 一致 (1,3,4,5)
                #    1=活(__) 3=半活(_|) 4=断裂端(第二个_x) 5=延伸端(__x)
                for (d, t), sign in ((rec['l_edge'], -1), (rec['r_edge'], +1)):
                    if t not in (1, 3, 4, 5):
                        continue
                    pr, pc = r + sign * d * dr, c + sign * d * dc   # 该端空位（紧贴段外）
                    if 0 <= pr < SIZE and 0 <= pc < SIZE and board[pr][pc] == EMPTY:
                        pts[(pr, pc)] = end_w
                        priority.setdefault((pr, pc), 2)
                if parent == 'LIVE3' and not rec['gap_location']:
                    # 半活端只能留作活四的成五点。封住另一侧第二空也能阻止成活四。
                    left, right = rec['l_edge'], rec['r_edge']
                    for (d, t), (_, other), sign in ((left, right, -1), (right, left, 1)):
                        if other == 3 and t in (1, 5):
                            pr, pc = r + sign * (d + 1) * dr, c + sign * (d + 1) * dc
                            if in_board(pr, pc) and board[pr][pc] == EMPTY:
                                pts[(pr, pc)] = end_w
                                priority.setdefault((pr, pc), 2)
                # ② gap 提取：缝 = 两个 player 子之间的空位（xx_xx 的中间格）。
                #    gap_location = 缝到基子的距离（0 = 无缝）。左右两侧都试，
                #    验证缝两侧紧邻格都是 player 子才确认是真缝（兼容双缝拆分的记录）。
                #    注意：模拟落子在扫描期间必须保留在棋盘上，否则紧贴威胁点的缝
                #    会把威胁点自身误判成空位而漏掉（F9/G9 类型防守点）。
                gl = rec.get('gap_location') or 0
                if gl:
                    for sign in (-1, 1):
                        pr, pc = r + sign * gl * dr, c + sign * gl * dc
                        if not (0 <= pr < SIZE and 0 <= pc < SIZE) or board[pr][pc] != EMPTY:
                            continue
                        lr, lc = r + sign * (gl - 1) * dr, c + sign * (gl - 1) * dc
                        rr2, rc2 = r + sign * (gl + 1) * dr, c + sign * (gl + 1) * dc
                        if (0 <= lr < SIZE and 0 <= lc < SIZE and board[lr][lc] == player
                                and 0 <= rr2 < SIZE and 0 <= rc2 < SIZE and board[rr2][rc2] == player):
                            pts[(pr, pc)] = end_w
                            priority[(pr, pc)] = min(priority.get((pr, pc), 2), 1)
        finally:
            board[r][c] = EMPTY
        # 只约束实际必杀来源；单活三等几何查询保留原候选含义。
        source_grade = self._eval(board, r, c, player) if is_kill else 17
        if source_grade in (2, 3, 4):
            priority[(r, c)] = 0
        if source_grade not in (1, 2, 3, 4):
            return self._ordered_defenses(pts, priority, _priorities)
        was_defensible = (source_grade == 3
                          and self._d34_is_defensible(board, r, c, player))
        defender = 3 - player
        valid = {(r, c): center_w}
        for (pr, pc), weight in pts.items():
            if (pr, pc) == (r, c):
                continue
            board[pr][pc] = defender
            try:
                after_grade = self._eval(board, r, c, player)
                weakened = after_grade > source_grade
                if (not weakened and source_grade == after_grade == 3
                        and not was_defensible):
                    weakened = self._d34_is_defensible(board, r, c, player)
            finally:
                board[pr][pc] = EMPTY
            # 防点可以是本方低档点；但原杀型完全未变时，至少要有冲四反击。
            if weakened or self._eval(board, pr, pc, defender) in FOUR_GRADES:
                valid[(pr, pc)] = weight
        return self._ordered_defenses(valid, priority, _priorities)

    # ---------- 子类排序键与评分 ----------

    def _decision_subclass(self, board, r, c, player, grade):
        if grade == 3 and self._d34_is_defensible(board, r, c, player):
            # 受反四限制的活三按 B 计；原冲四仍计入普通候选及叶子估值。
            levels = self._direction_levels[player][r * SIZE + c]
            return 8 - sum(level in (3, 4) for level in levels)
        return grade

    @staticmethod
    def _threat_score(subclass):
        """棋型基础分：查 TYPE_SCORE 表（a2/a1/b 系），未列返回 0。
        用于候选点综合分（无必杀时平滑加权选点）。"""
        return TYPE_SCORE.get(subclass, 0)

    @staticmethod
    def _poten_key(subclass):
        """潜力 4 子类排序：b 越多越强（b_bbb > b_bbc > b_bcc > b_ccc）。
        编号 13-16，b 数 = 16 - subclass（bbb=3 ... ccc=0）"""
        return (16 - subclass,)

    def _proximity(self, board, r, c, player):
        """邻近度（单口径）：周围 2 格内 player 棋子的 距离衰减 × 方向价值 加权和。
        距离：紧贴(1格)×1.0、隔格(2格)×0.5；方向：同线可连×2.0、异线×0.5。
        值越大 = 该点越贴近己方棋群（布局连贯性）。"""
        if (PROX_DIST_W == _DEFAULT_PROX_DIST_W and
                PROX_DIR_W == _DEFAULT_PROX_DIR_W):
            return self._proximity_tables[player][r * SIZE + c]
        return self._proximity_scan(board, r, c, player)

    @staticmethod
    def _proximity_scan(board, r, c, player):
        """独立逐格参考实现；默认配置查表，调参配置精确回退到此处。"""
        score = 0
        for dr in range(-2, 3):
            for dc in range(-2, 3):
                if dr == 0 and dc == 0:
                    continue
                rr, cc = r + dr, c + dc
                if not (0 <= rr < SIZE and 0 <= cc < SIZE) or board[rr][cc] != player:
                    continue
                dist = max(abs(dr), abs(dc))          # 切比雪夫距离
                w_dist = PROX_DIST_W.get(dist, 0.5)
                on_line = (dr == 0 or dc == 0 or abs(dr) == abs(dc))
                w_dir = PROX_DIR_W['line'] if on_line else PROX_DIR_W['other']
                score += w_dist * w_dir
        return score

    def _neighbor_score(self, board, r, c, player, mode):
        """邻近度综合 = 自家邻近×w_self + 对家邻近×w_opp。
        mode 决定权重：'attack'(110,-10) 纯攻自家优先/对家为负；
        'defend'(30,70) 纯防对家优先；'dual'(60,40) 攻防一体自家略高。"""
        w_self, w_opp = NEIGHBOR_W[mode]
        self_cnt = self._proximity(board, r, c, player)
        opp_cnt = self._proximity(board, r, c, 3 - player)
        return self_cnt * w_self + opp_cnt * w_opp

    def _dual_score(self, board, r, c):
        """攻防一体加分：黑白双方该点【都是威胁(1)】→ +DUAL_BONUS，否则 0。
        单侧威胁(1)+另一侧潜力(2) 不算攻防一体（12 不算）。"""
        w = SUBCLASS_PARENT[self.sw[r][c]] == THREAT
        b = SUBCLASS_PARENT[self.sb[r][c]] == THREAT
        return DUAL_BONUS if (w and b) else 0.0

    def _candidate_score(self, board, r, c, player, mode,
                         decision_subclass=None, dual_score=None):
        """谱着、合法兜底和显式配额工具沿用的旧综合分，标准化到满分 100：
        分 = (棋型分 + 邻近归一×30 + 攻防一体) / 260 × 100
        棋型分覆盖威胁(1)与潜力(2)（无必杀时布局点也可入选）。
        三参数平滑融合：威胁为主，邻近/攻防作为加分，避免"只有威胁定生死"的暴力分层。
        decision_subclass 与 dual_score 可由调用方直接传入；None 表示旧调用
        方未提供缓存值（0 是有效子类或分值）。默认邻近权重用表查询；仅参数
        字典与独立默认副本相等时启用，原地调参会精确回退扫描。
        注：已回退"查表颜色与邻近视角分离"的修改（该修改导致引擎执黑时防守
        名额不足、黑白失衡、GA 参数寻优失效；原逻辑黑白均衡）。"""
        state = self.sw if player == WHITE else self.sb
        if decision_subclass is None:
            grade = self._decision_subclass(board, r, c, player, state[r][c])
        else:
            grade = decision_subclass
        dual = (self._dual_score(board, r, c) if dual_score is None
                else dual_score)
        type_score = TYPE_SCORE.get(grade, 0.0)
        neighbor = (self._neighbor_score(board, r, c, player, mode) / NEIGHBOR_NORM) * W_NEIGHBOR
        return (type_score + neighbor + dual) / SCORE_MAX * 100.0

    # ---------- 动态攻防配比 ----------

    def _gear_context(self):
        """同盘面不同历史进度会产生不同候选；黑白由同一份状态对称派生。"""
        return (self.gear[BLACK], self.gear[WHITE],
                self.gear_progress[BLACK], self.gear_progress[WHITE])

    def _advance_gear_progress(self, player, points):
        """制造威胁者向进攻档推进；满100切档留余数，边界不囤同向积分。"""
        gear = self.gear[player]
        progress = self.gear_progress[player] + points
        while progress >= GEAR_PROGRESS_LIMIT and gear < 5:
            progress -= GEAR_PROGRESS_LIMIT
            gear += 1
        while progress <= -GEAR_PROGRESS_LIMIT and gear > 1:
            progress += GEAR_PROGRESS_LIMIT
            gear -= 1
        if gear == 5 and progress > 0 or gear == 1 and progress < 0:
            progress = 0
        self.gear[player], self.gear[3-player] = gear, 6-gear
        self.gear_progress[player], self.gear_progress[3-player] = progress, -progress

    def _gear_line_support(self, board, r, c, player, axis, parent):
        """用同一批实际棋子标识同线威胁，不把活三两端计成两份。"""
        dr, dc = DIRECTIONS[axis]
        board[r][c] = player
        try:
            records = self.pattern.analyze_direction(board, r, c, player, dr, dc)
            supports = []
            for rec in records:
                if rec['parent'] != parent:
                    continue
                stones = tuple((r+k*dr, c+k*dc)
                    for k in range(-rec['l_edge'][0]+1, rec['r_edge'][0])
                    if k and in_board(r+k*dr, c+k*dc)
                    and board[r+k*dr][c+k*dc] == player)
                if stones:
                    supports.append((axis, stones))
            return supports
        finally:
            board[r][c] = EMPTY

    def _gear_threats(self, board, player):
        """仅提取0..4档新威胁身份；不改战术候选或五态。

        单线按方向/实际支撑子去重，复合按中心计一次并吸收其组成线。
        已有活四/成五不累计；复合中心只是潜在杀势，不冒充硬胜证明。
        """
        state = self.sb if player == BLACK else self.sw
        singles, compounds, covered = {}, {}, set()
        for r, c in self._gear_candidate_points(board, player):
            grade = state[r][c]
            if grade not in GEAR_THREAT_POINTS:
                continue
            levels = self._direction_levels[player][r*SIZE+c]
            if grade in (0, 1):
                level, parent = (0, 'FIVE') if grade == 0 else (1, 'LIVE4')
                for axis, value in enumerate(levels):
                    if value != level:
                        continue
                    for line in self._gear_line_support(board, r, c, player, axis, parent):
                        if len(line[1]) == (4 if grade == 0 else 3):
                            singles.setdefault((grade, line), set()).add((r, c))
            else:
                parts = set()
                for axis, value in enumerate(levels):
                    if value in (2, 3, DIR_DOUBLE_FOUR):
                        parent = 'LIVE3' if value == 3 else 'SLEEP4'
                        parts.update(self._gear_line_support(board, r, c, player, axis, parent))
                compounds[(grade, r, c)] = GEAR_THREAT_POINTS[grade]
                covered.update(parts)
        events = dict(compounds)
        for (grade, line), points in singles.items():
            # 同一组四子有两个成五端点即已有活四，不参与档位进度。
            if grade == 0 and len(points) >= 2 or line in covered:
                continue
            events[(grade, line)] = GEAR_THREAT_POINTS[grade]
        return events

    def _record_gear_threats(self, board, mover):
        current = {p: self._gear_threats(board, p) for p in (BLACK, WHITE)}
        # 只奖励本手主动形成的新增威胁；持续存在、对方自己放弃防守不追补。
        points = sum(value for key, value in current[mover].items()
                     if key not in self._gear_active[mover])
        self._advance_gear_progress(mover, points)
        self._gear_active = {p: frozenset(events) for p, events in current.items()}

    def _ordinary_gear(self, player):
        return self.gear[player] if GEAR_ENABLED else DEFAULT_GEAR

    # ---------- 候选等效去重（对称点/同型点合并，防止同类型点占满名额） ----------

    def _board_symmetries(self, board):
        """返回保持当前局面不变的 D4 变换列表（恒等+3旋转+4镜像）。
        局面在某变换 f 下不变 → 互为 f 镜像的两个候选点完全等效。
        board须与当前Search状态同步；该热路径直接读取增量不匹配计数。"""
        syms = [ident]
        slots = (0, 1, 0, 2, 3, 4, 5)
        for transform, slot in zip(_SYMMETRY_TRANSFORMS[1:], slots):
            if self._symmetry_mismatches[slot] == 0:
                syms.append(transform)
        return syms

    def _pattern_sig(self, board, r, c, player):
        """候选点 (r,c) 落子后的方向无关棋型签名（等效点近似检测）。
        签名 = 4 方向棋型记录的排序元组（去掉方向），同签名视为近似等效。"""
        board[r][c] = player
        try:
            recs = self.pattern.analyze_point(board, r, c, player)
        finally:
            board[r][c] = EMPTY
        sig = []
        for rec in recs:
            sig.append((rec['parent'], rec['stones'], rec['gap_location'],
                        rec['l_edge'][0], rec['l_edge'][1],
                        rec['r_edge'][0], rec['r_edge'][1]))
        return tuple(sorted(sig))

    def _dedup_sig(self, board, syms, r, c, player):
        """候选等效签名：
        - 局面有对称性（syms>1）→ 对称轨道（严格等效）；
        - 非对称局面 → 棋型签名（近似等效：落子后棋型相同归一类）。"""
        if len(syms) > 1:
            orbit = tuple(sorted(set(f(r, c) for f in syms)))
            return ('sym', orbit)
        return ('pat', self._pattern_sig(board, r, c, player))

    def _cached_dedup_sig(self, board, syms, r, c, player, cache):
        """仅复用同一轮、同一盘面的同点同色签名，不记录是否已入选。"""
        if cache is None:
            return self._dedup_sig(board, syms, r, c, player)
        key = (r, c, player)
        if key not in cache:
            cache[key] = self._dedup_sig(board, syms, r, c, player)
        return cache[key]

    def _ordinary_candidates(self, board, player=WHITE, with_score=False):
        """普通候选按五档叫权，强侧签名去重，根层/递归最多4点。"""
        from .ordinary_selector import select_candidates
        points = select_candidates(self, board, player)
        return points if with_score else [point[:2] for point in points]

    def _fallback_by_count(self, board, attack_n, defend_n, player=WHITE, with_score=False,
                           *, prescored=None, symmetries=None, dedup_cache=None):
        """按明确攻防名额生成候选；签名字典仅由同盘面的普通精筛传入。

        独立调用无需传字典，评分、去重、顺序和权重语义不变。
        """
        syms = self._board_symmetries(board) if symmetries is None else symmetries
        def top_pts(state, player, n, mode, exclude=()):
            if n <= 0:
                return []
            if prescored is not None:
                # 本轮分数字典按降序插入，同分维持行优先。降级四三只参与精筛，
                # 原生五档仍按原始子类过滤，防守侧还要排除已选进攻点。
                ranked = prescored[player].items()
            else:
                ranked = []
                for r in range(SIZE):
                    for c in range(SIZE):
                        if (board[r][c] != EMPTY or (r, c) in exclude
                                or SUBCLASS_PARENT[state[r][c]] not in (THREAT, POTEN)):
                            continue
                        m = 'dual' if self._dual_score(board, r, c) > 0 else mode
                        ranked.append(((r, c), self._candidate_score(board, r, c, player, m)))
                ranked.sort(key=lambda item: item[1], reverse=True)
            # 等效去重：对称轨道（严格）/棋型签名（近似），每类取最高分代表，
            # 防止同类型点（对称镜像/同棋型近邻）占满名额、漏掉其他类型。
            chosen = []
            seen = set()
            for p, score in ranked:
                if prescored is not None and (p in exclude or
                        SUBCLASS_PARENT[state[p[0]][p[1]]] not in (THREAT, POTEN)):
                    continue
                sig = self._cached_dedup_sig(board, syms, *p, player, dedup_cache)
                if sig in seen:
                    continue
                seen.add(sig)
                if with_score:
                    chosen.append((p[0], p[1], score))
                else:
                    chosen.append(p)
                if len(chosen) >= n:
                    break
            return chosen
        if player == WHITE:
            attack_state, attack_player = self.sw, WHITE
            defend_state, defend_player = self.sb, BLACK
        else:
            attack_state, attack_player = self.sb, BLACK
            defend_state, defend_player = self.sw, WHITE
        # 攻防模式按“列表语义”显式区分，黑白对称：
        #   attack 列表用 attack 权重（自家棋型/连线优先，压对方 -10）；
        #   defense 列表用 defend 权重（对方威胁分 + 靠近己方防守子）。
        # 旧实现按 player==WHITE 硬编码模式，导致黑方进攻候选被当防守评分，
        # 机机/黑方对局不主动造威胁；这里修正为按列表语义传参。
        attack = top_pts(attack_state, attack_player, attack_n, 'attack')
        used = set(p[:2] for p in attack)
        defend = top_pts(defend_state, defend_player, defend_n, 'defend', exclude=used)
        return attack + defend

    # ---------- 状态描述 ----------

    def describe(self, board):
        """当前棋盘的黑白威胁分布概览（调试/对局展示用）：
        分别统计黑表 sb、白表 sw，按父类聚合空位点并附子类名：
          必杀(KILL) / 威胁(THREAT) / 潜力(POTEN)（无用不列出）
        每类最多列出前 10 个（超出加 ' ...'），坐标显示为字母列+数字行（如 H8）。"""
        def collect(state):
            d = {KILL: [], THREAT: [], POTEN: []}
            for r in range(SIZE):
                for c in range(SIZE):
                    if board[r][c] == EMPTY:
                        parent = SUBCLASS_PARENT[state[r][c]]
                        if parent in d:
                            d[parent].append((r, c, SUBCLASS_NAMES[state[r][c]]))
            return d
        def fmt(lst, n=10):
            if not lst:
                return '无'
            s = ', '.join('%s%d(%s)' % ('ABCDEFGHIJKLMNO'[c], r + 1, name) for r, c, name in lst[:n])
            return s + (' ...' if len(lst) > n else '')
        db, dw = collect(self.sb), collect(self.sw)
        lines = []
        lines.append('黑表：必杀=%s | 威胁=%s | 潜力=%s' % (fmt(db[KILL]), fmt(db[THREAT]), fmt(db[POTEN])))
        lines.append('白表：必杀=%s | 威胁=%s | 潜力=%s' % (fmt(dw[KILL]), fmt(dw[THREAT]), fmt(dw[POTEN])))
        return '\n'.join(lines)
