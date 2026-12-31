#pragma once

#include "cli/game_session.h"
#include <string>

namespace ewn {
namespace cli {

#ifdef EWN_LEGACY_FIXTURE_WRITER
// 仅供兼容性测试生成 V1 样例。
bool save_game(const GameSession& session, const std::string& filepath, std::string& err_msg);
#endif

// Atomically loads & validates a save file into a temporary GameSession.
// Only overwrites `session` if every validation check succeeds; otherwise `session` is untouched.
bool load_game(GameSession& session, const std::string& filepath, std::string& err_msg);

} // namespace cli
} // namespace ewn
