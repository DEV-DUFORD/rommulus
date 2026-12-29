#include "rommdsi/qr_code.hpp"
#include <algorithm>
#include <cstring>

namespace rommdsi {

namespace {

// Standard ISO/IEC 18004 QR Code (ECC Level L, Byte mode, Versions 1..10)
struct QrVersionSpec {
    int version;
    int totalCodewords;
    int ecPerBlock;
    int numBlocksG1;
    int dataPerBlockG1;
    int numBlocksG2;
    int dataPerBlockG2;
    int alignPos[3]; // up to 3 alignment coordinates (0 = unused)
};

// Accurate ECC Level L specs for Versions 1..10 (up to 271 bytes)
static const QrVersionSpec kVersions[10] = {
    { 1,  26,  7, 1, 19, 0,  0, {0,  0,  0}},
    { 2,  44, 10, 1, 34, 0,  0, {6, 18,  0}},
    { 3,  70, 15, 1, 55, 0,  0, {6, 22,  0}},
    { 4, 100, 20, 1, 80, 0,  0, {6, 26,  0}},
    { 5, 134, 26, 1,108, 0,  0, {6, 30,  0}},
    { 6, 172, 18, 2, 68, 0,  0, {6, 34,  0}},
    { 7, 196, 20, 2, 78, 0,  0, {6, 22, 38}},
    { 8, 242, 24, 2, 97, 0,  0, {6, 24, 42}},
    { 9, 292, 30, 2,116, 0,  0, {6, 26, 46}},
    {10, 346, 18, 2, 68, 2, 69, {6, 28, 50}},
};

uint8_t gfMul(uint8_t x, uint8_t y) {
    uint8_t z = 0;
    for (int i = 7; i >= 0; --i) {
        z = static_cast<uint8_t>((z << 1) ^ ((z >> 7) * 0x11D));
        z ^= static_cast<uint8_t>(((y >> i) & 1) * x);
    }
    return z;
}

std::vector<uint8_t> rsDivisor(int degree) {
    std::vector<uint8_t> res(degree, 0);
    res[degree - 1] = 1;
    uint8_t root = 1;
    for (int i = 0; i < degree; ++i) {
        for (int j = 0; j < degree; ++j) {
            res[j] = gfMul(res[j], root);
            if (j + 1 < degree) res[j] ^= res[j + 1];
        }
        root = gfMul(root, 0x02);
    }
    return res;
}

std::vector<uint8_t> rsRemainder(const uint8_t* data, size_t len, const std::vector<uint8_t>& div) {
    std::vector<uint8_t> rem(div.size(), 0);
    for (size_t i = 0; i < len; ++i) {
        uint8_t factor = data[i] ^ rem[0];
        std::memmove(rem.data(), rem.data() + 1, div.size() - 1);
        rem.back() = 0;
        for (size_t j = 0; j < div.size(); ++j) {
            rem[j] ^= gfMul(div[j], factor);
        }
    }
    return rem;
}

void appendBits(std::vector<uint8_t>& bits, uint32_t val, int count) {
    for (int i = count - 1; i >= 0; --i) {
        bits.push_back(static_cast<uint8_t>((val >> i) & 1));
    }
}

void setFuncModule(QrMatrix& m, std::vector<uint8_t>& isFunc, int x, int y, bool dark) {
    if (x < 0 || y < 0 || x >= m.size || y >= m.size) return;
    size_t idx = static_cast<size_t>(y * m.size + x);
    m.modules[idx] = dark ? 1 : 0;
    isFunc[idx] = 1;
}

void drawFinder(QrMatrix& m, std::vector<uint8_t>& isFunc, int cx, int cy) {
    for (int dy = -4; dy <= 4; ++dy) {
        for (int dx = -4; dx <= 4; ++dx) {
            int dist = std::max(std::abs(dx), std::abs(dy));
            int x = cx + dx;
            int y = cy + dy;
            if (x >= 0 && y >= 0 && x < m.size && y < m.size) {
                setFuncModule(m, isFunc, x, y, dist != 2 && dist != 4);
            }
        }
    }
}

void drawAlignment(QrMatrix& m, std::vector<uint8_t>& isFunc, int cx, int cy) {
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            setFuncModule(m, isFunc, cx + dx, cy + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
        }
    }
}

void drawFormatBits(QrMatrix& m, std::vector<uint8_t>& isFunc, int mask) {
    // ECC Level L = 0b01 -> format data = (1 << 3) | mask
    int data = (1 << 3) | mask;
    int rem = data;
    for (int i = 0; i < 10; ++i) {
        rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    }
    int bits = ((data << 10) | rem) ^ 0x5412;

    for (int i = 0; i <= 5; ++i) setFuncModule(m, isFunc, 8, i, ((bits >> i) & 1) != 0);
    setFuncModule(m, isFunc, 8, 7, ((bits >> 6) & 1) != 0);
    setFuncModule(m, isFunc, 8, 8, ((bits >> 7) & 1) != 0);
    setFuncModule(m, isFunc, 7, 8, ((bits >> 8) & 1) != 0);
    for (int i = 9; i < 15; ++i) setFuncModule(m, isFunc, 14 - i, 8, ((bits >> i) & 1) != 0);

    for (int i = 0; i < 8; ++i) setFuncModule(m, isFunc, m.size - 1 - i, 8, ((bits >> i) & 1) != 0);
    for (int i = 8; i < 15; ++i) setFuncModule(m, isFunc, 8, m.size - 15 + i, ((bits >> i) & 1) != 0);
    setFuncModule(m, isFunc, 8, m.size - 8, true); // Dark module
}

void drawVersionBits(QrMatrix& m, std::vector<uint8_t>& isFunc, int version) {
    if (version < 7) return;
    int rem = version;
    for (int i = 0; i < 12; ++i) {
        rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
    }
    int bits = (version << 12) | rem;
    for (int i = 0; i < 18; ++i) {
        bool dark = ((bits >> i) & 1) != 0;
        int a = m.size - 11 + (i % 3);
        int b = i / 3;
        setFuncModule(m, isFunc, a, b, dark);
        setFuncModule(m, isFunc, b, a, dark);
    }
}

} // namespace

static bool encodeQrCodeInternal(const std::string& text, QrMatrix& outMatrix) {
    // Select smallest version that fits Byte mode payload
    const QrVersionSpec* spec = nullptr;
    for (const auto& v : kVersions) {
        int dataCapacityBytes = v.numBlocksG1 * v.dataPerBlockG1 + v.numBlocksG2 * v.dataPerBlockG2;
        int countBits = (v.version <= 9) ? 8 : 16;
        int neededBits = 4 + countBits + static_cast<int>(text.size()) * 8;
        if (neededBits <= dataCapacityBytes * 8) {
            spec = &v;
            break;
        }
    }
    if (!spec) return false;

    const int dataCapacityBytes = spec->numBlocksG1 * spec->dataPerBlockG1 + spec->numBlocksG2 * spec->dataPerBlockG2;
    const int countBits = (spec->version <= 9) ? 8 : 16;

    std::vector<uint8_t> bits;
    bits.reserve(static_cast<size_t>(dataCapacityBytes * 8));
    appendBits(bits, 0x4, 4); // Byte mode indicator
    appendBits(bits, static_cast<uint32_t>(text.size()), countBits);
    for (unsigned char c : text) {
        appendBits(bits, c, 8);
    }
    // Terminator (up to 4 zero bits)
    int term = std::min(4, dataCapacityBytes * 8 - static_cast<int>(bits.size()));
    appendBits(bits, 0, term);
    while (bits.size() % 8 != 0) bits.push_back(0);

    std::vector<uint8_t> dataCodewords;
    dataCodewords.reserve(static_cast<size_t>(dataCapacityBytes));
    for (size_t i = 0; i < bits.size(); i += 8) {
        uint8_t byte = 0;
        for (int b = 0; b < 8; ++b) byte = static_cast<uint8_t>((byte << 1) | bits[i + b]);
        dataCodewords.push_back(byte);
    }
    uint8_t padByte = 0xEC;
    while (static_cast<int>(dataCodewords.size()) < dataCapacityBytes) {
        dataCodewords.push_back(padByte);
        padByte = (padByte == 0xEC) ? 0x11 : 0xEC;
    }

    // Split into RS blocks and interleave
    auto div = rsDivisor(spec->ecPerBlock);
    std::vector<std::vector<uint8_t>> dataBlocks;
    std::vector<std::vector<uint8_t>> ecBlocks;
    size_t offset = 0;
    for (int i = 0; i < spec->numBlocksG1; ++i) {
        std::vector<uint8_t> blk(dataCodewords.begin() + offset, dataCodewords.begin() + offset + spec->dataPerBlockG1);
        ecBlocks.push_back(rsRemainder(blk.data(), blk.size(), div));
        dataBlocks.push_back(std::move(blk));
        offset += static_cast<size_t>(spec->dataPerBlockG1);
    }
    for (int i = 0; i < spec->numBlocksG2; ++i) {
        std::vector<uint8_t> blk(dataCodewords.begin() + offset, dataCodewords.begin() + offset + spec->dataPerBlockG2);
        ecBlocks.push_back(rsRemainder(blk.data(), blk.size(), div));
        dataBlocks.push_back(std::move(blk));
        offset += static_cast<size_t>(spec->dataPerBlockG2);
    }

    std::vector<uint8_t> interleaved;
    interleaved.reserve(static_cast<size_t>(spec->totalCodewords));
    int maxDataLen = std::max(spec->dataPerBlockG1, spec->dataPerBlockG2);
    for (int i = 0; i < maxDataLen; ++i) {
        for (const auto& blk : dataBlocks) {
            if (i < static_cast<int>(blk.size())) interleaved.push_back(blk[i]);
        }
    }
    for (int i = 0; i < spec->ecPerBlock; ++i) {
        for (const auto& ec : ecBlocks) {
            interleaved.push_back(ec[i]);
        }
    }

    // Build QR module grid
    const int sz = 17 + spec->version * 4;
    outMatrix.size = sz;
    outMatrix.modules.assign(static_cast<size_t>(sz * sz), 0);
    std::vector<uint8_t> isFunc(static_cast<size_t>(sz * sz), 0);

    // Timing patterns
    for (int i = 0; i < sz; ++i) {
        setFuncModule(outMatrix, isFunc, 6, i, (i % 2) == 0);
        setFuncModule(outMatrix, isFunc, i, 6, (i % 2) == 0);
    }

    // Finder patterns
    drawFinder(outMatrix, isFunc, 3, 3);
    drawFinder(outMatrix, isFunc, sz - 4, 3);
    drawFinder(outMatrix, isFunc, 3, sz - 4);

    // Alignment patterns
    std::vector<int> aligns;
    for (int p : spec->alignPos) if (p > 0) aligns.push_back(p);
    for (size_t i = 0; i < aligns.size(); ++i) {
        for (size_t j = 0; j < aligns.size(); ++j) {
            if ((i == 0 && j == 0) || (i == 0 && j + 1 == aligns.size()) || (i + 1 == aligns.size() && j == 0)) {
                continue;
            }
            drawAlignment(outMatrix, isFunc, aligns[i], aligns[j]);
        }
    }

    // Reserve format + version info
    drawFormatBits(outMatrix, isFunc, 0);
    drawVersionBits(outMatrix, isFunc, spec->version);

    // Place data bits in upward/downward zigzag
    size_t bitIdx = 0;
    const size_t totalBits = interleaved.size() * 8;
    for (int right = sz - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int vert = 0; vert < sz; ++vert) {
            for (int j = 0; j < 2; ++j) {
                int x = right - j;
                bool upward = (((right + 1) & 2) == 0);
                int y = upward ? (sz - 1 - vert) : vert;
                size_t idx = static_cast<size_t>(y * sz + x);
                if (!isFunc[idx]) {
                    bool dark = false;
                    if (bitIdx < totalBits) {
                        dark = ((interleaved[bitIdx >> 3] >> (7 - (bitIdx & 7))) & 1) != 0;
                    }
                    // Apply Mask Pattern 0: (x + y) % 2 == 0
                    if (((x + y) % 2) == 0) dark = !dark;
                    outMatrix.modules[idx] = dark ? 1 : 0;
                    ++bitIdx;
                }
            }
        }
    }

    drawFormatBits(outMatrix, isFunc, 0);
    return true;
}

QrMatrix generateQrCode(const std::string& text) {
    QrMatrix m;
    encodeQrCodeInternal(text, m);
    return m;
}

} // namespace rommdsi
