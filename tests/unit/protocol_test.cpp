#include "protocol/protocol.hpp"
#include "tree/tree.hpp"
#include <chrono>
#include "types.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using namespace gomoku;

namespace {

int failures = 0;

void check(const bool condition, const char* what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

bool starts_with(const std::optional<std::string>& value, const std::string& prefix) {
    return value.has_value() && value->rfind(prefix, 0) == 0;
}

bool parse_bool_int(const std::string& token, long long& out) {
    if (token.empty()) return false;
    char* end = nullptr;
    const long long value = std::strtoll(token.c_str(), &end, 10);
    if (end == token.c_str() || *end != '\0') return false;
    out = value;
    return true;
}

bool parse_protocol_coord(const std::optional<std::string>& reply, int& x, int& y) {
    if (!reply.has_value() || reply->empty()) return false;
    const std::size_t comma = reply->find(',');
    if (comma == std::string::npos || reply->find(',', comma + 1) != std::string::npos) {
        return false;
    }
    long long px = 0;
    long long py = 0;
    if (!parse_bool_int(reply->substr(0, comma), px)) return false;
    if (!parse_bool_int(reply->substr(comma + 1), py)) return false;
    if (px < 0 || px >= SIZE || py < 0 || py >= SIZE) return false;
    x = static_cast<int>(px);
    y = static_cast<int>(py);
    return true;
}

std::optional<std::string> read_board_text(Brain& brain, const std::string& text) {
    std::istringstream input(text);
    return brain.read_board(input);
}

ProtocolOptions fast_options() {
    ProtocolOptions options;
    options.temperature = 1.0;  // 协议测试只验证适配层，显式压低检索成本。
    return options;
}

bool coord_is(const std::string& reply, const int x, const int y) {
    int rx = -1;
    int ry = -1;
    return parse_protocol_coord(std::optional<std::string>(reply), rx, ry)
        && rx == x && ry == y;
}

void test_handshake_and_info() {
    Brain brain;
    check(brain.handle("START 15") == std::optional<std::string>("OK"), "START 15 -> OK");
    check(starts_with(brain.handle("START 20"), "ERROR"), "START 20 -> ERROR");
    check(!brain.handle("INFO timeout_turn 30000").has_value(), "INFO no reply");
    check(!brain.handle("INFO max_memory 83886080").has_value(), "INFO max_memory no reply");
    check(!brain.handle("INFO timeout_turn").has_value(), "INFO missing value no reply");
    check(!brain.handle("INFO").has_value(), "INFO alone no reply");
    check(brain.handle("ABOUT") == std::optional<std::string>(std::string(PROTOCOL_ABOUT)),
          "ABOUT exact");
    check(starts_with(brain.handle("RECTSTART 30,20"), "UNKNOWN"), "unknown -> UNKNOWN");
    check(brain.handle("foo bar") == std::optional<std::string>("UNKNOWN FOO"),
          "unknown uses uppercased command");
    check(brain.handle("TAKEBACK") == std::optional<std::string>("UNKNOWN takeback not supported"),
          "TAKEBACK -> UNKNOWN");
    check(brain.handle("END") == std::optional<std::string>("__END__"), "END marker");
    check(!brain.handle("   \t\r\n").has_value(), "blank line no reply");

    Brain lower;
    check(lower.handle("start 15") == std::optional<std::string>("OK"), "case-insensitive START");
    check(lower.handle("about") == std::optional<std::string>(std::string(PROTOCOL_ABOUT)),
          "case-insensitive ABOUT");
    check(lower.handle("RESTART") == std::optional<std::string>("OK"), "RESTART -> OK");
    lower.reset();
}

void test_competition_deadline() {
    ProtocolOptions options;
    options.competition = true;
    Brain brain(options);
    check(brain.handle("START 15") == std::optional<std::string>("OK"), "timed START");
    check(!brain.handle("INFO timeout_turn 30000").has_value(), "timed turn limit");
    check(!brain.handle("INFO time_left 0").has_value(), "expired match clock");
    int probes = 0;
    DeepSearch::monotonic_override = [&]() {
        ++probes;
        return std::chrono::duration<double>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    const auto reply = brain.handle("TURN 7,7");
    check(probes > 0, "protocol turn actually consults the search clock");
    probes = 0;
    int x = -1, y = -1;
    check(parse_protocol_coord(reply, x, y) && (x != 7 || y != 7), "expired turn returns legal reply");
    check(!brain.handle("INFO time_left 30000").has_value(), "restore match clock");
    check(!brain.handle("INFO timeout_turn 1").has_value(), "short turn limit");
    int x2 = -1, y2 = -1;
    auto next = brain.handle(x == 0 && y == 0 ? "TURN 1,0" : "TURN 0,0");
    DeepSearch::monotonic_override = {};
    check(probes > 0, "next turn starts a fresh competition clock");
    check(parse_protocol_coord(next, x2, y2) && (x2 != x || y2 != y)
          && (x2 != 7 || y2 != 7) && (x2 != (x == 0 && y == 0 ? 1 : 0) || y2 != 0),
          "next timed turn avoids occupied squares");
}

void test_begin_and_turn_and_active_state() {
    Brain brain(fast_options());
    check(brain.handle("START 15") == std::optional<std::string>("OK"), "BEGIN setup START");
    const auto first = brain.handle("BEGIN");
    check(first.has_value() && coord_is(*first, 7, 7), "empty board BEGIN opens center 7,7");
    const auto turn_reply = brain.handle("TURN 0,0");
    int turn_x = -1;
    int turn_y = -1;
    check(turn_reply.has_value() && parse_protocol_coord(turn_reply, turn_x, turn_y),
          "TURN 0,0 answers legal coordinate");
    check(turn_reply.has_value() && !coord_is(*turn_reply, 0, 0) && !coord_is(*turn_reply, 7, 7),
          "TURN reply avoids occupied protocol points");

    Brain active(fast_options());
    check(active.handle("START 15") == std::optional<std::string>("OK"), "active setup");
    const auto center = active.handle("BEGIN");
    check(center.has_value() && coord_is(*center, 7, 7), "active center");
    const std::vector<std::string> bad_turns = {
        "TURN 7,7", "TURN 15,0", "TURN a,b", "TURN", "TURN 1,2,3", "TURN -1,0"
    };
    for (const auto& call : bad_turns) {
        check(starts_with(active.handle(call), "ERROR"), "invalid TURN -> ERROR");
    }
    check(starts_with(read_board_text(active, "1,1,3\nDONE\n"), "ERROR"),
          "invalid BOARD -> ERROR");
    const auto legal = active.handle("TURN 6,6");
    int rx = -1;
    int ry = -1;
    check(legal.has_value() && parse_protocol_coord(legal, rx, ry),
          "invalid commands leave active game intact");
    check(legal.has_value() && !coord_is(*legal, 6, 6) && !coord_is(*legal, 7, 7),
          "reply never lands on occupied point");
}

void test_board_orders() {
    const std::vector<std::vector<std::string>> equal_orders = {
        {"7,7,1", "7,8,2"},
        {"7,8,2", "7,7,1"},
    };
    for (const auto& order : equal_orders) {
        Brain brain(fast_options());
        std::string body;
        for (const auto& row : order) body += row + "\n";
        body += "DONE\n";
        const auto reply = read_board_text(brain, body);
        int rx = -1;
        int ry = -1;
        check(reply.has_value() && parse_protocol_coord(reply, rx, ry),
              "BOARD equal counts replies legal coordinate");
        check(reply.has_value() && !coord_is(*reply, 7, 7) && !coord_is(*reply, 7, 8),
              "BOARD equal counts reply avoids occupied protocol points");
    }

    const std::vector<std::string> white_stones = {"7,7,2", "7,8,1", "6,6,2"};
    std::vector<int> perm = {0, 1, 2};
    do {
        Brain brain(fast_options());
        std::string body;
        for (const int index : perm) body += white_stones[static_cast<std::size_t>(index)] + "\n";
        body += "DONE\n";
        const auto reply = read_board_text(brain, body);
        int rx = -1;
        int ry = -1;
        check(reply.has_value() && parse_protocol_coord(reply, rx, ry),
              "BOARD opponent-one-more replies legal coordinate");
        check(reply.has_value()
                  && !coord_is(*reply, 7, 7)
                  && !coord_is(*reply, 7, 8)
                  && !coord_is(*reply, 6, 6),
              "BOARD white reply avoids occupied protocol points");
    } while (std::next_permutation(perm.begin(), perm.end()));

    for (const std::string& data : {
             std::string("1,1,1\nDONE\n"),
             std::string("1,1,3\nDONE\n"),
             std::string("15,0,2\nDONE\n"),
             std::string("1,1,1\n1,1,2\nDONE\n"),
             std::string("bad\nDONE\n"),
             std::string("1,1,1,9\nDONE\n"),
         }) {
        Brain brain(fast_options());
        check(starts_with(read_board_text(brain, data), "ERROR"),
              "invalid BOARD rejected before mutation");
    }

    Brain eof_brain(fast_options());
    check(!read_board_text(eof_brain, "1,1,1\n").has_value(),
          "EOF before DONE returns no reply");
    check(!read_board_text(eof_brain, "").has_value(),
          "empty stream before DONE returns no reply");
}

void test_run_protocol() {
    {
        std::istringstream input(
            "START 15\r\n"
            "INFO timeout_turn 1000\r\n"
            "ABOUT\r\n"
            "RECTSTART 30,20\r\n"
            "END\r\n");
        std::ostringstream output;
        check(run_protocol(input, output, ProtocolOptions{}) == 0, "run END returns 0");
        const std::string text = output.str();
        check(text.find("OK\n") != std::string::npos, "run writes START reply");
        check(text.find(std::string(PROTOCOL_ABOUT) + "\n") != std::string::npos,
              "run writes ABOUT reply");
        check(text.find("UNKNOWN RECTSTART\n") != std::string::npos,
              "run writes UNKNOWN reply");
        check(text.find("__END__") == std::string::npos, "run never emits END marker");
    }
    {
        std::istringstream input("END\n");
        std::ostringstream output;
        check(run_protocol(input, output, ProtocolOptions{}) == 0, "END only returns 0");
        check(output.str().empty(), "END only writes nothing");
    }
    {
        std::istringstream input("\n\nBOARD\n7,7,1\n7,8,2\nDONE\nEND\n");
        std::ostringstream output;
        check(run_protocol(input, output, fast_options()) == 0, "run BOARD returns 0");
        std::istringstream lines(output.str());
        std::string reply;
        std::getline(lines, reply);
        int rx = -1;
        int ry = -1;
        check(parse_protocol_coord(std::optional<std::string>(reply), rx, ry),
              "run BOARD writes legal coordinate");
        std::string extra;
        check(!std::getline(lines, extra), "run BOARD writes single reply line");
    }
}

void test_protocol_main() {
    {
        const char* argv[] = {"--help"};
        std::istringstream input("");
        std::ostringstream output;
        std::ostringstream diagnostics;
        check(protocol_main(1, argv, input, output, diagnostics) == 0, "--help returns 0");
        check(!output.str().empty() && diagnostics.str().empty(),
              "--help output goes to output stream");
    }
    {
        const char* argv[] = {"--t0", "not-a-number"};
        std::istringstream input("");
        std::ostringstream output;
        std::ostringstream diagnostics;
        check(protocol_main(2, argv, input, output, diagnostics) == 2,
              "invalid --t0 returns 2");
        check(output.str().empty() && !diagnostics.str().empty(),
              "invalid --t0 error goes to diagnostics");
    }
    {
        const char* argv[] = {"--t0"};
        std::istringstream input("");
        std::ostringstream output;
        std::ostringstream diagnostics;
        check(protocol_main(1, argv, input, output, diagnostics) == 2,
              "missing --t0 value returns 2");
    }
    {
        const char* argv[] = {"--competition", "--t0", "40", "--unknown", "value"};
        std::istringstream input("ABOUT\nEND\n");
        std::ostringstream output;
        std::ostringstream diagnostics;
        check(protocol_main(5, argv, input, output, diagnostics) == 0,
              "known options with unknown args returns 0");
        check(output.str() == std::string(PROTOCOL_ABOUT) + "\n",
              "main unknown args ignored, only protocol reply emitted");
        check(diagnostics.str().empty(), "main no diagnostics on normal run");
    }
    {
        const char* argv[] = {"--t0=40"};
        std::istringstream input("END\n");
        std::ostringstream output;
        std::ostringstream diagnostics;
        check(protocol_main(1, argv, input, output, diagnostics) == 0,
              "--t0=value form accepted");
        check(output.str().empty(), "--t0=value normal run no output before END");
    }
}

}  // namespace

int main() {
    test_handshake_and_info();
    test_competition_deadline();
    test_begin_and_turn_and_active_state();
    test_board_orders();
    test_run_protocol();
    test_protocol_main();
    if (failures != 0) {
        std::cerr << failures << " protocol test(s) failed\n";
        return 1;
    }
    std::cout << "protocol tests passed\n";
    return 0;
}
