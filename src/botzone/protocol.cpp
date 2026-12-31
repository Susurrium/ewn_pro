#include "botzone/protocol.h"
#include "core/board.h"
#include "core/eval_nnue.h"
#include "core/opening.h"
#include "core/search.h"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>
#include <vector>

namespace ewn {
namespace botzone {

namespace {

// ============================================================
// Lightweight RFC-8259 compliant pure C++17 JSON DOM parser
// Zero external dependencies; identical behavior locally and on Botzone.
// ============================================================
struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type                              type = Type::Null;
    bool                              bval = false;
    double                            nval = 0.0;
    std::string                       sval;
    std::vector<JsonValue>            aval;
    std::map<std::string, JsonValue>  oval;

    bool is_null()   const { return type == Type::Null; }
    bool is_bool()   const { return type == Type::Bool; }
    bool is_number() const { return type == Type::Number; }
    bool is_string() const { return type == Type::String; }
    bool is_array()  const { return type == Type::Array; }
    bool is_object() const { return type == Type::Object; }

    const JsonValue* get(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        auto it = oval.find(key);
        return (it != oval.end()) ? &it->second : nullptr;
    }

    int as_int(int fallback = 0) const {
        if (type == Type::Number) return static_cast<int>(std::llround(nval));
        if (type == Type::String) {
            try { return std::stoi(sval); } catch (...) {}
        }
        return fallback;
    }

    double as_double(double fallback = 0.0) const {
        if (type == Type::Number) return nval;
        if (type == Type::String) {
            try { return std::stod(sval); } catch (...) {}
        }
        return fallback;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : str_(s), pos_(0) {}

    bool parse(JsonValue& out, std::string& err) {
        skip_ws();
        if (!parse_value(out, err)) return false;
        skip_ws();
        if (pos_ != str_.size()) {
            err = "Unexpected trailing characters in JSON.";
            return false;
        }
        return true;
    }

private:
    const std::string& str_;
    size_t             pos_;

    void skip_ws() {
        while (pos_ < str_.size() &&
               std::isspace(static_cast<unsigned char>(str_[pos_]))) {
            ++pos_;
        }
    }

    bool parse_value(JsonValue& out, std::string& err) {
        skip_ws();
        if (pos_ >= str_.size()) {
            err = "Unexpected end of JSON input.";
            return false;
        }
        char c = str_[pos_];
        if (c == '{') return parse_object(out, err);
        if (c == '[') return parse_array(out, err);
        if (c == '"') {
            out.type = JsonValue::Type::String;
            return parse_string(out.sval, err);
        }
        if (c == 't') return parse_literal("true", JsonValue::Type::Bool, true, out, err);
        if (c == 'f') return parse_literal("false", JsonValue::Type::Bool, false, out, err);
        if (c == 'n') return parse_literal("null", JsonValue::Type::Null, false, out, err);
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return parse_number(out, err);
        }
        err = std::string("Unexpected JSON token: ") + c;
        return false;
    }

    bool parse_literal(const char* lit, JsonValue::Type t, bool bv,
                       JsonValue& out, std::string& err) {
        size_t len = std::strlen(lit);
        if (str_.compare(pos_, len, lit) != 0) {
            err = std::string("Expected literal: ") + lit;
            return false;
        }
        pos_ += len;
        out.type = t;
        out.bval = bv;
        return true;
    }

    bool parse_number(JsonValue& out, std::string& err) {
        size_t start = pos_;
        if (str_[pos_] == '-') ++pos_;
        if (pos_ >= str_.size() || !std::isdigit(static_cast<unsigned char>(str_[pos_]))) {
            err = "Invalid JSON number.";
            return false;
        }
        while (pos_ < str_.size() && std::isdigit(static_cast<unsigned char>(str_[pos_]))) ++pos_;
        if (pos_ < str_.size() && str_[pos_] == '.') {
            ++pos_;
            while (pos_ < str_.size() && std::isdigit(static_cast<unsigned char>(str_[pos_]))) ++pos_;
        }
        if (pos_ < str_.size() && (str_[pos_] == 'e' || str_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < str_.size() && (str_[pos_] == '+' || str_[pos_] == '-')) ++pos_;
            while (pos_ < str_.size() && std::isdigit(static_cast<unsigned char>(str_[pos_]))) ++pos_;
        }
        char* endptr = nullptr;
        double v = std::strtod(str_.c_str() + start, &endptr);
        if (endptr != str_.c_str() + pos_) {
            err = "Failed to parse JSON number.";
            return false;
        }
        out.type = JsonValue::Type::Number;
        out.nval = v;
        return true;
    }

    bool parse_string(std::string& out, std::string& err) {
        if (pos_ >= str_.size() || str_[pos_] != '"') {
            err = "Expected '\"' at start of string.";
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < str_.size()) {
            char c = str_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= str_.size()) {
                    err = "Unterminated escape sequence in string.";
                    return false;
                }
                char esc = str_[pos_++];
                switch (esc) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > str_.size()) {
                            err = "Invalid \\u escape.";
                            return false;
                        }
                        unsigned int cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = str_[pos_++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<unsigned int>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned int>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned int>(h - 'A' + 10);
                            else { err = "Invalid hex in \\u escape."; return false; }
                        }
                        if (cp < 0x80) {
                            out.push_back(static_cast<char>(cp));
                        } else if (cp < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default:
                        err = "Unknown escape sequence.";
                        return false;
                }
            } else {
                out.push_back(c);
            }
        }
        err = "Unterminated JSON string.";
        return false;
    }

    bool parse_array(JsonValue& out, std::string& err) {
        ++pos_; // skip '['
        out.type = JsonValue::Type::Array;
        out.aval.clear();
        skip_ws();
        if (pos_ < str_.size() && str_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (true) {
            JsonValue elem;
            if (!parse_value(elem, err)) return false;
            out.aval.push_back(std::move(elem));
            skip_ws();
            if (pos_ >= str_.size()) {
                err = "Unterminated JSON array.";
                return false;
            }
            if (str_[pos_] == ']') {
                ++pos_;
                return true;
            }
            if (str_[pos_] != ',') {
                err = "Expected ',' or ']' in JSON array.";
                return false;
            }
            ++pos_;
        }
    }

    bool parse_object(JsonValue& out, std::string& err) {
        ++pos_; // skip '{'
        out.type = JsonValue::Type::Object;
        out.oval.clear();
        skip_ws();
        if (pos_ < str_.size() && str_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (true) {
            skip_ws();
            std::string key;
            if (!parse_string(key, err)) return false;
            skip_ws();
            if (pos_ >= str_.size() || str_[pos_] != ':') {
                err = "Expected ':' after JSON object key.";
                return false;
            }
            ++pos_;
            JsonValue val;
            if (!parse_value(val, err)) return false;
            out.oval[std::move(key)] = std::move(val);
            skip_ws();
            if (pos_ >= str_.size()) {
                err = "Unterminated JSON object.";
                return false;
            }
            if (str_[pos_] == '}') {
                ++pos_;
                return true;
            }
            if (str_[pos_] != ',') {
                err = "Expected ',' or '}' in JSON object.";
                return false;
            }
            ++pos_;
        }
    }
};

int parse_time_limit_ms(const JsonValue* val, int default_ms) {
    if (!val || val->is_null()) return default_ms;
    double raw = val->as_double(-1.0);
    if (raw <= 0.0) return default_ms;
    // Botzone normally reports time_limit in seconds (e.g., 1, 2, 1.0).
    // If a test harness passes milliseconds (> 60), honor it directly.
    if (raw <= 60.0) {
        return std::max(50, static_cast<int>(std::llround(raw * 1000.0)));
    }
    return std::max(50, static_cast<int>(std::llround(raw)));
}

} // namespace

bool parse_botzone_input(const std::string& json_line, BotzoneRequest& out_req,
                         std::string& err_msg) {
    init_core();
    JsonValue root;
    JsonParser parser(json_line);
    if (!parser.parse(root, err_msg)) {
        return false;
    }
    if (!root.is_object()) {
        err_msg = "Root JSON value must be an object.";
        return false;
    }

    out_req = BotzoneRequest{};

    // Extract current request object:
    // Standard Botzone mode: {"requests":[...], "responses":[...], "time_limit":..., "memory_limit":...}
    // Keep-running subsequent turn mode: direct request object {"phase":...}
    const JsonValue* req_ptr = nullptr;
    JsonValue parsed_string_req;

    const JsonValue* reqs = root.get("requests");
    if (reqs && reqs->is_array() && !reqs->aval.empty()) {
        size_t turn_idx = 0;
        const JsonValue* resps = root.get("responses");
        if (resps && resps->is_array()) {
            turn_idx = resps->aval.size();
        }
        if (turn_idx >= reqs->aval.size()) {
            turn_idx = reqs->aval.size() - 1;
        }
        out_req.turn_index = static_cast<int>(turn_idx);
        req_ptr = &reqs->aval[turn_idx];
    } else if (root.get("phase") != nullptr) {
        req_ptr = &root;
    } else {
        err_msg = "Missing 'requests' array or direct 'phase' object in Botzone input.";
        return false;
    }

    // Handle stringified JSON request if present
    if (req_ptr->is_string()) {
        JsonParser sub_parser(req_ptr->sval);
        if (!sub_parser.parse(parsed_string_req, err_msg)) {
            return false;
        }
        req_ptr = &parsed_string_req;
    }

    if (!req_ptr->is_object()) {
        err_msg = "Active request entry is not a JSON object.";
        return false;
    }

    const JsonValue* phase_v = req_ptr->get("phase");
    if (!phase_v || !phase_v->is_string()) {
        err_msg = "Missing string 'phase' field in request.";
        return false;
    }

    const JsonValue* color_v = req_ptr->get("color");
    if (!color_v) {
        err_msg = "Missing 'color' field in request.";
        return false;
    }
    int color = color_v->as_int(-1);
    if (color != 0 && color != 1) {
        err_msg = "Invalid 'color' field (must be 0 or 1).";
        return false;
    }
    out_req.color = static_cast<uint8_t>(color);

    // Dynamic time_limit & memory_limit
    int default_ms = (phase_v->sval == "layout" && out_req.turn_index == 0) ? 2000 : 1000;
    const JsonValue* tl = root.get("time_limit");
    if (!tl) tl = req_ptr->get("time_limit");
    out_req.time_limit_ms = parse_time_limit_ms(tl, default_ms);

    const JsonValue* ml = root.get("memory_limit");
    if (!ml) ml = req_ptr->get("memory_limit");
    if (ml && !ml->is_null()) {
        int mem = ml->as_int(256);
        if (mem > 0) out_req.memory_limit_mb = mem;
    }

    if (phase_v->sval == "layout") {
        out_req.phase = RequestPhase::LAYOUT;
        return true;
    }

    if (phase_v->sval == "move") {
        out_req.phase = RequestPhase::MOVE;

        const JsonValue* dice_v = req_ptr->get("dice");
        if (!dice_v) {
            err_msg = "Missing 'dice' field in move request.";
            return false;
        }
        int dice = dice_v->as_int(0);
        if (dice < 1 || dice > 6) {
            err_msg = "Invalid 'dice' value (must be 1..6).";
            return false;
        }
        out_req.dice = dice;

        if (const JsonValue* oc = req_ptr->get("opp_code")) out_req.opp_code = oc->as_int(-1);
        if (const JsonValue* rc = req_ptr->get("red_code")) out_req.red_code = rc->as_int(-1);
        if (const JsonValue* bc = req_ptr->get("blue_code")) out_req.blue_code = bc->as_int(-1);

        const JsonValue* board_v = req_ptr->get("board");
        if (!board_v || !board_v->is_array() || board_v->aval.size() != BOARD_SIZE) {
            err_msg = "Invalid or missing 5x5 'board' matrix.";
            return false;
        }

        int8_t board_25[NUM_SQUARES];
        std::memset(board_25, -1, sizeof(board_25));

        for (int x_bz = 0; x_bz < BOARD_SIZE; ++x_bz) {
            const JsonValue& row_v = board_v->aval[x_bz];
            if (!row_v.is_array() || row_v.aval.size() != BOARD_SIZE) {
                err_msg = "Invalid row in 5x5 'board' matrix.";
                return false;
            }
            for (int y_bz = 0; y_bz < BOARD_SIZE; ++y_bz) {
                int cell = row_v.aval[y_bz].as_int(99);
                int8_t p = bz_cell_to_piece(cell);
                if (p == -2) {
                    err_msg = "Invalid piece value in Botzone board matrix.";
                    return false;
                }
                board_25[bz_to_sq(x_bz, y_bz)] = p;
            }
        }

        if (!build_state_from_board(out_req.state, board_25, out_req.color)) {
            err_msg = "Duplicate or invalid pieces while constructing State from board.";
            return false;
        }
        return true;
    }

    err_msg = "Unknown phase: " + phase_v->sval;
    return false;
}

std::string format_layout_response(int code) {
    std::ostringstream oss;
    oss << "{\"response\":{\"code\":" << code << "}}";
    return oss.str();
}

std::string format_layout_array_response(const int layout[6]) {
    std::ostringstream oss;
    oss << "{\"response\":{\"layout\":[";
    for (int i = 0; i < 6; ++i) {
        if (i > 0) oss << ",";
        oss << layout[i];
    }
    oss << "]}}";
    return oss.str();
}

std::string format_move_response(Move m) {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    sq_to_bz(m.from, x0, y0);
    sq_to_bz(m.to, x1, y1);
    std::ostringstream oss;
    oss << "{\"response\":{\"x0\":" << x0
        << ",\"y0\":" << y0
        << ",\"x1\":" << x1
        << ",\"y1\":" << y1 << "}}";
    return oss.str();
}

static char stop_reason_code(SearchStopReason r) {
    switch (r) {
        case SearchStopReason::SINGLE_MOVE:   return '1';
        case SearchStopReason::IMMEDIATE_WIN: return 'W';
        case SearchStopReason::ALL_TB_EXACT:  return 'T';
        case SearchStopReason::EXACT_PROVEN:  return 'P';
        case SearchStopReason::MAX_DEPTH:     return 'M';
        case SearchStopReason::SOFT_BUDGET:   return 'S';
        case SearchStopReason::HARD_TIMEOUT:  return 'H';
        case SearchStopReason::OPENING_BOOK:  return 'B';
        case SearchStopReason::NONE:
        default:                              return '?';
    }
}

std::string format_move_response_debug(Move m, const SearchResult& sr) {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    sq_to_bz(m.from, x0, y0);
    sq_to_bz(m.to, x1, y1);
    std::ostringstream oss;
    oss << "{\"response\":{\"x0\":" << x0
        << ",\"y0\":" << y0
        << ",\"x1\":" << x1
        << ",\"y1\":" << y1
        << "},\"debug\":\"d" << sr.completed_depth << "/" << sr.attempted_depth
        << " n" << (sr.nodes / 1000ULL) << "k "
        << static_cast<int>(sr.elapsed_ms + 0.5) << "ms "
        << stop_reason_code(sr.stop_reason)
        << (nnue_has_avx2_kernel() ? " avx2" : " sse2");
    if (sr.mpc_cutoffs > 0) {
        oss << " mpc" << (sr.mpc_cutoffs / 1000ULL) << "k";
    }
    oss << "\"}";
    return oss.str();
}

std::string handle_botzone_line(const std::string& json_line, uint64_t opening_seed,
                                int override_time_ms, bool emit_debug,
                                bool use_mpc, int mpc_preset) {
    BotzoneRequest req{};
    std::string err;
    if (!parse_botzone_input(json_line, req, err)) {
        return "{\"response\":{},\"debug\":\"" + err + "\"}";
    }

    if (req.phase == RequestPhase::LAYOUT) {
        // Warm up RaceTable, 2-way Chance TT, and 16 MB evalCache during the 2 s layout turn
        warmup_search_tables();
        int code = sample_opening_code(req.color, opening_seed);
        return format_layout_response(code);
    }

    SearchConfig cfg{};
    cfg.max_depth             = 16;
    cfg.time_limit_ms         = (override_time_ms > 0) ? override_time_ms : req.time_limit_ms;
    cfg.use_nnue              = nnue_is_loaded();
    cfg.use_star2             = true;
    cfg.use_per_piece         = true;
    cfg.use_tb_1v1            = true;
    cfg.use_tb_2v1            = true;
    cfg.use_tb_k4             = true;
    cfg.use_opening_book      = true;
    cfg.use_tt                = true;
    cfg.use_canon8_tt         = false;
    cfg.use_canon8_eval_cache = false;
    cfg.use_eval_cache        = true;
    cfg.use_mpc               = use_mpc;
    cfg.mpc_preset            = mpc_preset;
    cfg.mpc_margin_scale      = 1.0f;
    cfg.use_aspiration        = true;
    cfg.aspiration_delta      = 0.06f;
    cfg.use_root_pvs          = true;
    cfg.use_internal_pvs      = false;
    cfg.use_eval_cache_order  = true;
    cfg.use_history_order     = true;
    cfg.hard_budget_ms_1s     = 840;
    cfg.soft_cutoff_mode      = 3;

    SearchResult sr = search_best_move(req.state, req.dice, cfg);
    return emit_debug ? format_move_response_debug(sr.best_move, sr)
                      : format_move_response(sr.best_move);
}

} // namespace botzone
} // namespace ewn
