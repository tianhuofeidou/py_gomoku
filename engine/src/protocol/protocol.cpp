#include "protocol/protocol.hpp"

#include "engine/engine.hpp"
#include "types.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gomoku {
namespace {

bool is_space_char(const char ch) {
    return std::isspace(static_cast<unsigned char>(ch)) != 0;
}

std::string trim_copy(const std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && is_space_char(text[begin])) ++begin;
    while (end > begin && is_space_char(text[end - 1])) --end;
    return std::string(text.substr(begin, end - begin));
}

std::vector<std::string> split_whitespace(const std::string_view text) {
    std::vector<std::string> parts;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && is_space_char(text[i])) ++i;
        if (i >= text.size()) break;
        const std::size_t start = i;
        while (i < text.size() && !is_space_char(text[i])) ++i;
        parts.emplace_back(text.substr(start, i - start));
    }
    return parts;
}

std::vector<std::string> split_char(const std::string_view text, const char delim) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (true) {
        const std::size_t pos = text.find(delim, start);
        if (pos == std::string_view::npos) {
            parts.emplace_back(text.substr(start));
            break;
        }
        parts.emplace_back(text.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

std::string upper_ascii(const std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return out;
}

std::string lower_ascii(const std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

// 严格解析协议整数（允许首尾空白与正负号），不接受尾随字符。
bool parse_integer(const std::string_view text, long long& out) {
    const std::string token = trim_copy(text);
    if (token.empty()) return false;
    std::size_t pos = 0;
    bool negative = false;
    if (token[pos] == '+' || token[pos] == '-') {
        negative = token[pos] == '-';
        ++pos;
        if (pos >= token.size()) return false;
    }
    const unsigned long long limit = negative
        ? (static_cast<unsigned long long>(std::numeric_limits<long long>::max()) + 1ULL)
        : static_cast<unsigned long long>(std::numeric_limits<long long>::max());
    unsigned long long value = 0;
    for (; pos < token.size(); ++pos) {
        const unsigned char ch = static_cast<unsigned char>(token[pos]);
        if (ch < static_cast<unsigned char>('0') || ch > static_cast<unsigned char>('9')) {
            return false;
        }
        const unsigned long long digit = static_cast<unsigned long long>(ch - '0');
        if (value > (limit - digit) / 10ULL) return false;
        value = value * 10ULL + digit;
    }
    if (negative) {
        if (value == static_cast<unsigned long long>(std::numeric_limits<long long>::max()) + 1ULL) {
            out = std::numeric_limits<long long>::min();
        } else {
            out = -static_cast<long long>(value);
        }
    } else {
        out = static_cast<long long>(value);
    }
    return true;
}

bool parse_double_arg(const std::string& text, double& out) {
    if (text.empty()) return false;
    const char* begin = text.c_str();
    char* end = nullptr;
    const double value = std::strtod(begin, &end);
    if (end == begin) return false;
    while (*end != '\0' && is_space_char(*end)) ++end;
    if (*end != '\0') return false;
    out = value;
    return true;
}

// Python 文本流 readline() 语义：末行无换行也算一行；"\n" 是空行；EOF 返回 false。
bool read_line(std::istream& input, std::string& line) {
    line.clear();
    bool got_any = false;
    while (true) {
        const std::istream::int_type value = input.get();
        if (value == std::istream::traits_type::eof()) {
            return got_any;
        }
        got_any = true;
        const char ch = static_cast<char>(value);
        if (ch == '\n') return true;
        line.push_back(ch);
    }
}

Point fallback_legal_move(const Board& board) {
    // 对应 service.ai_move：核心无落点时先取天元，已占则按行优先取首个空位。
    if (board[7][7] == EMPTY) return Point{7, 7};
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] == EMPTY) return Point{r, c};
        }
    }
    return Point{-1, -1};
}

std::unique_ptr<Engine> create_engine(const ProtocolOptions& options) {
    auto engine = std::make_unique<Engine>();
    engine->set_competition(options.competition);
    if (options.temperature.has_value()) {
        engine->set_temperature(*options.temperature);
    }
    return engine;
}

bool has_empty_cell(const Board& board) {
    for (const auto& row : board) {
        for (const int cell : row) {
            if (cell == EMPTY) return true;
        }
    }
    return false;
}

}  // namespace

struct Brain::Impl {
    struct RawStone {
        long long x = 0;
        long long y = 0;
        int field = 0;
    };

    explicit Impl(ProtocolOptions opts) : options(std::move(opts)) {}

    ProtocolOptions options;
    std::optional<long long> time_left;
    std::unique_ptr<Engine> engine;
    std::optional<Board> board;
    std::vector<EngineMove> moves;
    int my_color = EMPTY;
    long long timeout_turn = 30000;
    long long timeout_match = 0;
    long long max_memory = 0;

    void reset() {
        time_left.reset();
        // 新局重建 Engine：由 Engine 构造抽取新的开局方向，配置随后显式恢复。
        engine = create_engine(options);
        board = Board{};
        moves.clear();
        my_color = EMPTY;
    }

    bool sync_move(const int r, const int c, const int player) {
        if (!board.has_value()) return false;
        if (r < 0 || r >= SIZE || c < 0 || c >= SIZE) return false;
        if ((*board)[r][c] != EMPTY) return false;
        (*board)[r][c] = player;
        if (engine) {
            engine->on_move(*board, r, c, player);
        }
        moves.push_back(EngineMove{r, c, player});
        return true;
    }

    int turn_color() const {
        return moves.size() % 2 == 0 ? BLACK : WHITE;
    }

    std::optional<std::string> pick() {
        if (my_color == EMPTY) {
            my_color = turn_color();
        }
        const int player = my_color;
        if ((player != BLACK && player != WHITE) || turn_color() != player) {
            // 局面轮次与我方颜色不符：按规范回 ERROR，绝不抛异常打死进程。
            return std::nullopt;
        }
        if (!engine || !board.has_value()) {
            return std::nullopt;
        }
        if (!has_empty_cell(*board)) {
            return std::nullopt;
        }

        const auto started_at = std::chrono::steady_clock::now();
        const double started = std::chrono::duration<double>(started_at.time_since_epoch()).count();
        long long limit_ms = timeout_turn > 0 ? timeout_turn : 30000;
        if (time_left.has_value()) {
            const auto remaining = std::max(0LL, *time_left);
            limit_ms = std::min(limit_ms, remaining);
        }
        Point move = engine->compute_move(*board, player, started,
                                          static_cast<double>(limit_ms) / 1000.0);
        if (move.first == -1 && move.second == -1) {
            // 等价 service.ai_move 的兼容兜底，不复制任何搜索/选点逻辑。
            move = fallback_legal_move(*board);
        }
        if (move.first < 0 || move.first >= SIZE || move.second < 0 || move.second >= SIZE) {
            return std::nullopt;
        }
        if ((*board)[move.first][move.second] != EMPTY) {
            return std::nullopt;
        }
        if (!sync_move(move.first, move.second, player)) {
            return std::nullopt;
        }
        // 内核 (r, c) → 协议 (X, Y) = (c, r)。
        return std::to_string(move.second) + "," + std::to_string(move.first);
    }

    void handle_info(const std::vector<std::string>& args) {
        if (args.size() < 2) return;
        const std::string key = lower_ascii(args[0]);
        long long num = 0;
        if (!parse_integer(args[1], num)) return;
        if (key == "timeout_turn") {
            timeout_turn = num;
        } else if (key == "timeout_match") {
            timeout_match = num;
        } else if (key == "time_left") {
            time_left = std::max(0LL, num);
        } else if (key == "max_memory") {
            max_memory = num;
        }
    }

    std::optional<std::string> handle(const std::string_view raw_line) {
        const std::string line = trim_copy(raw_line);
        if (line.empty()) return std::nullopt;
        const std::vector<std::string> parts = split_whitespace(line);
        if (parts.empty()) return std::nullopt;

        const std::string cmd = upper_ascii(parts[0]);
        const std::vector<std::string> args(parts.begin() + 1, parts.end());

        if (cmd == "START") {
            long long size = SIZE;
            if (!args.empty()) {
                if (!parse_integer(args[0], size)) {
                    return std::string("ERROR invalid START");
                }
            }
            if (size != SIZE) {
                return std::string("ERROR unsupported board size ") + std::to_string(size)
                    + " (this brain is 15x15)";
            }
            reset();
            return std::string("OK");
        }

        if (cmd == "RESTART") {
            reset();
            return std::string("OK");
        }

        if (cmd == "INFO") {
            handle_info(args);
            return std::nullopt;
        }

        if (cmd == "BEGIN") {
            my_color = BLACK;
            const auto move = pick();
            return move.has_value() && !move->empty()
                ? move
                : std::optional<std::string>(std::string("ERROR no legal move"));
        }

        if (cmd == "TURN") {
            if (!board.has_value() || args.size() != 1) {
                return std::string("ERROR invalid TURN");
            }
            const std::vector<std::string> coords = split_char(args[0], ',');
            long long x = 0;
            long long y = 0;
            if (coords.size() != 2
                || !parse_integer(coords[0], x)
                || !parse_integer(coords[1], y)) {
                return std::string("ERROR invalid TURN coordinates");
            }
            const int player = turn_color();
            if (my_color == player) {
                return std::string("ERROR illegal TURN move");
            }
            if (x < 0 || x >= SIZE || y < 0 || y >= SIZE) {
                return std::string("ERROR illegal TURN move");
            }
            if (!sync_move(static_cast<int>(y), static_cast<int>(x), player)) {
                return std::string("ERROR illegal TURN move");
            }
            const auto move = pick();
            return move.has_value() && !move->empty()
                ? move
                : std::optional<std::string>(std::string("ERROR no legal move"));
        }

        if (cmd == "BOARD") {
            // 盘面正文由 read_board 续读，逐行交给 handle 会把坐标当命令。
            return std::nullopt;
        }

        if (cmd == "TAKEBACK") {
            // 内核不支持局部回退，按规范回 UNKNOWN。
            return std::string("UNKNOWN takeback not supported");
        }

        if (cmd == "ABOUT") {
            return std::string(PROTOCOL_ABOUT);
        }

        if (cmd == "END") {
            return std::string("__END__");
        }

        return std::string("UNKNOWN ") + cmd;
    }

    std::optional<std::string> read_board(std::istream& input) {
        std::vector<RawStone> raw;
        bool invalid = false;
        bool done = false;
        std::string line;

        while (read_line(input, line)) {
            const std::string stripped = trim_copy(line);
            if (upper_ascii(stripped) == "DONE") {
                done = true;
                break;
            }
            if (stripped.empty()) continue;

            const std::vector<std::string> fields = split_char(stripped, ',');
            long long x = 0;
            long long y = 0;
            long long field = 0;
            if (fields.size() != 3
                || !parse_integer(fields[0], x)
                || !parse_integer(fields[1], y)
                || !parse_integer(fields[2], field)) {
                invalid = true;
                continue;  // 仍消费到 DONE，避免后续命令错位。
            }
            if (x < 0 || x >= SIZE || y < 0 || y >= SIZE || (field != 1 && field != 2)) {
                invalid = true;
            }
            raw.push_back(RawStone{x, y, static_cast<int>(field)});
        }

        if (!done) {
            return std::nullopt;
        }
        if (invalid) {
            return std::string("ERROR invalid BOARD");
        }

        std::set<std::pair<long long, long long>> seen;
        for (const RawStone& stone : raw) {
            if (!seen.emplace(stone.x, stone.y).second) {
                return std::string("ERROR invalid BOARD");
            }
        }

        std::vector<std::pair<long long, long long>> own;
        std::vector<std::pair<long long, long long>> opp;
        for (const RawStone& stone : raw) {
            if (stone.field == 1) {
                own.emplace_back(stone.x, stone.y);
            } else {
                opp.emplace_back(stone.x, stone.y);
            }
        }

        int new_my_color = EMPTY;
        const std::vector<std::pair<long long, long long>>* black = nullptr;
        const std::vector<std::pair<long long, long long>>* white = nullptr;
        if (own.size() == opp.size()) {
            new_my_color = BLACK;
            black = &own;
            white = &opp;
        } else if (opp.size() == own.size() + 1) {
            new_my_color = WHITE;
            black = &opp;
            white = &own;
        } else {
            return std::string("ERROR invalid BOARD stone counts");
        }

        Board new_board{};
        std::vector<EngineMove> new_moves;
        new_moves.reserve(black->size() + white->size());
        for (std::size_t i = 0; i < black->size(); ++i) {
            const auto [bx, by] = (*black)[i];
            new_board[static_cast<std::size_t>(by)][static_cast<std::size_t>(bx)] = BLACK;
            new_moves.push_back(EngineMove{static_cast<int>(by), static_cast<int>(bx), BLACK});
            if (i < white->size()) {
                const auto [wx, wy] = (*white)[i];
                new_board[static_cast<std::size_t>(wy)][static_cast<std::size_t>(wx)] = WHITE;
                new_moves.push_back(EngineMove{static_cast<int>(wy), static_cast<int>(wx), WHITE});
            }
        }

        // 先验证、重建再替换活动棋局；同局 BOARD 复用原 Engine 以继承开局方向与配置。
        if (!engine) {
            engine = create_engine(options);
        } else {
            engine->set_competition(options.competition);
            if (options.temperature.has_value()) {
                engine->set_temperature(*options.temperature);
            }
        }
        engine->reset(std::span<const EngineMove>(new_moves));
        board = new_board;
        moves = std::move(new_moves);
        my_color = new_my_color;

        const auto move = pick();
        // 轮到对方时应回 ERROR，不能静默不回，否则对方会等到超时。
        return move.has_value() && !move->empty()
            ? move
            : std::optional<std::string>(std::string("ERROR unexpected turn"));
    }
};

Brain::Brain(ProtocolOptions options)
    : impl_(std::make_unique<Impl>(std::move(options))) {}

Brain::~Brain() = default;

void Brain::reset() {
    impl_->reset();
}

std::optional<std::string> Brain::handle(const std::string_view line) {
    return impl_->handle(line);
}

std::optional<std::string> Brain::read_board(std::istream& input) {
    return impl_->read_board(input);
}

int run_protocol(std::istream& input, std::ostream& output, ProtocolOptions options) {
    Brain brain(std::move(options));
    std::string line;
    while (read_line(input, line)) {
        const std::string stripped = trim_copy(line);
        if (stripped.empty()) continue;
        const std::vector<std::string> parts = split_whitespace(stripped);
        if (parts.empty()) continue;
        const std::string cmd = upper_ascii(parts[0]);
        std::optional<std::string> reply;
        if (cmd == "BOARD") {
            reply = brain.read_board(input);
        } else {
            reply = brain.handle(stripped);
        }
        if (reply.has_value() && *reply == "__END__") {
            return 0;
        }
        if (reply.has_value() && !reply->empty()) {
            output << *reply << '\n';
            output.flush();
            if (!output) return 1;
        }
    }
    return 0;
}

int protocol_main(int argc, const char* const* argv,
                  std::istream& input, std::ostream& output, std::ostream& diagnostics) {
    ProtocolOptions options;
    const int count = argc > 0 ? argc : 0;
    for (int i = 0; i < count; ++i) {
        const char* raw = argv ? argv[i] : nullptr;
        if (!raw) continue;
        const std::string arg(raw);
        if (arg == "--help" || arg == "-h") {
            output << "usage: pbrain-QifengXiaojing [-h] [--competition] [--t0 T0]\n"
                   << "\n"
                   << "Gomocup / Piskvork protocol entry (stdin/stdout)\n"
                   << "\n"
                   << "options:\n"
                   << "  -h, --help       show this help message and exit\n"
                   << "  --competition    competition time-limit mode\n"
                   << "  --t0 T0          override opening and middle cold temperature\n";
            output.flush();
            return 0;
        }
        if (arg == "--") {
            break;  // 其余视为未知位置参数，等价 parse_known_args 忽略。
        }
        if (arg == "--competition") {
            options.competition = true;
            continue;
        }
        if (arg.rfind("--competition=", 0) == 0) {
            diagnostics << "error: argument --competition: ignored explicit argument '"
                        << arg.substr(std::string("--competition=").size()) << "'\n";
            diagnostics.flush();
            return 2;
        }
        if (arg == "--t0") {
            if (i + 1 >= count || !argv || !argv[i + 1]) {
                diagnostics << "error: argument --t0: expected one argument\n";
                diagnostics.flush();
                return 2;
            }
            const std::string value(argv[++i]);
            double temperature = 0.0;
            if (!parse_double_arg(value, temperature)) {
                diagnostics << "error: argument --t0: invalid float value: '" << value << "'\n";
                diagnostics.flush();
                return 2;
            }
            options.temperature = temperature;
            continue;
        }
        if (arg.rfind("--t0=", 0) == 0) {
            const std::string value = arg.substr(std::string("--t0=").size());
            double temperature = 0.0;
            if (!parse_double_arg(value, temperature)) {
                diagnostics << "error: argument --t0: invalid float value: '" << value << "'\n";
                diagnostics.flush();
                return 2;
            }
            options.temperature = temperature;
            continue;
        }
        // parse_known_args：未知参数忽略，避免管理器传入的额外参数把引擎打死。
    }
    return run_protocol(input, output, std::move(options));
}

}  // namespace gomoku
