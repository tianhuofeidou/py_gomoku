#pragma once

#include <string>
#include <functional>

namespace gomoku {

// 统一客户端桥接入口：一次调用处理一条单行 UTF-8 JSON 请求，返回单行 JSON 响应。
// 会话由请求中的 "session" 字段隔离；所有算法决策委托 gomoku_core 的 Engine。
// 协议 op：reset / move / analyze / undo / rebuild / close / cancel。
// analyze 只计算候选，不修改真实棋盘与真实着法；实际落子统一发送 move。
std::string handle_json(const std::string& request);

// Register cancellation on arrival, before waiting for a worker. Execute
// returned requests once in input order on the line protocol.
std::function<std::string()> prepare_request(const std::string& request);

}  // namespace gomoku
