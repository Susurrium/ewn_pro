#include "core/opening_book.h"
#include "core/board.h"
#include "core/tb_common.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#ifdef _WIN32
#include <filesystem>
#endif
#include <vector>

namespace ewn {

namespace {

struct OpeningBookHeader {
    char     magic[4];
    uint32_t version;
    uint32_t search_depth;
    uint32_t count;
    uint32_t reserved0;
    uint32_t reserved1;
};

static_assert(sizeof(OpeningBookHeader) == 24, "OpeningBookHeader must be 24 bytes");

struct OpeningBookData {
    bool                  loaded = false;
    int                   depth  = 0;
    std::vector<uint64_t> keys;
    std::vector<uint16_t> vals;
};

OpeningBookData g_book;

} // namespace

bool opening_book_load(const std::string& path) {
    opening_book_unload();
#ifdef _WIN32
    std::ifstream ifs(std::filesystem::u8path(path), std::ios::binary);
#else
    std::ifstream ifs(path, std::ios::binary);
#endif
    if (!ifs) return false;

    OpeningBookHeader hdr{};
    ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
    if (!ifs) return false;
    if (std::memcmp(hdr.magic, "EWNB", 4) != 0 || hdr.version != 1u ||
        hdr.count == 0u || hdr.count > 5000000u || hdr.search_depth == 0u || hdr.search_depth > 32u) {
        return false;
    }

    std::vector<uint64_t> keys(hdr.count);
    std::vector<uint16_t> vals(hdr.count);
    ifs.read(reinterpret_cast<char*>(keys.data()),
             static_cast<std::streamsize>(keys.size() * sizeof(uint64_t)));
    ifs.read(reinterpret_cast<char*>(vals.data()),
             static_cast<std::streamsize>(vals.size() * sizeof(uint16_t)));
    if (!ifs) return false;

    // Verify strictly ascending order so std::lower_bound is always valid
    for (uint32_t i = 1; i < hdr.count; ++i) {
        if (keys[i] <= keys[i - 1]) return false;
    }

    g_book.keys   = std::move(keys);
    g_book.vals   = std::move(vals);
    g_book.depth  = static_cast<int>(hdr.search_depth);
    g_book.loaded = true;
    return true;
}

void opening_book_unload() {
    g_book.loaded = false;
    g_book.depth  = 0;
    g_book.keys.clear();
    g_book.vals.clear();
}

bool opening_book_is_loaded() {
    return g_book.loaded;
}

int opening_book_depth() {
    return g_book.depth;
}

uint32_t opening_book_size() {
    return g_book.loaded ? static_cast<uint32_t>(g_book.keys.size()) : 0u;
}

bool opening_book_probe(const State& st, float& out_val) {
    if (!g_book.loaded) return false;
    uint64_t key = compute_canon8_hash(st);
    auto it = std::lower_bound(g_book.keys.begin(), g_book.keys.end(), key);
    if (it == g_book.keys.end() || *it != key) return false;
    size_t idx = static_cast<size_t>(it - g_book.keys.begin());
    out_val = dequantize_prob_u16(g_book.vals[idx]);
    return true;
}

bool opening_book_save(const std::string& path, int search_depth,
                       const uint64_t* sorted_keys, const uint16_t* vals_q,
                       uint32_t count) {
    if (!sorted_keys || !vals_q || count == 0u || search_depth <= 0) return false;
    for (uint32_t i = 1; i < count; ++i) {
        if (sorted_keys[i] <= sorted_keys[i - 1]) return false;
    }

    OpeningBookHeader hdr{};
    std::memcpy(hdr.magic, "EWNB", 4);
    hdr.version      = 1u;
    hdr.search_depth = static_cast<uint32_t>(search_depth);
    hdr.count        = count;
    hdr.reserved0    = 0u;
    hdr.reserved1    = 0u;

    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) return false;
    ofs.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    ofs.write(reinterpret_cast<const char*>(sorted_keys),
              static_cast<std::streamsize>(static_cast<size_t>(count) * sizeof(uint64_t)));
    ofs.write(reinterpret_cast<const char*>(vals_q),
              static_cast<std::streamsize>(static_cast<size_t>(count) * sizeof(uint16_t)));
    return static_cast<bool>(ofs);
}

} // namespace ewn
