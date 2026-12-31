#include "core/tb_k4_reader.h"
#include "core/board.h"
#include "core/tb_common.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>
#ifdef _WIN32
#include <filesystem>
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ewn {

namespace {

struct TbK4Mapped {
    bool            loaded = false;
    const uint8_t*  base   = nullptr;
    size_t          mapped_size = 0;

#ifdef _WIN32
    HANDLE          h_file = INVALID_HANDLE_VALUE;
    HANDLE          h_map  = nullptr;
#else
    int             fd     = -1;
#endif

    TbK4Header      hdr{};
    const uint16_t* p_2v1 = nullptr;
    const uint16_t* p_1v2 = nullptr;
    const uint16_t* p_3v1 = nullptr;
    const uint16_t* p_1v3 = nullptr;
    const uint16_t* p_2v2 = nullptr;

    std::vector<int> map_3;
    std::vector<int> map_3v1;
    std::vector<int> map_2v2;

    void unmap() {
        loaded = false;
        p_2v1 = p_1v2 = p_3v1 = p_1v3 = p_2v2 = nullptr;
#ifdef _WIN32
        if (base != nullptr) {
            UnmapViewOfFile(base);
            base = nullptr;
        }
        if (h_map != nullptr) {
            CloseHandle(h_map);
            h_map = nullptr;
        }
        if (h_file != INVALID_HANDLE_VALUE) {
            CloseHandle(h_file);
            h_file = INVALID_HANDLE_VALUE;
        }
#else
        if (base != nullptr) {
            munmap(const_cast<uint8_t*>(base), mapped_size);
            base = nullptr;
        }
        if (fd >= 0) {
            close(fd);
            fd = -1;
        }
#endif
        mapped_size = 0;
    }

    ~TbK4Mapped() {
        unmap();
    }
};

TbK4Mapped g_tbk4;

} // namespace

void tb_k4_unload() {
    g_tbk4.unmap();
}

bool tb_k4_is_loaded() {
    return g_tbk4.loaded;
}

bool tb_k4_load(const std::string& path) {
    g_tbk4.unmap();
    if (path.empty()) return false;

#ifdef _WIN32
    HANDLE hf = CreateFileW(std::filesystem::u8path(path).c_str(), GENERIC_READ, FILE_SHARE_READ,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER fsz{};
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart < static_cast<LONGLONG>(sizeof(TbK4Header))) {
        CloseHandle(hf);
        return false;
    }

    HANDLE hm = CreateFileMappingA(hf, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (hm == nullptr) {
        CloseHandle(hf);
        return false;
    }

    const void* view = MapViewOfFile(hm, FILE_MAP_READ, 0, 0, 0);
    if (view == nullptr) {
        CloseHandle(hm);
        CloseHandle(hf);
        return false;
    }

    g_tbk4.h_file      = hf;
    g_tbk4.h_map       = hm;
    g_tbk4.base        = static_cast<const uint8_t*>(view);
    g_tbk4.mapped_size = static_cast<size_t>(fsz.QuadPart);
#else
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) return false;

    struct stat st_buf{};
    if (fstat(fd, &st_buf) != 0 || st_buf.st_size < static_cast<off_t>(sizeof(TbK4Header))) {
        close(fd);
        return false;
    }

    size_t fsz = static_cast<size_t>(st_buf.st_size);
    void* view = mmap(nullptr, fsz, PROT_READ, MAP_PRIVATE, fd, 0);
    if (view == MAP_FAILED) {
        close(fd);
        return false;
    }

    g_tbk4.fd          = fd;
    g_tbk4.base        = static_cast<const uint8_t*>(view);
    g_tbk4.mapped_size = fsz;
#endif

    TbK4Header hdr{};
    std::memcpy(&hdr, g_tbk4.base, sizeof(TbK4Header));
    if (hdr.magic != TB_MAGIC_K4 || hdr.version != 1 || hdr.format != 1 ||
        hdr.total_bytes != static_cast<uint64_t>(g_tbk4.mapped_size)) {
        g_tbk4.unmap();
        return false;
    }

    if (g_tbk4.map_3.empty()) {
        int d3   = build_spatial_3_diag_map(g_tbk4.map_3);
        int d3v1 = build_spatial_3v1_diag_map(g_tbk4.map_3v1);
        int d2v2 = build_spatial_4_diag_map(g_tbk4.map_2v2);
        if (static_cast<uint32_t>(d3) != hdr.diag3_count ||
            static_cast<uint32_t>(d3v1) != hdr.diag3v1_count ||
            static_cast<uint32_t>(d2v2) != hdr.diag2v2_count) {
            g_tbk4.unmap();
            return false;
        }
    }

    // Validate section bounds
    const uint64_t bytes_2v1 = static_cast<uint64_t>(TB_NUM_PAIR_GROUPS) * hdr.diag3_count * sizeof(uint16_t);
    const uint64_t bytes_3v1 = static_cast<uint64_t>(TB_NUM_TRIPLE_GROUPS) * hdr.diag3v1_count * sizeof(uint16_t);
    const uint64_t bytes_2v2 = static_cast<uint64_t>(TB_NUM_PAIR_GROUPS * TB_NUM_PAIR_GROUPS) * hdr.diag2v2_count * sizeof(uint16_t);

    if (hdr.off_2v1 + bytes_2v1 > hdr.total_bytes ||
        hdr.off_1v2 + bytes_2v1 > hdr.total_bytes ||
        hdr.off_3v1 + bytes_3v1 > hdr.total_bytes ||
        hdr.off_1v3 + bytes_3v1 > hdr.total_bytes ||
        hdr.off_2v2 + bytes_2v2 > hdr.total_bytes) {
        g_tbk4.unmap();
        return false;
    }

    g_tbk4.hdr   = hdr;
    g_tbk4.p_2v1 = reinterpret_cast<const uint16_t*>(g_tbk4.base + hdr.off_2v1);
    g_tbk4.p_1v2 = reinterpret_cast<const uint16_t*>(g_tbk4.base + hdr.off_1v2);
    g_tbk4.p_3v1 = reinterpret_cast<const uint16_t*>(g_tbk4.base + hdr.off_3v1);
    g_tbk4.p_1v3 = reinterpret_cast<const uint16_t*>(g_tbk4.base + hdr.off_1v3);
    g_tbk4.p_2v2 = reinterpret_cast<const uint16_t*>(g_tbk4.base + hdr.off_2v2);
    g_tbk4.loaded = true;
    return true;
}

bool tb_k4_probe_raw_u16(const State& st, uint16_t& out_q) {
    if (!g_tbk4.loaded) return false;

    const uint8_t me  = st.stm;
    const uint8_t opp = static_cast<uint8_t>(me ^ 1u);
    const int c_me  = popcount6(st.mask[me]);
    const int c_opp = popcount6(st.mask[opp]);
    if (c_me + c_opp > 4 || c_me <= 0 || c_opp <= 0) return false;
    if (c_me == 1 && c_opp == 1) return false; // handled by embedded 1v1 table

    const int bm = static_cast<int>(me) * PIECES_SIDE;
    const int bo = static_cast<int>(opp) * PIECES_SIDE;
    auto gsq = [&](int p) -> int {
        int s = st.pos[p];
        return (me == RED) ? s : rotate_sq_180(s);
    };

    if (c_me == 2 && c_opp == 1) {
        int a = -1, b = -1, op = -1;
        for (int i = 0; i < PIECES_SIDE; ++i) {
            if ((st.mask[me] >> i) & 1) { if (a < 0) a = i; else b = i; }
            if ((st.mask[opp] >> i) & 1) op = bo + i;
        }
        int r1 = gsq(bm + a), r2 = gsq(bm + b), bs = gsq(op);
        PairCanon pc = canonicalize_pair(a, b);
        if (pc.swapped) std::swap(r1, r2);
        int full = tb_spatial_2v1_index(r1, r2, bs);
        size_t off = static_cast<size_t>(pc.group) * g_tbk4.hdr.diag3_count +
                     static_cast<size_t>(g_tbk4.map_3[full]);
        out_q = g_tbk4.p_2v1[off];
        return true;
    }

    if (c_me == 1 && c_opp == 2) {
        int a = -1, b = -1, mp = -1;
        for (int i = 0; i < PIECES_SIDE; ++i) {
            if ((st.mask[me] >> i) & 1) mp = bm + i;
            if ((st.mask[opp] >> i) & 1) { if (a < 0) a = i; else b = i; }
        }
        int rs = gsq(mp), b1 = gsq(bo + a), b2 = gsq(bo + b);
        PairCanon pc = canonicalize_pair(a, b);
        if (pc.swapped) std::swap(b1, b2);
        int full = tb_spatial_1v2_index(rs, b1, b2);
        size_t off = static_cast<size_t>(pc.group) * g_tbk4.hdr.diag3_count +
                     static_cast<size_t>(g_tbk4.map_3[full]);
        out_q = g_tbk4.p_1v2[off];
        return true;
    }

    if (c_me == 3 && c_opp == 1) {
        int idx[3], cnt = 0, op = -1;
        for (int i = 0; i < PIECES_SIDE; ++i) {
            if ((st.mask[me] >> i) & 1) idx[cnt++] = i;
            if ((st.mask[opp] >> i) & 1) op = bo + i;
        }
        int r1 = gsq(bm + idx[0]), r2 = gsq(bm + idx[1]), r3 = gsq(bm + idx[2]);
        int bs = gsq(op);
        TripleCanon tc = canonicalize_triple(idx[0], idx[1], idx[2]);
        if (tc.reversed) std::swap(r1, r3);
        int full = tb_spatial_3v1_index(r1, r2, r3, bs);
        size_t off = static_cast<size_t>(tc.group) * g_tbk4.hdr.diag3v1_count +
                     static_cast<size_t>(g_tbk4.map_3v1[full]);
        out_q = g_tbk4.p_3v1[off];
        return true;
    }

    if (c_me == 1 && c_opp == 3) {
        int idx[3], cnt = 0, mp = -1;
        for (int i = 0; i < PIECES_SIDE; ++i) {
            if ((st.mask[me] >> i) & 1) mp = bm + i;
            if ((st.mask[opp] >> i) & 1) idx[cnt++] = i;
        }
        int rs = gsq(mp);
        int b1 = gsq(bo + idx[0]), b2 = gsq(bo + idx[1]), b3 = gsq(bo + idx[2]);
        TripleCanon tc = canonicalize_triple(idx[0], idx[1], idx[2]);
        if (tc.reversed) std::swap(b1, b3);
        int full = tb_spatial_1v3_index(rs, b1, b2, b3);
        size_t off = static_cast<size_t>(tc.group) * g_tbk4.hdr.diag3v1_count +
                     static_cast<size_t>(g_tbk4.map_3v1[full]);
        out_q = g_tbk4.p_1v3[off];
        return true;
    }

    if (c_me == 2 && c_opp == 2) {
        int ra = -1, rb = -1, ba = -1, bb = -1;
        for (int i = 0; i < PIECES_SIDE; ++i) {
            if ((st.mask[me] >> i) & 1)  { if (ra < 0) ra = i; else rb = i; }
            if ((st.mask[opp] >> i) & 1) { if (ba < 0) ba = i; else bb = i; }
        }
        int r1 = gsq(bm + ra), r2 = gsq(bm + rb);
        int b1 = gsq(bo + ba), b2 = gsq(bo + bb);
        PairCanon pr = canonicalize_pair(ra, rb);
        PairCanon pb = canonicalize_pair(ba, bb);
        if (pr.swapped) std::swap(r1, r2);
        if (pb.swapped) std::swap(b1, b2);
        int full = tb_spatial_2v2_index(r1, r2, b1, b2);
        size_t off = static_cast<size_t>(pr.group * TB_NUM_PAIR_GROUPS + pb.group) * g_tbk4.hdr.diag2v2_count +
                     static_cast<size_t>(g_tbk4.map_2v2[full]);
        out_q = g_tbk4.p_2v2[off];
        return true;
    }

    return false;
}

bool tb_k4_probe(const State& st, float& out_val) {
    uint16_t q = 0;
    if (!tb_k4_probe_raw_u16(st, q)) return false;
    out_val = dequantize_prob_u16(q);
    return true;
}

} // namespace ewn
