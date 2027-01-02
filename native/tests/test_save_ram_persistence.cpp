#include "save_ram_persistence.h"
#include "romm_test.h"

#include <vector>

namespace {

void testMgbaLegacySizesAreAcceptedAndExpanded() {
    for (const size_t legacySize : {size_t{512}, size_t{8192}, size_t{32768}, size_t{65536}}) {
        std::vector<uint8_t> source(legacySize, 0x42);
        std::vector<uint8_t> expanded;
        CHECK(romm::expandSaveRamImageForRestore(
            true, romm::kMgbaStableSaveRamSize, source, expanded));
        CHECK_EQ(expanded.size(), romm::kMgbaStableSaveRamSize);
        CHECK_EQ(expanded.front(), uint8_t{0x42});
        CHECK_EQ(expanded[legacySize - 1], uint8_t{0x42});
        CHECK_EQ(expanded[legacySize], uint8_t{0xFF});
    }
}

void testMgbaRejectsUnknownSizes() {
    CHECK(!romm::isCompatibleSaveRamImageSize(
        true, romm::kMgbaStableSaveRamSize, 12345));
}

void testOtherCoresRemainExact() {
    CHECK(romm::isCompatibleSaveRamImageSize(false, 32768, 32768));
    CHECK(!romm::isCompatibleSaveRamImageSize(false, 32768, 8192));
}

void testNintendoCrossEmulatorFormats() {
    // mGBA 16-byte RTC trailer stripped and padded to 128 KiB.
    {
        std::vector<uint8_t> gbaRtc(65536 + 16, 0x33);
        gbaRtc.back() = 0xAA;
        std::vector<uint8_t> target(romm::kMgbaStableSaveRamSize, 0x00);
        CHECK(romm::applySaveRamImageToBuffer(
            romm::SaveRamCoreKind::kMgba, target.data(), target.size(), gbaRtc));
        CHECK_EQ(target[0], uint8_t{0x33});
        CHECK_EQ(target[65535], uint8_t{0x33});
        CHECK_EQ(target[65536], uint8_t{0xFF});
    }

    // Gambatte 44/48-byte RTC trailers accepted and stripped to cartridge SRAM.
    for (const size_t trailer : {size_t{44}, size_t{48}}) {
        std::vector<uint8_t> gbSave(32768 + trailer, 0x55);
        std::vector<uint8_t> target(32768, 0x00);
        CHECK(romm::applySaveRamImageToBuffer(
            romm::SaveRamCoreKind::kGambatte, target.data(), target.size(), gbSave));
        CHECK_EQ(target.front(), uint8_t{0x55});
        CHECK_EQ(target.back(), uint8_t{0x55});
    }
    CHECK(!romm::isCompatibleSaveRamImageSize(romm::SaveRamCoreKind::kGambatte, 32768, 32768 + 12));

    // Snes9x 20-byte S-RTC trailer accepted.
    {
        std::vector<uint8_t> snesSave(8192 + 20, 0x77);
        std::vector<uint8_t> target(8192, 0x00);
        CHECK(romm::applySaveRamImageToBuffer(
            romm::SaveRamCoreKind::kSnes9x, target.data(), target.size(), snesSave));
        CHECK_EQ(target[8191], uint8_t{0x77});
    }

    // Mupen64Plus-Next standalone .eep (512B), .sra (32KiB), .fla (128KiB) overlay without wiping other regions.
    {
        std::vector<uint8_t> target(romm::kMupen64SaveRamSize, 0xEE);
        std::vector<uint8_t> eep(512, 0x11);
        CHECK(romm::applySaveRamImageToBuffer(
            romm::SaveRamCoreKind::kMupen64PlusNext, target.data(), target.size(), eep));
        CHECK_EQ(target[0], uint8_t{0x11});
        CHECK_EQ(target[511], uint8_t{0x11});
        CHECK_EQ(target[512], uint8_t{0xEE});
        CHECK_EQ(target[romm::kMupen64SramOffset], uint8_t{0xEE});

        std::vector<uint8_t> sra(32768, 0x22);
        CHECK(romm::applySaveRamImageToBuffer(
            romm::SaveRamCoreKind::kMupen64PlusNext, target.data(), target.size(), sra));
        CHECK_EQ(target[romm::kMupen64SramOffset], uint8_t{0x22});
        CHECK_EQ(target[0], uint8_t{0x11});

        std::vector<uint8_t> fla(131072, 0x33);
        CHECK(romm::applySaveRamImageToBuffer(
            romm::SaveRamCoreKind::kMupen64PlusNext, target.data(), target.size(), fla));
        CHECK_EQ(target[romm::kMupen64FlashramOffset], uint8_t{0x33});
        CHECK_EQ(target[romm::kMupen64SramOffset], uint8_t{0x22});
    }
}

}  // namespace

int main() {
    testMgbaLegacySizesAreAcceptedAndExpanded();
    testMgbaRejectsUnknownSizes();
    testOtherCoresRemainExact();
    testNintendoCrossEmulatorFormats();
    return rommtest::finish("test_save_ram_persistence");
}
