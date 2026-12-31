#include "core/eval_nnue.h"
#include "core/board.h"
#include "core/dice_table.h"
#include "core/nn_features_v2.h"
#include "core/nn_weights_embed.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <vector>

#if defined(__AVX2__)
#include <immintrin.h>
#define EWN_HAS_AVX2_KERNEL 1
#define EWN_AVX2_TARGET
#elif (defined(__GNUC__) || defined(__clang__)) && defined(__x86_64__)
#include <immintrin.h>
#define EWN_HAS_AVX2_KERNEL 1
#define EWN_RUNTIME_AVX2 1
#define EWN_AVX2_TARGET __attribute__((target("avx2")))
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace ewn {

namespace {

NNUENetwork g_nnue_net{};

#ifdef EWN_RUNTIME_AVX2
inline bool cpu_supports_avx2() {
    static const bool supported = []() -> bool {
        __builtin_cpu_init();
        return __builtin_cpu_supports("avx2") != 0;
    }();
    return supported;
}
#endif

// Legacy V1 canonical piece-square feature indices for Red & Blue perspectives
inline int feat_idx_red(int piece, int sq) {
    return piece * NUM_SQUARES + sq;
}

inline int feat_idx_blue(int piece, int sq) {
    int p_swap = (piece < PIECES_SIDE) ? (piece + PIECES_SIDE) : (piece - PIECES_SIDE);
    return p_swap * NUM_SQUARES + rotate_sq_180(sq);
}

inline float apply_act(float x, uint8_t act) {
    if (act == NNUE_ACT_RELU) {
        return x > 0.0f ? x : 0.0f;
    }
    float c = (x < 0.0f) ? 0.0f : (x > 1.0f ? 1.0f : x);
    return (act == NNUE_ACT_SCRELU) ? (c * c) : c;
}

inline int total_cnt_bucket(int total_cnt) {
    if (total_cnt >= 10) return 0;
    if (total_cnt >= 7)  return 1;
    if (total_cnt >= 5)  return 2;
    return 3;
}

inline int16_t clamp_i16(int v) {
    if (v < -32767) return -32767;
    if (v >  32767) return  32767;
    return static_cast<int16_t>(v);
}

// Minimal RFC-1924 / ASCII85-style Base85 decoder (alphabet '!' (33) .. 'u' (117))
bool decode_base85(const char* src, size_t src_len, size_t expected_raw_len,
                   std::vector<uint8_t>& out) {
    out.clear();
    out.reserve(expected_raw_len);
    size_t i = 0;
    while (i < src_len) {
        size_t rem = src_len - i;
        size_t chunk = (rem >= 5) ? 5 : rem;
        if (chunk == 1) return false;
        uint64_t val = 0;
        for (size_t k = 0; k < chunk; ++k) {
            unsigned char ch = static_cast<unsigned char>(src[i + k]);
            if (ch < 33 || ch > 117) return false;
            val = val * 85ULL + static_cast<uint64_t>(ch - 33);
        }
        for (size_t k = chunk; k < 5; ++k) {
            val = val * 85ULL + 84ULL;
        }
        size_t nbytes = chunk - 1;
        for (size_t b = 0; b < nbytes; ++b) {
            out.push_back(static_cast<uint8_t>((val >> (24 - 8 * b)) & 0xFFu));
        }
        i += chunk;
    }
    return out.size() == expected_raw_len;
}

// ============================================================
// V2 Scalar & AVX2 Quantized Inference Kernels (QA=512, int16 madd_epi16)
//   L1: int16_t accumulation (QA = 512), CReLU -> i16 [0..512] (zero shift/rounding loss!)
//   L2: i16[H1] * i16[H2, H1] (int32 dot via madd_epi16) + float[D] * float[H2, D] -> CReLU i16[0..512]
//   L3: i16[H2=32] * i16[H3=16, 32] (int32 dot via 2x madd_epi16) -> CReLU float[H3]
//   L4: float[H3] * w4 + b4 + w_race * logit_race -> sigmoid clamped [EVAL_MIN, EVAL_MAX]
// ============================================================

#if defined(__SSE2__)
inline int32_t hsum_epi32_sse2(__m128i v) {
    __m128i shuf = _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 0, 3, 2));
    v = _mm_add_epi32(v, shuf);
    shuf = _mm_shuffle_epi32(v, _MM_SHUFFLE(0, 1, 0, 1));
    v = _mm_add_epi32(v, shuf);
    return _mm_cvtsi128_si32(v);
}

// Universal x86-64 SSE2 kernel for H1=64, H2=32, H3=16, D=24 (zero XMM register spills!)
inline float v2_head_h64_d24_sse2(const NNUENetwork& net, const int16_t* acc_i16,
                                  const float* dense, float logit_race) {
    constexpr int H1 = 64;
    constexpr int H2 = 32;
    constexpr int H3 = 16;
    constexpr int D  = NUM_DENSE_V2; // 24

    alignas(16) int16_t u1[H1];
    const __m128i vzero = _mm_setzero_si128();
    const __m128i vmaxq = _mm_set1_epi16(static_cast<short>(NNUE_V2_QA));
    for (int i = 0; i < H1; i += 8) {
        __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(acc_i16 + i));
        a = _mm_min_epi16(_mm_max_epi16(a, vzero), vmaxq);
        _mm_store_si128(reinterpret_cast<__m128i*>(u1 + i), a);
    }

    alignas(16) int16_t u2[H2];
    for (int j = 0; j < H2; ++j) {
        const int16_t* w_h1 = net.v2_w2_h1_q + j * H1;
        __m128i s0 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 0)),  _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 0)));
        __m128i s1 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 8)),  _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 8)));
        __m128i s2 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 16)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 16)));
        __m128i s3 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 24)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 24)));
        s0 = _mm_add_epi32(s0, s1);
        s2 = _mm_add_epi32(s2, s3);
        __m128i s4 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 32)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 32)));
        __m128i s5 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 40)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 40)));
        __m128i s6 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 48)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 48)));
        __m128i s7 = _mm_madd_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(u1 + 56)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_h1 + 56)));
        s4 = _mm_add_epi32(s4, s5);
        s6 = _mm_add_epi32(s6, s7);
        int32_t idot = hsum_epi32_sse2(_mm_add_epi32(_mm_add_epi32(s0, s2), _mm_add_epi32(s4, s6)));

        const float* w_d = net.v2_w2_d + j * D;
        __m128 f0 = _mm_mul_ps(_mm_loadu_ps(dense + 0),  _mm_loadu_ps(w_d + 0));
        __m128 f1 = _mm_mul_ps(_mm_loadu_ps(dense + 4),  _mm_loadu_ps(w_d + 4));
        __m128 f2 = _mm_mul_ps(_mm_loadu_ps(dense + 8),  _mm_loadu_ps(w_d + 8));
        __m128 f3 = _mm_mul_ps(_mm_loadu_ps(dense + 12), _mm_loadu_ps(w_d + 12));
        __m128 f4 = _mm_mul_ps(_mm_loadu_ps(dense + 16), _mm_loadu_ps(w_d + 16));
        __m128 f5 = _mm_mul_ps(_mm_loadu_ps(dense + 20), _mm_loadu_ps(w_d + 20));
        f0 = _mm_add_ps(_mm_add_ps(f0, f1), _mm_add_ps(f2, f3));
        f0 = _mm_add_ps(f0, _mm_add_ps(f4, f5));
        __m128 fsh = _mm_shuffle_ps(f0, f0, _MM_SHUFFLE(2, 3, 0, 1));
        f0 = _mm_add_ps(f0, fsh);
        fsh = _mm_movehl_ps(fsh, f0);
        f0 = _mm_add_ss(f0, fsh);

        float sum = net.v2_b2[j] + static_cast<float>(idot) * net.v2_scale_w2_h1[j] + _mm_cvtss_f32(f0);
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        int q = static_cast<int>(c * static_cast<float>(NNUE_V2_QA) + 0.5f);
        if (q > NNUE_V2_QA) q = NNUE_V2_QA;
        u2[j] = static_cast<int16_t>(q);
    }

    const __m128i xu2_0 = _mm_load_si128(reinterpret_cast<const __m128i*>(u2 + 0));
    const __m128i xu2_1 = _mm_load_si128(reinterpret_cast<const __m128i*>(u2 + 8));
    const __m128i xu2_2 = _mm_load_si128(reinterpret_cast<const __m128i*>(u2 + 16));
    const __m128i xu2_3 = _mm_load_si128(reinterpret_cast<const __m128i*>(u2 + 24));
    float res_logit = net.v2_b4;
    for (int k = 0; k < H3; ++k) {
        const int16_t* w3 = net.v2_w3_q + k * H2;
        __m128i p0 = _mm_madd_epi16(xu2_0, _mm_loadu_si128(reinterpret_cast<const __m128i*>(w3 + 0)));
        __m128i p1 = _mm_madd_epi16(xu2_1, _mm_loadu_si128(reinterpret_cast<const __m128i*>(w3 + 8)));
        __m128i p2 = _mm_madd_epi16(xu2_2, _mm_loadu_si128(reinterpret_cast<const __m128i*>(w3 + 16)));
        __m128i p3 = _mm_madd_epi16(xu2_3, _mm_loadu_si128(reinterpret_cast<const __m128i*>(w3 + 24)));
        int32_t idot = hsum_epi32_sse2(_mm_add_epi32(_mm_add_epi32(p0, p1), _mm_add_epi32(p2, p3)));
        float sum = net.v2_b3[k] + static_cast<float>(idot) * net.v2_scale_w3[k];
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        res_logit += net.v2_w4[k] * c;
    }

    float total_logit = net.w_race * logit_race + res_logit;
    float prob = 1.0f / (1.0f + std::exp(-total_logit));
    return std::max(EVAL_MIN, std::min(EVAL_MAX, prob));
}
#endif

// Pure C++17 compile-time specialized fast path for locked Student V2 Proto B H1=64:
// Uses SSE2 _mm_madd_epi16 on x86-64 (bit-exact with scalar & AVX2) and scalar fallback elsewhere.
inline float v2_head_h64_d24_scalar(const NNUENetwork& net, const int16_t* acc_i16,
                                    const float* dense, float logit_race) {
#if defined(__SSE2__)
    return v2_head_h64_d24_sse2(net, acc_i16, dense, logit_race);
#else
    constexpr int H1 = 64;
    constexpr int H2 = 32;
    constexpr int H3 = 16;
    constexpr int D  = NUM_DENSE_V2; // 24

    alignas(16) int16_t u1[H1];
    for (int i = 0; i < H1; ++i) {
        int16_t v = acc_i16[i];
        v = (v < 0) ? static_cast<int16_t>(0) : (v > NNUE_V2_QA ? static_cast<int16_t>(NNUE_V2_QA) : v);
        u1[i] = v;
    }

    alignas(16) int16_t u2[H2];
    for (int j = 0; j < H2; ++j) {
        const int16_t* w_h1 = net.v2_w2_h1_q + j * H1;
        int32_t idot = 0;
        for (int i = 0; i < H1; ++i) {
            idot += static_cast<int32_t>(u1[i]) * static_cast<int32_t>(w_h1[i]);
        }
        float sum = net.v2_b2[j] + static_cast<float>(idot) * net.v2_scale_w2_h1[j];
        const float* w_d = net.v2_w2_d + j * D;
        for (int k = 0; k < D; ++k) {
            sum += w_d[k] * dense[k];
        }
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        int q = static_cast<int>(c * static_cast<float>(NNUE_V2_QA) + 0.5f);
        if (q > NNUE_V2_QA) q = NNUE_V2_QA;
        u2[j] = static_cast<int16_t>(q);
    }

    float res_logit = net.v2_b4;
    for (int k = 0; k < H3; ++k) {
        const int16_t* w3 = net.v2_w3_q + k * H2;
        int32_t idot = 0;
        for (int j = 0; j < H2; ++j) {
            idot += static_cast<int32_t>(u2[j]) * static_cast<int32_t>(w3[j]);
        }
        float sum = net.v2_b3[k] + static_cast<float>(idot) * net.v2_scale_w3[k];
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        res_logit += net.v2_w4[k] * c;
    }

    float total_logit = net.w_race * logit_race + res_logit;
    float prob = 1.0f / (1.0f + std::exp(-total_logit));
    return std::max(EVAL_MIN, std::min(EVAL_MAX, prob));
#endif
}

inline float v2_head_from_acc_scalar(const NNUENetwork& net, const int16_t* acc_i16,
                                     const float* dense, float logit_race) {
    if (net.h1 == 64 && net.h2 == 32 && net.h3 == 16 && net.num_dense == NUM_DENSE_V2) {
        return v2_head_h64_d24_scalar(net, acc_i16, dense, logit_race);
    }
    const int H1 = net.h1;
    const int H2 = net.h2; // 32
    const int H3 = net.h3; // 16
    const int D  = net.num_dense;

    int16_t u1[NNUE_MAX_H1];
    for (int i = 0; i < H1; ++i) {
        int v = static_cast<int>(acc_i16[i]);
        if (v <= 0) u1[i] = 0;
        else if (v >= NNUE_V2_QA) u1[i] = static_cast<int16_t>(NNUE_V2_QA);
        else u1[i] = static_cast<int16_t>(v);
    }

    int16_t u2[NNUE_MAX_H2];
    for (int j = 0; j < H2; ++j) {
        const int16_t* w_h1 = net.v2_w2_h1_q + static_cast<size_t>(j) * H1;
        int32_t idot = 0;
        for (int i = 0; i < H1; ++i) {
            idot += static_cast<int32_t>(u1[i]) * static_cast<int32_t>(w_h1[i]);
        }
        float sum = net.v2_b2[j] + static_cast<float>(idot) * net.v2_scale_w2_h1[j];
        const float* w_d = net.v2_w2_d + static_cast<size_t>(j) * D;
        for (int k = 0; k < D; ++k) {
            sum += w_d[k] * dense[k];
        }
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        int q = static_cast<int>(c * static_cast<float>(NNUE_V2_QA) + 0.5f);
        if (q > NNUE_V2_QA) q = NNUE_V2_QA;
        u2[j] = static_cast<int16_t>(q);
    }

    float res_logit = net.v2_b4;
    for (int k = 0; k < H3; ++k) {
        const int16_t* w3 = net.v2_w3_q + static_cast<size_t>(k) * H2;
        int32_t idot = 0;
        for (int j = 0; j < H2; ++j) {
            idot += static_cast<int32_t>(u2[j]) * static_cast<int32_t>(w3[j]);
        }
        float sum = net.v2_b3[k] + static_cast<float>(idot) * net.v2_scale_w3[k];
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        res_logit += net.v2_w4[k] * c;
    }

    float total_logit = net.w_race * logit_race + res_logit;
    float prob = 1.0f / (1.0f + std::exp(-total_logit));
    return std::max(EVAL_MIN, std::min(EVAL_MAX, prob));
}

#ifdef EWN_HAS_AVX2_KERNEL
EWN_AVX2_TARGET inline int32_t hsum_epi32_avx2(__m256i v) {
    __m128i vlow  = _mm256_castsi256_si128(v);
    __m128i vhigh = _mm256_extracti128_si256(v, 1);
    vlow = _mm_add_epi32(vlow, vhigh);
    __m128i shuf = _mm_shuffle_epi32(vlow, _MM_SHUFFLE(1, 0, 3, 2));
    vlow = _mm_add_epi32(vlow, shuf);
    shuf = _mm_shuffle_epi32(vlow, _MM_SHUFFLE(0, 1, 0, 1));
    vlow = _mm_add_epi32(vlow, shuf);
    return _mm_cvtsi128_si32(vlow);
}

EWN_AVX2_TARGET inline float v2_head_from_acc_avx2(const NNUENetwork& net, const int16_t* acc_i16,
                                                   const float* dense, float logit_race) {
    const int H1 = net.h1; // 64 or 128
    const int H2 = net.h2; // 32
    const int H3 = net.h3; // 16
    const int D  = net.num_dense;

    // 1. Exact CReLU clamp(acc, 0, 512) -> int16_t [0..512] (zero rounding/pack overhead!)
    alignas(32) int16_t u1[NNUE_MAX_H1];
    const __m256i vzero = _mm256_setzero_si256();
    const __m256i vmaxq = _mm256_set1_epi16(static_cast<short>(NNUE_V2_QA));
    for (int i = 0; i < H1; i += 16) {
        __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(acc_i16 + i));
        a = _mm256_min_epi16(_mm256_max_epi16(a, vzero), vmaxq);
        _mm256_store_si256(reinterpret_cast<__m256i*>(u1 + i), a);
    }

    // 2. Layer 2: i16[H1] * i16[H2, H1] via madd_epi16 (1 instruction per 16 weights, zero overflow!)
    alignas(32) int16_t u2[NNUE_MAX_H2];
    for (int j = 0; j < H2; ++j) {
        const int16_t* w_h1 = net.v2_w2_h1_q + static_cast<size_t>(j) * H1;
        __m256i acc32 = _mm256_setzero_si256();
        for (int i = 0; i < H1; i += 16) {
            __m256i xu = _mm256_load_si256(reinterpret_cast<const __m256i*>(u1 + i));
            __m256i wi = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w_h1 + i));
            acc32 = _mm256_add_epi32(acc32, _mm256_madd_epi16(xu, wi));
        }
        int32_t idot = hsum_epi32_avx2(acc32);
        const float* w_d = net.v2_w2_d + static_cast<size_t>(j) * D;
        float dsum = 0.0f;
        if (D == 24) {
            __m256 f0 = _mm256_mul_ps(_mm256_loadu_ps(w_d + 0),  _mm256_loadu_ps(dense + 0));
            __m256 f1 = _mm256_mul_ps(_mm256_loadu_ps(w_d + 8),  _mm256_loadu_ps(dense + 8));
            __m256 f2 = _mm256_mul_ps(_mm256_loadu_ps(w_d + 16), _mm256_loadu_ps(dense + 16));
            __m256 s  = _mm256_add_ps(_mm256_add_ps(f0, f1), f2);
            __m128 lo = _mm256_castps256_ps128(s);
            __m128 hi = _mm256_extractf128_ps(s, 1);
            lo = _mm_add_ps(lo, hi);
            __m128 sh = _mm_shuffle_ps(lo, lo, _MM_SHUFFLE(2, 3, 0, 1));
            lo = _mm_add_ps(lo, sh);
            sh = _mm_movehl_ps(sh, lo);
            lo = _mm_add_ss(lo, sh);
            dsum = _mm_cvtss_f32(lo);
        } else {
            for (int k = 0; k < D; ++k) dsum += w_d[k] * dense[k];
        }
        float sum = net.v2_b2[j] + static_cast<float>(idot) * net.v2_scale_w2_h1[j] + dsum;
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        int q = static_cast<int>(c * static_cast<float>(NNUE_V2_QA) + 0.5f);
        if (q > NNUE_V2_QA) q = NNUE_V2_QA;
        u2[j] = static_cast<int16_t>(q);
    }

    // 3. Layer 3: H2 == 32 => 2x madd_epi16 per neuron!
    const __m256i xu2_0 = _mm256_load_si256(reinterpret_cast<const __m256i*>(u2));
    const __m256i xu2_1 = _mm256_load_si256(reinterpret_cast<const __m256i*>(u2 + 16));
    float res_logit = net.v2_b4;
    for (int k = 0; k < H3; ++k) {
        const int16_t* w3 = net.v2_w3_q + static_cast<size_t>(k) * H2;
        __m256i p0 = _mm256_madd_epi16(xu2_0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w3)));
        __m256i p1 = _mm256_madd_epi16(xu2_1, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(w3 + 16)));
        int32_t idot = hsum_epi32_avx2(_mm256_add_epi32(p0, p1));
        float sum = net.v2_b3[k] + static_cast<float>(idot) * net.v2_scale_w3[k];
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        res_logit += net.v2_w4[k] * c;
    }

    float total_logit = net.w_race * logit_race + res_logit;
    float prob = 1.0f / (1.0f + std::exp(-total_logit));
    return std::max(EVAL_MIN, std::min(EVAL_MAX, prob));
}
#endif

// Helper: Proto A feature index for piece on side perspective + diagonal
inline int proto_a_feat_idx(bool is_my_piece, int sq, uint8_t profile_id) {
    return (is_my_piece ? 0 : 400) + sq * 16 + static_cast<int>(profile_id);
}

inline void acc_add_row(int16_t* dst, const int16_t* row, int H1) {
#ifdef __AVX2__
    for (int i = 0; i < H1; i += 16) {
        __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dst + i));
        __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + i));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), _mm256_add_epi16(a, b));
    }
#else
    for (int i = 0; i < H1; ++i) dst[i] = static_cast<int16_t>(dst[i] + row[i]);
#endif
}

inline void acc_sub_row(int16_t* dst, const int16_t* row, int H1) {
#ifdef __AVX2__
    for (int i = 0; i < H1; i += 16) {
        __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dst + i));
        __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + i));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + i), _mm256_sub_epi16(a, b));
    }
#else
    for (int i = 0; i < H1; ++i) dst[i] = static_cast<int16_t>(dst[i] - row[i]);
#endif
}

// Pure standard C++17 compile-time specialized fast path for legacy V1 H1=64, SCReLU, single-head
inline float eval_h64_screlu_b1(const NNUENetwork& net, const State& st,
                                const float* acc) {
    constexpr int H1    = 64;
    constexpr int H2    = 16;
    constexpr int L2_IN = H1 + NNUE_DENSE_IN; // 91

    float x2[L2_IN];
    for (int i = 0; i < H1; ++i) {
        float c = acc[i];
        c = (c < 0.0f) ? 0.0f : (c > 1.0f ? 1.0f : c);
        x2[i] = c * c;
    }

    const uint8_t me  = st.stm;
    const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
    const uint8_t my_mask = st.mask[me];
    const uint8_t op_mask = st.mask[opp];
    const int base_me  = static_cast<int>(me) * PIECES_SIDE;
    const int base_opp = static_cast<int>(opp) * PIECES_SIDE;

    float* d = x2 + H1;
    int my_cnt = 0;
    int op_cnt = 0;

    for (int i = 0; i < PIECES_SIDE; ++i) {
        if ((my_mask >> i) & 1) {
            ++my_cnt;
            int sq = st.pos[base_me + i];
            if (me == BLUE) sq = rotate_sq_180(sq);
            int r = sq_row(sq);
            int c = sq_col(sq);
            d[i]      = get_piece_coverage(my_mask, i);
            d[12 + i] = static_cast<float>(r < c ? r : c) * 0.25f;
        } else {
            d[i]      = 0.0f;
            d[12 + i] = 0.0f;
        }

        if ((op_mask >> i) & 1) {
            ++op_cnt;
            int sq = st.pos[base_opp + i];
            if (me == BLUE) sq = rotate_sq_180(sq);
            int r = sq_row(sq);
            int c = sq_col(sq);
            d[6 + i]  = get_piece_coverage(op_mask, i);
            d[18 + i] = static_cast<float>(4 - (r > c ? r : c)) * 0.25f;
        } else {
            d[6 + i]  = 0.0f;
            d[18 + i] = 0.0f;
        }
    }
    d[24] = static_cast<float>(my_cnt) * (1.0f / 6.0f);
    d[25] = static_cast<float>(op_cnt) * (1.0f / 6.0f);
    d[26] = static_cast<float>(my_cnt + op_cnt) * (1.0f / 12.0f);

    float logit = net.b3[0];
    for (int j = 0; j < H2; ++j) {
        const float* w2_row = net.w2 + j * L2_IN;
        float sum = net.b2[j];
        for (int i = 0; i < L2_IN; ++i) {
            sum += w2_row[i] * x2[i];
        }
        float c = (sum < 0.0f) ? 0.0f : (sum > 1.0f ? 1.0f : sum);
        logit += net.w3[j] * (c * c);
    }

    float prob = 1.0f / (1.0f + std::exp(-logit));
    return std::max(EVAL_MIN, std::min(EVAL_MAX, prob));
}

bool load_v3_mem(const uint8_t* data, size_t size, const NNUEHeader& hdr, NNUENetwork& net) {
    const uint8_t arch = static_cast<uint8_t>(hdr.reserved_pad[0]);
    const int h1       = static_cast<int>(hdr.h1);
    const int h2       = static_cast<int>(hdr.h2);
    const int h3       = static_cast<int>(hdr.reserved_pad[1]);
    const int n_sp     = static_cast<int>(hdr.reserved_pad[2]);
    const int n_d      = static_cast<int>(hdr.reserved_pad[3]);

    if (arch != NNUE_ARCH_V2_PROTO_A && arch != NNUE_ARCH_V2_PROTO_B) return false;
    if ((h1 != 64 && h1 != 128) || h2 != 32 || h3 != 16) return false;
    if (arch == NNUE_ARCH_V2_PROTO_A && (n_sp != NUM_SPARSE_V2_PROTOA || n_d != NUM_DENSE_V2_PROTOA)) return false;
    if (arch == NNUE_ARCH_V2_PROTO_B && (n_sp != NUM_SPARSE_V2 || n_d != NUM_DENSE_V2)) return false;
    if (hdr.w1_bits != 8 && hdr.w1_bits != 16) return false;

    const size_t w1_cnt    = static_cast<size_t>(n_sp) * static_cast<size_t>(h1);
    const size_t w2_h1_cnt = static_cast<size_t>(h2) * static_cast<size_t>(h1);
    const size_t w2_d_cnt  = static_cast<size_t>(h2) * static_cast<size_t>(n_d);
    const size_t w3_cnt    = static_cast<size_t>(h3) * static_cast<size_t>(h2);

    const size_t w1_bytes = (hdr.w1_bits == 16)
        ? (w1_cnt * sizeof(int16_t))
        : (static_cast<size_t>(n_sp) * sizeof(float) + w1_cnt * sizeof(int8_t));

    const size_t needed = sizeof(NNUEHeader) +
                          sizeof(float) + // w_race
                          w1_bytes + static_cast<size_t>(h1) * sizeof(int16_t) +
                          static_cast<size_t>(h2) * sizeof(float) + w2_h1_cnt * sizeof(int16_t) +
                          static_cast<size_t>(h2) * sizeof(float) + w2_d_cnt * sizeof(int16_t) +
                          static_cast<size_t>(h2) * sizeof(float) +
                          static_cast<size_t>(h3) * sizeof(float) + w3_cnt * sizeof(int16_t) +
                          static_cast<size_t>(h3) * sizeof(float) +
                          static_cast<size_t>(h3) * sizeof(float) + sizeof(float);
    if (size < needed) return false;

    const uint8_t* ptr = data + sizeof(NNUEHeader);
    auto read_bytes = [&](void* dst, size_t nbytes) {
        std::memcpy(dst, ptr, nbytes);
        ptr += nbytes;
    };

    net.arch        = arch;
    net.h1          = h1;
    net.h2          = h2;
    net.h3          = h3;
    net.num_sparse  = n_sp;
    net.num_dense   = n_d;
    net.act         = hdr.act;
    net.num_buckets = 1;

    read_bytes(&net.w_race, sizeof(float));

    net.v2_w1_q.resize(w1_cnt);
    if (hdr.w1_bits == 16) {
        read_bytes(net.v2_w1_q.data(), w1_cnt * sizeof(int16_t));
    } else {
        std::vector<float> scale_w1(static_cast<size_t>(n_sp));
        std::vector<int8_t> qw1(w1_cnt);
        read_bytes(scale_w1.data(), static_cast<size_t>(n_sp) * sizeof(float));
        read_bytes(qw1.data(), w1_cnt * sizeof(int8_t));
        for (int r = 0; r < n_sp; ++r) {
            float sc = scale_w1[r] * static_cast<float>(NNUE_V2_QA);
            for (int c = 0; c < h1; ++c) {
                int v = static_cast<int>(std::lround(static_cast<float>(qw1[static_cast<size_t>(r) * h1 + c]) * sc));
                net.v2_w1_q[static_cast<size_t>(r) * h1 + c] = clamp_i16(v);
            }
        }
    }
    read_bytes(net.v2_b1_q, static_cast<size_t>(h1) * sizeof(int16_t));

    // Layer 2 (H1 int16 + Dense int16 -> float)
    read_bytes(net.v2_scale_w2_h1, static_cast<size_t>(h2) * sizeof(float));
    for (int j = 0; j < h2; ++j) {
        net.v2_scale_w2_h1[j] /= static_cast<float>(NNUE_V2_CRELU_Q);
    }
    read_bytes(net.v2_w2_h1_q, w2_h1_cnt * sizeof(int16_t));

    float scale_w2_d[NNUE_MAX_H2];
    std::vector<int16_t> qw2_d(w2_d_cnt);
    read_bytes(scale_w2_d, static_cast<size_t>(h2) * sizeof(float));
    read_bytes(qw2_d.data(), w2_d_cnt * sizeof(int16_t));
    for (int j = 0; j < h2; ++j) {
        float sc = scale_w2_d[j];
        for (int k = 0; k < n_d; ++k) {
            net.v2_w2_d[static_cast<size_t>(j) * n_d + k] =
                static_cast<float>(qw2_d[static_cast<size_t>(j) * n_d + k]) * sc;
        }
    }
    read_bytes(net.v2_b2, static_cast<size_t>(h2) * sizeof(float));

    // Layer 3 (H2=32 -> H3=16 int16)
    read_bytes(net.v2_scale_w3, static_cast<size_t>(h3) * sizeof(float));
    for (int k = 0; k < h3; ++k) {
        net.v2_scale_w3[k] /= static_cast<float>(NNUE_V2_CRELU_Q);
    }
    read_bytes(net.v2_w3_q, w3_cnt * sizeof(int16_t));
    read_bytes(net.v2_b3, static_cast<size_t>(h3) * sizeof(float));

    // Layer 4 (H3=16 -> 1 float32)
    read_bytes(net.v2_w4, static_cast<size_t>(h3) * sizeof(float));
    read_bytes(&net.v2_b4, sizeof(float));

    net.loaded = true;
    return true;
}

} // namespace

bool nnue_load_mem_into(const uint8_t* data, size_t size, NNUENetwork& net) {
    net.loaded = false;
    if (!data || size < sizeof(NNUEHeader)) return false;

    NNUEHeader hdr{};
    std::memcpy(&hdr, data, sizeof(NNUEHeader));
    if (hdr.magic != NNUE_MAGIC) return false;

    if (hdr.version == 3) {
        return load_v3_mem(data, size, hdr, net);
    }
    if (hdr.version != 2) return false;

    // Legacy V1 (version == 2)
    if ((hdr.h1 != 64 && hdr.h1 != 128) || hdr.h2 != 16) return false;
    if (hdr.act > NNUE_ACT_SCRELU) return false;
    if (hdr.num_buckets != 1 && hdr.num_buckets != 4) return false;

    const size_t h1    = hdr.h1;
    const size_t h2    = hdr.h2;
    const size_t l2_in = h1 + NNUE_DENSE_IN;
    const size_t nb    = hdr.num_buckets;

    const size_t w1_cnt = NNUE_SPARSE_IN * h1;
    const size_t w2_cnt = h2 * l2_in;
    const size_t w3_cnt = nb * h2;
    const size_t w1_elem_bytes = (hdr.w1_bits == 16) ? sizeof(int16_t) : sizeof(int8_t);
    if (hdr.w1_bits != 0 && hdr.w1_bits != 8 && hdr.w1_bits != 16) return false;

    const size_t needed = sizeof(NNUEHeader) +
                          NNUE_SPARSE_IN * sizeof(float) + w1_cnt * w1_elem_bytes +
                          h1 * sizeof(float) +
                          h2 * sizeof(float) + w2_cnt * sizeof(int16_t) +
                          h2 * sizeof(float) +
                          w3_cnt * sizeof(float) + nb * sizeof(float);
    if (size < needed) return false;

    const uint8_t* ptr = data + sizeof(NNUEHeader);
    auto read_f32 = [&](float* dst, size_t cnt) {
        std::memcpy(dst, ptr, cnt * sizeof(float));
        ptr += cnt * sizeof(float);
    };

    net.arch        = NNUE_ARCH_V1;
    net.h1          = static_cast<int>(h1);
    net.h2          = static_cast<int>(h2);
    net.h3          = 0;
    net.num_sparse  = NNUE_SPARSE_IN;
    net.num_dense   = NNUE_DENSE_IN;
    net.act         = hdr.act;
    net.num_buckets = static_cast<int>(nb);

    float scale_w1[NNUE_SPARSE_IN];
    read_f32(scale_w1, NNUE_SPARSE_IN);
    if (hdr.w1_bits == 16) {
        std::vector<int16_t> qw1(w1_cnt);
        std::memcpy(qw1.data(), ptr, w1_cnt * sizeof(int16_t));
        for (size_t r = 0; r < NNUE_SPARSE_IN; ++r) {
            float sc = scale_w1[r];
            for (size_t c = 0; c < h1; ++c) {
                net.w1[r * h1 + c] = static_cast<float>(qw1[r * h1 + c]) * sc;
            }
        }
        ptr += w1_cnt * sizeof(int16_t);
    } else {
        const auto* qw1 = reinterpret_cast<const int8_t*>(ptr);
        for (size_t r = 0; r < NNUE_SPARSE_IN; ++r) {
            float sc = scale_w1[r];
            for (size_t c = 0; c < h1; ++c) {
                net.w1[r * h1 + c] = static_cast<float>(qw1[r * h1 + c]) * sc;
            }
        }
        ptr += w1_cnt * sizeof(int8_t);
    }
    read_f32(net.b1, h1);

    float scale_w2[16];
    read_f32(scale_w2, h2);
    std::vector<int16_t> qw2(w2_cnt);
    std::memcpy(qw2.data(), ptr, w2_cnt * sizeof(int16_t));
    for (size_t r = 0; r < h2; ++r) {
        float sc = scale_w2[r];
        for (size_t c = 0; c < l2_in; ++c) {
            net.w2[r * l2_in + c] = static_cast<float>(qw2[r * l2_in + c]) * sc;
        }
    }
    ptr += w2_cnt * sizeof(int16_t);
    read_f32(net.b2, h2);

    read_f32(net.w3, w3_cnt);
    read_f32(net.b3, nb);

    net.loaded = true;
    return true;
}

bool nnue_load_file_into(const char* path, NNUENetwork& net) {
    net.loaded = false;
    if (!path) return false;
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    std::streamsize sz = ifs.tellg();
    if (sz < static_cast<std::streamsize>(sizeof(NNUEHeader))) return false;
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    if (!ifs.read(reinterpret_cast<char*>(buf.data()), sz)) return false;
    return nnue_load_mem_into(buf.data(), buf.size(), net);
}

bool nnue_init_from_embedded() {
    if (!NNUE_EMBED_AVAILABLE || NNUE_EMBED_B85_LEN == 0 || NNUE_EMBED_RAW_LEN == 0) {
        g_nnue_net.loaded = false;
        return false;
    }
    std::vector<uint8_t> raw;
    if (!decode_base85(NNUE_EMBED_B85, NNUE_EMBED_B85_LEN, NNUE_EMBED_RAW_LEN, raw)) {
        g_nnue_net.loaded = false;
        return false;
    }
    return nnue_load_mem_into(raw.data(), raw.size(), g_nnue_net);
}

bool nnue_load_from_file(const char* path) {
    return nnue_load_file_into(path, g_nnue_net);
}

bool nnue_load_from_memory(const uint8_t* data, size_t size) {
    return nnue_load_mem_into(data, size, g_nnue_net);
}

bool nnue_is_loaded() {
    return g_nnue_net.loaded;
}

const NNUENetwork& nnue_global() {
    return g_nnue_net;
}

// ============================================================
// Legacy V1 Accumulator & Eval
// ============================================================

void nnue_refresh_acc_net(const NNUENetwork& net, const State& st,
                          NNUEAcc& acc_red, NNUEAcc& acc_blue) {
    const int H1 = net.h1;
    std::memcpy(acc_red.v,  net.b1, static_cast<size_t>(H1) * sizeof(float));
    std::memcpy(acc_blue.v, net.b1, static_cast<size_t>(H1) * sizeof(float));

    for (int p = 0; p < NUM_PIECES; ++p) {
        int sq = st.pos[p];
        if (sq < 0) continue;
        const float* wr = net.w1 + static_cast<size_t>(feat_idx_red(p, sq)) * H1;
        const float* wb = net.w1 + static_cast<size_t>(feat_idx_blue(p, sq)) * H1;
        for (int i = 0; i < H1; ++i) {
            acc_red.v[i]  += wr[i];
            acc_blue.v[i] += wb[i];
        }
    }
}

void nnue_update_acc_net(const NNUENetwork& net, NNUEAcc& acc_red, NNUEAcc& acc_blue,
                         Move m, int8_t captured) {
    const int H1 = net.h1;
    const float* wr_sub = net.w1 + static_cast<size_t>(feat_idx_red(m.piece, m.from)) * H1;
    const float* wr_add = net.w1 + static_cast<size_t>(feat_idx_red(m.piece, m.to)) * H1;
    const float* wb_sub = net.w1 + static_cast<size_t>(feat_idx_blue(m.piece, m.from)) * H1;
    const float* wb_add = net.w1 + static_cast<size_t>(feat_idx_blue(m.piece, m.to)) * H1;

    if (captured >= 0) {
        const float* wr_cap = net.w1 + static_cast<size_t>(feat_idx_red(captured, m.to)) * H1;
        const float* wb_cap = net.w1 + static_cast<size_t>(feat_idx_blue(captured, m.to)) * H1;
        for (int i = 0; i < H1; ++i) {
            acc_red.v[i]  += wr_add[i] - wr_sub[i] - wr_cap[i];
            acc_blue.v[i] += wb_add[i] - wb_sub[i] - wb_cap[i];
        }
    } else {
        for (int i = 0; i < H1; ++i) {
            acc_red.v[i]  += wr_add[i] - wr_sub[i];
            acc_blue.v[i] += wb_add[i] - wb_sub[i];
        }
    }
}

float nnue_eval_stm_net(const NNUENetwork& net, const State& st,
                        const NNUEAcc& acc_red, const NNUEAcc& acc_blue) {
    if (net.arch != NNUE_ARCH_V1) {
        return nnue_eval_direct_net(net, st);
    }

    const float* acc = (st.stm == RED) ? acc_red.v : acc_blue.v;
    if (net.h1 == 64 && net.h2 == 16 && net.act == NNUE_ACT_SCRELU && net.num_buckets == 1) {
        return eval_h64_screlu_b1(net, st, acc);
    }

    const int H1    = net.h1;
    const int H2    = net.h2;
    const int l2_in = H1 + NNUE_DENSE_IN;
    const uint8_t act = net.act;

    float x2[NNUE_MAX_H1 + NNUE_DENSE_IN];
    for (int i = 0; i < H1; ++i) {
        x2[i] = apply_act(acc[i], act);
    }

    const uint8_t me  = st.stm;
    const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
    const uint8_t my_mask = st.mask[me];
    const uint8_t op_mask = st.mask[opp];
    const int base_me  = static_cast<int>(me) * PIECES_SIDE;
    const int base_opp = static_cast<int>(opp) * PIECES_SIDE;

    float* d = x2 + H1;
    int my_cnt = 0;
    int op_cnt = 0;

    for (int i = 0; i < PIECES_SIDE; ++i) {
        if ((my_mask >> i) & 1) {
            ++my_cnt;
            int sq = st.pos[base_me + i];
            if (me == BLUE) sq = rotate_sq_180(sq);
            int r = sq_row(sq);
            int c = sq_col(sq);
            d[i]      = get_piece_coverage(my_mask, i);
            d[12 + i] = static_cast<float>(r < c ? r : c) * 0.25f;
        } else {
            d[i]      = 0.0f;
            d[12 + i] = 0.0f;
        }

        if ((op_mask >> i) & 1) {
            ++op_cnt;
            int sq = st.pos[base_opp + i];
            if (me == BLUE) sq = rotate_sq_180(sq);
            int r = sq_row(sq);
            int c = sq_col(sq);
            d[6 + i]  = get_piece_coverage(op_mask, i);
            d[18 + i] = static_cast<float>(4 - (r > c ? r : c)) * 0.25f;
        } else {
            d[6 + i]  = 0.0f;
            d[18 + i] = 0.0f;
        }
    }
    d[24] = static_cast<float>(my_cnt) / 6.0f;
    d[25] = static_cast<float>(op_cnt) / 6.0f;
    d[26] = static_cast<float>(my_cnt + op_cnt) / 12.0f;

    const int bucket = (net.num_buckets == 1) ? 0 : total_cnt_bucket(my_cnt + op_cnt);
    const float* w3_row = net.w3 + static_cast<size_t>(bucket) * H2;
    float logit = net.b3[bucket];

    for (int j = 0; j < H2; ++j) {
        const float* w2_row = net.w2 + static_cast<size_t>(j) * l2_in;
        float sum = net.b2[j];
        for (int i = 0; i < l2_in; ++i) {
            sum += w2_row[i] * x2[i];
        }
        logit += w3_row[j] * apply_act(sum, act);
    }

    float prob = 1.0f / (1.0f + std::exp(-logit));
    return std::max(EVAL_MIN, std::min(EVAL_MAX, prob));
}

// ============================================================
// V2 Prototype A Hybrid Incremental Accumulator (4 views: side x diag)
// ============================================================

void nnue_proto_a_refresh(const NNUENetwork& net, const State& st, NNUEAccV2A& acc) {
    const int H1 = net.h1;
    const int16_t* w1 = net.v2_w1_q.data();
    for (int s = 0; s < 2; ++s) {
        for (int d = 0; d < 2; ++d) {
            std::memcpy(acc.v[s][d], net.v2_b1_q, static_cast<size_t>(H1) * sizeof(int16_t));
        }
    }

    for (int p = 0; p < NUM_PIECES; ++p) {
        int sq = st.pos[p];
        if (sq < 0) continue;
        uint8_t pside = piece_side(p);
        int pidx = piece_idx(p);
        uint8_t pid = get_piece_dice_profile(st.mask[pside], pidx).profile_id;

        // Red view (stm == RED)
        int r_sq0 = sq;
        int r_sq1 = mirror_sq_diag(r_sq0);
        bool r_mine = (pside == RED);
        acc_add_row(acc.v[RED][0], w1 + static_cast<size_t>(proto_a_feat_idx(r_mine, r_sq0, pid)) * H1, H1);
        acc_add_row(acc.v[RED][1], w1 + static_cast<size_t>(proto_a_feat_idx(r_mine, r_sq1, pid)) * H1, H1);

        // Blue view (stm == BLUE)
        int b_sq0 = rotate_sq_180(sq);
        int b_sq1 = mirror_sq_diag(b_sq0);
        bool b_mine = (pside == BLUE);
        acc_add_row(acc.v[BLUE][0], w1 + static_cast<size_t>(proto_a_feat_idx(b_mine, b_sq0, pid)) * H1, H1);
        acc_add_row(acc.v[BLUE][1], w1 + static_cast<size_t>(proto_a_feat_idx(b_mine, b_sq1, pid)) * H1, H1);
    }
}

void nnue_proto_a_update(const NNUENetwork& net, const State& before_st, const State& after_st,
                         Move m, int8_t captured, NNUEAccV2A& acc) {
    const int H1 = net.h1;
    const int16_t* w1 = net.v2_w1_q.data();

    auto sub_piece = [&](uint8_t pside, int sq, uint8_t pid) {
        int r0 = sq, r1 = mirror_sq_diag(r0);
        bool rm = (pside == RED);
        acc_sub_row(acc.v[RED][0],  w1 + static_cast<size_t>(proto_a_feat_idx(rm, r0, pid)) * H1, H1);
        acc_sub_row(acc.v[RED][1],  w1 + static_cast<size_t>(proto_a_feat_idx(rm, r1, pid)) * H1, H1);
        int b0 = rotate_sq_180(sq), b1 = mirror_sq_diag(b0);
        bool bm = (pside == BLUE);
        acc_sub_row(acc.v[BLUE][0], w1 + static_cast<size_t>(proto_a_feat_idx(bm, b0, pid)) * H1, H1);
        acc_sub_row(acc.v[BLUE][1], w1 + static_cast<size_t>(proto_a_feat_idx(bm, b1, pid)) * H1, H1);
    };
    auto add_piece = [&](uint8_t pside, int sq, uint8_t pid) {
        int r0 = sq, r1 = mirror_sq_diag(r0);
        bool rm = (pside == RED);
        acc_add_row(acc.v[RED][0],  w1 + static_cast<size_t>(proto_a_feat_idx(rm, r0, pid)) * H1, H1);
        acc_add_row(acc.v[RED][1],  w1 + static_cast<size_t>(proto_a_feat_idx(rm, r1, pid)) * H1, H1);
        int b0 = rotate_sq_180(sq), b1 = mirror_sq_diag(b0);
        bool bm = (pside == BLUE);
        acc_add_row(acc.v[BLUE][0], w1 + static_cast<size_t>(proto_a_feat_idx(bm, b0, pid)) * H1, H1);
        acc_add_row(acc.v[BLUE][1], w1 + static_cast<size_t>(proto_a_feat_idx(bm, b1, pid)) * H1, H1);
    };

    uint8_t mside = piece_side(m.piece);
    int midx      = piece_idx(m.piece);

    if (captured < 0) {
        // Fast path (~75% of moves): alive masks unchanged, only 1 piece moved!
        uint8_t pid = get_piece_dice_profile(before_st.mask[mside], midx).profile_id;
        sub_piece(mside, m.from, pid);
        add_piece(mside, m.to, pid);
        return;
    }

    uint8_t cside = piece_side(captured);
    int cidx      = piece_idx(captured);

    // Update captured side: remove captured piece, update profile_id for any changed survivors
    uint8_t old_cm = before_st.mask[cside];
    uint8_t new_cm = after_st.mask[cside];
    sub_piece(cside, m.to, get_piece_dice_profile(old_cm, cidx).profile_id);
    for (int i = 0; i < PIECES_SIDE; ++i) {
        if (!((new_cm >> i) & 1u)) continue;
        int p = make_piece(cside, i);
        uint8_t old_pid = get_piece_dice_profile(old_cm, i).profile_id;
        uint8_t new_pid = get_piece_dice_profile(new_cm, i).profile_id;
        if (p == static_cast<int>(m.piece)) {
            // Self-capture: moving piece changed both square and possibly profile_id
            sub_piece(cside, m.from, old_pid);
            add_piece(cside, m.to, new_pid);
        } else if (old_pid != new_pid) {
            int sq = after_st.pos[p];
            sub_piece(cside, sq, old_pid);
            add_piece(cside, sq, new_pid);
        }
    }

    if (cside != mside) {
        // Enemy capture: moving piece's side mask did not change
        uint8_t pid = get_piece_dice_profile(before_st.mask[mside], midx).profile_id;
        sub_piece(mside, m.from, pid);
        add_piece(mside, m.to, pid);
    }
}

float nnue_proto_a_eval(const NNUENetwork& net, const State& st, const NNUEAccV2A& acc) {
    float dense[NUM_DENSE_V2_PROTOA];
    float logit_race = 0.0f;
    uint8_t cdiag = 0;
    extract_dense_proto_a(st, dense, logit_race, cdiag);
#ifdef __AVX2__
    return v2_head_from_acc_avx2(net, acc.v[st.stm][cdiag], dense, logit_race);
#else
    return v2_head_from_acc_scalar(net, acc.v[st.stm][cdiag], dense, logit_race);
#endif
}

// ============================================================
// V2 Direct Leaf Evaluation (Scalar & AVX2)
// ============================================================

float nnue_eval_v2_scalar(const NNUENetwork& net, const State& st) {
    const int H1 = net.h1;
    const int16_t* w1 = net.v2_w1_q.data();
    alignas(32) int16_t acc[NNUE_MAX_H1];
    std::memcpy(acc, net.v2_b1_q, static_cast<size_t>(H1) * sizeof(int16_t));

    if (net.arch == NNUE_ARCH_V2_PROTO_B) {
        FeaturesV2 f;
        extract_features_v2(st, f);
        if (H1 == 64) {
#if defined(__SSE2__)
            __m128i a0 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 0));
            __m128i a1 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 8));
            __m128i a2 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 16));
            __m128i a3 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 24));
            __m128i a4 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 32));
            __m128i a5 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 40));
            __m128i a6 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 48));
            __m128i a7 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 56));
            for (int k = 0; k < f.num_sparse; ++k) {
                const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * 64;
                a0 = _mm_add_epi16(a0, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 0)));
                a1 = _mm_add_epi16(a1, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 8)));
                a2 = _mm_add_epi16(a2, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 16)));
                a3 = _mm_add_epi16(a3, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 24)));
                a4 = _mm_add_epi16(a4, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 32)));
                a5 = _mm_add_epi16(a5, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 40)));
                a6 = _mm_add_epi16(a6, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 48)));
                a7 = _mm_add_epi16(a7, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 56)));
            }
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 0),  a0);
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 8),  a1);
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 16), a2);
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 24), a3);
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 32), a4);
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 40), a5);
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 48), a6);
            _mm_store_si128(reinterpret_cast<__m128i*>(acc + 56), a7);
            return v2_head_h64_d24_sse2(net, acc, f.dense, f.logit_race);
#else
            for (int k = 0; k < f.num_sparse; ++k) {
                const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * 64;
                for (int i = 0; i < 64; ++i) {
                    acc[i] = static_cast<int16_t>(acc[i] + row[i]);
                }
            }
            return v2_head_h64_d24_scalar(net, acc, f.dense, f.logit_race);
#endif
        }
        for (int k = 0; k < f.num_sparse; ++k) {
            const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * H1;
            for (int i = 0; i < H1; ++i) {
                acc[i] = static_cast<int16_t>(acc[i] + row[i]);
            }
        }
        return v2_head_from_acc_scalar(net, acc, f.dense, f.logit_race);
    }

    // Proto A direct leaf eval
    int8_t cpos[NUM_PIECES];
    uint8_t mr = 0, mb = 0;
    canonicalize_pos_8way(st, cpos, mr, mb);
    for (int p = 0; p < PIECES_SIDE; ++p) {
        if ((mr >> p) & 1u) {
            uint8_t pid = get_piece_dice_profile(mr, p).profile_id;
            const int16_t* row = w1 + static_cast<size_t>(cpos[p] * 16 + pid) * H1;
            for (int i = 0; i < H1; ++i) acc[i] = static_cast<int16_t>(acc[i] + row[i]);
        }
    }
    for (int p = 0; p < PIECES_SIDE; ++p) {
        if ((mb >> p) & 1u) {
            uint8_t pid = get_piece_dice_profile(mb, p).profile_id;
            const int16_t* row = w1 + static_cast<size_t>(400 + cpos[6 + p] * 16 + pid) * H1;
            for (int i = 0; i < H1; ++i) acc[i] = static_cast<int16_t>(acc[i] + row[i]);
        }
    }
    float dense[NUM_DENSE_V2_PROTOA];
    float logit_race = 0.0f;
    uint8_t cdiag = 0;
    extract_dense_proto_a(st, dense, logit_race, cdiag);
    return v2_head_from_acc_scalar(net, acc, dense, logit_race);
}

#ifdef EWN_HAS_AVX2_KERNEL
EWN_AVX2_TARGET static float nnue_eval_v2_proto_b_from_features_avx2(
    const NNUENetwork& net, const FeaturesV2& f) {
    const int H1 = net.h1;
    const int16_t* w1 = net.v2_w1_q.data();
    alignas(32) int16_t acc[NNUE_MAX_H1];
    std::memcpy(acc, net.v2_b1_q, static_cast<size_t>(H1) * sizeof(int16_t));

    if (H1 == 64) {
        __m256i a0 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 0));
        __m256i a1 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 16));
        __m256i a2 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 32));
        __m256i a3 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 48));
        for (int k = 0; k < f.num_sparse; ++k) {
            const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * 64;
            a0 = _mm256_add_epi16(a0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 0)));
            a1 = _mm256_add_epi16(a1, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 16)));
            a2 = _mm256_add_epi16(a2, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 32)));
            a3 = _mm256_add_epi16(a3, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 48)));
        }
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 0),  a0);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 16), a1);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 32), a2);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 48), a3);
    } else {
        __m256i a0 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 0));
        __m256i a1 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 16));
        __m256i a2 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 32));
        __m256i a3 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 48));
        __m256i a4 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 64));
        __m256i a5 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 80));
        __m256i a6 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 96));
        __m256i a7 = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + 112));
        for (int k = 0; k < f.num_sparse; ++k) {
            const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * 128;
            a0 = _mm256_add_epi16(a0, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 0)));
            a1 = _mm256_add_epi16(a1, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 16)));
            a2 = _mm256_add_epi16(a2, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 32)));
            a3 = _mm256_add_epi16(a3, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 48)));
            a4 = _mm256_add_epi16(a4, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 64)));
            a5 = _mm256_add_epi16(a5, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 80)));
            a6 = _mm256_add_epi16(a6, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 96)));
            a7 = _mm256_add_epi16(a7, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + 112)));
        }
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 0),   a0);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 16),  a1);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 32),  a2);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 48),  a3);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 64),  a4);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 80),  a5);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 96),  a6);
        _mm256_store_si256(reinterpret_cast<__m256i*>(acc + 112), a7);
    }
    return v2_head_from_acc_avx2(net, acc, f.dense, f.logit_race);
}

EWN_AVX2_TARGET static float nnue_eval_v2_proto_a_avx2(const NNUENetwork& net, const State& st) {
    const int H1 = net.h1;
    const int16_t* w1 = net.v2_w1_q.data();
    alignas(32) int16_t acc[NNUE_MAX_H1];
    std::memcpy(acc, net.v2_b1_q, static_cast<size_t>(H1) * sizeof(int16_t));
    int8_t cpos[NUM_PIECES];
    uint8_t mr = 0, mb = 0;
    canonicalize_pos_8way(st, cpos, mr, mb);
    for (int p = 0; p < PIECES_SIDE; ++p) {
        if ((mr >> p) & 1u) {
            uint8_t pid = get_piece_dice_profile(mr, p).profile_id;
            const int16_t* row = w1 + static_cast<size_t>(cpos[p] * 16 + pid) * H1;
            for (int i = 0; i < H1; i += 16) {
                __m256i a = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + i));
                __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + i));
                _mm256_store_si256(reinterpret_cast<__m256i*>(acc + i), _mm256_add_epi16(a, b));
            }
        }
    }
    for (int p = 0; p < PIECES_SIDE; ++p) {
        if ((mb >> p) & 1u) {
            uint8_t pid = get_piece_dice_profile(mb, p).profile_id;
            const int16_t* row = w1 + static_cast<size_t>(400 + cpos[6 + p] * 16 + pid) * H1;
            for (int i = 0; i < H1; i += 16) {
                __m256i a = _mm256_load_si256(reinterpret_cast<const __m256i*>(acc + i));
                __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + i));
                _mm256_store_si256(reinterpret_cast<__m256i*>(acc + i), _mm256_add_epi16(a, b));
            }
        }
    }
    float dense[NUM_DENSE_V2_PROTOA];
    float logit_race = 0.0f;
    uint8_t cdiag = 0;
    extract_dense_proto_a(st, dense, logit_race, cdiag);
    return v2_head_from_acc_avx2(net, acc, dense, logit_race);
}
#endif

float nnue_eval_v2_avx2(const NNUENetwork& net, const State& st) {
#ifdef EWN_HAS_AVX2_KERNEL
#ifdef EWN_RUNTIME_AVX2
    if (!cpu_supports_avx2()) {
        return nnue_eval_v2_scalar(net, st);
    }
#endif
    if (net.arch == NNUE_ARCH_V2_PROTO_B) {
        FeaturesV2 f;
        extract_features_v2(st, f);
        return nnue_eval_v2_proto_b_from_features_avx2(net, f);
    }
    return nnue_eval_v2_proto_a_avx2(net, st);
#else
    return nnue_eval_v2_scalar(net, st);
#endif
}

bool nnue_has_avx2_kernel() {
#if defined(__AVX2__)
    return true;
#elif defined(EWN_RUNTIME_AVX2)
    return cpu_supports_avx2();
#else
    return false;
#endif
}

float nnue_eval_v2_proto_b_from_canon(const NNUENetwork& net,
                                      const int8_t cpos[NUM_PIECES],
                                      uint8_t mr, uint8_t mb, uint8_t canon_diag) {
    FeaturesV2 f;
    extract_features_v2_from_canon(cpos, mr, mb, canon_diag, f);

#ifdef EWN_HAS_AVX2_KERNEL
#ifdef EWN_RUNTIME_AVX2
    if (cpu_supports_avx2()) {
        return nnue_eval_v2_proto_b_from_features_avx2(net, f);
    }
#else
    return nnue_eval_v2_proto_b_from_features_avx2(net, f);
#endif
#endif

    const int H1 = net.h1;
    const int16_t* w1 = net.v2_w1_q.data();
    alignas(32) int16_t acc[NNUE_MAX_H1];
    std::memcpy(acc, net.v2_b1_q, static_cast<size_t>(H1) * sizeof(int16_t));
    if (H1 == 64) {
#if defined(__SSE2__)
        __m128i a0 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 0));
        __m128i a1 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 8));
        __m128i a2 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 16));
        __m128i a3 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 24));
        __m128i a4 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 32));
        __m128i a5 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 40));
        __m128i a6 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 48));
        __m128i a7 = _mm_load_si128(reinterpret_cast<const __m128i*>(acc + 56));
        for (int k = 0; k < f.num_sparse; ++k) {
            const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * 64;
            a0 = _mm_add_epi16(a0, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 0)));
            a1 = _mm_add_epi16(a1, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 8)));
            a2 = _mm_add_epi16(a2, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 16)));
            a3 = _mm_add_epi16(a3, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 24)));
            a4 = _mm_add_epi16(a4, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 32)));
            a5 = _mm_add_epi16(a5, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 40)));
            a6 = _mm_add_epi16(a6, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 48)));
            a7 = _mm_add_epi16(a7, _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + 56)));
        }
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 0),  a0);
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 8),  a1);
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 16), a2);
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 24), a3);
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 32), a4);
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 40), a5);
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 48), a6);
        _mm_store_si128(reinterpret_cast<__m128i*>(acc + 56), a7);
        return v2_head_h64_d24_sse2(net, acc, f.dense, f.logit_race);
#else
        for (int k = 0; k < f.num_sparse; ++k) {
            const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * 64;
            for (int i = 0; i < 64; ++i) {
                acc[i] = static_cast<int16_t>(acc[i] + row[i]);
            }
        }
        return v2_head_h64_d24_scalar(net, acc, f.dense, f.logit_race);
#endif
    }
    for (int k = 0; k < f.num_sparse; ++k) {
        const int16_t* row = w1 + static_cast<size_t>(f.sparse_idx[k]) * H1;
        for (int i = 0; i < H1; ++i) {
            acc[i] = static_cast<int16_t>(acc[i] + row[i]);
        }
    }
    return v2_head_from_acc_scalar(net, acc, f.dense, f.logit_race);
}

float nnue_eval_direct_net(const NNUENetwork& net, const State& st) {
    if (net.arch != NNUE_ARCH_V1) {
#ifdef EWN_HAS_AVX2_KERNEL
        return nnue_eval_v2_avx2(net, st);
#else
        return nnue_eval_v2_scalar(net, st);
#endif
    }

    // Legacy V1 direct leaf evaluation
    const int H1 = net.h1;
    NNUEAcc acc{};
    std::memcpy(acc.v, net.b1, static_cast<size_t>(H1) * sizeof(float));

    const bool is_red = (st.stm == RED);
    for (int p = 0; p < NUM_PIECES; ++p) {
        int sq = st.pos[p];
        if (sq < 0) continue;
        int fidx = is_red ? feat_idx_red(p, sq) : feat_idx_blue(p, sq);
        const float* w = net.w1 + static_cast<size_t>(fidx) * H1;
        if (H1 == 64) {
            for (int i = 0; i < 64; ++i) acc.v[i] += w[i];
        } else {
            for (int i = 0; i < H1; ++i) acc.v[i] += w[i];
        }
    }

    if (net.h1 == 64 && net.h2 == 16 && net.act == NNUE_ACT_SCRELU && net.num_buckets == 1) {
        return eval_h64_screlu_b1(net, st, acc.v);
    }
    return nnue_eval_stm_net(net, st, acc, acc);
}

uint32_t nnue_network_id(const NNUENetwork& net) {
    if (!net.loaded) return 0u;
    uint32_t h = 2166136261u;
    auto mix_u32 = [&](uint32_t v) {
        h ^= v;
        h *= 16777619u;
    };
    mix_u32(static_cast<uint32_t>(net.arch));
    mix_u32(static_cast<uint32_t>(net.h1));
    mix_u32(static_cast<uint32_t>(net.h2));
    mix_u32(static_cast<uint32_t>(net.h3));
    mix_u32(static_cast<uint32_t>(net.act));
    mix_u32(static_cast<uint32_t>(net.num_buckets));
    if (net.arch == NNUE_ARCH_V1) {
        for (int i = 0; i < 16; ++i) {
            uint32_t bits = 0;
            std::memcpy(&bits, &net.w1[i * 19], sizeof(bits));
            mix_u32(bits);
            std::memcpy(&bits, &net.w3[i % net.h2], sizeof(bits));
            mix_u32(bits);
        }
    } else {
        uint32_t bits = 0;
        std::memcpy(&bits, &net.w_race, sizeof(bits));
        mix_u32(bits);
        std::memcpy(&bits, &net.v2_b4, sizeof(bits));
        mix_u32(bits);
        const size_t n = net.v2_w1_q.size();
        for (size_t i = 0; i < 32 && n > 0; ++i) {
            mix_u32(static_cast<uint32_t>(static_cast<uint16_t>(net.v2_w1_q[(i * 997) % n])));
        }
        for (int i = 0; i < net.h3; ++i) {
            std::memcpy(&bits, &net.v2_w4[i], sizeof(bits));
            mix_u32(bits);
        }
    }
    return (h < 16u) ? (h + 16u) : h;
}

void nnue_refresh_acc(const State& st, NNUEAcc& acc_red, NNUEAcc& acc_blue) {
    nnue_refresh_acc_net(g_nnue_net, st, acc_red, acc_blue);
}

void nnue_update_acc(NNUEAcc& acc_red, NNUEAcc& acc_blue, Move m, int8_t captured) {
    nnue_update_acc_net(g_nnue_net, acc_red, acc_blue, m, captured);
}

float nnue_eval_stm(const State& st, const NNUEAcc& acc_red, const NNUEAcc& acc_blue) {
    return nnue_eval_stm_net(g_nnue_net, st, acc_red, acc_blue);
}

} // namespace ewn
