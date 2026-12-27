#include "romm3ds/ncsd_to_cia.hpp"
#include "romm3ds/crypto_utils.hpp"
#include <cstdio>
#include <cstring>

namespace romm3ds {

namespace {

inline uint16_t readLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t readLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline uint64_t readLe64(const uint8_t* p) {
    return static_cast<uint64_t>(readLe32(p)) |
           (static_cast<uint64_t>(readLe32(p + 4)) << 32);
}

inline void writeLe16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}

inline void writeLe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

inline void writeLe64(uint8_t* p, uint64_t v) {
    writeLe32(p, static_cast<uint32_t>(v & 0xFFFFFFFFULL));
    writeLe32(p + 4, static_cast<uint32_t>(v >> 32));
}

inline void writeBe16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[1] = static_cast<uint8_t>(v & 0xFF);
}

inline void writeBe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}

inline void writeBe64(uint8_t* p, uint64_t v) {
    writeBe32(p, static_cast<uint32_t>(v >> 32));
    writeBe32(p + 4, static_cast<uint32_t>(v & 0xFFFFFFFFULL));
}

bool writeAlignedSection(const std::vector<uint8_t>& section, const CiaWriteFn& writeFn) {
    if (section.empty()) return true;
    if (!writeFn(section.data(), section.size())) return false;
    uint64_t padded = align64(section.size());
    if (padded > section.size()) {
        uint8_t zeros[64] = {0};
        if (!writeFn(zeros, static_cast<size_t>(padded - section.size()))) return false;
    }
    return true;
}

// Remove unused buildStandardCertChain helper (certChainSize=0 uses console CTRNAND certs.db,
// or user-dumped 0xA00-byte cert.bin on SD card).
std::vector<uint8_t> buildTicket(uint64_t titleId) {
    std::vector<uint8_t> tik(0x350, 0);
    writeBe32(tik.data() + 0x000, 0x00010004U); // RSA_2048_SHA256
    std::memset(tik.data() + 0x004, 0xA5, 0x100);
    std::memcpy(tik.data() + 0x140, "Root-CA00000003-XS0000000c", 26);
    tik[0x1BC] = 0x01; // Ticket format version 1
    std::memset(tik.data() + 0x1BF, 0x5A, 16); // Non-zero placeholder title key (contents are unencrypted)
    writeBe64(tik.data() + 0x1D0, 0x0004000000000001ULL ^ titleId); // Non-zero Ticket ID
    writeBe64(tik.data() + 0x1DC, titleId);
    tik[0x1F1] = 0x00; // Common key index 0

    // Content index data header (offset 0x2A4, 0x28 bytes, standard V1 block enabling indices 0..1023)
    static const uint8_t kContentIndexHeader[0x28] = {
        0x00, 0x01, 0x00, 0x14, 0x00, 0x00, 0x00, 0xAC,
        0x00, 0x00, 0x00, 0x14, 0x00, 0x01, 0x00, 0x14,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x28,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x84,
        0x00, 0x00, 0x00, 0x84, 0x00, 0x03, 0x00, 0x00
    };
    std::memcpy(tik.data() + 0x2A4, kContentIndexHeader, sizeof(kContentIndexHeader));
    // 0x2CC..0x2CF: index_offset = 0x00000000 (BE32, covers indices starting at 0!)
    // 0x2D0..0x34F: 0x80-byte bitmask marking content indices 0..1023 accessible
    std::memset(tik.data() + 0x2D0, 0xFF, 0x80);
    return tik;
}

} // namespace

NcsdHeaderInfo parseNcsdHeader(const uint8_t* data, size_t len) {
    NcsdHeaderInfo info;
    if (!data || len < 0x200) {
        info.errorMessage = "NCSD header buffer too small (< 0x200 bytes)";
        return info;
    }
    if (std::memcmp(data + 0x100, "NCSD", 4) != 0) {
        info.errorMessage = "Invalid NCSD magic (not a .3ds cartridge image)";
        return info;
    }

    // Media unit size is 0x200 << flags[6] (valid 3DS shifts are 0..3; cap safely at 12 to prevent overflow)
    uint8_t sizeShift = data[0x188 + 6];
    if (sizeShift > 12) {
        info.errorMessage = "Invalid NCSD media unit size shift";
        return info;
    }
    uint64_t mediaUnit = 0x200ULL << sizeShift;
    constexpr uint64_t kMaxValidOffset = static_cast<uint64_t>(INT64_MAX);

    uint32_t mediaSizeUnits = readLe32(data + 0x104);
    if (mediaSizeUnits > kMaxValidOffset / mediaUnit) {
        info.errorMessage = "NCSD total media size overflow";
        return info;
    }
    info.totalMediaSizeBytes = static_cast<uint64_t>(mediaSizeUnits) * mediaUnit;
    info.titleId = readLe64(data + 0x108);

    // Include only game partitions 0 (Main CXI), 1 (Manual CFA), 2 (DLP Child CFA).
    // Intentionally skip partitions 6 & 7 (New3DS/Old3DS system firmware update partitions).
    for (uint8_t i = 0; i < 3; ++i) {
        uint32_t offUnits = readLe32(data + 0x120 + i * 8);
        uint32_t szUnits = readLe32(data + 0x120 + i * 8 + 4);
        if (szUnits == 0) continue;

        if (offUnits > kMaxValidOffset / mediaUnit || szUnits > kMaxValidOffset / mediaUnit) {
            info.errorMessage = "NCSD partition offset/size overflow";
            return info;
        }
        uint64_t byteOffset = static_cast<uint64_t>(offUnits) * mediaUnit;
        uint64_t byteSize = static_cast<uint64_t>(szUnits) * mediaUnit;
        if (byteOffset > kMaxValidOffset - byteSize) {
            info.errorMessage = "NCSD partition range exceeds 64-bit limit";
            return info;
        }

        NcsdPartitionInfo part;
        part.index = i;
        part.byteOffset = byteOffset;
        part.byteSize = byteSize;
        part.contentId = i;
        info.gamePartitions.push_back(std::move(part));
    }

    if (info.gamePartitions.empty() || info.gamePartitions[0].index != 0) {
        info.errorMessage = "NCSD image missing main executable partition 0";
        return info;
    }

    info.valid = true;
    return info;
}

bool inspectNcchHeader(const uint8_t* data, size_t len, NcsdPartitionInfo& part, std::string& errorOut) {
    if (!data || len < 0x200) {
        errorOut = "NCCH header buffer too small";
        return false;
    }
    if (std::memcmp(data + 0x100, "NCCH", 4) != 0) {
        errorOut = "Invalid NCCH partition magic";
        return false;
    }

    char prod[17] = {0};
    std::memcpy(prod, data + 0x150, 16);
    part.productCode = std::string(prod);

    // NCCH flags at 0x188..0x18F; bit 2 of flags[7] (0x04) indicates NoCrypto (decrypted)
    uint8_t flags7 = data[0x188 + 7];
    part.isDecrypted = (flags7 & 0x04) != 0;

    // For Partition 0 (CXI), ExHeader immediately follows the 0x200-byte NCCH header
    uint32_t exHeaderSize = readLe32(data + 0x180);
    if (part.index == 0 && exHeaderSize > 0 && len >= 0x200 + 0x1C8) {
        const uint8_t* exHdr = data + 0x200;
        // SystemControlInfo -> SystemInfo -> SaveDataSize is at ExHeader offset 0x1C0 (u64 LE; low u32 in TMD)
        part.saveDataSize = readLe32(exHdr + 0x1C0);
        // Dependency list (48 x u64 Title IDs = 0x180 bytes) is at ExHeader offset 0x040..0x1BF (NOT 0x200 ACI!)
        std::memcpy(part.dependencyList.data(), exHdr + 0x040, 0x180);
        part.hasDependencyList = true;
    }

    return true;
}

bool patchNcchForSdCia(uint8_t* ncchData, size_t len) {
    if (!ncchData || len < 0x600) return false;
    if (std::memcmp(ncchData + 0x100, "NCCH", 4) != 0) return false;
    uint32_t exHeaderSize = readLe32(ncchData + 0x180);
    uint8_t flags7 = ncchData[0x188 + 7];
    if (exHeaderSize == 0 || (flags7 & 0x04) == 0) return false; // Must be decrypted CXI with ExHeader

    // Set SCI.Flags bit 1 (SDApplication = 1) at ExHeader offset 0x0D (NCCH offset 0x20D)
    uint8_t* exHdr = ncchData + 0x200;
    exHdr[0x0D] |= 0x02;

    // Recompute SHA-256 of first 0x400 bytes of ExHeader and store at NCCH + 0x160
    auto exHash = Sha256Hasher::hash(exHdr, 0x400);
    std::memcpy(ncchData + 0x160, exHash.data(), 32);
    return true;
}

bool extractSmdhFromNcchFile(const std::string& filePath, uint64_t partOffset, std::vector<uint8_t>& outSmdh) {
    outSmdh.clear();
    FILE* f = std::fopen(filePath.c_str(), "rb");
    if (!f) return false;

    uint8_t ncchHdr[0x200];
    if (fseeko(f, static_cast<off_t>(partOffset), SEEK_SET) != 0 ||
        std::fread(ncchHdr, 1, sizeof(ncchHdr), f) != sizeof(ncchHdr) ||
        std::memcmp(ncchHdr + 0x100, "NCCH", 4) != 0) {
        std::fclose(f);
        return false;
    }

    uint8_t unitShift = ncchHdr[0x188 + 6];
    uint64_t mediaUnit = 0x200ULL << (unitShift & 0x1F);
    uint32_t exefsOffUnits = readLe32(ncchHdr + 0x1A0);
    uint32_t exefsSzUnits  = readLe32(ncchHdr + 0x1A4);
    if (exefsOffUnits == 0 || exefsSzUnits == 0) {
        std::fclose(f);
        return false;
    }

    uint64_t exefsBase = partOffset + static_cast<uint64_t>(exefsOffUnits) * mediaUnit;
    uint8_t exefsHdr[0x200];
    if (fseeko(f, static_cast<off_t>(exefsBase), SEEK_SET) != 0 ||
        std::fread(exefsHdr, 1, sizeof(exefsHdr), f) != sizeof(exefsHdr)) {
        std::fclose(f);
        return false;
    }

    for (int i = 0; i < 10; ++i) {
        const uint8_t* ent = exefsHdr + i * 16;
        if (std::memcmp(ent, "icon\0\0\0\0", 8) == 0) {
            uint32_t relOff = readLe32(ent + 8);
            uint32_t sz = readLe32(ent + 12);
            if (sz == 0x36C0) {
                std::vector<uint8_t> smdh(0x36C0);
                if (fseeko(f, static_cast<off_t>(exefsBase + 0x200 + relOff), SEEK_SET) == 0 &&
                    std::fread(smdh.data(), 1, smdh.size(), f) == smdh.size() &&
                    std::memcmp(smdh.data(), "SMDH", 4) == 0) {
                    outSmdh = std::move(smdh);
                    std::fclose(f);
                    return true;
                }
            }
            break;
        }
    }

    std::fclose(f);
    return false;
}

bool buildCiaMetadata(
    const NcsdHeaderInfo& info,
    CiaMetadataPackage& outPkg,
    std::string& errorOut,
    const std::vector<uint8_t>* customCertChain
) {
    if (!info.valid || info.gamePartitions.empty()) {
        errorOut = "Invalid NCSD header info";
        return false;
    }

    uint64_t totalContent = 0;
    for (const auto& p : info.gamePartitions) {
        if (!p.isDecrypted) {
            errorOut = "Encrypted .3ds ROM detected — RomMulus 3DS installer requires decrypted .3ds or .cia files";
            return false;
        }
        if (!p.hasHash) {
            errorOut = "Partition SHA-256 hash not computed";
            return false;
        }
        if (p.byteSize > UINT64_MAX - totalContent) {
            errorOut = "CIA total content size overflow";
            return false;
        }
        totalContent += p.byteSize;
    }

    if (customCertChain && !customCertChain->empty()) {
        outPkg.certChain = *customCertChain;
    } else {
        // Leave certChain empty (certChainSize = 0) so AM skips CIA cert import
        // and resolves CA00000003 / XS0000000c / CP0000000b from CTRNAND certs.db!
        outPkg.certChain.clear();
    }
    outPkg.ticket = buildTicket(info.titleId);

    // Build TMD: 0x140 sig + 0xC4 header + 0x900 (64 content info records) + 0x30 * N chunk records
    const size_t nParts = info.gamePartitions.size();
    const size_t tmdSize = 0xB04 + nParts * 0x30;
    outPkg.tmd.assign(tmdSize, 0);
    uint8_t* tmd = outPkg.tmd.data();

    writeBe32(tmd + 0x000, 0x00010004U); // RSA_2048_SHA256
    std::memset(tmd + 0x004, 0x5A, 0x100);
    std::memcpy(tmd + 0x140, "Root-CA00000003-CP0000000b", 26);
    tmd[0x180] = 0x01; // Version
    writeBe64(tmd + 0x18C, info.titleId);
    writeBe32(tmd + 0x194, 0x00000040U); // Title type: CTR
    writeLe32(tmd + 0x19A, info.gamePartitions[0].saveDataSize); // SaveDataSize (little-endian!)
    writeBe16(tmd + 0x1DE, static_cast<uint16_t>(nParts));

    // Content chunk records at 0xB04
    for (size_t i = 0; i < nParts; ++i) {
        const auto& p = info.gamePartitions[i];
        uint8_t* rec = tmd + 0xB04 + i * 0x30;
        writeBe32(rec + 0x00, p.contentId);
        writeBe16(rec + 0x04, static_cast<uint16_t>(p.index));
        writeBe16(rec + 0x06, 0x0000); // Type 0x0000 = unencrypted NCCH!
        writeBe64(rec + 0x08, p.byteSize);
        std::memcpy(rec + 0x10, p.sha256.data(), 32);
    }

    // Content Info Record 0 (at 0x204): covers all N content chunk records
    writeBe16(tmd + 0x204, 0);
    writeBe16(tmd + 0x206, static_cast<uint16_t>(nParts));
    auto chunkHash = Sha256Hasher::hash(tmd + 0xB04, nParts * 0x30);
    std::memcpy(tmd + 0x208, chunkHash.data(), 32);

    // SHA-256 of all 64 Content Info Records (0x900 bytes at 0x204) stored at 0x1E4
    auto infoHash = Sha256Hasher::hash(tmd + 0x204, 0x900);
    std::memcpy(tmd + 0x1E4, infoHash.data(), 32);

    // Optional CIA Meta (0x3AC0 bytes: 0x180 dependency list + 0x280 reserved/coreVersion + 0x36C0 SMDH)
    outPkg.meta.clear();
    if (info.gamePartitions[0].hasDependencyList || !info.gamePartitions[0].smdhIcon.empty()) {
        outPkg.meta.assign(0x3AC0, 0);
        if (info.gamePartitions[0].hasDependencyList) {
            std::memcpy(outPkg.meta.data(), info.gamePartitions[0].dependencyList.data(), 0x180);
        }
        if (info.gamePartitions[0].smdhIcon.size() == 0x36C0) {
            std::memcpy(outPkg.meta.data() + 0x400, info.gamePartitions[0].smdhIcon.data(), 0x36C0);
        }
    }

    // Build 0x2020-byte CIA Header
    outPkg.ciaHeader.assign(0x2020, 0);
    uint8_t* hdr = outPkg.ciaHeader.data();
    writeLe32(hdr + 0x0000, 0x2020U);
    writeLe16(hdr + 0x0004, 0); // Type
    writeLe16(hdr + 0x0006, 0); // Version
    writeLe32(hdr + 0x0008, static_cast<uint32_t>(outPkg.certChain.size()));
    writeLe32(hdr + 0x000C, static_cast<uint32_t>(outPkg.ticket.size()));
    writeLe32(hdr + 0x0010, static_cast<uint32_t>(outPkg.tmd.size()));
    writeLe32(hdr + 0x0014, static_cast<uint32_t>(outPkg.meta.size()));
    writeLe64(hdr + 0x0018, totalContent);

    // Content index bitmask at 0x0020 (big-endian bit ordering within each byte)
    for (const auto& p : info.gamePartitions) {
        size_t byteIdx = p.index / 8;
        uint8_t bitMask = static_cast<uint8_t>(0x80U >> (p.index % 8));
        hdr[0x0020 + byteIdx] |= bitMask;
    }

    outPkg.totalContentSize = totalContent;
    outPkg.totalCiaSize =
        align64(outPkg.ciaHeader.size()) +
        align64(outPkg.certChain.size()) +
        align64(outPkg.ticket.size()) +
        align64(outPkg.tmd.size()) +
        align64(totalContent) +
        outPkg.meta.size();

    return true;
}

bool streamSynthesizedCia(
    const NcsdHeaderInfo& info,
    const CiaMetadataPackage& pkg,
    const CiaWriteFn& writeFn,
    const PartitionStreamFn& streamPartitionFn,
    std::string& errorOut
) {
    if (!writeAlignedSection(pkg.ciaHeader, writeFn)) {
        errorOut = "Failed writing CIA header";
        return false;
    }
    if (!writeAlignedSection(pkg.certChain, writeFn)) {
        errorOut = "Failed writing CIA certificate chain";
        return false;
    }
    if (!writeAlignedSection(pkg.ticket, writeFn)) {
        errorOut = "Failed writing CIA ticket";
        return false;
    }
    if (!writeAlignedSection(pkg.tmd, writeFn)) {
        errorOut = "Failed writing CIA TMD";
        return false;
    }

    uint64_t contentWritten = 0;
    for (const auto& part : info.gamePartitions) {
        uint64_t partBytes = 0;
        CiaWriteFn countedSink = [&](const uint8_t* data, size_t len) -> bool {
            partBytes += len;
            return writeFn(data, len);
        };
        if (!streamPartitionFn(part, countedSink)) {
            errorOut = "Failed streaming NCCH partition " + std::to_string(part.index);
            return false;
        }
        if (partBytes != part.byteSize) {
            errorOut = "NCCH partition size mismatch";
            return false;
        }
        contentWritten += partBytes;
    }

    uint64_t paddedContent = align64(contentWritten);
    if (paddedContent > contentWritten) {
        uint8_t zeros[64] = {0};
        if (!writeFn(zeros, static_cast<size_t>(paddedContent - contentWritten))) {
            errorOut = "Failed writing CIA content alignment padding";
            return false;
        }
    }

    if (!pkg.meta.empty()) {
        if (!writeFn(pkg.meta.data(), pkg.meta.size())) {
            errorOut = "Failed writing CIA meta section";
            return false;
        }
    }

    return true;
}

bool looksLikeCiaHeader(const uint8_t* data, size_t len) {
    if (!data || len < 0x20) return false;
    uint32_t hdrSize = readLe32(data + 0x00);
    uint32_t certSize = readLe32(data + 0x08);
    uint32_t tikSize = readLe32(data + 0x0C);
    uint32_t tmdSize = readLe32(data + 0x10);
    uint64_t contentSize = readLe64(data + 0x18);
    return hdrSize == 0x2020 && (certSize == 0 || certSize == 0xA00) && tikSize >= 0x350 && tmdSize >= 0xB04 && contentSize > 0;
}

} // namespace romm3ds
