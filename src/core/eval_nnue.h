#pragma once

#include "core/nn_features_v2.h"
#include "core/types.h"
#include <cstdint>
#include <string>
#include <vector>

namespace ewn {

// Max supported Layer-1/2/3 widths (V1 & V2 unified)
constexpr int NNUE_MAX_H1   = 128;
constexpr int NNUE_MAX_H2   = 32;  // V1 uses 16, V2 uses 32
constexpr int NNUE_MAX_H3   = 16;  // V2 uses 16
constexpr int NNUE_DENSE_IN = 27;  // V1 dense features
constexpr int NNUE_SPARSE_IN = 300; // V1 sparse features (12 pieces * 25 squares)

// V2 fixed-point quantization constants (zero overflow in AVX2 madd_epi16:
//   max dot for H1=128 is 128 * 512 * 16383 = 1.073e9 < INT32_MAX = 2.147e9)
constexpr int NNUE_V2_QA      = 512; // L1/L2 CReLU fixed-point scale: 1.0f <-> 512 (i16 [0..512])
constexpr int NNUE_V2_CRELU_Q = 512; // Post-CReLU i16 max value

enum NNUEAct : uint8_t {
    NNUE_ACT_RELU   = 0,
    NNUE_ACT_CRELU  = 1,
    NNUE_ACT_SCRELU = 2
};

enum NNUEArch : uint8_t {
    NNUE_ARCH_V1         = 0, // Legacy V1 (300 -> H1 + 27 -> 16 -> 1)
    NNUE_ARCH_V2_PROTO_A = 1, // V2 Proto A: Hybrid incremental (800 -> H1 + 32 -> 32 -> 16 -> 1 + Race skip)
    NNUE_ARCH_V2_PROTO_B = 2  // V2 Proto B: Full-leaf sparse (2353 -> H1 + 24 -> 32 -> 16 -> 1 + Race skip)
};

// Binary .nnue weight file header (32 bytes, shared for version=2 (V1) and version=3 (V2))
// Version 3 layout:
//   NNUEHeader (32 bytes, version = 3, reserved_pad[0]=arch, reserved_pad[1]=h3, reserved_pad[2]=num_sparse, reserved_pad[3]=num_dense)
//   float   w_race                     (residual Race-CDF logit skip weight)
//   --- Layer 1 (num_sparse -> h1) ---
//   If w1_bits == 16:
//     int16_t w1_q[num_sparse * h1]    (fixed-point scaled by QA=254)
//   Else (w1_bits == 8):
//     float   scale_w1[num_sparse]     (per-row scale)
//     int8_t  w1_i8[num_sparse * h1]   (dequantized & rescaled by QA=254 into int16_t at load)
//   int16_t b1_q[h1]                   (fixed-point scaled by QA=254)
//   --- Layer 2 (h1 + num_dense -> h2=32) ---
//   float   scale_w2_h1[h2]
//   int8_t  w2_h1_q[h2 * h1]           (per-row int8)
//   float   scale_w2_d[h2]
//   int8_t  w2_d_q[h2 * num_dense]     (per-row int8, dequantized to float at load)
//   float   b2[h2]
//   --- Layer 3 (h2=32 -> h3=16) ---
//   float   scale_w3[h3]
//   int8_t  w3_q[h3 * h2]              (per-row int8)
//   float   b3[h3]
//   --- Output Layer (h3=16 -> 1) ---
//   float   w4[h3]
//   float   b4
struct NNUEHeader {
    uint32_t magic;       // "ENNU" = 0x554E4E45
    uint32_t version;     // 2 (V1) or 3 (V2)
    uint16_t h1;          // 64 or 128
    uint16_t h2;          // 16 (V1) or 32 (V2)
    uint8_t  act;         // 0=ReLU, 1=CReLU, 2=SCReLU
    uint8_t  num_buckets; // 1 or 4 (V1); 1 (V2)
    uint16_t w1_bits;     // 8 or 16
    uint32_t reserved_pad[4];
};
static_assert(sizeof(NNUEHeader) == 32, "NNUEHeader must be 32 bytes");

constexpr uint32_t NNUE_MAGIC = 0x554E4E45u; // "ENNU"

// Legacy V1 accumulator
struct NNUEAcc {
    float v[NNUE_MAX_H1];
};

// V2 Prototype A 8-way invariant hybrid incremental accumulator:
//   v[side: 0=RED, 1=BLUE][diag: 0=orig, 1=transposed][H1]
struct alignas(32) NNUEAccV2A {
    int16_t v[2][2][NNUE_MAX_H1];
};

struct NNUENetwork {
    bool    loaded      = false;
    uint8_t arch        = NNUE_ARCH_V1;
    int     h1          = 128;
    int     h2          = 16;
    int     h3          = 0;
    int     num_sparse  = NNUE_SPARSE_IN;
    int     num_dense   = NNUE_DENSE_IN;
    uint8_t act         = NNUE_ACT_CRELU;
    int     num_buckets = 1;

    // --- V1 float weights ---
    float w1[NNUE_SPARSE_IN * NNUE_MAX_H1]; // [300][h1] row-major
    float b1[NNUE_MAX_H1];
    float w2[16 * (NNUE_MAX_H1 + NNUE_DENSE_IN)]; // V1 H2=16
    float b2[NNUE_MAX_H2];
    float w3[4 * 16]; // V1 [num_buckets][16]
    float b3[NNUE_MAX_H3];

    // --- V2 quantized weights (aligned for scalar & AVX2 madd_epi16) ---
    float w_race = 1.0f;
    std::vector<int16_t> v2_w1_q;                       // [num_sparse * h1]
    alignas(32) int16_t  v2_b1_q[NNUE_MAX_H1];          // [h1]
    alignas(32) int16_t  v2_w2_h1_q[NNUE_MAX_H2 * NNUE_MAX_H1]; // [32][h1] in [-16383, 16383]
    float                v2_scale_w2_h1[NNUE_MAX_H2];           // pre-divided by QA=512
    float                v2_w2_d[NNUE_MAX_H2 * NUM_DENSE_V2_PROTOA]; // [32][num_dense]
    float                v2_b2[NNUE_MAX_H2];
    alignas(32) int16_t  v2_w3_q[NNUE_MAX_H3 * NNUE_MAX_H2];    // [16][32] in [-16383, 16383]
    float                v2_scale_w3[NNUE_MAX_H3];              // pre-divided by QA=512
    float                v2_b3[NNUE_MAX_H3];
    float                v2_w4[NNUE_MAX_H3];
    float                v2_b4 = 0.0f;
};

// Global active NNUE network (used by search.cpp when cfg.use_nnue == true)
bool nnue_init_from_embedded();
bool nnue_load_from_file(const char* path);
bool nnue_load_from_memory(const uint8_t* data, size_t size);
bool nnue_is_loaded();
const NNUENetwork& nnue_global();

// Load into an explicit NNUENetwork instance (used by Arena / Phase 2 showdown)
bool nnue_load_file_into(const char* path, NNUENetwork& net);
bool nnue_load_mem_into(const uint8_t* data, size_t size, NNUENetwork& net);

// Legacy V1 accumulator refresh / incremental update / eval
void nnue_refresh_acc_net(const NNUENetwork& net, const State& st,
                          NNUEAcc& acc_red, NNUEAcc& acc_blue);
void nnue_update_acc_net(const NNUENetwork& net, NNUEAcc& acc_red, NNUEAcc& acc_blue,
                         Move m, int8_t captured);
float nnue_eval_stm_net(const NNUENetwork& net, const State& st,
                        const NNUEAcc& acc_red, const NNUEAcc& acc_blue);

// V2 Prototype A hybrid incremental accumulator API (strictly 8-way invariant, 0 integer drift)
void nnue_proto_a_refresh(const NNUENetwork& net, const State& st, NNUEAccV2A& acc);
void nnue_proto_a_update(const NNUENetwork& net, const State& before_st, const State& after_st,
                         Move m, int8_t captured, NNUEAccV2A& acc);
float nnue_proto_a_eval(const NNUENetwork& net, const State& st, const NNUEAccV2A& acc);

// Unified direct leaf evaluation (auto-dispatches V1 / V2 Proto A / V2 Proto B; uses AVX2 if compiled)
float nnue_eval_direct_net(const NNUENetwork& net, const State& st);

// Fast path for V2 Proto B when caller already canonicalized (eliminates double canon8 with evalCache)
float nnue_eval_v2_proto_b_from_canon(const NNUENetwork& net,
                                      const int8_t cpos[NUM_PIECES],
                                      uint8_t mr, uint8_t mb, uint8_t canon_diag);

// Explicit scalar vs AVX2 entry points for T7 alignment & Phase 2 kernel benchmarking
float nnue_eval_v2_scalar(const NNUENetwork& net, const State& st);
float nnue_eval_v2_avx2(const NNUENetwork& net, const State& st);
bool  nnue_has_avx2_kernel();

// Deterministic 32-bit network fingerprint for evalCache isolation across models
uint32_t nnue_network_id(const NNUENetwork& net);

// Convenience wrappers using the global active network
void  nnue_refresh_acc(const State& st, NNUEAcc& acc_red, NNUEAcc& acc_blue);
void  nnue_update_acc(NNUEAcc& acc_red, NNUEAcc& acc_blue, Move m, int8_t captured);
float nnue_eval_stm(const State& st, const NNUEAcc& acc_red, const NNUEAcc& acc_blue);

} // namespace ewn
