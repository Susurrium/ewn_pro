# 爱恩斯坦棋 AI 系统 V2.1 (`ewn_pro`)

爱恩斯坦棋（EinStein Würfelt Nicht）本地终端程序与 Botzone 参赛系统。应用使用 C++17，支持全屏 TUI、逐行交互、SQLite 存档、棋谱分析、自由摆局与配对赛。详见 [操作手册](docs/操作手册.md)。

## 核心技术特性

- **精确数学底座**：
  - `5^6 × 26` 零截断 Horizon-Optimal `Race-CDF` 竞速胜率表；
  - 完整 `k <= 4`（`1v1 / 2v1 / 1v2 / 3v1 / 1v3 / 2v2`）精确残局库：内嵌 72 B `1v1` 位图 + 可选 `mmap` 加载 `data/tb_k4.bin`（26.18 MB，缺失自动平滑降级）。
- **评估器（Student NNUE V2.1 Proto B）**：
  - 严格 8 路对称规范化 `3,403` 稀疏 + `24` 连续战术特征 + `Race-CDF` 残差跳连；
  - `H1=64 -> H2(32) -> H3(16) -> 1`（`QA=512` `int16` 量化，Base85 内嵌源码）；
  - 运行期 CPUID 分发 **AVX2 + 无溢出 SSE2** 推理内核（Botzone 实机 GCC 7.2.0 验证全程命中 `avx2`）。
- **精确无损搜索引擎（`T5 == 0.0`）**：
  - Depth-1 按子去重与早 beta 截断 + Star2 探测复用 + 根节点 Aspiration Window (`δ=0.06`) + Root PVS；
  - 2-way 区间交集 Chance TT（48 MiB）+ 叶子 `evalCache`（16 MiB）+ 零额外推理分级排序；
  - 安全 `840 ms` 硬预算 + 动态 EBF 软截止 + Botzone 紧凑 `"debug"` 遥测；
  - 可选重尾校准 Logit-MPC（`--mpc`，默认关闭以维持 100% 精确无损）。
- **博弈论最优开局与深度开局库**：
  - 全量 `720×720` 零和 LP Nash 唯一纯轨道鞍点 **Orbit 16 `{16, 108, 703, 611}`** 均匀混合（`Gap = 0.0`）；
  - 可选 `k >= 10` `d=8` 深度开局库 `data/opening_book.bin`（10.6 KB，全子局面命中 0 ms 直出，缺失无缝回退）。

## 目录结构

```text
ewn_pro/
├── CMakeLists.txt
├── src/
│   ├── core/        # 统一 row/col 引擎核心（棋盘/骰子/Race-CDF/残局库/开局库/NNUE V2.1/搜索）
│   ├── cli/         # 启动参数、逐行交互与 V1 存档导入
│   ├── tui/         # 全屏终端、交互控制器、音频与任务调度
│   ├── app/         # 对局会话与历史局面
│   ├── storage/     # SQLite、JSON 与 CSV
│   ├── analysis/    # 固定深度分析与配对赛
│   ├── botzone/     # Botzone 参赛端（0-based x行y列 JSON 协议、Keep-Running、debug 遥测）
│   └── offline/     # 离线工具：endgame_solver / opening_opt / mpc_calibrate / arena / bridge_api
├── tests/           # T1–T6, T8 自动化正确性与位精确等价测试套件
├── tools/           # 打包、协议模拟、CRN 配对赛、Oracle 复盘、开局 LP 与 MPC 标定脚本
├── train/           # V2.1 Teacher/Student 训练与量化导出脚本及最终权重
├── data/            # 可选线上外挂资产：tb_k4.bin (26.18 MB)、opening_book.bin (10.6 KB)
├── dist/            # Botzone 单文件最终提交源码：botzone_submit.cpp (883 KB)
└── work/            # 冻结历史阶梯 Bot 与各阶段可复现 JSON 评测报告
```

## 编译与构建

- **本地程序** 使用 MSYS2 UCRT64 的 GCC、G++、CMake 3.20 或更新版本和 Ninja。第三方依赖随源码提供，进程测试使用 Python 3。仅编译平台程序时可传入 `-DEWN_BUILD_LOCAL=OFF -DBUILD_TESTING=OFF`。
- **构建全部 CMake Release 目标**：
  ```bash
  cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
  cmake --build build --parallel
  ```

## 运行与验收

1. **运行自动化正确性测试套件（`T1–T6, T8`）**：
   ```bash
   ctest --test-dir build --output-on-failure
   ```
2. **运行本地人机对弈终端程序**：
   ```bash
   ./build/bin/ewn_cli
   ```
   - 使用 1-based `(x, y)` 坐标：`x` 为列号（1–5 向右），`y` 为行号（1–5 向下）；红方目标 `(5,5)`，蓝方目标 `(1,1)`。
   - 按 1、G、空格依次进入新局、确认布阵和掷骰。用方向键和回车走棋，也可以直接输入四个坐标。使用 M 返回菜单、S 保存、H 复盘。传入 `--plain` 进入逐行模式。
3. **打包与验证 Botzone 单文件提交版**：
   ```bash
   python tools/pack_botzone.py
   python tools/sim_botzone.py --games 4 --time-limit 0.3
   ```
   - 产物 `dist/botzone_submit.cpp`（默认开启 Keep-Running）通过 `g++ -O3 -std=c++17 -D_BOTZONE_ONLINE -Wall -Wextra -Wpedantic -Werror` 零警告校验。
   - Botzone 上传时选 **C++17** 并开启**长时运行**；可选将 `data/tb_k4.bin` 与 `data/opening_book.bin` 上传至平台用户数据目录，缺失时自动平滑降级。
4. **运行跨引擎同骰配对 CRN 基准赛**：
   ```bash
   python tools/bench_h2h_crn.py \
       --bot-a work/baselines/bots/v2_final_submit.exe \
       --bot-b work/baselines/bots/v1_botzone.exe \
       --layout-mode bot --pairs 500 --time-limit 1.0 --workers 12
   ```
