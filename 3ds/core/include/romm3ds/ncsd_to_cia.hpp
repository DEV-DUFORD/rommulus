#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace romm3ds {

// Parses a Nintendo 3DS NCSD/CCI (.3ds) container and synthesizes a valid
// installable CIA header + cert chain + fake-signed ticket + TMD + meta
// for decrypted (.3ds NoCrypto) images, suitable for direct AM_StartCiaInstall.

struct NcsdPartitionInfo {
    uint8_t index = 0;        // 0 = Main CXI, 1 = Manual CFA, 2 = DLP Child CFA
    uint64_t byteOffset = 0;  // Offset in the .3ds file
    uint64_t byteSize = 0;    // Size in bytes
    uint32_t contentId = 0;
    std::array<uint8_t, 32> sha256{};
    bool hasHash = false;
    bool isDecrypted = false;
    uint32_t saveDataSize = 0; // From CXI ExHeader (Partition 0)
    std::string productCode;
    std::array<uint8_t, 0x180> dependencyList{}; // From CXI ExHeader offset 0x200
    bool hasDependencyList = false;
    std::vector<uint8_t> smdhIcon; // Optional 0x36C0-byte SMDH from ExeFS "icon"
};

struct NcsdHeaderInfo {
    bool valid = false;
    uint64_t titleId = 0;
    uint64_t totalMediaSizeBytes = 0;
    std::vector<NcsdPartitionInfo> gamePartitions; // Only active game partitions (0, 1, 2; skips 6/7 update!)
    std::string errorMessage;
};

struct CiaMetadataPackage {
    std::vector<uint8_t> ciaHeader;    // 0x2020 bytes (+ 64-byte aligned)
    std::vector<uint8_t> certChain;    // 0x0A00 bytes
    std::vector<uint8_t> ticket;       // 0x0350 bytes
    std::vector<uint8_t> tmd;          // 0x0B04 + 0x30 * N bytes
    std::vector<uint8_t> meta;         // 0x3AC0 bytes (optional, non-empty if SMDH/deps present)
    uint64_t totalContentSize = 0;
    uint64_t totalCiaSize = 0;
};

// Parse NCSD header (needs at least first 0x200 bytes of a .3ds file)
NcsdHeaderInfo parseNcsdHeader(const uint8_t* data, size_t len);

// Inspect an NCCH partition header (at least 0x200 bytes; 0x800 bytes to also parse ExHeader saveDataSize & deps)
bool inspectNcchHeader(const uint8_t* data, size_t len, NcsdPartitionInfo& part, std::string& errorOut);

// Patch a decrypted Partition 0 (CXI) NCCH+ExHeader buffer (>= 0x600 bytes) for SD-installed CIA execution:
// sets ExHeader SCI.Flags bit 1 (SDApplication = 1) and recomputes the 32-byte ExHeader SHA-256 at NCCH+0x160.
bool patchNcchForSdCia(uint8_t* ncchData, size_t len);

// Locate the ExeFS "icon" (0x36C0-byte SMDH) inside a decrypted Partition 0 NCCH file at `partOffset`.
bool extractSmdhFromNcchFile(const std::string& filePath, uint64_t partOffset, std::vector<uint8_t>& outSmdh);

// Align size up to 64-byte CIA section boundary
inline uint64_t align64(uint64_t n) {
    return (n + 63ULL) & ~63ULL;
}

// Build complete CIA Header, optional Cert Chain (empty => certChainSize=0 so AM uses CTRNAND certs.db),
// Ticket, TMD, and Meta for the given NCSD + hashed partitions.
// All partitions in `info.gamePartitions` must have `hasHash == true` and `isDecrypted == true`.
bool buildCiaMetadata(
    const NcsdHeaderInfo& info,
    CiaMetadataPackage& outPkg,
    std::string& errorOut,
    const std::vector<uint8_t>* customCertChain = nullptr
);

// Stream-write the entire CIA (header + padded certs + padded ticket + padded tmd + content + meta)
// using a writer callback `writeFn(bytes, len)` and partition reader callback.
using CiaWriteFn = std::function<bool(const uint8_t* data, size_t len)>;
using PartitionStreamFn = std::function<bool(const NcsdPartitionInfo& part, const CiaWriteFn& sink)>;

bool streamSynthesizedCia(
    const NcsdHeaderInfo& info,
    const CiaMetadataPackage& pkg,
    const CiaWriteFn& writeFn,
    const PartitionStreamFn& streamPartitionFn,
    std::string& errorOut
);

// Check if raw bytes look like a valid CIA file header (headerSize == 0x2020, certSize == 0xA00, ticketSize >= 0x350)
bool looksLikeCiaHeader(const uint8_t* data, size_t len);

} // namespace romm3ds
