#include "bridge.hpp"
#include "engine/cancellation.hpp"

#include "json.hpp"
#include "leaf/leaf.hpp"

#if __has_include("engine/engine.hpp")
#include "engine/engine.hpp"
#elif __has_include("gomoku/engine.hpp")
#include "gomoku/engine.hpp"
#else
#include "engine.hpp"
#endif

#if __has_include("types.hpp")
#include "types.hpp"
#elif __has_include("gomoku/types.hpp")
#include "gomoku/types.hpp"
#endif

#if __has_include("book/book.hpp")
#include "book/book.hpp"
#elif __has_include("gomoku/book.hpp")
#include "gomoku/book.hpp"
#elif __has_include("opening_book.hpp")
#include "opening_book.hpp"
#endif

#if __has_include("leaf/leaf.hpp")
#include "leaf/leaf.hpp"
#elif __has_include("gomoku/leaf.hpp")
#include "gomoku/leaf.hpp"
#elif __has_include("leaf.hpp")
#include "leaf.hpp"
#endif

#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gomoku {
namespace {

using bridge_json::Json;

struct LeafSnapshot {
    std::string mode = "not_triggered";
    std::size_t total = 0;
    std::size_t heuristic = 0;
    std::optional<std::string> reason;
};

struct EngineSnapshot {
    bool has_opening_source = false;
    std::optional<std::string> opening_source;
    bool has_leaf_status = false;
    LeafSnapshot leaf;
};

struct Session {
    Board board{};
    std::vector<EngineMove> moves;
    std::optional<int> winner;
    int human_player = BLACK;
    std::unique_ptr<Engine> engine;
    struct Assist {
        std::unique_ptr<Engine> branch;
        Json response;
    };
    std::optional<Assist> assist;
};

std::mutex& registry_mutex() {
    static std::mutex mutex;
    return mutex;
}

struct Slot {
    std::mutex serial;
    std::unique_ptr<Session> session;
    // Access to the pointer is protected by registry_mutex, never by serial.
    std::shared_ptr<std::atomic_bool> generation;
};

auto& registry() {
    static std::unordered_map<std::string, std::shared_ptr<Slot>> sessions;
    return sessions;
}

// ---------- 文本和引擎可选访问器探测 ----------

template <typename T>
std::optional<std::string> optional_text_from(T&& value) {
    using V = std::remove_cvref_t<T>;
    if constexpr (requires { value.has_value(); }) {
        if (!value.has_value()) return std::nullopt;
        using Inner = std::remove_cvref_t<decltype(*value)>;
        if constexpr (std::is_same_v<Inner, std::string>) {
            if (value->empty()) return std::nullopt;
            return *value;
        } else if constexpr (std::is_convertible_v<Inner, std::string_view>) {
            if constexpr (std::is_pointer_v<Inner>) {
                if (*value == nullptr) return std::nullopt;
            }
            std::string text(*value);
            if (text.empty()) return std::nullopt;
            return text;
        } else {
            return std::nullopt;
        }
    } else if constexpr (std::is_same_v<V, std::string>) {
        if (value.empty()) return std::nullopt;
        return value;
    } else if constexpr (std::is_same_v<V, std::string_view>
                         || std::is_same_v<V, const char*>
                         || std::is_same_v<V, char*>) {
        if constexpr (std::is_pointer_v<V>) {
            if (value == nullptr) return std::nullopt;
        }
        std::string text(value);
        if (text.empty()) return std::nullopt;
        return text;
    } else if constexpr (std::is_convertible_v<T, std::string_view>) {
        std::string text(value);
        if (text.empty()) return std::nullopt;
        return text;
    } else {
        return std::nullopt;
    }
}

template <typename S>
bool convert_leaf_status(const S& status, LeafSnapshot& out) {
    if constexpr (requires { status.has_value(); }) {
        if (!status.has_value()) return false;
        return convert_leaf_status(*status, out);
    } else if constexpr (requires { status.mode; status.total; status.heuristic; }) {
        out.mode = std::string(status.mode);
        out.total = static_cast<std::size_t>(status.total);
        out.heuristic = static_cast<std::size_t>(status.heuristic);
        if constexpr (requires { status.reason; }) {
            out.reason = optional_text_from(status.reason);
        }
        return true;
    } else {
        return false;
    }
}

// requires 表达式必须依赖模板参数；放在模板函数内才能安全探测未公开成员。
template <typename E>
EngineSnapshot inspect_engine_impl(E& engine) {
    EngineSnapshot snapshot;
    if constexpr (requires(E& e) { e.opening_source(); }) {
        snapshot.has_opening_source = true;
        snapshot.opening_source = optional_text_from(engine.opening_source());
    } else if constexpr (requires(E& e) { e.get_opening_source(); }) {
        snapshot.has_opening_source = true;
        snapshot.opening_source = optional_text_from(engine.get_opening_source());
    }

    if constexpr (requires(E& e) { e.leaf_eval_status(); }) {
        snapshot.has_leaf_status = convert_leaf_status(engine.leaf_eval_status(), snapshot.leaf);
    } else if constexpr (requires(E& e) { e.deep_search.leaf_eval_status(); }) {
        snapshot.has_leaf_status =
            convert_leaf_status(engine.deep_search.leaf_eval_status(), snapshot.leaf);
    } else if constexpr (requires(E& e) { e.deep_search().leaf_eval_status(); }) {
        snapshot.has_leaf_status =
            convert_leaf_status(engine.deep_search().leaf_eval_status(), snapshot.leaf);
    } else if constexpr (requires(E& e) { e.deep_search->leaf_eval_status(); }) {
        snapshot.has_leaf_status =
            convert_leaf_status(engine.deep_search->leaf_eval_status(), snapshot.leaf);
    }
    return snapshot;
}

EngineSnapshot inspect_engine(Engine& engine) {
    return inspect_engine_impl<Engine>(engine);
}

LeafSnapshot read_leaf_status(Engine& engine, const EngineSnapshot& snapshot) {
    if (snapshot.has_leaf_status) return snapshot.leaf;
    LeafSnapshot out;
#if __has_include("leaf/leaf.hpp") || __has_include("gomoku/leaf.hpp") || __has_include("leaf.hpp")
    const LeafEvalStats& stats = leaf_eval_stats();
    out.total = stats.total;
    out.heuristic = stats.heuristic;
    if (!stats.reason.empty()) out.reason = stats.reason;
    out.mode = out.heuristic > 0 ? "heuristic" : "not_triggered";
#else
    (void)engine;
#endif
    return out;
}

std::optional<std::string> derive_opening_source(const Board& board, const int player,
                                                 const TurnAnalysis& analysis) {
    const auto& candidates = analysis.part3_candidates;
    if (candidates.type == "direct" && candidates.reason == "opening-book") {
        return std::string("book");
    }
    constexpr std::string_view prefix = "opening-";
    if (candidates.reason.compare(0, prefix.size(), prefix.data(), prefix.size()) == 0
        && candidates.reason.size() > prefix.size()) {
        return candidates.reason.substr(prefix.size());
    }
    if (candidates.type == "fallback"
        && (candidates.reason.empty() || candidates.reason == "none")) {
#if __has_include("book/book.hpp") || __has_include("gomoku/book.hpp") || __has_include("opening_book.hpp")
        static const OpeningBook book;
        if (book.lookup(board, player).has_value()) return std::string("candidate");
#endif
    }
    return std::nullopt;
}

// ---------- 棋盘规则辅助（与 gomoku/game.py 相同的成五判定，不参与选点） ----------

bool check_win(const Board& board, const int r, const int c, const int player) {
    constexpr int directions[4][2] = {{1, 0}, {0, 1}, {1, 1}, {1, -1}};
    for (const auto& direction : directions) {
        const int dr = direction[0];
        const int dc = direction[1];
        int count = 1;
        for (const int step : {1, 2, 3, 4}) {
            const int nr = r + dr * step;
            const int nc = c + dc * step;
            if (nr < 0 || nr >= SIZE || nc < 0 || nc >= SIZE || board[nr][nc] != player) {
                break;
            }
            ++count;
        }
        for (const int step : {1, 2, 3, 4}) {
            const int nr = r - dr * step;
            const int nc = c - dc * step;
            if (nr < 0 || nr >= SIZE || nc < 0 || nc >= SIZE || board[nr][nc] != player) {
                break;
            }
            ++count;
        }
        if (count >= 5) return true;
    }
    return false;
}

int current_player_of(const Session& session) {
    return session.moves.size() % 2 == 0 ? BLACK : WHITE;
}

bool board_has_empty(const Board& board) {
    for (const auto& row : board) {
        for (const int cell : row) {
            if (cell == EMPTY) return true;
        }
    }
    return false;
}

std::optional<Point> fallback_legal_move(const Board& board) {
    if (board[7][7] == EMPTY) return Point{7, 7};
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) {
            if (board[r][c] == EMPTY) return Point{r, c};
        }
    }
    return std::nullopt;
}

// ---------- JSON 输出 ----------

Json move_json(const int r, const int c, const int player) {
    Json out = Json::object();
    out["r"] = r;
    out["c"] = c;
    out["player"] = player;
    return out;
}

Json moves_json(const std::vector<EngineMove>& moves) {
    Json out = Json::array();
    for (const auto& move : moves) out.push_back(move_json(move.r, move.c, move.player));
    return out;
}

Json zero_leaf_json() {
    Json out = Json::object();
    out["mode"] = std::string("not_triggered");
    out["total"] = std::size_t{0};
    out["heuristic"] = std::size_t{0};
    out["reason"] = nullptr;
    return out;
}

Json leaf_json(const LeafSnapshot& leaf) {
    Json out = Json::object();
    out["mode"] = leaf.mode;
    out["total"] = leaf.total;
    out["heuristic"] = leaf.heuristic;
    out["reason"] = leaf.reason ? Json(*leaf.reason) : Json(nullptr);
    return out;
}

Json ranked_json(const std::vector<Ranked>& ranked) {
    Json out = Json::array();
    for (const Ranked& row : ranked) {
        Json item = Json::object();
        item["r"] = row.r;
        item["c"] = row.c;
        item["score"] = row.score;
        item["score_complete"] = row.score_complete;
        item["state"] = row.state;
        item["state_name"] = row.state_name;
        item["child_state"] = row.child_state;
        item["forced"] = row.forced;
        item["fatal_ratio"] = row.fatal_ratio;
        out.push_back(std::move(item));
    }
    return out;
}

Json base_response(const std::string& op, const std::string& session_id,
                   const bool ok, const std::optional<std::string>& error) {
    Json out = Json::object();
    out["ok"] = ok;
    out["error"] = error ? Json(*error) : Json(nullptr);
    out["op"] = op;
    out["session"] = session_id;
    out["move"] = nullptr;
    out["ranked"] = Json::array();
    out["all_candidates_checked"] = false;
    out["no_alternative"] = false;
    out["leaf_eval_stats"] = zero_leaf_json();
    out["opening_source"] = nullptr;
    out["winner"] = nullptr;
    out["moves"] = Json::array();
    return out;
}

Json error_response(const std::string& op, const std::string& session_id,
                    const std::string& message) {
    return base_response(op, session_id, false, message);
}

void attach_state(Json& response, const Session& session) {
    Json board = Json::array();
    for (int r = 0; r < SIZE; ++r) {
        for (int c = 0; c < SIZE; ++c) board.push_back(session.board[r][c]);
    }
    response["board"] = std::move(board);
    response["moves"] = moves_json(session.moves);
    response["winner"] = session.winner ? Json(*session.winner) : Json(nullptr);
    response["moveCount"] = session.moves.size();

    const int current = current_player_of(session);
    response["current"] = current;
    response["human"] = session.human_player;
    response["ai"] = 3 - session.human_player;
    response["over"] = session.winner.has_value();
    if (session.moves.empty()) {
        response["last"] = nullptr;
    } else {
        const EngineMove& last = session.moves.back();
        response["last"] = move_json(last.r, last.c, last.player);
    }
    bool can_undo = false;
    for (const auto& move : session.moves) {
        if (move.player == session.human_player) {
            can_undo = true;
            break;
        }
    }
    response["canUndo"] = can_undo;
    response["turn"] = std::string(current == session.human_player ? "human" : "ai");
    if (session.winner.has_value()) {
        if (*session.winner == 0) {
            response["result"] = std::string("draw");
        } else if (*session.winner == session.human_player) {
            response["result"] = std::string("human_win");
        } else {
            response["result"] = std::string("ai_win");
        }
    } else {
        response["result"] = nullptr;
    }
}

// ---------- 请求字段读取 ----------

bool require_int(const Json& object, const char* key, int& out, std::string& error) {
    const Json* value = object.find(key);
    if (!value) {
        error = std::string("缺少字段: ") + key;
        return false;
    }
    if (!value->get_int(out)) {
        error = std::string("字段必须为整数: ") + key;
        return false;
    }
    return true;
}

bool optional_int(const Json& object, const char* key, int& out, bool& present,
                  std::string& error) {
    present = false;
    const Json* value = object.find(key);
    if (!value || value->is_null()) return true;
    if (!value->get_int(out)) {
        error = std::string("字段必须为整数: ") + key;
        return false;
    }
    present = true;
    return true;
}

bool parse_session_id(const Json& request, std::string& session_id, std::string& error) {
    const Json* value = request.find("session");
    if (!value || value->is_null()) {
        session_id = "default";
        return true;
    }
    if (!value->get_string(session_id) || session_id.empty()) {
        error = "session 必须为非空字符串";
        return false;
    }
    return true;
}

bool parse_human_player(const Json& request, int& human, std::string& error) {
    int value = 0;
    bool present = false;
    for (const char* key : {"human", "human_player"}) {
        if (!optional_int(request, key, value, present, error)) return false;
        if (present) {
            if (value != BLACK && value != WHITE) {
                error = "human 必须为 1（黑）或 2（白）";
                return false;
            }
            human = value;
        }
    }
    return true;
}

struct MoveBatch {
    Board board{};
    std::vector<EngineMove> moves;
    std::optional<int> winner;
};

bool parse_move_batch(const Json& value, MoveBatch& out, std::string& error) {
    if (!value.is_array()) {
        error = "moves 必须为数组";
        return false;
    }
    out = MoveBatch{};
    const auto& array = value.items();
    if (array.size() > static_cast<std::size_t>(SIZE * SIZE)) {
        error = "moves 超出棋盘容量";
        return false;
    }
    for (std::size_t i = 0; i < array.size(); ++i) {
        const Json& item = array[i];
        if (!item.is_object()) {
            error = "moves 元素必须为对象";
            return false;
        }
        int r = 0;
        int c = 0;
        int player = 0;
        if (!require_int(item, "r", r, error)
            || !require_int(item, "c", c, error)
            || !require_int(item, "player", player, error)) {
            error = "moves[" + std::to_string(i) + "]: " + error;
            return false;
        }
        if (r < 0 || r >= SIZE || c < 0 || c >= SIZE) {
            error = "坐标越界";
            return false;
        }
        if (player != BLACK && player != WHITE) {
            error = "player 必须为 1（黑）或 2（白）";
            return false;
        }
        if (out.board[r][c] != EMPTY) {
            error = "该位置已有棋子";
            return false;
        }
        const int expected = (i % 2 == 0) ? BLACK : WHITE;
        if (player != expected) {
            error = "moves 第 " + std::to_string(i + 1) + " 手玩家顺序非法";
            return false;
        }
        out.board[r][c] = player;
        out.moves.push_back(EngineMove{r, c, player});
        if (check_win(out.board, r, c, player)) {
            if (i + 1 != array.size()) {
                error = "棋局结束后仍有落子";
                return false;
            }
            out.winner = player;
        }
    }
    if (!out.winner.has_value() && out.moves.size() == static_cast<std::size_t>(SIZE * SIZE)) {
        out.winner = 0;
    }
    return true;
}

MoveBatch batch_from_existing(const Session& session) {
    MoveBatch batch;
    batch.moves = session.moves;
    for (const auto& move : session.moves) {
        batch.board[move.r][move.c] = move.player;
        if (check_win(batch.board, move.r, move.c, move.player)) {
            batch.winner = move.player;
        }
    }
    if (!batch.winner.has_value()
        && batch.moves.size() == static_cast<std::size_t>(SIZE * SIZE)) {
        batch.winner = 0;
    }
    return batch;
}

void replay_engine(Session& session, const std::vector<EngineMove>& moves) {
    if (!session.engine) session.engine = std::make_unique<Engine>();
    session.assist.reset();
    session.engine->reset(std::span<const EngineMove>(moves));
}

void attach_engine_decision(Json& response, Engine& engine, const Board& board,
                            const int player, const TurnAnalysis& analysis,
                            const EngineMove& move) {
    const EngineSnapshot snapshot = inspect_engine(engine);
    const LeafSnapshot leaf = read_leaf_status(engine, snapshot);
    std::optional<std::string> source;
    if (snapshot.has_opening_source) {
        source = snapshot.opening_source;
    } else {
        source = derive_opening_source(board, player, analysis);
    }
    response["move"] = move_json(move.r, move.c, move.player);
    response["ranked"] = ranked_json(analysis.part4_result.ranked);
    response["all_candidates_checked"] = analysis.part4_result.all_candidates_checked;
    response["no_alternative"] = analysis.part4_result.no_alternative;
    response["leaf_eval_stats"] = leaf_json(leaf);
    response["opening_source"] = source ? Json(*source) : Json(nullptr);
}

// ---------- 协议动作 ----------

Json handle_reset(const Json& request, const std::string& session_id, Slot& slot) {
    int human = BLACK;
    std::string error;
    if (!parse_human_player(request, human, error)) {
        return error_response("reset", session_id, error);
    }
    auto session = std::make_unique<Session>();
    session->human_player = human;
    // 新局新建 Engine，重新抽取开局方向；reset() 本身保留旧方向。
    session->engine = std::make_unique<Engine>();
    Json response = base_response("reset", session_id, true, std::nullopt);
    attach_state(response, *session);
    slot.session = std::move(session);
    return response;
}

Json handle_move(const Json& request, const std::string& session_id, Session& session) {
    int r = 0;
    int c = 0;
    int player = 0;
    std::string error;
    if (!require_int(request, "r", r, error)
        || !require_int(request, "c", c, error)
        || !require_int(request, "player", player, error)) {
        return error_response("move", session_id, error);
    }
    if (session.winner.has_value()) {
        return error_response("move", session_id, "棋局已结束");
    }
    if (player != BLACK && player != WHITE) {
        return error_response("move", session_id, "player 必须为 1（黑）或 2（白）");
    }
    if (r < 0 || r >= SIZE || c < 0 || c >= SIZE) {
        return error_response("move", session_id, "坐标越界");
    }
    if (player != current_player_of(session)) {
        return error_response("move", session_id, "还没轮到该方落子");
    }
    if (session.board[r][c] != EMPTY) {
        return error_response("move", session_id, "该位置已有棋子");
    }

    // Discard the whole overlay before either accepting or ignoring the hint.
    session.assist.reset();
    session.board[r][c] = player;
    try {
        if (!session.engine) session.engine = std::make_unique<Engine>();
        session.engine->on_move(session.board, r, c, player);
    } catch (const std::exception& exception) {
        session.board[r][c] = EMPTY;
        return error_response("move", session_id,
                              std::string("引擎落子失败: ") + exception.what());
    }
    session.moves.push_back(EngineMove{r, c, player});
    if (check_win(session.board, r, c, player)) {
        session.winner = player;
    } else if (session.moves.size() == static_cast<std::size_t>(SIZE * SIZE)) {
        session.winner = 0;
    }

    Json response = base_response("move", session_id, true, std::nullopt);
    attach_state(response, session);
    response["move"] = move_json(r, c, player);
    return response;
}

Json handle_analyze(const Json& request, const std::string& session_id, Session& session,
                    const std::atomic_bool& cancelled) {
    int player = current_player_of(session);
    bool has_player = false;
    std::string error;
    if (!optional_int(request, "player", player, has_player, error)) {
        return error_response("analyze", session_id, error);
    }
    if (player != BLACK && player != WHITE) {
        return error_response("analyze", session_id, "player 必须为 1（黑）或 2（白）");
    }
    if (session.winner.has_value()) {
        Json response = base_response("analyze", session_id, true, std::nullopt);
        attach_state(response, session);
        return response;
    }
    if (player != current_player_of(session)) {
        return error_response("analyze", session_id, "还没轮到该方落子");
    }
    if (!board_has_empty(session.board)) {
        Json response = base_response("analyze", session_id, true, std::nullopt);
        attach_state(response, session);
        return response;
    }

    std::optional<Point> forbidden;
    if (const Json* fval = request.find("forbidden_root_move")) {
        if (!fval->is_null()) {
            if (!fval->is_array() || fval->items().size() != 2) {
                return error_response("analyze", session_id, "forbidden_root_move 必须为 [r, c] 或 null");
            }
            int fr = 0, fc = 0;
            if (!fval->items()[0].get_int(fr) || !fval->items()[1].get_int(fc)) {
                return error_response("analyze", session_id, "forbidden_root_move 坐标必须为整数");
            }
            if (fr < 0 || fr >= SIZE || fc < 0 || fc >= SIZE) {
                return error_response("analyze", session_id, "forbidden_root_move 坐标越界");
            }
            forbidden = Point{fr, fc};
        }
    }
    double temp_scale = 1.0;
    if (const Json* tval = request.find("temp_scale")) {
        if (!tval->is_null()) {
            double parsed_scale = 1.0;
            if (tval->get_double(parsed_scale)) {
                temp_scale = parsed_scale;
            } else {
                return error_response("analyze", session_id, "temp_scale 必须为数值");
            }
            if (!(temp_scale > 0.0) || !std::isfinite(temp_scale)) {
                return error_response("analyze", session_id, "temp_scale 必须大于 0");
            }
        }
    }

    bool active_play = false;
    try {
        SearchCancellation guard(cancelled);
        SearchCancellation::check();
        if (!session.engine) session.engine = std::make_unique<Engine>();
        // 分析使用棋盘副本；真实棋盘、着法与胜负只由 move/undo/rebuild/reset 改变。
        Board analysis_board = session.board;
        std::string purpose;
        if (const auto* field = request.find("purpose"); field && !field->is_null() &&
            (!field->get_string(purpose) || (purpose != "assist" && purpose != "play"))) {
            return error_response("analyze", session_id, "invalid purpose");
        }
        const bool assist = purpose == "assist";
        if (assist && (forbidden || temp_scale != 1.0))
            return error_response("analyze", session_id, "assist requires default search options");
        if (assist && session.assist) return session.assist->response;
        struct RestoreStats {
            std::optional<LeafEvalStats> saved;
            ~RestoreStats() { if (saved) leaf_eval_stats() = std::move(*saved); }
        } stats;
        std::unique_ptr<Engine> branch;
        if (assist) {
            stats.saved = leaf_eval_stats();
            branch = session.engine->fork_assist(analysis_board);
        }
        Engine& target = branch ? *branch : *session.engine;
        active_play = !assist;
        const TurnAnalysis analysis = target.analyze_turn(analysis_board, player, false, forbidden, temp_scale);
        SearchCancellation::check();
        std::optional<Point> move = analysis.part4_result.move;
        if (move && (move->first < 0 || move->first >= SIZE || move->second < 0
                     || move->second >= SIZE
                     || session.board[move->first][move->second] != EMPTY)) {
            move.reset();
        }
        if (!move && !forbidden) move = fallback_legal_move(session.board);
        if (!move) {
            Json response = base_response("analyze", session_id, true, std::nullopt);
            attach_state(response, session);
            response["move"] = Json(nullptr);
            response["ranked"] = ranked_json(analysis.part4_result.ranked);
            response["all_candidates_checked"] = analysis.part4_result.all_candidates_checked;
            response["no_alternative"] = analysis.part4_result.no_alternative || forbidden.has_value();
            return response;
        }
        Json response = base_response("analyze", session_id, true, std::nullopt);
        attach_state(response, session);
        attach_engine_decision(response, target, session.board, player, analysis,
                               EngineMove{move->first, move->second, player});
        if (assist) {
            response["assist"] = true;
            response["inherited_win"] = analysis.part3_candidates.reason == "inherited-win";
            session.assist.emplace(Session::Assist{std::move(branch), response});
        }
        return response;
    } catch (const SearchCancelled&) {
        // A hint owns its fork. For live searches discard partially expanded
        // nodes and reconstruct from committed moves after removing the guard.
        if (active_play) replay_engine(session, session.moves);
        auto response = error_response("analyze", session_id, "search cancelled");
        response["cancelled"] = true;
        return response;
    } catch (const std::exception& exception) {
        return error_response("analyze", session_id,
                              std::string("引擎分析失败: ") + exception.what());
    }
}

Json handle_undo(const Json& request, const std::string& session_id, Session& session) {
    std::string error;
    int human = session.human_player;
    if (!parse_human_player(request, human, error)) {
        return error_response("undo", session_id, error);
    }
    std::string by = "human";
    if (const Json* value = request.find("by")) {
        if (!value->is_null()) {
            if (!value->get_string(by)) {
                return error_response("undo", session_id, "by 必须为字符串");
            }
            if (by.empty()) by = "human";
        }
    }
    if (by != "human" && by != "ai" && by != "last") {
        return error_response("undo", session_id, "by 必须为 human、ai 或 last");
    }
    if (session.human_player != human) session.assist.reset();
    session.human_player = human;

    std::size_t cut = session.moves.size();
    const int target = by == "human" ? session.human_player
        : (by == "ai" ? 3 - session.human_player : EMPTY);
    if (by == "last") {
        if (!session.moves.empty()) cut = session.moves.size() - 1;
    } else {
        bool found = false;
        for (std::size_t i = session.moves.size(); i > 0; --i) {
            if (session.moves[i - 1].player == target) {
                cut = i - 1;
                found = true;
                break;
            }
        }
        if (!found) cut = session.moves.size();
    }

    if (cut < session.moves.size()) {
        std::vector<EngineMove> remaining(session.moves.begin(),
                                          session.moves.begin()
                                              + static_cast<std::ptrdiff_t>(cut));
        Board board{};
        for (const auto& move : remaining) board[move.r][move.c] = move.player;
        try {
            // Game 层只回退着法，引擎必须全盘重建，避免旧状态表残留幽灵子。
            replay_engine(session, remaining);
        } catch (const std::exception& exception) {
            return error_response("undo", session_id,
                                  std::string("引擎重建失败: ") + exception.what());
        }
        session.moves = std::move(remaining);
        session.board = board;
        session.winner.reset();
    }

    Json response = base_response("undo", session_id, true, std::nullopt);
    attach_state(response, session);
    return response;
}

Json handle_rebuild(const Json& request, const std::string& session_id, Session& session) {
    MoveBatch batch;
    std::string error;
    const Json* moves_field = request.find("moves");
    if (moves_field && !moves_field->is_null()) {
        if (!parse_move_batch(*moves_field, batch, error)) {
            return error_response("rebuild", session_id, error);
        }
        // parse_move_batch 已按顺序验证
    } else {
        batch = batch_from_existing(session);
    }
    try {
        // 中途重建保留当前 Engine（含开局方向），只重置内部状态与搜索树。
        replay_engine(session, batch.moves);
    } catch (const std::exception& exception) {
        return error_response("rebuild", session_id,
                              std::string("引擎重建失败: ") + exception.what());
    }
    session.board = batch.board;
    session.moves = std::move(batch.moves);
    session.winner = batch.winner;

    Json response = base_response("rebuild", session_id, true, std::nullopt);
    attach_state(response, session);
    return response;
}

std::string execute(const Json& request, const std::string& op, const std::string& id,
                    const std::shared_ptr<Slot>& slot, const std::shared_ptr<std::atomic_bool>& flag) {
    std::lock_guard lock(slot->serial);
    try {
        if (op == "reset") return handle_reset(request, id, *slot).dump();
        if (op == "close") {
            auto response = base_response("close", id, true, std::nullopt);
            if (slot->session) attach_state(response, *slot->session);
            slot->session.reset();
            return response.dump();
        }
        if (!slot->session) {
            auto fresh = std::make_unique<Session>();
            fresh->engine = std::make_unique<Engine>();
            slot->session = std::move(fresh);
        }
        auto& session = *slot->session;
        if (op == "move") return handle_move(request, id, session).dump();
        if (op == "analyze") return handle_analyze(request, id, session, *flag).dump();
        if (op == "undo") return handle_undo(request, id, session).dump();
        return handle_rebuild(request, id, session).dump();
    } catch (const std::exception& e) {
        return error_response(op, id, e.what()).dump();
    }
}

}  // namespace

std::function<std::string()> prepare_request(const std::string& request) {
    std::string op, id, error;
    auto ready = [](Json response) {
        return [response = std::move(response)] { return response.dump(); };
    };
    try {
        auto parsed = Json::parse(request);
        if (!parsed.is_object()) return ready(error_response("", "", "请求必须为 JSON 对象"));
        const Json* field = parsed.find("op");
        if (!field || !field->get_string(op) || op.empty())
            return ready(error_response("", "", "缺少字符串字段: op"));
        if (!parse_session_id(parsed, id, error)) return ready(error_response(op, "", error));
        if (op != "reset" && op != "move" && op != "undo" && op != "rebuild" &&
            op != "close" && op != "cancel" && op != "analyze")
            return ready(error_response(op, id, "未知 op: " + op));

        std::lock_guard lock(registry_mutex());
        auto& sessions = registry();
        auto it = sessions.find(id);
        if (op != "analyze" && it != sessions.end()) {
            auto& flag = it->second->generation;
            if (flag) flag->store(true, std::memory_order_relaxed);
            flag.reset();
        }
        if (op == "cancel") return ready(base_response(op, id, true, std::nullopt));
        if (it == sessions.end()) it = sessions.emplace(id, std::make_shared<Slot>()).first;
        auto slot = it->second;
        if (op == "analyze" && !slot->generation)
            slot->generation = std::make_shared<std::atomic_bool>(false);
        auto flag = slot->generation;
        return [slot, flag, parsed = std::move(parsed), op, id] {
            auto result = execute(parsed, op, id, slot, flag);
            if (op == "close") {
                std::lock_guard lock(registry_mutex());
                // A later queued request must keep using this same slot.
                if (slot.use_count() == 2) registry().erase(id);
            }
            return result;
        };
    } catch (const std::exception& e) {
        return ready(error_response(op, id, std::string("invalid request: ") + e.what()));
    }
}

std::string handle_json(const std::string& request) {
    return prepare_request(request)();
}

}  // namespace gomoku

