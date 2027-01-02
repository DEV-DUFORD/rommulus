#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace rommpsp {

enum class RommTheme : int {
    RomMulus = 0,
    RomM = 1,
    Crimson = 2,
    Mono = 3,
    Light = 4,
    Olive = 5
};

const char* themeDisplayName(RommTheme theme);
const char* themeStorageKey(RommTheme theme);
RommTheme themeFromStorage(const std::string& key);

enum class SystemKind {
    NativePsp,          // First-class PSP ISO/CSO/ZSO via CFW SystemControl (Inferno)
    NativePsxPops,      // First-class PS1 EBOOT.PBP via official Sony hardware POPS
    ThirdPartyEmulator, // Retro console via bundled PSP emulator / RetroArch core + argv[1] + save sync
    Unsupported         // Heavy consoles (PS2, GameCube, Wii, 3DS, etc.) — browseable metadata
};

struct PlatformSummary {
    int64_t id = 0;
    std::string slug;
    std::string fsSlug;
    std::string displayName;
    int romCount = 0;
    std::string logoUrl;
    std::string iconUrl;
};

struct BoxArtUrls {
    std::string coverSmall;
    std::string coverLarge;
    std::string box2dFront;
    std::string box2dBack;
    std::string box2dSide;
    std::string box3dUrl;

    std::string bestThumbnailUrl() const {
        if (!coverSmall.empty()) return coverSmall;
        if (!box2dFront.empty()) return box2dFront;
        return coverLarge;
    }

    std::string bestFrontUrl() const {
        if (!coverSmall.empty()) return coverSmall;
        if (!box2dFront.empty()) return box2dFront;
        return coverLarge;
    }

    bool hasBackArt() const { return !box2dBack.empty(); }
    bool hasSideArt() const { return !box2dSide.empty(); }
};

struct LibraryRom {
    int64_t id = 0;
    std::string title;
    std::string fsName;
    std::string fsExtension;
    int64_t fileSizeBytes = 0;
    int64_t platformId = 0;
    std::string platformDisplayName;
    std::string platformSlug;
    std::string coverUrl;
    std::string coverSmallUrl;
    BoxArtUrls boxArt;
    std::string lastPlayedIso;
    bool nowPlaying = false;
};

struct RomPage {
    std::vector<LibraryRom> roms;
    int total = 0;
};

struct CollectionSummary {
    int64_t id = 0;
    std::string name;
    int romCount = 0;
    std::string coverUrl;
    std::vector<int64_t> romIds;
    bool isPublic = false;
    bool isFavorite = false;
    bool isVirtual = false;
    bool isSmart = false;
    int64_t userId = 0;
    std::string ownerUsername;

    bool isWritable() const { return !isVirtual && !isSmart; }
};

struct RomFileInfo {
    int64_t fileId = 0;
    std::string fileName;
    int64_t sizeBytes = 0;
    bool isTopLevel = false;
    std::string sha1Hash;
    std::string md5Hash;
    std::string crcHash;
};

struct SiblingRomInfo {
    int64_t id = 0;
    std::string name;
    std::string fsNameNoExt;
};

struct RomDetail {
    int64_t id = 0;
    std::string title;
    std::string fsName;
    std::string fsExtension;
    int64_t platformId = 0;
    std::string platformDisplayName;
    std::string platformSlug;
    std::string summary;
    BoxArtUrls boxArt;
    std::vector<std::string> screenshotUrls;
    std::vector<std::string> genres;
    std::vector<std::string> companies;
    std::vector<std::string> regions;
    std::vector<std::string> languages;
    int64_t firstReleaseDateEpoch = 0;
    float averageRating = 0.0f;
    int64_t fileSizeBytes = 0;
    std::string lastPlayedIso;
    bool nowPlaying = false;
    bool hasMultipleFiles = false;
    std::vector<RomFileInfo> files;
    std::vector<SiblingRomInfo> siblingRoms;

    std::string releaseYear() const;
};

struct HeartbeatInfo {
    std::string version;
    bool oidcEnabled = false;
    bool hasServer = false;
    std::string oidcProvider;
};

struct VerifiedUser {
    int64_t id = 0;
    std::string username;
    bool isAdmin = false;
    std::vector<std::string> oauthScopes;
};

struct DeviceAuthInitInfo {
    std::string deviceCode;
    std::string userCode;
    std::string verificationUrl;
    int expiresInSeconds = 300;
    int pollIntervalSeconds = 5;
};

enum class DeviceAuthPollStatus {
    Pending,
    SlowDown,
    Approved,
    Denied,
    Expired,
    Error
};

struct DeviceAuthPollResult {
    DeviceAuthPollStatus status = DeviceAuthPollStatus::Error;
    std::string accessToken;
    std::string deviceId;
    std::vector<std::string> scopes;
    std::string errorMessage;
};

struct FirmwareInfo {
    int64_t firmwareId = 0;
    std::string fileName;
    int64_t sizeBytes = 0;
    std::string sha1Hash;
    std::string md5Hash;
    bool isVerified = false;
};

struct ServerSaveInfo {
    int64_t saveId = 0;
    int64_t romId = 0;
    std::string fileName;
    std::string slot;
    std::string emulator;
    std::string contentHash;
    std::string updatedAtIso;
    int64_t fileSizeBytes = 0;
    bool isFavorite = false;
};

enum class SyncAction {
    Upload,
    Download,
    Conflict,
    Noop
};

struct SyncOperation {
    SyncAction action = SyncAction::Noop;
    int64_t romId = 0;
    int64_t saveId = 0;
    std::string fileName;
    std::string slot;
    std::string emulator;
    std::string reason;
    std::string serverUpdatedAt;
    std::string serverContentHash;
};

struct SyncNegotiationResult {
    int64_t sessionId = 0;
    std::vector<SyncOperation> operations;
};

struct ClientSaveState {
    int64_t romId = 0;
    std::string fileName;
    std::string slot;
    std::string emulator;
    std::string contentHash;
    std::string updatedAtIso;
    int64_t fileSizeBytes = 0;
};

struct SaveReplicaRecord {
    int64_t romId = 0;
    std::string slot;
    std::string emulator;
    std::string localPath;
    std::string fileName;
    std::string contentMd5;
    int64_t fileSizeBytes = 0;
    std::string updatedAtIso;
    int64_t serverSaveId = 0;
    std::string serverContentHash;
    bool pendingUpload = false;
};

// Persisted right before launching a PSP ISO, PS1 EBOOT, or retro emulator so that
// when the user returns to RomMulus, modified saves are automatically synced back to RomM!
struct PendingReturnSync {
    bool active = false;
    int64_t romId = 0;
    std::string romTitle;
    std::string platformSlug;
    std::string emulatorTag;
    std::string slot;
    std::string savePath;           // File path (.srm/.sav/.vmp) OR PSP SAVEDATA root dir
    std::string discId;             // For PSP SAVEDATA/<DISC_ID>* folder sync
    bool isDirectorySave = false;   // True for PSP SAVEDATA folder sync (zipped for RomM/PPSSPP)
    std::string uploadFileName;
    std::string preLaunchMd5;
    int64_t preLaunchSizeBytes = 0;
    int64_t deferredPopsSaveId = 0;
    std::string launchedAtIso;
};

struct CachedRomRecord {
    int64_t romId = 0;
    std::string title;
    std::string fsName;
    std::string platformSlug;
    std::string platformDisplayName;
    std::string localPath;
    std::string coverPath;
    std::string discId;             // Extracted PARAM.SFO DISC_ID for PSP/PSX titles
    int64_t fileSizeBytes = 0;
    int64_t cachedAtEpoch = 0;
    bool isNativePspOrPsx = false;
};

struct AppSettings {
    std::string serverOrigin;
    std::string username;
    std::string bearerToken;
    std::string sessionCookie;
    std::string deviceId;
    std::string clientDeviceIdentifier;
    std::string serverVersion;
    bool isAdmin = false;
    bool allowInsecureTls = true;
    bool autoSyncSaves = true;
    bool showUnsupportedSystems = false; // Default to playable PSP/PS1/retro systems
    bool preferStandaloneGba = true;     // TempGBA4PSP-mod (MIPS dynarec, 32MB-safe!) vs RetroArch gpSP
    bool preferStandaloneGenesis = true; // Standalone PicoDrive v2.05 vs RetroArch PicoDrive
    bool preferQuickNes = true;          // QuickNES (60 FPS on PSP-1000) vs FCEUmm
    std::string storageRoot = "ms0:";    // Auto-detected ("ms0:" or "ef0:" on PSP Go)
    std::string pspIsoDir = "ms0:/ISO";
    std::string psxGamesDir = "ms0:/PSP/GAME";
    std::string romsRootDir = "ms0:/ROMS";
    std::string selfEbootPath = "ms0:/PSP/GAME/RomMulus/EBOOT.PBP";
    RommTheme theme = RommTheme::RomMulus;

    // Media Engine Remote Streaming (Selkies WebRTC / WebSockets) preferences
    int streamWidth = 480;
    int streamHeight = 272;
    int streamJpegQuality = 65;
    bool streamSwapFaceButtons = false;
    bool streamStretchFull = false;
    bool streamShowHud = false;
};

} // namespace rommpsp
