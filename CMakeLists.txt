cmake_minimum_required(VERSION 3.16)
project(ewn_pro LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)
option(EWN_BUILD_LOCAL "Build interactive terminal application" ON)
if(EWN_BUILD_LOCAL)
    enable_language(C)
    add_subdirectory(third_party)
endif()
if(MSVC)
    add_compile_options(/W4 /O2)
else()
    add_compile_options(-O3 -Wall -Wextra -Wpedantic)
endif()

# Core shared library (pure C++17, zero external dependencies)
add_library(ewn_core STATIC
    src/core/dice_table.cpp
    src/core/board.cpp
    src/core/race_table.cpp
    src/core/tb_k4_reader.cpp
    src/core/nn_features_v2.cpp
    src/core/opening.cpp
    src/core/opening_book.cpp
    src/core/eval_heuristic.cpp
    src/core/eval_nnue.cpp
    src/core/search.cpp
)
target_include_directories(ewn_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Offline endgame solver (1v1 / 2v1 / 1v2 / 3v1 / 1v3 / 2v2 retrograde exact solver; generates tb_k4.bin)
add_executable(endgame_solver
    src/offline/endgame_solver.cpp
    src/core/dice_table.cpp
    src/core/board.cpp
    src/core/race_table.cpp
    src/core/nn_features_v2.cpp
    src/core/opening.cpp
)
target_include_directories(endgame_solver PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

if(EWN_BUILD_LOCAL)
    add_subdirectory(src/app)
endif()

# Botzone protocol executable (0-based x=row, y=col)
add_executable(ewn_botzone
    src/botzone/protocol.cpp
    src/botzone/main_botzone.cpp
)
target_link_libraries(ewn_botzone PRIVATE ewn_core)

# Offline arena & benchmark (CRN paired matches + single-thread NPS)
add_executable(ewn_arena
    src/offline/arena.cpp
)
target_link_libraries(ewn_arena PRIVATE ewn_core)

# Offline C++ bridge shared library (ewn_bridge.dll) for Python PyTorch CUDA training
add_library(ewn_bridge SHARED
    src/offline/bridge_api.cpp
)
target_link_libraries(ewn_bridge PRIVATE ewn_core)
set_target_properties(ewn_bridge PROPERTIES PREFIX "")
if(MINGW)
    target_link_options(ewn_bridge PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# Offline 360x360 blind opening optimizer
add_executable(opening_opt
    src/offline/opening_opt.cpp
)
target_link_libraries(opening_opt PRIVATE ewn_core)

# Offline Phase 4D Logit-MPC calibration & benchmark tool
add_executable(mpc_calibrate
    src/offline/mpc_calibrate.cpp
)
target_link_libraries(mpc_calibrate PRIVATE ewn_core)

# Automated unit test suite (T1-T3, T5, T6, T8)
if(BUILD_TESTING)
add_executable(test_suite
    tests/test_suite.cpp
    src/app/game_session.cpp
    src/cli/save_load.cpp
    src/botzone/protocol.cpp
)
target_link_libraries(test_suite PRIVATE ewn_core)
target_compile_definitions(test_suite PRIVATE EWN_LEGACY_FIXTURE_WRITER)
add_test(NAME core COMMAND test_suite)
file(COPY data DESTINATION ${CMAKE_BINARY_DIR})
endif()
