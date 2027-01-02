#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace romm {

constexpr size_t kMgbaStableSaveRamSize = 128 * 1024;
constexpr size_t kMupen64SaveRamSize = 296960;           // sizeof(save_memory_data) = 0x48800
constexpr size_t kMupen64EepromOffset = 0x00000;
constexpr size_t kMupen64Eeprom4kSize = 512;
constexpr size_t kMupen64Eeprom16kSize = 2048;
constexpr size_t kMupen64MempakOffset = 0x00800;
constexpr size_t kMupen64MempakSingleSize = 32 * 1024;
constexpr size_t kMupen64SramOffset = 0x20800;
constexpr size_t kMupen64SramSize = 32 * 1024;
constexpr size_t kMupen64FlashramOffset = 0x28800;
constexpr size_t kMupen64FlashramSize = 128 * 1024;

enum class SaveRamCoreKind {
    kGeneric,
    kMgba,
    kGambatte,
    kSnes9x,
    kMupen64PlusNext,
};

inline bool isLegacyMgbaSaveRamSize(size_t size) {
    switch (size) {
        case 512:
        case 8 * 1024:
        case 32 * 1024:
        case 64 * 1024:
        case kMgbaStableSaveRamSize:
            return true;
        default:
            return false;
    }
}

inline bool isMgbaRtcTrailerSaveSize(size_t size) {
    return size == (64 * 1024 + 16) || size == (kMgbaStableSaveRamSize + 16);
}

inline bool isGbRtcTrailerBytes(size_t diff) {
    return diff == 44 || diff == 48;
}

inline bool isSnesRtcTrailerBytes(size_t diff) {
    return diff == 20 || diff == 44 || diff == 48;
}

inline bool isMupen64StandaloneSaveSize(size_t size) {
    return size == kMupen64Eeprom4kSize ||
           size == kMupen64Eeprom16kSize ||
           size == kMupen64SramSize ||
           size == kMupen64FlashramSize;
}

inline bool looksLikeN64Mempak(const std::vector<uint8_t>& image) {
    if (image.size() != kMupen64MempakSingleSize) return false;
    // Standard N64 Controller Pak stores three identical 32-byte ID blocks at
    // 0x20, 0x60, and 0x80 with device bit 0x01 at byte +0x19 (format_mempak).
    return std::memcmp(image.data() + 0x20, image.data() + 0x60, 0x20) == 0 &&
           std::memcmp(image.data() + 0x20, image.data() + 0x80, 0x20) == 0 &&
           image[0x20 + 0x19] == 0x01;
}

inline bool isCompatibleSaveRamImageSize(SaveRamCoreKind kind,
                                         size_t expectedSize,
                                         size_t actualSize) {
    if (expectedSize == 0 || actualSize == 0) return false;
    if (actualSize == expectedSize) return true;
    switch (kind) {
        case SaveRamCoreKind::kMgba:
            return expectedSize == kMgbaStableSaveRamSize &&
                   (isLegacyMgbaSaveRamSize(actualSize) || isMgbaRtcTrailerSaveSize(actualSize));
        case SaveRamCoreKind::kGambatte:
            return actualSize > expectedSize && isGbRtcTrailerBytes(actualSize - expectedSize);
        case SaveRamCoreKind::kSnes9x:
            return actualSize > expectedSize && isSnesRtcTrailerBytes(actualSize - expectedSize);
        case SaveRamCoreKind::kMupen64PlusNext:
            return expectedSize == kMupen64SaveRamSize &&
                   isMupen64StandaloneSaveSize(actualSize);
        case SaveRamCoreKind::kGeneric:
        default:
            return false;
    }
}

inline bool isCompatibleSaveRamImageSize(bool isMgba, size_t expectedSize, size_t actualSize) {
    return isCompatibleSaveRamImageSize(
        isMgba ? SaveRamCoreKind::kMgba : SaveRamCoreKind::kGeneric,
        expectedSize,
        actualSize);
}

/**
 * Applies [source] onto an already-allocated [target] buffer of length [expectedSize].
 * Preserves untouched regions of [target] when importing a standalone N64 sub-region
 * (.eep / .sra / .mpk / .fla) into Mupen64Plus-Next's combined save_memory_data struct.
 */
inline bool applySaveRamImageToBuffer(SaveRamCoreKind kind,
                                      uint8_t* target,
                                      size_t expectedSize,
                                      const std::vector<uint8_t>& source) {
    if (target == nullptr || !isCompatibleSaveRamImageSize(kind, expectedSize, source.size())) {
        return false;
    }
    if (source.size() == expectedSize) {
        std::memcpy(target, source.data(), expectedSize);
        return true;
    }
    switch (kind) {
        case SaveRamCoreKind::kMgba: {
            const size_t copyLen = isMgbaRtcTrailerSaveSize(source.size())
                                       ? (source.size() - 16)
                                       : source.size();
            std::memset(target, 0xFF, expectedSize);
            std::memcpy(target, source.data(), std::min(copyLen, expectedSize));
            return true;
        }
        case SaveRamCoreKind::kGambatte:
        case SaveRamCoreKind::kSnes9x:
            std::memcpy(target, source.data(), expectedSize);
            return true;
        case SaveRamCoreKind::kMupen64PlusNext:
            if (source.size() == kMupen64Eeprom4kSize || source.size() == kMupen64Eeprom16kSize) {
                std::memcpy(target + kMupen64EepromOffset, source.data(), source.size());
                return true;
            }
            if (source.size() == kMupen64SramSize) {
                const size_t offset = looksLikeN64Mempak(source) ? kMupen64MempakOffset
                                                                 : kMupen64SramOffset;
                std::memcpy(target + offset, source.data(), source.size());
                return true;
            }
            if (source.size() == kMupen64FlashramSize) {
                std::memcpy(target + kMupen64FlashramOffset, source.data(), source.size());
                return true;
            }
            return false;
        case SaveRamCoreKind::kGeneric:
        default:
            return false;
    }
}

inline bool expandSaveRamImageForRestore(bool isMgba,
                                         size_t expectedSize,
                                         const std::vector<uint8_t>& source,
                                         std::vector<uint8_t>& destination) {
    const SaveRamCoreKind kind = isMgba ? SaveRamCoreKind::kMgba : SaveRamCoreKind::kGeneric;
    if (!isCompatibleSaveRamImageSize(kind, expectedSize, source.size())) return false;
    destination.assign(expectedSize, isMgba ? 0xFF : 0);
    return applySaveRamImageToBuffer(kind, destination.data(), expectedSize, source);
}

}  // namespace romm
