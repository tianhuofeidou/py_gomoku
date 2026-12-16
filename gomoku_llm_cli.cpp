#include "engine/engine.hpp"
#include "types.hpp"

#include <array>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace gomoku;

bool has_five(const Board& board, const int r, const int c, const int player) {
    constexpr std::array<std::pair<int, int>, 4> directions{{
        {1, 0}, {0, 1}, {1, 1}, {1, -1},
    }};
    for (const auto [dr, dc] : directions) {
        int count = 1;
        for (const int sign : {-1, 1}) {
            for (int step = 1; step < 5; ++step) {
                const int nr = r + sign * step * dr;
                const int nc = c + sign * step * dc;
                if (nr < 0 || nr >= SIZE || nc < 0 || nc >= SIZE
                    || board[nr][nc] != player) break;
                ++count;
            }
        }
        if (count >= 5) return true;
    }
    return false;
}

class Match {
public:
    explicit Match(const int llm_color) : llm_color_(llm_color) {}

    bool play(const int r, const int c, const int player) {
        if (winner_ != -1 || moves_.size() >= static_cast<std::size_t>(SIZE * SIZE)) {
            error_ = "game_over";
            return false;
        }
        if (player != next_player()) {
            error_ = "wrong_turn";
            return false;
        }
        if (r < 0 || r >= SIZE || c < 0 || c >= SIZE) {
            error_ = "coordinate_out_of_range";
            return false;
        }
        if (board_[r][c] != EMPTY) {
            error_ = "occupied";
            return false;
        }
        board_[r][c] = player;
        moves_.push_back(EngineMove{r, c, player});
        engine_.on_move(board_, r, c, player);
        if (has_five(board_, r, c, player)) winner_ = player;
        else if (moves_.size() == static_cast<std::size_t>(SIZE * SIZE)) winner_ = 0;
        error_.clear();
        return true;
    }

    void computer_turn() {
        while (winner_ == -1 && next_player() != llm_color_) {
            const int player = next_player();
            const Point point = engine_.compute_move(board_, player);
            if (point.first < 0 || point.first >= SIZE || point.second < 0
                || point.second >= SIZE || board_[point.first][point.second] != EMPTY) {
                error_ = "engine_failed_to_return_legal_move";
                return;
            }
            if (!play(point.first, point.second, player)) return;
        }
    }

    void print_state(const bool ok) const {
        std::cout << "{\"ok\":" << (ok ? "true" : "false");
        if (!ok) std::cout << ",\"error\":\"" << error_ << "\"";
        std::cout << ",\"board\":[";
        for (int r = 0; r < SIZE; ++r) {
            if (r != 0) std::cout << ',';
            std::cout << '"';
            for (int c = 0; c < SIZE; ++c) {
                std::cout << (board_[r][c] == BLACK ? 'X'
                              : board_[r][c] == WHITE ? 'O' : '.');
            }
            std::cout << '"';
        }
        std::cout << "],\"moves\":[";
        for (std::size_t i = 0; i < moves_.size(); ++i) {
            if (i != 0) std::cout << ',';
            const auto& move = moves_[i];
            std::cout << "{\"r\":" << move.r << ",\"c\":" << move.c
                      << ",\"player\":" << move.player << '}';
        }
        std::cout << "],\"turn\":";
        if (winner_ != -1) std::cout << "null";
        else std::cout << '"' << (next_player() == BLACK ? "black" : "white") << '"';
        std::cout << ",\"winner\":";
        if (winner_ == -1) std::cout << "null";
        else std::cout << winner_;
        std::cout << ",\"result\":";
        if (winner_ == -1) std::cout << "null";
        else if (winner_ == 0) std::cout << "\"draw\"";
        else if (winner_ == llm_color_) std::cout << "\"llm_win\"";
        else std::cout << "\"engine_win\"";
        std::cout << "}\n" << std::flush;
    }

    int llm_color() const { return llm_color_; }
    bool has_error() const { return !error_.empty(); }

private:
    int next_player() const { return moves_.size() % 2 == 0 ? BLACK : WHITE; }

    int llm_color_;
    Board board_{};
    std::vector<EngineMove> moves_;
    Engine engine_;
    // -1 means the game is ongoing, 0 means a draw, BLACK/WHITE mean a winner.
    int winner_ = -1;
    std::string error_;
};

void print_usage(std::ostream& out) {
    out << "Usage: gomoku-llm-cli [--llm-color black|white]\n"
        << "Read one command per line from stdin.\n"
        << "  MOVE <row> <column>   Submit an LLM move, zero-based 0..14\n"
        << "  QUIT                  End the match\n"
        << "Each response contains only board, move history, turn, and result.\n";
}

}  // namespace

int main(int argc, char** argv) {
    int llm_color = gomoku::BLACK;
    for (int i = 1; i < argc; ++i) {
        const std::string arg(argv[i]);
        if (arg == "-h" || arg == "--help") {
            print_usage(std::cout);
            return 0;
        }
        if (arg == "--llm-color" && i + 1 < argc) {
            const std::string color(argv[++i]);
            if (color == "black") llm_color = gomoku::BLACK;
            else if (color == "white") llm_color = gomoku::WHITE;
            else {
                std::cerr << "error: --llm-color must be black or white\n";
                return 2;
            }
            continue;
        }
        std::cerr << "error: unknown or incomplete argument: " << arg << '\n';
        return 2;
    }

    Match match(llm_color);
    match.computer_turn();
    match.print_state(!match.has_error());
    if (match.has_error()) return 1;

    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream input(line);
        std::string command;
        input >> command;
        if (command.empty()) continue;
        if (command == "QUIT") return 0;
        int r = -1;
        int c = -1;
        std::string extra;
        if (command != "MOVE" || !(input >> r >> c) || (input >> extra)) {
            std::cerr << "error: expected MOVE <row> <column> or QUIT\n";
            continue;
        }
        if (!match.play(r, c, match.llm_color())) {
            match.print_state(false);
            continue;
        }
        match.computer_turn();
        match.print_state(!match.has_error());
        if (match.has_error()) return 1;
    }
    return 0;
}
