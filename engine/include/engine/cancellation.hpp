#pragma once

#include <atomic>
#include <exception>

namespace gomoku {

struct SearchCancelled final : std::exception {
    const char* what() const noexcept override { return "search cancelled"; }
};

// Each analysis is synchronous on one worker. Only the flag crosses threads.
class SearchCancellation {
    inline static thread_local const std::atomic_bool* current_ = nullptr;
    const std::atomic_bool* previous_;
public:
    explicit SearchCancellation(const std::atomic_bool& flag) noexcept
        : previous_(current_) { current_ = &flag; }
    SearchCancellation(const SearchCancellation&) = delete;
    SearchCancellation& operator=(const SearchCancellation&) = delete;
    ~SearchCancellation() { current_ = previous_; }
    static void check() {
        if (current_ && current_->load(std::memory_order_relaxed)) throw SearchCancelled{};
    }
};

} // namespace gomoku
