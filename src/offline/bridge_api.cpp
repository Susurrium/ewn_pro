#include "core/board.h"
#include "core/dice_table.h"
#include "core/eval_heuristic.h"
#include "core/eval_nnue.h"
#include "core/nn_features_v2.h"
#include "core/opening.h"
#include "core/race_table.h"
#include "core/search.h"
#include "core/tb_1v1_embed.h"
#include "core/tb_common.h"
#include "core/tb_k4_reader.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#define BRIDGE_EXPORT extern "C" __declspec(dllexport)
#else
#define BRIDGE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

using namespace ewn;

namespace {

// ============================================================
// Full Offline Endgame Tablebase (1v1 embedded + 2v1 f32 + 2v2 f32)
// ============================================================
struct FullTablebase {
    bool               has_2v1 = false;
    bool               has_3v1 = false;
    bool               has_2v2 = false;
    uint32_t           diag3_count   = 0;
    uint32_t           diag3v1_count = 0;
    uint32_t           diag4_count   = 0;
    std::vector<int>   map3;
    std::vector<int>   map3v1;
    std::vector<int>   map4;
    std::vector<float> v2v1; // 9 * diag3_count
    std::vector<float> v1v2; // 9 * diag3_count
    std::vector<float> v3v1; // 10 * diag3v1_count
    std::vector<float> v1v3; // 10 * diag3v1_count
    std::vector<float> v2v2; // 81 * diag4_count

    int load(const std::string& tb_dir) {
        int flags = 1; // 1v1 is always embedded

        // Load 2v1 / 1v2 float32 table
        {
            std::string p21 = tb_dir + "/tb_2v1_f32.tb";
            std::ifstream ifs(p21, std::ios::binary);
            if (ifs) {
                TbFileHeader hdr{};
                ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
                if (ifs.good() && hdr.magic == TB_MAGIC_2V1 && hdr.version == 1 &&
                    hdr.format == 0 && hdr.num_groups == TB_NUM_PAIR_GROUPS) {
                    diag3_count = hdr.states_per_group;
                    build_spatial_3_diag_map(map3);
                    size_t total = static_cast<size_t>(hdr.num_groups) * diag3_count;
                    v2v1.resize(total);
                    v1v2.resize(total);
                    ifs.read(reinterpret_cast<char*>(v2v1.data()),
                             static_cast<std::streamsize>(total * sizeof(float)));
                    ifs.read(reinterpret_cast<char*>(v1v2.data()),
                             static_cast<std::streamsize>(total * sizeof(float)));
                    if (ifs.good()) {
                        has_2v1 = true;
                        flags |= 2;
                    }
                }
            }
        }

        // Load 3v1 / 1v3 float32 table
        {
            std::string p31 = tb_dir + "/tb_3v1_f32.tb";
            std::ifstream ifs(p31, std::ios::binary);
            if (ifs) {
                TbFileHeader hdr{};
                ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
                if (ifs.good() && hdr.magic == TB_MAGIC_3V1 && hdr.version == 1 &&
                    hdr.format == 0 && hdr.num_groups == TB_NUM_TRIPLE_GROUPS) {
                    diag3v1_count = hdr.states_per_group;
                    build_spatial_3v1_diag_map(map3v1);
                    size_t total = static_cast<size_t>(hdr.num_groups) * diag3v1_count;
                    v3v1.resize(total);
                    v1v3.resize(total);
                    ifs.read(reinterpret_cast<char*>(v3v1.data()),
                             static_cast<std::streamsize>(total * sizeof(float)));
                    ifs.read(reinterpret_cast<char*>(v1v3.data()),
                             static_cast<std::streamsize>(total * sizeof(float)));
                    if (ifs.good()) {
                        has_3v1 = true;
                        flags |= 8;
                    }
                }
            }
        }

        // Load 2v2 float32 table
        {
            std::string p22 = tb_dir + "/tb_2v2_f32.tb";
            std::ifstream ifs(p22, std::ios::binary);
            if (ifs) {
                TbFileHeader hdr{};
                ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
                if (ifs.good() && hdr.magic == TB_MAGIC_2V2 && hdr.version == 1 &&
                    hdr.format == 0 && hdr.num_groups == TB_NUM_PAIR_GROUPS * TB_NUM_PAIR_GROUPS) {
                    diag4_count = hdr.states_per_group;
                    build_spatial_4_diag_map(map4);
                    size_t total = static_cast<size_t>(hdr.num_groups) * diag4_count;
                    v2v2.resize(total);
                    ifs.read(reinterpret_cast<char*>(v2v2.data()),
                             static_cast<std::streamsize>(total * sizeof(float)));
                    if (ifs.good()) {
                        has_2v2 = true;
                        flags |= 4;
                    }
                }
            }
        }
        return flags;
    }

    inline bool probe(const State& st, float& out_val) const {
        const uint8_t me  = st.stm;
        const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
        const int c_me  = popcount6(st.mask[me]);
        const int c_opp = popcount6(st.mask[opp]);

        if (c_me + c_opp > 4 || c_me <= 0 || c_opp <= 0) return false;

        auto gsq = [&](uint8_t side, int idx0) -> int {
            int s = st.pos[make_piece(side, idx0)];
            return (me == RED) ? s : rotate_sq_180(s);
        };

        if (c_me == 1 && c_opp == 1) {
            int pm = 0, po = 0;
            for (int i = 0; i < 6; ++i) {
                if ((st.mask[me] >> i) & 1) pm = i;
                if ((st.mask[opp] >> i) & 1) po = i;
            }
            out_val = tb_1v1_lookup(st.pos[make_piece(me, pm)],
                                    st.pos[make_piece(opp, po)], me);
            return true;
        }

        if (has_2v1 && c_me == 2 && c_opp == 1) {
            int a = -1, b = -1, po = 0;
            for (int i = 0; i < 6; ++i) {
                if ((st.mask[me] >> i) & 1) { if (a < 0) a = i; else b = i; }
                if ((st.mask[opp] >> i) & 1) po = i;
            }
            int r1 = gsq(me, a), r2 = gsq(me, b), bs = gsq(opp, po);
            PairCanon pc = canonicalize_pair(a, b);
            if (pc.swapped) std::swap(r1, r2);
            int full = tb_spatial_2v1_index(r1, r2, bs);
            out_val = v2v1[static_cast<size_t>(pc.group) * diag3_count + map3[full]];
            return true;
        }

        if (has_2v1 && c_me == 1 && c_opp == 2) {
            int a = -1, b = -1, pm = 0;
            for (int i = 0; i < 6; ++i) {
                if ((st.mask[me] >> i) & 1) pm = i;
                if ((st.mask[opp] >> i) & 1) { if (a < 0) a = i; else b = i; }
            }
            int rs = gsq(me, pm), b1 = gsq(opp, a), b2 = gsq(opp, b);
            PairCanon pc = canonicalize_pair(a, b);
            if (pc.swapped) std::swap(b1, b2);
            int full = tb_spatial_1v2_index(rs, b1, b2);
            out_val = v1v2[static_cast<size_t>(pc.group) * diag3_count + map3[full]];
            return true;
        }

        if (has_3v1 && c_me == 3 && c_opp == 1) {
            int idx[3], cnt = 0, po = 0;
            for (int i = 0; i < 6; ++i) {
                if ((st.mask[me] >> i) & 1) idx[cnt++] = i;
                if ((st.mask[opp] >> i) & 1) po = i;
            }
            int r1 = gsq(me, idx[0]), r2 = gsq(me, idx[1]), r3 = gsq(me, idx[2]);
            int bs = gsq(opp, po);
            TripleCanon tc = canonicalize_triple(idx[0], idx[1], idx[2]);
            if (tc.reversed) std::swap(r1, r3);
            int full = tb_spatial_3v1_index(r1, r2, r3, bs);
            out_val = v3v1[static_cast<size_t>(tc.group) * diag3v1_count + map3v1[full]];
            return true;
        }

        if (has_3v1 && c_me == 1 && c_opp == 3) {
            int idx[3], cnt = 0, pm = 0;
            for (int i = 0; i < 6; ++i) {
                if ((st.mask[me] >> i) & 1) pm = i;
                if ((st.mask[opp] >> i) & 1) idx[cnt++] = i;
            }
            int rs = gsq(me, pm);
            int b1 = gsq(opp, idx[0]), b2 = gsq(opp, idx[1]), b3 = gsq(opp, idx[2]);
            TripleCanon tc = canonicalize_triple(idx[0], idx[1], idx[2]);
            if (tc.reversed) std::swap(b1, b3);
            int full = tb_spatial_1v3_index(rs, b1, b2, b3);
            out_val = v1v3[static_cast<size_t>(tc.group) * diag3v1_count + map3v1[full]];
            return true;
        }

        if (has_2v2 && c_me == 2 && c_opp == 2) {
            int ra = -1, rb = -1, ba = -1, bb = -1;
            for (int i = 0; i < 6; ++i) {
                if ((st.mask[me] >> i) & 1)  { if (ra < 0) ra = i; else rb = i; }
                if ((st.mask[opp] >> i) & 1) { if (ba < 0) ba = i; else bb = i; }
            }
            int r1 = gsq(me, ra), r2 = gsq(me, rb);
            int b1 = gsq(opp, ba), b2 = gsq(opp, bb);
            PairCanon pr = canonicalize_pair(ra, rb);
            PairCanon pb = canonicalize_pair(ba, bb);
            if (pr.swapped) std::swap(r1, r2);
            if (pb.swapped) std::swap(b1, b2);
            int full = tb_spatial_2v2_index(r1, r2, b1, b2);
            size_t off = static_cast<size_t>(pr.group * 9 + pb.group) * diag4_count + map4[full];
            out_val = v2v2[off];
            return true;
        }

        return false;
    }
};

FullTablebase g_tb;
int           g_num_threads = 8;

inline bool state_from_pos_stm(const int8_t pos[NUM_PIECES], uint8_t stm, State& st) {
    clear_state(st);
    for (int p = 0; p < NUM_PIECES; ++p) {
        int8_t sq = pos[p];
        if (sq < 0) continue;
        if (sq >= NUM_SQUARES || st.board[sq] != -1) return false;
        st.board[sq] = static_cast<int8_t>(p);
        st.pos[p]    = sq;
        st.mask[piece_side(p)] |= static_cast<uint8_t>(1u << piece_idx(p));
    }
    st.stm  = stm;
    st.hash = compute_hash(st);
    return true;
}

// ============================================================
// Per-game compact DAG for exact Expectiminimax expansion & backup
// ============================================================
constexpr int32_t CHILD_WIN = -2;

struct MoveEdge {
    Move    move;
    int32_t child_node; // >=0 index in GameTree::nodes, or CHILD_WIN
};

struct GroupSlice {
    int8_t   p1;
    int8_t   p2;
    uint8_t  weight;
    uint8_t  move_count;
    uint32_t edge_offset;
};

struct ChanceNode {
    uint8_t  depth       = 0;
    uint8_t  group_count = 0;
    uint8_t  is_tb       = 0;
    uint8_t  is_leaf     = 0;
    uint32_t group_offset = 0;
    int32_t  global_leaf_id = -1;
    float    tb_val      = 0.0f;
};

struct LocalLeaf {
    int32_t  node_id;
    uint64_t hash;
    int8_t   pos[NUM_PIECES];
    uint8_t  stm;
};

struct GameTree {
    std::vector<ChanceNode> nodes;
    std::vector<GroupSlice> groups;
    std::vector<MoveEdge>   edges;
    std::vector<LocalLeaf>  local_leaves;
    std::vector<int32_t>    depth_order[6]; // nodes grouped by depth 0..5 for linear bottom-up backup
    std::unordered_map<uint64_t, int32_t> dedup[6]; // per-depth Zobrist DAG sharing
    int32_t root_id = -1;
    uint8_t root_mask_stm = 0;

    void reset() {
        nodes.clear();
        groups.clear();
        edges.clear();
        local_leaves.clear();
        for (int d = 0; d < 6; ++d) {
            depth_order[d].clear();
            dedup[d].clear();
        }
        root_id = -1;
        root_mask_stm = 0;
    }

    int32_t expand_chance(State& st, int depth, bool use_tb) {
        auto it = dedup[depth].find(st.hash);
        if (it != dedup[depth].end()) {
            return it->second;
        }

        int32_t nid = static_cast<int32_t>(nodes.size());
        nodes.push_back(ChanceNode{});
        nodes[nid].depth = static_cast<uint8_t>(depth);
        dedup[depth].emplace(st.hash, nid);
        depth_order[depth].push_back(nid);

        float tb_v = 0.0f;
        if (use_tb && g_tb.probe(st, tb_v)) {
            nodes[nid].is_tb  = 1;
            nodes[nid].tb_val = tb_v;
            return nid;
        }

        if (depth == 0) {
            nodes[nid].is_leaf = 1;
            LocalLeaf lf{};
            lf.node_id = nid;
            lf.hash    = st.hash;
            std::memcpy(lf.pos, st.pos, sizeof(lf.pos));
            lf.stm     = st.stm;
            local_leaves.push_back(lf);
            return nid;
        }

        const uint8_t me  = st.stm;
        const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
        const int goal_sq = (me == RED) ? RED_GOAL_SQ : BLUE_GOAL_SQ;

        const DiceGroups& dg = get_chance_groups(st.mask[me]);
        uint32_t g_off = static_cast<uint32_t>(groups.size());
        nodes[nid].group_offset = g_off;
        nodes[nid].group_count  = dg.count;
        groups.resize(g_off + dg.count);

        // Temporarily record edges for this node before recursing so vector reallocations are safe
        struct PendingEdge {
            uint8_t g_idx;
            Move    m;
            bool    immediate_win;
        };
        PendingEdge p_edges[36];
        int p_cnt = 0;

        for (uint8_t gi = 0; gi < dg.count; ++gi) {
            const auto& grp = dg.groups[gi];
            Move moves[6];
            int mcnt = gen_group_moves(st, grp, moves);

            GroupSlice& gs = groups[g_off + gi];
            gs.p1          = grp.p1;
            gs.p2          = grp.p2;
            gs.weight      = grp.weight;
            gs.move_count  = static_cast<uint8_t>(mcnt);
            gs.edge_offset = static_cast<uint32_t>(edges.size());

            for (int k = 0; k < mcnt; ++k) {
                Move m = moves[k];
                bool win = (m.to == goal_sq) ||
                           (st.board[m.to] >= 0 && piece_side(st.board[m.to]) == opp &&
                            popcount6(st.mask[opp]) == 1);
                edges.push_back(MoveEdge{m, win ? CHILD_WIN : -1});
                p_edges[p_cnt++] = PendingEdge{gi, m, win};
            }
        }

        // Now expand children for non-winning edges
        int edge_cursor = 0;
        for (uint8_t gi = 0; gi < dg.count; ++gi) {
            uint32_t e_off = groups[g_off + gi].edge_offset;
            uint8_t  mcnt  = groups[g_off + gi].move_count;
            for (uint8_t k = 0; k < mcnt; ++k) {
                const auto& pe = p_edges[edge_cursor++];
                if (pe.immediate_win) continue;
                Undo u{};
                make_move(st, pe.m, u);
                int32_t cid = expand_chance(st, depth - 1, use_tb);
                unmake_move(st, pe.m, u);
                edges[e_off + k].child_node = cid;
            }
        }
        return nid;
    }
};

struct BridgeSession {
    int                     batch_size = 0;
    int                     max_depth  = 0;
    std::vector<GameTree>   trees;
    std::vector<int8_t>     global_leaf_pos; // L * 12
    std::vector<uint8_t>    global_leaf_stm; // L
    int                     num_leaves = 0;
};

template <typename Fn>
void parallel_for(int n, int num_threads, Fn&& fn) {
    if (n <= 0) return;
    int t = std::min(n, std::max(1, num_threads));
    if (t == 1) {
        fn(0, n);
        return;
    }
    std::vector<std::thread> workers;
    workers.reserve(static_cast<size_t>(t));
    std::atomic<int> next_idx{0};
    for (int i = 0; i < t; ++i) {
        workers.emplace_back([&]() {
            while (true) {
                int start = next_idx.fetch_add(4, std::memory_order_relaxed);
                if (start >= n) break;
                int end = std::min(n, start + 4);
                fn(start, end);
            }
        });
    }
    for (auto& w : workers) w.join();
}

} // namespace

// ============================================================
// Exported C ABI
// ============================================================

BRIDGE_EXPORT int bridge_init(const char* tb_dir, int num_threads) {
    init_core();
    int hw = static_cast<int>(std::thread::hardware_concurrency());
    if (num_threads <= 0) {
        g_num_threads = std::max(1, std::min(16, hw > 0 ? hw : 4));
    } else {
        g_num_threads = num_threads;
    }
    std::string dir = (tb_dir != nullptr) ? std::string(tb_dir) : std::string("train/workspace/tb");
    // Also load 2v1 table into core search engine if available
    tb_2v1_load(dir + "/tb_2v1_u16.tb");
    return g_tb.load(dir);
}

BRIDGE_EXPORT void bridge_get_cover_table(float* out_cover_384) {
    init_core();
    for (int m = 0; m < 64; ++m) {
        for (int i = 0; i < 6; ++i) {
            out_cover_384[m * 6 + i] = get_piece_coverage(static_cast<uint8_t>(m), i);
        }
    }
}

BRIDGE_EXPORT void* bridge_create_session() {
    return new BridgeSession();
}

BRIDGE_EXPORT void bridge_destroy_session(void* handle) {
    delete static_cast<BridgeSession*>(handle);
}

BRIDGE_EXPORT void bridge_setup_games(const int32_t* red_codes, const int32_t* blue_codes,
                                      int count, int8_t* out_pos, uint8_t* out_stm) {
    init_core();
    for (int i = 0; i < count; ++i) {
        int rl[6], bl[6];
        decode_layout_code(red_codes[i], rl);
        decode_layout_code(blue_codes[i], bl);
        State st{};
        setup_state(st, rl, bl, RED);
        std::memcpy(out_pos + i * NUM_PIECES, st.pos, NUM_PIECES);
        out_stm[i] = st.stm;
    }
}

// Applies moves (encoded as 3 uint8 per game: piece, from, to) in-place to pos/stm.
// Writes winner (-1=ongoing, 0=Red, 1=Blue) to out_winner[count].
BRIDGE_EXPORT void bridge_step_games(int8_t* pos_batch, uint8_t* stm_batch,
                                     const uint8_t* moves_batch_3, int count,
                                     int8_t* out_winner) {
    init_core();
    for (int i = 0; i < count; ++i) {
        State st{};
        if (!state_from_pos_stm(pos_batch + i * NUM_PIECES, stm_batch[i], st)) {
            out_winner[i] = -2;
            continue;
        }
        Move m{moves_batch_3[i * 3 + 0], moves_batch_3[i * 3 + 1], moves_batch_3[i * 3 + 2]};
        Undo u{};
        make_move(st, m, u);
        std::memcpy(pos_batch + i * NUM_PIECES, st.pos, NUM_PIECES);
        stm_batch[i]  = st.stm;
        out_winner[i] = static_cast<int8_t>(check_winner(st));
    }
}

BRIDGE_EXPORT void bridge_probe_tb_batch(const int8_t* pos_batch, const uint8_t* stm_batch,
                                         int count, float* out_vals) {
    init_core();
    parallel_for(count, g_num_threads, [&](int start, int end) {
        for (int i = start; i < end; ++i) {
            State st{};
            if (!state_from_pos_stm(pos_batch + i * NUM_PIECES, stm_batch[i], st)) {
                out_vals[i] = -1.0f;
                continue;
            }
            float v = -1.0f;
            out_vals[i] = g_tb.probe(st, v) ? v : -1.0f;
        }
    });
}

BRIDGE_EXPORT void bridge_eval_heuristic_batch(const int8_t* pos_batch, const uint8_t* stm_batch,
                                               int count, float* out_vals) {
    init_core();
    parallel_for(count, g_num_threads, [&](int start, int end) {
        for (int i = start; i < end; ++i) {
            State st{};
            if (!state_from_pos_stm(pos_batch + i * NUM_PIECES, stm_batch[i], st)) {
                out_vals[i] = 0.5f;
                continue;
            }
            out_vals[i] = eval_heuristic_stm(st);
        }
    });
}

// Expands `count` Chance trees to exact `depth` (1..5), deduplicating leaves within each tree
// and across the entire batch. Returns total unique leaf count `L`.
BRIDGE_EXPORT int bridge_expand_batch(void* handle,
                                      const int8_t* pos_batch,
                                      const uint8_t* stm_batch,
                                      int count,
                                      int depth,
                                      int use_tb) {
    init_core();
    auto* sess = static_cast<BridgeSession*>(handle);
    depth = std::max(1, std::min(5, depth));
    sess->batch_size = count;
    sess->max_depth  = depth;
    if (static_cast<int>(sess->trees.size()) < count) {
        sess->trees.resize(static_cast<size_t>(count));
    }

    // 1. Expand all B game trees in parallel across CPU cores
    parallel_for(count, g_num_threads, [&](int start, int end) {
        for (int b = start; b < end; ++b) {
            GameTree& tree = sess->trees[b];
            tree.reset();
            State st{};
            if (!state_from_pos_stm(pos_batch + b * NUM_PIECES, stm_batch[b], st)) {
                continue;
            }
            tree.root_mask_stm = st.mask[st.stm];
            tree.root_id = tree.expand_chance(st, depth, use_tb != 0);
        }
    });

    // 2. Deduplicate leaves globally across the batch (collision-safe via exact pos/stm verify)
    size_t est_leaves = 0;
    for (int b = 0; b < count; ++b) est_leaves += sess->trees[b].local_leaves.size();

    sess->global_leaf_pos.clear();
    sess->global_leaf_stm.clear();
    sess->global_leaf_pos.reserve(est_leaves * NUM_PIECES);
    sess->global_leaf_stm.reserve(est_leaves);

    std::unordered_map<uint64_t, int32_t> gmap;
    gmap.reserve(est_leaves + 64);

    int32_t num_global = 0;
    for (int b = 0; b < count; ++b) {
        GameTree& tree = sess->trees[b];
        for (const auto& lf : tree.local_leaves) {
            int32_t gid = -1;
            auto it = gmap.find(lf.hash);
            if (it != gmap.end()) {
                int32_t cand = it->second;
                if (sess->global_leaf_stm[cand] == lf.stm &&
                    std::memcmp(sess->global_leaf_pos.data() + static_cast<size_t>(cand) * NUM_PIECES,
                                lf.pos, NUM_PIECES) == 0) {
                    gid = cand;
                }
            }
            if (gid < 0) {
                gid = num_global++;
                sess->global_leaf_pos.insert(sess->global_leaf_pos.end(), lf.pos, lf.pos + NUM_PIECES);
                sess->global_leaf_stm.push_back(lf.stm);
                gmap.emplace(lf.hash, gid);
            }
            tree.nodes[lf.node_id].global_leaf_id = gid;
        }
    }

    sess->num_leaves = num_global;
    return num_global;
}

BRIDGE_EXPORT void bridge_get_leaves(void* handle, int8_t* out_pos, uint8_t* out_stm) {
    auto* sess = static_cast<BridgeSession*>(handle);
    if (sess->num_leaves <= 0) return;
    std::memcpy(out_pos, sess->global_leaf_pos.data(),
                static_cast<size_t>(sess->num_leaves) * NUM_PIECES);
    std::memcpy(out_stm, sess->global_leaf_stm.data(),
                static_cast<size_t>(sess->num_leaves));
}

// Performs exact Expectiminimax backup using GPU-evaluated leaf_vals[num_leaves].
// Outputs:
//   out_chance_v[count]       : exact expected win prob V_search(s_t) before dice roll
//   out_move_counts[count]    : number of legal moves (1..6) for dice_batch[b]
//   out_moves_18[count * 18]  : up to 6 moves per game (3 bytes each: piece, from, to)
//   out_move_q_6[count * 6]   : exact Q-value for each of those moves
BRIDGE_EXPORT void bridge_backup_batch(void* handle,
                                       const float* leaf_vals,
                                       const uint8_t* dice_batch,
                                       float* out_chance_v,
                                       uint8_t* out_move_counts,
                                       uint8_t* out_moves_18,
                                       float* out_move_q_6) {
    auto* sess = static_cast<BridgeSession*>(handle);
    const int B = sess->batch_size;
    const int D = sess->max_depth;

    parallel_for(B, g_num_threads, [&](int start, int end) {
        std::vector<float> vals;
        for (int b = start; b < end; ++b) {
            const GameTree& tree = sess->trees[b];
            if (tree.root_id < 0) {
                out_chance_v[b]    = 0.5f;
                out_move_counts[b] = 0;
                continue;
            }

            vals.assign(tree.nodes.size(), 0.0f);

            // Bottom-up linear backup across depth 0..D
            for (int d = 0; d <= D; ++d) {
                for (int32_t nid : tree.depth_order[d]) {
                    const ChanceNode& nd = tree.nodes[nid];
                    if (nd.is_tb) {
                        vals[nid] = nd.tb_val;
                    } else if (nd.is_leaf) {
                        vals[nid] = leaf_vals[nd.global_leaf_id];
                    } else {
                        double sum_v = 0.0;
                        for (uint8_t gi = 0; gi < nd.group_count; ++gi) {
                            const GroupSlice& gs = tree.groups[nd.group_offset + gi];
                            float best_g = 0.0f;
                            for (uint8_t k = 0; k < gs.move_count; ++k) {
                                const MoveEdge& ed = tree.edges[gs.edge_offset + k];
                                float q = (ed.child_node == CHILD_WIN) ? 1.0f : (1.0f - vals[ed.child_node]);
                                if (q > best_g) best_g = q;
                            }
                            sum_v += static_cast<double>(gs.weight) * static_cast<double>(best_g);
                        }
                        vals[nid] = static_cast<float>(sum_v / 6.0);
                    }
                }
            }

            const ChanceNode& root = tree.nodes[tree.root_id];
            out_chance_v[b] = vals[tree.root_id];

            // Extract legal moves & Q-values for dice_batch[b] if root was expanded
            // (If root hit exact TB directly, evaluate 1-ply children via TB!)
            uint8_t dice = dice_batch ? dice_batch[b] : 0;
            if (dice < 1 || dice > 6) {
                out_move_counts[b] = 0;
                continue;
            }

            if (!root.is_tb && !root.is_leaf) {
                PiecePair pp = get_movable_pieces(tree.root_mask_stm, dice);
                uint8_t found_cnt = 0;
                for (uint8_t gi = 0; gi < root.group_count; ++gi) {
                    const GroupSlice& gs = tree.groups[root.group_offset + gi];
                    if (gs.p1 == pp.p1 && gs.p2 == pp.p2) {
                        found_cnt = gs.move_count;
                        for (uint8_t k = 0; k < gs.move_count; ++k) {
                            const MoveEdge& ed = tree.edges[gs.edge_offset + k];
                            float q = (ed.child_node == CHILD_WIN) ? 1.0f : (1.0f - vals[ed.child_node]);
                            out_moves_18[b * 18 + k * 3 + 0] = ed.move.piece;
                            out_moves_18[b * 18 + k * 3 + 1] = ed.move.from;
                            out_moves_18[b * 18 + k * 3 + 2] = ed.move.to;
                            out_move_q_6[b * 6 + k]          = q;
                        }
                        break;
                    }
                }
                out_move_counts[b] = found_cnt;
            } else {
                // Root hit exact TB directly (<= 2v2): signal move_count = 0 so caller uses bridge_tb_best_moves
                out_move_counts[b] = 0;
            }
        }
    });
}

// For positions where root hit exact TB directly (1v1/2v1/1v2/2v2), compute exact 1-ply TB move Qs!
BRIDGE_EXPORT void bridge_tb_moves_batch(const int8_t* pos_batch,
                                         const uint8_t* stm_batch,
                                         const uint8_t* dice_batch,
                                         int count,
                                         uint8_t* out_move_counts,
                                         uint8_t* out_moves_18,
                                         float* out_move_q_6) {
    init_core();
    parallel_for(count, g_num_threads, [&](int start, int end) {
        for (int b = start; b < end; ++b) {
            State st{};
            if (!state_from_pos_stm(pos_batch + b * NUM_PIECES, stm_batch[b], st) ||
                dice_batch[b] < 1 || dice_batch[b] > 6) {
                out_move_counts[b] = 0;
                continue;
            }
            Move moves[6];
            int cnt = gen_legal_moves(st, dice_batch[b], moves);
            out_move_counts[b] = static_cast<uint8_t>(cnt);
            const uint8_t me  = st.stm;
            const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
            const int goal_sq = (me == RED) ? RED_GOAL_SQ : BLUE_GOAL_SQ;

            for (int k = 0; k < cnt; ++k) {
                Move m = moves[k];
                float q = 0.0f;
                if (m.to == goal_sq ||
                    (st.board[m.to] >= 0 && piece_side(st.board[m.to]) == opp &&
                     popcount6(st.mask[opp]) == 1)) {
                    q = 1.0f;
                } else {
                    Undo u{};
                    make_move(st, m, u);
                    float opp_v = 0.5f;
                    if (!g_tb.probe(st, opp_v)) {
                        opp_v = eval_heuristic_stm(st);
                    }
                    unmake_move(st, m, u);
                    q = 1.0f - opp_v;
                }
                out_moves_18[b * 18 + k * 3 + 0] = m.piece;
                out_moves_18[b * 18 + k * 3 + 1] = m.from;
                out_moves_18[b * 18 + k * 3 + 2] = m.to;
                out_move_q_6[b * 6 + k]          = q;
            }
        }
    });
}

// Fast baseline heuristic search (sequential TT-safe) for evaluating Teacher against C++ heuristic!
BRIDGE_EXPORT void bridge_search_heuristic_batch(const int8_t* pos_batch,
                                                 const uint8_t* stm_batch,
                                                 const uint8_t* dice_batch,
                                                 int count,
                                                 int max_depth,
                                                 int time_limit_ms,
                                                 uint8_t* out_moves_3) {
    init_core();
    SearchConfig cfg{};
    cfg.max_depth     = max_depth;
    cfg.time_limit_ms = time_limit_ms;
    cfg.use_nnue      = false;
    cfg.use_star2     = (max_depth >= 3);
    cfg.use_tb_1v1    = true;
    cfg.use_tb_2v1    = true;
    cfg.use_tt        = true;

    for (int i = 0; i < count; ++i) {
        State st{};
        if (!state_from_pos_stm(pos_batch + i * NUM_PIECES, stm_batch[i], st)) {
            out_moves_3[i * 3 + 0] = 0;
            out_moves_3[i * 3 + 1] = 0;
            out_moves_3[i * 3 + 2] = 0;
            continue;
        }
        SearchResult sr = search_best_move(st, dice_batch[i], cfg);
        out_moves_3[i * 3 + 0] = sr.best_move.piece;
        out_moves_3[i * 3 + 1] = sr.best_move.from;
        out_moves_3[i * 3 + 2] = sr.best_move.to;
    }
}

// Evaluates a batch of positions using a quantized .nnue file (for T7 PyTorch/C++ alignment test)
// mode: 0=auto, 1=force scalar, 2=force avx2 (falls back to scalar if compiled without AVX2)
BRIDGE_EXPORT int bridge_eval_nnue_file_batch_mode(const char* nnue_path,
                                                   const int8_t* pos_batch,
                                                   const uint8_t* stm_batch,
                                                   int count,
                                                   int mode,
                                                   float* out_vals) {
    init_core();
    NNUENetwork net{};
    if (!nnue_load_file_into(nnue_path, net)) {
        return 0;
    }
    parallel_for(count, g_num_threads, [&](int start, int end) {
        for (int i = start; i < end; ++i) {
            State st{};
            if (!state_from_pos_stm(pos_batch + i * NUM_PIECES, stm_batch[i], st)) {
                out_vals[i] = 0.5f;
                continue;
            }
            if (net.arch != NNUE_ARCH_V1 && mode == 1) {
                out_vals[i] = nnue_eval_v2_scalar(net, st);
            } else if (net.arch != NNUE_ARCH_V1 && mode == 2) {
                out_vals[i] = nnue_eval_v2_avx2(net, st);
            } else {
                out_vals[i] = nnue_eval_direct_net(net, st);
            }
        }
    });
    return 1;
}

BRIDGE_EXPORT int bridge_eval_nnue_file_batch(const char* nnue_path,
                                              const int8_t* pos_batch,
                                              const uint8_t* stm_batch,
                                              int count,
                                              float* out_vals) {
    return bridge_eval_nnue_file_batch_mode(nnue_path, pos_batch, stm_batch, count, 0, out_vals);
}

// ============================================================
// Phase 2 & 3 V2 Bridge Extensions:
//   - 8-way canonicalization & orbit hashing
//   - Bit-exact C++ FeaturesV2 & ProtoA batch extraction
//   - 8-way leaf-deduplicated exact tree expansion (MPC always OFF)
//   - Exact Race-CDF batch evaluation
//   - Stratified k<=4 TB & 5-piece boundary position sampling
// ============================================================

BRIDGE_EXPORT void bridge_canonicalize_8way_batch(const int8_t* pos_batch,
                                                  const uint8_t* stm_batch,
                                                  int count,
                                                  int8_t* out_cpos_12,
                                                  uint64_t* out_hash_u64) {
    init_core();
    parallel_for(count, g_num_threads, [&](int start, int end) {
        for (int i = start; i < end; ++i) {
            State st{};
            if (!state_from_pos_stm(pos_batch + i * NUM_PIECES, stm_batch[i], st)) {
                std::memset(out_cpos_12 + i * NUM_PIECES, -1, NUM_PIECES);
                if (out_hash_u64) out_hash_u64[i] = 0ULL;
                continue;
            }
            uint8_t mr = 0, mb = 0;
            canonicalize_pos_8way(st, out_cpos_12 + i * NUM_PIECES, mr, mb);
            if (out_hash_u64) out_hash_u64[i] = compute_canon8_hash(st);
        }
    });
}

BRIDGE_EXPORT void bridge_race_prob_batch(const int8_t* pos_batch,
                                          const uint8_t* stm_batch,
                                          int count,
                                          float* out_probs) {
    init_core();
    parallel_for(count, g_num_threads, [&](int start, int end) {
        for (int i = start; i < end; ++i) {
            State st{};
            if (!state_from_pos_stm(pos_batch + i * NUM_PIECES, stm_batch[i], st)) {
                out_probs[i] = 0.5f;
                continue;
            }
            out_probs[i] = race_win_prob(st);
        }
    });
}

BRIDGE_EXPORT void bridge_extract_features_v2_batch(const int8_t* pos_batch,
                                                    const uint8_t* stm_batch,
                                                    int count,
                                                    uint16_t* out_sparse_256,
                                                    int32_t* out_num_sparse,
                                                    float* out_dense_24,
                                                    float* out_logit_race) {
    init_core();
    parallel_for(count, g_num_threads, [&](int start, int end) {
        for (int i = start; i < end; ++i) {
            State st{};
            if (!state_from_pos_stm(pos_batch + i * NUM_PIECES, stm_batch[i], st)) {
                out_num_sparse[i] = 0;
                std::memset(out_dense_24 + static_cast<size_t>(i) * NUM_DENSE_V2, 0,
                            NUM_DENSE_V2 * sizeof(float));
                out_logit_race[i] = 0.0f;
                continue;
            }
            FeaturesV2 f{};
            extract_features_v2(st, f);
            out_num_sparse[i] = f.num_sparse;
            if (f.num_sparse > 0) {
                std::memcpy(out_sparse_256 + static_cast<size_t>(i) * MAX_ACTIVE_SPARSE_V2,
                            f.sparse_idx, static_cast<size_t>(f.num_sparse) * sizeof(uint16_t));
            }
            std::memcpy(out_dense_24 + static_cast<size_t>(i) * NUM_DENSE_V2,
                        f.dense, NUM_DENSE_V2 * sizeof(float));
            out_logit_race[i] = f.logit_race;
        }
    });
}

BRIDGE_EXPORT void bridge_extract_proto_a_batch(const int8_t* pos_batch,
                                                const uint8_t* stm_batch,
                                                int count,
                                                uint16_t* out_sparse_12,
                                                int32_t* out_num_sparse,
                                                float* out_dense_32,
                                                float* out_logit_race) {
    init_core();
    parallel_for(count, g_num_threads, [&](int start, int end) {
        for (int i = start; i < end; ++i) {
            State st{};
            if (!state_from_pos_stm(pos_batch + i * NUM_PIECES, stm_batch[i], st)) {
                out_num_sparse[i] = 0;
                std::memset(out_dense_32 + static_cast<size_t>(i) * NUM_DENSE_V2_PROTOA, 0,
                            NUM_DENSE_V2_PROTOA * sizeof(float));
                out_logit_race[i] = 0.0f;
                continue;
            }
            int8_t cpos[NUM_PIECES];
            uint8_t mr = 0, mb = 0;
            canonicalize_pos_8way(st, cpos, mr, mb);
            uint16_t* sp = out_sparse_12 + static_cast<size_t>(i) * NUM_PIECES;
            int nsp = 0;
            for (int p = 0; p < PIECES_SIDE; ++p) {
                if ((mr >> p) & 1u) {
                    uint8_t pid = get_piece_dice_profile(mr, p).profile_id;
                    sp[nsp++] = static_cast<uint16_t>(cpos[p] * 16 + pid);
                }
            }
            for (int p = 0; p < PIECES_SIDE; ++p) {
                if ((mb >> p) & 1u) {
                    uint8_t pid = get_piece_dice_profile(mb, p).profile_id;
                    sp[nsp++] = static_cast<uint16_t>(400 + cpos[6 + p] * 16 + pid);
                }
            }
            out_num_sparse[i] = nsp;
            uint8_t cdiag = 0;
            extract_dense_proto_a(st, out_dense_32 + static_cast<size_t>(i) * NUM_DENSE_V2_PROTOA,
                                  out_logit_race[i], cdiag);
        }
    });
}

// 8-way canonical leaf-deduplicated tree expansion (for 8-way invariant Teacher V2).
// Returns unique canonical leaves L (all with stm == 0).
BRIDGE_EXPORT int bridge_expand_batch_canon8(void* handle,
                                             const int8_t* pos_batch,
                                             const uint8_t* stm_batch,
                                             int count,
                                             int depth,
                                             int use_tb) {
    init_core();
    auto* sess = static_cast<BridgeSession*>(handle);
    depth = std::max(1, std::min(5, depth));
    sess->batch_size = count;
    sess->max_depth  = depth;
    if (static_cast<int>(sess->trees.size()) < count) {
        sess->trees.resize(static_cast<size_t>(count));
    }

    parallel_for(count, g_num_threads, [&](int start, int end) {
        for (int b = start; b < end; ++b) {
            GameTree& tree = sess->trees[b];
            tree.reset();
            State st{};
            if (!state_from_pos_stm(pos_batch + b * NUM_PIECES, stm_batch[b], st)) {
                continue;
            }
            tree.root_mask_stm = st.mask[st.stm];
            tree.root_id = tree.expand_chance(st, depth, use_tb != 0);
        }
    });

    size_t est_leaves = 0;
    for (int b = 0; b < count; ++b) est_leaves += sess->trees[b].local_leaves.size();

    sess->global_leaf_pos.clear();
    sess->global_leaf_stm.clear();
    sess->global_leaf_pos.reserve(est_leaves * NUM_PIECES);
    sess->global_leaf_stm.reserve(est_leaves);

    std::unordered_map<uint64_t, int32_t> gmap;
    gmap.reserve(est_leaves + 64);

    int32_t num_global = 0;
    for (int b = 0; b < count; ++b) {
        GameTree& tree = sess->trees[b];
        for (const auto& lf : tree.local_leaves) {
            State lst{};
            state_from_pos_stm(lf.pos, lf.stm, lst);
            int8_t cpos[NUM_PIECES];
            uint8_t mr = 0, mb = 0;
            canonicalize_pos_8way(lst, cpos, mr, mb);
            uint64_t ch = compute_canon8_hash(lst);

            int32_t gid = -1;
            auto it = gmap.find(ch);
            if (it != gmap.end()) {
                int32_t cand = it->second;
                if (std::memcmp(sess->global_leaf_pos.data() + static_cast<size_t>(cand) * NUM_PIECES,
                                cpos, NUM_PIECES) == 0) {
                    gid = cand;
                }
            }
            if (gid < 0) {
                gid = num_global++;
                sess->global_leaf_pos.insert(sess->global_leaf_pos.end(), cpos, cpos + NUM_PIECES);
                sess->global_leaf_stm.push_back(RED);
                gmap.emplace(ch, gid);
            }
            tree.nodes[lf.node_id].global_leaf_id = gid;
        }
    }

    sess->num_leaves = num_global;
    return num_global;
}

// Stratified random sampling of exact k<=4 endgame states (1v1, 2v1, 1v2, 3v1, 1v3, 2v2) with exact TB truth.
BRIDGE_EXPORT void bridge_sample_tb_k4_batch(uint64_t seed,
                                             int count,
                                             int8_t* out_pos_12,
                                             uint8_t* out_stm,
                                             float* out_vals) {
    init_core();
    // Config weights: 1v1(5%), 2v1(15%), 1v2(15%), 3v1(15%), 1v3(15%), 2v2(35%)
    const int nr_cfg[6] = {1, 2, 1, 3, 1, 2};
    const int nb_cfg[6] = {1, 1, 2, 1, 3, 2};
    const int cum_w[6]  = {5, 20, 35, 50, 65, 100};

    parallel_for(count, g_num_threads, [&](int start, int end) {
        std::mt19937_64 rng(seed ^ (static_cast<uint64_t>(start) * 0x9E3779B97F4A7C15ULL + 1ULL));
        for (int i = start; i < end; ++i) {
            int r = static_cast<int>(rng() % 100);
            int ci = 5;
            for (int k = 0; k < 6; ++k) {
                if (r < cum_w[k]) { ci = k; break; }
            }
            int nr = nr_cfg[ci];
            int nb = nb_cfg[ci];

            State st{};
            while (true) {
                int8_t b[25];
                std::memset(b, -1, sizeof(b));
                int rp[6] = {0, 1, 2, 3, 4, 5};
                int bp[6] = {0, 1, 2, 3, 4, 5};
                for (int k = 5; k > 0; --k) std::swap(rp[k], rp[rng() % (k + 1)]);
                for (int k = 5; k > 0; --k) std::swap(bp[k], bp[rng() % (k + 1)]);

                for (int k = 0; k < nr; ++k) {
                    int sq;
                    do { sq = static_cast<int>(rng() % 24); } while (b[sq] != -1);
                    b[sq] = static_cast<int8_t>(rp[k]);
                }
                for (int k = 0; k < nb; ++k) {
                    int sq;
                    do { sq = 1 + static_cast<int>(rng() % 24); } while (b[sq] != -1);
                    b[sq] = static_cast<int8_t>(PIECES_SIDE + bp[k]);
                }
                uint8_t stm = static_cast<uint8_t>(rng() & 1u);
                if (build_state_from_board(st, b, stm) && check_winner(st) < 0) {
                    float v = -1.0f;
                    if (g_tb.probe(st, v)) {
                        std::memcpy(out_pos_12 + static_cast<size_t>(i) * NUM_PIECES, st.pos, NUM_PIECES);
                        out_stm[i]  = st.stm;
                        out_vals[i] = v;
                        break;
                    }
                }
            }
        }
    });
}

// Stratified sampling of 5-piece boundary positions (3v2, 2v3, 4v1, 1v4)
BRIDGE_EXPORT void bridge_sample_5piece_batch(uint64_t seed,
                                              int count,
                                              int8_t* out_pos_12,
                                              uint8_t* out_stm) {
    init_core();
    const int nr_cfg[4] = {3, 2, 4, 1};
    const int nb_cfg[4] = {2, 3, 1, 4};
    const int cum_w[4]  = {38, 76, 88, 100};

    parallel_for(count, g_num_threads, [&](int start, int end) {
        std::mt19937_64 rng(seed ^ (static_cast<uint64_t>(start) * 0xBF58476D1CE4E5B9ULL + 7ULL));
        for (int i = start; i < end; ++i) {
            int r = static_cast<int>(rng() % 100);
            int ci = 0;
            for (int k = 0; k < 4; ++k) {
                if (r < cum_w[k]) { ci = k; break; }
            }
            int nr = nr_cfg[ci];
            int nb = nb_cfg[ci];

            State st{};
            while (true) {
                int8_t b[25];
                std::memset(b, -1, sizeof(b));
                int rp[6] = {0, 1, 2, 3, 4, 5};
                int bp[6] = {0, 1, 2, 3, 4, 5};
                for (int k = 5; k > 0; --k) std::swap(rp[k], rp[rng() % (k + 1)]);
                for (int k = 5; k > 0; --k) std::swap(bp[k], bp[rng() % (k + 1)]);

                for (int k = 0; k < nr; ++k) {
                    int sq;
                    do { sq = static_cast<int>(rng() % 24); } while (b[sq] != -1);
                    b[sq] = static_cast<int8_t>(rp[k]);
                }
                for (int k = 0; k < nb; ++k) {
                    int sq;
                    do { sq = 1 + static_cast<int>(rng() % 24); } while (b[sq] != -1);
                    b[sq] = static_cast<int8_t>(PIECES_SIDE + bp[k]);
                }
                uint8_t stm = static_cast<uint8_t>(rng() & 1u);
                if (build_state_from_board(st, b, stm) && check_winner(st) < 0) {
                    std::memcpy(out_pos_12 + static_cast<size_t>(i) * NUM_PIECES, st.pos, NUM_PIECES);
                    out_stm[i] = st.stm;
                    break;
                }
            }
        }
    });
}
