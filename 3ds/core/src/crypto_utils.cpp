#include "romm3ds/crypto_utils.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

namespace romm3ds {

namespace {

inline uint32_t rotl32(uint32_t x, unsigned n) {
    return (x << n) | (x >> (32 - n));
}

inline uint32_t rotr32(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32 - n));
}

inline uint32_t readLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline uint32_t readBe32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

inline void writeLe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

inline void writeBe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}

} // namespace

// ---------------------------------------------------------------------------
// MD5 (RFC 1321)
// ---------------------------------------------------------------------------

Md5Hasher::Md5Hasher() {
    state_[0] = 0x67452301U;
    state_[1] = 0xEFCDAB89U;
    state_[2] = 0x98BADCFEU;
    state_[3] = 0x10325476U;
    bitCount_ = 0;
    std::memset(buffer_, 0, sizeof(buffer_));
}

void Md5Hasher::transform(const uint8_t block[64]) {
    static const uint32_t kTable[64] = {
        0xd76aa478U, 0xe8c7b756U, 0x242070dbU, 0xc1bdceeeU,
        0xf57c0fafU, 0x4787c62aU, 0xa8304613U, 0xfd469501U,
        0x698098d8U, 0x8b44f7afU, 0xffff5bb1U, 0x895cd7beU,
        0x6b901122U, 0xfd987193U, 0xa679438eU, 0x49b40821U,
        0xf61e2562U, 0xc040b340U, 0x265e5a51U, 0xe9b6c7aaU,
        0xd62f105dU, 0x02441453U, 0xd8a1e681U, 0xe7d3fbc8U,
        0x21e1cde6U, 0xc33707d6U, 0xf4d50d87U, 0x455a14edU,
        0xa9e3e905U, 0xfcefa3f8U, 0x676f02d9U, 0x8d2a4c8aU,
        0xfffa3942U, 0x8771f681U, 0x6d9d6122U, 0xfde5380cU,
        0xa4beea44U, 0x4bdecfa9U, 0xf6bb4b60U, 0xbebfbc70U,
        0x289b7ec6U, 0xeaa127faU, 0xd4ef3085U, 0x04881d05U,
        0xd9d4d039U, 0xe6db99e5U, 0x1fa27cf8U, 0xc4ac5665U,
        0xf4292244U, 0x432aff97U, 0xab9423a7U, 0xfc93a039U,
        0x655b59c3U, 0x8f0ccc92U, 0xffeff47dU, 0x85845dd1U,
        0x6fa87e4fU, 0xfe2ce6e0U, 0xa3014314U, 0x4e0811a1U,
        0xf7537e82U, 0xbd3af235U, 0x2ad7d2bbU, 0xeb86d391U
    };
    static const uint8_t sTable[64] = {
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
        5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20,
        4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
        6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21
    };

    uint32_t m[16];
    for (int i = 0; i < 16; ++i) {
        m[i] = readLe32(block + i * 4);
    }

    uint32_t a = state_[0];
    uint32_t b = state_[1];
    uint32_t c = state_[2];
    uint32_t d = state_[3];

    for (unsigned i = 0; i < 64; ++i) {
        uint32_t f = 0;
        unsigned g = 0;
        if (i < 16) {
            f = (b & c) | ((~b) & d);
            g = i;
        } else if (i < 32) {
            f = (d & b) | ((~d) & c);
            g = (5 * i + 1) & 15;
        } else if (i < 48) {
            f = b ^ c ^ d;
            g = (3 * i + 5) & 15;
        } else {
            f = c ^ (b | (~d));
            g = (7 * i) & 15;
        }
        uint32_t tmp = d;
        d = c;
        c = b;
        b = b + rotl32(a + f + kTable[i] + m[g], sTable[i]);
        a = tmp;
    }

    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
}

void Md5Hasher::update(const uint8_t* data, size_t len) {
    size_t idx = static_cast<size_t>((bitCount_ >> 3) & 63ULL);
    bitCount_ += static_cast<uint64_t>(len) << 3;
    size_t i = 0;
    if (idx > 0) {
        size_t need = 64 - idx;
        if (len < need) {
            std::memcpy(buffer_ + idx, data, len);
            return;
        }
        std::memcpy(buffer_ + idx, data, need);
        transform(buffer_);
        i = need;
    }
    while (i + 64 <= len) {
        transform(data + i);
        i += 64;
    }
    if (i < len) {
        std::memcpy(buffer_, data + i, len - i);
    }
}

void Md5Hasher::update(const std::string& str) {
    update(reinterpret_cast<const uint8_t*>(str.data()), str.size());
}

std::array<uint8_t, 16> Md5Hasher::finalize() {
    uint8_t bits[8];
    writeLe32(bits, static_cast<uint32_t>(bitCount_ & 0xFFFFFFFFULL));
    writeLe32(bits + 4, static_cast<uint32_t>(bitCount_ >> 32));

    size_t idx = static_cast<size_t>((bitCount_ >> 3) & 63ULL);
    size_t padLen = (idx < 56) ? (56 - idx) : (120 - idx);
    uint8_t pad[128] = {0};
    pad[0] = 0x80;
    update(pad, padLen);
    update(bits, 8);

    std::array<uint8_t, 16> digest{};
    for (int i = 0; i < 4; ++i) {
        writeLe32(digest.data() + i * 4, state_[i]);
    }
    return digest;
}

std::string Md5Hasher::finalizeHex() {
    auto d = finalize();
    return bytesToHex(d.data(), d.size());
}

std::string Md5Hasher::hashHex(const uint8_t* data, size_t len) {
    Md5Hasher h;
    h.update(data, len);
    return h.finalizeHex();
}

std::string Md5Hasher::hashHex(const std::string& str) {
    return hashHex(reinterpret_cast<const uint8_t*>(str.data()), str.size());
}

std::string Md5Hasher::hashFileHex(const std::string& filePath) {
    std::ifstream in(filePath, std::ios::binary);
    if (!in) return "";
    Md5Hasher h;
    std::vector<uint8_t> buf(16384);
    while (in.good()) {
        in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        std::streamsize n = in.gcount();
        if (n > 0) h.update(buf.data(), static_cast<size_t>(n));
    }
    return h.finalizeHex();
}

// ---------------------------------------------------------------------------
// SHA-256 (FIPS 180-4)
// ---------------------------------------------------------------------------

Sha256Hasher::Sha256Hasher() {
    state_[0] = 0x6a09e667U;
    state_[1] = 0xbb67ae85U;
    state_[2] = 0x3c6ef372U;
    state_[3] = 0xa54ff53aU;
    state_[4] = 0x510e527fU;
    state_[5] = 0x9b05688cU;
    state_[6] = 0x1f83d9abU;
    state_[7] = 0x5be0cd19U;
    bitCount_ = 0;
    std::memset(buffer_, 0, sizeof(buffer_));
}

void Sha256Hasher::transform(const uint8_t block[64]) {
    static const uint32_t k[64] = {
        0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
        0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
        0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
        0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
        0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
        0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
        0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
        0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
        0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
        0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
        0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
        0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
        0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
        0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
        0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
        0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
    };

    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = readBe32(block + i * 4);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = state_[0];
    uint32_t b = state_[1];
    uint32_t c = state_[2];
    uint32_t d = state_[3];
    uint32_t e = state_[4];
    uint32_t f = state_[5];
    uint32_t g = state_[6];
    uint32_t h = state_[7];

    for (int i = 0; i < 64; ++i) {
        uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + s1 + ch + k[i] + w[i];
        uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
}

void Sha256Hasher::update(const uint8_t* data, size_t len) {
    size_t idx = static_cast<size_t>((bitCount_ >> 3) & 63ULL);
    bitCount_ += static_cast<uint64_t>(len) << 3;
    size_t i = 0;
    if (idx > 0) {
        size_t need = 64 - idx;
        if (len < need) {
            std::memcpy(buffer_ + idx, data, len);
            return;
        }
        std::memcpy(buffer_ + idx, data, need);
        transform(buffer_);
        i = need;
    }
    while (i + 64 <= len) {
        transform(data + i);
        i += 64;
    }
    if (i < len) {
        std::memcpy(buffer_, data + i, len - i);
    }
}

std::array<uint8_t, 32> Sha256Hasher::finalize() {
    uint8_t bits[8];
    writeBe32(bits, static_cast<uint32_t>(bitCount_ >> 32));
    writeBe32(bits + 4, static_cast<uint32_t>(bitCount_ & 0xFFFFFFFFULL));

    size_t idx = static_cast<size_t>((bitCount_ >> 3) & 63ULL);
    size_t padLen = (idx < 56) ? (56 - idx) : (120 - idx);
    uint8_t pad[128] = {0};
    pad[0] = 0x80;
    update(pad, padLen);
    update(bits, 8);

    std::array<uint8_t, 32> digest{};
    for (int i = 0; i < 8; ++i) {
        writeBe32(digest.data() + i * 4, state_[i]);
    }
    return digest;
}

std::string Sha256Hasher::finalizeHex() {
    auto d = finalize();
    return bytesToHex(d.data(), d.size());
}

std::array<uint8_t, 32> Sha256Hasher::hash(const uint8_t* data, size_t len) {
    Sha256Hasher h;
    h.update(data, len);
    return h.finalize();
}

std::string Sha256Hasher::hashHex(const uint8_t* data, size_t len) {
    auto d = hash(data, len);
    return bytesToHex(d.data(), d.size());
}

// ---------------------------------------------------------------------------
// Base64 & Hex Helpers
// ---------------------------------------------------------------------------

std::string base64Encode(const uint8_t* data, size_t len) {
    static const char kAlpha[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < len) v |= static_cast<uint32_t>(data[i + 1]) << 8;
        if (i + 2 < len) v |= static_cast<uint32_t>(data[i + 2]);
        out.push_back(kAlpha[(v >> 18) & 0x3F]);
        out.push_back(kAlpha[(v >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? kAlpha[(v >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < len) ? kAlpha[v & 0x3F] : '=');
    }
    return out;
}

std::string base64Encode(const std::string& input) {
    return base64Encode(reinterpret_cast<const uint8_t*>(input.data()), input.size());
}

std::string bytesToHex(const uint8_t* data, size_t len) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0xF]);
        out.push_back(kHex[data[i] & 0xF]);
    }
    return out;
}

bool hexToUint64(const std::string& hex, uint64_t& out) {
    std::string s = hex;
    if (s.rfind("0x", 0) == 0 || s.rfind("0X", 0) == 0) {
        s = s.substr(2);
    }
    if (s.empty() || s.size() > 16) return false;
    uint64_t val = 0;
    for (char c : s) {
        val <<= 4;
        if (c >= '0' && c <= '9') val |= static_cast<uint64_t>(c - '0');
        else if (c >= 'a' && c <= 'f') val |= static_cast<uint64_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') val |= static_cast<uint64_t>(c - 'A' + 10);
        else return false;
    }
    out = val;
    return true;
}

std::string uint64ToHex16(uint64_t value) {
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llX", static_cast<unsigned long long>(value));
    return std::string(buf);
}

} // namespace romm3ds
