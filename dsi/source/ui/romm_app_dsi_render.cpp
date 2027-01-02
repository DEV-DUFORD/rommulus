#include "romm_app_dsi.hpp"
#include "../stream/transport.hpp"

#include <algorithm>
#include <cstdio>
#include <nds.h>

namespace rommdsi {

namespace {
constexpr int kVisibleListRows = 6;
constexpr int kTabBarHeight = 24;
constexpr int kTabBarY = FbCanvas::kHeight - kTabBarHeight;

std::string shortPlatformTag(const std::string& rawSlug) {
    std::string s = EmulatorRegistry::canonicalSystemSlug(rawSlug);
    if (s == "nds") return "NDS";
    if (s == "gba") return "GBA";
    if (s == "gb")  return "GB";
    if (s == "gbc") return "GBC";
    if (s == "nes") return "NES";
    if (s == "fds") return "FDS";
    if (s == "snes") return "SNES";
    if (s == "genesis") return "MD";
    if (s == "sms") return "SMS";
    if (s == "gamegear") return "GG";
    if (s == "sg-1000") return "SG1K";
    if (s == "tg16") return "TG16";
    if (s == "wonderswan") return "WS";
    if (s == "ngp") return "NGP";
    if (s == "atari2600") return "A26";
    if (s == "atari5200") return "A52";
    if (s == "atari7800") return "A78";
    if (s == "colecovision") return "COL";
    if (s == "intellivision") return "INTV";
    if (s == "pokemini") return "MINI";
    std::string up = s;
    for (char& c : up) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return up.size() > 6 ? up.substr(0, 6) : up;
}
} // namespace

void RommAppDSi::renderFrame() {
    renderTopScreen();
    renderBottomScreen();

    // Present both 256x192 ABGR1555 buffers to VRAM via DMA
    topHud_.presentToVram(bgGetGfxPtr(topHudBg_));
    bottomFb_.presentToVram(bgGetGfxPtr(bottomBg_));
}

void RommAppDSi::renderTopScreen() {
    const RommPalette pal = paletteForTheme(settings_.theme);
    topHud_.fillVerticalGradient(0, 18, 256, 174, pal.stageHi, pal.stageLo);

    // 1. Top Status Bar (solid themed header at y = 0..17)
    renderTopStatusBar(pal);

    // Helper: draw framed 90x120 coverSmall card on left + crisp uncluttered metadata & filename panel on right!
    auto drawCoverShowcase = [&](
        const std::string& coverUrl,
        const std::string& title,
        const std::string& fileName,
        const std::string& platformSlug,
        const std::string& sizeAndYear,
        bool onSd
    ) {
        constexpr int cardX = 8, cardY = 28, cardW = 92, cardH = 122;
        topHud_.fillRect(cardX + 3, cardY + 3, cardW, cardH, pal.nightHi);
        topHud_.fillRoundedRect(cardX, cardY, cardW, cardH, pal.ink);
        topHud_.drawRectBorder(cardX, cardY, cardW, cardH, pal.romm400);

        const std::string tag = shortPlatformTag(platformSlug);
        const CoverBitmap* bmp = texCache_.getCover(coverUrl);
        if (bmp && bmp->valid()) {
            int bx = cardX + (cardW - bmp->width) / 2;
            int by = cardY + (cardH - bmp->height) / 2;
            topHud_.blitRgb15(bx, by, bmp->width, bmp->height, bmp->pixels.data());
        } else {
            ColorRGBA sp = spineColorForPlatform(platformSlug);
            topHud_.fillRect(cardX + 4, cardY + 4, cardW - 8, 12, sp);
            topHud_.drawTextCentered(cardX + cardW / 2, cardY + 6, ColorRGBA(255, 255, 255), tag, 1, cardW - 12);
            topHud_.drawTextWrapped(cardX + 6, cardY + 32, cardW - 12, 6, 10, pal.textSecondary, title);
        }

        // Right metadata column (x = 108..250 -> 142 px wide)
        constexpr int infoX = 108, infoW = 142;
        int curY = 28;
        curY = topHud_.drawTextWrapped(infoX, curY, infoW, 4, 11, pal.textPrimary, title);
        curY += 4;

        // Compact abbreviated console slug pill + SD/Cloud pill
        ColorRGBA platCol = spineColorForPlatform(platformSlug);
        int pillW = std::max(24, FbCanvas::measureText(tag, 1) + 10);
        topHud_.fillRoundedRect(infoX, curY, pillW, 13, platCol);
        topHud_.drawTextCentered(infoX + pillW / 2, curY + 3, ColorRGBA(255, 255, 255), tag, 1);

        int statusW = onSd ? 28 : 38;
        topHud_.fillRoundedRect(infoX + pillW + 4, curY, statusW, 13, onSd ? pal.badgeSuccess() : pal.romm600);
        topHud_.drawTextCentered(infoX + pillW + 4 + statusW / 2, curY + 3, ColorRGBA(255, 255, 255), onSd ? "SD" : "CLOUD", 1);
        curY += 18;

        // File size (and year on detail) — no redundant emulator row
        if (!sizeAndYear.empty()) {
            topHud_.drawText(infoX, curY, pal.romm200, sizeAndYear, 1, infoW);
            curY += 13;
        }

        // Full wrapped ROM filename (plenty of room with no summary clutter!)
        if (!fileName.empty() && curY < 164) {
            int availLines = std::max(1, (170 - curY) / 10);
            topHud_.drawTextWrapped(infoX, curY, infoW, std::min(5, availLines), 10, pal.textSecondary, fileName);
        }

        // Bottom hint ribbon
        topHud_.fillRect(0, 174, 256, 18, pal.ink);
        topHud_.drawHLine(0, 174, 256, pal.romm600);
        topHud_.drawTextCentered(128, 179, pal.textSecondary,
                                 screen_ == AppScreen::GameDetail
                                     ? "A: Select  ·  B: Back  ·  Tap Bottom Deck"
                                     : "D-Pad: Browse  ·  A: Open  ·  L/R: Tabs",
                                 1);
    };

    // 2. Screen-specific Top Screen content
    if (screen_ == AppScreen::Onboarding) {
        if (qrActive_ && qrMatrix_.size > 0) {
            topHud_.fillRect(0, 18, 256, 174, pal.nightHi);
            topHud_.drawQrCode(qrMatrix_, 128, 92, 126);
            topHud_.drawTextCentered(128, 160, pal.romm200, "Code: " + qrInfo_.userCode, 1);
            topHud_.drawTextCentered(128, 173, pal.textSecondary, "Scan with phone to approve DSi", 1);
        } else {
            topHud_.fillRoundedRect(20, 44, 216, 108, pal.ink);
            topHud_.drawRectBorder(20, 44, 216, 108, pal.romm400);
            topHud_.drawTextCentered(128, 60, pal.romm200, "ROMMULUS", 2);
            topHud_.drawTextCentered(128, 84, pal.romm400, "NINTENDO DSi EDITION", 1);
            topHud_.drawTextCentered(128, 104, pal.textSecondary, "Native DS (nds-bootstrap) +", 1);
            topHud_.drawTextCentered(128, 116, pal.textSecondary, "16 Retro Emulators + Cloud Saves", 1);
            topHud_.drawTextCentered(128, 134, telemetry_.wifiConnected ? pal.badgeSuccess() : pal.badgeWarning(),
                                     telemetry_.wifiConnected ? ("Wi-Fi: " + telemetry_.ipAddress) : "Wi-Fi Offline", 1);
        }
        return;
    }

    if (screen_ == AppScreen::GameDetail) {
        std::string line2 = detail_.releaseYear();
        if (detail_.fileSizeBytes > 0) {
            if (!line2.empty()) line2 += " · ";
            line2 += PlatformDSi::formatBytesShort(detail_.fileSizeBytes);
        }
        std::string covUrl = !detail_.boxArt.coverSmall.empty() ? detail_.boxArt.coverSmall : detail_.boxArt.coverLarge;
        drawCoverShowcase(covUrl, detail_.title, detail_.fsName, detail_.platformSlug, line2, detailHasLocal_);
        return;
    }

    // Library / PlatformRoms / CollectionRoms
    const LibraryRom* focused = nullptr;
    if (screen_ == AppScreen::PlatformRoms && !platformRoms_.empty()) {
        focused = &platformRoms_[static_cast<size_t>(std::clamp(platRomSel_, 0, static_cast<int>(platformRoms_.size()) - 1))];
    } else if (screen_ == AppScreen::CollectionRoms && !collectionRoms_.empty()) {
        focused = &collectionRoms_[static_cast<size_t>(std::clamp(colRomSel_, 0, static_cast<int>(collectionRoms_.size()) - 1))];
    } else if (activeTab_ == MainTab::Home) {
        const auto& shelf = (homeShelf_ == 0) ? continuePlaying_ : (homeShelf_ == 1 ? recentlyAdded_ : localDisplayRoms_);
        if (!shelf.empty()) focused = &shelf[static_cast<size_t>(std::clamp(homeSel_, 0, static_cast<int>(shelf.size()) - 1))];
    } else if (activeTab_ == MainTab::Search && !searchResults_.empty()) {
        focused = &searchResults_[static_cast<size_t>(std::clamp(searchSel_, 0, static_cast<int>(searchResults_.size()) - 1))];
    } else if (activeTab_ == MainTab::Local && !localDisplayRoms_.empty()) {
        focused = &localDisplayRoms_[static_cast<size_t>(std::clamp(localSel_, 0, static_cast<int>(localDisplayRoms_.size()) - 1))];
    }

    if (focused) {
        std::string covUrl = !focused->coverSmallUrl.empty() ? focused->coverSmallUrl : focused->coverUrl;
        std::string szStr = focused->fileSizeBytes > 0 ? PlatformDSi::formatBytesShort(focused->fileSizeBytes) : "";
        bool onSd = (focused->id < 0) || localRomIds_.count(focused->id) > 0;
        drawCoverShowcase(covUrl, focused->title, focused->fsName, focused->platformSlug, szStr, onSd);
    } else if (activeTab_ == MainTab::Platforms && !platforms_.empty()) {
        texCache_.clearPendingFocus();
        const auto& p = platforms_[static_cast<size_t>(std::clamp(platSel_, 0, static_cast<int>(platforms_.size()) - 1))];
        const auto* emu = EmulatorRegistry::primaryEmulatorForPlatform(p.slug, settings_);
        topHud_.fillRoundedRect(20, 48, 216, 98, pal.ink);
        topHud_.drawRectBorder(20, 48, 216, 98, spineColorForPlatform(p.slug));
        topHud_.fillRect(21, 49, 214, 14, spineColorForPlatform(p.slug));
        topHud_.drawTextCentered(128, 52, ColorRGBA(255, 255, 255), p.slug, 1);
        topHud_.drawTextCentered(128, 76, pal.textPrimary, p.displayName, 1, 200);
        topHud_.drawTextCentered(128, 96, pal.romm200, std::to_string(p.romCount) + " ROMs", 1);
        topHud_.drawTextCentered(128, 114, pal.textSecondary,
                                 emu ? ("Launcher: " + emu->displayName) :
                                 streamConfig_.isPlatformStreamable(p.slug) ? "WebRTC streaming" : "Browse Only", 1);
    } else {
        texCache_.clearPendingFocus();
        topHud_.fillRoundedRect(24, 56, 208, 84, pal.ink);
        topHud_.drawRectBorder(24, 56, 208, 84, pal.romm500);
        topHud_.drawTextCentered(128, 74, pal.romm200, "RomMulus DSi", 2);
        topHud_.drawTextCentered(128, 102, pal.textSecondary,
                                 settings_.username.empty() ? "Offline Local SD Mode" : (settings_.username + " @ " + settings_.serverOrigin),
                                 1, 196);
        topHud_.drawTextCentered(128, 120, pal.romm400,
                                 telemetry_.wifiConnected ? ("IP: " + telemetry_.ipAddress) : "Wi-Fi Offline", 1);
    }
}

void RommAppDSi::renderTopStatusBar(const RommPalette& pal) {
    topHud_.fillRect(0, 0, 256, 17, pal.ink);
    topHud_.drawHLine(0, 17, 256, pal.romm600);

    // Brand badge left
    topHud_.drawText(6, 5, pal.romm200, "RomMulus", 1);
    topHud_.drawText(58, 5, pal.romm400, telemetry_.isDsiMode ? "DSi" : "DS", 1);

    // Right status: Wi-Fi + Clock + Battery
    topHud_.drawWifiIcon(174, 5, telemetry_.wifiConnected, pal.badgeSuccess(), pal.textSecondary);
    topHud_.drawText(188, 5, pal.textPrimary, telemetry_.clockText, 1);
    topHud_.drawBatteryIcon(232, 5, telemetry_.batteryPercent, telemetry_.charging, pal.textSecondary);
}

void RommAppDSi::renderBottomScreen() {
    const RommPalette pal = paletteForTheme(settings_.theme);

    if (keyboard_.isActive()) {
        keyboard_.render(bottomFb_, pal);
        return;
    }

    bottomFb_.fillVerticalGradient(0, 0, 256, 192, pal.nightHi, pal.nightLo);

    if (screen_ == AppScreen::Onboarding) {
        renderBottomOnboarding(pal);
    } else if (screen_ == AppScreen::GameDetail) {
        renderBottomGameDetail(pal);
    } else {
        if (screen_ == AppScreen::PlatformRoms) {
            renderBottomRomList(pal, currentPlatformName_, platformRoms_, platformRomsTotal_, platRomSel_, platRomScroll_, true);
        } else if (screen_ == AppScreen::CollectionRoms) {
            renderBottomRomList(pal, currentCollectionName_, collectionRoms_, static_cast<int>(collectionRoms_.size()), colRomSel_, colRomScroll_, false);
        } else {
            switch (activeTab_) {
                case MainTab::Home:        renderBottomHome(pal); break;
                case MainTab::Platforms:   renderBottomPlatforms(pal); break;
                case MainTab::Collections: renderBottomCollections(pal); break;
                case MainTab::Search:      renderBottomSearch(pal); break;
                case MainTab::Local:       renderBottomLocal(pal); break;
                case MainTab::Settings:    renderBottomSettings(pal); break;
            }
        }
        renderBottomTabBar(pal);
    }

    if (modal_ != ActiveModal::None) {
        renderBottomModal(pal);
    }

    if (toastFrames_ > 0 && !toastText_.empty()) {
        bottomFb_.fillRoundedRect(10, 4, 236, 18, pal.romm600);
        bottomFb_.drawRectBorder(10, 4, 236, 18, pal.romm200);
        bottomFb_.drawTextCentered(128, 9, ColorRGBA(255, 255, 255), toastText_, 1, 224);
    }
}

void RommAppDSi::drawButton(const RectI& r, const std::string& label, bool focused, ColorRGBA bg, ColorRGBA fg) {
    const RommPalette pal = paletteForTheme(settings_.theme);
    bottomFb_.fillRoundedRect(r.x, r.y, r.w, r.h, bg);
    bottomFb_.drawRectBorder(r.x, r.y, r.w, r.h, focused ? pal.romm200 : pal.cardBorder());
    bottomFb_.drawTextCentered(r.x + r.w / 2, r.y + (r.h - 7) / 2, fg, label, 1, r.w - 8);
}

void RommAppDSi::renderBottomOnboarding(const RommPalette& pal) {
    bottomFb_.fillRect(0, 0, 256, 18, pal.ink);
    bottomFb_.drawText(8, 5, pal.romm200, "Sign in to RomM", 1);
    bottomFb_.drawText(184, 5, pal.textSecondary, "X:Local SD", 1);

    auto drawField = [&](int idx, int y, const char* lbl, const std::string& val, bool mask) {
        bool foc = (onboardingFocus_ == idx);
        bottomFb_.fillRoundedRect(10, y, 236, 22, pal.cardSurface());
        bottomFb_.drawRectBorder(10, y, 236, 22, foc ? pal.romm200 : pal.cardBorder());
        bottomFb_.drawText(16, y + 7, pal.textSecondary, lbl, 1);
        std::string shown = mask ? std::string(val.size(), '*') : val;
        if (shown.empty()) shown = "(tap to enter)";
        bottomFb_.drawText(70, y + 7, val.empty() ? pal.textSecondary : pal.textPrimary, shown, 1, 170);
    };

    drawField(0, 24, "Server:", inputServerUrl_, false);
    drawField(1, 50, "User:",   inputUsername_, false);
    drawField(2, 76, "Pass:",   inputPassword_, true);

    drawButton({10, 104, 114, 24}, "Sign In", onboardingFocus_ == 3, pal.romm500, ColorRGBA(255, 255, 255));
    drawButton({132, 104, 114, 24}, "QR Sign-In", onboardingFocus_ == 4, pal.stageLo, pal.romm200);

    drawButton({10, 134, 146, 20},
               std::string("Insecure TLS: ") + (settings_.allowInsecureTls ? "ON" : "OFF"),
               onboardingFocus_ == 5, pal.cardSurface(), pal.textPrimary);
    drawButton({162, 134, 84, 20}, "Offline SD", false, pal.stageLo, pal.textSecondary);

    if (!onboardingError_.empty()) {
        bottomFb_.fillRoundedRect(10, 160, 236, 24, pal.badgeDanger());
        bottomFb_.drawTextCentered(128, 168, ColorRGBA(255, 255, 255), onboardingError_, 1, 228);
    } else {
        bottomFb_.drawTextCentered(128, 168, pal.textSecondary, "D-Pad/Touch to edit  |  A: Select", 1);
    }
}

void RommAppDSi::renderBottomTabBar(const RommPalette& pal) {
    bottomFb_.fillRect(0, kTabBarY, 256, kTabBarHeight, pal.ink);
    bottomFb_.drawHLine(0, kTabBarY, 256, pal.romm600);

    static const TabIconId kIcons[6] = {
        TabIconId::Home, TabIconId::Platforms, TabIconId::Collections,
        TabIconId::Search, TabIconId::Local, TabIconId::Settings
    };
    static const char* kLabels[6] = {"Home", "Sys", "Cols", "Find", "SD", "Cfg"};

    int tabW = 256 / 6;
    for (int i = 0; i < 6; ++i) {
        bool active = (screen_ == AppScreen::Library && static_cast<int>(activeTab_) == i);
        int x = i * tabW;
        if (active) {
            bottomFb_.fillRect(x, kTabBarY + 1, tabW, kTabBarHeight - 1, pal.stageLo);
            bottomFb_.drawHLine(x, kTabBarY, tabW, pal.romm300);
        }
        ColorRGBA fg = active ? pal.romm200 : pal.textSecondary;
        bottomFb_.drawTabIcon(kIcons[i], x + tabW / 2, kTabBarY + 8, fg);
        bottomFb_.drawTextCentered(x + tabW / 2, kTabBarY + 15, fg, kLabels[i], 1);
    }
}

void RommAppDSi::renderBottomRomList(
    const RommPalette& pal,
    const std::string& header,
    const std::vector<LibraryRom>& roms,
    int total,
    int& selIdx,
    int& scrollIdx,
    bool canPaginate
) {
    bottomFb_.fillRect(0, 0, 256, 22, pal.ink);
    bottomFb_.drawHLine(0, 22, 256, pal.romm600);

    char countBuf[40];
    if (canPaginate && total > static_cast<int>(roms.size())) {
        std::snprintf(countBuf, sizeof(countBuf), "%d-%d/%d L/R",
                      platformRomsOffset_ + 1,
                      platformRomsOffset_ + static_cast<int>(roms.size()), total);
    } else {
        std::snprintf(countBuf, sizeof(countBuf), "%d ROMs", total);
    }
    int countW = FbCanvas::measureText(countBuf, 1);
    bottomFb_.drawText(6, 7, pal.romm200, header, 1, std::max(80, 244 - countW));
    bottomFb_.drawText(250 - countW, 7, pal.textSecondary, countBuf, 1);

    if (roms.empty()) {
        bottomFb_.drawTextCentered(128, 86, pal.textSecondary, "No ROMs found here", 1);
        return;
    }

    int n = static_cast<int>(roms.size());
    selIdx = std::clamp(selIdx, 0, n - 1);
    scrollIdx = std::clamp(scrollIdx, 0, std::max(0, n - kVisibleListRows));
    if (selIdx < scrollIdx) scrollIdx = selIdx;
    if (selIdx >= scrollIdx + kVisibleListRows) scrollIdx = selIdx - kVisibleListRows + 1;

    for (int row = 0; row < kVisibleListRows; ++row) {
        int idx = scrollIdx + row;
        if (idx >= n) break;
        const auto& rom = roms[static_cast<size_t>(idx)];
        bool sel = (idx == selIdx);
        int y = 26 + row * 23;

        bottomFb_.fillRoundedRect(6, y, 244, 21, sel ? pal.romm500 : pal.cardSurface());
        bottomFb_.drawRectBorder(6, y, 244, 21, sel ? pal.romm200 : pal.cardBorder());

        // Platform color strip on left edge of card
        bottomFb_.fillRect(7, y + 2, 3, 17, spineColorForPlatform(rom.platformSlug));

        bool onSd = (rom.id < 0) || localRomIds_.count(rom.id) > 0;
        int rightReserve = onSd ? 24 : (canPaginate ? 6 : 36);
        ColorRGBA titleCol = sel ? ColorRGBA(255, 255, 255) : pal.textPrimary;
        bottomFb_.drawText(14, y + 7, titleCol, rom.title, 1, 232 - rightReserve);

        if (onSd) {
            bottomFb_.fillRoundedRect(224, y + 4, 22, 13, pal.badgeSuccess());
            bottomFb_.drawTextCentered(235, y + 7, ColorRGBA(255, 255, 255), "SD", 1);
        } else if (!canPaginate) {
            std::string tag = shortPlatformTag(rom.platformSlug);
            int slugW = FbCanvas::measureText(tag, 1);
            bottomFb_.drawText(std::max(214, 246 - slugW), y + 7, sel ? pal.romm200 : pal.textSecondary, tag, 1, 32);
        }
    }
}

void RommAppDSi::renderBottomHome(const RommPalette& pal) {
    static const char* kShelfNames[3] = {"Continue Playing (X)", "Recently Added (X)", "Local SD Games (X)"};
    const auto& shelf = (homeShelf_ == 0) ? continuePlaying_
                      : (homeShelf_ == 1) ? recentlyAdded_
                      : localDisplayRoms_;
    renderBottomRomList(pal, kShelfNames[homeShelf_], shelf, static_cast<int>(shelf.size()), homeSel_, homeScroll_, false);
}

void RommAppDSi::renderBottomPlatforms(const RommPalette& pal) {
    bottomFb_.fillRect(0, 0, 256, 22, pal.ink);
    bottomFb_.drawHLine(0, 22, 256, pal.romm600);
    bottomFb_.drawText(6, 7, pal.romm200, "Platforms", 1);
    bottomFb_.drawText(172, 7, pal.textSecondary, std::to_string(platforms_.size()) + " systems", 1);

    int n = static_cast<int>(platforms_.size());
    if (n == 0) {
        bottomFb_.drawTextCentered(128, 86, pal.textSecondary, "No platforms loaded", 1);
        return;
    }
    platSel_ = std::clamp(platSel_, 0, n - 1);
    platScroll_ = std::clamp(platScroll_, 0, std::max(0, n - kVisibleListRows));

    for (int row = 0; row < kVisibleListRows; ++row) {
        int idx = platScroll_ + row;
        if (idx >= n) break;
        const auto& p = platforms_[static_cast<size_t>(idx)];
        bool sel = (idx == platSel_);
        int y = 26 + row * 23;

        bottomFb_.fillRoundedRect(6, y, 244, 21, sel ? pal.romm500 : pal.cardSurface());
        bottomFb_.drawRectBorder(6, y, 244, 21, sel ? pal.romm200 : pal.cardBorder());
        bottomFb_.fillRect(7, y + 2, 3, 17, spineColorForPlatform(p.slug));

        bottomFb_.drawText(14, y + 7, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary, p.displayName, 1, 198);

        const auto* emu = EmulatorRegistry::primaryEmulatorForPlatform(p.slug, settings_);
        std::string badge = emu ? std::to_string(p.romCount) :
                            streamConfig_.isPlatformStreamable(p.slug) ? "Live" : "Info";
        int bw = FbCanvas::measureText(badge, 1);
        bottomFb_.drawText(246 - bw, y + 7, sel ? pal.romm200 : pal.textSecondary, badge, 1, 34);
    }
}

void RommAppDSi::renderBottomCollections(const RommPalette& pal) {
    bottomFb_.fillRect(0, 0, 256, 22, pal.ink);
    bottomFb_.drawHLine(0, 22, 256, pal.romm600);
    bottomFb_.drawText(6, 7, pal.romm200, "Collections", 1);

    int n = static_cast<int>(collections_.size());
    if (n == 0) {
        bottomFb_.drawTextCentered(128, 86, pal.textSecondary, "No collections found", 1);
        return;
    }
    colSel_ = std::clamp(colSel_, 0, n - 1);
    colScroll_ = std::clamp(colScroll_, 0, std::max(0, n - kVisibleListRows));

    for (int row = 0; row < kVisibleListRows; ++row) {
        int idx = colScroll_ + row;
        if (idx >= n) break;
        const auto& c = collections_[static_cast<size_t>(idx)];
        bool sel = (idx == colSel_);
        int y = 26 + row * 23;

        bottomFb_.fillRoundedRect(6, y, 244, 21, sel ? pal.romm500 : pal.cardSurface());
        bottomFb_.drawRectBorder(6, y, 244, 21, sel ? pal.romm200 : pal.cardBorder());
        std::string lbl = (c.isFavorite ? "* " : "") + c.name;
        bottomFb_.drawText(12, y + 7, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary, lbl, 1, 180);
        bottomFb_.drawText(198, y + 7, sel ? pal.romm200 : pal.textSecondary, std::to_string(c.romCount), 1, 46);
    }
}

void RommAppDSi::renderBottomSearch(const RommPalette& pal) {
    std::string hdr = searchQuery_.empty() ? "Tap/X to Search..." : ("Search: " + searchQuery_);
    renderBottomRomList(pal, hdr, searchResults_, searchTotal_, searchSel_, searchScroll_, false);
}

void RommAppDSi::renderBottomLocal(const RommPalette& pal) {
    renderBottomRomList(pal, "Local SD ROMs (X:Rescan)", localDisplayRoms_,
                        static_cast<int>(localDisplayRoms_.size()), localSel_, localScroll_, false);
}

void RommAppDSi::renderBottomSettings(const RommPalette& pal) {
    bottomFb_.fillRect(0, 0, 256, 22, pal.ink);
    bottomFb_.drawHLine(0, 22, 256, pal.romm600);
    bottomFb_.drawText(6, 7, pal.romm200, "Settings", 1);
#ifndef ROMMDSI_APP_VERSION
#define ROMMDSI_APP_VERSION "0.5.2"
#endif
    bottomFb_.drawText(176, 7, pal.textSecondary, "v" ROMMDSI_APP_VERSION "-dsi", 1);

    int installedEmus = 0;
    for (const auto& st : emuStatuses_) if (st.installed) ++installedEmus;

    struct Row { std::string label; std::string val; };
    Row rows[13] = {
        {"Theme", themeDisplayName(settings_.theme)},
        {"Stream Controls", "Remap >"},
        {"Emulator Manager", std::to_string(installedEmus) + "/" + std::to_string(emuStatuses_.size()) + " >"},
        {"BIOS / Firmware", "Manage >"},
        {"Auto-Sync Saves", settings_.autoSyncSaves ? "ON" : "OFF"},
        {"Show Streamable", settings_.showStreamableGames ? "ON" : "OFF"},
        {"Show Unsupported", settings_.showUnsupportedSystems ? "ON" : "OFF"},
        {"DS CPU Boost 133MHz", settings_.ndsBoostCpu ? "ON" : "OFF"},
        {"DS VRAM Boost", settings_.ndsBoostVram ? "ON" : "OFF"},
        {"Genesis Emulator", settings_.preferPicoDriveForMd ? "PicoDrive" : "jEnesis"},
        {"Clear Cover Cache", PlatformDSi::formatBytesShort(cachedCoverBytes_)},
        {"Reconnect Wi-Fi", telemetry_.wifiConnected ? "OK" : "Retry"},
        {"Sign Out", settings_.username.empty() ? "Login" : settings_.username}
    };

    settingsSel_ = std::clamp(settingsSel_, 0, 12);
    settingsScroll_ = std::clamp(settingsScroll_, 0, std::max(0, 13 - kVisibleListRows));
    for (int row = 0; row < kVisibleListRows; ++row) {
        int idx = settingsScroll_ + row;
        if (idx >= 13) break;
        bool sel = (idx == settingsSel_);
        int y = 26 + row * 23;

        bottomFb_.fillRoundedRect(6, y, 244, 21, sel ? pal.romm500 : pal.cardSurface());
        bottomFb_.drawRectBorder(6, y, 244, 21, sel ? pal.romm200 : pal.cardBorder());
        bottomFb_.drawText(12, y + 7, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary, rows[idx].label, 1, 146);
        bottomFb_.drawText(162, y + 7, sel ? pal.romm200 : pal.romm300, rows[idx].val, 1, 84);
    }
}

void RommAppDSi::renderBottomGameDetail(const RommPalette& pal) {
    // Top info panel (drag here to rotate 3D box!)
    bottomFb_.fillRect(0, 0, 256, 66, pal.ink);
    bottomFb_.drawHLine(0, 66, 256, pal.romm600);

    bottomFb_.drawText(8, 5, pal.romm200, detail_.title, 1, 240);

    bool hasLocal = detailHasLocal_;
    const auto* emu = detailPrimaryEmu_;
    bool streamable = canStreamDetail();

    std::string statusLine;
    ColorRGBA statusCol = pal.badgeWarning();
    if (streamable && !emu) {
        statusLine = shortPlatformTag(detail_.platformSlug) + " / WebRTC 192x144 / 30 FPS";
        statusCol = pal.badgeSuccess();
    } else if (!emu) {
        statusLine = shortPlatformTag(detail_.platformSlug) + " · Browse only";
    } else if (detailPlanOk_) {
        statusLine = shortPlatformTag(detail_.platformSlug) + (hasLocal ? " · On SD" : " · Cloud");
        if (detail_.fileSizeBytes > 0) statusLine += " · " + PlatformDSi::formatBytesShort(detail_.fileSizeBytes);
        statusCol = pal.badgeSuccess();
    } else {
        statusLine = "Missing " + emu->displayName + " (Play to install)";
        statusCol = pal.badgeWarning();
    }
    bottomFb_.drawText(8, 18, statusCol, statusLine, 1, 240);

    // Show full wrapped ROM filename (fsName) so region/revision tags are always readable!
    std::string fnShown = detail_.fsName;
    if (fnShown.empty() && !detailLocalPath_.empty()) {
        size_t sl = detailLocalPath_.rfind('/');
        fnShown = (sl == std::string::npos) ? detailLocalPath_ : detailLocalPath_.substr(sl + 1);
    }
    if (!fnShown.empty()) {
        bottomFb_.drawTextWrapped(8, 31, 240, 3, 11, pal.textSecondary, "File: " + fnShown);
    }

    // Action Deck buttons
    if (streamable && !emu) {
        drawButton({8, 72, 240, 28}, "STREAM GAME", detailActionSel_ == 0, pal.badgeSuccess(), pal.textPrimary);
        drawButton({8, 106, 240, 24}, detailIsFavorite_ ? "* Favorited" : "+ Favorite",
                   detailActionSel_ == 1, pal.stageLo, pal.textPrimary);
        drawButton({8, 166, 72, 20}, "B: Back", false, pal.ink, pal.textSecondary);
        return;
    }
    std::string playLbl = hasLocal ? "PLAY (Sync & Boot)" : "DOWNLOAD & PLAY";
    drawButton({8, 72, 240, 28}, playLbl, detailActionSel_ == 0,
               emu ? pal.badgeSuccess() : pal.stageLo, ColorRGBA(255, 255, 255));

    drawButton({8, 106, 116, 24}, hasLocal ? "Delete SD ROM" : "Download Only",
               detailActionSel_ == 1, hasLocal ? pal.badgeDanger() : pal.romm500, ColorRGBA(255, 255, 255));
    drawButton({132, 106, 116, 24}, "Sync Save Now",
               detailActionSel_ == 2, pal.stageLo, pal.textPrimary);

    drawButton({8, 136, 116, 24}, "Save Picker",
               detailActionSel_ == 3, pal.stageLo, pal.textPrimary);
    drawButton({132, 136, 116, 24}, detailIsFavorite_ ? "* Favorited" : "+ Favorite",
               detailActionSel_ == 4, detailIsFavorite_ ? pal.romm600 : pal.stageLo, pal.textPrimary);

    drawButton({8, 166, 72, 20}, "B: Back", false, pal.ink, pal.textSecondary);
    if (streamable)
        drawButton({88, 166, 160, 20}, "X: Stream 192x144", detailActionSel_ == 5, pal.romm500, pal.textPrimary);
    else
        bottomFb_.drawText(90, 173, pal.textSecondary, "D-Pad / Touch  |  A: Select", 1);
}

void RommAppDSi::drawStreamStick(const stream::TouchRect& pad, const stream::TouchDeckState& state,
                                int previousX, int previousY) {
    const int half = std::max(8, std::min(pad.w, pad.h) / 2 - 10);
    const int x = pad.x + pad.w / 2 - 5;
    const int y = pad.y + pad.h / 2 - 5;
    auto* vram = bgGetGfxPtr(bottomBg_);
    // Keep the backing canvas marker-free so dragging only touches two 11x11 patches.
    const int oldX = x + previousX * half / 10;
    const int oldY = y + previousY * half / 10;
    for (int row = 0; row < 11; ++row) {
        const int offset = (oldY + row) * FbCanvas::kWidth + oldX;
        volatile uint16_t* dst = vram + offset;
        for (int col = 0; col < 11; ++col) dst[col] = bottomFb_.data()[offset + col];
    }
    const auto pal = paletteForTheme(settings_.theme);
    const int kx = x + state.stickX * half / 10;
    const int ky = y + state.stickY * half / 10;
    FbCanvas overlay(vram);
    overlay.fillRoundedRect(kx, ky, 11, 11, state.stickTouched ? pal.romm400 : pal.romm600);
    overlay.drawRectBorder(kx, ky, 11, 11, state.stickTouched ? ColorRGBA(255, 255, 255) : pal.romm200);
}

void RommAppDSi::drawStreamControls(const stream::StreamStats& stats, bool audioEnabled, bool playing,
                                    stream::HudMode hud, const stream::TouchDeckState& deckState,
                                    const stream::TouchShoulders& shoulders, bool statsOnly) {
    using namespace stream;
    const auto pal = paletteForTheme(settings_.theme);
    const auto g = computeDeckGeometry(deckState.deck, hud);

    auto toRect = [](const TouchRect& r) { return RectI{r.x, r.y, r.w, r.h}; };
    auto drawPill = [&](const TouchRect& r, const std::string& label, ColorRGBA bg, ColorRGBA border, ColorRGBA fg) {
        bottomFb_.fillRoundedRect(r.x, r.y, r.w, r.h, bg);
        bottomFb_.drawRectBorder(r.x, r.y, r.w, r.h, border);
        bottomFb_.drawTextCentered(r.x + r.w / 2, r.y + (r.h - 7) / 2, fg, label, 1, r.w - 4);
    };

    // Header strip (26 px for Off/Mini, 44 px for Full Debug)
    bottomFb_.fillRect(0, 0, 256, g.headerHeight, pal.ink);
    bottomFb_.drawHLine(0, g.headerHeight - 1, 256, pal.romm600);

    if (hud == HudMode::Full) {
        if (playing) {
            char line[64];
            std::snprintf(line, sizeof(line), "%u/%uF RX%u G%u R%u W%u",
                          stats.fps, stats.targetFps, stats.incomingFps,
                          stats.gaps, stats.recovered, stats.waiting);
            bottomFb_.drawText(4, 3, pal.textPrimary, line, 1, 200);
            std::snprintf(line, sizeof(line), "V%u%% S%u%% P%u Q%u/%u Sk%u E%u",
                          stats.videoPercent, stats.srtpPercent, stats.maxInputMs,
                          stats.avgQueueMs, stats.maxQueueMs, stats.skipped, stats.errors);
            bottomFb_.drawText(4, 17, pal.romm200, line, 1, 200);
            std::snprintf(line, sizeof(line), "AD%u/%u PCM%u+%u Dry%u",
                          stats.audioDrops, stats.audioPackets, stats.audioMs,
                          stats.bridgedMs, stats.audioUnderruns);
            bottomFb_.drawText(4, 31, pal.textPrimary, line, 1, 200);
        } else {
            bottomFb_.drawText(4, 8, pal.textPrimary, detail_.title, 1, 200);
            bottomFb_.drawText(4, 24, pal.romm200, "Waiting for 192x144 H.264", 1, 200);
        }
        drawPill(g.menuBtn, "MENU", pal.romm500, pal.romm200, ColorRGBA(255, 255, 255));
        drawPill(g.deckBtn, touchDeckShortName(deckState.deck), pal.cardSurface(), pal.romm400, pal.romm200);
    } else {
        if (!playing) {
            bottomFb_.drawText(6, 3, pal.textPrimary, detail_.title, 1, 140);
            bottomFb_.drawText(6, 14, pal.romm200, "Waiting for video..", 1, 140);
        } else if (hud == HudMode::Mini) {
            char line[48];
            std::snprintf(line, sizeof(line), "%u FPS  %s", stats.fps, audioEnabled ? "Audio ON" : "Muted");
            bottomFb_.drawText(6, 3, pal.textPrimary, detail_.title, 1, 140);
            bottomFb_.drawText(6, 14, pal.romm200, line, 1, 140);
        } else {
            bottomFb_.drawText(6, 9, pal.textPrimary, detail_.title, 1, 140);
        }
        drawPill(g.deckBtn, std::string("D:") + touchDeckShortName(deckState.deck),
                 pal.cardSurface(), pal.romm400, pal.romm200);
        drawPill(g.menuBtn, "MENU", pal.romm500, pal.romm200, ColorRGBA(255, 255, 255));
    }

    if (statsOnly) {
        const size_t bytes = static_cast<size_t>(256 * g.headerHeight) * sizeof(uint16_t);
        DC_FlushRange(bottomFb_.data(), bytes);
        dmaCopy(bottomFb_.data(), bgGetGfxPtr(bottomBg_), bytes);
        return;
    }

    bottomFb_.fillRect(0, g.headerHeight, 256, 192 - g.headerHeight, pal.nightLo);

    auto drawPadWithLock = [&](const TouchRect& padRect, const TouchRect& lockRect,
                               const char* label, int buttonIdx) {
        const bool pressed = (deckState.pressedButtons & (1u << buttonIdx)) != 0;
        const bool locked  = (deckState.lockedButtons & (1u << buttonIdx)) != 0;
        ColorRGBA bg = pressed ? pal.romm500 : (locked ? pal.romm600 : pal.cardSurface());
        ColorRGBA border = pressed ? ColorRGBA(255, 255, 255) : (locked ? pal.badgeSuccess() : pal.cardBorder());
        bottomFb_.fillRoundedRect(padRect.x, padRect.y, padRect.w, padRect.h, bg);
        bottomFb_.drawRectBorder(padRect.x, padRect.y, padRect.w, padRect.h, border);
        int textScale = (padRect.h >= 24) ? 2 : 1;
        int textH = 7 * textScale;
        bottomFb_.drawTextCentered(padRect.x + padRect.w / 2, padRect.y + (padRect.h - textH) / 2,
                                   (pressed || locked) ? ColorRGBA(255, 255, 255) : pal.textPrimary,
                                   label, textScale, padRect.w - 6);

        if (lockRect.w > 0) {
            ColorRGBA lbg = locked ? pal.badgeSuccess() : pal.stageLo;
            ColorRGBA lbd = locked ? ColorRGBA(255, 255, 255) : pal.cardBorder();
            ColorRGBA lfg = locked ? ColorRGBA(255, 255, 255) : pal.textSecondary;
            bottomFb_.fillRoundedRect(lockRect.x, lockRect.y, lockRect.w, lockRect.h, lbg);
            bottomFb_.drawRectBorder(lockRect.x, lockRect.y, lockRect.w, lockRect.h, lbd);
            bottomFb_.drawTextCentered(lockRect.x + lockRect.w / 2, lockRect.y + (lockRect.h - 7) / 2,
                                       lfg, locked ? "LOCKED" : "LOCK", 1, lockRect.w - 4);
        }
    };

    auto drawStickPad = [&](const TouchRect& r, const char* title) {
        const bool active = deckState.stickTouched;
        bottomFb_.fillRoundedRect(r.x, r.y, r.w, r.h, active ? pal.stageHi : pal.cardSurface());
        bottomFb_.drawRectBorder(r.x, r.y, r.w, r.h, active ? pal.romm200 : pal.romm400);

        const int cx = r.x + r.w / 2;
        const int cy = r.y + r.h / 2;
        const int half = std::max(8, std::min(r.w, r.h) / 2 - 10);

        bottomFb_.drawRectBorder(cx - half, cy - half, half * 2, half * 2, pal.stageLo);
        bottomFb_.drawHLine(cx - half, cy, half * 2, pal.stageLo);
        bottomFb_.drawVLine(cx, cy - half, half * 2, pal.stageLo);

        bottomFb_.drawTextCentered(cx, r.y + 4, pal.romm200, title, 1, r.w - 8);
        if (r.h >= 120) {
            bottomFb_.drawTextCentered(cx, r.y + r.h - 11, pal.textSecondary, "Drag to steer", 1, r.w - 8);
        }
    };

    const bool anyLock = (deckState.lockedButtons != 0);

    if (deckState.deck == TouchDeck::Standard) {
        drawPadWithLock(g.leftShoulderPad, g.leftShoulderLock, shoulders.leftLabel, shoulders.leftButton);
        drawPadWithLock(g.l3Pad, g.l3Lock, "L3", PadLayout::kL3);
        drawStickPad(g.stickPad, deckState.standardRightStick ? "R-STICK" : "L-STICK");
        drawPadWithLock(g.rightShoulderPad, g.rightShoulderLock, shoulders.rightLabel, shoulders.rightButton);
        drawPadWithLock(g.r3Pad, g.r3Lock, "R3", PadLayout::kR3);

        drawButton(toRect(g.stickFlipBtn), deckState.standardRightStick ? "Stick: R" : "Stick: L",
                   false, pal.cardSurface(), pal.textPrimary);
        drawButton(toRect(g.audioBtn), audioEnabled ? "Audio ON" : "Muted",
                   false, audioEnabled ? pal.badgeSuccess() : pal.stageLo, ColorRGBA(255, 255, 255));
        drawButton(toRect(g.unlockBtn), "UNLOCK", anyLock,
                   anyLock ? pal.badgeWarning() : pal.stageLo,
                   anyLock ? ColorRGBA(255, 255, 255) : pal.textSecondary);
        drawButton(toRect(g.dimBtn), "DIM", false, pal.cardSurface(), pal.textPrimary);
    } else if (deckState.deck == TouchDeck::Aim) {
        drawStickPad(g.stickPad, "R-STICK (AIM)");
        drawPadWithLock(g.leftShoulderPad, g.leftShoulderLock, shoulders.leftLabel, shoulders.leftButton);
        drawPadWithLock(g.rightShoulderPad, g.rightShoulderLock, shoulders.rightLabel, shoulders.rightButton);

        bool l3Hit = (deckState.pressedButtons & (1u << PadLayout::kL3)) != 0;
        bool r3Hit = (deckState.pressedButtons & (1u << PadLayout::kR3)) != 0;
        drawButton(toRect(g.l3Pad), "L3", l3Hit, l3Hit ? pal.romm500 : pal.cardSurface(),
                   l3Hit ? ColorRGBA(255, 255, 255) : pal.textPrimary);
        drawButton(toRect(g.r3Pad), "R3", r3Hit, r3Hit ? pal.romm500 : pal.cardSurface(),
                   r3Hit ? ColorRGBA(255, 255, 255) : pal.textPrimary);
        drawButton(toRect(g.audioBtn), audioEnabled ? "Audio ON" : "Muted",
                   false, audioEnabled ? pal.badgeSuccess() : pal.stageLo, ColorRGBA(255, 255, 255));
        drawButton(toRect(g.unlockBtn), "UNLOCK", anyLock,
                   anyLock ? pal.badgeWarning() : pal.stageLo,
                   anyLock ? ColorRGBA(255, 255, 255) : pal.textSecondary);
        drawButton(toRect(g.dimBtn), "DIM", false, pal.cardSurface(), pal.textPrimary);
    } else {
        int cardY = g.headerHeight + 10;
        int cardH = 150 - cardY;
        bottomFb_.fillRoundedRect(12, cardY, 232, cardH, pal.cardSurface());
        bottomFb_.drawRectBorder(12, cardY, 232, cardH, pal.cardBorder());
        int midY = cardY + cardH / 2;
        bottomFb_.drawTextCentered(128, midY - 22, pal.textPrimary, detail_.title, 1, 216);
        bottomFb_.drawTextCentered(128, midY - 4, pal.romm200,
                                   audioEnabled ? "192x144  WebRTC  24 FPS Audio" : "192x144  WebRTC  30 FPS Muted",
                                   1, 216);
        bottomFb_.drawTextCentered(128, midY + 14, pal.textSecondary,
                                   "L+R+START: Menu  SEL+Key: Chords", 1, 216);

        drawButton(toRect(g.audioBtn), audioEnabled ? "Audio: ON" : "Audio: OFF",
                   false, audioEnabled ? pal.badgeSuccess() : pal.stageLo, ColorRGBA(255, 255, 255));
        drawButton(toRect(g.dimBtn), "Dim Screen", false, pal.cardSurface(), pal.textPrimary);
    }

    bottomFb_.presentToVram(bgGetGfxPtr(bottomBg_));
    if (g.stickPad.w) drawStreamStick(g.stickPad, deckState, 0, 0);
}

void RommAppDSi::drawStreamMenu(int sel, bool audioEnabled, stream::HudMode hud,
                                stream::TouchDeck deck, bool controlsLoadFailed) {
    using namespace stream;
    const auto pal = paletteForTheme(settings_.theme);

    bottomFb_.clear(pal.nightLo);
    bottomFb_.fillRoundedRect(8, 6, 240, 180, pal.nightHi);
    bottomFb_.drawRectBorder(8, 6, 240, 180, pal.romm400);
    bottomFb_.fillRect(9, 7, 238, 18, pal.romm600);
    bottomFb_.drawText(14, 12, ColorRGBA(255, 255, 255), "Stream Menu", 1, 168);
    bottomFb_.drawText(190, 12, pal.romm200, "B:Resume", 1, 52);

    struct MenuRow { const char* left; std::string right; };
    MenuRow rows[6] = {
        {"Resume Stream", ""},
        {"Audio", audioEnabled ? "< ON (24 FPS) >" : "< OFF (30 FPS) >"},
        {"Debug HUD", std::string("< ") + hudModeName(hud) + " >"},
        {"Touch Deck", std::string("< ") + touchDeckShortName(deck) + " >"},
        {"Controls", controlsLoadFailed ? "Defaults >" : "Remap >"},
        {"Dim Bottom LCD", "Tap to wake"}
    };

    for (int i = 0; i < 6; ++i) {
        int y = 29 + i * 20;
        bool foc = (sel == i);
        bottomFb_.fillRoundedRect(14, y, 228, 18, foc ? pal.romm500 : pal.cardSurface());
        bottomFb_.drawRectBorder(14, y, 228, 18, foc ? pal.romm200 : pal.cardBorder());
        ColorRGBA lCol = foc ? ColorRGBA(255, 255, 255) : pal.textPrimary;
        ColorRGBA rCol = foc ? ColorRGBA(255, 255, 255) : pal.romm200;
        bottomFb_.drawText(20, y + 5, lCol, rows[i].left, 1, rows[i].right.empty() ? 216 : 104);
        if (!rows[i].right.empty()) {
            bottomFb_.drawText(130, y + 5, rCol, rows[i].right, 1, 106);
        }
    }

    drawButton({14, 154, 110, 24}, "Save & Exit", sel == 6,
               sel == 6 ? pal.badgeSuccess() : pal.stageLo, ColorRGBA(255, 255, 255));
    drawButton({132, 154, 110, 24}, "Exit (No Save)", sel == 7,
               sel == 7 ? pal.badgeDanger() : pal.stageLo, ColorRGBA(255, 255, 255));

    bottomFb_.presentToVram(bgGetGfxPtr(bottomBg_));
}

void RommAppDSi::drawStreamDimmed() {
    bottomFb_.clear(ColorRGBA(0, 0, 0));
    bottomFb_.presentToVram(bgGetGfxPtr(bottomBg_));
}

void RommAppDSi::renderBottomModal(const RommPalette& pal) {
    if (modal_ == ActiveModal::StreamControls) {
        streamControlsMenu_.draw(bottomFb_, pal, stream::nowMs());
        return;
    }
    bottomFb_.fillRectBlend(0, 0, 256, 192, ColorRGBA(0, 0, 0), 170);
    bottomFb_.fillRoundedRect(8, 10, 240, 172, pal.nightHi);
    bottomFb_.drawRectBorder(8, 10, 240, 172, pal.romm300);

    switch (modal_) {
        case ActiveModal::SaveConflict: {
            bottomFb_.drawTextCentered(128, 18, pal.badgeWarning(), "SAVE CONFLICT", 1);
            bottomFb_.drawTextCentered(128, 34, pal.textPrimary, pendingConflict_.romTitle, 1, 224);
            bottomFb_.drawText(16, 54, pal.textSecondary, "Local: " + pendingConflict_.localUpdatedAt, 1, 224);
            bottomFb_.drawText(16, 68, pal.textSecondary, "Size:  " + PlatformDSi::formatBytesShort(pendingConflict_.localSizeBytes), 1, 224);
            bottomFb_.drawText(16, 86, pal.romm300, "Cloud: " + pendingConflict_.serverUpdatedAt, 1, 224);
            bottomFb_.drawText(16, 102, pal.textSecondary, pendingConflict_.reason, 1, 224);

            drawButton({14, 130, 108, 28}, "Keep Cloud", conflictSel_ == 0, pal.romm500, ColorRGBA(255, 255, 255));
            drawButton({134, 130, 108, 28}, "Keep Local", conflictSel_ == 1, pal.badgeWarning(), ColorRGBA(255, 255, 255));
            bottomFb_.drawTextCentered(128, 166, pal.textSecondary, "B: Cancel", 1);
            break;
        }
        case ActiveModal::SavePicker: {
            bottomFb_.drawText(16, 16, pal.romm200, "Select Save to Boot", 1);
            bottomFb_.drawText(196, 16, pal.textSecondary, "B:Close", 1);

            int total = static_cast<int>(savePickerList_.size()) + 1;
            for (int r = 0; r < 5; ++r) {
                int idx = savePickerScroll_ + r;
                if (idx >= total) break;
                bool sel = (idx == savePickerSel_);
                int y = 34 + r * 24;
                bottomFb_.fillRoundedRect(14, y, 228, 22, sel ? pal.romm500 : pal.cardSurface());
                bottomFb_.drawRectBorder(14, y, 228, 22, sel ? pal.romm200 : pal.cardBorder());
                if (idx == 0) {
                    bottomFb_.drawText(20, y + 7, ColorRGBA(255, 255, 255), "+ Start Fresh (Backup Local)", 1, 216);
                } else {
                    const auto& sv = savePickerList_[static_cast<size_t>(idx - 1)];
                    std::string lbl = (sv.slot.empty() ? "default" : sv.slot) + " | " + sv.updatedAtIso.substr(0, 16);
                    bottomFb_.drawText(20, y + 7, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary, lbl, 1, 216);
                }
            }
            bottomFb_.drawTextCentered(128, 164, pal.textSecondary, "A: Load Save & Launch", 1);
            break;
        }
        case ActiveModal::EmulatorManager: {
            bottomFb_.drawText(16, 16, pal.romm200, "DSi Emulator Manager", 1);
            bottomFb_.drawText(196, 16, pal.textSecondary, "B:Close", 1);

            int n = static_cast<int>(emuStatuses_.size());
            for (int r = 0; r < 5; ++r) {
                int idx = emuMgrScroll_ + r;
                if (idx >= n) break;
                const auto& st = emuStatuses_[static_cast<size_t>(idx)];
                bool sel = (idx == emuMgrSel_);
                int y = 34 + r * 24;
                bottomFb_.fillRoundedRect(14, y, 228, 22, sel ? pal.romm500 : pal.cardSurface());
                bottomFb_.drawRectBorder(14, y, 228, 22, sel ? pal.romm200 : pal.cardBorder());
                bottomFb_.drawText(20, y + 7, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary,
                                   st.descriptor->displayName, 1, 144);
                ColorRGBA badgeCol = st.installed ? (st.missingBootstrapHb ? pal.badgeWarning() : pal.badgeSuccess()) : pal.stageLo;
                const char* badgeTxt = st.installed ? (st.missingBootstrapHb ? "Need HB" : "Ready") : "Install";
                bottomFb_.fillRoundedRect(172, y + 4, 64, 14, badgeCol);
                bottomFb_.drawTextCentered(204, y + 7, ColorRGBA(255, 255, 255), badgeTxt, 1);
            }
            bottomFb_.drawTextCentered(128, 164, pal.textSecondary, "A: Download/Update from GitHub", 1);
            break;
        }
        case ActiveModal::BiosManager: {
            bottomFb_.drawText(16, 16, pal.romm200, "BIOS / Firmware Manager", 1);
            bottomFb_.drawText(196, 16, pal.textSecondary, "B:Close", 1);

            int n = static_cast<int>(biosItems_.size());
            for (int r = 0; r < 5; ++r) {
                int idx = biosMgrScroll_ + r;
                if (idx >= n) break;
                const auto& bi = biosItems_[static_cast<size_t>(idx)];
                bool sel = (idx == biosMgrSel_);
                int y = 34 + r * 24;
                bottomFb_.fillRoundedRect(14, y, 228, 22, sel ? pal.romm500 : pal.cardSurface());
                bottomFb_.drawRectBorder(14, y, 228, 22, sel ? pal.romm200 : pal.cardBorder());
                bottomFb_.drawText(20, y + 7, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary,
                                   bi.req.fileName + " (" + bi.emuName + ")", 1, 150);
                ColorRGBA bc = bi.installed ? pal.badgeSuccess()
                             : (bi.matchedFw.firmwareId > 0 ? pal.romm500 : pal.stageLo);
                const char* bt = bi.installed ? "OK" : (bi.matchedFw.firmwareId > 0 ? "Get" : "Missing");
                bottomFb_.fillRoundedRect(180, y + 4, 56, 14, bc);
                bottomFb_.drawTextCentered(208, y + 7, ColorRGBA(255, 255, 255), bt, 1);
            }
            bottomFb_.drawTextCentered(128, 164, pal.textSecondary, "A: Download BIOS from RomM", 1);
            break;
        }
        case ActiveModal::StreamControls:
        case ActiveModal::None:
            break;
    }
}

void RommAppDSi::drawProgressOverlayFrame(
    const std::string& title,
    const std::string& stage,
    float progress01,
    const std::string& detail
) {
    const RommPalette pal = paletteForTheme(settings_.theme);
    bottomFb_.fillVerticalGradient(0, 0, 256, 192, pal.nightHi, pal.nightLo);
    bottomFb_.fillRoundedRect(14, 42, 228, 108, pal.ink);
    bottomFb_.drawRectBorder(14, 42, 228, 108, pal.romm400);

    bottomFb_.drawTextCentered(128, 54, pal.romm200, title, 1, 212);
    bottomFb_.drawTextCentered(128, 74, pal.textPrimary, stage, 1, 212);

    // Progress bar
    int barX = 28, barY = 96, barW = 200, barH = 12;
    bottomFb_.fillRect(barX, barY, barW, barH, pal.stageHi);
    bottomFb_.drawRectBorder(barX, barY, barW, barH, pal.romm500);
    int fillW = static_cast<int>(std::clamp(progress01, 0.0f, 1.0f) * static_cast<float>(barW - 4));
    if (fillW > 0) {
        bottomFb_.fillRect(barX + 2, barY + 2, fillW, barH - 4, pal.romm400);
    }

    if (!detail.empty()) {
        bottomFb_.drawTextCentered(128, 120, pal.textSecondary, detail, 1, 212);
    }

    bottomFb_.presentToVram(bgGetGfxPtr(bottomBg_));
    swiWaitForVBlank();
}

} // namespace rommdsi
