#include "romm_app_psp.hpp"
#include "rommpsp/psx_popstation.hpp"
#include "rommpsp/rom_match.hpp"

#include <algorithm>
#include <cstdio>

namespace rommpsp {

namespace {

static const char* kTabNames[6] = {"Home", "Platforms", "Lists", "Search", "Local", "Settings"};
constexpr int kPlatformPageSize = 30;

void adjustScroll(int sel, int& scroll, int visibleRows) {
    if (sel < scroll) scroll = sel;
    if (sel >= scroll + visibleRows) scroll = sel - visibleRows + 1;
    if (scroll < 0) scroll = 0;
}

std::string shortPlatformTag(const std::string& rawSlug) {
    std::string s = EmulatorRegistry::canonicalSystemSlug(rawSlug);
    if (s == "gamegear") return "GG";
    if (s == "genesis") return "GEN";
    if (s == "turbografx16") return "TG16";
    if (s == "atari2600") return "2600";
    if (s == "atari7800") return "7800";
    if (s == "wonderswan") return "WS";
    if (s == "wonderswan-color") return "WSC";
    if (s == "segacd") return "SCD";
    if (s == "sega32x") return "32X";
    if (s == "psx") return "PS1";
    if (s == "lynx") return "LYNX";
    std::string up = s;
    for (char& c : up) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return up;
}

} // namespace

void RommAppPSP::renderFrame() {
    RommPalette pal = paletteForTheme(settings_.theme);
    gfx_.beginFrame(pal.nightHi);
    if (controls_.active()) {
        controls_.draw(gfx_, pal);
        gfx_.endFrame();
        return;
    }
    gfx_.fillRectGradientV(0, 0, kScreenW, kScreenH, pal.stageHi, pal.stageLo);

    renderHeaderBar(pal);

    switch (screen_) {
        case AppScreen::Onboarding:
            renderOnboarding(pal);
            break;
        case AppScreen::Library:
        case AppScreen::PlatformRoms:
        case AppScreen::CollectionRoms:
            renderLibrary(pal);
            break;
        case AppScreen::GameDetail:
            renderGameDetail(pal);
            break;
    }

    if (modal_ != ActiveModal::None) {
        renderModal(pal);
    }

    if (keyboard_.isOpen()) {
        keyboard_.render(gfx_, pal);
    }

    // Toast notification pill
    if (toastFrames_ > 0 && !toastMsg_.empty()) {
        int tw = std::min(440, gfx_.measureTextWidth(toastMsg_, 1.0f) + 20);
        int tx = (kScreenW - tw) / 2;
        int ty = kScreenH - 26;
        gfx_.fillRect(tx, ty, tw, 18, pal.ink.withAlpha(242));
        gfx_.drawRectOutline(tx, ty, tw, 18, pal.romm400, 1);
        gfx_.drawTextClipped(tx + 10, ty + 5, tw - 20, toastMsg_, pal.textPrimary, 1.0f);
    }

    gfx_.endFrame();
}

void RommAppPSP::drawProgressOverlayFrame(
    const std::string& title,
    const std::string& stage,
    float progress01,
    const std::string& detail
) {
    RommPalette pal = paletteForTheme(settings_.theme);
    gfx_.beginFrame(pal.nightHi);
    gfx_.fillRectGradientV(0, 0, kScreenW, kScreenH, pal.stageHi, pal.stageLo);

    int bx = 64, by = 78, bw = 352, bh = 114;
    gfx_.fillRect(bx, by, bw, bh, pal.cardSurface());
    gfx_.drawRectOutline(bx, by, bw, bh, pal.romm400, 1);
    gfx_.fillRect(bx, by, bw, 22, pal.romm600);
    gfx_.drawTextClipped(bx + 10, by + 7, bw - 20, title, ColorRGBA(255, 255, 255, 255), 1.1f);

    gfx_.drawTextClipped(bx + 12, by + 34, bw - 24, stage, pal.textPrimary, 1.0f);

    // Progress bar
    int px = bx + 12, py = by + 56, pw = bw - 24, ph = 14;
    gfx_.fillRect(px, py, pw, ph, pal.nightLo);
    gfx_.drawRectOutline(px, py, pw, ph, pal.cardBorder(), 1);
    if (progress01 >= 0.0f) {
        int fillW = static_cast<int>(std::clamp(progress01, 0.0f, 1.0f) * static_cast<float>(pw - 2));
        if (fillW > 0) gfx_.fillRect(px + 1, py + 1, fillW, ph - 2, pal.romm400);
        char pctBuf[16];
        std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", static_cast<int>(std::clamp(progress01, 0.0f, 1.0f) * 100.0f));
        gfx_.drawText(px + pw - 28, py + 3, pctBuf, ColorRGBA(255, 255, 255, 255), 1.0f);
    } else {
        // Indeterminate animated bar
        static int sAnim = 0;
        sAnim = (sAnim + 6) % (pw - 60);
        gfx_.fillRect(px + 1 + sAnim, py + 1, 58, ph - 2, pal.romm400);
    }

    if (!detail.empty()) {
        gfx_.drawTextClipped(bx + 12, by + 82, bw - 24, detail, pal.textSecondary, 1.0f);
    }
    gfx_.endFrame();
}

void RommAppPSP::renderHeaderBar(const RommPalette& pal) {
    gfx_.fillRect(0, 0, kScreenW, 24, pal.ink);
    gfx_.drawHLine(0, 24, kScreenW, pal.romm500.withAlpha(140));

    gfx_.drawText(6, 8, "ROMMULUS", pal.romm300, 1.0f);

    if (screen_ == AppScreen::Library) {
        int tx = 68;
        for (int i = 0; i < 6; ++i) {
            bool active = (static_cast<int>(activeTab_) == i);
            int w = gfx_.measureTextWidth(kTabNames[i], 1.0f) + 8;
            if (active) {
                gfx_.fillRect(tx, 3, w, 18, pal.romm500);
            }
            gfx_.drawText(tx + 4, 8, kTabNames[i],
                          active ? ColorRGBA(255, 255, 255, 255) : pal.textSecondary, 1.0f);
            tx += w + 2;
        }
    } else if (screen_ == AppScreen::PlatformRoms) {
        gfx_.drawTextClipped(68, 8, 280, "Platform > " + currentPlatformName_, pal.textPrimary, 1.0f);
    } else if (screen_ == AppScreen::CollectionRoms) {
        gfx_.drawTextClipped(68, 8, 280, "Collection > " + currentCollectionName_, pal.textPrimary, 1.0f);
    } else if (screen_ == AppScreen::GameDetail) {
        gfx_.drawTextClipped(68, 8, 280, detail_.platformDisplayName, pal.textSecondary, 1.0f);
    }

    // Right-aligned telemetry: Battery + Clock + Wi-Fi (guaranteed zero overlap)
    char batBuf[16];
    std::snprintf(batBuf, sizeof(batBuf), "%d%%%s", telemetry_.batteryPercent, telemetry_.charging ? "+" : "");
    ColorRGBA batCol = telemetry_.batteryPercent <= 15 ? pal.badgeDanger() : pal.textPrimary;
    int rx = kScreenW - 6;
    int bw = gfx_.measureTextWidth(batBuf, 1.0f);
    rx -= bw;
    gfx_.drawText(rx, 8, batBuf, batCol, 1.0f);

    if (!telemetry_.clockText.empty()) {
        int cw = gfx_.measureTextWidth(telemetry_.clockText, 1.0f);
        rx -= (cw + 8);
        gfx_.drawText(rx, 8, telemetry_.clockText, pal.textSecondary, 1.0f);
    }

    std::string wifiTag = telemetry_.wifiConnected ? "WiFi" : (telemetry_.wlanSwitchOn ? "Off" : "WLAN0");
    ColorRGBA wifiCol = telemetry_.wifiConnected ? pal.badgeSuccess() : pal.badgeWarning();
    int ww = gfx_.measureTextWidth(wifiTag, 1.0f);
    rx -= (ww + 8);
    gfx_.drawText(rx, 8, wifiTag, wifiCol, 1.0f);
}

void RommAppPSP::renderOnboarding(const RommPalette& pal) {
    // Left form panel (x=12..298)
    gfx_.fillRect(12, 34, 286, 224, pal.cardSurface());
    gfx_.drawRectOutline(12, 34, 286, 224, pal.cardBorder(), 1);
    gfx_.drawText(22, 42, "Connect to RomM Server", pal.romm200, 1.2f);

    struct Field { const char* label; std::string value; bool isBtn; };
    Field fields[6] = {
        {"Server URL", inputServerUrl_, false},
        {"Username", inputUsername_.empty() ? "(press X to enter)" : inputUsername_, false},
        {"Password", inputPassword_.empty() ? "(press X to enter)" : std::string(inputPassword_.size(), '*'), false},
        {"Sign In with Password", "", true},
        {"Phone / QR Code Sign-In (RomM 5.1+)", "", true},
        {"Browse Local SD (Offline)", "", true}
    };

    int y = 64;
    for (int i = 0; i < 6; ++i) {
        bool focused = (onboardingFocus_ == i);
        int h = fields[i].isBtn ? 24 : 28;
        ColorRGBA bg = focused ? pal.romm500 : pal.nightLo;
        ColorRGBA fg = focused ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary;
        gfx_.fillRect(22, y, 266, h, bg);
        gfx_.drawRectOutline(22, y, 266, h, focused ? pal.romm200 : pal.cardBorder(), 1);

        if (fields[i].isBtn) {
            std::string txt = std::string(fields[i].label) + fields[i].value;
            gfx_.drawTextClipped(30, y + 8, 250, txt, fg, 1.0f);
        } else {
            gfx_.drawText(28, y + 4, fields[i].label, focused ? pal.romm200 : pal.textSecondary, 1.0f);
            gfx_.drawTextClipped(28, y + 16, 252, fields[i].value, fg, 1.0f);
        }
        y += h + 6;
    }

    // Right panel: QR Code or Welcome info (x=308..468)
    gfx_.fillRect(308, 34, 160, 224, pal.cardSurface());
    gfx_.drawRectOutline(308, 34, 160, 224, pal.cardBorder(), 1);

    if (qrAuthActive_ && qrMatrix_.size > 0) {
        gfx_.drawText(322, 42, "Scan with Phone", pal.romm200, 1.1f);
        gfx_.drawQrCode(qrMatrix_, 322, 60, 132);
        gfx_.drawText(322, 200, "Code: " + qrInfo_.userCode, pal.textPrimary, 1.1f);
        gfx_.drawText(322, 218, "Waiting for approval...", pal.textSecondary, 0.9f);
        gfx_.drawText(322, 236, "Press O to cancel", pal.textSecondary, 0.9f);
    } else {
        gfx_.drawText(320, 46, "RomMulus PSP", pal.romm200, 1.3f);
        gfx_.drawText(320, 64, "v" ROMMPSP_APP_VERSION, pal.textSecondary, 1.0f);
        gfx_.drawTextWrapped(
            320, 84, 138, 8,
            "Play native PSP ISOs, PS1 POPS games, and retro classics from your self-hosted RomM server with cloud save sync.",
            pal.textSecondary, 1.0f, 12
        );
        if (!onboardingStatus_.empty()) {
            gfx_.drawTextWrapped(320, 198, 138, 4, onboardingStatus_, pal.badgeWarning(), 0.95f, 11);
        }
    }
}

void RommAppPSP::renderLibrary(const RommPalette& pal) {
    if (screen_ == AppScreen::PlatformRoms) {
        renderRomListSplit(pal, currentPlatformName_, platformRoms_, platformRomsTotal_, platRomSel_, platRomScroll_, true);
        return;
    }
    if (screen_ == AppScreen::CollectionRoms) {
        renderRomListSplit(pal, currentCollectionName_, collectionRoms_, static_cast<int>(collectionRoms_.size()), collRomSel_, collRomScroll_, false);
        return;
    }

    switch (activeTab_) {
        case MainTab::Home: {
            const auto& list = (homeShelfIdx_ == 0) ? continueRoms_ : recentRoms_;
            std::string hdr = (homeShelfIdx_ == 0)
                ? "Continue Playing  (/^: Recently Added)"
                : "Recently Added  (/^: Continue Playing)";
            renderRomListSplit(pal, hdr, list, static_cast<int>(list.size()), homeSel_, homeScroll_, false);
            break;
        }
        case MainTab::Platforms:
            renderPlatformsTab(pal);
            break;
        case MainTab::Collections:
            renderCollectionsTab(pal);
            break;
        case MainTab::Search:
            renderSearchTab(pal);
            break;
        case MainTab::Local:
            renderLocalTab(pal);
            break;
        case MainTab::Settings:
            renderSettingsTab(pal);
            break;
    }
}

void RommAppPSP::renderRomListSplit(
    const RommPalette& pal,
    const std::string& header,
    const std::vector<LibraryRom>& roms,
    int total,
    int& selIdx,
    int& scrollIdx,
    bool canPaginate
) {
    // Left list pane: x=8..304, y=30..254
    gfx_.fillRect(8, 30, 296, 224, pal.cardSurface());
    gfx_.drawRectOutline(8, 30, 296, 224, pal.cardBorder(), 1);
    gfx_.drawTextClipped(16, 36, 280, header, pal.romm200, 1.0f);
    gfx_.drawHLine(12, 48, 288, pal.cardBorder());

    constexpr int kVisible = 9;
    constexpr int kRowH = 21;
    int n = static_cast<int>(roms.size());
    if (selIdx >= n) selIdx = std::max(0, n - 1);
    adjustScroll(selIdx, scrollIdx, kVisible);

    if (n == 0) {
        gfx_.drawText(20, 70, offlineMode_ ? "Offline — check Local tab" : "No games here yet", pal.textSecondary, 1.0f);
    } else {
        for (int i = 0; i < kVisible && (scrollIdx + i) < n; ++i) {
            int idx = scrollIdx + i;
            const auto& r = roms[static_cast<size_t>(idx)];
            int ry = 52 + i * kRowH;
            bool focused = (idx == selIdx);
            if (focused) {
                gfx_.fillRect(12, ry, 288, kRowH - 2, pal.romm500);
            }
            gfx_.drawTextClipped(
                18, ry + 6, 224, titleWithDemoTag(r.title, r.fsName),
                focused ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary, 1.0f
            );
            std::string tag = shortPlatformTag(r.platformSlug);
            gfx_.drawTextClipped(250, ry + 6, 46, tag, focused ? pal.romm200 : pal.textSecondary, 0.9f);
        }
    }

    // Bottom hint bar
    std::string hint = canPaginate
        ? ("Page " + std::to_string(platformOffset_ / kPlatformPageSize + 1) +
           " (" + std::to_string(total) + " total)   L/R: Page   X: Open   O: Back")
        : "L/R: Tabs   X: Details   []: Search   /^: Switch Shelf";
    gfx_.drawTextClipped(12, 258, 456, hint, pal.textSecondary, 0.95f);

    const LibraryRom* focusedRom = (n > 0 && selIdx >= 0 && selIdx < n) ? &roms[static_cast<size_t>(selIdx)] : nullptr;
    renderShowcasePane(pal, focusedRom);
}

void RommAppPSP::renderShowcasePane(const RommPalette& pal, const LibraryRom* rom) {
    // Right showcase pane: x=312..472 (w=160, h=224)
    gfx_.fillRect(312, 30, 160, 224, pal.cardSurface());
    gfx_.drawRectOutline(312, 30, 160, 224, pal.cardBorder(), 1);

    if (!rom) {
        gfx_.drawText(338, 130, "No selection", pal.textSecondary, 1.0f);
        return;
    }

    RectI artBox{328, 38, 128, 128};

    std::string coverUrl = rom->boxArt.bestThumbnailUrl();
    if (coverUrl.empty()) coverUrl = rom->coverSmallUrl.empty() ? rom->coverUrl : rom->coverSmallUrl;
    if (const PspTexture* tex = texCache_.getOrRequest(coverUrl, false)) {
        RectI fitted = gfx_.drawTextureFit(*tex, artBox);
        if (fitted.w > 0 && fitted.h > 0) {
            gfx_.drawRectOutline(fitted.x - 1, fitted.y - 1, fitted.w + 2, fitted.h + 2, pal.cardBorder(), 1);
        }
    } else {
        RectI ph{artBox.x + 20, artBox.y + 12, 88, 104};
        ColorRGBA spine = spineColorForPlatform(rom->platformSlug);
        gfx_.fillRect(ph.x, ph.y, ph.w, ph.h, spine);
        gfx_.drawRectOutline(ph.x - 1, ph.y - 1, ph.w + 2, ph.h + 2, pal.cardBorder(), 1);
        gfx_.drawTextWrapped(ph.x + 6, ph.y + 26, ph.w - 12, 4, rom->title, ColorRGBA(255, 255, 255, 255), 0.9f, 11);
    }

    gfx_.drawTextWrapped(320, 174, 144, 2, rom->title, pal.textPrimary, 1.0f, 11);
    std::string meta = rom->platformDisplayName;
    if (rom->fileSizeBytes > 0) meta += " - " + PlatformPSP::formatBytesShort(rom->fileSizeBytes);
    gfx_.drawTextClipped(320, 200, 144, meta, pal.romm300, 0.95f);

    bool installed = false;
    bool pendingChd = false;
    if (rom->id > 0) {
        for (const auto& c : cachedRoms_) {
            if (c.romId == rom->id) {
                pendingChd = PlatformPSP::isPspChd(c.platformSlug, c.localPath);
                installed = !pendingChd;
                break;
            }
        }
    } else if (activeTab_ == MainTab::Local) {
        pendingChd = PlatformPSP::isPspChd(rom->platformSlug, rom->fsName);
        installed = !pendingChd;
    }
    gfx_.drawText(320, 216, pendingChd ? "[CHD ON SD]" : (installed ? "[INSTALLED ON SD]" : "[CLOUD LIBRARY]"),
                  installed ? pal.badgeSuccess() : pal.textSecondary, 1.0f);
    gfx_.drawTextClipped(320, 232, 144, rom->fsName, pal.textSecondary, 0.85f);
}

void RommAppPSP::renderPlatformsTab(const RommPalette& pal) {
    gfx_.fillRect(8, 30, 464, 224, pal.cardSurface());
    gfx_.drawRectOutline(8, 30, 464, 224, pal.cardBorder(), 1);
    gfx_.drawText(16, 36, "Platforms (" + std::to_string(platforms_.size()) + ")", pal.romm200, 1.0f);
    gfx_.drawHLine(12, 48, 456, pal.cardBorder());

    constexpr int kVisible = 9;
    constexpr int kRowH = 21;
    int n = static_cast<int>(platforms_.size());
    adjustScroll(platSel_, platScroll_, kVisible);

    for (int i = 0; i < kVisible && (platScroll_ + i) < n; ++i) {
        int idx = platScroll_ + i;
        const auto& p = platforms_[static_cast<size_t>(idx)];
        int ry = 52 + i * kRowH;
        bool focused = (idx == platSel_);
        if (focused) gfx_.fillRect(12, ry, 456, kRowH - 2, pal.romm500);

        // Console color dot
        gfx_.fillRect(18, ry + 5, 8, 9, spineColorForPlatform(p.slug));
        gfx_.drawTextClipped(32, ry + 6, 260, p.displayName,
                             focused ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary, 1.0f);
        bool localPlay = EmulatorRegistry::isPlayablePlatform(p.slug);
        bool canStrm = streamingConfig_.isPlatformStreamable(p.slug);
        if (!localPlay && canStrm) {
            gfx_.drawText(302, ry + 6, "[STREAM]", focused ? pal.romm200 : pal.badgeSuccess(), 0.9f);
        } else if (localPlay && canStrm) {
            gfx_.drawText(302, ry + 6, "[SD+STRM]", focused ? pal.romm200 : pal.romm300, 0.85f);
        }
        std::string cnt = std::to_string(p.romCount) + " games";
        gfx_.drawText(396, ry + 6, cnt, focused ? pal.romm200 : pal.textSecondary, 0.95f);
    }
    gfx_.drawText(12, 258, "L/R: Tabs   D-Pad: Select   X: Browse Platform   []: Search", pal.textSecondary, 0.95f);
}

void RommAppPSP::renderCollectionsTab(const RommPalette& pal) {
    gfx_.fillRect(8, 30, 464, 224, pal.cardSurface());
    gfx_.drawRectOutline(8, 30, 464, 224, pal.cardBorder(), 1);
    gfx_.drawText(16, 36, "Collections (" + std::to_string(collections_.size()) + ")", pal.romm200, 1.0f);
    gfx_.drawHLine(12, 48, 456, pal.cardBorder());

    constexpr int kVisible = 9;
    constexpr int kRowH = 21;
    int n = static_cast<int>(collections_.size());
    adjustScroll(collSel_, collScroll_, kVisible);

    if (n == 0) {
        gfx_.drawText(20, 72, "No collections found on server", pal.textSecondary, 1.0f);
    } else {
        for (int i = 0; i < kVisible && (collScroll_ + i) < n; ++i) {
            int idx = collScroll_ + i;
            const auto& c = collections_[static_cast<size_t>(idx)];
            int ry = 52 + i * kRowH;
            bool focused = (idx == collSel_);
            if (focused) gfx_.fillRect(12, ry, 456, kRowH - 2, pal.romm500);
            gfx_.drawTextClipped(18, ry + 6, 350, (c.isFavorite ? "* " : "") + c.name,
                                 focused ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary, 1.0f);
            gfx_.drawText(400, ry + 6, std::to_string(c.romCount) + " games",
                          focused ? pal.romm200 : pal.textSecondary, 0.95f);
        }
    }
    gfx_.drawText(12, 258, "L/R: Tabs   X: Open Collection   []: Search", pal.textSecondary, 0.95f);
}

void RommAppPSP::renderSearchTab(const RommPalette& pal) {
    std::string hdr = searchQuery_.empty()
        ? "Search  (Press X or /^ to type query)"
        : ("Search: \"" + searchQuery_ + "\"  (/^: Edit)");
    renderRomListSplit(pal, hdr, searchResults_, searchTotal_, searchSel_, searchScroll_, false);
}

void RommAppPSP::renderLocalTab(const RommPalette& pal) {
    // Split-screen Local SD list (left) + Cached Cover Showcase (right, works offline!)
    gfx_.fillRect(8, 30, 296, 224, pal.cardSurface());
    gfx_.drawRectOutline(8, 30, 296, 224, pal.cardBorder(), 1);
    gfx_.drawTextClipped(16, 36, 280, "Local SD (" + std::to_string(localScanned_.size()) + ")  /^: Rescan", pal.romm200, 1.0f);
    gfx_.drawHLine(12, 48, 288, pal.cardBorder());

    constexpr int kVisible = 9;
    constexpr int kRowH = 21;
    int n = static_cast<int>(localScanned_.size());
    if (localSel_ >= n) localSel_ = std::max(0, n - 1);
    adjustScroll(localSel_, localScroll_, kVisible);

    if (n == 0) {
        gfx_.drawText(20, 72, "No local games in ISO/ or ROMS/", pal.textSecondary, 1.0f);
    } else {
        for (int i = 0; i < kVisible && (localScroll_ + i) < n; ++i) {
            int idx = localScroll_ + i;
            const auto& r = localScanned_[static_cast<size_t>(idx)];
            int ry = 52 + i * kRowH;
            bool focused = (idx == localSel_);
            if (focused) gfx_.fillRect(12, ry, 288, kRowH - 2, pal.romm500);
            std::string label = r.headerTitle.empty() ? r.fileStem : r.headerTitle;
            for (const auto& c : cachedRoms_) {
                if (c.localPath == r.filePath && !c.title.empty()) { label = c.title; break; }
            }
            gfx_.fillRect(16, ry + 5, 6, 9, spineColorForPlatform(r.platformSlug));
            gfx_.drawTextClipped(28, ry + 6, 214, titleWithDemoTag(label, r.fileName),
                                 focused ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary, 1.0f);
            gfx_.drawTextClipped(250, ry + 6, 46, shortPlatformTag(r.platformSlug),
                                 focused ? pal.romm200 : pal.textSecondary, 0.9f);
        }
    }

    // Right showcase pane with cached .ptex cover art!
    if (n > 0 && localSel_ >= 0 && localSel_ < n) {
        const auto& sel = localScanned_[static_cast<size_t>(localSel_)];
        LibraryRom synth;
        synth.title = sel.headerTitle.empty() ? sel.fileStem : sel.headerTitle;
        synth.fsName = sel.fileName;
        synth.platformSlug = sel.platformSlug;
        synth.platformDisplayName = sel.platformSlug;
        synth.fileSizeBytes = sel.fileSizeBytes;
        for (const auto& c : cachedRoms_) {
            if (c.localPath == sel.filePath) {
                synth.id = c.romId;
                if (!c.title.empty()) synth.title = c.title;
                if (!c.platformDisplayName.empty()) synth.platformDisplayName = c.platformDisplayName;
                if (!c.coverPath.empty()) synth.boxArt.coverSmall = c.coverPath;
                break;
            }
        }
        renderShowcasePane(pal, &synth);
    } else {
        renderShowcasePane(pal, nullptr);
    }
    gfx_.drawText(12, 258, "X: Launch / Details   /^: Rescan SD   L/R: Tabs", pal.textSecondary, 1.0f);
}

void RommAppPSP::renderSettingsTab(const RommPalette& pal) {
    gfx_.fillRect(8, 30, 464, 224, pal.cardSurface());
    gfx_.drawRectOutline(8, 30, 464, 224, pal.cardBorder(), 1);
    std::string ramInfo = "Free RAM: " + PlatformPSP::formatBytesShort(telemetry_.freeRamBytes) +
                          (telemetry_.isSlim64Mb ? " (64MB)" : " (32MB PSP-1000)");
    gfx_.drawText(16, 36, "Settings  -  " + ramInfo, pal.romm200, 1.0f);
    gfx_.drawHLine(12, 48, 456, pal.cardBorder());

    std::string items[kSettingsItemCount] = {
        std::string("Theme: ") + themeDisplayName(settings_.theme),
        std::string("Auto-Sync Cloud Saves: ") + (settings_.autoSyncSaves ? "ON" : "OFF"),
        std::string("Show Unsupported Platforms: ") + (settings_.showUnsupportedSystems ? "ON" : "OFF"),
        std::string("GBA Emulator: ") + (settings_.preferStandaloneGba ? "TempGBA4PSP-mod" : "RetroArch gpSP"),
        std::string("Genesis/SMS/CD: ") + (settings_.preferStandaloneGenesis ? "PicoDrive v2.05" : "RetroArch PicoDrive"),
        std::string("NES Emulator: ") + (settings_.preferQuickNes ? "QuickNES (60 FPS)" : "FCEUmm (FDS)"),
        "Open PSP Emulator Manager...",
        "Open BIOS / Firmware Manager...",
        "Controls (Streams / Built-In Cores)...",
        "Clear Cover Art Cache (" + PlatformPSP::formatBytesShort(cachedCoverBytes_) + ")",
        "Reconnect Wi-Fi (" + (telemetry_.ipAddress.empty() ? "Disconnected" : telemetry_.ipAddress) + ")",
        "Sign Out (" + settings_.username + ")"
    };

    constexpr int kVisible = 9;
    constexpr int kRowH = 21;
    adjustScroll(settingsSel_, settingsScroll_, kVisible);

    for (int i = 0; i < kVisible && (settingsScroll_ + i) < kSettingsItemCount; ++i) {
        int idx = settingsScroll_ + i;
        int ry = 52 + i * kRowH;
        bool focused = (idx == settingsSel_);
        if (focused) gfx_.fillRect(12, ry, 456, kRowH - 2, pal.romm500);
        gfx_.drawTextClipped(18, ry + 6, 440, items[idx],
                             focused ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary, 1.0f);
    }
    gfx_.drawText(12, 258, "X: Toggle / Open   L/R: Tabs   RomMulus PSP v" ROMMPSP_APP_VERSION, pal.textSecondary, 1.0f);
}

void RommAppPSP::renderGameDetail(const RommPalette& pal) {
    // Left showcase pane: Crisp, instant 2D cover card (reuses coverSmall from list cache!)
    RectI boxPane{10, 30, 186, 222};
    gfx_.fillRect(boxPane.x, boxPane.y, boxPane.w, boxPane.h, pal.cardSurface());
    gfx_.drawRectOutline(boxPane.x, boxPane.y, boxPane.w, boxPane.h, pal.cardBorder(), 1);

    std::string coverUrl = detail_.boxArt.bestThumbnailUrl();
    const PspTexture* coverTex = texCache_.getOrRequest(coverUrl, true);

    RectI viewRect{boxPane.x + 14, boxPane.y + 10, 158, 158};
    if (coverTex) {
        RectI fitted = gfx_.drawTextureFit(*coverTex, viewRect);
        if (fitted.w > 0 && fitted.h > 0) {
            gfx_.drawRectOutline(fitted.x - 1, fitted.y - 1, fitted.w + 2, fitted.h + 2, pal.cardBorder(), 1);
        }
    } else {
        RectI ph{viewRect.x + 24, viewRect.y + 12, viewRect.w - 48, viewRect.h - 24};
        gfx_.fillRect(ph.x, ph.y, ph.w, ph.h, spineColorForPlatform(detail_.platformSlug));
        gfx_.drawRectOutline(ph.x - 1, ph.y - 1, ph.w + 2, ph.h + 2, pal.cardBorder(), 1);
        gfx_.drawTextWrapped(ph.x + 6, ph.y + 40, ph.w - 12, 4, detail_.title,
                             ColorRGBA(255, 255, 255, 255), 1.0f, 11);
    }

    // Metadata strip under cover
    std::string tag = EmulatorRegistry::canonicalSystemSlug(detail_.platformSlug);
    if (!detailDiscId_.empty()) tag += " | " + detailDiscId_;
    if (!detail_.releaseYear().empty()) tag += " | " + detail_.releaseYear();
    gfx_.drawTextClipped(boxPane.x + 10, boxPane.y + 176, boxPane.w - 20, tag, pal.romm300, 1.0f);
    gfx_.drawTextWrapped(boxPane.x + 10, boxPane.y + 192, boxPane.w - 20, 2, detail_.fsName, pal.textSecondary, 1.0f, 11);

    // Right info + action deck (x=204..470, y=30..252)
    gfx_.fillRect(204, 30, 266, 222, pal.cardSurface());
    gfx_.drawRectOutline(204, 30, 266, 222, pal.cardBorder(), 1);

    gfx_.drawTextWrapped(214, 38, 246, 2, titleWithDemoTag(detail_.title, detail_.fsName), pal.textPrimary, 1.0f, 12);

    bool playable = isDetailPlayableLocally();
    bool streamable = canStreamDetail();
    const bool pendingChd = PlatformPSP::isPspChd(detail_.platformSlug, detailLocalPath_);
    const bool installed = !detailLocalPath_.empty() && !pendingChd;
    std::string statusLine = pendingChd ? "CHD on SD - needs ISO" : installed ? "Installed on SD"
        : (playable ? "Cloud Only" : (streamable ? "Remote Streaming (ME H.264)" : "Unsupported on PSP"));
    if (detail_.fileSizeBytes > 0) statusLine += " (" + PlatformPSP::formatBytesShort(detail_.fileSizeBytes) + ")";
    gfx_.drawTextClipped(214, 66, 246, statusLine,
                         (installed || streamable) ? pal.badgeSuccess() : pal.textSecondary, 1.0f);

    if (!detail_.summary.empty()) {
        gfx_.drawTextWrapped(214, 80, 246, 3, detail_.summary, pal.textSecondary, 0.95f, 10);
    }

    const EmulatorDescriptor* emu = EmulatorRegistry::primaryEmulatorForPlatform(detail_.platformSlug, settings_);
    size_t psxMultiDiscs = 0;
    if (!installed && EmulatorRegistry::canonicalSystemSlug(detail_.platformSlug) == "psx") {
        psxMultiDiscs = collectPsxSiblingDiscs(detail_).size();
        if (psxMultiDiscs < 2) psxMultiDiscs = collectPsxMultiFileDiscs(detail_).size();
    }
    std::string playLabel = pendingChd ? "Convert & Play" : installed ? "Play Now"
        : (psxMultiDiscs >= 2 ? ("Download & Play (" + std::to_string(psxMultiDiscs) + " Discs)") : "Download & Play");
    if (emu && psxMultiDiscs < 2) playLabel += " (" + emu->displayName + ")";

    std::vector<std::string> actions;
    if (playable) actions.push_back(playLabel);
    if (streamable) {
        actions.push_back("Stream Game (" + std::to_string(settings_.streamWidth) + "x" +
                          std::to_string(settings_.streamHeight) + " Remote)");
    }
    if (playable) {
        actions.push_back(detailLocalPath_.empty()
                              ? (psxMultiDiscs >= 2 ? ("Download All " + std::to_string(psxMultiDiscs) + " Discs")
                                                    : std::string("Download ROM Only"))
                              : std::string("Delete Local ROM"));
        actions.push_back("Sync Cloud Save Now");
        actions.push_back("Choose Cloud Save / Start Fresh...");
    }
    actions.push_back(detailIsFavorite_ ? "Remove from Favorites" : "Add to Favorites");

    int nActs = static_cast<int>(actions.size());
    if (detailActionIdx_ >= nActs) detailActionIdx_ = 0;
    int btnH = (nActs >= 6) ? 18 : 21;
    int stepY = (nActs >= 6) ? 21 : 24;
    int ay = (nActs >= 6) ? 118 : 124;
    for (int i = 0; i < nActs; ++i) {
        bool focused = (detailActionIdx_ == i);
        ColorRGBA bg = focused ? (i == 0 ? pal.badgeSuccess() : pal.romm500) : pal.nightLo;
        gfx_.fillRect(214, ay, 246, btnH, bg);
        gfx_.drawRectOutline(214, ay, 246, btnH, focused ? pal.romm200 : pal.cardBorder(), 1);
        gfx_.drawTextClipped(222, ay + (btnH - 7) / 2, 230, actions[static_cast<size_t>(i)],
                             focused ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary, 0.95f);
        ay += stepY;
    }

    gfx_.drawText(12, 258, "X: Activate   O: Back", pal.textSecondary, 1.0f);
}

void RommAppPSP::renderModal(const RommPalette& pal) {
    gfx_.fillRect(0, 0, kScreenW, kScreenH, ColorRGBA(0, 0, 0, 170));
    int mx = 40, my = 28, mw = 400, mh = 216;
    gfx_.fillRect(mx, my, mw, mh, pal.nightLo);
    gfx_.drawRectOutline(mx, my, mw, mh, pal.romm400, 1);

    switch (modal_) {
        case ActiveModal::PopsSetup:
            gfx_.fillRect(mx, my, mw, 22, pal.romm600);
            gfx_.drawText(mx + 10, my + 7, "First PS1 launch", ColorRGBA(255, 255, 255, 255), 1.05f);
            gfx_.drawText(mx + 12, my + 42, "The PSP needs to create its memory cards.", pal.textPrimary, 1.0f);
            gfx_.drawText(mx + 12, my + 74, "1. Start the game and wait for the title screen.", pal.textPrimary, 0.95f);
            gfx_.drawText(mx + 12, my + 96, "2. Press HOME and quit without saving.", pal.textPrimary, 0.95f);
            gfx_.drawText(mx + 12, my + 118, "3. Reopen RomMulus online to restore your save.", pal.textPrimary, 0.95f);
            gfx_.drawText(mx + 12, my + 156, "This launch won't upload anything.", pal.textSecondary, 0.95f);
            gfx_.drawText(mx + 10, my + mh - 16, "X: Start setup   O: Cancel", pal.textSecondary, 0.9f);
            break;
        case ActiveModal::StreamRecovery: {
            gfx_.fillRect(mx, my, mw, 22, pal.romm600);
            gfx_.drawText(mx + 10, my + 7, "Stream Already Running", ColorRGBA(255, 255, 255, 255), 1.05f);
            const auto& name = recoverableStream_.romName;
            gfx_.drawTextClipped(mx + 12, my + 40, mw - 24, "Playing: " + (name.empty() ? recoverableStream_.platform : name),
                                 pal.textPrimary, 1.0f);
            gfx_.drawTextClipped(mx + 12, my + 62, mw - 24, "Requested: " + detail_.title, pal.textSecondary, 1.0f);
            const char* options[] = {"Reconnect to active stream", "End stream and start requested game"};
            for (int i = 0; i < 2; ++i) {
                int y = my + 92 + i * 32;
                gfx_.fillRect(mx + 14, y, mw - 28, 24, recoverySel_ == i ? pal.romm500 : pal.cardSurface());
                gfx_.drawText(mx + 22, y + 8, options[i], pal.textPrimary, 1.0f);
            }
            gfx_.drawText(mx + 10, my + mh - 16, "X: Confirm   O: Leave stream running", pal.textSecondary, 0.9f);
            break;
        }
        case ActiveModal::SavePicker: {
            gfx_.fillRect(mx, my, mw, 22, pal.romm600);
            gfx_.drawText(mx + 10, my + 7, "Choose Cloud Save", ColorRGBA(255, 255, 255, 255), 1.05f);
            int total = 2 + static_cast<int>(savePickerList_.size());
            int start = std::max(0, savePickerSel_ - 6);
            for (int i = 0; i < 7 && (start + i) < total; ++i) {
                int idx = start + i;
                int ry = my + 30 + i * 22;
                bool focused = (idx == savePickerSel_);
                if (focused) gfx_.fillRect(mx + 8, ry, mw - 16, 20, pal.romm500);
                std::string label;
                if (idx == 0) label = "Latest Synced Save (Auto)";
                else if (idx == 1) label = "Start Fresh (Skip Cloud Pull)";
                else {
                    const auto& sv = savePickerList_[static_cast<size_t>(idx - 2)];
                    label = (sv.slot.empty() ? "[unslotted]" : ("[" + sv.slot + "]")) + " " +
                            sv.fileName + "  (" + sv.updatedAtIso.substr(0, 10) + ")";
                }
                gfx_.drawTextClipped(mx + 14, ry + 6, mw - 28, label,
                                     focused ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary, 0.95f);
            }
            gfx_.drawText(mx + 10, my + mh - 16, "X: Launch with Save   O: Cancel", pal.textSecondary, 0.9f);
            break;
        }
        case ActiveModal::SaveConflict: {
            gfx_.fillRect(mx, my, mw, 22, pal.badgeWarning());
            gfx_.drawText(mx + 10, my + 7, "Cloud Save Conflict", ColorRGBA(10, 10, 10, 255), 1.05f);
            gfx_.drawTextWrapped(mx + 12, my + 32, mw - 24, 2,
                                 activeConflict_.romTitle + ": " + activeConflict_.reason,
                                 pal.textPrimary, 1.0f, 12);
            gfx_.drawText(mx + 12, my + 66, "Local: " + PlatformPSP::formatBytesShort(activeConflict_.localSizeBytes) +
                          "  (" + activeConflict_.localUpdatedAt.substr(0, 16) + ")", pal.textSecondary, 0.95f);
            gfx_.drawText(mx + 12, my + 82, "Cloud: " + activeConflict_.serverFileName +
                          "  (" + activeConflict_.serverUpdatedAt.substr(0, 16) + ")", pal.textSecondary, 0.95f);

            const char* opts[2] = {"Keep Local Save (Upload to RomM)", "Use Cloud Save (Backup & Overwrite Local)"};
            for (int i = 0; i < 2; ++i) {
                int ry = my + 114 + i * 32;
                bool focused = (conflictSel_ == i);
                gfx_.fillRect(mx + 14, ry, mw - 28, 24, focused ? pal.romm500 : pal.cardSurface());
                gfx_.drawRectOutline(mx + 14, ry, mw - 28, 24, focused ? pal.romm200 : pal.cardBorder(), 1);
                gfx_.drawText(mx + 22, ry + 8, opts[i], focused ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary, 1.0f);
            }
            gfx_.drawText(mx + 10, my + mh - 16, "X: Confirm   O: Cancel", pal.textSecondary, 0.9f);
            break;
        }
        case ActiveModal::EmulatorManager: {
            gfx_.fillRect(mx, my, mw, 22, pal.romm600);
            gfx_.drawText(mx + 10, my + 7, "PSP Emulator Manager", ColorRGBA(255, 255, 255, 255), 1.05f);
            int n = static_cast<int>(emuStatusList_.size());
            constexpr int kVis = 7;
            adjustScroll(emuMgrSel_, emuMgrScroll_, kVis);
            for (int i = 0; i < kVis && (emuMgrScroll_ + i) < n; ++i) {
                int idx = emuMgrScroll_ + i;
                const auto& st = emuStatusList_[static_cast<size_t>(idx)];
                int ry = my + 30 + i * 22;
                bool focused = (idx == emuMgrSel_);
                if (focused) gfx_.fillRect(mx + 8, ry, mw - 16, 20, pal.romm500);
                gfx_.drawTextClipped(mx + 14, ry + 6, 270, st.descriptor->displayName,
                                     focused ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary, 0.95f);
                std::string badge = st.descriptor->isBuiltInHardware ? "[CFW]" : (st.installed ? "[OK]" : "[INSTALL]");
                ColorRGBA bcol = st.installed ? pal.badgeSuccess() : pal.badgeWarning();
                gfx_.drawText(mx + mw - 76, ry + 6, badge, focused ? ColorRGBA(255, 255, 255, 255) : bcol, 0.95f);
            }
            gfx_.drawText(mx + 10, my + mh - 16, "X: Download / Reinstall over Wi-Fi   O: Close", pal.textSecondary, 0.9f);
            break;
        }
        case ActiveModal::BiosManager: {
            gfx_.fillRect(mx, my, mw, 22, pal.romm600);
            gfx_.drawText(mx + 10, my + 7, "BIOS / Firmware Manager", ColorRGBA(255, 255, 255, 255), 1.05f);
            int n = static_cast<int>(biosList_.size());
            if (n == 0) {
                gfx_.drawText(mx + 16, my + 50, "No firmware files found on RomM server", pal.textSecondary, 1.0f);
            } else {
                constexpr int kVis = 7;
                adjustScroll(biosMgrSel_, biosMgrScroll_, kVis);
                for (int i = 0; i < kVis && (biosMgrScroll_ + i) < n; ++i) {
                    int idx = biosMgrScroll_ + i;
                    const auto& fw = biosList_[static_cast<size_t>(idx)];
                    int ry = my + 30 + i * 22;
                    bool focused = (idx == biosMgrSel_);
                    if (focused) gfx_.fillRect(mx + 8, ry, mw - 16, 20, pal.romm500);
                    gfx_.drawTextClipped(mx + 14, ry + 6, 300, fw.fileName,
                                         focused ? ColorRGBA(255, 255, 255, 255) : pal.textPrimary, 0.95f);
                    gfx_.drawText(mx + mw - 72, ry + 6, PlatformPSP::formatBytesShort(fw.sizeBytes),
                                  focused ? pal.romm200 : pal.textSecondary, 0.9f);
                }
            }
            gfx_.drawText(mx + 10, my + mh - 16, "X: Download BIOS to SD   O: Close", pal.textSecondary, 1.0f);
            break;
        }
        case ActiveModal::None:
            break;
    }
}

} // namespace rommpsp
