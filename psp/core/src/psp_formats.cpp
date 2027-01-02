#include "rommpsp/psp_formats.hpp"
#include "rommpsp/crypto_utils.hpp"
#include "rommpsp/storage.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

#ifdef ROMMPSP_HAS_ZLIB
#include <zlib.h>
#endif

namespace rommpsp {

namespace {

uint16_t rdLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t rdLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t rdLe64(const uint8_t* p) {
    return static_cast<uint64_t>(rdLe32(p)) | (static_cast<uint64_t>(rdLe32(p + 4)) << 32);
}

void wrLe16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

void wrLe32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

bool seek64(FILE* f, uint64_t offset) {
#if defined(_WIN32)
    return _fseeki64(f, static_cast<long long>(offset), SEEK_SET) == 0;
#elif defined(__PSP__)
    return std::fseek(f, static_cast<long>(offset), SEEK_SET) == 0;
#else
    return fseeko(f, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

std::string toUpperAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return s;
}

class DiscSectorReader {
public:
    explicit DiscSectorReader(FILE* f) : f_(f) {}

    bool init() {
        uint8_t hdr[24];
        if (!seek64(f_, 0) || std::fread(hdr, 1, sizeof(hdr), f_) != sizeof(hdr)) return false;
        if (hdr[0] == 'C' && hdr[1] == 'I' && hdr[2] == 'S' && hdr[3] == 'O') {
            isCso_ = true;
            uint64_t totalBytes = rdLe64(hdr + 8);
            blockSize_ = rdLe32(hdr + 16);
            align_ = hdr[21];
            if (blockSize_ == 0 || (blockSize_ % 2048u) != 0 || blockSize_ > 65536u) return false;
            numBlocks_ = static_cast<uint32_t>((totalBytes + blockSize_ - 1) / blockSize_);
            if (numBlocks_ == 0 || numBlocks_ > 2000000u) return false;
            return true;
        }
        isCso_ = false;
        blockSize_ = 2048;
        return true;
    }

    bool readSector(uint32_t lba, uint8_t outSector[2048]) {
        if (!isCso_) {
            uint64_t off = static_cast<uint64_t>(lba) * 2048ULL;
            return seek64(f_, off) && std::fread(outSector, 1, 2048, f_) == 2048;
        }
#ifdef ROMMPSP_HAS_ZLIB
        const uint32_t sectorsPerBlock = blockSize_ / 2048u;
        const uint32_t blockIdx = lba / sectorsPerBlock;
        const uint32_t subSector = lba % sectorsPerBlock;
        if (blockIdx >= numBlocks_) return false;

        if (cachedBlockIdx_ != blockIdx) {
            uint8_t idxBuf[8];
            uint64_t idxOff = 24ULL + static_cast<uint64_t>(blockIdx) * 4ULL;
            if (!seek64(f_, idxOff) || std::fread(idxBuf, 1, 8, f_) != 8) return false;
            uint32_t cur = rdLe32(idxBuf);
            uint32_t nxt = rdLe32(idxBuf + 4);
            bool plain = (cur & 0x80000000u) != 0;
            uint64_t dataOff = static_cast<uint64_t>(cur & 0x7FFFFFFFu) << align_;
            uint64_t nextOff = static_cast<uint64_t>(nxt & 0x7FFFFFFFu) << align_;
            if (nextOff < dataOff) return false;
            uint64_t readLen = nextOff - dataOff;
            if (readLen == 0 || readLen > blockSize_ + 4096u) return false;

            cachedBlock_.resize(blockSize_);
            if (plain) {
                if (!seek64(f_, dataOff) || std::fread(cachedBlock_.data(), 1, blockSize_, f_) != blockSize_) {
                    return false;
                }
            } else {
                std::vector<uint8_t> comp(static_cast<size_t>(readLen));
                if (!seek64(f_, dataOff) || std::fread(comp.data(), 1, comp.size(), f_) != comp.size()) {
                    return false;
                }
                z_stream zs{};
                zs.next_in = comp.data();
                zs.avail_in = static_cast<uInt>(comp.size());
                zs.next_out = cachedBlock_.data();
                zs.avail_out = static_cast<uInt>(cachedBlock_.size());
                if (inflateInit2(&zs, -15) != Z_OK) return false;
                int rc = inflate(&zs, Z_FINISH);
                inflateEnd(&zs);
                if (rc != Z_STREAM_END && rc != Z_OK) return false;
            }
            cachedBlockIdx_ = blockIdx;
        }
        std::memcpy(outSector, cachedBlock_.data() + subSector * 2048u, 2048);
        return true;
#else
        (void)lba;
        (void)outSector;
        return false;
#endif
    }

    bool readBytes(uint32_t startLba, uint32_t sizeBytes, std::vector<uint8_t>& out) {
        if (sizeBytes > 2u * 1024u * 1024u) return false;
        out.resize(sizeBytes);
        uint8_t sec[2048];
        uint32_t remaining = sizeBytes;
        uint32_t lba = startLba;
        uint32_t dstOff = 0;
        while (remaining > 0) {
            if (!readSector(lba, sec)) return false;
            uint32_t chunk = std::min<uint32_t>(remaining, 2048u);
            std::memcpy(out.data() + dstOff, sec, chunk);
            dstOff += chunk;
            remaining -= chunk;
            ++lba;
        }
        return true;
    }

private:
    FILE* f_ = nullptr;
    bool isCso_ = false;
    uint32_t blockSize_ = 2048;
    uint32_t numBlocks_ = 0;
    uint8_t align_ = 0;
    uint32_t cachedBlockIdx_ = 0xFFFFFFFFu;
    std::vector<uint8_t> cachedBlock_;
};

bool findIsoDirEntry(
    DiscSectorReader& reader,
    uint32_t dirLba,
    uint32_t dirSize,
    const char* targetUpper,
    uint32_t& outLba,
    uint32_t& outSize
) {
    if (dirSize == 0 || dirSize > 512u * 1024u) return false;
    std::vector<uint8_t> dirBytes;
    if (!reader.readBytes(dirLba, dirSize, dirBytes)) return false;

    size_t pos = 0;
    while (pos < dirBytes.size()) {
        uint8_t recLen = dirBytes[pos];
        if (recLen == 0) {
            pos = ((pos / 2048u) + 1u) * 2048u;
            continue;
        }
        if (pos + recLen > dirBytes.size() || recLen < 34) break;
        uint8_t nameLen = dirBytes[pos + 32];
        if (33u + nameLen <= recLen) {
            std::string name(reinterpret_cast<const char*>(dirBytes.data() + pos + 33), nameLen);
            size_t semi = name.find(';');
            if (semi != std::string::npos) name.resize(semi);
            if (toUpperAscii(name) == targetUpper) {
                outLba = rdLe32(dirBytes.data() + pos + 2);
                outSize = rdLe32(dirBytes.data() + pos + 10);
                return true;
            }
        }
        pos += recLen;
    }
    return false;
}

void collectFilesRecursive(
    const std::string& baseRoot,
    const std::string& relDir,
    std::vector<std::string>& outRelPaths
) {
    std::string fullDir = relDir.empty() ? baseRoot : (baseRoot + "/" + relDir);
    DIR* d = opendir(fullDir.c_str());
    if (!d) return;
    struct dirent* ent = nullptr;
    while ((ent = readdir(d)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        std::string rel = relDir.empty() ? name : (relDir + "/" + name);
        std::string full = baseRoot + "/" + rel;
        struct stat st{};
        if (stat(full.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            collectFilesRecursive(baseRoot, rel, outRelPaths);
        } else if (S_ISREG(st.st_mode)) {
            outRelPaths.push_back(rel);
        }
    }
    closedir(d);
}

} // namespace

constexpr size_t kVmpHeaderSize = 0x80;
constexpr size_t kPsxCardSize = 0x20000;

bool hasPopsVmpLayout(const std::vector<uint8_t>& bytes) {
    return bytes.size() == kVmpHeaderSize + kPsxCardSize &&
           std::memcmp(bytes.data(), "\0PMV", 4) == 0 &&
           rdLe32(bytes.data() + 4) == kVmpHeaderSize &&
           std::memcmp(bytes.data() + kVmpHeaderSize, "MC", 2) == 0;
}

bool isPopsVmpPath(const std::string& path) {
    return path.size() >= 4 && toUpperAscii(path.substr(path.size() - 4)) == ".VMP";
}

bool popsSaveInitialized(const std::string& cardPath) {
    const auto slash = cardPath.rfind('/');
    if (slash == std::string::npos) return false;
    const std::string dir = cardPath.substr(0, slash + 1);
    return StorageManager::fileSize(dir + "PARAM.SFO") > 0 &&
           StorageManager::fileSize(dir + "SCEVMC1.VMP") == kVmpHeaderSize + kPsxCardSize &&
           StorageManager::fileSize(cardPath) == kVmpHeaderSize + kPsxCardSize;
}

bool isRawPsxCard(const std::vector<uint8_t>& bytes) {
    return bytes.size() == kPsxCardSize && std::memcmp(bytes.data(), "MC", 2) == 0;
}

bool isBlankPsxCard(const std::vector<uint8_t>& raw) {
    if (!isRawPsxCard(raw)) return false;
    for (int slot = 1; slot <= 15; ++slot) {
        uint8_t state = raw[slot * 128];
        if (state != 0xa0 && state != 0) return false;
    }
    return true;
}

bool unpackPopsVmp(std::vector<uint8_t>& bytes) {
    if (!hasPopsVmpLayout(bytes)) return false;
    bytes.erase(bytes.begin(), bytes.begin() + kVmpHeaderSize);
    return true;
}

std::string normalizeSonyDiscId(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (std::isalnum(c)) {
            out.push_back(static_cast<char>(std::toupper(c)));
        }
    }
    return out;
}

ParamSfoInfo parseParamSfo(const uint8_t* data, size_t size) {
    ParamSfoInfo info;
    if (!data || size < 20) return info;
    if (data[0] != 0x00 || data[1] != 'P' || data[2] != 'S' || data[3] != 'F') return info;

    uint32_t keyTableOff = rdLe32(data + 8);
    uint32_t dataTableOff = rdLe32(data + 12);
    uint32_t numEntries = rdLe32(data + 16);
    if (numEntries > 512u || keyTableOff >= size || dataTableOff > size) return info;
    if (20u + static_cast<uint64_t>(numEntries) * 16u > size) return info;

    info.valid = true;
    for (uint32_t i = 0; i < numEntries; ++i) {
        const uint8_t* ent = data + 20u + i * 16u;
        uint16_t kOff = rdLe16(ent + 0);
        uint16_t fmt = rdLe16(ent + 2);
        uint32_t dLen = rdLe32(ent + 4);
        uint32_t dOff = rdLe32(ent + 12);

        if (keyTableOff + kOff >= size) continue;
        const char* keyPtr = reinterpret_cast<const char*>(data + keyTableOff + kOff);
        size_t maxKeyLen = size - (keyTableOff + kOff);
        size_t keyLen = 0;
        while (keyLen < maxKeyLen && keyPtr[keyLen] != '\0') ++keyLen;
        std::string key(keyPtr, keyLen);

        if (fmt != 0x0204 && fmt != 0x0004) continue; // UTF-8 string
        if (static_cast<uint64_t>(dataTableOff) + dOff > size) continue;
        size_t avail = size - (dataTableOff + dOff);
        size_t maxValLen = std::min<size_t>(dLen, avail);
        const char* valPtr = reinterpret_cast<const char*>(data + dataTableOff + dOff);
        size_t valLen = 0;
        while (valLen < maxValLen && valPtr[valLen] != '\0') ++valLen;
        std::string val(valPtr, valLen);

        if (key == "DISC_ID") {
            info.discId = normalizeSonyDiscId(val);
        } else if (key == "TITLE") {
            info.title = val;
        } else if (key == "CATEGORY") {
            info.category = val;
        } else if (key == "DISC_VERSION") {
            info.discVersion = val;
        }
    }
    return info;
}

ParamSfoInfo readPspIsoMetadata(const std::string& isoOrCsoPath) {
    ParamSfoInfo info;
    FILE* f = std::fopen(isoOrCsoPath.c_str(), "rb");
    if (!f) return info;

    DiscSectorReader reader(f);
    if (!reader.init()) {
        std::fclose(f);
        return info;
    }

    // Read ISO9660 Primary Volume Descriptor at LBA 16
    uint8_t pvd[2048];
    if (!reader.readSector(16, pvd) ||
        pvd[0] != 1 || std::memcmp(pvd + 1, "CD001", 5) != 0) {
        std::fclose(f);
        return info;
    }

    uint32_t rootLba = rdLe32(pvd + 156 + 2);
    uint32_t rootSize = rdLe32(pvd + 156 + 10);

    uint32_t pspGameLba = 0, pspGameSize = 0;
    if (!findIsoDirEntry(reader, rootLba, rootSize, "PSP_GAME", pspGameLba, pspGameSize)) {
        std::fclose(f);
        return info;
    }

    uint32_t sfoLba = 0, sfoSize = 0;
    if (!findIsoDirEntry(reader, pspGameLba, pspGameSize, "PARAM.SFO", sfoLba, sfoSize)) {
        std::fclose(f);
        return info;
    }

    std::vector<uint8_t> sfoBytes;
    if (sfoSize > 0 && sfoSize <= 256u * 1024u && reader.readBytes(sfoLba, sfoSize, sfoBytes)) {
        info = parseParamSfo(sfoBytes.data(), sfoBytes.size());
    }
    std::fclose(f);
    return info;
}

ParamSfoInfo readPbpMetadata(const std::string& pbpPath) {
    ParamSfoInfo info;
    FILE* f = std::fopen(pbpPath.c_str(), "rb");
    if (!f) return info;

    uint8_t hdr[40];
    if (std::fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        hdr[0] != 0x00 || hdr[1] != 'P' || hdr[2] != 'B' || hdr[3] != 'P') {
        std::fclose(f);
        return info;
    }

    uint32_t sfoOff = rdLe32(hdr + 8);
    uint32_t icon0Off = rdLe32(hdr + 12);
    if (icon0Off <= sfoOff || (icon0Off - sfoOff) > 256u * 1024u) {
        std::fclose(f);
        return info;
    }

    std::vector<uint8_t> sfo(icon0Off - sfoOff);
    if (seek64(f, sfoOff) && std::fread(sfo.data(), 1, sfo.size(), f) == sfo.size()) {
        info = parseParamSfo(sfo.data(), sfo.size());
    }
    std::fclose(f);
    return info;
}

std::vector<std::string> findPspSavedataFolders(const std::string& savedataRoot, const std::string& discId) {
    std::vector<std::string> matches;
    std::string normId = normalizeSonyDiscId(discId);
    if (normId.size() < 6) return matches;

    DIR* d = opendir(savedataRoot.c_str());
    if (!d) return matches;
    struct dirent* ent = nullptr;
    while ((ent = readdir(d)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        std::string upper = toUpperAscii(name);
        if (upper.rfind(normId, 0) != 0) continue;
        std::string full = savedataRoot + "/" + name;
        struct stat st{};
        if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            matches.push_back(name);
        }
    }
    closedir(d);
    std::sort(matches.begin(), matches.end());
    return matches;
}

bool computePspSavedataDigest(
    const std::string& savedataRoot,
    const std::string& discId,
    std::string& outMd5Hex,
    int64_t& outTotalBytes,
    std::string& outNewestMtimeIso
) {
    outMd5Hex.clear();
    outTotalBytes = 0;
    outNewestMtimeIso.clear();

    auto folders = findPspSavedataFolders(savedataRoot, discId);
    if (folders.empty()) return false;

    std::vector<std::string> relFiles;
    for (const auto& folder : folders) {
        collectFilesRecursive(savedataRoot, folder, relFiles);
    }
    if (relFiles.empty()) return false;
    std::sort(relFiles.begin(), relFiles.end());

    Md5Hasher hasher;
    for (const auto& rel : relFiles) {
        std::string full = savedataRoot + "/" + rel;
        FILE* file = std::fopen(full.c_str(), "rb");
        if (!file) return false;
        hasher.update(rel);
        uint8_t sep = 0;
        hasher.update(&sep, 1);
        uint8_t chunk[8192];
        while (size_t n = std::fread(chunk, 1, sizeof(chunk), file)) {
            hasher.update(chunk, n);
            outTotalBytes += static_cast<int64_t>(n);
        }
        bool ok = !std::ferror(file);
        std::fclose(file);
        if (!ok) return false;
        std::string mtime = StorageManager::fileMtimeIso8601Utc(full);
        if (!mtime.empty() && (outNewestMtimeIso.empty() || mtime > outNewestMtimeIso)) {
            outNewestMtimeIso = mtime;
        }
    }
    outMd5Hex = hasher.finalizeHex();
    return true;
}

bool packPspSavedataToZip(
    const std::string& savedataRoot,
    const std::string& discId,
    std::vector<uint8_t>& outZipBytes,
    std::string& errorOut
) {
    outZipBytes.clear();
    auto folders = findPspSavedataFolders(savedataRoot, discId);
    if (folders.empty()) {
        errorOut = "No PSP SAVEDATA folder found for " + discId;
        return false;
    }

    std::vector<std::string> relFiles;
    for (const auto& folder : folders) {
        collectFilesRecursive(savedataRoot, folder, relFiles);
    }
    if (relFiles.empty()) {
        errorOut = "PSP SAVEDATA folder is empty";
        return false;
    }
    std::sort(relFiles.begin(), relFiles.end());

    struct CdRec {
        std::string name;
        uint16_t method = 0;
        uint32_t crc = 0;
        uint32_t compSize = 0;
        uint32_t uncompSize = 0;
        uint32_t localOffset = 0;
    };
    std::vector<CdRec> cd;
    cd.reserve(relFiles.size());

    for (const auto& rel : relFiles) {
        std::string full = savedataRoot + "/" + rel;
        std::vector<uint8_t> raw;
        if (!StorageManager::readFileBytes(full, raw)) continue;

        uint32_t crc = 0;
#ifdef ROMMPSP_HAS_ZLIB
        crc = static_cast<uint32_t>(crc32(0L, Z_NULL, 0));
        if (!raw.empty()) crc = static_cast<uint32_t>(crc32(crc, raw.data(), static_cast<uInt>(raw.size())));
#endif
        uint16_t method = 0; // Store by default; deflate if smaller
        std::vector<uint8_t> payload = raw;
#ifdef ROMMPSP_HAS_ZLIB
        if (raw.size() >= 64) {
            uLongf bound = compressBound(static_cast<uLong>(raw.size()));
            std::vector<uint8_t> defl(bound);
            z_stream zs{};
            if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) == Z_OK) {
                zs.next_in = const_cast<Bytef*>(raw.data());
                zs.avail_in = static_cast<uInt>(raw.size());
                zs.next_out = defl.data();
                zs.avail_out = static_cast<uInt>(defl.size());
                if (deflate(&zs, Z_FINISH) == Z_STREAM_END && zs.total_out < raw.size()) {
                    defl.resize(zs.total_out);
                    payload = std::move(defl);
                    method = 8;
                }
                deflateEnd(&zs);
            }
        }
#endif

        CdRec rec;
        rec.name = rel;
        rec.method = method;
        rec.crc = crc;
        rec.compSize = static_cast<uint32_t>(payload.size());
        rec.uncompSize = static_cast<uint32_t>(raw.size());
        rec.localOffset = static_cast<uint32_t>(outZipBytes.size());

        // Local File Header (30 bytes + name + payload)
        wrLe32(outZipBytes, 0x04034B50u);
        wrLe16(outZipBytes, 20);
        wrLe16(outZipBytes, 0);
        wrLe16(outZipBytes, rec.method);
        wrLe16(outZipBytes, 0);
        wrLe16(outZipBytes, 0);
        wrLe32(outZipBytes, rec.crc);
        wrLe32(outZipBytes, rec.compSize);
        wrLe32(outZipBytes, rec.uncompSize);
        wrLe16(outZipBytes, static_cast<uint16_t>(rec.name.size()));
        wrLe16(outZipBytes, 0);
        outZipBytes.insert(outZipBytes.end(), rec.name.begin(), rec.name.end());
        outZipBytes.insert(outZipBytes.end(), payload.begin(), payload.end());

        cd.push_back(std::move(rec));
    }

    uint32_t cdOffset = static_cast<uint32_t>(outZipBytes.size());
    for (const auto& rec : cd) {
        wrLe32(outZipBytes, 0x02014B50u);
        wrLe16(outZipBytes, 20);
        wrLe16(outZipBytes, 20);
        wrLe16(outZipBytes, 0);
        wrLe16(outZipBytes, rec.method);
        wrLe16(outZipBytes, 0);
        wrLe16(outZipBytes, 0);
        wrLe32(outZipBytes, rec.crc);
        wrLe32(outZipBytes, rec.compSize);
        wrLe32(outZipBytes, rec.uncompSize);
        wrLe16(outZipBytes, static_cast<uint16_t>(rec.name.size()));
        wrLe16(outZipBytes, 0);
        wrLe16(outZipBytes, 0);
        wrLe16(outZipBytes, 0);
        wrLe16(outZipBytes, 0);
        wrLe32(outZipBytes, 0);
        wrLe32(outZipBytes, rec.localOffset);
        outZipBytes.insert(outZipBytes.end(), rec.name.begin(), rec.name.end());
    }
    uint32_t cdSize = static_cast<uint32_t>(outZipBytes.size()) - cdOffset;

    // EOCD (22 bytes)
    wrLe32(outZipBytes, 0x06054B50u);
    wrLe16(outZipBytes, 0);
    wrLe16(outZipBytes, 0);
    wrLe16(outZipBytes, static_cast<uint16_t>(cd.size()));
    wrLe16(outZipBytes, static_cast<uint16_t>(cd.size()));
    wrLe32(outZipBytes, cdSize);
    wrLe32(outZipBytes, cdOffset);
    wrLe16(outZipBytes, 0);
    return true;
}

namespace {

bool isAllByte(const uint8_t* p, size_t len, uint8_t v) {
    for (size_t i = 0; i < len; ++i) {
        if (p[i] != v) return false;
    }
    return true;
}

std::string replaceExt(const std::string& path, const char* newExt) {
    size_t dot = path.rfind('.');
    if (dot == std::string::npos) return path + newExt;
    return path.substr(0, dot) + newExt;
}

void copyWithU8Twiddle(const uint8_t* src, uint8_t* dst, size_t len) {
    // DaedalusX64 Save.cpp loads/saves MEM_SAVE (.sav/.sra/.fla) using i ^ 3 (U8_TWIDDLE)
    // while PIF.cpp reads EEPROM linearly; RetroArch mupen64plus_next stores raw big-endian bytes.
    size_t aligned = len & ~static_cast<size_t>(3u);
    for (size_t i = 0; i < aligned; ++i) {
        dst[i ^ 3u] = src[i];
    }
    for (size_t i = aligned; i < len; ++i) {
        dst[i] = src[i];
    }
}

} // namespace

bool n64UnpackSrmToDaedalus(const uint8_t* srmData, size_t srmSize, const std::string& daedalusSavPath) {
    if (!srmData || srmSize != kN64RetroArchSrmSize) return false;
    // RetroArch mupen64plus_next layout (296,960 bytes = 0x48800):
    //   0x00000 .. +2048    : EEPROM (4kbit=512B or 16kbit=2KB; DaedalusX64 stores 4KB or 16KB in .sav)
    //   0x00800 .. +131072  : 4x Controller Paks (.mpk)
    //   0x20800 .. +32768   : Cartridge SRAM (.sra)
    //   0x28800 .. +131072  : FlashRAM (.fla)
    const uint8_t* eep = srmData + 0x00000;
    const uint8_t* mpk = srmData + 0x00800;
    const uint8_t* sra = srmData + 0x20800;
    const uint8_t* fla = srmData + 0x28800;

    // Preserve existing .sav size if already 16KB, else write 4KB (standard DaedalusX64 EEP4K size)
    int64_t existingSavSz = StorageManager::fileSize(daedalusSavPath);
    size_t savLen = (existingSavSz == 16384) ? 16384u : 4096u;
    std::vector<uint8_t> savBuf(savLen, 0xFF);
    copyWithU8Twiddle(eep, savBuf.data(), 2048);
    if (!StorageManager::writeFileAtomic(daedalusSavPath, savBuf.data(), savBuf.size())) return false;

    if (!isAllByte(mpk, 131072, 0x00) && !isAllByte(mpk, 131072, 0xFF)) {
        StorageManager::writeFileAtomic(replaceExt(daedalusSavPath, ".mpk"), mpk, 131072);
    }
    if (!isAllByte(sra, 32768, 0x00) && !isAllByte(sra, 32768, 0xFF)) {
        std::vector<uint8_t> sraBuf(32768);
        copyWithU8Twiddle(sra, sraBuf.data(), 32768);
        StorageManager::writeFileAtomic(replaceExt(daedalusSavPath, ".sra"), sraBuf.data(), sraBuf.size());
    }
    if (!isAllByte(fla, 131072, 0x00) && !isAllByte(fla, 131072, 0xFF)) {
        std::vector<uint8_t> flaBuf(131072);
        copyWithU8Twiddle(fla, flaBuf.data(), 131072);
        StorageManager::writeFileAtomic(replaceExt(daedalusSavPath, ".fla"), flaBuf.data(), flaBuf.size());
    }
    return true;
}

bool n64PackDaedalusToSrm(const std::string& daedalusSavPath, std::vector<uint8_t>& outSrmBytes) {
    std::vector<uint8_t> eep, mpk, sra, fla;
    bool hasAny = false;
    hasAny |= StorageManager::readFileBytes(daedalusSavPath, eep) && !eep.empty();
    hasAny |= StorageManager::readFileBytes(replaceExt(daedalusSavPath, ".mpk"), mpk) && !mpk.empty();
    hasAny |= StorageManager::readFileBytes(replaceExt(daedalusSavPath, ".sra"), sra) && !sra.empty();
    hasAny |= StorageManager::readFileBytes(replaceExt(daedalusSavPath, ".fla"), fla) && !fla.empty();
    if (!hasAny) return false;

    outSrmBytes.assign(kN64RetroArchSrmSize, 0xFF);
    if (!eep.empty()) copyWithU8Twiddle(eep.data(), outSrmBytes.data() + 0x00000, std::min<size_t>(eep.size(), 2048u));
    if (!mpk.empty()) std::memcpy(outSrmBytes.data() + 0x00800, mpk.data(), std::min<size_t>(mpk.size(), 131072u));
    if (!sra.empty()) copyWithU8Twiddle(sra.data(), outSrmBytes.data() + 0x20800, std::min<size_t>(sra.size(), 32768u));
    if (!fla.empty()) copyWithU8Twiddle(fla.data(), outSrmBytes.data() + 0x28800, std::min<size_t>(fla.size(), 131072u));
    return true;
}

} // namespace rommpsp
