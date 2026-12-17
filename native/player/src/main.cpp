// main.cpp — rommulus-player entry point (LINUX_X64.md section 12).
//
// Reads a launch request JSON (`--request <file>`), validates it against
// trusted roots taken from the ROMM_PLAYER_* environment contract, loads
// the Libretro core through the platform-neutral engine, runs it with an
// SDL3 window/audio/input stack, and atomically writes a result JSON.
// Supports software-rendered cores plus N64 and GameCube GLES3 paths; no
// network, no tokens.
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <shobjidl.h>
#else
#include <sys/file.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <fcntl.h>
#include <pwd.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "atomic_file_store.h"
#include "emulation_session.h"

#include "native/engine/AudioSink.h"
#include "native/engine/DynamicLibrary.h"
#include "native/engine/LogSink.h"
#include "native/engine/VideoSink.h"

#include "native/player/binding_capture.h"
#include "native/player/binding_sidecar.h"
#include "native/player/display_geometry.h"
#include "native/player/keyboard_binding_sidecar.h"
#include "native/player/pause_menu.h"
#include "native/player/pause_overlay.h"
#include "native/player/presentation_dirty_state.h"
#include "native/player/protocol.h"
#include "native/player/save_metadata.h"
#include "native/player/sdl_audio_sink.h"
#include "native/player/sdl_dynamic_library.h"
#include "native/player/sdl_hardware_context.h"
#include "native/player/sdl_input.h"
#include "native/player/sdl_log_sink.h"
#include "native/player/sdl_video_sink.h"
#include "native/player/steam_deck.h"
#include "native/player/validation.h"

namespace {

// SIGTERM/SIGINT flip this flag; the main loop checks it once per frame.
// The handler does nothing else (async-signal-safe by construction).
std::atomic<bool> g_signal_flag{false};

// The fd / handle backing <stateRoot>/<sessionId>.lock, held open for the
// process lifetime so the OS lock survives until exit (the kernel releases the
// lock when the handle is closed at termination). Intentionally never closed.
// The .lock FILE itself is likewise left in stateRoot on purpose: unlinking
// the file would race with another process trying to lock the same name.
#ifdef _WIN32
HANDLE g_sessionLockHandle = INVALID_HANDLE_VALUE;

std::wstring utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return std::wstring();
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return std::wstring();
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), wide.data(), needed);
    return wide;
}

BOOL WINAPI consoleCtrlHandler(DWORD) {
    g_signal_flag.store(true, std::memory_order_relaxed);
    return TRUE;
}
#else
int g_sessionLockFd = -1;
#endif

void signalHandler(int) { g_signal_flag.store(true, std::memory_order_relaxed); }

#ifndef _WIN32
// Teardown can block inside an uncooperative core or its dependencies. The
// result is committed before teardown starts, so this process-level timeout
// can terminate safely without leaving the desktop supervisor waiting.
void teardownTimeoutHandler(int) { ::_exit(0); }
#endif

#ifndef ROMM_STEAM_DECK_PLAYER
// Rasterizes PauseOverlay off-window into RGBA8888 pixels for hardware-
// rendering cores (mupen64plus_next/dolphin/lrps2) on normal Linux.
//
// A hardware-rendering core's SDL_Window is SDL_WINDOW_OPENGL and its sole
// GL context/swap owner is SdlHardwareContext; no SDL_Renderer may ever
// target that window (creating or destroying one there has been observed to
// invalidate the core's EGL/GL context). SDL_CreateSoftwareRenderer instead
// draws PauseOverlay into a plain SDL_Surface that owns no window, and the
// resulting pixels are handed to SdlHardwareContext::setOverlayFrame(),
// which composites them over the retained game framebuffer the next time
// its own swapBuffers() runs on the emulation thread.
class HardwareOverlayRaster {
public:
    ~HardwareOverlayRaster() { reset(); }

    // Rasterizes `draw` at outputWidth x outputHeight and stages the result
    // on `context`. No-op (leaving whatever was previously staged) if the
    // surface/renderer cannot be (re)allocated at the requested size.
    void repaint(romm::player::SdlHardwareContext& context, int outputWidth, int outputHeight,
                 const std::function<void(SDL_Renderer*)>& draw) {
        if (outputWidth <= 0 || outputHeight <= 0) return;
        if (surface_ == nullptr || width_ != outputWidth || height_ != outputHeight) {
            reset();
            surface_ = SDL_CreateSurface(outputWidth, outputHeight, SDL_PIXELFORMAT_RGBA32);
            if (surface_ == nullptr) return;
            renderer_ = SDL_CreateSoftwareRenderer(surface_);
            if (renderer_ == nullptr) {
                SDL_DestroySurface(surface_);
                surface_ = nullptr;
                return;
            }
            width_ = outputWidth;
            height_ = outputHeight;
        }
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
        SDL_RenderClear(renderer_);
        draw(renderer_);
        SDL_RenderPresent(renderer_);
        // The overlay fills the whole surface opaquely, so a straight
        // row-by-row copy (honoring the surface's pitch) is all
        // SdlHardwareContext needs to upload the frame to its GL texture.
        if (SDL_LockSurface(surface_)) {
            context.setOverlayFrame(
                surface_->pixels, static_cast<unsigned>(surface_->w),
                static_cast<unsigned>(surface_->h), static_cast<size_t>(surface_->pitch));
            SDL_UnlockSurface(surface_);
        }
    }

    void reset() {
        if (renderer_ != nullptr) {
            romm::player::PauseOverlay::releaseRendererResources(renderer_);
            SDL_DestroyRenderer(renderer_);
            renderer_ = nullptr;
        }
        if (surface_ != nullptr) {
            SDL_DestroySurface(surface_);
            surface_ = nullptr;
        }
        width_ = 0;
        height_ = 0;
    }

private:
    SDL_Surface* surface_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    int width_ = 0;
    int height_ = 0;
};
#endif  // !ROMM_STEAM_DECK_PLAYER

// Identity control lists for BindingCaptureCoordinator::sample(): the level
// arrays in SdlInput::CapturePortSample are indexed by PadButton/PadAxis
// value, so the coordinator receives every control each frame.
constexpr romm::player::PadButton kAllPadButtons[romm::player::kPadButtonCount] = {
    romm::player::PadButton::kSouth,      romm::player::PadButton::kEast,
    romm::player::PadButton::kWest,       romm::player::PadButton::kNorth,
    romm::player::PadButton::kBack,       romm::player::PadButton::kStart,
    romm::player::PadButton::kLeftShoulder,   romm::player::PadButton::kRightShoulder,
    romm::player::PadButton::kDpadUp,     romm::player::PadButton::kDpadDown,
    romm::player::PadButton::kDpadLeft,   romm::player::PadButton::kDpadRight,
    romm::player::PadButton::kLeftStick,  romm::player::PadButton::kRightStick,
};
constexpr romm::player::PadAxis kAllPadAxes[romm::player::kPadAxisCount] = {
    romm::player::PadAxis::kLeftX,    romm::player::PadAxis::kLeftY,
    romm::player::PadAxis::kRightX,   romm::player::PadAxis::kRightY,
    romm::player::PadAxis::kLeftTrigger, romm::player::PadAxis::kRightTrigger,
};

std::string envVar(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr ? value : "";
}

std::string homeDirectory() {
#ifdef _WIN32
    const std::string profile = envVar("USERPROFILE");
    if (!profile.empty()) return profile;
    const std::string home = envVar("HOME");
    if (!home.empty()) return home;
    return ".";
#else
    const std::string home = envVar("HOME");
    if (!home.empty()) return home;
    const struct passwd* entry = getpwuid(getuid());
    if (entry != nullptr && entry->pw_dir != nullptr) return entry->pw_dir;
    return ".";
#endif
}

#if !defined(_WIN32) && !defined(__APPLE__)
// XDG base-directory lookup with the standard per-variable default under
// $HOME.
std::string xdgHome(const char* name, const std::string& home, const char* relativeDefault) {
    const std::string value = envVar(name);
    if (!value.empty()) return value;
    return home + relativeDefault;
}
#endif

std::string parentDirectory(const std::string& path) {
    const std::size_t pos = path.find_last_of("/\\");
    if (pos == std::string::npos) return ".";
    if (pos == 0) return "/";
#ifdef _WIN32
    if (pos == 2 && path[1] == ':') return path.substr(0, 3);
#endif
    return path.substr(0, pos);
}

std::optional<std::filesystem::path> currentExecutablePath() {
#ifdef _WIN32
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return std::nullopt;
        if (len < buf.size()) {
            buf.resize(len);
            return std::filesystem::path(buf);
        }
        buf.resize(buf.size() * 2);
    }
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size == 0) return std::nullopt;
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return std::nullopt;
    std::error_code pathError;
    const std::filesystem::path executable =
        std::filesystem::canonical(std::filesystem::path(buf.c_str()), pathError);
    if (pathError) return std::filesystem::path(buf.c_str());
    return executable;
#else
    std::error_code pathError;
    const std::filesystem::path executable =
        std::filesystem::read_symlink("/proc/self/exe", pathError);
    if (pathError) return std::nullopt;
    return executable;
#endif
}

// Single source of truth for the hardware-rendering core classification:
// these cores render through the player's SDL-managed OpenGL context
// (offscreen compositor on Linux, direct framebuffer on Steam Deck) instead
// of the software video sink. Every hardware-vs-software decision in this
// file — GL context attributes, SdlHardwareContext creation, the pause-menu
// present() gate, and the Steam Deck player re-exec — must go through this
// helper so a new GL core is added in exactly one place.
bool isHardwareRenderingCore(const std::string& coreId) {
    return coreId == "mupen64plus_next" || coreId == "dolphin" ||
           coreId == "lrps2";
}

int controllerPortCountForCore(const std::string& coreId) {
    if (coreId == "mupen64plus_next" || coreId == "dolphin") return 4;
    if (coreId == "mgba" || coreId == "gambatte" ||
        coreId == "mednafen_ngp" || coreId == "mednafen_wswan" ||
        coreId == "handy") {
        return 1;
    }
    return 2;
}

std::optional<std::string> dolphinSystemDirectory() {
    const auto executable = currentExecutablePath();
    if (!executable.has_value()) return std::nullopt;

    const std::array<std::filesystem::path, 3> roots = {
        executable->parent_path() / "share/rommulus",
        executable->parent_path() / "../share/rommulus",
        executable->parent_path() / "../Resources/share/rommulus",
    };
    for (const auto& root : roots) {
        if (std::filesystem::is_directory(root / "dolphin-emu/Sys")) {
            std::error_code canonicalError;
            const auto canonical = std::filesystem::weakly_canonical(root, canonicalError);
            if (!canonicalError) return canonical.string();
        }
    }
    return std::nullopt;
}

// Locates the packaged lrps2 GameIndex.yaml relative to the player
// executable, mirroring dolphinSystemDirectory(): share/rommulus under the
// bin directory, its parent, or macOS .app Contents/Resources. Returns nullopt
// when this build does not ship it (the core then falls back to its built-in
// compatibility database).
std::optional<std::string> lrps2GameIndexPath() {
    const auto executable = currentExecutablePath();
    if (!executable.has_value()) return std::nullopt;

    const std::array<std::filesystem::path, 3> roots = {
        executable->parent_path() / "share/rommulus/lrps2/resources",
        executable->parent_path() / "../share/rommulus/lrps2/resources",
        executable->parent_path() / "../Resources/share/rommulus/lrps2/resources",
    };
    for (const auto& root : roots) {
        const std::filesystem::path candidate = root / "GameIndex.yaml";
        if (std::filesystem::is_regular_file(candidate)) {
            std::error_code canonicalError;
            const auto canonical = std::filesystem::weakly_canonical(candidate, canonicalError);
            if (!canonicalError) return canonical.string();
        }
    }
    return std::nullopt;
}

// Builds the TrustedRoots from the ROMM_PLAYER_* environment contract.
// Every root falls back to an XDG-based default under ~/.local/share,
// ~/.cache, and ~/.local/state so a manually launched player still has a
// sane (if narrow) trust policy:
//   coreRoot  $ROMM_PLAYER_CORE_ROOT   or $XDG_DATA_HOME/rommulus/cores
//   cacheRoot $ROMM_PLAYER_CACHE_ROOT  or $XDG_CACHE_HOME/rommulus
//   dataRoot  $ROMM_PLAYER_DATA_ROOT   or $XDG_DATA_HOME/rommulus
//   stateRoot $ROMM_PLAYER_STATE_ROOT  or $XDG_STATE_HOME/rommulus
romm::player::TrustedRoots trustedRootsFromEnv() {
    romm::player::TrustedRoots roots;
    const std::string home = homeDirectory();
#ifdef _WIN32
    const std::string localAppData = envVar("LOCALAPPDATA");
    const std::string winBase =
        localAppData.empty() ? (home + "\\AppData\\Local\\RomMulus") : (localAppData + "\\RomMulus");
    roots.coreRoot = envVar("ROMM_PLAYER_CORE_ROOT");
    if (roots.coreRoot.empty()) roots.coreRoot = winBase + "\\data\\cores";
    roots.cacheRoot = envVar("ROMM_PLAYER_CACHE_ROOT");
    if (roots.cacheRoot.empty()) roots.cacheRoot = winBase + "\\cache";
    roots.dataRoot = envVar("ROMM_PLAYER_DATA_ROOT");
    if (roots.dataRoot.empty()) roots.dataRoot = winBase + "\\data";
    roots.stateRoot = envVar("ROMM_PLAYER_STATE_ROOT");
    if (roots.stateRoot.empty()) roots.stateRoot = winBase + "\\state";
#elif defined(__APPLE__)
    const std::string macBase = home + "/Library/Application Support/RomMulus";
    roots.coreRoot = envVar("ROMM_PLAYER_CORE_ROOT");
    if (roots.coreRoot.empty()) roots.coreRoot = macBase + "/data/cores";
    roots.cacheRoot = envVar("ROMM_PLAYER_CACHE_ROOT");
    if (roots.cacheRoot.empty()) roots.cacheRoot = home + "/Library/Caches/RomMulus";
    roots.dataRoot = envVar("ROMM_PLAYER_DATA_ROOT");
    if (roots.dataRoot.empty()) roots.dataRoot = macBase + "/data";
    roots.stateRoot = envVar("ROMM_PLAYER_STATE_ROOT");
    if (roots.stateRoot.empty()) roots.stateRoot = macBase + "/state";
#else
    const std::string dataHome = xdgHome("XDG_DATA_HOME", home, "/.local/share");
    const std::string cacheHome = xdgHome("XDG_CACHE_HOME", home, "/.cache");
    const std::string stateHome = xdgHome("XDG_STATE_HOME", home, "/.local/state");

    roots.coreRoot = envVar("ROMM_PLAYER_CORE_ROOT");
    if (roots.coreRoot.empty()) roots.coreRoot = dataHome + "/rommulus/cores";
    roots.cacheRoot = envVar("ROMM_PLAYER_CACHE_ROOT");
    if (roots.cacheRoot.empty()) roots.cacheRoot = cacheHome + "/rommulus";
    roots.dataRoot = envVar("ROMM_PLAYER_DATA_ROOT");
    if (roots.dataRoot.empty()) roots.dataRoot = dataHome + "/rommulus";
    roots.stateRoot = envVar("ROMM_PLAYER_STATE_ROOT");
    if (roots.stateRoot.empty()) roots.stateRoot = stateHome + "/rommulus";
#endif

    // "coreId=revision;coreId=revision" — malformed entries are skipped.
    const std::string allowed = envVar("ROMM_PLAYER_ALLOWED_CORES");
    std::size_t pos = 0;
    while (pos <= allowed.size()) {
        const std::size_t sep = allowed.find(';', pos);
        const std::string entry = allowed.substr(pos, sep == std::string::npos ? sep : sep - pos);
        if (!entry.empty()) {
            const std::size_t eq = entry.find('=');
            if (eq != std::string::npos && eq > 0) {
                roots.allowedCores[entry.substr(0, eq)] = entry.substr(eq + 1);
            }
        }
        if (sep == std::string::npos) break;
        pos = sep + 1;
    }

    const std::string expectedHash = envVar("ROMM_PLAYER_EXPECTED_CONTENT_HASH");
    if (!expectedHash.empty()) roots.expectedContentHash = expectedHash;

    const std::string stateRoot = roots.stateRoot;
#ifdef _WIN32
    std::string canonicalStateRoot = stateRoot;
    if (const auto resolved = romm::player::canonicalPath(stateRoot); resolved.has_value()) {
        canonicalStateRoot = *resolved;
    }
    roots.sessionActive = [canonicalStateRoot](const std::string& sessionId) -> bool {
        if (sessionId.empty()) return false;
        const std::string name = sessionId + ".lock";
        if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos ||
            name == "." || name == "..") {
            std::fprintf(stderr, "warning: session lock name for %s escapes the state root; rejecting\n",
                         sessionId.c_str());
            return true;
        }
        const std::string lockPath = canonicalStateRoot + "/" + name;
        const std::wstring wideLock = utf8ToWide(lockPath);
        if (wideLock.empty()) return true;
        const DWORD attrs = GetFileAttributesW(wideLock.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            std::fprintf(stderr, "warning: session lock for %s is a reparse point; rejecting\n",
                         sessionId.c_str());
            return true;
        }
        // Exclusive open (dwShareMode = 0) acts as an OS-held per-process lock
        // that Windows automatically releases when this process exits.
        HANDLE handle = CreateFileW(
            wideLock.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            const DWORD err = GetLastError();
            if (err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION) {
                return true;  // a live player already owns this session
            }
            std::fprintf(stderr, "warning: could not create session lock %s (win32=%lu)\n",
                         lockPath.c_str(), static_cast<unsigned long>(err));
            return false;
        }
        g_sessionLockHandle = handle;  // held until process exit
        return false;
    };
#else
    std::string canonicalStateRoot = stateRoot;
    char resolvedRoot[4096];
    if (::realpath(stateRoot.c_str(), resolvedRoot) != nullptr) {
        canonicalStateRoot.assign(resolvedRoot);
    } else if (!canonicalStateRoot.empty() && canonicalStateRoot.back() == '/') {
        canonicalStateRoot.pop_back();
    }
    roots.sessionActive = [canonicalStateRoot](const std::string& sessionId) -> bool {
        if (sessionId.empty()) return false;
        const std::string lockPath = canonicalStateRoot + "/" + sessionId + ".lock";
        const std::string rootPrefix = canonicalStateRoot + "/";
        char resolvedLock[4096];
        if (::realpath(lockPath.c_str(), resolvedLock) != nullptr) {
            if (std::string(resolvedLock).rfind(rootPrefix, 0) != 0) {
                std::fprintf(stderr, "warning: session lock for %s escapes the state root; rejecting\n",
                             sessionId.c_str());
                return true;
            }
        } else if (errno == ENOENT) {
            const std::string name = sessionId + ".lock";
            if (name.find('/') != std::string::npos || name == "." || name == "..") {
                std::fprintf(stderr, "warning: session lock name for %s escapes the state root; rejecting\n",
                             sessionId.c_str());
                return true;
            }
        } else {
            std::fprintf(stderr, "warning: cannot resolve session lock for %s (%s); rejecting\n",
                         sessionId.c_str(), std::strerror(errno));
            return true;
        }
        const int fd = ::open(lockPath.c_str(), O_CREAT | O_RDWR | O_NOFOLLOW, 0600);
        if (fd < 0) {
            std::fprintf(stderr, "warning: could not create session lock %s: %s\n",
                         lockPath.c_str(), std::strerror(errno));
            return false;
        }
        if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
            if (errno == EWOULDBLOCK || errno == EAGAIN) {
                ::close(fd);
                return true;  // a live player already owns this session
            }
            std::fprintf(stderr, "warning: flock failed on %s: %s\n", lockPath.c_str(),
                         std::strerror(errno));
            ::close(fd);
            return false;
        }
        g_sessionLockFd = fd;  // held until process exit (deliberate leak)
        return false;
    };
#endif

    return roots;
}

// Serializes and atomically writes one result file. A missing/empty
// resultPath (unparseable request) means there is nowhere to report.
void writeResult(const romm::player::PlayerRequest& request, romm::player::ExitKind exitKind,
                 bool checkpointWritten, int64_t frames, int64_t underrunFrames,
                 int64_t overrunFrames, const std::string* errorMessage,
                 const romm::player::VideoSettings* appliedVideo = nullptr) {
    if (request.resultPath.empty()) return;
    romm::player::PlayerResult result;
    result.protocolVersion = romm::player::kProtocolVersion;
    result.sessionId = request.sessionId;
    result.exitKind = exitKind;
    result.checkpointWritten = checkpointWritten;
    result.candidateSavePath = request.candidateSavePath;
    if (checkpointWritten) {
        const auto metadata = romm::player::readSaveMetadata(request.candidateSavePath);
        if (metadata) {
            result.saveHash = metadata->sha256;
            result.saveSize = metadata->size;
        } else {
            std::fprintf(stderr, "error: failed to read checkpoint metadata from %s\n",
                         request.candidateSavePath.c_str());
        }
    }
    result.frames = frames;
    result.audioUnderrunFrames = underrunFrames;
    result.audioOverrunFrames = overrunFrames;
    if (errorMessage != nullptr) result.errorMessage = *errorMessage;
    result.video = appliedVideo != nullptr ? *appliedVideo : request.video;
    const std::string json = romm::player::serializeResult(result);
    if (!romm::atomicWriteFile(request.resultPath, json.data(), json.size())) {
        std::fprintf(stderr, "error: failed to write result file %s\n", request.resultPath.c_str());
    }
}

// Pauses the session, waits (bounded) for the core to quiesce, and writes an
// SRAM checkpoint to candidateSavePath. Shared by the pause menu's
// checkpoint-on-pause safety net and the shutdown path. Returns whether a
// checkpoint was written (false when no save path was requested).
bool takeCheckpoint(romm::EmulationSession& session,
                    const romm::player::PlayerRequest& request) {
    if (request.savePath.empty()) return false;

    // The emulation thread may still be inside retro_run() when we get here
    // (pause-open / user-quit / SIGTERM exit paths); reading
    // RETRO_MEMORY_SAVE_RAM from this thread would race it and could capture
    // a torn save. Pause first — runLoop() skips retro_run() entirely while
    // paused, so the core stops advancing — then quiesce: poll the frame
    // counter at ~30ms intervals (bounded to ~500ms total) until it stops
    // changing, which proves the core is quiescent. On a core-requested
    // shutdown the thread has already returned, so this simply observes one
    // stable interval and costs ~30ms.
    session.setPaused(true);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    uint64_t lastFrameCount = session.diagnostics().frameCount.load();
    for (;;) {
        if (std::chrono::steady_clock::now() >= deadline) break;
        SDL_Delay(30);
        const uint64_t frameCount = session.diagnostics().frameCount.load();
        if (frameCount == lastFrameCount) break;  // stable across ~30ms
        lastFrameCount = frameCount;
    }
    return session.checkpointSaveRam(request.candidateSavePath);
}

}  // namespace

int main(int argc, char* argv[]) {
    // 1. Parse arguments: exactly `--request <file>`.
    if (argc != 3 || std::strcmp(argv[1], "--request") != 0) {
        std::fprintf(stderr, "usage: %s --request <file>\n", argc > 0 ? argv[0] : "rommulus_player");
        return 2;
    }
#ifdef ROMM_STEAM_DECK_PLAYER
    std::fprintf(stderr, "info: isolated Steam Deck legacy player selected\n");
#endif
    const std::string requestPath = argv[2];

    // 2. Read the request file.
    std::vector<uint8_t> requestBytes;
    if (!romm::readWholeFile(requestPath, requestBytes)) {
        std::fprintf(stderr, "error: failed to read request file: %s\n", requestPath.c_str());
        return 1;
    }
    const std::string requestText(requestBytes.begin(), requestBytes.end());

    // Parse up front so that even when validation fails below we still know
    // the resultPath/sessionId and can report launch_failed.
    std::string parseError;
    const std::optional<romm::player::PlayerRequest> parsed =
            romm::player::parseRequest(requestText, &parseError);

#if !defined(ROMM_STEAM_DECK_PLAYER) && !defined(_WIN32) && !defined(__APPLE__)
    if (parsed.has_value() &&
        isHardwareRenderingCore(parsed->coreId) &&
        romm::player::shouldUseSteamDeckPlayer()) {
        std::error_code pathError;
        const std::filesystem::path executable =
            std::filesystem::read_symlink("/proc/self/exe", pathError);
        const std::filesystem::path deckPlayer =
            executable.parent_path() / "rommulus-player-deck";
        if (!pathError && std::filesystem::exists(deckPlayer)) {
            ::execv(deckPlayer.c_str(), argv);
            std::fprintf(
                stderr, "error: failed to start Steam Deck player: %s\n",
                std::strerror(errno));
            return 1;
        }
        std::fprintf(stderr, "error: Steam Deck player binary is missing\n");
        return 1;
    }
#endif

    // 3. Trusted roots from the environment contract.
    romm::player::PlayerConfig config;
    config.roots = trustedRootsFromEnv();

    // 4. Full section 12.4 validation of the request file.
    const romm::player::ValidationOutcome outcome =
            romm::player::validateRequestFile(requestPath, config);
    if (!outcome.ok) {
        std::fprintf(stderr, "error: request validation failed: %s\n", outcome.error.c_str());
        if (parsed.has_value()) {
            writeResult(*parsed, romm::player::ExitKind::LaunchFailed, false, 0, 0, 0, &outcome.error);
        }
        return 1;
    }
    if (!parsed.has_value()) {
        // validateRequestFile() re-parses internally, so this is unreachable
        // in practice — guard anyway.
        std::fprintf(stderr, "error: request did not parse: %s\n", parseError.c_str());
        return 1;
    }
    const romm::player::PlayerRequest request = *parsed;

    // 5. Install the platform sinks (before any engine code runs). Keep a
    // raw pointer to the video sink for the main loop's present() calls.
    auto videoSinkOwned = std::make_unique<romm::player::SdlVideoSink>();
    romm::player::SdlVideoSink* videoSink = videoSinkOwned.get();
    romm::log::setSink(std::make_unique<romm::player::SdlLogSink>());
    romm::dynamiclib::setFactory([] { return std::make_unique<romm::player::SdlDynamicLibrary>(); });
    romm::audio::setSink(std::make_unique<romm::player::SdlAudioSink>());
    romm::video::setSink(std::move(videoSinkOwned));

    // 6. Initialize SDL.
#ifdef _WIN32
    SetCurrentProcessExplicitAppUserModelID(L"com.devduford.rommulus");
#endif
    SDL_SetAppMetadata("rommulus_player", "0.1", "com.romm.player");
    // Steam and Quick Access own their system buttons and overlays. Never
    // keep consuming gameplay input after the player loses focus to them.
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        const std::string error = std::string("SDL_Init failed: ") + SDL_GetError();
        std::fprintf(stderr, "error: %s\n", error.c_str());
        writeResult(request, romm::player::ExitKind::LaunchFailed, false, 0, 0, 0, &error);
        return 1;
    }

    // SIGTERM/SIGINT → set the flag; the main loop exits cleanly and still
    // writes a result.
#ifdef _WIN32
    std::signal(SIGTERM, signalHandler);
    std::signal(SIGINT, signalHandler);
    SetConsoleCtrlHandler(consoleCtrlHandler, TRUE);
#else
    struct sigaction sa {};
    sa.sa_handler = signalHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    ::sigaction(SIGTERM, &sa, nullptr);
    ::sigaction(SIGINT, &sa, nullptr);
#endif

    // 7. Create the window and apply the requested video settings.
    const bool useHardwareRendering = isHardwareRenderingCore(request.coreId);
#ifdef ROMM_STEAM_DECK_PLAYER
    const bool useSteamDeckHardwarePath = useHardwareRendering;
#else
    const bool useSteamDeckHardwarePath =
        useHardwareRendering && romm::player::shouldUseSteamDeckPlayer();
#endif
    SDL_WindowFlags windowFlags = SDL_WINDOW_RESIZABLE;
    if (useHardwareRendering) {
#ifdef __APPLE__
        // macOS supports desktop OpenGL up to 4.1 Core Profile (no OpenGL ES,
        // no OpenGL 4.5). Request 4.1 Core + forward-compatible for all
        // hardware-rendering cores (N64 GLideN64, Dolphin, lrps2).
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
#else
        // N64 (GLideN64) uses desktop OpenGL 3.3 Core. Dolphin and lrps2 use
        // desktop OpenGL 4.5 Core (with automatic fallback to 4.1 / 3.3 Core in
        // SdlHardwareContext if a driver does not support 4.5): Dolphin needs
        // buffer-storage and modern GL features, and lrps2 emits GLSL 4.30
        // SSBO vertex shaders (`readonly buffer`) whenever the driver advertises
        // GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS > 0 — on strict GLSL compilers
        // (e.g. AMD Windows OpenGL) a 3.3 context forces `#version 330 core`
        // and causes every vertex/pixel shader to fail compilation.
        const bool useDesktopGl45 =
            request.coreId == "dolphin" || request.coreId == "lrps2";
        const bool useDesktopGlProfile =
            useDesktopGl45 || request.coreId == "mupen64plus_next";
        SDL_GL_SetAttribute(
            SDL_GL_CONTEXT_PROFILE_MASK,
            useDesktopGlProfile ? SDL_GL_CONTEXT_PROFILE_CORE
                                : SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(
            SDL_GL_CONTEXT_MAJOR_VERSION, useDesktopGl45 ? 4 : 3);
        SDL_GL_SetAttribute(
            SDL_GL_CONTEXT_MINOR_VERSION,
            useDesktopGl45 ? 5 : (useDesktopGlProfile ? 3 : 0));
#endif
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 16);
        SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
        windowFlags |= SDL_WINDOW_OPENGL;
    }
    if (request.video.fullscreen) windowFlags |= SDL_WINDOW_FULLSCREEN;
    SDL_Window* window = SDL_CreateWindow("RomMulus", 1280, 720, windowFlags);
    if (window == nullptr) {
        const std::string error = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
        std::fprintf(stderr, "error: %s\n", error.c_str());
        writeResult(request, romm::player::ExitKind::LaunchFailed, false, 0, 0, 0, &error);
        SDL_Quit();
        return 1;
    }
#ifdef _WIN32
    if (HWND hwnd = static_cast<HWND>(SDL_GetPointerProperty(
            SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr))) {
        HINSTANCE inst = GetModuleHandleW(nullptr);
        HICON bigIcon = static_cast<HICON>(LoadImageW(
            inst, MAKEINTRESOURCEW(1), IMAGE_ICON,
            GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
        HICON smallIcon = static_cast<HICON>(LoadImageW(
            inst, MAKEINTRESOURCEW(1), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
        if (bigIcon) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(bigIcon));
        if (smallIcon) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
    }
#endif
    SDL_RaiseWindow(window);
    videoSink->setIntegerScaling(request.video.integerScaling);
    videoSink->setScanlines(request.video.scanlines);
    videoSink->setSharpFilter(request.video.sharpFilter);
    videoSink->setFullscreen(request.video.fullscreen);
    std::string hardwareRenderSize;
#ifndef ROMM_STEAM_DECK_PLAYER
    // Concrete pointer to the hardware render context this player owns (see
    // sdl_hardware_context.h): the pause overlay is rasterized off-window
    // and handed to it directly (main loop, below) — a clean typed seam
    // that avoids widening the platform-neutral romm::gl::HardwareContext
    // interface for a Linux-desktop-only feature. Stays null for
    // software-rendering cores AND for useSteamDeckHardwarePath (see
    // assignment below): the new raster+composite overlay path is strictly
    // scoped to useHardwareRendering && !useSteamDeckHardwarePath, so every
    // `hardwareContext != nullptr` check below is sufficient on its own to
    // keep the Steam Deck's existing attach/detach renderer flow untouched.
    romm::player::SdlHardwareContext* hardwareContext = nullptr;
#endif
    if (useHardwareRendering) {
        const bool useOffscreenPresentation = !useSteamDeckHardwarePath;
        if (useOffscreenPresentation && request.coreId == "mupen64plus_next") {
            int outputWidth = 0;
            int outputHeight = 0;
            SDL_GetWindowSizeInPixels(window, &outputWidth, &outputHeight);
            const auto renderSize =
                romm::player::n64RenderSizeForOutput(outputWidth, outputHeight);
            hardwareRenderSize =
                std::to_string(renderSize.first) + "x" + std::to_string(renderSize.second);
        }
        // No SDL_Renderer is ever created for this window: SdlVideoSink stays
        // detached for hardware-rendering cores (its window/pause-overlay
        // behavior is exclusively for software cores). The hardware core's
        // sole GL context/swap owner is SdlHardwareContext below; the pause
        // overlay is composited into it instead (see HardwareOverlayRaster
        // in the main loop).
        auto ownedHardwareContext = std::make_unique<romm::player::SdlHardwareContext>(
            window, useOffscreenPresentation);
#ifndef ROMM_STEAM_DECK_PLAYER
        // Strictly scoped to normal Linux offscreen presentation: on the
        // Steam Deck fallback (useSteamDeckHardwarePath true — normally
        // unreachable in this binary, see openPause() below) hardwareContext
        // stays null, so the raster+composite overlay path is never taken
        // and the existing release-context / attach-detach-renderer flow is
        // used unmodified.
        if (!useSteamDeckHardwarePath) hardwareContext = ownedHardwareContext.get();
#endif
        romm::gl::setContext(std::move(ownedHardwareContext));
        romm::gl::context().setScanlines(
            !useSteamDeckHardwarePath && request.video.scanlines);
        romm::gl::context().setIntegerScaling(request.video.integerScaling);
        romm::gl::context().setSharpFilter(request.video.sharpFilter);
        std::fprintf(
            stderr, "info: hardware presentation path: %s\n",
            useSteamDeckHardwarePath
                ? "Steam Deck direct framebuffer"
#ifdef _WIN32
                : "Windows offscreen compositor");
#elif defined(__APPLE__)
                : "macOS offscreen compositor");
#else
                : "Linux offscreen compositor");
#endif
    }

    // Tears down the global hardware context and SDL window BEFORE SDL_Quit()
    // so SdlHardwareContext's destructor never runs after SDL has already shut
    // down (which caused abnormal termination on early launch failures).
    auto cleanupSdl = [&]() {
        if (useHardwareRendering) {
            romm::gl::setContext(nullptr);
        }
        videoSink->detachWindow();
        if (window != nullptr) {
            SDL_DestroyWindow(window);
            window = nullptr;
        }
        SDL_Quit();
    };

    // Give the window manager one chance to deliver an early close/quit
    // before committing to loading the core — a user who already asked to
    // leave is reported as user_cancelled_before_start, not launch_failed.
    bool quitBeforeStart = g_signal_flag.load(std::memory_order_relaxed);
    SDL_Event earlyEvent;
    while (!quitBeforeStart && SDL_PollEvent(&earlyEvent)) {
        if (earlyEvent.type == SDL_EVENT_QUIT ||
            earlyEvent.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
            quitBeforeStart = true;
        }
    }

    // 8. Load and start the core.
    romm::EmulationSession session;
#ifndef ROMM_STEAM_DECK_PLAYER
    // Only the isolated Steam Deck player's direct-framebuffer path releases
    // the render context while paused (its window may be reused by the
    // deck's own presentation between pause/resume). Normal Linux instead
    // keeps the context bound and re-presents the retained hardware
    // framebuffer plus the pause overlay every paused frame (see
    // EmulationSession::runLoop()) — releasing/reacquiring it here caused
    // resume to fail with EGL_BAD_CONTEXT.
    session.setReleaseHardwareContextWhenPaused(useSteamDeckHardwarePath);
#endif
    // GLideN64 runs the N64 RDP on the GPU; HLE avoids the much heavier cxd4
    // RSP path. Other cores ignore these Mupen64Plus-specific options.
    session.setCoreOptionOverride("mupen64plus-rdp-plugin", "gliden64");
    session.setCoreOptionOverride("mupen64plus-rsp-plugin", "hle");
#ifdef __APPLE__
    // GLideN64's ThreadedOpenGl worker thread has no current NSOpenGLContext on
    // macOS, causing GL_INVALID_OPERATION / black frames and null glMapBufferRange
    // crashes. Keep GLideN64 synchronous on the emulation thread where the
    // OpenGL 4.1 Core context is current.
    session.setCoreOptionOverride("mupen64plus-ThreadedRenderer", "False");
#endif
    if (!hardwareRenderSize.empty()) {
        session.setCoreOptionOverride("mupen64plus-43screensize", hardwareRenderSize);
    }
    if (request.rendererOverride.has_value() &&
        *request.rendererOverride == romm::player::RendererOverride::SoftwareHw) {
        if (request.coreId != "lrps2") {
            const std::string error =
                "software_hw renderer override is only supported by lrps2";
            std::fprintf(stderr, "error: %s\n", error.c_str());
            writeResult(request, romm::player::ExitKind::LaunchFailed, false, 0, 0, 0, &error);
            cleanupSdl();
            return 1;
        }
        session.setCoreOptionOverride("pcsx2_renderer", "Software (HW)");
        std::fprintf(stderr, "info: compatibility renderer override: Software (HW)\n");
    }
    if (!session.acquireProcessSlot()) {
        const std::string error = "another emulation session is already active in this process";
        std::fprintf(stderr, "error: %s\n", error.c_str());
        writeResult(request, romm::player::ExitKind::LaunchFailed, false, 0, 0, 0, &error);
        cleanupSdl();
        return 1;
    }
    // The save directory is the directory containing the requested save
    // path (the core's SRAM file lives next to its .srm), falling back to
    // the system directory when no save path was requested.
    const std::string saveDir =
            request.savePath.empty() ? request.systemDir : parentDirectory(request.savePath);
    std::string systemDir = request.systemDir;
    std::fprintf(
        stderr,
        "info: launch core=%s revision=%s content=%s system=%s\n",
        request.coreId.c_str(),
        request.coreBuildRevision.c_str(),
        request.contentPath.c_str(),
        request.systemDir.c_str());
    if (request.coreId == "dolphin") {
        const auto dolphinSystem = dolphinSystemDirectory();
        if (!dolphinSystem.has_value()) {
            const std::string error = "Dolphin system data is missing";
            std::fprintf(stderr, "error: %s\n", error.c_str());
            writeResult(request, romm::player::ExitKind::LaunchFailed, false, 0, 0, 0, &error);
            session.releaseProcessSlot();
            cleanupSdl();
            return 1;
        }
        systemDir = *dolphinSystem;
        std::fprintf(stderr, "info: Dolphin system data=%s\n", systemDir.c_str());
    }
    if (request.coreId == "lrps2") {
        // lrps2 resolves every data path relative to <system>/pcsx2 inside
        // retro_load_game(): BIOS from pcsx2/bios (first valid file wins),
        // resources from pcsx2/resources, memory cards under pcsx2/memcards.
        // The desktop BIOS layer stages the PS2 BIOS as bios_PS2.bin directly
        // in systemDir, so mirror it into the layout the core scans —
        // overwritten on every launch so a re-staged BIOS wins. Unlike
        // dolphin, systemDir itself is NOT replaced: the core must see the
        // staged BIOS through the same tree.
        const std::filesystem::path lrps2Root = std::filesystem::path(systemDir) / "pcsx2";
        std::error_code fsError;
        std::filesystem::create_directories(lrps2Root / "bios", fsError);
        if (!fsError) {
            std::filesystem::create_directories(lrps2Root / "resources", fsError);
        }
        if (fsError) {
            const std::string error = "failed to create lrps2 system directories: " +
                                      fsError.message();
            std::fprintf(stderr, "error: %s\n", error.c_str());
            writeResult(request, romm::player::ExitKind::LaunchFailed, false, 0, 0, 0, &error);
            session.releaseProcessSlot();
            cleanupSdl();
            return 1;
        }
        const std::filesystem::path stagedBios = std::filesystem::path(systemDir) / "bios_PS2.bin";
        if (std::filesystem::is_regular_file(stagedBios, fsError)) {
            if (!std::filesystem::copy_file(
                        stagedBios, lrps2Root / "bios" / "bios_PS2.bin",
                        std::filesystem::copy_options::overwrite_existing, fsError) ||
                fsError) {
                const std::string error = "failed to stage PS2 BIOS into " +
                                          (lrps2Root / "bios").string() + ": " +
                                          fsError.message();
                std::fprintf(stderr, "error: %s\n", error.c_str());
                writeResult(request, romm::player::ExitKind::LaunchFailed, false, 0, 0, 0, &error);
                session.releaseProcessSlot();
                cleanupSdl();
                return 1;
            }
            std::fprintf(
                stderr,
                "info: staged PS2 BIOS path=%s\n",
                stagedBios.string().c_str());
        } else {
            std::fprintf(stderr,
                         "info: no staged PS2 BIOS at %s; the core will fail to boot without one\n",
                         stagedBios.string().c_str());
        }
        const auto gameIndex = lrps2GameIndexPath();
        if (gameIndex.has_value()) {
            std::error_code copyError;
            if (!std::filesystem::copy_file(
                        *gameIndex, lrps2Root / "resources" / "GameIndex.yaml",
                        std::filesystem::copy_options::overwrite_existing, copyError) ||
                copyError) {
                std::fprintf(stderr,
                             "info: failed to stage lrps2 GameIndex.yaml (%s); the core will use its built-in database\n",
                             copyError.message().c_str());
            } else {
                std::fprintf(
                    stderr,
                    "info: staged lrps2 GameIndex.yaml from %s\n",
                    gameIndex->c_str());
            }
        } else {
            std::fprintf(stderr,
                         "info: packaged lrps2 GameIndex.yaml not found; the core will use its built-in database\n");
        }
    }
    if (!session.start(request.corePath, systemDir, saveDir, request.contentPath)) {
        const std::string error = session.lastError().empty()
                                    ? "session start failed"
                                    : session.lastError();
        std::fprintf(stderr, "error: %s\n", error.c_str());
        writeResult(request, quitBeforeStart ? romm::player::ExitKind::UserCancelledBeforeStart
                                             : romm::player::ExitKind::LaunchFailed,
                    false, 0, 0, 0, &error);
        session.stop();               // cleans up a partially-loaded core
        session.releaseProcessSlot(); // stop() already released; idempotent
        cleanupSdl();
        std::fflush(stderr);
        // Result is already durably committed; exit directly so broken
        // third-party core static destructors (e.g. Dolphin's DllMain after a
        // failed retro_load_game) cannot abort with std::terminate().
        ::_exit(quitBeforeStart ? 0 : 1);
    }

    if (quitBeforeStart) {
        // The user closed the window while we were starting up: report a
        // clean cancellation rather than running a session nobody wants.
        writeResult(request, romm::player::ExitKind::UserCancelledBeforeStart, false, 0, 0, 0, nullptr);
        session.stop();
        session.releaseProcessSlot();
        cleanupSdl();
        return 0;
    }

    // 9. Restore-on-launch: now that the core is loaded and running, load
    // the existing save back into the core's RETRO_MEMORY_SAVE_RAM (mirrors
    // the Android host, which calls nativeRestoreSaveRam right after
    // loadCore). Without this, a checkpoint written on the previous quit
    // would never be applied and real saves would not survive a relaunch.
    //   - Missing or empty file: first launch — skip the restore, start fresh.
    //   - Present file whose size does not exactly match the core's
    //     post-retro_load_game() SRAM size (or a core-rejected image): the
    //     engine's restoreSaveRam() rejects it fail-closed and leaves the
    //     core's SRAM untouched rather than applying a partial/truncated
    //     image; we log a clear error and continue with a fresh save —
    //     never crash, never abort the launch.
    if (!request.savePath.empty()) {
        std::error_code saveStatError;
#ifdef _WIN32
        const std::filesystem::path saveFsPath(utf8ToWide(request.savePath));
#else
        const std::filesystem::path saveFsPath(request.savePath);
#endif
        const bool saveExists = std::filesystem::is_regular_file(saveFsPath, saveStatError) && !saveStatError;
        const std::uintmax_t saveSize = saveExists ? std::filesystem::file_size(saveFsPath, saveStatError) : 0;
        if (saveExists && !saveStatError && saveSize > 0) {
            if (!session.restoreSaveRam(request.savePath)) {
                std::fprintf(stderr,
                             "error: SRAM restore-on-launch failed for %s (file is %llu bytes; "
                             "the core's SRAM region is %zu bytes, or the core rejected the "
                             "image); continuing with a fresh save\n",
                             request.savePath.c_str(), static_cast<unsigned long long>(saveSize),
                             session.memorySize(RETRO_MEMORY_SAVE_RAM));
            }
        } else {
            std::fprintf(stderr, "info: no existing save at %s; starting with fresh SRAM\n",
                         request.savePath.c_str());
        }
        session.configureAutosave(request.savePath, std::chrono::seconds(30));
    }

    // 10. Attach the video surface. Software cores do not wait for this in
    // runLoop() (only HW-render cores spin on it), so attach promptly —
    // frames submitted before the attach is visible are simply staged/dropped
    // by the sink, but attaching immediately minimizes the blank window.
    session.attachVideoWindow(reinterpret_cast<romm::video::NativeWindowHandle>(window));

    // 11. Main loop.
    bool running = true;
    bool windowHasFocus = true;
    bool pausedForFocusLoss = false;
    auto nextHealthLog = std::chrono::steady_clock::now() + std::chrono::minutes(1);
    romm::player::SdlInput input(request.controllerSlots);
    input.configureForCore(request.coreId);
    // v2: apply the stored controller bindings from the launch request so
    // they are active from the FIRST FRAME (the desktop supervisor ingests
    // the previous session's sidecar and serializes it into this field).
    // A controller-independent entry seeds every port. Device-specific
    // entries are applied to their matching connected port.
    if (request.controllerBindings.has_value() &&
        !request.controllerBindings->devices.empty()) {
        const auto global = std::find_if(
            request.controllerBindings->devices.begin(),
            request.controllerBindings->devices.end(),
            [](const romm::player::ControllerBindingDevice& device) {
                return !device.port.has_value();
            });
        if (global != request.controllerBindings->devices.end()) {
            input.setBindings(global->table, global->secondaryTable);
        }
        for (const auto& device : request.controllerBindings->devices) {
            if (device.port.has_value()) {
                input.setBindingsForPort(
                    *device.port, device.table, device.secondaryTable);
            }
        }
    }
    if (request.controllerBindings.has_value() &&
        request.controllerBindings->pauseMenuBindings.has_value()) {
        const auto& pauseBindings =
            *request.controllerBindings->pauseMenuBindings;
        input.setPauseMenuBindings(pauseBindings[0], pauseBindings[1]);
    }
    if (request.keyboardBindings.has_value()) {
        input.setKeyboardBindings(request.keyboardBindings->table);
    }
    romm::player::PauseMenu pauseMenu;
    bool controllerBindingsDirty = false;
    const auto persistControllerBindings = [&]() {
        if (request.resultPath.empty()) return;
        std::vector<romm::player::DeviceBindings> devices;
        const int portCount = controllerPortCountForCore(request.coreId);
        for (int port = 0; port < portCount; ++port) {
            romm::player::DeviceBindings device;
            device.port = port;
            if (input.hasGamepad(port)) {
                device.guid = input.joystickGuidString(port);
            }
            device.identity = romm::player::normalizedDeviceIdentity(device.guid);
            device.table = input.bindings(port);
            device.secondaryTable = input.secondaryBindings(port);
            devices.push_back(std::move(device));
        }
        if (!romm::player::writeBindingSidecar(
                parentDirectory(request.resultPath) + "/controller-bindings.json", devices)) {
            std::fprintf(stderr, "warning: failed to write controller-bindings.json\n");
        }
    };
    bool keyboardBindingsDirty = false;
    const auto persistKeyboardBindings = [&]() {
        if (request.resultPath.empty()) return;
        if (!romm::player::writeKeyboardBindingSidecar(
                parentDirectory(request.resultPath) + "/keyboard-bindings.json",
                input.keyboardBindings())) {
            keyboardBindingsDirty = true;
            std::fprintf(stderr, "warning: failed to write keyboard-bindings.json\n");
        } else {
            keyboardBindingsDirty = false;
        }
    };
    pauseMenu.setControllerPortCount(controllerPortCountForCore(request.coreId));
    pauseMenu.setBindingSlotCount(
        request.coreId == "mupen64plus_next" ? 14 :
        request.coreId == "pcsx_rearmed" || request.coreId == "dolphin" ||
        request.coreId == "lrps2" ? 16 : 12
    );
    pauseMenu.setKeyboardRowCount(
        romm::player::coreKeyboardRowCount(request.coreId));
    romm::player::PauseOverlay pauseOverlay;
    // Seed the Video Options submenu with the launch request's settings so
    // its ON/OFF display matches what was applied to the sink/window at startup.
    pauseMenu.setVideoToggles(request.video.scanlines, request.video.integerScaling,
                              request.video.sharpFilter, request.video.fullscreen);

#ifndef ROMM_STEAM_DECK_PLAYER
    // Off-window rasterization of the pause overlay for hardware-rendering
    // cores (see HardwareOverlayRaster above). hardwareOverlayDirty mirrors
    // videoSink's own presentation-dirty gate so a repaint only re-rasterizes
    // (and re-uploads to the GPU) when the menu state, capture countdown, or
    // window actually changed — see requestRepaint() below.
    HardwareOverlayRaster hardwareOverlayRaster;
    romm::player::PresentationDirtyState hardwareOverlayDirty;
#endif
    // Marks both presentation paths dirty: videoSink's own repaint gate
    // (software cores, plus the coordinate space it retains even when
    // undrawn) and the hardware-core overlay raster above.
    const auto requestRepaint = [&]() {
        videoSink->requestRepaint();
#ifndef ROMM_STEAM_DECK_PLAYER
        hardwareOverlayDirty.request();
#endif
    };

    // Binding editor (Physical Controller Settings): the capture coordinator
    // owns gamepad input while the menu is in kBindingCapture; the devices
    // eligible for the current capture are the ports that had pads when it
    // began (a mid-capture unplug cancels via onDeviceRemoved).
    romm::player::BindingCaptureCoordinator captureCoordinator;
    std::vector<int> captureDevices;
    auto lastFrameTime = std::chrono::steady_clock::now();
    int lastCaptureSecondsLeft = -1;

    // Executes one pause-menu effect on the session (main thread).
    auto handlePauseEffect = [&](romm::player::PauseMenuEffect effect) {
        requestRepaint();
        switch (effect) {
            case romm::player::PauseMenuEffect::kResume:
                // The menu closed via Resume (or cancel): unfreeze the core.
#ifndef ROMM_STEAM_DECK_PLAYER
                if (useSteamDeckHardwarePath) videoSink->detachWindow();
                // Normal Linux offscreen path only (hardwareContext is null
                // for useSteamDeckHardwarePath, see its declaration above):
                // disable GL compositing immediately so gameplay presentation
                // returns on the very next swapBuffers() rather than racing
                // the main loop's next iteration.
                if (hardwareContext != nullptr) hardwareContext->clearOverlay();
#endif
                session.setPaused(false);
                break;
            case romm::player::PauseMenuEffect::kQuit:
                // Quit was confirmed: leave through the normal shutdown path,
                // which checkpoints and reports exitKind=completed.
#ifndef ROMM_STEAM_DECK_PLAYER
                if (useSteamDeckHardwarePath) videoSink->detachWindow();
                if (hardwareContext != nullptr) hardwareContext->clearOverlay();
#endif
                running = false;
                break;
            // Video Options toggles: apply the menu's NEW state to the sink
            // immediately (runtime toggle — no relaunch needed).
            case romm::player::PauseMenuEffect::kToggleScanlines:
                videoSink->setScanlines(pauseMenu.scanlinesEnabled());
                if (useHardwareRendering) {
                    romm::gl::context().setScanlines(
                        !useSteamDeckHardwarePath && pauseMenu.scanlinesEnabled());
                }
                break;
            case romm::player::PauseMenuEffect::kToggleIntegerScaling:
                videoSink->setIntegerScaling(pauseMenu.integerScalingEnabled());
                if (useHardwareRendering) {
                    romm::gl::context().setIntegerScaling(
                        pauseMenu.integerScalingEnabled());
                }
                break;
            case romm::player::PauseMenuEffect::kToggleSharpFilter:
                videoSink->setSharpFilter(pauseMenu.sharpFilterEnabled());
                if (useHardwareRendering) {
                    romm::gl::context().setSharpFilter(
                        pauseMenu.sharpFilterEnabled());
                }
                break;
            case romm::player::PauseMenuEffect::kToggleFullscreen:
                // Apply directly to the SDL_Window so both software and
                // hardware-rendered cores toggle between fullscreen and
                // resizable windowed mode immediately.
                SDL_SetWindowFullscreen(window, pauseMenu.fullscreenEnabled());
                videoSink->setFullscreen(pauseMenu.fullscreenEnabled());
                requestRepaint();
                break;
            case romm::player::PauseMenuEffect::kCycleController:
                input.cycleGamepadForPort(
                    pauseMenu.selection(), pauseMenu.controllerPortDirection());
                break;
            case romm::player::PauseMenuEffect::kBeginCapture: {
                captureDevices.clear();
                const int editingPort = pauseMenu.editingPort();
                if (input.hasGamepad(editingPort)) {
                    captureDevices.push_back(editingPort);
                }
                // Seed edge history from live levels so the opening button
                // cannot become another action when capture finishes.
                input.resetMenuEdges();
                const int target =
                    romm::player::coreBindingSlotAt(request.coreId, pauseMenu.selection());
                captureCoordinator.begin(
                    target,
                    captureDevices.data(), static_cast<int>(captureDevices.size()),
                    request.coreId == "dolphin" &&
                            romm::player::isGameCubeAnalogSlot(target)
                        ? romm::player::CaptureTarget::kAnalog
                        : romm::player::CaptureTarget::kDigital);
                break;
            }
            case romm::player::PauseMenuEffect::kResetDefault:
                input.resetBindings(pauseMenu.editingPort());
                controllerBindingsDirty = true;
                persistControllerBindings();
                break;
            case romm::player::PauseMenuEffect::kClearMappings:
                input.clearBindings(pauseMenu.editingPort());
                controllerBindingsDirty = true;
                persistControllerBindings();
                break;
            case romm::player::PauseMenuEffect::kBeginKeyboardCapture:
                // The event loop owns keyboard capture; controller input is
                // ignored until a key is accepted or Escape cancels.
                input.resetMenuEdges();
                break;
            case romm::player::PauseMenuEffect::kResetKeyboardDefault:
                input.resetKeyboardBindings();
                keyboardBindingsDirty = true;
                persistKeyboardBindings();
                break;
            case romm::player::PauseMenuEffect::kClearKeyboardMappings:
                input.clearKeyboardBindings();
                keyboardBindingsDirty = true;
                persistKeyboardBindings();
                break;
            default:
                break;
        }
    };

    // Opens the pause menu (Android's quick-Back / pause-combo behavior):
    // freeze the core (the nativeSetPaused equivalent — runLoop() skips
    // retro_run(), video holds the last frame, audio drains to silence),
    // clear any held input so nothing leaks into the core on resume, and
    // take a silent local-only checkpoint as a safety net (Android's
    // checkpointForPauseMenu: "checkpoint on pause or quit").
    auto openPause = [&]() {
        if (pauseMenu.isOpen()) return;
        input.reset();
        session.setPaused(true);
        pauseMenu.open();
        requestRepaint();
        takeCheckpoint(session, request);
#ifndef ROMM_STEAM_DECK_PLAYER
        // Only the Steam Deck direct-framebuffer path releases the hardware
        // render context on pause (see setReleaseHardwareContextWhenPaused()
        // above); normal Linux keeps it bound and composites the overlay
        // into it instead (main loop, below), so there is nothing to wait
        // for here. This branch is a defensive fallback for the (normally
        // unreachable — the player re-execs into rommulus-player-deck
        // before this point) case where useSteamDeckHardwarePath is true in
        // this binary.
        if (useSteamDeckHardwarePath) {
            const auto deadline =
                std::chrono::steady_clock::now() + std::chrono::seconds(1);
            while (!session.hardwareContextReleasedForPause() &&
                   std::chrono::steady_clock::now() < deadline) {
                SDL_Delay(1);
            }
            if (session.hardwareContextReleasedForPause()) {
                videoSink->attachWindow(
                    reinterpret_cast<romm::video::NativeWindowHandle>(window));
            } else {
                std::fprintf(
                    stderr,
                    "error: timed out waiting for the hardware render context to pause\n");
            }
        }
#endif
    };

    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            switch (event.type) {
                case SDL_EVENT_QUIT:
                case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                    running = false;  // window close = requested quit (unchanged)
                    break;
                case SDL_EVENT_KEY_DOWN: {
                    // Skip auto-repeat events: holding Escape (or an overlay
                    // arrow/confirm key) must not re-toggle the menu or
                    // navigate repeatedly.
                    if (event.key.repeat) break;
                    if (event.key.key == SDLK_ESCAPE) {
                        // Escape is the keyboard Back button: it opens the
                        // pause menu, and closes/resumes when the menu (or its
                        // confirm dialog) is already open. It no longer quits
                        // directly — quitting happens only via the menu's Quit
                        // item (with confirm) or window close / SIGTERM.
                        if (pauseMenu.isOpen()) {
                            const bool wasCapturing = pauseMenu.isCapturingBinding();
                            romm::player::PauseMenuActions cancel{};
                            cancel.cancel = true;
                            handlePauseEffect(pauseMenu.handle(cancel));
                            // Keyboard quick-Back during capture: cancel the
                            // coordinator too (the gamepad's held-Back clear
                            // is handled via its own edges).
                            if (wasCapturing) captureCoordinator.cancel();
                        } else {
                            openPause();
                        }
                    } else if (pauseMenu.isCapturingKeyboard()) {
                        const std::optional<int> scancode =
                            romm::player::SdlInput::captureKeyboardScancode(event);
                        if (scancode.has_value()) {
                            const int target = romm::player::coreKeyboardTargetAt(
                                request.coreId, pauseMenu.selection());
                            input.setKeyboardBinding(
                                target, pauseMenu.bindingColumn(), scancode);
                            keyboardBindingsDirty = true;
                            persistKeyboardBindings();
                            pauseMenu.exitKeyboardCapture();
                            input.resetMenuEdges();
                            requestRepaint();
                        }
                    } else if (pauseMenu.isOpen()) {
                        // The overlay owns keyboard input: arrows navigate,
                        // Enter/Space confirm. Everything else is consumed so
                        // it cannot leak into the core on resume.
                        romm::player::PauseMenuActions actions{};
                        switch (event.key.scancode) {
                            case SDL_SCANCODE_UP: actions.up = true; break;
                            case SDL_SCANCODE_DOWN: actions.down = true; break;
                            case SDL_SCANCODE_LEFT: actions.left = true; break;
                            case SDL_SCANCODE_RIGHT: actions.right = true; break;
                            case SDL_SCANCODE_RETURN:
                            case SDL_SCANCODE_KP_ENTER:
                            case SDL_SCANCODE_SPACE:
                                actions.confirm = true;
                                break;
                            default:
                                break;  // consumed by the overlay
                        }
                        if (actions.any()) handlePauseEffect(pauseMenu.handle(actions));
                    } else {
                        input.handleEvent(event);
                    }
                    break;
                }
                case SDL_EVENT_WINDOW_FOCUS_LOST:
                    windowHasFocus = false;
                    input.reset();
                    input.updateSession(session);
                    pausedForFocusLoss = !pauseMenu.isOpen();
                    session.setPaused(true);
                    if (!request.savePath.empty() &&
                        session.memorySize(RETRO_MEMORY_SAVE_RAM) > 0 &&
                        !session.checkpointSaveRam(request.savePath)) {
                        std::fprintf(
                            stderr,
                            "error: focus-loss SRAM checkpoint failed for %s\n",
                            request.savePath.c_str());
                    }
                    break;
                case SDL_EVENT_WINDOW_FOCUS_GAINED:
                    windowHasFocus = true;
                    input.reset();
                    if (pausedForFocusLoss && !pauseMenu.isOpen()) {
                        session.setPaused(false);
                    }
                    pausedForFocusLoss = false;
                    break;
                case SDL_EVENT_WINDOW_EXPOSED:
                case SDL_EVENT_WINDOW_RESIZED:
                case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
                    requestRepaint();
                    input.handleEvent(event);
                    break;
                default:
                    input.handleEvent(event);
                    break;
            }
        }
        input.poll();  // refresh per-port snapshots from live device state
        if (pauseMenu.isOpen()) {
            if (pauseMenu.isCapturingBinding()) {
                // Binding capture mode: the coordinator owns gamepad input.
                // Feed it one frame of levels per connected pad, drive its
                // clock with the measured frame delta, and act on terminal
                // states by updating the BindingTable / leaving capture.
                const romm::player::SdlInput::CaptureFrame frame = input.captureFrame();
                for (int i = 0; i < frame.count; ++i) {
                    const romm::player::SdlInput::CapturePortSample& p = frame.ports[i];
                    if (p.backDown) captureCoordinator.onBackDown();
                    if (p.backUp) captureCoordinator.onBackUp();
                    captureCoordinator.sample(p.port, kAllPadButtons, p.buttons,
                                              romm::player::kPadButtonCount, kAllPadAxes,
                                              p.axes, romm::player::kPadAxisCount);
                }
                // A pad that unplugged mid-capture drops out of the frame;
                // tell the coordinator (it cancels when none remain).
                for (int port : captureDevices) {
                    if (!input.hasGamepad(port)) captureCoordinator.onDeviceRemoved(port);
                }
                const auto now = std::chrono::steady_clock::now();
                captureCoordinator.advanceTime(
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - lastFrameTime)
                        .count());
                switch (captureCoordinator.state()) {
                    case romm::player::CaptureState::kResult: {
                        const romm::player::CapturedBinding* result = captureCoordinator.result();
                        if (result != nullptr) {
                            romm::player::BindingSource source =
                                result->kind == romm::player::CapturedBinding::Kind::kButton
                                    ? romm::player::BindingSource::ofButton(result->button)
                                    : result->kind ==
                                              romm::player::CapturedBinding::Kind::kAxis
                                        ? romm::player::BindingSource::ofAxis(result->axis)
                                    : romm::player::BindingSource::axisDirection(
                                          result->axis,
                                          result->kind ==
                                                  romm::player::CapturedBinding::Kind::kAxisDirection
                                              ? result->polarity
                                              : 1);
                            input.setBinding(
                                pauseMenu.editingPort(),
                                romm::player::coreBindingSlotAt(
                                    request.coreId, pauseMenu.selection()),
                                source, pauseMenu.bindingColumn()
                            );
                            controllerBindingsDirty = true;
                            persistControllerBindings();
                        }
                        pauseMenu.exitCapture();
                        requestRepaint();
                        break;
                    }
                    case romm::player::CaptureState::kCleared:
                        // Held Back: clear the selected slot's binding.
                        input.setBinding(
                            pauseMenu.editingPort(),
                            romm::player::coreBindingSlotAt(
                                request.coreId, pauseMenu.selection()),
                            romm::player::BindingSource::unbound(),
                            pauseMenu.bindingColumn()
                        );
                        controllerBindingsDirty = true;
                        persistControllerBindings();
                        pauseMenu.exitCapture();
                        requestRepaint();
                        break;
                    case romm::player::CaptureState::kCancelled:
                    case romm::player::CaptureState::kTimedOut:
                    case romm::player::CaptureState::kNoDeviceAssigned:
                        // Quick Back / 15 s timeout / no controller: back to
                        // the slot list, nothing saved.
                        pauseMenu.exitCapture();
                        requestRepaint();
                        break;
                    default:
                        break;  // still capturing (or idle)
                }
                if (!pauseMenu.isCapturingBinding()) {
                    // Seed from live levels: the newly mapped button may
                    // still be held and must not navigate out of the editor.
                    input.resetMenuEdges();
                }
            } else if (!pauseMenu.isCapturingKeyboard()) {
                // The overlay owns controller input too (the core is paused,
                // so nothing reaches the session while it is open).
                const auto actions = input.pollMenuActions();
                if (actions.any()) handlePauseEffect(pauseMenu.handle(actions));
            }
        } else if (windowHasFocus) {
            if (input.pollPauseTrigger()) openPause();
            input.updateSession(session);
        }
        const int captureSecondsLeft = pauseMenu.isCapturingBinding()
            ? static_cast<int>(captureCoordinator.remainingTimeoutMs() / 1000)
            : -1;
        if (captureSecondsLeft != lastCaptureSecondsLeft) {
            lastCaptureSecondsLeft = captureSecondsLeft;
            requestRepaint();
        }
        // Draws the current menu/capture state in output-pixel coordinates.
        // Shared by every presentation path below so software cores, the
        // Steam Deck fallback, and the hardware-core raster overlay all stay
        // in sync with the same PauseOverlay/PauseMenu/binding state.
        const auto drawOverlay = [&](SDL_Renderer* renderer) {
            std::array<std::string, romm::player::SdlInput::kPorts> controllerNames{};
            for (int port = 0; port < romm::player::SdlInput::kPorts; ++port) {
                controllerNames[port] = input.gamepadDisplayName(port);
            }
            pauseOverlay.draw(
                renderer, pauseMenu, input.bindings(pauseMenu.editingPort()),
                input.secondaryBindings(pauseMenu.editingPort()),
                input.keyboardBindings(), controllerNames, captureSecondsLeft,
                request.coreId.c_str(), request.theme);
        };
        if (!useHardwareRendering) {
            // Software cores: unchanged — SdlVideoSink owns the window's
            // SDL_Renderer and presents the core frame plus (while paused)
            // the overlay every loop iteration.
            videoSink->present(drawOverlay);
#ifndef ROMM_STEAM_DECK_PLAYER
        } else if (useSteamDeckHardwarePath) {
            // Defensive fallback only (see openPause()/handlePauseEffect):
            // unreachable in this binary in practice, since a real Steam
            // Deck re-execs into rommulus-player-deck before this point. If
            // ever reached, the render context was released for pause, so
            // the reattached window renderer presents the overlay exactly
            // as it did before this fix.
            if (pauseMenu.isOpen()) videoSink->present(drawOverlay);
        } else if (pauseMenu.isOpen() && hardwareContext != nullptr &&
                   hardwareOverlayDirty.consume()) {
            // Normal Linux hardware rendering: no SDL_Renderer ever targets
            // this window. Rasterize the overlay off-window and hand the
            // RGBA frame to SdlHardwareContext, whose swapBuffers() (driven
            // by the emulation thread while paused, see runLoop()) composites
            // it over the retained game framebuffer.
            int outputWidth = 0;
            int outputHeight = 0;
            SDL_GetWindowSizeInPixels(window, &outputWidth, &outputHeight);
            hardwareOverlayRaster.repaint(*hardwareContext, outputWidth, outputHeight, drawOverlay);
#endif
        }
        if (session.diagnostics().coreRequestedShutdown.load()) running = false;
        if (g_signal_flag.load()) running = false;  // SIGTERM/SIGINT
        const auto healthNow = std::chrono::steady_clock::now();
        if (healthNow >= nextHealthLog) {
#ifdef _WIN32
            PROCESS_MEMORY_COUNTERS pmc{};
            long maxRssKib = 0;
            if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
                maxRssKib = static_cast<long>(pmc.PeakWorkingSetSize / 1024);
            }
            std::fprintf(
                stderr,
                "health: frames=%llu max_rss_kib=%ld audio_underrun=%llu "
                "audio_overrun=%llu controllers=%d\n",
                static_cast<unsigned long long>(
                    session.diagnostics().frameCount.load()),
                maxRssKib,
                static_cast<unsigned long long>(
                    romm::audio::sink().underrunFrames()),
                static_cast<unsigned long long>(
                    romm::audio::sink().overrunFrames()),
                input.connectedGamepadCount());
#else
            struct rusage usage {};
            if (::getrusage(RUSAGE_SELF, &usage) == 0) {
                std::fprintf(
                    stderr,
                    "health: frames=%llu max_rss_kib=%ld audio_underrun=%llu "
                    "audio_overrun=%llu controllers=%d\n",
                    static_cast<unsigned long long>(
                        session.diagnostics().frameCount.load()),
                    usage.ru_maxrss,
                    static_cast<unsigned long long>(
                        romm::audio::sink().underrunFrames()),
                    static_cast<unsigned long long>(
                        romm::audio::sink().overrunFrames()),
                    input.connectedGamepadCount());
            }
#endif
            nextHealthLog = healthNow + std::chrono::minutes(1);
        }
        SDL_Delay(1);
        lastFrameTime = std::chrono::steady_clock::now();
    }

    // 12. Shutdown: capture audio diagnostics before stop() tears the sink
    // down, and write the SRAM checkpoint BEFORE stop() — SRAM access is
    // only valid while the core is loaded (stop() unloads it).
    input.reset();
    const int64_t underrunFrames = static_cast<int64_t>(romm::audio::sink().underrunFrames());
    const int64_t overrunFrames = static_cast<int64_t>(romm::audio::sink().overrunFrames());

    // Pause + quiesce + checkpoint BEFORE stop() — SRAM access is only valid
    // while the core is loaded (stop() unloads it). If the pause menu was
    // open, the session is already paused and this simply re-checkpoints.
    const bool checkpointWritten = takeCheckpoint(session, request);

    // Every edit is checkpointed immediately. Retry at clean shutdown in case
    // an earlier atomic write failed transiently.
    if (controllerBindingsDirty) persistControllerBindings();
    if (keyboardBindingsDirty) persistKeyboardBindings();

    const romm::player::ExitKind exitKind = session.diagnostics().coreRequestedShutdown.load()
                                               ? romm::player::ExitKind::CoreRequestedShutdown
                                               : romm::player::ExitKind::Completed;
    romm::player::VideoSettings finalVideo = request.video;
    finalVideo.fullscreen = pauseMenu.fullscreenEnabled();
    finalVideo.integerScaling = pauseMenu.integerScalingEnabled();
    finalVideo.scanlines = pauseMenu.scanlinesEnabled();
    finalVideo.sharpFilter = pauseMenu.sharpFilterEnabled();
    writeResult(request, exitKind, checkpointWritten,
                static_cast<int64_t>(session.diagnostics().frameCount.load()), underrunFrames,
                overrunFrames, nullptr, &finalVideo);

    // 13. Cleanup. A core is allowed to take time to deinitialize, but it
    // must not keep the desktop shell waiting forever.
#ifdef _WIN32
    auto teardownDone = std::make_shared<std::atomic<bool>>(false);
    std::thread([teardownDone]() {
        for (int i = 0; i < 50; ++i) {
            if (teardownDone->load(std::memory_order_acquire)) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (!teardownDone->load(std::memory_order_acquire)) {
            ::_exit(0);
        }
    }).detach();
    if (useHardwareRendering) videoSink->detachWindow();
    session.stop();
    teardownDone->store(true, std::memory_order_release);
#else
    struct sigaction teardownTimeout {};
    teardownTimeout.sa_handler = teardownTimeoutHandler;
    sigemptyset(&teardownTimeout.sa_mask);
    ::sigaction(SIGALRM, &teardownTimeout, nullptr);
    ::alarm(5);
    if (useHardwareRendering) videoSink->detachWindow();
    session.stop();
    ::alarm(0);
#endif

    session.releaseProcessSlot();  // stop() already released; idempotent no-op
    cleanupSdl();
    return 0;
}
