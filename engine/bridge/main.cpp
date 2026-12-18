// gomoku-service 独立进程入口：只做 stdin/stdout 的单行 JSON 转发。
// 不包含任何选点、棋规或会话逻辑，统一调用 gomoku::handle_json。
#include "bridge.hpp"

#include <iostream>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <string>

int main() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<std::function<std::string()>> pending;
    bool done = false;
    // Keep reading control requests during a search. The worker alone writes
    // stdout, so existing clients still see exactly one reply per line, FIFO.
    std::thread worker([&] {
        for (;;) {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return done || !pending.empty(); });
            if (pending.empty()) return;
            auto task = std::move(pending.front());
            pending.pop_front();
            lock.unlock();
            changed.notify_one();
            std::cout << task() << '\n' << std::flush;
        }
    });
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
        auto task = gomoku::prepare_request(line);
        std::unique_lock lock(mutex);
        changed.wait(lock, [&] { return pending.size() < 128; });
        pending.push_back(std::move(task));
        lock.unlock();
        changed.notify_one();
    }
    {
        std::lock_guard lock(mutex);
        done = true;
    }
    changed.notify_one();
    worker.join();
    return std::cout ? 0 : 1;
}
