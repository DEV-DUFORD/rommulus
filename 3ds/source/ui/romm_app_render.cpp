#include "romm_app.hpp"
#include <libretro.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace romm3ds {

namespace {

constexpr int kPageSize = 30;

std::string truncateText(const std::string& s, size_t maxChars) {
    if (s.size() <= maxChars) return s;
    if (maxChars <= 3) return s.substr(0, maxChars);
    return s.substr(0, maxChars - 3) + "...";
}

// Smoothly marquee-scrolls long game titles on the currently selected row so users can always read full titles!
std::string formatListTitle(const std::string& title, size_t maxChars, bool selected, float animTime) {
    if (title.size() <= maxChars) return title;
    if (selected) {
        size_t extra = title.size() - maxChars;
        constexpr float kPauseSec = 1.1f;
        constexpr float kCharsPerSec = 9.0f;
        float scrollDur = static_cast<float>(extra) / kCharsPerSec;
        float cycle = kPauseSec + scrollDur + kPauseSec;
        float t = std::fmod(animTime, cycle);
        size_t off = 0;
        if (t > kPauseSec) {
            float u = std::min(t - kPauseSec, scrollDur);
            off = std::min(extra, static_cast<size_t>(u * kCharsPerSec));
        }
        return title.substr(off, maxChars);
    }
    return truncateText(title, maxChars);
}

const char* retroJoypadName(int id) {
    switch (id) {
        case RETRO_DEVICE_ID_JOYPAD_A:      return "Console A";
        case RETRO_DEVICE_ID_JOYPAD_B:      return "Console B";
        case RETRO_DEVICE_ID_JOYPAD_X:      return "Console X";
        case RETRO_DEVICE_ID_JOYPAD_Y:      return "Console Y";
        case RETRO_DEVICE_ID_JOYPAD_L:      return "Console L";
        case RETRO_DEVICE_ID_JOYPAD_R:      return "Console R";
        case RETRO_DEVICE_ID_JOYPAD_L2:     return "Console L2";
        case RETRO_DEVICE_ID_JOYPAD_R2:     return "Console R2";
        case RETRO_DEVICE_ID_JOYPAD_SELECT: return "Select";
        case RETRO_DEVICE_ID_JOYPAD_START:  return "Start";
        default:                            return "Unbound";
    }
}

const char* streamTargetName(int idx, bool isGameCube) {
    if (isGameCube) {
        switch (idx) {
            case 0: return "GC A (South)";
            case 1: return "GC X (East)";
            case 2: return "GC B (West)";
            case 3: return "GC Y (North)";
            case 4: return "LB";
            case 5: return "GC Z (RB)";
            case 6: return "GC L (LT)";
            case 7: return "GC R (RT)";
            case 8: return "Back / Select";
            case 9: return "Start";
            case 10: return "L3 (Stick L)";
            case 11: return "R3 (Stick R)";
            default: return "Unbound";
        }
    }
    switch (idx) {
        case 0: return "South (A / Cross)";
        case 1: return "East (B / Circle)";
        case 2: return "West (X / Square)";
        case 3: return "North (Y / Tri)";
        case 4: return "LB / L1";
        case 5: return "RB / R1";
        case 6: return "LT / L2";
        case 7: return "RT / R2";
        case 8: return "Back / Select";
        case 9: return "Start";
        case 10: return "L3 (Left Stick)";
        case 11: return "R3 (Right Stick)";
        default: return "Unbound";
    }
}

std::string formatSizeLabel(int64_t bytes) {
    if (bytes <= 0) return "";
    char buf[32];
    if (bytes >= 1024LL * 1024LL * 1024LL) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024LL * 1024LL) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024LL) {
        std::snprintf(buf, sizeof(buf), "%.0f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%lld B", static_cast<long long>(bytes));
    }
    return std::string(buf);
}

const char* systemBadgeLabel(const std::string& slug) {
    switch (CoreManifest::classifySystem(slug)) {
        case SystemKind::Nintendo3DS: return "3DS INSTALL";
        case SystemKind::NintendoDS:  return "DS TWILIGHT";
        case SystemKind::NativeRetro: return "PLAY NATIVE";
        case SystemKind::Unsupported: return "BROWSE";
    }
    return "BROWSE";
}

std::string shortCoreHudName(const std::string& fullName) {
    std::string out = fullName;
    auto parenPos = out.find(" (");
    if (parenPos != std::string::npos && parenPos > 0) {
        out.resize(parenPos);
    }
    return truncateText(out, 20);
}

void drawTextSingleLineFit(C2D_TextBuf buf, float x, float y, float z, float scale, float maxWidth,
                           ColorRGBA color, const std::string& text) {
    if (text.empty() || !buf) return;
    C2D_Text t{};
    C2D_TextParse(&t, buf, text.c_str());
    C2D_TextOptimize(&t);
    float w = 0.0f, h = 0.0f;
    C2D_TextGetDimensions(&t, scale, scale, &w, &h);
    float s = scale;
    if (maxWidth > 0.0f && w > maxWidth) {
        s = scale * (maxWidth / w);
    }
    C2D_DrawText(&t, C2D_WithColor, x, y, z, s, s, color.toC2D());
}

void drawTextCenteredFit(C2D_TextBuf buf, float cx, float y, float z, float scale, float maxWidth,
                         ColorRGBA color, const std::string& text) {
    if (text.empty() || !buf) return;
    C2D_Text t{};
    C2D_TextParse(&t, buf, text.c_str());
    C2D_TextOptimize(&t);
    float w = 0.0f, h = 0.0f;
    C2D_TextGetDimensions(&t, scale, scale, &w, &h);
    float s = scale;
    if (maxWidth > 0.0f && w > maxWidth) {
        s = scale * (maxWidth / w);
    }
    C2D_DrawText(&t, C2D_WithColor | C2D_AlignCenter, cx, y, z, s, s, color.toC2D());
}

void drawTextCenteredInRect(C2D_TextBuf buf, const TouchRect& r, float z, float scale, float padX,
                            ColorRGBA color, const std::string& text) {
    if (text.empty() || !buf) return;
    C2D_Text t{};
    C2D_TextParse(&t, buf, text.c_str());
    C2D_TextOptimize(&t);
    float w = 0.0f, h = 0.0f;
    C2D_TextGetDimensions(&t, scale, scale, &w, &h);
    float maxWidth = std::max(4.0f, r.w - padX * 2.0f);
    float s = scale;
    if (w > maxWidth) {
        float ratio = maxWidth / w;
        s = scale * ratio;
        h *= ratio;
    }
    float y = r.y + (r.h - h) * 0.5f;
    C2D_DrawText(&t, C2D_WithColor | C2D_AlignCenter, r.x + r.w * 0.5f, y, z, s, s, color.toC2D());
}

} // namespace

void RommApp3DS::drawText(float x, float y, float z, float scale, ColorRGBA color, const std::string& text, float maxWidth) {
    if (text.empty() || !textBuf_) return;
    C2D_Text t{};
    C2D_TextParse(&t, textBuf_, text.c_str());
    C2D_TextOptimize(&t);
    u32 flags = C2D_WithColor;
    if (maxWidth > 0.0f) {
        C2D_DrawText(&t, flags | C2D_WordWrap, x, y, z, scale, scale, color.toC2D(), maxWidth);
    } else {
        C2D_DrawText(&t, flags, x, y, z, scale, scale, color.toC2D());
    }
}

void RommApp3DS::drawTextCentered(float cx, float y, float z, float scale, ColorRGBA color, const std::string& text) {
    if (text.empty() || !textBuf_) return;
    C2D_Text t{};
    C2D_TextParse(&t, textBuf_, text.c_str());
    C2D_TextOptimize(&t);
    C2D_DrawText(&t, C2D_WithColor | C2D_AlignCenter, cx, y, z, scale, scale, color.toC2D());
}

void RommApp3DS::drawButton(const TouchRect& r, const std::string& label, bool focused, ColorRGBA bg, ColorRGBA fg) {
    auto pal = paletteForTheme(settings_.theme);
    ColorRGBA border = focused ? pal.romm200 : pal.cardBorder();
    if (focused) {
        C2D_DrawRectSolid(r.x - 1.5f, r.y - 1.5f, 0.35f, r.w + 3.0f, r.h + 3.0f, border.toC2D());
    } else {
        C2D_DrawRectSolid(r.x - 1.0f, r.y - 1.0f, 0.35f, r.w + 2.0f, r.h + 2.0f, border.toC2D());
    }
    C2D_DrawRectSolid(r.x, r.y, 0.4f, r.w, r.h, bg.toC2D());
    drawTextCentered(r.x + r.w * 0.5f, r.y + (r.h - 13.0f) * 0.5f, 0.5f, 0.48f, fg, label);
}

void RommApp3DS::drawProgressOverlayFrame(
    const std::string& title,
    const std::string& stage,
    float progress01,
    const std::string& detail,
    bool forceRedraw
) {
    if (!running_) return;

    // Throttle VSync progress redraws to ~11 Hz (every 90ms) during active transfers
    // so the 8-dot spinner animates smoothly without stalling network sockets!
    static u64 sLastProgressDrawMs = 0;
    u64 nowMs = osGetTime();
    if (!forceRedraw && stage == progressStage_ && (nowMs - sLastProgressDrawMs) < 90) {
        return;
    }
    sLastProgressDrawMs = nowMs;

    progressTitle_ = title;
    progressStage_ = stage;
    progressValue_ = std::clamp(progress01, 0.0f, 1.0f);
    progressDetail_ = detail;

    auto pal = paletteForTheme(settings_.theme);
    if (!C3D_FrameBegin(C3D_FRAME_SYNCDRAW)) {
        return;
    }
    C2D_TextBufClear(textBuf_);

    // Animated 8-dot circular loading spinner driven by real wall-clock ms so users always
    // see live motion confirming the 3DS is actively working/downloading and not frozen!
    auto drawSpinner = [&](float cx, float cy, float radius) {
        int head = static_cast<int>((nowMs / 90ULL) % 8ULL);
        for (int i = 0; i < 8; ++i) {
            float ang = static_cast<float>(i) * 0.78539816f;
            int dist = (head - i + 8) % 8;
            uint8_t alpha = static_cast<uint8_t>(255 - dist * 28);
            float dotR = (dist == 0) ? 3.2f : (dist <= 2 ? 2.6f : 2.0f);
            ColorRGBA col = (dist <= 1) ? pal.romm200.withAlpha(alpha) : pal.romm400.withAlpha(alpha);
            C2D_DrawCircleSolid(cx + std::cos(ang) * radius, cy + std::sin(ang) * radius, 0.6f, dotR, col.toC2D());
        }
    };

    // Top Screen progress showcase (render both eyes when stereo 3D is active so right eye never freezes!)
    auto drawTopProgress = [&](C3D_RenderTarget* tgt) {
        C2D_TargetClear(tgt, pal.nightHi.toC2D());
        C2D_SceneBegin(tgt);
        C2D_DrawRectangle(0, 0, 0.0f, 400, 240,
                          pal.nightHi.toC2D(), pal.stageHi.toC2D(),
                          pal.nightLo.toC2D(), pal.stageLo.toC2D());
        drawTextCentered(200, 56, 0.5f, 0.72f, pal.romm200, "RomMulus 3DS");
        drawTextCentered(200, 96, 0.5f, 0.54f, pal.textPrimary, truncateText(title, 40));
        drawTextCentered(200, 122, 0.5f, 0.46f, pal.textSecondary, truncateText(stage, 48));
        drawSpinner(200.0f, 174.0f, 14.0f);
    };
    drawTopProgress(topLeft_);
    if (topRight_ && !topWideMode_ && Platform3DS::has3dScreen() &&
        settings_.video.enableStereo3dUi && osGet3DSliderState() > 0.01f) {
        drawTopProgress(topRight_);
    }

    // Bottom Screen progress bar + spinner + cancel hint
    C2D_TargetClear(bottom_, pal.nightLo.toC2D());
    C2D_SceneBegin(bottom_);
    C2D_DrawRectangle(0, 0, 0.0f, 320, 240,
                      pal.nightHi.toC2D(), pal.nightHi.toC2D(),
                      pal.stageLo.toC2D(), pal.nightLo.toC2D());

    C2D_DrawRectSolid(20, 68, 0.3f, 280, 108, pal.cardSurface().toC2D());
    drawSpinner(40.0f, 92.0f, 8.0f);
    drawText(58, 84, 0.5f, 0.46f, pal.textPrimary, truncateText(stage, 30));

    // Progress bar track + fill
    C2D_DrawRectSolid(34, 116, 0.4f, 252, 16, pal.nightHi.toC2D());
    C2D_DrawRectSolid(36, 118, 0.5f, 248.0f * progressValue_, 12, pal.romm400.toC2D());

    char pct[16];
    std::snprintf(pct, sizeof(pct), "%d%%", static_cast<int>(progressValue_ * 100.0f));
    drawText(34, 138, 0.5f, 0.40f, pal.textSecondary, truncateText(detail, 32));
    drawText(254, 138, 0.5f, 0.40f, pal.romm200, pct);
    drawTextCentered(160, 198, 0.5f, 0.38f, pal.textSecondary, "Press B to cancel transfer");

    C3D_FrameEnd(0);
}

void RommApp3DS::renderFrame(bool nonBlocking) {
    static int sFrameLogCount = 0;
    auto logFrame = [](const char* step) {
        FILE* f = std::fopen("sdmc:/3ds/rommulus/boot.log", "a");
        if (f) {
            std::fprintf(f, "%s\n", step);
            std::fclose(f);
        }
    };

    float slider = settings_.video.enableStereo3dUi ? osGet3DSliderState() : 0.0f;
    bool useStereo = (slider > 0.01f) && !topWideMode_ && (topRight_ != nullptr) &&
                     (screen_ != AppScreen::Emulating) && (screen_ != AppScreen::Streaming);
    // Calibrated interocular half-offset for 3DS physical 400px top screen (zero double vision!)
    float iod = slider * 0.075f;

    if (sFrameLogCount < 2) logFrame(sFrameLogCount == 0 ? "7:f1_begin" : "11:f2_begin");

    if (!C3D_FrameBegin(nonBlocking ? C3D_FRAME_NONBLOCK : C3D_FRAME_SYNCDRAW)) {
        return; // GPU busy with prior frame — skip display submit and keep CPU emulating at 100%!
    }
    // Now that C3D_FrameBegin() completed gxCmdQueueWait(), safely reclaim deferred textures & upload new covers
    // with ZERO extra VBlank stall (smooth 60 FPS)!
    texCache_.beginFrame();
    if (screen_ != AppScreen::Emulating && screen_ != AppScreen::Streaming) {
        texCache_.pumpUploads();
    }
    C2D_TextBufClear(textBuf_);

    renderTopEye(topLeft_, useStereo ? -iod : 0.0f);
    if (useStereo) {
        renderTopEye(topRight_, +iod);
    }
    if (sFrameLogCount == 0) logFrame("8:f1_top_ok");

    // During active unpaused emulation or streaming, only redraw the static bottom companion HUD every 30 frames
    // so 100% of ARM11/PICA200 headroom goes to smooth 60 FPS gameplay & audio!
    static int sEmuBottomSkip = 0;
    bool inActivePlay = (screen_ == AppScreen::Emulating && !emuPaused_) ||
                        (screen_ == AppScreen::Streaming && !streamPaused_);
    bool drawBottom = !inActivePlay || (modal_ != ActiveModal::None) || streamBottomDirty_ || (++sEmuBottomSkip >= 30);
    if (drawBottom) {
        sEmuBottomSkip = 0;
        streamBottomDirty_ = false;
        renderBottomScreen();
    }
    if (sFrameLogCount == 0) logFrame("9:f1_bot_ok");

    C3D_FrameEnd(0);
    if (sFrameLogCount < 2) {
        logFrame(sFrameLogCount == 0 ? "10:f1_end_ok" : "12:f2_end_ok");
        ++sFrameLogCount;
    }
}

void RommApp3DS::renderTopEye(C3D_RenderTarget* target, float iod) {
    auto pal = paletteForTheme(settings_.theme);
    C2D_TargetClear(target, pal.stageHi.toC2D());
    C2D_SceneBegin(target);

    auto drawTopToast = [&]() {
        if (toastFrames_ <= 0 || toastText_.empty()) return;
        bool multiline = toastText_.size() > 50;
        float h = multiline ? 36.0f : 22.0f;
        float y = 232.0f - h;
        C2D_DrawRectSolid(16, y, 0.90f, 368, h, pal.ink.withAlpha(244).toC2D());
        C2D_DrawRectSolid(16, y, 0.91f, 368, 1.5f, pal.romm400.toC2D());
        if (multiline) {
            drawText(24, y + 4, 0.95f, 0.37f, pal.textPrimary, truncateText(toastText_, 110), 352.0f);
        } else {
            drawTextCentered(200, y + 4, 0.95f, 0.42f, pal.textPrimary, toastText_);
        }
    };

    if (screen_ == AppScreen::Emulating) {
        // Pure crisp black backdrop for native gameplay
        C2D_TargetClear(target, C2D_Color32(0, 0, 0, 255));
        C2D_SceneBegin(target);
        emu_.renderTopScreen(settings_.video);
        if (emuPaused_) {
            C2D_DrawRectSolid(0, 0, 0.8f, 400, 240, C2D_Color32(0, 0, 0, 95));
            C2D_DrawRectSolid(110, 96, 0.85f, 180, 46, pal.cardSurface().toC2D());
            drawTextCentered(200, 104, 0.9f, 0.58f, pal.romm200, "PAUSED");
            drawTextCentered(200, 124, 0.9f, 0.38f, pal.textSecondary, "Use Bottom Screen Menu");
        }
        drawTopToast();
        C2D_Flush();
        return;
    }

    if (screen_ == AppScreen::Streaming) {
        C2D_TargetClear(target, C2D_Color32(0, 0, 0, 255));
        C2D_SceneBegin(target);
        stream_.renderTopScreen(streamStretchFull_);
        if (stream_.isOversized()) {
            drawTextCentered(200, 74, 0.8f, 0.50f, pal.badgeWarning(),
                             "Host Video Too Large (" + std::to_string(stream_.oversizedWidth()) + "x" +
                             std::to_string(stream_.oversizedHeight()) + ")");
            drawTextCentered(200, 102, 0.8f, 0.40f, pal.textPrimary,
                             telemetry_.isNew3ds
                                 ? "New 3DS H.264 hardware supports up to 720p (1280x720)."
                                 : "Old 3DS/2DS software H.264 supports up to 480x256 Baseline.");
            drawTextCentered(200, 124, 0.8f, 0.38f, pal.textSecondary,
                             telemetry_.isNew3ds
                                 ? "Lower the host's stream resolution to 720p or less."
                                 : "Lower the host's stream resolution to 400x240 or less.");
            drawTextCentered(200, 150, 0.8f, 0.36f, pal.badgeSuccess(),
                             "Audio & controller input are still active!");
        } else if (stream_.decodedFrameCount() == 0) {
            drawTextCentered(200, 98, 0.8f, 0.52f, pal.romm200, truncateText(stream_.params().romTitle, 36));
            drawTextCentered(200, 124, 0.8f, 0.42f, pal.textSecondary, "Waiting for H.264 stream frames...");
        }
        if (streamPaused_) {
            C2D_DrawRectSolid(0, 0, 0.8f, 400, 240, C2D_Color32(0, 0, 0, 95));
            C2D_DrawRectSolid(96, 96, 0.85f, 208, 46, pal.cardSurface().toC2D());
            drawTextCentered(200, 104, 0.9f, 0.56f, pal.romm200, "STREAM PAUSED");
            drawTextCentered(200, 124, 0.9f, 0.38f, pal.textSecondary, "Use Bottom Screen Menu");
        }
        drawTopToast();
        C2D_Flush();
        return;
    }

    // Draw 3D showcase FIRST (clean depth=0 buffer, single 3D -> 2D shader transition per eye!)
    switch (screen_) {
        case AppScreen::Onboarding:
            renderTopOnboarding(target, iod);
            break;
        case AppScreen::Library:
        case AppScreen::PlatformRoms:
        case AppScreen::CollectionRoms:
            renderTopLibraryShowcase(target, iod);
            break;
        case AppScreen::GameDetail:
            renderTopGameDetail3D(target, iod);
            break;
        default:
            break;
    }

    renderTopStatusBar(0.0f);

    // Toast banner floating cleanly at bottom of top screen (auto-expands for longer error details)
    drawTopToast();

    C2D_Flush();
}

void RommApp3DS::renderTopStatusBar(float stereoShift) {
    auto pal = paletteForTheme(settings_.theme);
    C2D_DrawRectSolid(0, 0, 0.80f, 400, 22, pal.nightHi.withAlpha(220).toC2D());
    C2D_DrawRectSolid(0, 21, 0.81f, 400, 1.0f, pal.romm500.withAlpha(110).toC2D());

    std::string leftTitle = "RomMulus";
    if (screen_ == AppScreen::GameDetail && detailLoaded_) {
        leftTitle = detail_.platformDisplayName;
    } else if (screen_ == AppScreen::PlatformRoms) {
        leftTitle = currentPlatformName_;
    } else if (screen_ == AppScreen::CollectionRoms) {
        leftTitle = currentCollectionName_;
    } else if (screen_ == AppScreen::Library) {
        static const char* kTabTitles[] = {"Home", "Platforms", "Collections", "Search", "Local Library", "Settings"};
        leftTitle = std::string("RomMulus  |  ") + kTabTitles[static_cast<int>(activeTab_)];
    }
    drawText(10 + stereoShift, 4, 0.85f, 0.44f, pal.romm200, truncateText(leftTitle, 32));

    // Right status indicators: 3D badge, N3DS badge, Wi-Fi, Battery
    float rx = 390.0f + stereoShift;

    // Battery bar
    rx -= 26.0f;
    C2D_DrawRectSolid(rx, 6, 0.85f, 22, 10, pal.textSecondary.withAlpha(160).toC2D());
    C2D_DrawRectSolid(rx + 22, 8, 0.85f, 2, 6, pal.textSecondary.withAlpha(160).toC2D());
    float fillW = std::clamp(static_cast<float>(telemetry_.batteryLevel) / 5.0f, 0.0f, 1.0f) * 18.0f;
    ColorRGBA batCol = telemetry_.charging ? pal.badgeWarning()
                     : (telemetry_.batteryLevel <= 1 ? pal.badgeDanger() : pal.badgeSuccess());
    C2D_DrawRectSolid(rx + 2, 8, 0.86f, fillW, 6, batCol.toC2D());

    // Wi-Fi bars
    rx -= 22.0f;
    for (int i = 0; i < 3; ++i) {
        bool lit = telemetry_.wifiConnected && (telemetry_.wifiStrength >= i + 1);
        ColorRGBA wc = lit ? pal.romm300 : pal.textSecondary.withAlpha(60);
        float bh = 4.0f + i * 3.0f;
        C2D_DrawRectSolid(rx + i * 5.0f, 16.0f - bh, 0.85f, 3.5f, bh, wc.toC2D());
    }

    if (osGet3DSliderState() > 0.05f && settings_.video.enableStereo3dUi) {
        rx -= 28.0f;
        drawText(rx, 4, 0.85f, 0.40f, pal.romm300, "3D");
    }
    if (telemetry_.isNew3ds) {
        rx -= 36.0f;
        drawText(rx, 4, 0.85f, 0.38f, pal.textSecondary, "N3DS");
    }
}

void RommApp3DS::renderTopOnboarding(C3D_RenderTarget* target, float iod) {
    auto pal = paletteForTheme(settings_.theme);

    if (qrActive_ && qrMatrix_.size > 0) {
        // Render crisp scannable QR code on Top Screen left + instructions on right!
        int qSize = qrMatrix_.size;
        int quiet = 3;
        float maxPx = 156.0f;
        float cell = std::floor(maxPx / static_cast<float>(qSize + quiet * 2));
        if (cell < 2.0f) cell = 2.0f;
        float totalPx = cell * static_cast<float>(qSize + quiet * 2);
        float ox = 28.0f - iod * 6.0f;
        float oy = 38.0f + (170.0f - totalPx) * 0.5f;

        C2D_DrawRectSolid(ox, oy, 0.4f, totalPx, totalPx, C2D_Color32(255, 255, 255, 255));
        for (int y = 0; y < qSize; ++y) {
            for (int x = 0; x < qSize; ++x) {
                if (qrMatrix_.at(x, y)) {
                    C2D_DrawRectSolid(
                        ox + (x + quiet) * cell,
                        oy + (y + quiet) * cell,
                        0.45f, cell, cell,
                        C2D_Color32(0, 0, 0, 255)
                    );
                }
            }
        }

        float tx = ox + totalPx + 16.0f;
        drawText(tx, 46, 0.5f, 0.56f, pal.romm200, "Scan QR to Sign In");
        drawText(tx, 74, 0.5f, 0.40f, pal.textSecondary, "Open camera on your phone\nand approve this 3DS.", 185.0f);
        drawText(tx, 118, 0.5f, 0.40f, pal.textSecondary, "Pairing Code:");
        drawText(tx, 136, 0.5f, 0.64f, pal.textPrimary, qrInfo_.userCode);
        drawText(tx, 174, 0.5f, 0.38f, pal.romm300, "Waiting for approval...");
        return;
    }

    // Stereoscopic floating 3D emblem box on left + branding on right
    box3d_.beginPass(target, iod);
    Box3DRenderParams bp;
    bp.posX = -0.74f;
    bp.posY = -0.04f + std::sin(animTime_ * 1.8f) * 0.04f;
    bp.posZ = -2.42f;
    bp.rotX = 0.12f;
    bp.rotY = animTime_ * 0.65f;
    bp.scale = 0.86f;
    bp.platformSlug = "3ds";
    bp.fallbackBackColor = pal.romm600;
    box3d_.drawBox(bp, texCache_);
    box3d_.endPass(target);

    float tx = 186.0f;
    drawText(tx, 52, 0.5f, 0.72f, pal.romm200, "RomMulus");
    drawText(tx, 80, 0.5f, 0.44f, pal.romm300, "Nintendo 3DS Edition");
    drawText(tx, 108, 0.5f, 0.40f, pal.textSecondary,
             "• Play 13 built-in retro cores\n• Install 3DS & DS games directly\n• Cloud Save Sync with RomM 5.4+\n• Stereoscopic 3D Game Cases",
             200.0f);
}

void RommApp3DS::renderTopLibraryShowcase(C3D_RenderTarget* target, float iod) {
    auto pal = paletteForTheme(settings_.theme);

    // Determine currently focused ROM (if any) + adjacent neighbor covers for 3D Cover-Flow!
    const std::vector<LibraryRom>* romList = nullptr;
    int sel = 0;

    if (screen_ == AppScreen::PlatformRoms) {
        romList = &platformRoms_;
        sel = platRomSel_;
    } else if (screen_ == AppScreen::CollectionRoms) {
        romList = &collectionRoms_;
        sel = colRomSel_;
    } else if (activeTab_ == MainTab::Home) {
        if (homeShelf_ == 0) romList = &continuePlaying_;
        else if (homeShelf_ == 1) romList = &recentlyAdded_;
        sel = homeSel_;
    } else if (activeTab_ == MainTab::Search) {
        romList = &searchResults_;
        sel = searchSel_;
    }

    // Case A: Local library or Home Local shelf
    if ((screen_ == AppScreen::Library && activeTab_ == MainTab::Local) ||
        (screen_ == AppScreen::Library && activeTab_ == MainTab::Home && homeShelf_ == 2)) {
        int lSel = (activeTab_ == MainTab::Local) ? localSel_ : homeSel_;
        if (lSel >= 0 && lSel < static_cast<int>(localRoms_.size())) {
            const auto& rec = localRoms_[lSel];
            std::string covUrl = rec.coverPath;
            std::string backUrl;
            std::string sideUrl;
            std::string fallbackCovUrl;
            auto lookupArt = [&](const std::vector<LibraryRom>& list) {
                for (const auto& r : list) {
                    if (r.id == rec.romId) {
                        std::string fb = r.coverUrl.empty() ? r.coverSmallUrl : r.coverUrl;
                        if (fallbackCovUrl.empty()) fallbackCovUrl = fb;
                        if (covUrl.empty()) covUrl = r.boxArt.bestFrontUrl();
                        if (covUrl.empty()) covUrl = fb;
                        if (backUrl.empty()) backUrl = r.boxArt.box2dBack;
                        if (sideUrl.empty()) sideUrl = r.boxArt.box2dSide;
                        return;
                    }
                }
            };
            lookupArt(continuePlaying_);
            lookupArt(recentlyAdded_);
            lookupArt(platformRoms_);
            if (listBoxRomId_ != rec.romId) {
                listBoxRomId_ = rec.romId;
                listBoxFocusTime_ = animTime_;
                listBoxManualSpin_ = false;
                listBoxRotY_ = 0.35f;
                listBoxRotX_ = 0.08f;
            }
            bool allowQueue = (animTime_ - listBoxFocusTime_) >= 0.15f;
            const CachedTexture* sideTex  = sideUrl.empty() ? nullptr : (allowQueue ? texCache_.getOrQueue(sideUrl) : texCache_.getIfCached(sideUrl));
            const CachedTexture* backTex  = backUrl.empty() ? nullptr : (allowQueue ? texCache_.getOrQueue(backUrl) : texCache_.getIfCached(backUrl));
            const CachedTexture* frontTex = covUrl.empty() ? nullptr : (allowQueue ? texCache_.getOrQueueWithFallback(covUrl, fallbackCovUrl) : texCache_.getIfCachedWithFallback(covUrl, fallbackCovUrl));

            box3d_.beginPass(target, iod);
            Box3DRenderParams bp;
            bp.posX = -0.82f;
            bp.posY = -0.06f + std::sin(animTime_ * 2.0f) * 0.03f;
            bp.posZ = -2.25f;
            bp.rotX = listBoxManualSpin_ ? listBoxRotX_ : 0.08f;
            bp.rotY = listBoxManualSpin_ ? listBoxRotY_ : (0.35f + std::sin(animTime_ * 0.9f) * 0.35f);
            bp.platformSlug = rec.platformSlug;
            bp.frontTex = frontTex;
            bp.backTex = backTex;
            bp.sideTex = sideTex;
            bp.fallbackBackColor = pal.ink;
            box3d_.drawBox(bp, texCache_);
            box3d_.endPass(target);

            drawText(190, 44, 0.5f, 0.52f, pal.textPrimary, truncateText(rec.title, 28), 198.0f);
            std::string localFileLabel;
            if (!rec.localPath.empty()) {
                size_t sl = rec.localPath.find_last_of('/');
                localFileLabel = (sl != std::string::npos) ? rec.localPath.substr(sl + 1) : rec.localPath;
            }
            if (!localFileLabel.empty()) {
                drawText(190, 86, 0.5f, 0.32f, pal.textSecondary, truncateText(localFileLabel, 34), 198.0f);
            }
            drawText(190, 108, 0.5f, 0.40f, pal.romm300, rec.platformDisplayName);
            std::string badge = rec.isInstalled3ds ? "Installed on 3DS HOME"
                              : (rec.isInstalledNds ? "Installed in TWiLight++" : "Cached on SD Card");
            drawText(190, 130, 0.5f, 0.38f, pal.badgeSuccess(), badge);
            drawText(190, 150, 0.5f, 0.36f, pal.textSecondary, formatSizeLabel(rec.fileSizeBytes));
            return;
        }
        drawTextCentered(200, 108, 0.5f, 0.52f, pal.textSecondary, "No downloaded or installed games yet");
        return;
    }

    // Case B: Platforms tab overview
    if (screen_ == AppScreen::Library && activeTab_ == MainTab::Platforms) {
        if (platSel_ >= 0 && platSel_ < static_cast<int>(platforms_.size())) {
            const auto& p = platforms_[platSel_];
            box3d_.beginPass(target, iod);
            Box3DRenderParams bp;
            bp.posX = -0.88f;
            bp.posY = -0.05f + std::sin(animTime_ * 2.0f) * 0.03f;
            bp.posZ = -2.25f;
            bp.rotX = 0.10f;
            bp.rotY = animTime_ * 0.55f;
            bp.platformSlug = p.slug;
            bp.frontTex = &texCache_.platformFrontTexture(p.slug);
            bp.fallbackBackColor = spineColorForPlatform(p.slug);
            box3d_.drawBox(bp, texCache_);
            box3d_.endPass(target);

            drawText(188, 52, 0.5f, 0.58f, pal.textPrimary, truncateText(p.displayName, 26), 200.0f);
            drawText(188, 104, 0.5f, 0.44f, pal.romm300, std::to_string(p.romCount) + " games in RomM");
            bool canStream = streamingConfig_.isPlatformStreamable(p.slug);
            bool isNative = (CoreManifest::classifySystem(p.slug) != SystemKind::Unsupported);
            ColorRGBA bCol = (isNative || canStream) ? pal.badgeSuccess() : pal.textSecondary;
            const char* bLbl = isNative ? systemBadgeLabel(p.slug) : (canStream ? "REMOTE STREAM" : "BROWSE");
            drawText(188, 130, 0.5f, 0.42f, bCol, bLbl);
            if (CoreManifest::isNintendo3DS(p.slug)) {
                drawText(188, 154, 0.5f, 0.36f, pal.textSecondary, "Direct CIA/.3ds Install + Save Sync", 200.0f);
            } else if (CoreManifest::isNintendoDS(p.slug)) {
                drawText(188, 154, 0.5f, 0.36f, pal.textSecondary, "TWiLight Menu++ Install + .sav Sync", 200.0f);
            }
            return;
        }
    }

    // Case C: Settings tab overview
    if (screen_ == AppScreen::Library && activeTab_ == MainTab::Settings) {
        drawTextCentered(200, 48, 0.5f, 0.64f, pal.romm200, "RomMulus 3DS");
        drawTextCentered(200, 80, 0.5f, 0.42f, pal.textSecondary, "Server: " + truncateText(settings_.serverOrigin, 38));
        drawTextCentered(200, 100, 0.5f, 0.42f, pal.textSecondary, "User: " + settings_.username + "  |  RomM v" + settings_.serverVersion);
        drawTextCentered(200, 126, 0.5f, 0.42f, pal.romm300,
                         std::string("Hardware: ") + (telemetry_.isNew3ds ? "New 3DS (804MHz Speedup ON)" : "Old 3DS (268MHz)"));
        drawTextCentered(200, 148, 0.5f, 0.40f, pal.textSecondary,
                         std::string("3DS AM Installer: ") + (telemetry_.amAvailable ? "Ready" : "Unavailable") +
                         "  |  TWiLight++: " + (Platform3DS::isTwilightMenuInstalled() ? "Detected" : "SD Folder Mode"));
        int64_t romBytes = 0;
        for (const auto& rec : localRoms_) {
            if (!rec.isInstalled3ds && !rec.isInstalledNds) {
                romBytes += rec.fileSizeBytes;
            }
        }
        std::string cacheLabel = storage_.hasCachedCoverCacheBytes()
            ? formatSizeLabel(romBytes + storage_.cachedCoverCacheBytes())
            : (romBytes > 0 ? (formatSizeLabel(romBytes) + " (+ covers)") : "Not calculated");
        drawTextCentered(200, 174, 0.5f, 0.40f, pal.textSecondary,
                         "SD Cache: " + cacheLabel + "  |  13 Built-in Libretro Cores");
        return;
    }

    // Case D: Collections tab overview
    if (screen_ == AppScreen::Library && activeTab_ == MainTab::Collections) {
        if (colSel_ >= 0 && colSel_ < static_cast<int>(collections_.size())) {
            const auto& c = collections_[colSel_];
            const CachedTexture* cov = texCache_.getOrQueue(c.coverUrl);
            box3d_.beginPass(target, iod);
            Box3DRenderParams bp;
            bp.posX = -0.82f;
            bp.posY = -0.05f;
            bp.posZ = -2.25f;
            bp.rotY = 0.28f + std::sin(animTime_ * 0.8f) * 0.25f;
            bp.platformSlug = "3ds";
            bp.frontTex = cov;
            bp.fallbackBackColor = pal.ink;
            box3d_.drawBox(bp, texCache_);
            box3d_.endPass(target);

            drawText(190, 56, 0.5f, 0.58f, pal.textPrimary, truncateText(c.name, 26), 198.0f);
            drawText(190, 102, 0.5f, 0.44f, pal.romm300, std::to_string(c.romCount) + " games");
            if (c.isFavorite) drawText(190, 128, 0.5f, 0.42f, pal.badgeWarning(), "Favorites Collection");
            return;
        }
    }

    // Case E: 3D Cover-Flow ROM Showcase (Home / PlatformRoms / CollectionRoms / Search)
    if (!romList || romList->empty()) {
        drawTextCentered(200, 108, 0.5f, 0.50f, pal.textSecondary,
                         activeTab_ == MainTab::Search ? "Tap Search on Bottom Screen (or press Y)" : "No games in this shelf");
        return;
    }

    sel = std::clamp(sel, 0, static_cast<int>(romList->size()) - 1);
    const auto& focused = (*romList)[sel];

    // Reset C-Stick manual spin & 150ms cover-queue debounce whenever focus moves to another game
    if (listBoxRomId_ != focused.id) {
        listBoxRomId_ = focused.id;
        listBoxFocusTime_ = animTime_;
        listBoxManualSpin_ = false;
        listBoxRotY_ = 0.28f;
        listBoxRotX_ = 0.06f;
    }
    bool allowQueue = (animTime_ - listBoxFocusTime_) >= 0.15f;

    auto fetchFrontCover = [&](const LibraryRom& r) -> const CachedTexture* {
        std::string primary = r.boxArt.bestFrontUrl();
        std::string fallback = r.coverUrl.empty() ? r.coverSmallUrl : r.coverUrl;
        if (!allowQueue) {
            if (primary.empty()) return texCache_.getIfCached(fallback);
            return texCache_.getIfCachedWithFallback(primary, fallback);
        }
        if (primary.empty()) return texCache_.getOrQueue(fallback);
        return texCache_.getOrQueueWithFallback(primary, fallback);
    };

    // Queue neighbors & back/side FIRST, then hero front LAST so LIFO downloads the hero front cover immediately!
    const CachedTexture* leftTex  = (sel > 0) ? fetchFrontCover((*romList)[sel - 1]) : nullptr;
    const CachedTexture* rightTex = (sel + 1 < static_cast<int>(romList->size())) ? fetchFrontCover((*romList)[sel + 1]) : nullptr;
    const CachedTexture* heroBack = focused.boxArt.hasBackArt()
        ? (allowQueue ? texCache_.getOrQueue(focused.boxArt.box2dBack) : texCache_.getIfCached(focused.boxArt.box2dBack))
        : nullptr;
    const CachedTexture* heroSide = focused.boxArt.hasSideArt()
        ? (allowQueue ? texCache_.getOrQueue(focused.boxArt.box2dSide) : texCache_.getIfCached(focused.boxArt.box2dSide))
        : nullptr;
    const CachedTexture* focusTex = fetchFrontCover(focused);

    box3d_.beginPass(target, iod);
    // Flanking left box deeper in Z
    if (sel > 0) {
        Box3DRenderParams lp;
        lp.posX = -1.78f;
        lp.posY = -0.08f;
        lp.posZ = -3.15f;
        lp.rotY = 0.55f;
        lp.scale = 0.78f;
        lp.platformSlug = (*romList)[sel - 1].platformSlug;
        lp.frontTex = leftTex;
        lp.fallbackBackColor = pal.ink;
        box3d_.drawBox(lp, texCache_);
    }
    // Flanking right box tucked neatly to the back-right of hero without colliding with info card
    if (sel + 1 < static_cast<int>(romList->size())) {
        Box3DRenderParams rp;
        rp.posX = -0.18f;
        rp.posY = -0.06f;
        rp.posZ = -3.30f;
        rp.rotY = -0.45f;
        rp.scale = 0.70f;
        rp.platformSlug = (*romList)[sel + 1].platformSlug;
        rp.frontTex = rightTex;
        rp.fallbackBackColor = pal.ink;
        box3d_.drawBox(rp, texCache_);
    }
    // Center-left Hero 3D Game Case popping out toward the player!
    Box3DRenderParams hero;
    hero.posX = -0.82f;
    hero.posY = -0.04f + std::sin(animTime_ * 2.2f) * 0.025f;
    hero.posZ = -2.35f;
    hero.rotX = listBoxManualSpin_ ? listBoxRotX_ : 0.06f;
    hero.rotY = listBoxManualSpin_ ? listBoxRotY_ : (0.28f + std::sin(animTime_ * 0.85f) * 0.28f);
    hero.scale = 0.96f;
    hero.platformSlug = focused.platformSlug;
    hero.frontTex = focusTex;
    hero.backTex = heroBack;
    hero.sideTex = heroSide;
    hero.fallbackBackColor = pal.ink;
    box3d_.drawBox(hero, texCache_);
    box3d_.endPass(target);

    // Right-hand metadata card on Top Screen (locked at zero parallax so text stays razor sharp!)
    float infoX = 198.0f;
    C2D_DrawRectSolid(infoX - 8, 28, 0.30f, 202, 184, pal.cardSurface().withAlpha(242).toC2D());
    C2D_DrawRectSolid(infoX - 8, 28, 0.32f, 3, 184, pal.romm400.toC2D());

    drawText(infoX, 32, 0.5f, 0.42f, pal.textPrimary, truncateText(focused.title, 72), 190.0f);
    if (!focused.fsName.empty()) {
        drawText(infoX, 76, 0.5f, 0.29f, pal.romm200, truncateText(focused.fsName, 96), 190.0f);
    }
    drawText(infoX, 118, 0.5f, 0.36f, pal.romm300, truncateText(focused.platformDisplayName, 26));

    bool canStream = streamingConfig_.isPlatformStreamable(focused.platformSlug);
    bool isNative = (CoreManifest::classifySystem(focused.platformSlug) != SystemKind::Unsupported);
    ColorRGBA badgeBg = (isNative || canStream) ? pal.romm600 : pal.ink;
    const char* badgeText = isNative ? systemBadgeLabel(focused.platformSlug) : (canStream ? "STREAM" : "BROWSE");
    C2D_DrawRectSolid(infoX, 138, 0.4f, 96, 17, badgeBg.toC2D());
    drawTextCentered(infoX + 48, 140, 0.5f, 0.35f, pal.romm200, badgeText);

    if (focused.fileSizeBytes > 0) {
        drawText(infoX, 159, 0.5f, 0.35f, pal.textSecondary, "Size: " + formatSizeLabel(focused.fileSizeBytes));
    }
    if (!focused.titleId.empty()) {
        drawText(infoX, 175, 0.5f, 0.32f, pal.textSecondary, "TID: " + focused.titleId);
    }
    drawText(infoX, 192, 0.5f, 0.31f, pal.romm300,
             telemetry_.isNew3ds ? "A: Open  |  C-Stick: Spin 3D Box" : "Press A for 3D Box & Actions");
}

void RommApp3DS::renderTopGameDetail3D(C3D_RenderTarget* target, float iod) {
    auto pal = paletteForTheme(settings_.theme);

    if (showScreenshotMode_ && !detail_.screenshotUrls.empty()) {
        const CachedTexture* shot = texCache_.getOrQueue(detail_.screenshotUrls[screenshotIdx_]);
        if (shot && shot->valid) {
            float sx = 360.0f / static_cast<float>(shot->width);
            float sy = 190.0f / static_cast<float>(shot->height);
            float sc = std::min(sx, sy);
            float dw = shot->width * sc;
            float dh = shot->height * sc;
            C2D_Image img = {const_cast<C3D_Tex*>(&shot->tex), &shot->subtex};
            C2D_DrawImageAt(img, (400.0f - dw) * 0.5f, 26.0f + (190.0f - dh) * 0.5f, 0.4f, nullptr, sc, sc);
        } else {
            drawTextCentered(200, 110, 0.5f, 0.46f, pal.textSecondary, "Loading screenshot...");
        }
        drawTextCentered(200, 222, 0.6f, 0.36f, pal.romm200,
                         "Screenshot " + std::to_string(screenshotIdx_ + 1) + "/" + std::to_string(detail_.screenshotUrls.size()) +
                         "  |  X: Next  |  Y: Back to 3D Box");
        return;
    }

    // Queue side -> back -> front LAST so LIFO always downloads the front cover first!
    const CachedTexture* sideTex  = detail_.boxArt.hasSideArt() ? texCache_.getOrQueue(detail_.boxArt.box2dSide) : nullptr;
    const CachedTexture* backTex  = detail_.boxArt.hasBackArt()
        ? texCache_.getOrQueue(detail_.boxArt.box2dBack)
        : nullptr;
    std::string detailFallbackFront = !detail_.boxArt.coverLarge.empty() ? detail_.boxArt.coverLarge : detail_.boxArt.coverSmall;
    const CachedTexture* frontTex = texCache_.getOrQueueWithFallback(detail_.boxArt.bestFrontUrl(), detailFallbackFront);

    box3d_.beginPass(target, iod);
    Box3DRenderParams bp;
    bp.posX = -0.52f;
    bp.posY = -0.04f + std::sin(animTime_ * 2.0f) * 0.02f;
    bp.posZ = -2.35f / boxZoom_;
    bp.rotX = boxRotX_;
    bp.rotY = boxRotY_;
    bp.scale = 1.06f;
    bp.platformSlug = detail_.platformSlug;
    bp.frontTex = frontTex;
    bp.backTex = backTex;
    bp.sideTex = sideTex;
    bp.fallbackBackColor = pal.ink;
    box3d_.drawBox(bp, texCache_);
    box3d_.endPass(target);

    // Sleek floating right-side info panel (zero parallax so text never doubles)
    float px = 228.0f;
    C2D_DrawRectSolid(px - 6, 32, 0.30f, 174, 176, pal.cardSurface().withAlpha(205).toC2D());
    C2D_DrawRectSolid(px - 6, 32, 0.32f, 2.5f, 176, pal.romm400.toC2D());

    drawText(px, 38, 0.5f, 0.48f, pal.textPrimary, truncateText(detail_.title, 44), 162.0f);
    float y = 88.0f;
    std::string yr = detail_.releaseYear();
    if (!yr.empty()) {
        drawText(px, y, 0.5f, 0.38f, pal.romm300, "Released: " + yr);
        y += 16.0f;
    }
    if (detail_.averageRating > 0.5f) {
        char rbuf[32];
        std::snprintf(rbuf, sizeof(rbuf), "Rating: %.0f / 100", detail_.averageRating);
        drawText(px, y, 0.5f, 0.38f, pal.badgeWarning(), rbuf);
        y += 16.0f;
    }
    if (!detail_.genres.empty()) {
        drawText(px, y, 0.5f, 0.36f, pal.textSecondary, truncateText(detail_.genres[0], 22));
        y += 16.0f;
    }
    if (detail_.fileSizeBytes > 0) {
        drawText(px, y, 0.5f, 0.36f, pal.textSecondary, "Size: " + formatSizeLabel(detail_.fileSizeBytes));
        y += 16.0f;
    }
    if (detail3dsInstalled_) {
        drawText(px, y, 0.5f, 0.38f, pal.badgeSuccess(), "Installed on 3DS");
    } else if (detailNdsInstalled_) {
        drawText(px, y, 0.5f, 0.38f, pal.badgeSuccess(), "Installed (TWiLight++)");
    } else if (detailRetroCached_) {
        drawText(px, y, 0.5f, 0.38f, pal.badgeSuccess(), "Downloaded on SD");
    }

    drawText(px, 188, 0.5f, 0.32f, pal.romm300, "CirclePad: Spin | X: Zoom | Y: Spin/Shots", 164.0f);
}

void RommApp3DS::renderBottomScreen() {
    auto pal = paletteForTheme(settings_.theme);
    C2D_TargetClear(bottom_, pal.nightLo.toC2D());
    C2D_SceneBegin(bottom_);

    C2D_DrawRectangle(0, 0, 0.0f, 320, 240,
                      pal.nightHi.toC2D(), pal.nightHi.toC2D(),
                      pal.stageLo.toC2D(), pal.nightLo.toC2D());

    if (modal_ != ActiveModal::None) {
        renderBottomModal();
        C2D_Flush();
        return;
    }

    switch (screen_) {
        case AppScreen::Onboarding:
            renderBottomOnboarding();
            break;
        case AppScreen::Library:
            switch (activeTab_) {
                case MainTab::Home:        renderBottomHome(); break;
                case MainTab::Platforms:   renderBottomPlatforms(); break;
                case MainTab::Collections: renderBottomCollections(); break;
                case MainTab::Search:      renderBottomSearch(); break;
                case MainTab::Local:       renderBottomLocal(); break;
                case MainTab::Settings:    renderBottomSettings(); break;
            }
            renderBottomTabBar();
            break;
        case AppScreen::PlatformRoms:
            renderBottomRomList(
                currentPlatformName_,
                platformRoms_,
                platformRomsTotal_,
                platRomSel_,
                platRomScroll_,
                true
            );
            renderBottomTabBar();
            break;
        case AppScreen::CollectionRoms:
            renderBottomRomList(
                currentCollectionName_,
                collectionRoms_,
                static_cast<int>(collectionRoms_.size()),
                colRomSel_,
                colRomScroll_,
                false
            );
            renderBottomTabBar();
            break;
        case AppScreen::GameDetail:
            renderBottomGameDetail();
            break;
        case AppScreen::Emulating:
            renderBottomEmulating();
            break;
        case AppScreen::Streaming:
            renderBottomStreaming();
            break;
    }
    C2D_Flush();
}

void RommApp3DS::renderBottomOnboarding() {
    auto pal = paletteForTheme(settings_.theme);
    drawTextCentered(160, 12, 0.5f, 0.54f, pal.romm200, "Connect to RomM Server");

    drawButton({16,  42, 288, 30},
               inputServerUrl_.empty() ? "Server URL (https://romm.example.com)" : ("Server: " + truncateText(inputServerUrl_, 30)),
               onboardingFocus_ == 0, pal.cardSurface(), pal.textPrimary);
    drawButton({16,  80, 140, 30}, inputUsername_.empty() ? "Username..." : truncateText(inputUsername_, 14), onboardingFocus_ == 1, pal.cardSurface(), pal.textPrimary);
    drawButton({164, 80, 140, 30}, inputPassword_.empty() ? "Password..." : "********", onboardingFocus_ == 2, pal.cardSurface(), pal.textPrimary);
    drawButton({16, 124, 140, 38}, "Sign In", onboardingFocus_ == 3, pal.romm500, ColorRGBA(255, 255, 255));
    drawButton({164,124, 140, 38}, "QR Sign-In", onboardingFocus_ == 4, pal.romm600, ColorRGBA(255, 255, 255));

    if (!onboardingError_.empty()) {
        C2D_DrawRectSolid(16, 174, 0.3f, 288, 38, pal.badgeDanger().withAlpha(55).toC2D());
        drawText(22, 178, 0.5f, 0.38f, pal.textPrimary, truncateText(onboardingError_, 72), 276.0f);
    } else {
        drawTextCentered(160, 188, 0.5f, 0.36f, pal.textSecondary, "Tap any field or use D-Pad + A  |  START: Exit");
    }
}

void RommApp3DS::renderBottomTabBar() {
    auto pal = paletteForTheme(settings_.theme);
    C2D_DrawRectSolid(0, 208, 0.70f, 320, 32, pal.nightHi.toC2D());
    C2D_DrawRectSolid(0, 208, 0.72f, 320, 1.5f, pal.romm500.withAlpha(140).toC2D());

    const float tabW = 320.0f / 6.0f;
    const float cy = 224.0f;

    for (int i = 0; i < 6; ++i) {
        bool active = (static_cast<int>(activeTab_) == i && screen_ == AppScreen::Library);
        float x = i * tabW;
        float cx = x + tabW * 0.5f;
        if (active) {
            C2D_DrawRectSolid(x + 3, 210, 0.74f, tabW - 6, 28, pal.romm600.toC2D());
            C2D_DrawRectSolid(x + 6, 208, 0.76f, tabW - 12, 2.5f, pal.romm200.toC2D());
        }

        u32 fg  = (active ? ColorRGBA(255, 255, 255) : pal.textSecondary).toC2D();
        u32 cut = (active ? pal.romm600 : pal.nightHi).toC2D();

        switch (i) {
            case 0: // Home (House)
                C2D_DrawTriangle(cx, cy - 8.0f, fg, cx - 9.0f, cy - 0.5f, fg, cx + 9.0f, cy - 0.5f, fg, 0.80f);
                C2D_DrawRectSolid(cx - 6.5f, cy - 1.0f, 0.80f, 13.0f, 9.0f, fg);
                C2D_DrawRectSolid(cx - 2.0f, cy + 2.5f, 0.82f, 4.0f, 5.5f, cut);
                break;

            case 1: // Platforms / Systems (Gamepad)
                C2D_DrawCircleSolid(cx - 5.5f, cy + 0.5f, 0.80f, 4.8f, fg);
                C2D_DrawCircleSolid(cx + 5.5f, cy + 0.5f, 0.80f, 4.8f, fg);
                C2D_DrawRectSolid(cx - 5.5f, cy - 4.3f, 0.80f, 11.0f, 8.6f, fg);
                // D-pad cutout on left
                C2D_DrawRectSolid(cx - 7.8f, cy - 0.5f, 0.82f, 4.6f, 1.6f, cut);
                C2D_DrawRectSolid(cx - 6.3f, cy - 2.0f, 0.82f, 1.6f, 4.6f, cut);
                // Two face button dots on right
                C2D_DrawCircleSolid(cx + 4.3f, cy + 1.4f, 0.82f, 1.2f, cut);
                C2D_DrawCircleSolid(cx + 7.0f, cy - 0.8f, 0.82f, 1.2f, cut);
                break;

            case 2: // Collections (2x2 Library Grid)
                C2D_DrawRectSolid(cx - 6.8f, cy - 6.8f, 0.80f, 5.8f, 5.8f, fg);
                C2D_DrawRectSolid(cx + 1.0f, cy - 6.8f, 0.80f, 5.8f, 5.8f, fg);
                C2D_DrawRectSolid(cx - 6.8f, cy + 1.0f, 0.80f, 5.8f, 5.8f, fg);
                C2D_DrawRectSolid(cx + 1.0f, cy + 1.0f, 0.80f, 5.8f, 5.8f, fg);
                break;

            case 3: // Search (Magnifying Glass)
                C2D_DrawCircleSolid(cx - 1.6f, cy - 1.6f, 0.80f, 5.6f, fg);
                C2D_DrawCircleSolid(cx - 1.6f, cy - 1.6f, 0.82f, 3.4f, cut);
                C2D_DrawLine(cx + 2.2f, cy + 2.2f, fg, cx + 7.2f, cy + 7.2f, fg, 2.5f, 0.81f);
                break;

            case 4: // Local / Downloads (Arrow into Tray)
                C2D_DrawRectSolid(cx - 1.3f, cy - 7.5f, 0.80f, 2.6f, 7.0f, fg);
                C2D_DrawTriangle(cx - 5.2f, cy - 1.0f, fg, cx + 5.2f, cy - 1.0f, fg, cx, cy + 4.0f, fg, 0.80f);
                C2D_DrawRectSolid(cx - 7.2f, cy + 5.4f, 0.80f, 14.4f, 2.2f, fg);
                C2D_DrawRectSolid(cx - 7.2f, cy + 2.4f, 0.80f, 2.2f, 4.8f, fg);
                C2D_DrawRectSolid(cx + 5.0f, cy + 2.4f, 0.80f, 2.2f, 4.8f, fg);
                break;

            case 5: // Settings (Gear / Cog)
                for (int t = 0; t < 8; ++t) {
                    float ang = static_cast<float>(t) * 0.78539816f;
                    float tx = cx + std::cos(ang) * 6.0f;
                    float ty = cy + std::sin(ang) * 6.0f;
                    C2D_DrawCircleSolid(tx, ty, 0.80f, 1.7f, fg);
                }
                C2D_DrawCircleSolid(cx, cy, 0.81f, 5.2f, fg);
                C2D_DrawCircleSolid(cx, cy, 0.83f, 2.4f, cut);
                break;
        }
    }
}

void RommApp3DS::renderBottomHome() {
    auto pal = paletteForTheme(settings_.theme);
    drawText(10, 5, 0.5f, 0.44f, pal.romm200, "Home Library  (L/R: Tabs, X: Shelf)");

    static const char* kShelves[3] = {"Continue", "Recent", "Installed"};
    for (int i = 0; i < 3; ++i) {
        bool on = (homeShelf_ == i);
        drawButton({4.0f + i * 105.0f, 26.0f, 101.0f, 22.0f}, kShelves[i], on,
                   on ? pal.romm500 : pal.cardSurface(),
                   on ? ColorRGBA(255, 255, 255) : pal.textSecondary);
    }

    constexpr int kVisible = 5;
    if (homeShelf_ == 2) {
        int count = static_cast<int>(localRoms_.size());
        if (homeSel_ < homeScroll_) homeScroll_ = homeSel_;
        if (homeSel_ >= homeScroll_ + kVisible) homeScroll_ = homeSel_ - kVisible + 1;
        for (int i = 0; i < kVisible && homeScroll_ + i < count; ++i) {
            int idx = homeScroll_ + i;
            bool sel = (idx == homeSel_);
            float y = 54.0f + i * 28.0f;
            C2D_DrawRectSolid(8, y, 0.3f, 304, 25, (sel ? pal.romm600 : pal.cardSurface()).toC2D());
            drawText(14, y + 5, 0.5f, 0.41f, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary,
                     formatListTitle(localRoms_[idx].title, 29, sel, animTime_));
            drawText(246, y + 6, 0.5f, 0.34f, pal.romm200, truncateText(localRoms_[idx].platformSlug, 8));
        }
        if (count == 0) drawTextCentered(160, 120, 0.5f, 0.44f, pal.textSecondary, "No installed or cached games");
        return;
    }

    const auto& list = (homeShelf_ == 0) ? continuePlaying_ : recentlyAdded_;
    int count = static_cast<int>(list.size());
    if (homeSel_ < homeScroll_) homeScroll_ = homeSel_;
    if (homeSel_ >= homeScroll_ + kVisible) homeScroll_ = homeSel_ - kVisible + 1;

    for (int i = 0; i < kVisible && homeScroll_ + i < count; ++i) {
        int idx = homeScroll_ + i;
        bool sel = (idx == homeSel_);
        float y = 54.0f + i * 28.0f;
        C2D_DrawRectSolid(8, y, 0.3f, 304, 25, (sel ? pal.romm600 : pal.cardSurface()).toC2D());
        const auto& r = list[idx];
        bool isLocal = (localRomIds_.count(r.id) > 0);
        drawText(14, y + 5, 0.5f, 0.41f, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary,
                 formatListTitle(r.title, isLocal ? 26 : 29, sel, animTime_));
        if (isLocal) {
            drawText(224, y + 6, 0.5f, 0.33f, pal.badgeSuccess(), "SD");
        }
        drawText(246, y + 6, 0.5f, 0.34f, pal.romm200, truncateText(r.platformSlug, 8));
    }
    if (count == 0) {
        drawTextCentered(160, 120, 0.5f, 0.44f, pal.textSecondary,
                         homeShelf_ == 0 ? "No recently played games yet" : "Library is empty");
    }
}

void RommApp3DS::renderBottomPlatforms() {
    auto pal = paletteForTheme(settings_.theme);
    drawText(10, 6, 0.5f, 0.46f, pal.romm200, "Platforms (" + std::to_string(platforms_.size()) + ")");

    constexpr int kVisible = 6;
    int count = static_cast<int>(platforms_.size());
    if (platSel_ < platScroll_) platScroll_ = platSel_;
    if (platSel_ >= platScroll_ + kVisible) platScroll_ = platSel_ - kVisible + 1;

    for (int i = 0; i < kVisible && platScroll_ + i < count; ++i) {
        int idx = platScroll_ + i;
        bool sel = (idx == platSel_);
        float y = 30.0f + i * 28.0f;
        C2D_DrawRectSolid(8, y, 0.3f, 304, 25, (sel ? pal.romm600 : pal.cardSurface()).toC2D());
        drawText(14, y + 5, 0.5f, 0.42f, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary, truncateText(platforms_[idx].displayName, 26));
        drawText(254, y + 6, 0.5f, 0.36f, pal.romm200, std::to_string(platforms_[idx].romCount));
    }
}

void RommApp3DS::renderBottomRomList(
    const std::string& header,
    const std::vector<LibraryRom>& roms,
    int total,
    int& selectedIdx,
    int& scrollIdx,
    bool canPaginate
) {
    auto pal = paletteForTheme(settings_.theme);
    const bool hasNext = canPaginate && (platformRomsOffset_ + kPageSize < total);

    if (batchSelectMode_) {
        drawButton({4, 2, 58, 22}, "Cancel", false, pal.cardSurface(), pal.romm200);
        size_t selCnt = batchSelectedRomIds_.size();
        drawText(68, 5, 0.5f, 0.38f, pal.textSecondary,
                 selCnt == 0 ? "Tap / A to pick" : (std::to_string(selCnt) + " selected"));
        drawButton({200, 2, 116, 22},
                   "Download (" + std::to_string(selCnt) + ")",
                   selCnt > 0,
                   selCnt > 0 ? pal.badgeSuccess() : pal.cardSurface(),
                   selCnt > 0 ? ColorRGBA(255, 255, 255) : pal.textPrimary);
    } else {
        drawButton({4, 2, 54, 22}, "< Back", false, pal.cardSurface(), pal.romm200);
        drawText(62, 5, 0.5f, 0.42f, pal.textPrimary,
                 truncateText(header, hasNext ? 13 : 19) + " (" + std::to_string(total) + ")");
        if (hasNext) {
            drawButton({196, 2, 54, 22}, "Select", false, pal.cardSurface(), pal.romm200);
            drawButton({254, 2, 62, 22}, "Next >", false, pal.romm600, ColorRGBA(255, 255, 255));
        } else {
            drawButton({254, 2, 62, 22}, "Select", false, pal.cardSurface(), pal.romm200);
        }
    }

    constexpr int kVisible = 6;
    int count = static_cast<int>(roms.size());
    if (selectedIdx < scrollIdx) scrollIdx = selectedIdx;
    if (selectedIdx >= scrollIdx + kVisible) scrollIdx = selectedIdx - kVisible + 1;

    for (int i = 0; i < kVisible && scrollIdx + i < count; ++i) {
        int idx = scrollIdx + i;
        bool sel = (idx == selectedIdx);
        float y = 30.0f + i * 28.0f;
        const auto& r = roms[idx];
        bool isLocal = (localRomIds_.count(r.id) > 0);
        bool isPicked = batchSelectMode_ && (batchSelectedRomIds_.count(r.id) > 0);
        ColorRGBA rowBg = isPicked ? pal.romm500 : (sel ? pal.romm600 : pal.cardSurface());
        C2D_DrawRectSolid(8, y, 0.3f, 304, 25, rowBg.toC2D());

        if (batchSelectMode_) {
            const char* box = isLocal ? "[SD]" : (isPicked ? "[x]" : "[ ]");
            ColorRGBA boxCol = isLocal ? pal.badgeSuccess()
                             : (isPicked ? ColorRGBA(255, 255, 255) : pal.romm200);
            drawText(14, y + 5, 0.5f, 0.39f, boxCol, box);
            drawText(44, y + 5, 0.5f, 0.40f, (sel || isPicked) ? ColorRGBA(255, 255, 255) : pal.textPrimary,
                     formatListTitle(r.title, 33, sel, animTime_));
        } else {
            drawText(14, y + 5, 0.5f, 0.41f, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary,
                     formatListTitle(r.title, isLocal ? 33 : 37, sel, animTime_));
            if (isLocal) {
                drawText(286, y + 6, 0.5f, 0.35f, pal.badgeSuccess(), "SD");
            }
        }
    }
    if (count == 0) drawTextCentered(160, 110, 0.5f, 0.44f, pal.textSecondary, "No games found");
}

void RommApp3DS::renderBottomCollections() {
    auto pal = paletteForTheme(settings_.theme);
    drawText(10, 6, 0.5f, 0.46f, pal.romm200, "Collections (" + std::to_string(collections_.size()) + ")");

    constexpr int kVisible = 6;
    int count = static_cast<int>(collections_.size());
    if (colSel_ < colScroll_) colScroll_ = colSel_;
    if (colSel_ >= colScroll_ + kVisible) colScroll_ = colSel_ - kVisible + 1;

    for (int i = 0; i < kVisible && colScroll_ + i < count; ++i) {
        int idx = colScroll_ + i;
        bool sel = (idx == colSel_);
        float y = 30.0f + i * 28.0f;
        C2D_DrawRectSolid(8, y, 0.3f, 304, 25, (sel ? pal.romm600 : pal.cardSurface()).toC2D());
        drawText(14, y + 5, 0.5f, 0.42f, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary, truncateText(collections_[idx].name, 26));
        drawText(254, y + 6, 0.5f, 0.36f, pal.romm200, std::to_string(collections_[idx].romCount));
    }
    if (count == 0) drawTextCentered(160, 110, 0.5f, 0.44f, pal.textSecondary, "No collections on server");
}

void RommApp3DS::renderBottomSearch() {
    auto pal = paletteForTheme(settings_.theme);
    drawText(10, 6, 0.5f, 0.46f, pal.romm200, "Search Library (Tap bar or press Y)");
    drawButton({10, 28, 300, 26},
               searchQuery_.empty() ? "Tap to search games..." : ("Query: " + truncateText(searchQuery_, 28)),
               true, pal.cardSurface(), pal.textPrimary);

    constexpr int kVisible = 5;
    int count = static_cast<int>(searchResults_.size());
    if (searchSel_ < searchScroll_) searchScroll_ = searchSel_;
    if (searchSel_ >= searchScroll_ + kVisible) searchScroll_ = searchSel_ - kVisible + 1;

    for (int i = 0; i < kVisible && searchScroll_ + i < count; ++i) {
        int idx = searchScroll_ + i;
        bool sel = (idx == searchSel_);
        float y = 58.0f + i * 28.0f;
        C2D_DrawRectSolid(8, y, 0.3f, 304, 25, (sel ? pal.romm600 : pal.cardSurface()).toC2D());
        const auto& r = searchResults_[idx];
        bool isLocal = (localRomIds_.count(r.id) > 0);
        drawText(14, y + 5, 0.5f, 0.41f, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary,
                 formatListTitle(r.title, isLocal ? 26 : 29, sel, animTime_));
        if (isLocal) {
            drawText(224, y + 6, 0.5f, 0.33f, pal.badgeSuccess(), "SD");
        }
        drawText(246, y + 6, 0.5f, 0.34f, pal.romm200, truncateText(r.platformSlug, 8));
    }
}

void RommApp3DS::renderBottomLocal() {
    auto pal = paletteForTheme(settings_.theme);
    constexpr int kVisible = 6;
    int count = static_cast<int>(localRoms_.size());
    int totalPages = std::max(1, (count + kVisible - 1) / kVisible);
    int curPage = (count > 0) ? (localSel_ / kVisible) + 1 : 1;
    std::string hdr = "Local (" + std::to_string(count) + ") P" + std::to_string(curPage) + "/" + std::to_string(totalPages);
    drawText(10, 5, 0.5f, 0.42f, pal.romm200, hdr);
    if (totalPages > 1) {
        drawButton({156, 2, 26, 22}, "<", false, pal.cardSurface(), pal.romm200);
        drawButton({184, 2, 26, 22}, ">", false, pal.cardSurface(), pal.romm200);
    }
    drawButton({214, 2, 100, 22}, "Clear (X)", false, pal.badgeDanger().withAlpha(180), ColorRGBA(255, 255, 255));

    if (localSel_ < localScroll_) localScroll_ = localSel_;
    if (localSel_ >= localScroll_ + kVisible) localScroll_ = localSel_ - kVisible + 1;

    for (int i = 0; i < kVisible && localScroll_ + i < count; ++i) {
        int idx = localScroll_ + i;
        bool sel = (idx == localSel_);
        float y = 30.0f + i * 28.0f;
        C2D_DrawRectSolid(8, y, 0.3f, 304, 25, (sel ? pal.romm600 : pal.cardSurface()).toC2D());
        drawText(14, y + 5, 0.5f, 0.41f, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary,
                 formatListTitle(localRoms_[idx].title, 31, sel, animTime_));
        const char* tag = localRoms_[idx].isInstalled3ds ? "3DS" : (localRoms_[idx].isInstalledNds ? "DS" : "ROM");
        drawText(276, y + 6, 0.5f, 0.35f, pal.badgeSuccess(), tag);
    }
    if (count == 0) drawTextCentered(160, 110, 0.5f, 0.44f, pal.textSecondary, "No downloaded or installed titles");
}

void RommApp3DS::renderBottomSettings() {
    auto pal = paletteForTheme(settings_.theme);

    const bool has3d    = Platform3DS::has3dScreen();
    const bool isNew3ds = telemetry_.isNew3ds;
    std::vector<std::string> rows;
    rows.reserve(11);
    rows.push_back(std::string("Theme: ") + themeDisplayName(settings_.theme));
    if (has3d) {
        rows.push_back(std::string("Stereoscopic 3D UI: ") + (settings_.video.enableStereo3dUi ? "ON" : "OFF"));
    }
    rows.push_back(std::string("Auto Cloud Save Sync: ") + (settings_.autoSyncSaves ? "ON" : "OFF"));
    rows.push_back(std::string("3DS Save Format: ") + (settings_.azaharCompat3dsSaves ? "Azahar Compat" : "Native (3ds-native)"));
    if (isNew3ds) {
        rows.push_back(std::string("GBA Core (New 3DS): ") + (settings_.preferGpspOnNew3ds ? "gpSP (Fast)" : "mGBA (Accurate)"));
        rows.push_back(std::string("SNES Core (New 3DS): ") + (settings_.preferSnes9x2002OnNew3ds ? "Snes9x 2002 (Fast)" : "Snes9x (Accurate)"));
    }
    rows.push_back(std::string("Show Browse-Only Systems: ") + (settings_.showUnsupportedSystems ? "ON" : "OFF"));
    rows.push_back("BIOS / Firmware Manager  >");
    rows.push_back("Recalculate SD Cache Size");
    rows.push_back("Clear Cover Cache");
    rows.push_back("Log Out (" + settings_.username + ")");

    constexpr int kVisible = 7;
    const int n = static_cast<int>(rows.size());
    int maxScroll = std::max(0, n - kVisible);
    int scroll = std::clamp(settingsScroll_, 0, maxScroll);

    drawText(10, 5, 0.5f, 0.45f, pal.romm200, "Settings");
    if (n > kVisible) {
        char ind[24];
        std::snprintf(ind, sizeof(ind), "%d/%d", settingsSel_ + 1, n);
        drawText(278, 6, 0.5f, 0.36f, pal.textSecondary, ind);
    }

    const float startY  = 28.0f;
    const float rowStep = 25.0f;
    const float rowH    = 22.0f;
    for (int vis = 0; vis < kVisible && (scroll + vis) < n; ++vis) {
        int i = scroll + vis;
        bool sel = (i == settingsSel_);
        float y = startY + vis * rowStep;
        ColorRGBA bg = (i == n - 1 && sel) ? pal.badgeDanger() : (sel ? pal.romm600 : pal.cardSurface());
        C2D_DrawRectSolid(8, y, 0.3f, 304, rowH, bg.toC2D());
        drawText(14, y + 4, 0.5f, 0.39f, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary, rows[i]);
    }
}

void RommApp3DS::renderBottomGameDetail() {
    auto pal = paletteForTheme(settings_.theme);
    drawButton({4, 2, 58, 22}, "< Back", false, pal.cardSurface(), pal.romm200);
    drawText(68, 5, 0.5f, 0.42f, pal.textPrimary, truncateText(detail_.title, 28));

    // Summary & interactive touch-drag spin box
    C2D_DrawRectSolid(10, 28, 0.3f, 300, 108, pal.cardSurface().toC2D());
    std::string summary = detail_.summary.empty()
        ? "Drag here or use Circle Pad to spin the 3D game case on the Top Screen!"
        : truncateText(detail_.summary, 240);
    drawText(16, 33, 0.5f, 0.36f, pal.textSecondary, summary, 288.0f);

    // System-specific primary & secondary action deck!
    SystemKind kind = CoreManifest::classifySystem(detail_.platformSlug);
    std::string btn0, btn1, btn2, btn3;
    ColorRGBA btn0Col = pal.romm500;
    ColorRGBA btn1Col = pal.romm600;

    if (kind == SystemKind::Nintendo3DS) {
        btn0 = detail3dsInstalled_ ? "Launch 3DS Game" : "Install to 3DS";
        btn0Col = detail3dsInstalled_ ? pal.badgeSuccess() : pal.romm500;
        btn1 = "Save Sync";
        btn3 = detail3dsInstalled_ ? "Uninstall 3DS" : "Reset 3D View";
    } else if (kind == SystemKind::NintendoDS) {
        btn0 = detailNdsInstalled_ ? "Launch DS Game" : "Install to DS";
        btn0Col = detailNdsInstalled_ ? pal.badgeSuccess() : pal.romm500;
        btn1 = "Save Sync";
        btn3 = detailNdsInstalled_ ? "Remove DS ROM" : "Reset 3D View";
    } else if (kind == SystemKind::NativeRetro) {
        btn0 = "Play";
        btn1 = "Choose Save";
        btn3 = detailRetroCached_ ? "Remove ROM" : "Download";
    } else if (streamingConfig_.isPlatformStreamable(detail_.platformSlug)) {
        btn0 = "Stream";
        btn0Col = pal.romm500;
        btn1 = boxAutoSpin_ ? "Pause 3D Spin" : "Spin 3D Box";
        btn3 = "Reset 3D View";
    } else {
        btn0 = "Browse Only";
        btn0Col = pal.cardSurface();
        btn1 = boxAutoSpin_ ? "Pause 3D Spin" : "Spin 3D Box";
        btn3 = "Reset 3D View";
    }
    btn2 = detailIsFavorite_ ? "Unfavorite" : "Favorite";
    ColorRGBA btn0Fg  = (btn0 == "Browse Only") ? pal.textPrimary : ColorRGBA(255, 255, 255);
    ColorRGBA btn3Col = (kind == SystemKind::NativeRetro && !detailRetroCached_) ? pal.romm600 : pal.cardSurface();
    ColorRGBA btn3Fg  = (kind == SystemKind::NativeRetro && !detailRetroCached_) ? ColorRGBA(255, 255, 255) : pal.textPrimary;

    drawButton({10,  144, 146, 38}, btn0, detailActionSel_ == 0, btn0Col, btn0Fg);
    drawButton({164, 144, 146, 38}, btn1, detailActionSel_ == 1, btn1Col, ColorRGBA(255, 255, 255));
    drawButton({10,  190, 146, 34}, btn2, detailActionSel_ == 2, pal.cardSurface(), pal.textPrimary);
    drawButton({164, 190, 146, 34}, btn3, detailActionSel_ == 3, btn3Col, btn3Fg);
}

void RommApp3DS::renderBottomEmulating() {
    auto pal = paletteForTheme(settings_.theme);

    if (!emuPaused_) {
        if (Platform3DS::isBottomDimmed()) {
            C2D_DrawRectSolid(0, 0, 0.9f, 320, 240, C2D_Color32(0, 0, 0, 255));
            if (Platform3DS::isOld2ds()) {
                drawTextCentered(160, 114, 0.95f, 0.36f, ColorRGBA(38, 38, 42, 255), "Tap screen to wake");
            }
            return;
        }
        // Active Gameplay Companion Deck on Bottom Screen!
        C2D_DrawRectSolid(10, 10, 0.3f, 300, 66, pal.cardSurface().toC2D());
        drawTextSingleLineFit(textBuf_, 18, 16, 0.5f, 0.46f, 284.0f, pal.textPrimary,
                              truncateText(emu_.config().romTitle, 36));
        char stats[96];
        const std::string shownCore = shortCoreHudName(
            emu_.config().coreDisplayName.empty()
                ? emu_.config().coreId
                : emu_.config().coreDisplayName);
        std::snprintf(stats, sizeof(stats), "Core: %s | %.1f FPS | Audio: %s",
                      shownCore.c_str(),
                      emu_.currentFps(),
                      emu_.audioAvailable() ? "ON" : "No DSP");
        drawTextSingleLineFit(textBuf_, 18, 40, 0.5f, 0.36f, 284.0f, pal.romm300, stats);
        drawTextSingleLineFit(textBuf_, 18, 56, 0.5f, 0.34f, 284.0f,
                              emu_.audioAvailable() ? pal.textSecondary : pal.badgeWarning(),
                              emu_.audioAvailable() ? "Pause: Tap below, ZL/ZR, or L+R+START"
                                                    : "No DSP: L+Down+Select -> Misc -> Dump DSP");

        drawButton({16,  86, 288, 42}, "Pause Menu", true, pal.romm500, ColorRGBA(255, 255, 255));
        drawButton({16, 138, 138, 36}, "Quick Save (S" + std::to_string(emuStateSlot_) + ")", false, pal.romm600, ColorRGBA(255, 255, 255));
        drawButton({166,138, 138, 36}, "Quick Load (S" + std::to_string(emuStateSlot_) + ")", false, pal.romm600, ColorRGBA(255, 255, 255));
        drawButton({16, 184, 138, 36}, emuFastForward_ ? "Fast Fwd: ON" : "Fast Fwd: OFF", false,
                   emuFastForward_ ? pal.badgeWarning() : pal.cardSurface(), pal.textPrimary);
        drawButton({166,184, 138, 36}, "Dim Bottom LCD", false, pal.cardSurface(), pal.textSecondary);
        return;
    }

    // Full Interactive Bottom-Screen Pause Menu (while game stays crisp on Top Screen!)
    drawText(10, 5, 0.5f, 0.46f, pal.romm200, "In-Game Pause Menu  (X: Exit No Sync)");
    std::string items[8] = {
        "Resume Game",
        "Save State  < Slot " + std::to_string(emuStateSlot_) + " >",
        "Load State  < Slot " + std::to_string(emuStateSlot_) + " >",
        "Sync Save to RomM Now",
        "Video Options  >",
        "Controls Remap  >",
        "Reset Game",
        "Save & Exit (Cloud Sync)"
    };

    for (int i = 0; i < 8; ++i) {
        bool sel = (i == emuPauseSel_);
        float y = 30.0f + i * 25.0f;
        ColorRGBA bg = (i == 7 && sel) ? pal.badgeSuccess() : (sel ? pal.romm500 : pal.cardSurface());
        C2D_DrawRectSolid(10, y, 0.3f, 300, 22, bg.toC2D());
        drawText(18, y + 4, 0.5f, 0.40f, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary, items[i]);
    }
}

void RommApp3DS::renderBottomStreaming() {
    auto pal = paletteForTheme(settings_.theme);

    if (!streamPaused_) {
        if (Platform3DS::isBottomDimmed()) {
            C2D_DrawRectSolid(0, 0, 0.9f, 320, 240, C2D_Color32(0, 0, 0, 255));
            if (Platform3DS::isOld2ds()) {
                drawTextCentered(160, 114, 0.95f, 0.36f, ColorRGBA(38, 38, 42, 255), "Tap screen to wake");
            }
            return;
        }
        // Compact top strip: Telemetry card + PAUSE + DIM (keeps Exit buttons safely inside Pause Menu)
        auto drawPanel = [&](const TouchRect& r, ColorRGBA bg, ColorRGBA border, bool thickBorder = false) {
            float b = thickBorder ? 1.5f : 1.0f;
            C2D_DrawRectSolid(r.x - b, r.y - b, 0.30f, r.w + b * 2.0f, r.h + b * 2.0f, border.toC2D());
            C2D_DrawRectSolid(r.x, r.y, 0.35f, r.w, r.h, bg.toC2D());
        };

        ColorRGBA idleAccent = pal.isLight ? pal.romm500 : pal.romm300;
        drawPanel(stream_deck::kInfo, pal.cardSurface(), pal.cardBorder());
        const float infoPadX = 6.0f;
        const float infoMaxW = stream_deck::kInfo.w - infoPadX * 2.0f;
        drawTextSingleLineFit(textBuf_, stream_deck::kInfo.x + infoPadX, stream_deck::kInfo.y + 4.0f,
                              0.5f, 0.42f, infoMaxW, pal.textPrimary,
                              truncateText(stream_.params().romTitle, 28));
        char stats[112];
        std::snprintf(stats, sizeof(stats), "%s | %.1f FPS | %s",
                      shortCoreHudName(stream_.params().emulatorLabel).c_str(),
                      stream_.currentFps(),
                      stream_.audioReady() ? "Opus" : "No DSP");
        drawTextSingleLineFit(textBuf_, stream_deck::kInfo.x + infoPadX, stream_deck::kInfo.y + 19.0f,
                              0.5f, 0.31f, infoMaxW, idleAccent, stats);
        drawTextSingleLineFit(textBuf_, stream_deck::kInfo.x + infoPadX, stream_deck::kInfo.y + 32.0f,
                              0.5f, 0.28f, infoMaxW, pal.textSecondary, stream_.statusLine());

        drawPanel(stream_deck::kPause, pal.romm500, pal.romm200);
        drawTextCenteredFit(textBuf_, stream_deck::kPause.x + stream_deck::kPause.w * 0.5f,
                            stream_deck::kPause.y + 8.0f, 0.5f, 0.40f, stream_deck::kPause.w - 8.0f,
                            ColorRGBA(255, 255, 255), "PAUSE");
        drawTextCenteredFit(textBuf_, stream_deck::kPause.x + stream_deck::kPause.w * 0.5f,
                            stream_deck::kPause.y + 25.0f, 0.5f, 0.30f, stream_deck::kPause.w - 8.0f,
                            pal.romm200, "Menu");

        drawPanel(stream_deck::kDim, pal.cardSurface(), pal.cardBorder());
        drawTextCenteredFit(textBuf_, stream_deck::kDim.x + stream_deck::kDim.w * 0.5f,
                            stream_deck::kDim.y + 8.0f, 0.5f, 0.40f, stream_deck::kDim.w - 6.0f,
                            pal.textPrimary, "DIM");
        drawTextCenteredFit(textBuf_, stream_deck::kDim.x + stream_deck::kDim.w * 0.5f,
                            stream_deck::kDim.y + 25.0f, 0.5f, 0.30f, stream_deck::kDim.w - 6.0f,
                            pal.textSecondary, "LCD");

        if (!telemetry_.isNew3ds) {
            // Old 3DS / Old 2DS companion deck: ZL/ZR triggers + L3/R3 + stylus Right Stick
            auto drawCompactPad = [&](const TouchRect& r, const char* label, const char* subtitle,
                                      bool pressed, bool locked) {
                const bool active = pressed || locked;
                ColorRGBA bg = pressed ? pal.romm500 : (locked ? pal.romm600 : pal.cardSurface());
                ColorRGBA border = pressed ? pal.romm200 : (locked ? pal.badgeSuccess() : pal.cardBorder());
                drawPanel(r, bg, border, active);

                float cx = r.x + r.w * 0.5f;
                ColorRGBA txt = active ? ColorRGBA(255, 255, 255) : pal.textPrimary;
                ColorRGBA sub = pressed ? ColorRGBA(240, 246, 250)
                                        : (locked ? pal.badgeSuccess() : pal.textSecondary);
                float titleY = r.y + (r.h >= 70.0f ? 16.0f : 9.0f);
                float subY   = r.y + (r.h >= 70.0f ? 44.0f : 31.0f);
                drawTextCenteredFit(textBuf_, cx, titleY, 0.50f, 0.62f, r.w - 10.0f, txt, label);
                drawTextCenteredFit(textBuf_, cx, subY, 0.50f, 0.30f, r.w - 8.0f, sub,
                                    pressed ? "HELD" : (locked ? "LOCKED" : subtitle));
            };

            drawCompactPad(stream_deck::kO3dsZL, "ZL", "LT Trigger", streamTouchZL_, streamLockZL_);
            drawCompactPad(stream_deck::kO3dsL3, "L3", "Left Click", streamTouchL3_, streamLockL3_);
            drawCompactPad(stream_deck::kO3dsZR, "ZR", "RT Trigger", streamTouchZR_, streamLockZR_);
            drawCompactPad(stream_deck::kO3dsR3, "R3", "Right Click", streamTouchR3_, streamLockR3_);

            // Center stylus Right Stick (R-STICK) analog circular pad
            {
                const TouchRect& r = stream_deck::kO3dsRStick;
                ColorRGBA bg = streamTouchRStick_ ? pal.romm600 : pal.cardSurface();
                ColorRGBA border = streamTouchRStick_ ? pal.romm200 : pal.cardBorder();
                drawPanel(r, bg, border, streamTouchRStick_);

                const float cx = r.x + r.w * 0.5f;
                const float cy = r.y + r.h * 0.5f;
                const float ringR = 50.0f;
                ColorRGBA ringCol = streamTouchRStick_ ? pal.romm200 : pal.romm400;
                ColorRGBA wellCol = pal.isLight ? pal.nightLo : pal.ink;
                C2D_DrawCircleSolid(cx, cy, 0.38f, ringR, ringCol.toC2D());
                C2D_DrawCircleSolid(cx, cy, 0.40f, ringR - 2.0f, wellCol.toC2D());
                // Subtle crosshair guides
                ColorRGBA crossCol = pal.cardBorder();
                C2D_DrawRectSolid(cx - (ringR - 8.0f), cy - 0.5f, 0.42f, (ringR - 8.0f) * 2.0f, 1.0f, crossCol.toC2D());
                C2D_DrawRectSolid(cx - 0.5f, cy - (ringR - 8.0f), 0.42f, 1.0f, (ringR - 8.0f) * 2.0f, crossCol.toC2D());

                float nubX = cx + (static_cast<float>(streamTouchRStickX_) / 140.0f) * (ringR - 14.0f);
                float nubY = cy - (static_cast<float>(streamTouchRStickY_) / 140.0f) * (ringR - 14.0f);
                ColorRGBA nubRing = streamTouchRStick_ ? ColorRGBA(255, 255, 255) : pal.romm300;
                ColorRGBA nubFill = streamTouchRStick_ ? pal.romm500 : pal.cardSurface();
                C2D_DrawCircleSolid(nubX, nubY, 0.45f, 14.0f, nubRing.toC2D());
                C2D_DrawCircleSolid(nubX, nubY, 0.47f, 11.5f, nubFill.toC2D());
                drawTextCenteredFit(textBuf_, cx, r.y + 4.0f, 0.50f, 0.30f, r.w - 8.0f,
                                    streamTouchRStick_ ? ColorRGBA(255, 255, 255) : idleAccent, "R-STICK");
            }

            // Bottom Lock Row: ZL LK | L3 LK | UNLOCK | R3 LK | ZR LK
            auto drawLockBtn = [&](const TouchRect& r, const char* lbl, bool locked) {
                ColorRGBA bg = locked ? pal.badgeSuccess() : pal.cardSurface();
                ColorRGBA bd = locked ? ColorRGBA(255, 255, 255) : pal.cardBorder();
                drawPanel(r, bg, bd, locked);
                drawTextCenteredInRect(textBuf_, r, 0.50f, 0.33f, 4.0f,
                                       locked ? ColorRGBA(255, 255, 255) : pal.textSecondary, lbl);
            };
            drawLockBtn(stream_deck::kO3dsLockZL, streamLockZL_ ? "ZL:ON" : "ZL LK", streamLockZL_);
            drawLockBtn(stream_deck::kO3dsLockL3, streamLockL3_ ? "L3:ON" : "L3 LK", streamLockL3_);
            drawLockBtn(stream_deck::kO3dsLockR3, streamLockR3_ ? "R3:ON" : "R3 LK", streamLockR3_);
            drawLockBtn(stream_deck::kO3dsLockZR, streamLockZR_ ? "ZR:ON" : "ZR LK", streamLockZR_);

            const bool anyLock = streamLockZL_ || streamLockZR_ || streamLockL3_ || streamLockR3_;
            if (anyLock) {
                drawPanel(stream_deck::kO3dsUnlock, pal.badgeWarning(), ColorRGBA(255, 255, 255), true);
                drawTextCenteredInRect(textBuf_, stream_deck::kO3dsUnlock, 0.50f, 0.32f, 3.0f,
                                       ColorRGBA(255, 255, 255), "UNLOCK");
            } else {
                drawPanel(stream_deck::kO3dsUnlock, pal.cardSurface(), pal.cardBorder());
                float ucx = stream_deck::kO3dsUnlock.x + stream_deck::kO3dsUnlock.w * 0.5f;
                drawTextCenteredFit(textBuf_, ucx, stream_deck::kO3dsUnlock.y + 4.0f, 0.50f, 0.26f,
                                    stream_deck::kO3dsUnlock.w - 4.0f, pal.textSecondary, "L+R+ST");
                drawTextCenteredFit(textBuf_, ucx, stream_deck::kO3dsUnlock.y + 16.0f, 0.50f, 0.26f,
                                    stream_deck::kO3dsUnlock.w - 4.0f, idleAccent, "Pause");
            }
            return;
        }

        // New 3DS / New 2DS XL Tactile Stick-Click Touch Deck: L3 | L3+R3 (single-touch bridge) | R3
        const bool bothTouch = streamTouchL3_ && streamTouchR3_;

        auto drawStickPad = [&](const TouchRect& r, const char* label, const char* subtitle,
                                bool pressed, bool locked) {
            const bool active = pressed || locked;
            ColorRGBA bg = pressed ? pal.romm500 : (locked ? pal.romm600 : pal.cardSurface());
            ColorRGBA border = pressed ? pal.romm200 : (locked ? pal.badgeSuccess() : pal.cardBorder());
            drawPanel(r, bg, border, active);

            float cx = r.x + r.w * 0.5f;
            float capCy = r.y + 52.0f;
            ColorRGBA ringCol = pressed ? ColorRGBA(255, 255, 255) : (locked ? pal.badgeSuccess() : pal.romm400);
            ColorRGBA capCol = active ? pal.ink : (pal.isLight ? pal.nightLo : pal.nightHi);
            C2D_DrawCircleSolid(cx, capCy, 0.40f, 29.0f, ringCol.toC2D());
            C2D_DrawCircleSolid(cx, capCy, 0.42f, 26.5f, capCol.toC2D());

            ColorRGBA capTxt = active ? ColorRGBA(255, 255, 255) : pal.textPrimary;
            TouchRect capRect = {cx - 24.0f, capCy - 18.0f, 48.0f, 36.0f};
            drawTextCenteredInRect(textBuf_, capRect, 0.50f, 0.76f, 2.0f, capTxt, label);

            const char* stateLbl = pressed ? "PRESSED" : (locked ? "LOCKED" : "HOLD / TAP");
            ColorRGBA stateCol = pressed ? ColorRGBA(255, 255, 255)
                                         : (locked ? pal.badgeSuccess() : idleAccent);
            drawTextCenteredFit(textBuf_, cx, r.y + 92.0f, 0.50f, 0.36f, r.w - 12.0f, stateCol, stateLbl);
            drawTextCenteredFit(textBuf_, cx, r.y + 109.0f, 0.50f, 0.30f, r.w - 12.0f,
                                active ? ColorRGBA(235, 242, 245) : pal.textSecondary, subtitle);
        };

        drawStickPad(stream_deck::kL3, "L3", "Left Stick Click", streamTouchL3_, streamLockL3_);

        // Center L3+R3 bridge pad (lets one thumb press both on 3DS single-touch resistive screen!)
        {
            const TouchRect& r = stream_deck::kL3R3;
            const bool active = bothTouch || (streamLockL3_ && streamLockR3_);
            ColorRGBA bg = bothTouch ? pal.romm500 : (active ? pal.romm600 : pal.cardSurface());
            ColorRGBA border = bothTouch ? pal.romm200 : (active ? pal.badgeSuccess() : pal.cardBorder());
            drawPanel(r, bg, border, active);

            float cx = r.x + r.w * 0.5f;
            float maxW = r.w - 8.0f;
            ColorRGBA mainCol = active ? ColorRGBA(255, 255, 255) : pal.textPrimary;
            ColorRGBA subCol = active ? ColorRGBA(235, 242, 245) : idleAccent;
            drawTextCenteredFit(textBuf_, cx, r.y + 28.0f, 0.50f, 0.46f, maxW, mainCol, "L3");
            drawTextCenteredFit(textBuf_, cx, r.y + 49.0f, 0.50f, 0.50f, maxW, subCol, "+");
            drawTextCenteredFit(textBuf_, cx, r.y + 72.0f, 0.50f, 0.46f, maxW, mainCol, "R3");
            drawTextCenteredFit(textBuf_, cx, r.y + 104.0f, 0.50f, 0.30f, maxW,
                                bothTouch ? ColorRGBA(255, 255, 255) : pal.textSecondary,
                                bothTouch ? "ACTIVE" : "BOTH");
        }

        drawStickPad(stream_deck::kR3, "R3", "Right Stick Click", streamTouchR3_, streamLockR3_);

        // Bottom Lock/Latch Row (solves Hold-to-Sprint / Steady-Aim while steering sticks!)
        {
            ColorRGBA lBg = streamLockL3_ ? pal.badgeSuccess() : pal.cardSurface();
            ColorRGBA lBorder = streamLockL3_ ? ColorRGBA(255, 255, 255) : pal.cardBorder();
            drawPanel(stream_deck::kLockL3, lBg, lBorder, streamLockL3_);
            drawTextCenteredInRect(textBuf_, stream_deck::kLockL3, 0.50f, 0.38f, 6.0f,
                                   streamLockL3_ ? ColorRGBA(255, 255, 255) : pal.textSecondary,
                                   streamLockL3_ ? "L3 LOCK: ON" : "L3 LOCK: OFF");

            const bool anyLock = streamLockL3_ || streamLockR3_;
            if (anyLock) {
                drawPanel(stream_deck::kUnlock, pal.badgeWarning(), ColorRGBA(255, 255, 255), true);
                drawTextCenteredInRect(textBuf_, stream_deck::kUnlock, 0.50f, 0.34f, 4.0f,
                                       ColorRGBA(255, 255, 255), "UNLOCK");
            } else {
                drawPanel(stream_deck::kUnlock, pal.cardSurface(), pal.cardBorder());
                float ucx = stream_deck::kUnlock.x + stream_deck::kUnlock.w * 0.5f;
                drawTextCenteredFit(textBuf_, ucx, stream_deck::kUnlock.y + 6.0f, 0.50f, 0.28f,
                                    stream_deck::kUnlock.w - 6.0f, pal.textSecondary, "L+R+ST");
                drawTextCenteredFit(textBuf_, ucx, stream_deck::kUnlock.y + 19.0f, 0.50f, 0.28f,
                                    stream_deck::kUnlock.w - 6.0f, idleAccent, "Pause");
            }

            ColorRGBA rBg = streamLockR3_ ? pal.badgeSuccess() : pal.cardSurface();
            ColorRGBA rBorder = streamLockR3_ ? ColorRGBA(255, 255, 255) : pal.cardBorder();
            drawPanel(stream_deck::kLockR3, rBg, rBorder, streamLockR3_);
            drawTextCenteredInRect(textBuf_, stream_deck::kLockR3, 0.50f, 0.38f, 6.0f,
                                   streamLockR3_ ? ColorRGBA(255, 255, 255) : pal.textSecondary,
                                   streamLockR3_ ? "R3 LOCK: ON" : "R3 LOCK: OFF");
        }
        return;
    }

    const bool n3ds = telemetry_.isNew3ds;
    drawText(10, 4, 0.5f, 0.42f, pal.romm200, "Stream Pause  (L/R or D-Pad: Adjust)");
    std::string items[9] = {
        "Resume Stream",
        "Live Save State  < Slot " + std::to_string(streamStateSlot_) + " >",
        "Load Save State  < Slot " + std::to_string(streamStateSlot_) + " >",
        std::string("Bitrate:  < ") + stream_presets::bitrateLabel(n3ds, streamBitrateIdx_) + " >",
        std::string("Resolution:  < ") + stream_presets::resLabel(n3ds, streamResIdx_) + " >",
        std::string("Target FPS:  ") +
            (n3ds ? (streamTargetFps_ == 30 ? "< 30 FPS >" : "< 60 FPS >") : "30 FPS (Old 3DS cap)"),
        "Controls Remap (Per-Button)  >",
        "Save & Exit Stream",
        "Exit Without Saving"
    };

    for (int i = 0; i < 9; ++i) {
        bool sel = (i == streamPauseSel_);
        float y = 26.0f + i * 23.0f;
        ColorRGBA bg = (i == 7 && sel) ? pal.badgeSuccess()
                     : (i == 8 && sel) ? pal.badgeDanger()
                     : (sel ? pal.romm500 : pal.cardSurface());
        C2D_DrawRectSolid(10, y, 0.3f, 300, 20, bg.toC2D());
        drawText(18, y + 3, 0.5f, 0.38f, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary, items[i]);
    }
}

void RommApp3DS::renderBottomModal() {
    auto pal = paletteForTheme(settings_.theme);

    if (modal_ == ActiveModal::SavePicker) {
        constexpr int kVisible = 7;
        int totalRows = 2 + static_cast<int>(detailServerSaves_.size());
        if (savePickerSel_ < savePickerScroll_) savePickerScroll_ = savePickerSel_;
        if (savePickerSel_ >= savePickerScroll_ + kVisible) savePickerScroll_ = savePickerSel_ - kVisible + 1;
        drawText(10, 8, 0.5f, 0.48f, pal.romm200, "Choose Save  (B: Back)");
        if (totalRows > kVisible) {
            char ind[24];
            std::snprintf(ind, sizeof(ind), "%d/%d", savePickerSel_ + 1, totalRows);
            drawText(272, 10, 0.5f, 0.36f, pal.textSecondary, ind);
        }
        for (int vi = 0; vi < kVisible && savePickerScroll_ + vi < totalRows; ++vi) {
            int i = savePickerScroll_ + vi;
            bool sel = (i == savePickerSel_);
            float y = 34.0f + vi * 28.0f;
            C2D_DrawRectSolid(10, y, 0.3f, 300, 25, (sel ? pal.romm600 : pal.cardSurface()).toC2D());
            std::string label;
            if (i == 0) label = "Latest Synced Save (Recommended)";
            else if (i == 1) label = "Start Fresh (Backup Local First)";
            else {
                const auto& sv = detailServerSaves_[i - 2];
                label = (sv.slot.empty() ? std::string("cloud") : sv.slot) + " - " + truncateText(sv.fileName, 20);
            }
            drawText(16, y + 5, 0.5f, 0.40f, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary, label);
        }
        return;
    }

    if (modal_ == ActiveModal::SaveConflict) {
        auto fmtUtc = [](const std::string& iso) -> std::string {
            if (iso.size() < 16 || iso.rfind("1970-01-01", 0) == 0) return "Unknown";
            std::string out = iso.substr(0, 16);
            if (out[10] == 'T') out[10] = ' ';
            return out + " UTC";
        };
        auto cmpKey = [](const std::string& iso) -> std::string {
            if (iso.rfind("1970-01-01", 0) == 0) return {};
            return iso.size() >= 19 ? iso.substr(0, 19) : iso;
        };
        std::string lk = cmpKey(pendingConflict_.localUpdatedAt);
        std::string sk = cmpKey(pendingConflict_.serverUpdatedAt);
        bool localNewer = !lk.empty() && !sk.empty() && lk > sk;
        bool cloudNewer = !lk.empty() && !sk.empty() && sk > lk;

        drawTextCentered(160, 10, 0.5f, 0.52f, pal.badgeWarning(), "Save Sync Conflict");
        C2D_DrawRectSolid(12, 34, 0.3f, 296, 102, pal.cardSurface().toC2D());
        drawText(18, 40, 0.5f, 0.42f, pal.textPrimary, truncateText(pendingConflict_.romTitle, 32));
        drawText(18, 62, 0.5f, 0.35f, localNewer ? pal.badgeSuccess() : pal.textSecondary,
                 "Local: " + fmtUtc(pendingConflict_.localUpdatedAt) + " (" + formatSizeLabel(pendingConflict_.localSizeBytes) + ")");
        drawText(18, 82, 0.5f, 0.35f, cloudNewer ? pal.badgeSuccess() : pal.textSecondary,
                 "Cloud: " + fmtUtc(pendingConflict_.serverUpdatedAt));
        drawText(18, 104, 0.5f, 0.34f, pal.romm300,
                 localNewer ? "Local save is newer." : (cloudNewer ? "Cloud save is newer." : "Both saves differ."));
        drawText(18, 119, 0.5f, 0.31f, pal.textSecondary, "Automatic backup saved before any overwrite.");

        // Two-line action buttons clearly marking which save is newer
        const TouchRect rLocal  = {12, 146, 144, 46};
        const TouchRect rServer = {164, 146, 144, 46};
        auto drawConflictBtn = [&](const TouchRect& r, const std::string& title, const std::string& sub, bool isNewer, ColorRGBA bg) {
            if (isNewer) {
                C2D_DrawRectSolid(r.x - 2, r.y - 2, 0.38f, r.w + 4, r.h + 4, ColorRGBA(255, 255, 255).toC2D());
            }
            C2D_DrawRectSolid(r.x, r.y, 0.40f, r.w, r.h, bg.toC2D());
            drawTextCentered(r.x + r.w * 0.5f, r.y + 7, 0.5f, 0.42f, ColorRGBA(255, 255, 255), title);
            drawTextCentered(r.x + r.w * 0.5f, r.y + 26, 0.5f, 0.34f,
                             isNewer ? ColorRGBA(255, 240, 140) : ColorRGBA(225, 225, 225), sub);
        };
        drawConflictBtn(rLocal, "Keep Local (A)",
                        localNewer ? "* NEWER *" : (cloudNewer ? "Older" : "Local copy"),
                        localNewer, pal.romm500);
        drawConflictBtn(rServer, "Use Cloud (X)",
                        cloudNewer ? "* NEWER *" : (localNewer ? "Older" : "Cloud copy"),
                        cloudNewer, pal.badgeSuccess());
        drawTextCentered(160, 206, 0.5f, 0.38f, pal.textSecondary, "Press B to cancel");
        return;
    }

    if (modal_ == ActiveModal::BiosManager) {
        drawText(10, 6, 0.5f, 0.42f, pal.romm200, "BIOS Manager (A: Get, Y: Get All, B: Back)");
        for (int i = 0; i < static_cast<int>(biosRows_.size()) && i < 9; ++i) {
            bool sel = (i == biosSel_);
            float y = 32.0f + i * 22.0f;
            C2D_DrawRectSolid(8, y, 0.3f, 304, 20, (sel ? pal.romm600 : pal.cardSurface()).toC2D());
            drawText(14, y + 3, 0.5f, 0.36f, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary, biosRows_[i].fileName);
            const char* st = biosRows_[i].installed ? "INSTALLED" : (biosRows_[i].firmwareId > 0 ? "DOWNLOAD" : "MISSING");
            ColorRGBA col = biosRows_[i].installed ? pal.badgeSuccess()
                          : (biosRows_[i].firmwareId > 0 ? pal.romm300 : pal.badgeWarning());
            drawText(238, y + 3, 0.5f, 0.34f, col, st);
        }
        return;
    }

    if (modal_ == ActiveModal::VideoOptions) {
        drawText(10, 8, 0.5f, 0.48f, pal.romm200, "Video Options  (B: Back)");
        std::string opts[5] = {
            std::string("Sharp Pixel Filter: ") + (settings_.video.sharpFilter ? "ON" : "OFF"),
            std::string("Integer Scaling: ") + (settings_.video.integerScaling ? "ON" : "OFF"),
            std::string("CRT Scanlines: ") + (settings_.video.scanlinesEnabled ? "ON" : "OFF"),
            std::string("Stretch Full Screen: ") + (settings_.video.stretchFull ? "ON" : "OFF"),
            std::string("Dim Bottom LCD in Game: ") + (settings_.video.dimBottomScreen ? "ON" : "OFF")
        };
        for (int i = 0; i < 5; ++i) {
            bool sel = (i == videoOptSel_);
            float y = 34.0f + i * 30.0f;
            C2D_DrawRectSolid(10, y, 0.3f, 300, 26, (sel ? pal.romm500 : pal.cardSurface()).toC2D());
            drawText(18, y + 5, 0.5f, 0.42f, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary, opts[i]);
        }
        return;
    }

    if (modal_ == ActiveModal::ControlsRemap) {
        std::string sys = CoreManifest::canonicalSystemSlug(emu_.config().platformSlug);
        auto it = settings_.controllerMappings.find(sys);
        ControllerMapping m = (it != settings_.controllerMappings.end())
            ? it->second
            : CoreManifest::defaultMappingForSystem(sys);

        drawText(10, 4, 0.5f, 0.42f, pal.romm200, "Remap Controls (" + sys + ")");
        drawText(10, 19, 0.5f, 0.31f, pal.textSecondary, "L/R or D-Pad: Change  |  Y: Reset  |  B: Back");

        static const char* k3dsBtns[10] = {
            "3DS A", "3DS B", "3DS X", "3DS Y", "3DS L",
            "3DS R", "3DS ZL", "3DS ZR", "3DS SELECT", "3DS START"
        };
        const int curVals[10] = {
            m.mapA, m.mapB, m.mapX, m.mapY, m.mapL,
            m.mapR, m.mapZL, m.mapZR, m.mapSelect, m.mapStart
        };

        constexpr int kRows = 11;
        constexpr int kVisible = 8;
        if (controlsRemapSel_ < controlsRemapScroll_) controlsRemapScroll_ = controlsRemapSel_;
        if (controlsRemapSel_ >= controlsRemapScroll_ + kVisible) controlsRemapScroll_ = controlsRemapSel_ - kVisible + 1;

        for (int i = 0; i < kVisible && controlsRemapScroll_ + i < kRows; ++i) {
            int r = controlsRemapScroll_ + i;
            bool sel = (r == controlsRemapSel_);
            float y = 34.0f + i * 23.0f;
            C2D_DrawRectSolid(8, y, 0.3f, 304, 20, (sel ? pal.romm500 : pal.cardSurface()).toC2D());
            if (r == 0) {
                drawText(14, y + 3, 0.5f, 0.37f, sel ? ColorRGBA(255, 255, 255) : pal.romm200,
                         "Quick Preset:  < Cycle Layout >");
            } else {
                drawText(14, y + 3, 0.5f, 0.37f, sel ? ColorRGBA(255, 255, 255) : pal.textPrimary, k3dsBtns[r - 1]);
                drawText(120, y + 3, 0.5f, 0.35f, sel ? ColorRGBA(255, 240, 170) : pal.romm300,
                         std::string("->  < ") + retroJoypadName(curVals[r - 1]) + " >");
            }
        }
        return;
    }

    if (modal_ == ActiveModal::StreamControlsRemap) {
        std::string key = CoreManifest::canonicalSystemSlug(stream_.params().platform);
        if (key.empty()) key = stream_.params().platform;
        bool isGc = (key == "ngc" || key == "gamecube" || key == "gc");
        StreamButtonMapping sm = activeStreamMapping();

        drawText(10, 4, 0.5f, 0.42f, pal.romm200, "Stream Controls (" + key + ")");
        drawText(10, 19, 0.5f, 0.31f, pal.textSecondary, "L/R or D-Pad: Change  |  Y: Reset  |  B: Back");

        static const char* k3dsBtns[10] = {
            "3DS A", "3DS B", "3DS X", "3DS Y", "3DS L",
            "3DS R", "3DS ZL", "3DS ZR", "3DS SELECT", "3DS START"
        };
        const int curVals[10] = {
            sm.mapA, sm.mapB, sm.mapX, sm.mapY, sm.mapL,
            sm.mapR, sm.mapZL, sm.mapZR, sm.mapSelect, sm.mapStart
        };

        constexpr int kRows = 11;
        constexpr int kVisible = 8;
        if (streamRemapSel_ < streamRemapScroll_) streamRemapScroll_ = streamRemapSel_;
        if (streamRemapSel_ >= streamRemapScroll_ + kVisible) streamRemapScroll_ = streamRemapSel_ - kVisible + 1;

        for (int i = 0; i < kVisible && streamRemapScroll_ + i < kRows; ++i) {
            int r = streamRemapScroll_ + i;
            bool sel = (r == streamRemapSel_);
            float y = 34.0f + i * 23.0f;
            C2D_DrawRectSolid(8, y, 0.3f, 304, 20, (sel ? pal.romm500 : pal.cardSurface()).toC2D());
            if (r == 0) {
                drawTextSingleLineFit(textBuf_, 14, y + 3, 0.5f, 0.37f, 292.0f,
                                      sel ? ColorRGBA(255, 255, 255) : pal.romm200,
                                      "Preset:  < Xbox / Nintendo / GameCube >");
            } else {
                drawTextSingleLineFit(textBuf_, 14, y + 3, 0.5f, 0.37f, 86.0f,
                                      sel ? ColorRGBA(255, 255, 255) : pal.textPrimary,
                                      k3dsBtns[r - 1]);
                drawTextSingleLineFit(textBuf_, 104, y + 3, 0.5f, 0.34f, 202.0f,
                                      sel ? ColorRGBA(255, 240, 170) : pal.romm300,
                                      std::string("-> < ") + streamTargetName(curVals[r - 1], isGc) + " >");
            }
        }
        return;
    }
}

} // namespace romm3ds
