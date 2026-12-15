// gomoku-service 独立进程入口：只做 stdin/stdout 的单行 JSON 转发。
// 不包含任何选点、棋规或会话逻辑，统一调用 gomoku::handle_json。
#include "bridge.hpp"

#include <iostream>
#include <string>

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        bool blank = true;
        for (const char ch : line) {
            if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') {
                blank = false;
                break;
            }
        }
        if (blank) continue;
        const std::string response = gomoku::handle_json(line);
        std::cout << response << '\n';
        std::cout.flush();
        if (!std::cout) return 1;
    }
    return 0;
}
