#pragma once

#include "core/types.h"
#include <string>

namespace ewn {
namespace botzone {

// Botzone 0-based coordinates: x_bz = row in [0,4], y_bz = col in [0,4]
inline constexpr bool bz_coords_valid(int x_bz, int y_bz) {
    return x_bz >= 0 && x_bz < BOARD_SIZE && y_bz >= 0 && y_bz < BOARD_SIZE;
}

inline constexpr int bz_to_sq(int x_bz, int y_bz) {
    return make_sq(x_bz, y_bz);
}

inline constexpr void sq_to_bz(int sq, int& x_bz, int& y_bz) {
    x_bz = sq_row(sq);
    y_bz = sq_col(sq);
}

// Botzone board value: 0=empty, 1..6=Red 1..6, -1..-6=Blue 1..6
inline constexpr int8_t bz_cell_to_piece(int v) {
    if (v == 0) return -1;
    if (v >= 1 && v <= 6) return static_cast<int8_t>(v - 1);
    if (v >= -6 && v <= -1) return static_cast<int8_t>(PIECES_SIDE + (-v - 1));
    return -2; // invalid
}

inline constexpr int piece_to_bz_cell(int8_t p) {
    if (p < 0) return 0;
    if (p < PIECES_SIDE) return static_cast<int>(p) + 1;
    return -(static_cast<int>(p - PIECES_SIDE) + 1);
}

enum class RequestPhase {
    UNKNOWN = 0,
    LAYOUT,
    MOVE
};

struct BotzoneRequest {
    RequestPhase phase           = RequestPhase::UNKNOWN;
    uint8_t      color           = RED;   // 0=Red, 1=Blue
    int          dice            = 0;     // 1..6 for MOVE phase
    State        state{};                 // built directly from board[x][y] for MOVE phase
    int          time_limit_ms   = 1000;  // parsed dynamically from JSON time_limit
    int          memory_limit_mb = 256;   // parsed dynamically from JSON memory_limit
    int          turn_index      = 0;     // responses.size()
    int          opp_code        = -1;
    int          red_code        = -1;
    int          blue_code       = -1;
};

// Parses Botzone single-line JSON input into BotzoneRequest.
bool parse_botzone_input(const std::string& json_line, BotzoneRequest& out_req,
                         std::string& err_msg);

// Formats compact single-line JSON response for layout phase (using code in [0,719])
std::string format_layout_response(int code);

// Formats compact single-line JSON response for layout phase (using 1..6 layout array)
std::string format_layout_array_response(const int layout[6]);

// Formats compact single-line JSON response for move phase (0-based x=row, y=col)
std::string format_move_response(Move m);

// Formats move response with compact platform telemetry in Botzone's "debug" field
std::string format_move_response_debug(Move m, const SearchResult& sr);

// End-to-end handler: parses one JSON request line, computes layout or best move, returns JSON line.
// If override_time_ms > 0, overrides JSON time_limit for local benchmarking.
// If emit_debug is true, appends compact search telemetry ("debug":"d6/7 n820k 612ms S avx2").
std::string handle_botzone_line(const std::string& json_line, uint64_t opening_seed = 0,
                                int override_time_ms = 0, bool emit_debug = false,
                                bool use_mpc = false, int mpc_preset = 1);

} // namespace botzone
} // namespace ewn
