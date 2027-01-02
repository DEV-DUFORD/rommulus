#include "rommpsp/psx_popstation.hpp"
#include "rommpsp/crypto_utils.hpp"
#include "rommpsp/romm_types.hpp"
#include "rommpsp/storage.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

#ifdef __PSP__
#include <pspiofilemgr.h>
#endif

#ifdef ROMMPSP_HAS_ZLIB
#include <zlib.h>
#endif

#ifdef ROMMPSP_HAS_LIBCHDR
#ifndef INLINE
#define INLINE inline
#endif
extern "C" {
#include <libchdr/cdrom.h>
#include <libchdr/chd.h>
}
#endif

namespace rommpsp {

namespace {

constexpr uint32_t kRawSectorSize = 2352u;
constexpr uint32_t kUserSectorSize = 2048u;
constexpr uint32_t kPopsBlockSectors = 16u;
constexpr uint32_t kPopsBlockBytes = kRawSectorSize * kPopsBlockSectors; // 0x9300 (37,632 bytes)
constexpr uint32_t kPsisoDataOffset = 0x100000u;

inline uint8_t toBcd(uint32_t v) {
    return static_cast<uint8_t>(((v / 10u) % 10u) * 16u + (v % 10u));
}

inline void lbaToMsfBcd(uint32_t lbaWithPregap, uint8_t& outM, uint8_t& outS, uint8_t& outF) {
    uint32_t f = lbaWithPregap % 75u;
    uint32_t s = (lbaWithPregap / 75u) % 60u;
    uint32_t m = lbaWithPregap / (75u * 60u);
    outM = toBcd(m);
    outS = toBcd(s);
    outF = toBcd(f);
}

inline void wrLe16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

inline void wrLe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

inline void putLe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline uint32_t rdLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string extLower(const std::string& p) {
    size_t dot = p.rfind('.');
    return (dot == std::string::npos) ? std::string{} : toLowerAscii(p.substr(dot));
}

// Wrap a 2048-byte user data sector into a valid 2352-byte Mode 2/Form 1 raw sector
void wrapUserDataToRawMode2Form1(uint32_t lba, const uint8_t* user2048, uint8_t* outRaw2352) {
    static const uint8_t kSync[12] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    std::memset(outRaw2352, 0, kRawSectorSize);
    std::memcpy(outRaw2352, kSync, 12);
    uint8_t m = 0, s = 0, f = 0;
    lbaToMsfBcd(lba + 150u, m, s, f);
    outRaw2352[12] = m;
    outRaw2352[13] = s;
    outRaw2352[14] = f;
    outRaw2352[15] = 0x02; // Mode 2
    // Form 1 subheader (2 copies of 4 bytes: file=0, channel=0, submode=0x08 (DATA), coding=0)
    outRaw2352[16] = 0x00; outRaw2352[17] = 0x00; outRaw2352[18] = 0x08; outRaw2352[19] = 0x00;
    outRaw2352[20] = 0x00; outRaw2352[21] = 0x00; outRaw2352[22] = 0x08; outRaw2352[23] = 0x00;
    std::memcpy(outRaw2352 + 24, user2048, kUserSectorSize);
}

// Build a sorted Sony PARAM.SFO for a PS1 Classic (CATEGORY = "ME")
std::vector<uint8_t> buildPopsParamSfo(const std::string& discId, const std::string& title) {
    struct Entry {
        std::string key;
        uint16_t fmt; // 0x0204 = UTF-8 NUL-terminated, 0x0404 = uint32
        uint32_t maxLen;
        std::vector<uint8_t> val;
    };

    auto makeStr = [](const std::string& k, const std::string& v, uint32_t maxLen) {
        Entry e;
        e.key = k;
        e.fmt = 0x0204;
        e.maxLen = maxLen;
        std::string clipped = v.substr(0, maxLen > 0 ? maxLen - 1 : 0);
        e.val.assign(clipped.begin(), clipped.end());
        e.val.push_back(0);
        return e;
    };
    auto makeU32 = [](const std::string& k, uint32_t v) {
        Entry e;
        e.key = k;
        e.fmt = 0x0404;
        e.maxLen = 4;
        e.val.resize(4);
        putLe32(e.val.data(), v);
        return e;
    };

    // Keys MUST be sorted lexicographically for Sony SFO parser (exact 9-key single-disc POPS layout!)
    std::vector<Entry> entries = {
        makeU32("BOOTABLE", 1),
        makeStr("CATEGORY", "ME", 4),
        makeStr("DISC_ID", discId, 16),
        makeStr("DISC_VERSION", "1.00", 8),
        makeStr("LICENSE", "Copyright(C) Sony Computer Entertainment America Inc.", 512),
        makeU32("PARENTAL_LEVEL", 3),
        makeStr("PSP_SYSTEM_VER", "3.01", 8),
        makeU32("REGION", 32768),
        makeStr("TITLE", title.empty() ? discId : title, 128),
    };

    std::vector<uint8_t> keyTable;
    std::vector<uint16_t> keyOffsets;
    for (const auto& e : entries) {
        keyOffsets.push_back(static_cast<uint16_t>(keyTable.size()));
        keyTable.insert(keyTable.end(), e.key.begin(), e.key.end());
        keyTable.push_back(0);
    }
    while ((keyTable.size() & 3u) != 0u) keyTable.push_back(0);

    std::vector<uint8_t> dataTable;
    std::vector<uint32_t> dataOffsets;
    for (const auto& e : entries) {
        dataOffsets.push_back(static_cast<uint32_t>(dataTable.size()));
        dataTable.insert(dataTable.end(), e.val.begin(), e.val.end());
        if (e.val.size() < e.maxLen) {
            dataTable.insert(dataTable.end(), e.maxLen - e.val.size(), 0);
        }
    }

    uint32_t headerSize = 20u;
    uint32_t indexSize = static_cast<uint32_t>(entries.size()) * 16u;
    uint32_t keyTableOff = headerSize + indexSize;
    uint32_t dataTableOff = keyTableOff + static_cast<uint32_t>(keyTable.size());

    std::vector<uint8_t> sfo;
    sfo.reserve(dataTableOff + dataTable.size());
    sfo.push_back(0x00); sfo.push_back('P'); sfo.push_back('S'); sfo.push_back('F');
    wrLe32(sfo, 0x00000101u);
    wrLe32(sfo, keyTableOff);
    wrLe32(sfo, dataTableOff);
    wrLe32(sfo, static_cast<uint32_t>(entries.size()));

    for (size_t i = 0; i < entries.size(); ++i) {
        wrLe16(sfo, keyOffsets[i]);
        wrLe16(sfo, entries[i].fmt);
        wrLe32(sfo, static_cast<uint32_t>(entries[i].val.size()));
        wrLe32(sfo, entries[i].maxLen);
        wrLe32(sfo, dataOffsets[i]);
    }
    sfo.insert(sfo.end(), keyTable.begin(), keyTable.end());
    sfo.insert(sfo.end(), dataTable.begin(), dataTable.end());
    return sfo;
}

struct DiscTrack {
    int number = 1;
    bool isAudio = false;
    bool isUserDataOnly = false; // true if 2048-byte sectors needing raw Mode2 wrapping
    uint32_t logicalStart = 0;   // Contiguous disc sector LBA
    uint32_t chdStart = 0;       // CHD padded frame index
    uint32_t frames = 0;
};

// Abstract random-access PS1 disc reader yielding 2352-byte raw sectors
class PsxDiscReader {
public:
    virtual ~PsxDiscReader() = default;
    virtual uint32_t totalSectors() const = 0;
    virtual const std::vector<DiscTrack>& tracks() const = 0;
    virtual bool readRawSector(uint32_t lba, uint8_t outRaw2352[kRawSectorSize]) = 0;
};

class RawFileDiscReader : public PsxDiscReader {
public:
    bool open(const std::string& path, std::string& errOut) {
        file_ = std::fopen(path.c_str(), "rb");
        if (!file_) {
            errOut = "Cannot open PS1 image: " + path;
            return false;
        }
        std::fseek(file_, 0, SEEK_END);
        long sz = std::ftell(file_);
        std::fseek(file_, 0, SEEK_SET);
        if (sz <= 0) {
            errOut = "PS1 image is empty";
            return false;
        }
        uint64_t fileSize = static_cast<uint64_t>(sz);

        // Detect 2352-byte raw (.bin/.img) vs 2048-byte user ISO (.iso)
        uint8_t probe[16] = {};
        if (std::fread(probe, 1, sizeof(probe), file_) == sizeof(probe)) {
            static const uint8_t kSync[12] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
            if (std::memcmp(probe, kSync, 12) == 0) {
                is2048_ = false;
            } else if ((fileSize % kRawSectorSize) == 0 && extLower(path) != ".iso") {
                is2048_ = false;
            } else if ((fileSize % kUserSectorSize) == 0) {
                is2048_ = true;
            } else {
                is2048_ = false;
            }
        }
        uint32_t secSize = is2048_ ? kUserSectorSize : kRawSectorSize;
        totalSectors_ = static_cast<uint32_t>(fileSize / secSize);
        if (totalSectors_ < 32u) {
            errOut = "PS1 disc image too small";
            return false;
        }

        DiscTrack trk;
        trk.number = 1;
        trk.isAudio = false;
        trk.isUserDataOnly = is2048_;
        trk.logicalStart = 0;
        trk.chdStart = 0;
        trk.frames = totalSectors_;
        tracks_.push_back(trk);
        return true;
    }

    ~RawFileDiscReader() override {
        if (file_) std::fclose(file_);
    }

    uint32_t totalSectors() const override { return totalSectors_; }
    const std::vector<DiscTrack>& tracks() const override { return tracks_; }

    bool readRawSector(uint32_t lba, uint8_t outRaw2352[kRawSectorSize]) override {
        if (!file_ || lba >= totalSectors_) {
            std::memset(outRaw2352, 0, kRawSectorSize);
            return false;
        }
        if (is2048_) {
            uint8_t user[kUserSectorSize] = {};
            if (std::fseek(file_, static_cast<long>(static_cast<uint64_t>(lba) * kUserSectorSize), SEEK_SET) != 0) {
                return false;
            }
            if (std::fread(user, 1, kUserSectorSize, file_) != kUserSectorSize) return false;
            wrapUserDataToRawMode2Form1(lba, user, outRaw2352);
            return true;
        }
        if (std::fseek(file_, static_cast<long>(static_cast<uint64_t>(lba) * kRawSectorSize), SEEK_SET) != 0) {
            return false;
        }
        return std::fread(outRaw2352, 1, kRawSectorSize, file_) == kRawSectorSize;
    }

private:
    FILE* file_ = nullptr;
    bool is2048_ = false;
    uint32_t totalSectors_ = 0;
    std::vector<DiscTrack> tracks_;
};

#ifdef ROMMPSP_HAS_LIBCHDR
class ChdDiscReader : public PsxDiscReader {
public:
    bool open(const std::string& path, std::string& errOut) {
        chd_error err = chd_open(path.c_str(), CHD_OPEN_READ, nullptr, &chd_);
        if (err != CHDERR_NONE || !chd_) {
            errOut = std::string("chd_open failed: ") + chd_error_string(err);
            return false;
        }
        const chd_header* hdr = chd_get_header(chd_);
        if (!hdr || hdr->hunkbytes == 0 || hdr->unitbytes < kRawSectorSize) {
            errOut = "Unsupported CHD format (expected CD-ROM CHD)";
            return false;
        }
        hunkBytes_ = hdr->hunkbytes;
        unitBytes_ = hdr->unitbytes; // Typically 2448 (2352 raw + 96 subchannel)
        framesPerHunk_ = hunkBytes_ / unitBytes_;
        if (framesPerHunk_ == 0) {
            errOut = "Invalid CHD hunk geometry";
            return false;
        }
        hunkBuf_.resize(hunkBytes_);

        // Parse track metadata (v2 first, then v1 fallback)
        uint32_t logicalCursor = 0;
        uint32_t chdCursor = 0;
        for (uint32_t idx = 0; idx < CD_MAX_TRACKS; ++idx) {
            char meta[256] = {};
            uint32_t metaLen = 0;
            int trackNum = 0, frames = 0, pregap = 0, postgap = 0;
            char typeStr[64] = {}, subStr[64] = {}, pgType[64] = {}, pgSub[64] = {};

            chd_error merr = chd_get_metadata(chd_, CDROM_TRACK_METADATA2_TAG, idx,
                                              meta, sizeof(meta) - 1, &metaLen, nullptr, nullptr);
            bool parsed = false;
            if (merr == CHDERR_NONE) {
                parsed = (std::sscanf(meta, CDROM_TRACK_METADATA2_FORMAT,
                                      &trackNum, typeStr, subStr, &frames, &pregap, pgType, pgSub, &postgap) >= 4);
            } else {
                merr = chd_get_metadata(chd_, CDROM_TRACK_METADATA_TAG, idx,
                                        meta, sizeof(meta) - 1, &metaLen, nullptr, nullptr);
                if (merr == CHDERR_NONE) {
                    parsed = (std::sscanf(meta, CDROM_TRACK_METADATA_FORMAT,
                                          &trackNum, typeStr, subStr, &frames) == 4);
                }
            }
            if (!parsed || frames <= 0) break;

            DiscTrack trk;
            trk.number = trackNum;
            trk.isAudio = (std::strcmp(typeStr, "AUDIO") == 0);
            trk.isUserDataOnly = (std::strcmp(typeStr, "MODE1") == 0 ||
                                  std::strcmp(typeStr, "MODE2_FORM1") == 0 ||
                                  std::strcmp(typeStr, "MODE2") == 0);
            trk.logicalStart = logicalCursor;
            trk.chdStart = chdCursor;
            trk.frames = static_cast<uint32_t>(frames);
            tracks_.push_back(trk);

            logicalCursor += trk.frames;
            // MAME CHD pads every track to CD_TRACK_PADDING (4) frames in hunk space
            uint32_t padded = (trk.frames + CD_TRACK_PADDING - 1u) & ~(static_cast<uint32_t>(CD_TRACK_PADDING) - 1u);
            chdCursor += padded;
        }

        if (tracks_.empty()) {
            // Fallback single data track covering all units
            uint32_t totalUnits = static_cast<uint32_t>(hdr->logicalbytes / unitBytes_);
            DiscTrack trk;
            trk.number = 1;
            trk.isAudio = false;
            trk.isUserDataOnly = false;
            trk.logicalStart = 0;
            trk.chdStart = 0;
            trk.frames = totalUnits;
            tracks_.push_back(trk);
            logicalCursor = totalUnits;
        }
        totalSectors_ = logicalCursor;
        return totalSectors_ >= 32u;
    }

    ~ChdDiscReader() override {
        if (chd_) chd_close(chd_);
    }

    uint32_t totalSectors() const override { return totalSectors_; }
    const std::vector<DiscTrack>& tracks() const override { return tracks_; }

    bool readRawSector(uint32_t lba, uint8_t outRaw2352[kRawSectorSize]) override {
        if (!chd_ || lba >= totalSectors_) {
            std::memset(outRaw2352, 0, kRawSectorSize);
            return false;
        }
        // Locate owning track (most calls hit sequentially -> trackHint_ makes lookup O(1))
        const DiscTrack* trk = nullptr;
        if (trackHint_ < tracks_.size()) {
            const auto& t = tracks_[trackHint_];
            if (lba >= t.logicalStart && lba < t.logicalStart + t.frames) trk = &t;
        }
        if (!trk) {
            for (size_t i = 0; i < tracks_.size(); ++i) {
                const auto& t = tracks_[i];
                if (lba >= t.logicalStart && lba < t.logicalStart + t.frames) {
                    trackHint_ = i;
                    trk = &t;
                    break;
                }
            }
        }
        if (!trk) return false;

        uint32_t chdFrame = trk->chdStart + (lba - trk->logicalStart);
        uint32_t hunkNum = chdFrame / framesPerHunk_;
        uint32_t frameInHunk = chdFrame % framesPerHunk_;

        if (hunkNum != cachedHunk_) {
            chd_error err = chd_read(chd_, hunkNum, hunkBuf_.data());
            if (err != CHDERR_NONE) return false;
            cachedHunk_ = hunkNum;
        }

        const uint8_t* src = hunkBuf_.data() + static_cast<size_t>(frameInHunk) * unitBytes_;
        if (trk->isUserDataOnly) {
            wrapUserDataToRawMode2Form1(lba, src, outRaw2352);
        } else if (trk->isAudio) {
            // MAME CHD stores CDDA 16-bit PCM samples big-endian; Sony POPS expects little-endian PCM!
            for (uint32_t i = 0; i < kRawSectorSize; i += 2) {
                outRaw2352[i] = src[i + 1];
                outRaw2352[i + 1] = src[i];
            }
        } else {
            std::memcpy(outRaw2352, src, kRawSectorSize);
        }
        return true;
    }

private:
    chd_file* chd_ = nullptr;
    uint32_t hunkBytes_ = 0;
    uint32_t unitBytes_ = 0;
    uint32_t framesPerHunk_ = 0;
    uint32_t totalSectors_ = 0;
    uint32_t cachedHunk_ = 0xFFFFFFFFu;
    size_t trackHint_ = 0;
    std::vector<uint8_t> hunkBuf_;
    std::vector<DiscTrack> tracks_;
};
#endif

// Extract user 2048-byte payload from a raw 2352-byte Mode1/Mode2 sector
const uint8_t* rawSectorUserData(const uint8_t raw2352[kRawSectorSize]) {
    // Byte 15 is CD-ROM mode: Mode 1 = user data at +16, Mode 2 Form 1 = user data at +24
    return (raw2352[15] == 0x01) ? (raw2352 + 16) : (raw2352 + 24);
}

// Read SYSTEM.CNF from PS1 ISO9660 root directory to detect exact Disc ID
std::string detectPsxDiscIdFromReader(PsxDiscReader& reader) {
    uint8_t raw[kRawSectorSize];
    if (!reader.readRawSector(16u, raw)) return {};
    const uint8_t* pvd = rawSectorUserData(raw);
    if (pvd[0] != 0x01 || std::memcmp(pvd + 1, "CD001", 5) != 0) return {};

    uint32_t rootLba = rdLe32(pvd + 156 + 2);
    uint32_t rootLen = rdLe32(pvd + 156 + 10);
    if (rootLba == 0 || rootLen == 0 || rootLen > 65536u) return {};

    uint32_t dirSectors = (rootLen + kUserSectorSize - 1u) / kUserSectorSize;
    uint32_t cnfLba = 0;
    uint32_t cnfLen = 0;

    for (uint32_t s = 0; s < dirSectors && cnfLba == 0; ++s) {
        if (!reader.readRawSector(rootLba + s, raw)) break;
        const uint8_t* sec = rawSectorUserData(raw);
        size_t pos = 0;
        while (pos < kUserSectorSize) {
            uint8_t recLen = sec[pos];
            if (recLen == 0) break;
            if (pos + recLen > kUserSectorSize || recLen < 34) break;
            uint8_t nameLen = sec[pos + 32];
            if (pos + 33u + nameLen <= kUserSectorSize && nameLen > 0) {
                std::string name(reinterpret_cast<const char*>(sec + pos + 33), nameLen);
                size_t semi = name.find(';');
                if (semi != std::string::npos) name.resize(semi);
                if (toLowerAscii(name) == "system.cnf") {
                    cnfLba = rdLe32(sec + pos + 2);
                    cnfLen = rdLe32(sec + pos + 10);
                    break;
                }
            }
            pos += recLen;
        }
    }

    if (cnfLba == 0 || cnfLen == 0) return {};
    if (!reader.readRawSector(cnfLba, raw)) return {};
    const uint8_t* cnfSec = rawSectorUserData(raw);
    size_t textLen = std::min<size_t>(cnfLen, kUserSectorSize);
    std::string cnfText(reinterpret_cast<const char*>(cnfSec), textLen);
    return parsePsxDiscIdFromSystemCnf(cnfText);
}

// Build Sony POPS CD-ROM TOC block (up to 1020 bytes)
std::vector<uint8_t> buildPopsToc(const std::vector<DiscTrack>& tracks, uint32_t totalSectors) {
    std::vector<uint8_t> toc;
    auto pushEntry = [&](uint8_t ctrlAdr, uint8_t point, uint8_t pmin, uint8_t psec, uint8_t pframe) {
        uint8_t e[10] = {ctrlAdr, 0x00, point, 0x00, 0x00, 0x00, 0x00, pmin, psec, pframe};
        toc.insert(toc.end(), e, e + 10);
    };

    uint8_t firstTrack = tracks.empty() ? 1u : static_cast<uint8_t>(tracks.front().number);
    uint8_t lastTrack = tracks.empty() ? 1u : static_cast<uint8_t>(tracks.back().number);

    // Point 0xA0: first track number, disc type 0x20 (CD-XA / PS1)
    pushEntry(0x41, 0xA0, toBcd(firstTrack), 0x20, 0x00);
    // Point 0xA1: last track number
    pushEntry(0x41, 0xA1, toBcd(lastTrack), 0x00, 0x00);
    // Point 0xA2: lead-out MSF (totalSectors + 2 seconds pregap = 150 frames)
    uint8_t lm = 0, ls = 0, lf = 0;
    lbaToMsfBcd(totalSectors + 150u, lm, ls, lf);
    pushEntry(0x41, 0xA2, lm, ls, lf);

    for (const auto& t : tracks) {
        if (toc.size() + 10u > 1020u) break;
        uint8_t ctrlAdr = t.isAudio ? 0x01u : 0x41u;
        uint8_t tm = 0, ts = 0, tf = 0;
        lbaToMsfBcd(t.logicalStart + 150u, tm, ts, tf);
        pushEntry(ctrlAdr, toBcd(static_cast<uint32_t>(t.number)), tm, ts, tf);
    }
    return toc;
}

std::string makeFallbackDiscId(const std::string& title) {
    std::string h = Md5Hasher::hashHex(reinterpret_cast<const uint8_t*>(title.data()), title.size());
    uint32_t num = 0;
    for (int i = 0; i < 6 && i < static_cast<int>(h.size()); ++i) {
        char c = h[static_cast<size_t>(i)];
        uint32_t v = (c >= '0' && c <= '9') ? (c - '0') : (10u + (c - 'a'));
        num = (num * 16u + v) % 90000u;
    }
    char buf[16];
    std::snprintf(buf, sizeof(buf), "SLUS%05u", static_cast<unsigned>(10000u + num));
    return buf;
}

} // namespace

std::string parsePsxDiscIdFromSystemCnf(const std::string& systemCnfText) {
    static const char* kPrefixes[] = {
        "SCUS", "SLUS", "SLES", "SCES", "SCED", "SLPS", "SLPM", "SCPS", "SLED", "SIPS", "PAPX", "PBPX"
    };
    std::string upper = systemCnfText;
    for (char& c : upper) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }

    for (const char* pfx : kPrefixes) {
        size_t pos = upper.find(pfx);
        while (pos != std::string::npos) {
            std::string digits;
            for (size_t i = pos + 4; i < upper.size() && digits.size() < 5; ++i) {
                char ch = upper[i];
                if (ch >= '0' && ch <= '9') digits.push_back(ch);
                else if (ch == '_' || ch == '-' || ch == '.') continue;
                else break;
            }
            if (digits.size() == 5) {
                return std::string(pfx) + digits;
            }
            pos = upper.find(pfx, pos + 4);
        }
    }
    return {};
}

PsxConvertResult convertPsxDiscToPopsEboot(
    const std::string& inputDiscPath,
    const std::string& outputEbootPath,
    const std::string& gameTitle,
    const std::string& dataPspPath,
    const PopsArtwork& artwork,
    const PsxConvertProgressFn& onProgress
) {
    PsxConvertResult res;

    std::vector<uint8_t> dataPsp;
    if (!StorageManager::readFileBytes(dataPspPath, dataPsp) || dataPsp.empty()) {
        res.errorMessage = "Missing POPS DATA.PSP launcher: " + dataPspPath;
        return res;
    }

    std::string ext = extLower(inputDiscPath);
    std::unique_ptr<PsxDiscReader> reader;
    std::string openErr;
    if (ext == ".chd") {
#ifdef ROMMPSP_HAS_LIBCHDR
        auto chdReader = std::make_unique<ChdDiscReader>();
        if (!chdReader->open(inputDiscPath, openErr)) {
            res.errorMessage = openErr;
            return res;
        }
        reader = std::move(chdReader);
#else
        res.errorMessage = "CHD support not compiled in";
        return res;
#endif
    } else if (ext == ".bin" || ext == ".img" || ext == ".iso") {
        auto rawReader = std::make_unique<RawFileDiscReader>();
        if (!rawReader->open(inputDiscPath, openErr)) {
            res.errorMessage = openErr;
            return res;
        }
        reader = std::move(rawReader);
    } else {
        res.errorMessage = "Unsupported PS1 image format: " + ext;
        return res;
    }

    uint32_t totalSectors = reader->totalSectors();
    uint32_t numBlocks = (totalSectors + kPopsBlockSectors - 1u) / kPopsBlockSectors;
    if (numBlocks == 0 || numBlocks > 32256u) {
        res.errorMessage = "PS1 disc exceeds single-disc POPS capacity";
        return res;
    }
    uint32_t isoPaddedSize = numBlocks * kPopsBlockBytes;
    uint32_t endOffset = kPsisoDataOffset + isoPaddedSize;

    std::string discId = detectPsxDiscIdFromReader(*reader);
    if (discId.size() != 9) {
        discId = makeFallbackDiscId(gameTitle.empty() ? inputDiscPath : gameTitle);
    }
    res.discId = discId;
    res.totalSectors = totalSectors;

    std::string title = gameTitle.empty() ? discId : gameTitle;
    if (title.size() > 127) title.resize(127);

    std::vector<uint8_t> sfo = buildPopsParamSfo(discId, title);

    size_t slash = outputEbootPath.rfind('/');
    const std::string outputParentDir = (slash != std::string::npos) ? outputEbootPath.substr(0, slash) : std::string();
    if (!outputParentDir.empty()) {
        StorageManager::mkdirRecursive(outputParentDir);
    }
    auto cleanupEmptyParent = [&]() {
        if (!outputParentDir.empty() && !StorageManager::fileExists(outputEbootPath)) {
            StorageManager::removeEmptyDirectory(outputParentDir);
        }
    };
    std::string tmpPath = outputEbootPath + ".tmp";
    FILE* out = std::fopen(tmpPath.c_str(), "wb");
    if (!out) {
        cleanupEmptyParent();
        res.errorMessage = "Failed creating output EBOOT.PBP";
        return res;
    }

    auto writeAll = [&](const void* ptr, size_t len) -> bool {
        return len == 0 || std::fwrite(ptr, 1, len, out) == len;
    };
    auto writeZeros = [&](size_t count) -> bool {
        static const uint8_t kZero[4096] = {};
        while (count > 0) {
            size_t chunk = std::min<size_t>(count, sizeof(kZero));
            if (!writeAll(kZero, chunk)) return false;
            count -= chunk;
        }
        return true;
    };

    // Stream the PNGs directly into the PBP and backfill offsets once their sizes are known.
    uint8_t pbpHdr[40] = {};
    bool ok = writeZeros(sizeof(pbpHdr)) && writeAll(sfo.data(), sfo.size());
    uint32_t offPic1 = 0, offDataPsp = 0;
    if (ok && !writePopsArtwork(out, artwork, offPic1, offDataPsp)) {
        res.errorMessage = "Failed writing PS1 artwork";
        ok = false;
    }
    uint32_t afterDataPsp = offDataPsp + static_cast<uint32_t>(dataPsp.size());
    uint32_t offDataPsar = (afterDataPsp + 0xFFFFu) & ~0xFFFFu;
    pbpHdr[0] = 0x00; pbpHdr[1] = 'P'; pbpHdr[2] = 'B'; pbpHdr[3] = 'P';
    putLe32(pbpHdr + 4, 0x00010000u);
    putLe32(pbpHdr + 8, sizeof(pbpHdr));
    putLe32(pbpHdr + 12, sizeof(pbpHdr) + static_cast<uint32_t>(sfo.size()));
    putLe32(pbpHdr + 16, offPic1);
    putLe32(pbpHdr + 20, offPic1);
    putLe32(pbpHdr + 24, offPic1);
    putLe32(pbpHdr + 28, offDataPsp);
    putLe32(pbpHdr + 32, offDataPsp);
    putLe32(pbpHdr + 36, offDataPsar);
    ok = ok && writeAll(dataPsp.data(), dataPsp.size());
    ok = ok && writeZeros(offDataPsar - afterDataPsp);

    // 2. PSISOIMG0000 Header (0x0000 .. 0x3FFF, 16 KB)
    // Block #1 (0x000..0x3FF): magic + p1_size
    uint8_t blk1[1024] = {};
    std::memcpy(blk1, "PSISOIMG0000", 12);
    putLe32(blk1 + 12, endOffset);
    ok = ok && writeAll(blk1, sizeof(blk1));

    // Block #2 (0x400..0x7FF): "_SLUS_00594" disc code string
    uint8_t blk2[1024] = {};
    std::string popsCode = "_" + discId.substr(0, 4) + "_" + discId.substr(4, 5);
    std::memcpy(blk2, popsCode.data(), std::min<size_t>(popsCode.size(), 15));
    ok = ok && writeAll(blk2, sizeof(blk2));

    // Block #3 (0x800..0xBFF): CD-ROM TOC + disc start offset 0x100000 at +0x3FC
    uint8_t blk3[1024] = {};
    std::vector<uint8_t> toc = buildPopsToc(reader->tracks(), totalSectors);
    if (!toc.empty()) std::memcpy(blk3, toc.data(), std::min<size_t>(toc.size(), 1020));
    putLe32(blk3 + 0x3FC, kPsisoDataOffset);
    ok = ok && writeAll(blk3, sizeof(blk3));

    // Block #4 (0xC00..0x121F): 1568 bytes (audio track table, zeroed)
    ok = ok && writeZeros(1568);

    // Clean open-source 480x272 8-bit grayscale black PNG (207 bytes) matching Sony POPS STARTDAT logo format
    static const uint8_t kMinStartdatPng[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x01, 0xE0, 0x00, 0x00, 0x01, 0x10, 0x08, 0x00, 0x00, 0x00, 0x00, 0x4D, 0x2D, 0xF8,
        0x50, 0x00, 0x00, 0x00, 0x96, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0xED, 0xC1, 0x81, 0x00, 0x00,
        0x00, 0x00, 0xC3, 0xA0, 0xF9, 0x53, 0x9F, 0xE0, 0x06, 0x55, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xCF, 0x00, 0xFF, 0x1F, 0x00, 0x01, 0xE9,
        0x79, 0xFD, 0x5D, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    constexpr uint32_t kStartdatHdrSize = 0x50u;
    constexpr uint32_t kStartdatTotal = kStartdatHdrSize + static_cast<uint32_t>(sizeof(kMinStartdatPng));

    // Block #5 (0x1220..0x13FF): 480 bytes (p2_size + 0xFF 0x07 + title + 0x03 at +0x8C)
    uint8_t blk5[480] = {};
    putLe32(blk5 + 0, endOffset + kStartdatTotal);
    blk5[8] = 0xFF;
    blk5[9] = 0x07;
    std::memcpy(blk5 + 12, title.data(), std::min<size_t>(title.size(), 127));
    blk5[0x8C] = 0x03; // PSISO + 0x12AC (matches popstationr data2[0x88])
    ok = ok && writeAll(blk5, sizeof(blk5));

    // Blocks #6..#16 (0x1400..0x3FFF): 11,264 zero bytes
    ok = ok && writeZeros(11264);

    // 3. Reserve Index Table (at PSISO + 0x4000, 32 bytes per 0x9300 block — backfilled after deflate!)
    long psisoFileOffset = static_cast<long>(offDataPsar);
    long indexFileOffset = psisoFileOffset + 0x4000L;
    uint32_t indexEnd = 0x4000u + numBlocks * 32u;
    if (indexEnd > kPsisoDataOffset) {
        ok = false;
    } else {
        ok = ok && writeZeros(kPsisoDataOffset - 0x4000u);
    }

    // 4. Stream raw 16-sector (0x9300) blocks with fast raw-DEFLATE (level 1, windowBits=-15)
    //    which ARK-4 popcorn natively decompresses via sceKernelDeflateDecompress!
    std::vector<uint8_t> blockBuf(kPopsBlockBytes);
    std::vector<uint8_t> compBuf(kPopsBlockBytes + 512u);
    std::vector<uint8_t> indexTable(static_cast<size_t>(numBlocks) * 32u, 0);
    uint64_t totalRawBytes = static_cast<uint64_t>(isoPaddedSize);
    uint32_t curDataOff = 0;

    for (uint32_t b = 0; b < numBlocks && ok; ++b) {
        std::memset(blockBuf.data(), 0, kPopsBlockBytes);
        uint32_t baseLba = b * kPopsBlockSectors;
        for (uint32_t s = 0; s < kPopsBlockSectors; ++s) {
            uint32_t lba = baseLba + s;
            if (lba < totalSectors) {
                if (!reader->readRawSector(lba, blockBuf.data() + s * kRawSectorSize)) {
                    ok = false;
                    res.errorMessage = "Failed reading PS1 disc sector " + std::to_string(lba);
                    break;
                }
            }
        }
        if (!ok) break;

        uint32_t writeLen = kPopsBlockBytes;
        const uint8_t* writePtr = blockBuf.data();
#ifdef ROMMPSP_HAS_ZLIB
        z_stream zs{};
        if (deflateInit2(&zs, Z_BEST_SPEED, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) == Z_OK) {
            zs.next_in = blockBuf.data();
            zs.avail_in = kPopsBlockBytes;
            zs.next_out = compBuf.data();
            zs.avail_out = static_cast<uInt>(compBuf.size());
            if (deflate(&zs, Z_FINISH) == Z_STREAM_END && zs.total_out < kPopsBlockBytes) {
                writeLen = static_cast<uint32_t>(zs.total_out);
                writePtr = compBuf.data();
            }
            deflateEnd(&zs);
        }
#endif
        uint8_t* rec = indexTable.data() + static_cast<size_t>(b) * 32u;
        putLe32(rec + 0, curDataOff);
        putLe32(rec + 4, writeLen);

        if (!writeAll(writePtr, writeLen)) {
            ok = false;
            res.errorMessage = "SD card write failed during POPS conversion";
            break;
        }
        curDataOff += writeLen;

        if (onProgress && ((b & 0x3Fu) == 0u || b + 1u == numBlocks)) {
            uint64_t doneBytes = static_cast<uint64_t>(b + 1u) * kPopsBlockBytes;
            if (!onProgress(doneBytes, totalRawBytes, "Converting PS1 to POPS (" + discId + ")...")) {
                res.cancelled = true;
                res.errorMessage = "Cancelled";
                ok = false;
                break;
            }
        }
    }

    // Pad compressed ISO stream to 16-byte boundary before STARTDAT
    if (ok && (curDataOff & 0xFu) != 0u) {
        uint32_t pad = 16u - (curDataOff & 0xFu);
        ok = writeZeros(pad);
        curDataOff += pad;
    }
    uint32_t actualEndOffset = kPsisoDataOffset + curDataOff;

    // 5. Mandatory Sony POPS STARTDAT header (0x50 bytes) + 480x272 logo PNG + safe zero trailer
    if (ok) {
        uint8_t startdat[kStartdatHdrSize] = {};
        std::memcpy(startdat, "STARTDAT", 8);
        putLe32(startdat + 8, 1u);
        putLe32(startdat + 12, 1u);
        putLe32(startdat + 16, kStartdatHdrSize);
        putLe32(startdat + 20, static_cast<uint32_t>(sizeof(kMinStartdatPng)));
        ok = ok && writeAll(startdat, sizeof(startdat));
        ok = ok && writeAll(kMinStartdatPng, sizeof(kMinStartdatPng));
        ok = ok && writeZeros(0x1400);
    }

    // 6. Backfill actual compressed p1_size, p2_size, and index table
    if (ok) {
        uint8_t tmp4[4];
        putLe32(tmp4, actualEndOffset);
        if (std::fseek(out, psisoFileOffset + 12L, SEEK_SET) != 0 || !writeAll(tmp4, 4)) ok = false;
        putLe32(tmp4, actualEndOffset + kStartdatTotal);
        if (ok && (std::fseek(out, psisoFileOffset + 0x1220L, SEEK_SET) != 0 || !writeAll(tmp4, 4))) ok = false;
        if (ok && (std::fseek(out, indexFileOffset, SEEK_SET) != 0 ||
                   !writeAll(indexTable.data(), indexTable.size()))) ok = false;
        if (ok && (std::fseek(out, 0, SEEK_SET) != 0 || !writeAll(pbpHdr, sizeof(pbpHdr)))) ok = false;
    }

    if (std::fflush(out) != 0) ok = false;
    if (std::fclose(out) != 0) ok = false;

    if (!ok) {
        StorageManager::removeFile(tmpPath);
        cleanupEmptyParent();
        if (res.errorMessage.empty()) res.errorMessage = "POPS EBOOT conversion failed";
        return res;
    }

    StorageManager::removeFile(outputEbootPath);
    if (std::rename(tmpPath.c_str(), outputEbootPath.c_str()) != 0) {
        StorageManager::removeFile(tmpPath);
        cleanupEmptyParent();
        res.errorMessage = "Failed finalizing EBOOT.PBP";
        return res;
    }

    res.ok = true;
    res.ebootPath = outputEbootPath;
    return res;
}

namespace {

bool isPlayablePsxDiscExt(const std::string& pathOrName) {
    const std::string e = extLower(pathOrName);
    return e == ".chd" || e == ".bin" || e == ".img" || e == ".iso";
}

std::string stripKnownDiscExt(const std::string& name) {
    size_t slash = name.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? name : name.substr(slash + 1);
    if (isPlayablePsxDiscExt(base) || extLower(base) == ".pbp" || extLower(base) == ".cue" ||
        extLower(base) == ".zip" || extLower(base) == ".7z") {
        size_t dot = base.rfind('.');
        if (dot != std::string::npos) return base.substr(0, dot);
    }
    return base;
}

std::string collapseSpacesTrim(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool prevSpace = true;
    for (unsigned char c : s) {
        if (std::isspace(c)) {
            if (!prevSpace) {
                out.push_back(' ');
                prevSpace = true;
            }
        } else {
            out.push_back(static_cast<char>(c));
            prevSpace = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string toLowerTrim(const std::string& s) {
    std::string out = collapseSpacesTrim(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::unique_ptr<PsxDiscReader> openPsxDiscReader(const std::string& inputDiscPath, std::string& errOut) {
    std::string ext = extLower(inputDiscPath);
    if (ext == ".chd") {
#ifdef ROMMPSP_HAS_LIBCHDR
        auto chdReader = std::make_unique<ChdDiscReader>();
        if (!chdReader->open(inputDiscPath, errOut)) return nullptr;
        return chdReader;
#else
        errOut = "CHD support not compiled in";
        return nullptr;
#endif
    }
    if (ext == ".bin" || ext == ".img" || ext == ".iso") {
        auto rawReader = std::make_unique<RawFileDiscReader>();
        if (!rawReader->open(inputDiscPath, errOut)) return nullptr;
        return rawReader;
    }
    errOut = "Unsupported PS1 image format: " + ext;
    return nullptr;
}

// Standard 128-byte Sony PSTITLEIMG000000 data3 block at PSAR + 0x28C.
constexpr uint8_t kMultiDiscData3[128] = {
    0x8C, 0x0E, 0xAE, 0x9D, 0x39, 0x8C, 0xFE, 0x24, 0x65, 0x21, 0xAD, 0x2D, 0x65, 0xA9, 0x61, 0xDF,
    0xD4, 0x4A, 0x13, 0x03, 0xB4, 0xCD, 0x32, 0x5F, 0xBD, 0xB0, 0xF4, 0xF9, 0x8A, 0x70, 0xBE, 0x1E,
    0x39, 0x2C, 0x7D, 0xC0, 0xC1, 0xC6, 0x6B, 0x81, 0xAA, 0x3C, 0x06, 0x53, 0x94, 0x1B, 0xCE, 0xE5,
    0x44, 0x16, 0xCF, 0xDB, 0xB1, 0xE3, 0x89, 0x7B, 0xA2, 0xD2, 0xE7, 0xD6, 0xC1, 0x26, 0x6B, 0x58,
    0x8D, 0x2C, 0xE6, 0xC3, 0x15, 0x97, 0xD0, 0x29, 0xC9, 0x16, 0x81, 0xB6, 0xCC, 0x42, 0xEE, 0x0C,
    0x28, 0x10, 0xEA, 0xF2, 0x6B, 0x6F, 0x90, 0x30, 0x05, 0xBE, 0x4A, 0x2F, 0x4A, 0xBC, 0xDC, 0xE5,
    0x87, 0xCE, 0x19, 0xB9, 0x80, 0xDE, 0xB8, 0x32, 0xDD, 0xAD, 0x89, 0x67, 0xE0, 0x92, 0x78, 0x89,
    0xE8, 0xDC, 0x45, 0x1D, 0x0C, 0xBE, 0x8B, 0x99, 0x4D, 0x50, 0xB3, 0xD6, 0x58, 0x96, 0x61, 0x75
};

// 64-bit buffered output file wrapper: uses native 64-bit SceOff (sceIoLseek) on PSP so
// 4-disc EBOOTs >2 GB never hit newlib's signed 32-bit off_t limit, and fseeko on host.
class PopsOutFile {
public:
    ~PopsOutFile() { close(); }

    bool open(const std::string& path) {
        buf_.reserve(kBufSize);
#ifdef __PSP__
        fd_ = sceIoOpen(path.c_str(), PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
        if (fd_ < 0) return false;
#else
        fp_ = std::fopen(path.c_str(), "wb");
        if (!fp_) return false;
#endif
        pos_ = 0;
        return true;
    }

    bool write(const void* data, size_t len) {
        if (len == 0) return true;
        const auto* p = static_cast<const uint8_t*>(data);
        if (len >= kBufSize) {
            if (!flush()) return false;
            if (!writeRaw(p, len)) return false;
            pos_ += len;
            return true;
        }
        if (buf_.size() + len > kBufSize && !flush()) return false;
        buf_.insert(buf_.end(), p, p + len);
        pos_ += len;
        return true;
    }

    bool writeZeros(size_t count) {
        static const uint8_t kZero[4096] = {};
        while (count > 0) {
            size_t chunk = std::min<size_t>(count, sizeof(kZero));
            if (!write(kZero, chunk)) return false;
            count -= chunk;
        }
        return true;
    }

    uint64_t tell() const { return pos_; }

    bool seek(uint64_t pos) {
        if (!flush()) return false;
#ifdef __PSP__
        if (fd_ < 0) return false;
        SceOff r = sceIoLseek(fd_, static_cast<SceOff>(pos), PSP_SEEK_SET);
        if (r < 0 || static_cast<uint64_t>(r) != pos) return false;
#else
        if (!fp_ || fseeko(fp_, static_cast<off_t>(pos), SEEK_SET) != 0) return false;
#endif
        pos_ = pos;
        return true;
    }

    bool flush() {
        if (!buf_.empty()) {
            if (!writeRaw(buf_.data(), buf_.size())) return false;
            buf_.clear();
        }
#ifndef __PSP__
        if (fp_ && std::fflush(fp_) != 0) return false;
#endif
        return true;
    }

    bool close() {
        bool ok = flush();
#ifdef __PSP__
        if (fd_ >= 0) {
            if (sceIoClose(fd_) < 0) ok = false;
            fd_ = -1;
        }
#else
        if (fp_) {
            if (std::fclose(fp_) != 0) ok = false;
            fp_ = nullptr;
        }
#endif
        return ok;
    }

private:
    static constexpr size_t kBufSize = 32 * 1024;

    bool writeRaw(const uint8_t* p, size_t len) {
#ifdef __PSP__
        if (fd_ < 0) return false;
        while (len > 0) {
            int w = sceIoWrite(fd_, p, static_cast<SceSize>(len));
            if (w <= 0) return false;
            p += w;
            len -= static_cast<size_t>(w);
        }
        return true;
#else
        return fp_ && std::fwrite(p, 1, len, fp_) == len;
#endif
    }

#ifdef __PSP__
    SceUID fd_ = -1;
#else
    FILE* fp_ = nullptr;
#endif
    std::vector<uint8_t> buf_;
    uint64_t pos_ = 0;
};

} // namespace

PsxDiscTag parsePsxDiscTag(const std::string& nameOrStem) {
    PsxDiscTag out;
    std::string stem = stripKnownDiscExt(nameOrStem);
    out.cleanStem = collapseSpacesTrim(stem);
    out.baseKey = toLowerTrim(stem);

    for (size_t i = 0; i < stem.size(); ++i) {
        const char open = stem[i];
        if (open != '(' && open != '[') continue;
        const char close = (open == '(') ? ')' : ']';
        size_t end = stem.find(close, i + 1);
        if (end == std::string::npos) continue;

        std::string inner = toLowerTrim(stem.substr(i + 1, end - i - 1));
        int prefixLen = 0;
        if (inner.rfind("disc ", 0) == 0) prefixLen = 5;
        else if (inner.rfind("disk ", 0) == 0) prefixLen = 5;
        else if (inner.rfind("cd ", 0) == 0) prefixLen = 3;
        else if (inner.rfind("disc", 0) == 0 && inner.size() == 5 && std::isdigit(static_cast<unsigned char>(inner[4]))) prefixLen = 4;
        else if (inner.rfind("disk", 0) == 0 && inner.size() == 5 && std::isdigit(static_cast<unsigned char>(inner[4]))) prefixLen = 4;
        else if (inner.rfind("cd", 0) == 0 && inner.size() == 3 && std::isdigit(static_cast<unsigned char>(inner[2]))) prefixLen = 2;

        if (prefixLen > 0) {
            std::string rest = collapseSpacesTrim(inner.substr(static_cast<size_t>(prefixLen)));
            // Accept "1" or "1 of 3"
            size_t sp = rest.find(' ');
            std::string numStr = (sp == std::string::npos) ? rest : rest.substr(0, sp);
            if (numStr.size() == 1 && numStr[0] >= '1' && numStr[0] <= '5') {
                bool validRest = (sp == std::string::npos) ||
                                 (rest.compare(sp + 1, 3, "of ") == 0 && rest.size() == sp + 5 &&
                                  rest[sp + 4] >= '2' && rest[sp + 4] <= '5');
                if (validRest) {
                    std::string stripped = stem.substr(0, i) + " " + stem.substr(end + 1);
                    out.hasDisc = true;
                    out.discNumber = numStr[0] - '0';
                    out.cleanStem = collapseSpacesTrim(stripped);
                    out.baseKey = toLowerTrim(stripped);
                    return out;
                }
            }
        }
    }
    return out;
}

std::vector<PsxSiblingDisc> collectPsxSiblingDiscs(const RomDetail& detail) {
    if (detail.id <= 0 || detail.siblingRoms.empty()) return {};
    const std::string selfName = detail.fsName.empty() ? detail.title : detail.fsName;
    const PsxDiscTag selfTag = parsePsxDiscTag(selfName);
    if (!selfTag.hasDisc || selfTag.baseKey.empty()) return {};

    std::map<int, PsxSiblingDisc> byDisc;
    byDisc[selfTag.discNumber] = {selfTag.discNumber, detail.id, stripKnownDiscExt(selfName)};

    for (const auto& sib : detail.siblingRoms) {
        if (sib.id <= 0 || sib.id == detail.id) continue;
        const std::string& sibName = sib.fsNameNoExt.empty() ? sib.name : sib.fsNameNoExt;
        const PsxDiscTag tag = parsePsxDiscTag(sibName);
        if (!tag.hasDisc || tag.baseKey != selfTag.baseKey) continue;
        if (byDisc.count(tag.discNumber) == 0) {
            byDisc[tag.discNumber] = {tag.discNumber, sib.id, stripKnownDiscExt(sibName)};
        }
    }

    if (byDisc.size() < 2 || byDisc.size() > 5) return {};
    std::vector<PsxSiblingDisc> result;
    result.reserve(byDisc.size());
    for (auto& kv : byDisc) result.push_back(std::move(kv.second));
    return result;
}

std::vector<RomFileInfo> collectPsxMultiFileDiscs(const RomDetail& detail) {
    if (!detail.hasMultipleFiles || detail.files.size() < 2) return {};
    std::vector<RomFileInfo> chds;
    std::vector<RomFileInfo> others;
    for (const auto& rf : detail.files) {
        if (rf.fileName.empty()) continue;
        const std::string e = extLower(rf.fileName);
        if (e == ".chd") chds.push_back(rf);
        else if (e == ".bin" || e == ".img" || e == ".iso") others.push_back(rf);
    }
    std::vector<RomFileInfo>& chosen = !chds.empty() ? chds : others;
    if (chosen.size() < 2 || chosen.size() > 5) return {};
    std::sort(chosen.begin(), chosen.end(), [](const RomFileInfo& a, const RomFileInfo& b) {
        const auto ta = parsePsxDiscTag(a.fileName);
        const auto tb = parsePsxDiscTag(b.fileName);
        if (ta.hasDisc && tb.hasDisc && ta.discNumber != tb.discNumber) return ta.discNumber < tb.discNumber;
        return a.fileName < b.fileName;
    });
    return chosen;
}

std::vector<std::string> sortPsxDiscPaths(const std::vector<std::string>& paths) {
    std::vector<std::string> chds;
    std::vector<std::string> others;
    for (const auto& p : paths) {
        const std::string e = extLower(p);
        if (e == ".chd") chds.push_back(p);
        else if (e == ".bin" || e == ".img" || e == ".iso") others.push_back(p);
    }
    std::vector<std::string>& chosen = !chds.empty() ? chds : others;
    std::sort(chosen.begin(), chosen.end(), [](const std::string& a, const std::string& b) {
        const auto ta = parsePsxDiscTag(a);
        const auto tb = parsePsxDiscTag(b);
        if (ta.hasDisc && tb.hasDisc && ta.discNumber != tb.discNumber) return ta.discNumber < tb.discNumber;
        return a < b;
    });
    return chosen;
}

PsxConvertResult convertPsxMultiDiscToPopsEboot(
    size_t discCount,
    const PsxDiscAcquireFn& acquireDisc,
    const PsxDiscReleaseFn& releaseDisc,
    const std::string& outputEbootPath,
    const std::string& gameTitle,
    const std::string& dataPspPath,
    const PopsArtwork& artwork,
    const PsxConvertProgressFn& onProgress
) {
    PsxConvertResult res;
    if (discCount < 2 || discCount > 5 || !acquireDisc) {
        res.errorMessage = "Multi-disc POPS requires 2 to 5 discs";
        return res;
    }

    std::vector<uint8_t> dataPsp;
    if (!StorageManager::readFileBytes(dataPspPath, dataPsp) || dataPsp.empty()) {
        res.errorMessage = "Missing POPS DATA.PSP launcher: " + dataPspPath;
        return res;
    }

    size_t slash = outputEbootPath.rfind('/');
    const std::string outputParentDir = (slash != std::string::npos) ? outputEbootPath.substr(0, slash) : std::string();
    auto cleanupEmptyParent = [&]() {
        if (!outputParentDir.empty() && !StorageManager::fileExists(outputEbootPath)) {
            StorageManager::removeEmptyDirectory(outputParentDir);
        }
    };
    std::string tmpPath = outputEbootPath + ".tmp";
    std::string artTmpPath = outputEbootPath + ".art.tmp";
    PopsOutFile out;
    bool outOpened = false;

    auto writeAll = [&](const void* ptr, size_t len) -> bool { return out.write(ptr, len); };
    auto writeZeros = [&](size_t count) -> bool { return out.writeZeros(count); };
    auto tellPos = [&]() -> uint64_t { return out.tell(); };
    auto seekPos = [&](uint64_t pos) -> bool { return out.seek(pos); };

    static const uint8_t kMinStartdatPng[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x01, 0xE0, 0x00, 0x00, 0x01, 0x10, 0x08, 0x00, 0x00, 0x00, 0x00, 0x4D, 0x2D, 0xF8,
        0x50, 0x00, 0x00, 0x00, 0x96, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0xED, 0xC1, 0x81, 0x00, 0x00,
        0x00, 0x00, 0xC3, 0xA0, 0xF9, 0x53, 0x9F, 0xE0, 0x06, 0x55, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xCF, 0x00, 0xFF, 0x1F, 0x00, 0x01, 0xE9,
        0x79, 0xFD, 0x5D, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    constexpr uint32_t kStartdatHdrSize = 0x50u;
    constexpr uint32_t kStartdatTotal = kStartdatHdrSize + static_cast<uint32_t>(sizeof(kMinStartdatPng));

    uint8_t pbpHdr[40] = {};
    uint32_t offDataPsar = 0;
    uint32_t isoPositions[5] = {};
    std::string mainDiscId;
    std::string title = gameTitle;
    if (title.size() > 127) title.resize(127);

    std::vector<uint8_t> blockBuf(kPopsBlockBytes);
    std::vector<uint8_t> compBuf(kPopsBlockBytes + 512u);

    bool ok = true;
    for (size_t d = 0; d < discCount && ok; ++d) {
        std::string discPath;
        bool discCancelled = false;
        std::string acqErr;
        if (!acquireDisc(d, discPath, discCancelled, acqErr)) {
            res.cancelled = discCancelled;
            res.errorMessage = acqErr.empty() ? ("Failed preparing Disc " + std::to_string(d + 1)) : acqErr;
            ok = false;
            break;
        }

        std::string openErr;
        auto reader = openPsxDiscReader(discPath, openErr);
        if (!reader) {
            if (releaseDisc) releaseDisc(d, discPath);
            res.errorMessage = openErr;
            ok = false;
            break;
        }

        uint32_t totalSectors = reader->totalSectors();
        uint32_t numBlocks = (totalSectors + kPopsBlockSectors - 1u) / kPopsBlockSectors;
        if (numBlocks == 0 || numBlocks > 32256u) {
            reader.reset();
            if (releaseDisc) releaseDisc(d, discPath);
            res.errorMessage = "Disc " + std::to_string(d + 1) + " exceeds POPS disc capacity";
            ok = false;
            break;
        }

        std::string discId = detectPsxDiscIdFromReader(*reader);
        if (discId.size() != 9) {
            discId = makeFallbackDiscId((gameTitle.empty() ? discPath : gameTitle) + "_D" + std::to_string(d + 1));
        }

        // Create output folder and write PBP header once Disc 1 has been acquired and validated.
        if (d == 0) {
            if (!outputParentDir.empty()) {
                StorageManager::mkdirRecursive(outputParentDir);
            }
            if (!out.open(tmpPath)) {
                reader.reset();
                if (releaseDisc) releaseDisc(d, discPath);
                res.errorMessage = "Failed creating output EBOOT.PBP";
                ok = false;
                break;
            }
            outOpened = true;
            mainDiscId = discId;
            res.discId = mainDiscId;
            if (title.empty()) title = mainDiscId;

            std::vector<uint8_t> sfo = buildPopsParamSfo(mainDiscId, title);
            uint32_t artIconEnd = 0, artBgEnd = 0;
            std::vector<uint8_t> artBlob;
            FILE* af = std::fopen(artTmpPath.c_str(), "wb");
            bool artOk = af && writePopsArtwork(af, artwork, artIconEnd, artBgEnd);
            if (af && std::fclose(af) != 0) artOk = false;
            if (artOk) artOk = StorageManager::readFileBytes(artTmpPath, artBlob) && artBlob.size() == artBgEnd;
            StorageManager::removeFile(artTmpPath);

            const uint32_t artStart = static_cast<uint32_t>(sizeof(pbpHdr) + sfo.size());
            const uint32_t offPic1 = artStart + artIconEnd;
            const uint32_t offDataPsp = artStart + artBgEnd;
            ok = artOk && writeZeros(sizeof(pbpHdr)) && writeAll(sfo.data(), sfo.size()) &&
                 writeAll(artBlob.data(), artBlob.size());
            if (!ok) {
                res.errorMessage = "Failed writing PS1 PBP header/artwork";
            } else {
                uint32_t afterDataPsp = offDataPsp + static_cast<uint32_t>(dataPsp.size());
                offDataPsar = (afterDataPsp + 0xFFFFu) & ~0xFFFFu;
                pbpHdr[0] = 0x00; pbpHdr[1] = 'P'; pbpHdr[2] = 'B'; pbpHdr[3] = 'P';
                putLe32(pbpHdr + 4, 0x00010000u);
                putLe32(pbpHdr + 8, sizeof(pbpHdr));
                putLe32(pbpHdr + 12, sizeof(pbpHdr) + static_cast<uint32_t>(sfo.size()));
                putLe32(pbpHdr + 16, offPic1);
                putLe32(pbpHdr + 20, offPic1);
                putLe32(pbpHdr + 24, offPic1);
                putLe32(pbpHdr + 28, offDataPsp);
                putLe32(pbpHdr + 32, offDataPsp);
                putLe32(pbpHdr + 36, offDataPsar);
                ok = writeAll(dataPsp.data(), dataPsp.size()) && writeZeros(offDataPsar - afterDataPsp);

                // Write 0x400-byte PSTITLEIMG000000 header matching Dark_AleX popstation_md / pop-fe layout.
                if (ok) {
                    uint8_t titleHdr[0x400] = {};
                    std::memcpy(titleHdr + 0x000, "PSTITLEIMG000000", 16);
                    putLe32(titleHdr + 0x018, 0x2CC9C5BCu);
                    putLe32(titleHdr + 0x01C, 0x33B5A90Fu);
                    putLe32(titleHdr + 0x020, 0x06F6B4B3u);
                    putLe32(titleHdr + 0x024, 0xB25945BAu);
                    // Deterministic non-zero 48-byte field at +0x214 (never PGD magic 0x44475000).
                    auto idHash = Md5Hasher::hashHex(reinterpret_cast<const uint8_t*>(mainDiscId.data()), mainDiscId.size());
                    for (size_t i = 0; i < 48; ++i) {
                        uint8_t b = static_cast<uint8_t>(static_cast<uint8_t>(idHash[i % idHash.size()]) ^ (0x5Au + i * 13u));
                        titleHdr[0x214 + i] = b ? b : 0xA5u;
                    }
                    std::string mainPopsCode = "_" + mainDiscId.substr(0, 4) + "_" + mainDiscId.substr(4, 5);
                    std::memcpy(titleHdr + 0x264, mainPopsCode.data(), std::min<size_t>(mainPopsCode.size(), 11));
                    std::memcpy(titleHdr + 0x28C, kMultiDiscData3, sizeof(kMultiDiscData3));
                    std::memcpy(titleHdr + 0x30C, title.data(), std::min<size_t>(title.size(), 127));
                    putLe32(titleHdr + 0x38C, 7u);
                    ok = writeAll(titleHdr, sizeof(titleHdr));
                }
            }
        }

        if (!ok) {
            reader.reset();
            if (releaseDisc) releaseDisc(d, discPath);
            break;
        }

        // Align every disc's PSISOIMG0000 start to a 0x8000 (32 KB) boundary.
        uint64_t curPos = tellPos();
        if ((curPos & 0x7FFFULL) != 0ULL) {
            uint64_t pad = 0x8000ULL - (curPos & 0x7FFFULL);
            ok = writeZeros(static_cast<size_t>(pad));
            curPos = tellPos();
        }
        if (!ok || curPos < offDataPsar || (curPos - offDataPsar) > 0xFFFF0000ULL) {
            reader.reset();
            if (releaseDisc) releaseDisc(d, discPath);
            res.errorMessage = "Multi-disc EBOOT exceeded 4 GB POPS limit";
            ok = false;
            break;
        }

        const uint64_t discPsisoFilePos = curPos;
        isoPositions[d] = static_cast<uint32_t>(discPsisoFilePos - offDataPsar);

        // Write per-disc PSISOIMG0000 header (0x4000 bytes) + reserved index table up to +0x100000.
        uint8_t blk1[1024] = {};
        std::memcpy(blk1, "PSISOIMG0000", 12);
        uint8_t blk2[1024] = {};
        std::string popsCode = "_" + discId.substr(0, 4) + "_" + discId.substr(4, 5);
        std::memcpy(blk2, popsCode.data(), std::min<size_t>(popsCode.size(), 15));
        uint8_t blk3[1024] = {};
        std::vector<uint8_t> toc = buildPopsToc(reader->tracks(), totalSectors);
        if (!toc.empty()) std::memcpy(blk3, toc.data(), std::min<size_t>(toc.size(), 1020));
        putLe32(blk3 + 0x3FC, kPsisoDataOffset);
        uint8_t blk5[480] = {};
        // In multi-disc mode blk5+0 (p2_size) stays 0; STARTDAT lives once at the end of PSTITLEIMG000000.
        blk5[8] = 0xFF;
        blk5[9] = 0x07;
        std::memcpy(blk5 + 12, title.data(), std::min<size_t>(title.size(), 127));
        blk5[0x8C] = 0x03;

        ok = ok && writeAll(blk1, sizeof(blk1))
                && writeAll(blk2, sizeof(blk2))
                && writeAll(blk3, sizeof(blk3))
                && writeZeros(1568)
                && writeAll(blk5, sizeof(blk5))
                && writeZeros(11264);

        const uint64_t discIndexFilePos = discPsisoFilePos + 0x4000ULL;
        const uint32_t indexEnd = 0x4000u + numBlocks * 32u;
        if (indexEnd > kPsisoDataOffset) {
            ok = false;
        } else {
            ok = ok && writeZeros(kPsisoDataOffset - 0x4000u);
        }

        std::vector<uint8_t> indexTable(static_cast<size_t>(numBlocks) * 32u, 0);
        const uint64_t discTotalRawBytes = static_cast<uint64_t>(numBlocks) * kPopsBlockBytes;
        uint32_t curDataOff = 0;
        const std::string stageLabel = "Disc " + std::to_string(d + 1) + "/" + std::to_string(discCount) +
                                       ": Converting (" + discId + ")...";

        for (uint32_t b = 0; b < numBlocks && ok; ++b) {
            std::memset(blockBuf.data(), 0, kPopsBlockBytes);
            uint32_t baseLba = b * kPopsBlockSectors;
            for (uint32_t s = 0; s < kPopsBlockSectors; ++s) {
                uint32_t lba = baseLba + s;
                if (lba < totalSectors) {
                    if (!reader->readRawSector(lba, blockBuf.data() + s * kRawSectorSize)) {
                        ok = false;
                        res.errorMessage = "Failed reading Disc " + std::to_string(d + 1) + " sector " + std::to_string(lba);
                        break;
                    }
                }
            }
            if (!ok) break;

            uint32_t writeLen = kPopsBlockBytes;
            const uint8_t* writePtr = blockBuf.data();
#ifdef ROMMPSP_HAS_ZLIB
            z_stream zs{};
            if (deflateInit2(&zs, Z_BEST_SPEED, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) == Z_OK) {
                zs.next_in = blockBuf.data();
                zs.avail_in = kPopsBlockBytes;
                zs.next_out = compBuf.data();
                zs.avail_out = static_cast<uInt>(compBuf.size());
                if (deflate(&zs, Z_FINISH) == Z_STREAM_END && zs.total_out < kPopsBlockBytes) {
                    writeLen = static_cast<uint32_t>(zs.total_out);
                    writePtr = compBuf.data();
                }
                deflateEnd(&zs);
            }
#endif
            uint8_t* rec = indexTable.data() + static_cast<size_t>(b) * 32u;
            putLe32(rec + 0, curDataOff);
            putLe32(rec + 4, writeLen);

            if (!writeAll(writePtr, writeLen)) {
                ok = false;
                res.errorMessage = "SD card write failed during multi-disc conversion";
                break;
            }
            curDataOff += writeLen;

            if (onProgress && ((b & 0x3Fu) == 0u || b + 1u == numBlocks)) {
                uint64_t doneBytes = static_cast<uint64_t>(b + 1u) * kPopsBlockBytes;
                if (!onProgress(doneBytes, discTotalRawBytes, stageLabel)) {
                    res.cancelled = true;
                    res.errorMessage = "Cancelled";
                    ok = false;
                    break;
                }
            }
        }

        // Backfill this disc's block index table, then seek back to EOF for the next disc.
        const uint64_t discEndPos = tellPos();
        if (ok) {
            ok = seekPos(discIndexFilePos) &&
                 writeAll(indexTable.data(), indexTable.size()) &&
                 seekPos(discEndPos);
        }

        res.totalSectors += totalSectors;
        reader.reset();
        if (releaseDisc) releaseDisc(d, discPath);
    }

    // Pad after last disc to 16-byte boundary, write single STARTDAT, and backfill PSTITLEIMG + PBP headers.
    if (ok) {
        uint64_t endPos = tellPos();
        if ((endPos & 0xFULL) != 0ULL) {
            ok = writeZeros(static_cast<size_t>(16ULL - (endPos & 0xFULL)));
            endPos = tellPos();
        }
        if (!ok || endPos < offDataPsar || (endPos - offDataPsar) > 0xFFFF0000ULL) {
            res.errorMessage = "Multi-disc EBOOT exceeded 4 GB POPS limit";
            ok = false;
        } else {
            const uint32_t endOffset = static_cast<uint32_t>(endPos - offDataPsar);
            uint8_t startdat[kStartdatHdrSize] = {};
            std::memcpy(startdat, "STARTDAT", 8);
            putLe32(startdat + 8, 1u);
            putLe32(startdat + 12, 1u);
            putLe32(startdat + 16, kStartdatHdrSize);
            putLe32(startdat + 20, static_cast<uint32_t>(sizeof(kMinStartdatPng)));
            ok = ok && writeAll(startdat, sizeof(startdat))
                    && writeAll(kMinStartdatPng, sizeof(kMinStartdatPng))
                    && writeZeros(0x1400);

            uint8_t tmp4[4];
            uint8_t posBytes[20];
            for (int i = 0; i < 5; ++i) putLe32(posBytes + i * 4, isoPositions[i]);
            putLe32(tmp4, endOffset);
            ok = ok && seekPos(static_cast<uint64_t>(offDataPsar) + 0x10ULL) && writeAll(tmp4, 4);
            ok = ok && seekPos(static_cast<uint64_t>(offDataPsar) + 0x200ULL) && writeAll(posBytes, sizeof(posBytes));
            putLe32(tmp4, endOffset + kStartdatTotal);
            ok = ok && seekPos(static_cast<uint64_t>(offDataPsar) + 0x284ULL) && writeAll(tmp4, 4);
            ok = ok && seekPos(0ULL) && writeAll(pbpHdr, sizeof(pbpHdr));
        }
    }

    if (outOpened && !out.close()) ok = false;

    if (!ok) {
        StorageManager::removeFile(artTmpPath);
        StorageManager::removeFile(tmpPath);
        cleanupEmptyParent();
        if (res.errorMessage.empty()) res.errorMessage = "Multi-disc POPS conversion failed";
        return res;
    }

    StorageManager::removeFile(outputEbootPath);
    if (std::rename(tmpPath.c_str(), outputEbootPath.c_str()) != 0) {
        StorageManager::removeFile(tmpPath);
        cleanupEmptyParent();
        res.errorMessage = "Failed finalizing multi-disc EBOOT.PBP";
        return res;
    }

    res.ok = true;
    res.discCount = static_cast<int>(discCount);
    res.ebootPath = outputEbootPath;
    return res;
}

PsxConvertResult convertPsxDiscsToPopsEboot(
    const std::vector<std::string>& inputDiscPaths,
    const std::string& outputEbootPath,
    const std::string& gameTitle,
    const std::string& dataPspPath,
    const PopsArtwork& artwork,
    const PsxConvertProgressFn& onProgress
) {
    if (inputDiscPaths.size() == 1) {
        return convertPsxDiscToPopsEboot(inputDiscPaths.front(), outputEbootPath, gameTitle, dataPspPath, artwork, onProgress);
    }
    return convertPsxMultiDiscToPopsEboot(
        inputDiscPaths.size(),
        [&](size_t idx, std::string& outPath, bool&, std::string&) {
            outPath = inputDiscPaths[idx];
            return true;
        },
        nullptr,
        outputEbootPath,
        gameTitle,
        dataPspPath,
        artwork,
        onProgress
    );
}

} // namespace rommpsp
