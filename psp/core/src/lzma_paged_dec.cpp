#include "lzma_paged_dec.hpp"
#include "rommpsp/storage.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

namespace rommpsp {

namespace {

// Hybrid RAM + SD-file dictionary:
//   - 4 MB hot ring buffer in RAM serves >=95% of LZMA back-references at full RAM speed.
//   - Sequential 64 KB staging flushes output to the open "w+b" output file.
//   - 2 MB LRU page cache (512 x 4 KB pages) serves rare back-references > 4 MB back from disk.
// Uses null-checked calloc() so OOM on 16 MB DSi RAM fails gracefully instead of calling std::abort()!
class PagedDict {
public:
    static constexpr size_t kHotSize = 4u * 1024u * 1024u; // 4 MB (power of 2)
    static constexpr size_t kHotMask = kHotSize - 1u;
    static constexpr size_t kFlushChunk = 65536u;          // 64 KB sequential writes
    static constexpr size_t kPageShift = 12u;              // 4 KB pages
    static constexpr size_t kPageSize = 1u << kPageShift;
    static constexpr size_t kCacheSlots = 512u;            // 512 * 4 KB = 2 MB

    bool init(const std::string& outPath, std::string& errorOut) {
        hot_ = static_cast<uint8_t*>(std::calloc(1, kHotSize));
        cacheData_ = static_cast<uint8_t*>(std::calloc(1, kCacheSlots * kPageSize));
        if (!hot_ || !cacheData_) {
            releaseBuffers();
            errorOut = "Not enough PSP RAM for paged 7z dictionary";
            return false;
        }
        out_ = std::fopen(outPath.c_str(), "w+b");
        if (!out_) {
            releaseBuffers();
            errorOut = "Cannot create output ROM: " + outPath;
            return false;
        }
        stage_.reserve(kFlushChunk);
        cachePageIdx_.assign(kCacheSlots, ~uint64_t{0});
        cacheTick_.assign(kCacheSlots, 0);
        totalPos_ = 0;
        flushedPos_ = 0;
        resetBase_ = 0;
        tick_ = 1;
        ioError_ = false;
        return true;
    }

    ~PagedDict() {
        abortAndClose();
        releaseBuffers();
    }

    void abortAndClose() {
        if (out_) {
            std::fclose(out_);
            out_ = nullptr;
        }
    }

    void resetDict() {
        resetBase_ = totalPos_;
    }

    uint64_t dictBytesAvailable() const {
        return totalPos_ - resetBase_;
    }

    uint64_t totalWritten() const { return totalPos_; }
    bool hasError() const { return ioError_; }

    inline bool putByte(uint8_t b) {
        hot_[totalPos_ & kHotMask] = b;
        ++totalPos_;
        stage_.push_back(b);
        if (stage_.size() >= kFlushChunk) {
            return flushStage();
        }
        return true;
    }

    inline bool getByteBack(uint32_t dist, uint8_t& outByte) {
        // dist is 0-based (0 = previous byte, 1 = 2 bytes ago, ...)
        uint64_t offset = static_cast<uint64_t>(dist) + 1u;
        if (offset > dictBytesAvailable()) {
            ioError_ = true;
            return false;
        }
        uint64_t absPos = totalPos_ - offset;
        if (offset <= kHotSize) {
            outByte = hot_[absPos & kHotMask];
            return true;
        }
        return readColdByte(absPos, outByte);
    }

    bool finish() {
        if (ioError_ || !flushStage()) {
            abortAndClose();
            return false;
        }
        bool ok = (std::fflush(out_) == 0);
        if (std::fclose(out_) != 0) ok = false;
        out_ = nullptr;
        return ok;
    }

private:
    void releaseBuffers() {
        if (hot_) { std::free(hot_); hot_ = nullptr; }
        if (cacheData_) { std::free(cacheData_); cacheData_ = nullptr; }
    }

    bool flushStage() {
        if (stage_.empty()) return true;
        if (std::fseek(out_, static_cast<long>(flushedPos_), SEEK_SET) != 0 ||
            std::fwrite(stage_.data(), 1, stage_.size(), out_) != stage_.size()) {
            ioError_ = true;
            return false;
        }
        flushedPos_ += stage_.size();
        stage_.clear();
        return true;
    }

    bool readColdByte(uint64_t absPos, uint8_t& outByte) {
        if (absPos >= flushedPos_) {
            if (!flushStage()) return false;
        }
        uint64_t pageIdx = absPos >> kPageShift;
        size_t pageOff = static_cast<size_t>(absPos & (kPageSize - 1u));

        size_t setBase = static_cast<size_t>(pageIdx & 127u) * 4u;
        size_t victim = setBase;
        uint32_t bestTick = ~uint32_t{0};
        for (size_t i = setBase; i < setBase + 4u; ++i) {
            if (cachePageIdx_[i] == pageIdx) {
                cacheTick_[i] = ++tick_;
                outByte = cacheData_[i * kPageSize + pageOff];
                return true;
            }
            if (cacheTick_[i] < bestTick) {
                bestTick = cacheTick_[i];
                victim = i;
            }
        }

        uint8_t* dst = cacheData_ + victim * kPageSize;
        uint64_t fileOff = pageIdx << kPageShift;
        if (std::fseek(out_, static_cast<long>(fileOff), SEEK_SET) != 0) {
            ioError_ = true;
            return false;
        }
        size_t expected = static_cast<size_t>(std::min<uint64_t>(kPageSize, flushedPos_ - fileOff));
        size_t n = std::fread(dst, 1, expected, out_);
        if (n < expected || std::ferror(out_)) {
            ioError_ = true;
            return false;
        }
        if (n < kPageSize) std::memset(dst + n, 0, kPageSize - n);
        cachePageIdx_[victim] = pageIdx;
        cacheTick_[victim] = ++tick_;
        outByte = dst[pageOff];
        return true;
    }

    FILE* out_ = nullptr;
    uint8_t* hot_ = nullptr;
    std::vector<uint8_t> stage_;
    uint8_t* cacheData_ = nullptr;
    std::vector<uint64_t> cachePageIdx_;
    std::vector<uint32_t> cacheTick_;
    uint64_t totalPos_ = 0;
    uint64_t flushedPos_ = 0;
    uint64_t resetBase_ = 0;
    uint32_t tick_ = 1;
    bool ioError_ = false;
};

// Buffered input stream reading up to packSize bytes from FILE*
class BoundedReader {
public:
    BoundedReader(FILE* f, uint64_t limit) : f_(f), rem_(limit), buf_(16384) {}

    inline bool readByte(uint8_t& out) {
        if (pos_ >= len_) {
            if (!refill()) return false;
        }
        out = buf_[pos_++];
        return true;
    }

    inline uint8_t readByteOrZero() {
        uint8_t b = 0;
        readByte(b);
        return b;
    }

private:
    bool refill() {
        if (rem_ == 0) return false;
        size_t want = static_cast<size_t>(std::min<uint64_t>(rem_, buf_.size()));
        len_ = std::fread(buf_.data(), 1, want, f_);
        pos_ = 0;
        rem_ -= len_;
        return len_ > 0;
    }

    FILE* f_;
    uint64_t rem_;
    std::vector<uint8_t> buf_;
    size_t pos_ = 0;
    size_t len_ = 0;
};

// Standard LZMA Range Decoder (ISO/Igor Pavlov specification)
struct RangeDec {
    uint32_t range = 0xFFFFFFFFu;
    uint32_t code = 0;
    const uint8_t* ptr = nullptr;
    const uint8_t* end = nullptr;
    BoundedReader* reader = nullptr;
    bool eofErr = false;

    inline uint8_t nextByte() {
        if (ptr) {
            if (ptr < end) return *ptr++;
            eofErr = true;
            return 0;
        }
        uint8_t b = 0;
        if (!reader->readByte(b)) eofErr = true;
        return b;
    }

    bool initFromBuffer(const uint8_t* data, size_t len) {
        ptr = data;
        end = data + len;
        reader = nullptr;
        eofErr = false;
        return initCode();
    }

    bool initFromReader(BoundedReader* r) {
        ptr = nullptr;
        end = nullptr;
        reader = r;
        eofErr = false;
        return initCode();
    }

    bool initCode() {
        if (nextByte() != 0) return false;
        range = 0xFFFFFFFFu;
        code = 0;
        for (int i = 0; i < 4; ++i) code = (code << 8) | nextByte();
        return !eofErr;
    }

    inline void normalize() {
        if (range < (1u << 24)) {
            range <<= 8;
            code = (code << 8) | nextByte();
        }
    }

    inline uint32_t decodeBit(uint16_t& prob) {
        normalize();
        uint32_t bound = (range >> 11) * prob;
        if (code < bound) {
            range = bound;
            prob = static_cast<uint16_t>(prob + ((2048u - prob) >> 5));
            return 0;
        } else {
            range -= bound;
            code -= bound;
            prob = static_cast<uint16_t>(prob - (prob >> 5));
            return 1;
        }
    }

    inline uint32_t decodeDirectBits(int numBits) {
        uint32_t res = 0;
        for (int i = 0; i < numBits; ++i) {
            normalize();
            range >>= 1;
            code -= range;
            uint32_t t = 0u - (code >> 31);
            code += range & t;
            res = (res << 1) + (t + 1u);
        }
        return res;
    }

    inline uint32_t decodeBitTree(uint16_t* probs, int numBits) {
        uint32_t m = 1;
        for (int i = 0; i < numBits; ++i) m = (m << 1) + decodeBit(probs[m]);
        return m - (1u << numBits);
    }

    inline uint32_t decodeBitTreeRev(uint16_t* probs, int numBits) {
        uint32_t m = 1, sym = 0;
        for (int i = 0; i < numBits; ++i) {
            uint32_t bit = decodeBit(probs[m]);
            m = (m << 1) + bit;
            sym |= (bit << i);
        }
        return sym;
    }
};

struct LenDecoder {
    uint16_t choice = 1024;
    uint16_t choice2 = 1024;
    uint16_t low[16][8];
    uint16_t mid[16][8];
    uint16_t high[256];

    void reset() {
        choice = 1024;
        choice2 = 1024;
        for (int p = 0; p < 16; ++p) {
            for (int i = 0; i < 8; ++i) { low[p][i] = 1024; mid[p][i] = 1024; }
        }
        for (int i = 0; i < 256; ++i) high[i] = 1024;
    }

    uint32_t decode(RangeDec& rc, uint32_t posState) {
        if (rc.decodeBit(choice) == 0) {
            return rc.decodeBitTree(low[posState], 3);
        }
        if (rc.decodeBit(choice2) == 0) {
            return 8u + rc.decodeBitTree(mid[posState], 3);
        }
        return 16u + rc.decodeBitTree(high, 8);
    }
};

class LzmaPagedCore {
public:
    unsigned lc = 3, lp = 0, pb = 2;
    uint32_t state = 0;
    uint32_t rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0;

    uint16_t isMatch[12][16];
    uint16_t isRep[12];
    uint16_t isRepG0[12];
    uint16_t isRepG1[12];
    uint16_t isRepG2[12];
    uint16_t isRep0Long[12][16];
    uint16_t posSlot[4][64];
    uint16_t posSpecial[115];
    uint16_t alignProbs[16];
    LenDecoder matchLen;
    LenDecoder repLen;
    uint16_t* litProbs = nullptr;
    size_t litProbsCount = 0;

    ~LzmaPagedCore() {
        if (litProbs) std::free(litProbs);
    }

    bool setProps(uint8_t propByte, unsigned maxLcPlusLp = 4) {
        if (propByte >= 9 * 5 * 5) return false;
        lc = propByte % 9;
        unsigned rem = propByte / 9;
        lp = rem % 5;
        pb = rem / 5;
        if (lc + lp > maxLcPlusLp) return false; // LZMA2 spec max lc+lp = 4 (~24 KB)
        size_t need = static_cast<size_t>(0x300) << (lc + lp);
        if (need != litProbsCount) {
            uint16_t* p = static_cast<uint16_t*>(std::malloc(need * sizeof(uint16_t)));
            if (!p) return false;
            if (litProbs) std::free(litProbs);
            litProbs = p;
            litProbsCount = need;
        }
        return true;
    }

    void resetState() {
        state = 0;
        rep0 = rep1 = rep2 = rep3 = 0;
        for (int s = 0; s < 12; ++s) {
            isRep[s] = isRepG0[s] = isRepG1[s] = isRepG2[s] = 1024;
            for (int p = 0; p < 16; ++p) {
                isMatch[s][p] = 1024;
                isRep0Long[s][p] = 1024;
            }
        }
        for (int i = 0; i < 4; ++i) for (int j = 0; j < 64; ++j) posSlot[i][j] = 1024;
        for (int i = 0; i < 115; ++i) posSpecial[i] = 1024;
        for (int i = 0; i < 16; ++i) alignProbs[i] = 1024;
        matchLen.reset();
        repLen.reset();
        for (size_t i = 0; i < litProbsCount; ++i) litProbs[i] = 1024;
    }

    bool decodeChunk(
        RangeDec& rc,
        PagedDict& dict,
        uint64_t targetEmit,
        const PagedLzmaProgressFn& progress,
        std::string& errorOut
    ) {
        const uint32_t pbMask = (1u << pb) - 1u;
        const uint32_t lpMask = (1u << lp) - 1u;
        uint64_t emitted = 0;
        uint64_t nextProg = 65536;

        while (emitted < targetEmit) {
            if (rc.eofErr) {
                errorOut = "Truncated LZMA stream";
                return false;
            }
            uint32_t posState = static_cast<uint32_t>(dict.dictBytesAvailable()) & pbMask;
            if (rc.decodeBit(isMatch[state][posState]) == 0) {
                // Literal
                uint8_t prevByte = 0;
                if (dict.dictBytesAvailable() > 0 && !dict.getByteBack(0, prevByte)) {
                    errorOut = "Dictionary read error";
                    return false;
                }
                size_t litIdx = ((static_cast<size_t>(dict.dictBytesAvailable() & lpMask) << lc) +
                                 (prevByte >> (8u - lc))) * 0x300u;
                uint16_t* probs = litProbs + litIdx;
                uint32_t sym = 1;
                if (state >= 7) {
                    uint8_t matchByte = 0;
                    if (!dict.getByteBack(rep0, matchByte)) {
                        errorOut = "Corrupted LZMA back-reference";
                        return false;
                    }
                    do {
                        uint32_t matchBit = (matchByte >> 7) & 1u;
                        matchByte <<= 1;
                        uint32_t bit = rc.decodeBit(probs[((1u + matchBit) << 8) + sym]);
                        sym = (sym << 1) | bit;
                        if (matchBit != bit) break;
                    } while (sym < 0x100u);
                }
                while (sym < 0x100u) {
                    sym = (sym << 1) | rc.decodeBit(probs[sym]);
                }
                if (!dict.putByte(static_cast<uint8_t>(sym - 0x100u))) {
                    errorOut = "SD write error during 7z extraction";
                    return false;
                }
                ++emitted;
                if (state < 4) state = 0;
                else if (state < 10) state -= 3;
                else state -= 6;
            } else {
                uint32_t len = 0;
                if (rc.decodeBit(isRep[state]) == 1) {
                    if (rc.decodeBit(isRepG0[state]) == 0) {
                        if (rc.decodeBit(isRep0Long[state][posState]) == 0) {
                            state = (state < 7) ? 9u : 11u;
                            uint8_t b = 0;
                            if (!dict.getByteBack(rep0, b) || !dict.putByte(b)) {
                                errorOut = "Corrupted LZMA short-rep / SD error";
                                return false;
                            }
                            ++emitted;
                            continue;
                        }
                    } else {
                        uint32_t dist = 0;
                        if (rc.decodeBit(isRepG1[state]) == 0) {
                            dist = rep1;
                        } else {
                            if (rc.decodeBit(isRepG2[state]) == 0) {
                                dist = rep2;
                            } else {
                                dist = rep3;
                                rep3 = rep2;
                            }
                            rep2 = rep1;
                        }
                        rep1 = rep0;
                        rep0 = dist;
                    }
                    len = repLen.decode(rc, posState) + 2u;
                    state = (state < 7) ? 8u : 11u;
                } else {
                    rep3 = rep2;
                    rep2 = rep1;
                    rep1 = rep0;
                    len = matchLen.decode(rc, posState) + 2u;
                    state = (state < 7) ? 7u : 10u;

                    uint32_t lenToPos = (len - 2u < 4u) ? (len - 2u) : 3u;
                    uint32_t slot = rc.decodeBitTree(posSlot[lenToPos], 6);
                    if (slot < 4u) {
                        rep0 = slot;
                    } else {
                        int numDirect = static_cast<int>((slot >> 1) - 1u);
                        rep0 = (2u | (slot & 1u)) << numDirect;
                        if (slot < 14u) {
                            rep0 += rc.decodeBitTreeRev(posSpecial + rep0 - slot, numDirect);
                        } else {
                            rep0 += rc.decodeDirectBits(numDirect - 4) << 4;
                            rep0 += rc.decodeBitTreeRev(alignProbs, 4);
                        }
                    }
                    if (rep0 == 0xFFFFFFFFu) {
                        // End-of-stream marker
                        return !rc.eofErr;
                    }
                }

                // Emit match bytes
                if (emitted + len > targetEmit) {
                    len = static_cast<uint32_t>(targetEmit - emitted);
                }
                for (uint32_t i = 0; i < len; ++i) {
                    uint8_t b = 0;
                    if (!dict.getByteBack(rep0, b) || !dict.putByte(b)) {
                        errorOut = "Corrupted LZMA match / SD write error";
                        return false;
                    }
                }
                emitted += len;
            }

            if (progress && dict.totalWritten() >= nextProg) {
                nextProg = dict.totalWritten() + 131072;
                if (!progress(static_cast<int64_t>(dict.totalWritten()))) {
                    errorOut = "Cancelled";
                    return false;
                }
            }
        }
        if (rc.eofErr) {
            errorOut = "Truncated LZMA stream";
            return false;
        }
        return true;
    }
};

} // namespace

bool decodeLzma2PagedToFile(
    FILE* inFile,
    uint64_t packSize,
    uint64_t uncompSize,
    const std::string& outPath,
    const PagedLzmaProgressFn& progress,
    std::string& errorOut
) {
    PagedDict dict;
    if (!dict.init(outPath, errorOut)) return false;

    auto fail = [&](const std::string& msg) -> bool {
        if (!msg.empty()) errorOut = msg;
        dict.abortAndClose(); // Must close FILE* BEFORE f_unlink on FatFs!
        StorageManager::removeFile(outPath);
        return false;
    };

    BoundedReader reader(inFile, packSize);
    // Heap-allocate LzmaPagedCore (~3.6 KB) to keep DSi ARM9's 9.6 KB DTCM stack safe!
    std::unique_ptr<LzmaPagedCore> core(new (std::nothrow) LzmaPagedCore());
    if (!core) return fail("Out of RAM for LZMA2 decoder state");
    std::vector<uint8_t> chunkBuf;

    bool haveProps = false;
    while (dict.totalWritten() < uncompSize) {
        uint8_t ctrl = 0;
        if (!reader.readByte(ctrl)) return fail("Unexpected EOF in LZMA2 stream");
        if (ctrl == 0x00) break;

        if ((ctrl & 0x80u) == 0) {
            if (ctrl == 0x01) dict.resetDict();
            else if (ctrl != 0x02) return fail("Invalid LZMA2 uncompressed control byte");
            uint8_t hi = 0, lo = 0;
            if (!reader.readByte(hi) || !reader.readByte(lo)) return fail("Truncated LZMA2 uncompressed header");
            uint32_t uLen = ((static_cast<uint32_t>(hi) << 8) | lo) + 1u;
            for (uint32_t i = 0; i < uLen && dict.totalWritten() < uncompSize; ++i) {
                uint8_t b = 0;
                if (!reader.readByte(b) || !dict.putByte(b)) return fail("Failed copying LZMA2 uncompressed chunk");
            }
            if (progress && !progress(static_cast<int64_t>(dict.totalWritten()))) return fail("Cancelled");
        } else {
            uint8_t uHi = 0, uLo = 0, pHi = 0, pLo = 0;
            if (!reader.readByte(uHi) || !reader.readByte(uLo) ||
                !reader.readByte(pHi) || !reader.readByte(pLo)) {
                return fail("Truncated LZMA2 compressed chunk header");
            }
            uint32_t uLen = ((static_cast<uint32_t>(ctrl & 0x1Fu) << 16) |
                             (static_cast<uint32_t>(uHi) << 8) | uLo) + 1u;
            uint32_t pLen = ((static_cast<uint32_t>(pHi) << 8) | pLo) + 1u;

            unsigned mode = (ctrl >> 5) & 3u;
            if (mode >= 2u) {
                uint8_t propByte = 0;
                if (!reader.readByte(propByte) || !core->setProps(propByte, 4)) {
                    return fail("Invalid LZMA2 property byte");
                }
                haveProps = true;
            }
            if (!haveProps) return fail("Missing LZMA2 properties");
            if (mode == 3u) dict.resetDict();
            if (mode >= 1u) core->resetState();

            chunkBuf.resize(pLen);
            for (uint32_t i = 0; i < pLen; ++i) {
                if (!reader.readByte(chunkBuf[i])) return fail("Truncated LZMA2 compressed chunk data");
            }

            RangeDec rc;
            if (!rc.initFromBuffer(chunkBuf.data(), chunkBuf.size())) return fail("Invalid LZMA2 range coder header");
            uint64_t want = std::min<uint64_t>(uLen, uncompSize - dict.totalWritten());
            if (!core->decodeChunk(rc, dict, want, progress, errorOut)) return fail("");
        }
    }

    if (!dict.finish() || dict.totalWritten() < uncompSize) {
        StorageManager::removeFile(outPath);
        if (errorOut.empty()) errorOut = "Incomplete LZMA2 decompression";
        return false;
    }
    return true;
}

bool decodeLzma1PagedToFile(
    FILE* inFile,
    uint64_t packSize,
    uint64_t uncompSize,
    const uint8_t props5[5],
    const std::string& outPath,
    const PagedLzmaProgressFn& progress,
    std::string& errorOut
) {
    PagedDict dict;
    if (!dict.init(outPath, errorOut)) return false;

    auto fail = [&](const std::string& msg) -> bool {
        if (!msg.empty()) errorOut = msg;
        dict.abortAndClose();
        StorageManager::removeFile(outPath);
        return false;
    };

    BoundedReader reader(inFile, packSize);
    std::unique_ptr<LzmaPagedCore> core(new (std::nothrow) LzmaPagedCore());
    if (!core) return fail("Out of RAM for LZMA1 decoder state");
    if (!core->setProps(props5[0], 6)) return fail("Unsupported LZMA1 property byte");
    core->resetState();

    RangeDec rc;
    if (!rc.initFromReader(&reader)) return fail("Invalid LZMA1 range coder header");
    if (!core->decodeChunk(rc, dict, uncompSize, progress, errorOut)) return fail("");
    if (!dict.finish() || dict.totalWritten() < uncompSize) {
        StorageManager::removeFile(outPath);
        if (errorOut.empty()) errorOut = "Incomplete LZMA1 decompression";
        return false;
    }
    return true;
}

} // namespace rommpsp
