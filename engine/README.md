# C++ v1.17.0 集成层

本目录（`engine/`）包含统一 CMake 集成、11 个模块源码与测试、确定性 Python 参考夹具生成脚本、
跨模块差分驱动、Gomocup 协议冒烟脚本和模块编译测试。迁移自 `cpp/`，旧目录保持原样。

## 布局

- `engine/include/types.hpp`、`engine/include/<module>/<module>.hpp`：保持原 `#include` 相对布局。
- `engine/src/<module>/<module>.cpp`：模块实现。
- `engine/tools/generate_book_data.py` 只从旧 Python 的 `gomoku/core/opening_book_*.py`
  读取纯数据并生成 `engine/data/book/book_data.inc`，支持 `--check`。
- `protocol/main.cpp`：`pbrain-gomoku` 协议入口。
- `tests/unit/`：模块测试；`tests/differential/`：差分驱动与夹具生成；
  `tests/regression/`：协议冒烟脚本。
- `engine/bridge/`：预留给 bridge 分工；根 CMake 仅在该目录存在 `CMakeLists.txt` 时条件引入。

## 通用命令（在仓库根执行）

```text
python -B -X utf8 engine/tools/generate_book_data.py --check
cmake -S . -B <build-dir> -DCMAKE_BUILD_TYPE=Release
cmake --build <build-dir> --parallel 2
ctest --test-dir <build-dir> --output-on-failure -j 1 --timeout 120
```

`GOMOKU_PYTHON` 可显式指定 Python 3 解释器，未指定时由 CMake 自动探测。
差分默认使用旧 Python 参考实现；若旧实现位于 `legacy/python/` 会自动识别，也可通过
`GOMOKU_PYTHON_REFERENCE_ROOT` 指定参考根目录。测试阶段不联网、不进行对战、不启动 GUI。

- `pbrain-gomoku` 为真实 Gomocup/Piskvork 管道协议可执行程序；`protocol_test`
  覆盖内嵌协议状态机，`protocol_smoke` 通过独立 Python 子进程做外部管道冒烟。
- 模块测试覆盖 `utils`、`pattern`、`state`、`tactical`、`ordinary`、`backprop`、
  `leaf`、`book`、`tree`、`engine`、`protocol`，断言在 Release 下仍通过 `-UNDEBUG`
  保持启用。
- `differential` 比较旧 Python v1.17.0 参考输出与 C++ 实现的局面/状态表、战术与普通
  候选权重、叶子静态评分、五态聚合、冷热公式、比赛时钟、协议握手、开局落点、
  Engine 落点以及模拟回滚；墙钟耗时只记录，不作为算法等价结论。
