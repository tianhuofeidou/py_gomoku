// bridge 适配层回归：通过公开的 handle_json 验证单行 JSON 协议、会话隔离、
// 合法落子、五态候选、叶子统计、开局来源、悔棋与重建。
#include "bridge.hpp"
#include "json.hpp"

#include <array>
#include <iostream>
#include <string>
#include <vector>

namespace {

using gomoku::bridge_json::Json;

int g_failures = 0;

void check(const bool condition, const char* text, const int line) {
    if (!condition) {
        ++g_failures;
        std::cerr << "FAIL line " << line << ": " << text << '\n';
    }
}

#define CHECK(...) check(static_cast<bool>(__VA_ARGS__), #__VA_ARGS__, __LINE__)

Json make_request(const std::string& op, const std::string& session) {
    Json request = Json::object();
    request["op"] = op;
    request["session"] = session;
    return request;
}

Json call(const Json& request) {
    const std::string raw = gomoku::handle_json(request.dump());
    CHECK(raw.find('\n') == std::string::npos);
    CHECK(raw.find('\r') == std::string::npos);
    return Json::parse(raw);
}

Json call_raw(const std::string& raw) {
    const std::string result = gomoku::handle_json(raw);
    CHECK(result.find('\n') == std::string::npos);
    return Json::parse(result);
}

bool ok_of(const Json& response) {
    bool ok = false;
    return response.find("ok") && response.at("ok").get_bool(ok) && ok;
}

bool has_error(const Json& response) {
    const Json* error = response.find("error");
    if (!error || error->is_null()) return false;
    std::string text;
    return error->get_string(text) && !text.empty();
}

int int_member(const Json& object, const char* key) {
    int value = -9999;
    const Json* field = object.find(key);
    if (!field || !field->get_int(value)) return -9999;
    return value;
}

bool bool_member(const Json& object, const char* key) {
    bool value = false;
    const Json* field = object.find(key);
    return field && field->get_bool(value) && value;
}

std::vector<int> board_of(const Json& response) {
    std::vector<int> board;
    const Json* field = response.find("board");
    if (!field || !field->is_array()) return board;
    for (const Json& cell : field->items()) {
        int value = 0;
        if (cell.get_int(value)) board.push_back(value);
    }
    return board;
}

void test_reset_state() {
    Json request = make_request("reset", "bridge-reset");
    request["human"] = 1;
    const Json response = call(request);
    CHECK(ok_of(response));
    CHECK(!has_error(response));
    CHECK(int_member(response, "current") == 1);
    CHECK(int_member(response, "moveCount") == 0);
    CHECK(response.at("winner").is_null());
    CHECK(!bool_member(response, "over"));
    CHECK(!bool_member(response, "canUndo"));
    CHECK(response.at("move").is_null());
    CHECK(response.at("opening_source").is_null());
    CHECK(response.at("ranked").is_array() && response.at("ranked").items().empty());
    CHECK(response.at("moves").is_array() && response.at("moves").items().empty());
    const auto board = board_of(response);
    CHECK(board.size() == 225);
    for (const int cell : board) CHECK(cell == 0);

    const Json& leaf = response.at("leaf_eval_stats");
    CHECK(leaf.is_object());
    CHECK(int_member(leaf, "total") == 0);
    CHECK(int_member(leaf, "heuristic") == 0);
    std::string mode;
    CHECK(leaf.find("mode") && leaf.find("mode")->get_string(mode) && mode == "not_triggered");
    CHECK(leaf.find("reason") && leaf.find("reason")->is_null());
}

void test_legal_moves_winner_and_undo() {
    const std::string sid = "bridge-moves";
    call(make_request("reset", sid));

    struct Move { int r, c, player; };
    const std::vector<Move> sequence = {
        {7, 7, 1}, {7, 8, 2}, {8, 7, 1}, {8, 8, 2},
        {9, 7, 1}, {9, 8, 2}, {10, 7, 1}, {10, 8, 2}, {11, 7, 1},
    };
    Json last;
    for (const auto& move : sequence) {
        Json request = make_request("move", sid);
        request["r"] = move.r;
        request["c"] = move.c;
        request["player"] = move.player;
        last = call(request);
        CHECK(ok_of(last));
    }
    CHECK(int_member(last, "moveCount") == 9);
    CHECK(int_member(last, "winner") == 1);
    CHECK(bool_member(last, "over"));
    CHECK(!last.at("result").is_null());
    CHECK(int_member(last.at("move"), "r") == 11);
    CHECK(int_member(last.at("move"), "c") == 7);
    CHECK(int_member(last.at("move"), "player") == 1);

    Json after_win = make_request("move", sid);
    after_win["r"] = 0;
    after_win["c"] = 0;
    after_win["player"] = 2;
    const Json rejected = call(after_win);
    CHECK(!ok_of(rejected));
    CHECK(has_error(rejected));

    const Json undone = call(make_request("undo", sid));
    CHECK(ok_of(undone));
    CHECK(int_member(undone, "moveCount") == 8);
    CHECK(undone.at("winner").is_null());
    CHECK(!bool_member(undone, "over"));
    const auto board = board_of(undone);
    CHECK(board.size() == 225 && board[11 * 15 + 7] == 0);

    Json undo_ai = make_request("undo", sid);
    undo_ai["by"] = std::string("last");
    const Json undone_last = call(undo_ai);
    CHECK(ok_of(undone_last));
    CHECK(int_member(undone_last, "moveCount") == 7);
}

void test_illegal_moves() {
    const std::string sid = "bridge-illegal";
    call(make_request("reset", sid));

    Json wrong_turn = make_request("move", sid);
    wrong_turn["r"] = 7;
    wrong_turn["c"] = 7;
    wrong_turn["player"] = 2;
    CHECK(!ok_of(call(wrong_turn)));

    Json out_of_range = make_request("move", sid);
    out_of_range["r"] = 15;
    out_of_range["c"] = 0;
    out_of_range["player"] = 1;
    CHECK(!ok_of(call(out_of_range)));

    Json bad_player = make_request("move", sid);
    bad_player["r"] = 7;
    bad_player["c"] = 7;
    bad_player["player"] = 3;
    CHECK(!ok_of(call(bad_player)));

    Json first = make_request("move", sid);
    first["r"] = 7;
    first["c"] = 7;
    first["player"] = 1;
    CHECK(ok_of(call(first)));

    Json occupied = make_request("move", sid);
    occupied["r"] = 7;
    occupied["c"] = 7;
    occupied["player"] = 2;
    const Json rejected = call(occupied);
    CHECK(!ok_of(rejected));
    CHECK(rejected.find("moves") && rejected.at("moves").items().empty());
}

// One end of the four on row 8 is blocked. After the forced I8 the
// attacker can make an open four on row 5. Exercise a real reroot, not
// a synthetic loss label, for each colour of the player asking for help.
void test_assist_inherits_winning_reply() {
    for (int attacker : {1, 2}) {
        const std::string sid = "assist-line-" + std::to_string(attacker);
        CHECK(ok_of(call(make_request("reset", sid))));
        auto play = [&](int r, int c, int side) {
            Json req = make_request("move", sid);
            req["r"] = r;
            req["c"] = c;
            req["player"] = side;
            CHECK(ok_of(call(req)));
        };
        if (attacker == 2) play(14, 14, 1);
        const int defender = 3 - attacker;
        const int fillers[][2] = {{7,3},{0,0},{2,12},{12,1},{1,9},{13,6}};
        for (int i=0; i<7; ++i) {
            play(i<4 ? 7 : 4, 4+i%4, attacker);
            if (i<6) play(fillers[i][0],fillers[i][1],defender);
        }
        auto losing = call(make_request("analyze", sid));
        CHECK(ok_of(losing) && bool_member(losing, "all_candidates_checked"));
        CHECK(int_member(losing.at("move"),"r")==7 && int_member(losing.at("move"),"c")==8);
        CHECK(losing.at("ranked").items().size()==1);
        for (const auto& row : losing.at("ranked").items()) CHECK(int_member(row,"state")==-1);
        play(7, 8, defender);

        auto hint = make_request("analyze", sid);
        hint["purpose"] = std::string("assist");
        auto result = call(hint);
        CHECK(ok_of(result) && bool_member(result,"inherited_win"));
        CHECK(result.at("ranked").items().size()==1);
        for (const auto& row : result.at("ranked").items()) CHECK(int_member(row,"state")==1);
        CHECK(int_member(result.at("leaf_eval_stats"),"total")==0);
        CHECK(call(hint).dump()==result.dump());
        const int r = int_member(result.at("move"),"r");
        const int c = int_member(result.at("move"),"c");
        CHECK(r==4 && (c==3 || c==7));
        play(r,c,attacker);
        const auto next = call(hint);
        CHECK(ok_of(next) && int_member(next,"current")==defender);
        CHECK(int_member(next,"moveCount")==int_member(result,"moveCount")+1);
        CHECK(ok_of(call(make_request("close", sid))));
    }
}

void test_analyze_lifecycle() {
    const std::string sid = "bridge-analyze";
    call(make_request("reset", sid));

    Json request = make_request("analyze", sid);
    request["player"] = 1;
    const Json analysis = call(request);
    CHECK(ok_of(analysis));
    CHECK(!has_error(analysis));
    CHECK(analysis.at("move").is_object());
    const int r = int_member(analysis.at("move"), "r");
    const int c = int_member(analysis.at("move"), "c");
    CHECK(r >= 0 && r < 15 && c >= 0 && c < 15);
    CHECK(int_member(analysis.at("move"), "player") == 1);
    CHECK(analysis.at("moves").items().empty());
    CHECK(int_member(analysis, "current") == 1);
    const auto board = board_of(analysis);
    CHECK(board.size() == 225 && board[r * 15 + c] == 0);

    const Json& ranked = analysis.at("ranked");
    CHECK(ranked.is_array() && !ranked.items().empty());
    for (const Json& row : ranked.items()) {
        CHECK(row.is_object());
        CHECK(row.find("r") && row.find("c"));
        CHECK(row.find("score") && row.find("score")->is_number());
        CHECK(row.find("score_complete") && row.find("score_complete")->is_bool());
        CHECK(row.find("state") && row.find("state")->is_number());
        CHECK(row.find("state_name") && row.find("state_name")->is_string());
        CHECK(row.find("child_state") && row.find("child_state")->is_string());
        CHECK(row.find("forced") && row.find("forced")->is_number());
        CHECK(row.find("fatal_ratio") && row.find("fatal_ratio")->is_number());
    }

    const Json& leaf = analysis.at("leaf_eval_stats");
    CHECK(leaf.is_object());
    std::string mode;
    CHECK(leaf.find("mode") && leaf.find("mode")->get_string(mode)
          && (mode == "not_triggered" || mode == "heuristic"));
    CHECK(leaf.find("total") && leaf.find("total")->is_number());
    CHECK(leaf.find("heuristic") && leaf.find("heuristic")->is_number());
    CHECK(leaf.find("reason"));

    Json commit = make_request("move", sid);
    commit["r"] = r;
    commit["c"] = c;
    commit["player"] = 1;
    const Json moved = call(commit);
    CHECK(ok_of(moved));
    CHECK(int_member(moved, "moveCount") == 1);
    CHECK(int_member(moved, "current") == 2);
    CHECK(moved.at("moves").items().size() == 1);

    Json white_analysis_request = make_request("analyze", sid);
    white_analysis_request["player"] = 2;
    const Json white_analysis = call(white_analysis_request);
    CHECK(ok_of(white_analysis));
    CHECK(white_analysis.at("move").is_object());
    CHECK(int_member(white_analysis.at("move"), "player") == 2);
    const int wr = int_member(white_analysis.at("move"), "r");
    const int wc = int_member(white_analysis.at("move"), "c");
    CHECK(!(wr == r && wc == c));
    CHECK(int_member(white_analysis, "moveCount") == 1);
    CHECK(white_analysis.at("moves").items().size() == 1);
    const auto board_after = board_of(white_analysis);
    CHECK(board_after.size() == 225 && board_after[r * 15 + c] == 1
          && board_after[wr * 15 + wc] == 0);

    Json wrong_player = make_request("analyze", sid);
    wrong_player["player"] = 1;
    CHECK(!ok_of(call(wrong_player)));
}

void test_direct_five_five_state() {
    const std::string sid = "bridge-five";
    call(make_request("reset", sid));
    Json rebuild = make_request("rebuild", sid);
    Json moves = Json::array();
    const std::vector<std::array<int, 3>> raw = {
        {7, 3, 1}, {7, 2, 2}, {7, 4, 1}, {0, 1, 2},
        {7, 5, 1}, {0, 2, 2}, {7, 6, 1}, {0, 4, 2},
    };
    for (const auto& m : raw) {
        Json item = Json::object();
        item["r"] = m[0];
        item["c"] = m[1];
        item["player"] = m[2];
        moves.push_back(std::move(item));
    }
    rebuild["moves"] = std::move(moves);
    const Json rebuilt = call(rebuild);
    CHECK(ok_of(rebuilt));
    CHECK(int_member(rebuilt, "moveCount") == 8);

    Json analyze = make_request("analyze", sid);
    analyze["player"] = 1;
    const Json response = call(analyze);
    CHECK(ok_of(response));
    const Json& move = response.at("move");
    CHECK(int_member(move, "r") == 7 && int_member(move, "c") == 7);
    CHECK(response.at("opening_source").is_null());
    const Json& leaf = response.at("leaf_eval_stats");
    std::string mode;
    CHECK(leaf.find("mode") && leaf.find("mode")->get_string(mode) && mode == "not_triggered");
    CHECK(int_member(leaf, "total") == 0);

    bool found_win = false;
    for (const Json& row : response.at("ranked").items()) {
        if (int_member(row, "r") == 7 && int_member(row, "c") == 7) {
            found_win = true;
            CHECK(int_member(row, "state") == 1);
            std::string state_name;
            std::string child_state;
            CHECK(row.find("state_name") && row.find("state_name")->get_string(state_name)
                  && state_name == "必胜");
            CHECK(row.find("child_state") && row.find("child_state")->get_string(child_state)
                  && child_state == "none");
            CHECK(int_member(row, "forced") == 1);
            double score = 0.0;
            CHECK(row.find("score") && row.find("score")->get_double(score)
                  && score == 1000.0);
        }
    }
    CHECK(found_win);

    Json commit = make_request("move", sid);
    commit["r"] = 7;
    commit["c"] = 7;
    commit["player"] = 1;
    const Json won = call(commit);
    CHECK(ok_of(won));
    CHECK(int_member(won, "winner") == 1);
}

void test_opening_source() {
    const std::string sid = "bridge-opening";
    call(make_request("reset", sid));
    Json analyze = make_request("analyze", sid);
    analyze["player"] = 1;
    const Json first = call(analyze);
    CHECK(ok_of(first));
    std::string source;
    CHECK(first.find("opening_source") && first.find("opening_source")->get_string(source)
          && source == "book");
    const int r = int_member(first.at("move"), "r");
    const int c = int_member(first.at("move"), "c");
    Json commit = make_request("move", sid);
    commit["r"] = r;
    commit["c"] = c;
    commit["player"] = 1;
    CHECK(ok_of(call(commit)));
    Json second_request = make_request("analyze", sid);
    second_request["player"] = 2;
    const Json second = call(second_request);
    CHECK(ok_of(second));
    source.clear();
    CHECK(second.find("opening_source") && second.find("opening_source")->get_string(source)
          && source == "book");
}

void test_session_isolation_and_close() {
    const std::string sid_a = "bridge-session-a";
    const std::string sid_b = "bridge-session-b";
    call(make_request("reset", sid_a));
    call(make_request("reset", sid_b));

    Json move_a = make_request("move", sid_a);
    move_a["r"] = 7;
    move_a["c"] = 7;
    move_a["player"] = 1;
    CHECK(ok_of(call(move_a)));

    Json analyze_b = make_request("analyze", sid_b);
    analyze_b["player"] = 1;
    const Json b_empty = call(analyze_b);
    CHECK(ok_of(b_empty));
    CHECK(b_empty.at("moves").items().empty());
    const auto b_board = board_of(b_empty);
    CHECK(b_board.size() == 225 && b_board[7 * 15 + 7] == 0);

    Json move_b = make_request("move", sid_b);
    move_b["r"] = 0;
    move_b["c"] = 0;
    move_b["player"] = 1;
    CHECK(ok_of(call(move_b)));

    const Json undone = call(make_request("undo", sid_a));
    CHECK(ok_of(undone));
    CHECK(undone.at("moves").items().empty());

    Json analyze_a = make_request("analyze", sid_a);
    analyze_a["player"] = 1;
    const Json a_after = call(analyze_a);
    CHECK(ok_of(a_after));
    CHECK(a_after.at("moves").items().empty());
    const auto a_board = board_of(a_after);
    CHECK(a_board.size() == 225 && a_board[7 * 15 + 7] == 0);

    Json undo_b = make_request("undo", sid_b);
    undo_b["by"] = std::string("last");
    const Json b_after_undo = call(undo_b);
    CHECK(ok_of(b_after_undo));
    CHECK(b_after_undo.at("moves").items().empty());

    const Json closed = call(make_request("close", sid_a));
    CHECK(ok_of(closed));
    Json a_reopened_analyze = make_request("analyze", sid_a);
    a_reopened_analyze["player"] = 1;
    const Json reopened = call(a_reopened_analyze);
    CHECK(ok_of(reopened));
    CHECK(reopened.at("moves").items().empty());
}

void test_rebuild() {
    const std::string sid = "bridge-rebuild";
    call(make_request("reset", sid));

    Json invalid = make_request("rebuild", sid);
    Json bad_moves = Json::array();
    Json bad_item = Json::object();
    bad_item["r"] = 7;
    bad_item["c"] = 7;
    bad_item["player"] = 1;
    bad_moves.push_back(bad_item);
    bad_moves.push_back(bad_item);
    invalid["moves"] = bad_moves;
    const Json invalid_response = call(invalid);
    CHECK(!ok_of(invalid_response));
    CHECK(has_error(invalid_response));

    // 失败不得污染原会话。
    Json analyze_empty = make_request("analyze", sid);
    analyze_empty["player"] = 1;
    const Json still_empty = call(analyze_empty);
    CHECK(ok_of(still_empty));
    CHECK(still_empty.at("moves").items().empty());

    Json rebuild = make_request("rebuild", sid);
    Json moves = Json::array();
    const std::vector<std::array<int, 3>> raw = {
        {7, 7, 1}, {6, 7, 2}, {8, 8, 1},
    };
    for (const auto& m : raw) {
        Json item = Json::object();
        item["r"] = m[0];
        item["c"] = m[1];
        item["player"] = m[2];
        moves.push_back(std::move(item));
    }
    rebuild["moves"] = moves;
    const Json rebuilt = call(rebuild);
    CHECK(ok_of(rebuilt));
    CHECK(int_member(rebuilt, "moveCount") == 3);
    CHECK(int_member(rebuilt, "current") == 2);
    const auto board = board_of(rebuilt);
    CHECK(board.size() == 225 && board[7 * 15 + 7] == 1 && board[6 * 15 + 7] == 2
          && board[8 * 15 + 8] == 1);

    Json analyze = make_request("analyze", sid);
    analyze["player"] = 2;
    const Json analysis = call(analyze);
    CHECK(ok_of(analysis));
    CHECK(int_member(analysis, "moveCount") == 3);
    const int r = int_member(analysis.at("move"), "r");
    const int c = int_member(analysis.at("move"), "c");
    CHECK(r >= 0 && r < 15 && c >= 0 && c < 15 && board[r * 15 + c] == 0);

    // 已有五连后继续追加着法应被拒绝。
    Json extra = make_request("rebuild", sid);
    Json win_moves = Json::array();
    const std::vector<std::array<int, 3>> full = {
        {7, 3, 1}, {0, 0, 2}, {7, 4, 1}, {0, 2, 2},
        {7, 5, 1}, {1, 1, 2}, {7, 6, 1}, {1, 3, 2},
        {7, 7, 1}, {1, 5, 2},
    };
    for (const auto& m : full) {
        Json item = Json::object();
        item["r"] = m[0];
        item["c"] = m[1];
        item["player"] = m[2];
        win_moves.push_back(std::move(item));
    }
    extra["moves"] = win_moves;
    CHECK(!ok_of(call(extra)));
}

void test_analysis_generation() {
    const std::string id = "generation";
    CHECK(ok_of(call(make_request("reset", id))));
    auto hint = make_request("analyze", id);
    hint["purpose"] = std::string("assist");
    CHECK(int_member(call(hint), "human") == 1);
    auto undo = make_request("undo", id);
    undo["human"] = 2;
    CHECK(int_member(call(undo), "human") == 2);
    auto changed = call(hint);
    CHECK(int_member(changed, "human") == 2 && int_member(changed, "ai") == 1);
    auto old = gomoku::prepare_request(hint.dump());
    CHECK(ok_of(call(make_request("cancel", "different"))));
    CHECK(ok_of(Json::parse(old())));
    auto pending = gomoku::prepare_request(hint.dump());
    auto reset = gomoku::prepare_request(make_request("reset", id).dump());
    auto interrupted = Json::parse(pending());
    CHECK(!ok_of(interrupted) && bool_member(interrupted, "cancelled"));
    CHECK(ok_of(Json::parse(reset())));
    auto next = gomoku::prepare_request(hint.dump());
    CHECK(ok_of(call(make_request("cancel", id))));
    CHECK(bool_member(Json::parse(next()), "cancelled"));
    CHECK(ok_of(call(hint)));
}

void test_malformed_and_close_default() {
    const Json parse_error = call_raw("not a json object");
    CHECK(!ok_of(parse_error));
    CHECK(has_error(parse_error));

    Json unknown = make_request("unknown-op", "bridge-unknown");
    const Json unknown_response = call(unknown);
    CHECK(!ok_of(unknown_response));
    CHECK(has_error(unknown_response));

    // 未显式提供 session 时使用 default 会话。
    Json reset = Json::object();
    reset["op"] = std::string("reset");
    const Json default_reset = call(reset);
    CHECK(ok_of(default_reset));

    Json move = Json::object();
    move["op"] = std::string("move");
    move["r"] = 7;
    move["c"] = 7;
    move["player"] = 1;
    const Json moved = call(move);
    CHECK(ok_of(moved));
    CHECK(int_member(moved, "moveCount") == 1);

    const Json closed = call_raw("{\"op\":\"close\",\"session\":\"default\"}");
    CHECK(ok_of(closed));
}

}  // namespace

int main() {
    test_reset_state();
    test_legal_moves_winner_and_undo();
    test_illegal_moves();
    test_analyze_lifecycle();
    test_assist_inherits_winning_reply();
    test_direct_five_five_state();
    test_opening_source();
    test_session_isolation_and_close();
    test_rebuild();
    test_analysis_generation();
    test_malformed_and_close_default();
    if (g_failures != 0) {
        std::cerr << g_failures << " bridge test(s) failed\n";
        return 1;
    }
    std::cout << "bridge tests passed\n";
    return 0;
}
