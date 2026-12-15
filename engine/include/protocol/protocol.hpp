#pragma once

#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace gomoku {

struct ProtocolOptions {
    bool competition = false;
    std::optional<double> temperature;  // 未指定时使用 Engine 的默认冷温。
};

inline constexpr std::string_view PROTOCOL_ABOUT =
    R"(name="QifengXiaojing", version="1.17.0", author="tianhuofeidou", country="CHN")";

class Brain {
public:
    explicit Brain(ProtocolOptions options = {});
    ~Brain();

    Brain(const Brain&) = delete;
    Brain& operator=(const Brain&) = delete;

    // START/RESTART 新局；保留配置及 INFO 时限设置，清除 time_left。
    void reset();
    // 无回复为 nullopt；END 返回内部标记 __END__，不应发送给管理器。
    // BOARD 正文由 read_board 处理，不能逐行传给 handle。
    std::optional<std::string> handle(std::string_view line);
    std::optional<std::string> read_board(std::istream& input);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// 读取到 END/EOF 返回 0；一行一回复并立即 flush。
int run_protocol(std::istream& input, std::ostream& output,
                 ProtocolOptions options = {});

// argv 不含程序名；错误/帮助分别输出到 diagnostics/output。
int protocol_main(int argc, const char* const* argv, std::istream& input,
                  std::ostream& output, std::ostream& diagnostics);

}  // namespace gomoku
