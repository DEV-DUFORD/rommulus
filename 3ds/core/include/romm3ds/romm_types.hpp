#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>

namespace romm3ds {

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
    NativeRetro,    // Emulated directly via statically linked libretro core
    Nintendo3DS,    // First-class 3DS CIA/NCSD installer + ARCHIVE_USER_SAVEDATA sync + launch
    NintendoDS,     // First-class DS TWiLight Menu++ installer + nds-bootstrap save sync + launch
    Unsupported     // Heavy consoles (PS2, GameCube, Wii, etc.) — browseable metadata & 3D box art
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

    std::string bestFrontUrl() const {
        if (!box2dFront.empty()) return box2dFront;
        if (!coverLarge.empty()) return coverLarge;
        return coverSmall;
    }

    bool hasBackArt() const { return !box2dBack.empty(); }
    bool hasSideArt() const { return !box2dSide.empty(); }
    bool hasPreRendered3dBox() const { return !box3dUrl.empty(); }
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
    std::string titleId; // 16-hex-char 3DS Title ID when available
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
    std::string title;
    std::string fileName;
    bool isMainSibling = false;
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
    std::string titleId;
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
    std::string oidcProvider;
    bool hasServer = false;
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

struct CachedRomRecord {
    int64_t romId = 0;
    std::string title;
    std::string fsName;
    std::string platformSlug;
    std::string platformDisplayName;
    std::string localPath;
    std::string coverPath;
    int64_t fileSizeBytes = 0;
    int64_t cachedAtEpoch = 0;
    bool isInstalled3ds = false;
    bool isInstalledNds = false;
    std::string titleId;
};

struct EmulationVideoOptions {
    bool integerScaling = false;
    bool sharpFilter = false; // Linear filter avoids uneven jagged pixels on 1.5x non-integer GBA/SNES scaling
    bool scanlinesEnabled = false;
    bool stretchFull = false;
    bool dimBottomScreen = false;
    bool enableStereo3dUi = true;
};

// Per-console button remapping (stores libretro RETRO_DEVICE_ID_JOYPAD_* for each 3DS button)
struct ControllerMapping {
    // 3DS physical buttons: A, B, X, Y, L, R, ZL, ZR, SELECT, START
    int mapA = 8;       // RETRO_DEVICE_ID_JOYPAD_A
    int mapB = 0;       // RETRO_DEVICE_ID_JOYPAD_B
    int mapX = 9;       // RETRO_DEVICE_ID_JOYPAD_X
    int mapY = 1;       // RETRO_DEVICE_ID_JOYPAD_Y
    int mapL = 10;      // RETRO_DEVICE_ID_JOYPAD_L
    int mapR = 11;      // RETRO_DEVICE_ID_JOYPAD_R
    int mapZL = 12;     // RETRO_DEVICE_ID_JOYPAD_L2
    int mapZR = 13;     // RETRO_DEVICE_ID_JOYPAD_R2
    int mapSelect = 2;  // RETRO_DEVICE_ID_JOYPAD_SELECT
    int mapStart = 3;   // RETRO_DEVICE_ID_JOYPAD_START
};

// Per-platform remote streaming button mapping (maps each 3DS physical button to W3C Gamepad index 0..11, or -1=Unbound):
//   0=South (Xbox A / GC A), 1=East (Xbox B / GC X), 2=West (Xbox X / GC B), 3=North (Xbox Y / GC Y),
//   4=LB, 5=RB (GC Z), 6=LT (GC L), 7=RT (GC R), 8=Back/Select, 9=Start,
//   10=L3 (Left Stick Click), 11=R3 (Right Stick Click)
struct StreamButtonMapping {
    int mapA = 1;       // East
    int mapB = 0;       // South
    int mapX = 3;       // North
    int mapY = 2;       // West
    int mapL = 4;       // LB
    int mapR = 5;       // RB
    int mapZL = 6;      // LT
    int mapZR = 7;      // RT
    int mapSelect = 8;  // Back/Select
    int mapStart = 9;   // Start

    static StreamButtonMapping presetXbox() { return StreamButtonMapping{}; }
    static StreamButtonMapping presetNintendoSwap() {
        StreamButtonMapping m;
        m.mapA = 0; m.mapB = 1; m.mapX = 2; m.mapY = 3;
        return m;
    }
    static StreamButtonMapping presetGameCube() {
        StreamButtonMapping m;
        m.mapA = 0; // GC A (South)
        m.mapB = 2; // GC B (West)
        m.mapX = 1; // GC X (East)
        m.mapY = 3; // GC Y (North)
        m.mapL = 6; // GC L trigger
        m.mapR = 7; // GC R trigger
        m.mapZL = 4;
        m.mapZR = 5; // GC Z bumper
        return m;
    }
    static StreamButtonMapping defaultForPlatform(const std::string& platformSlug) {
        if (platformSlug == "ngc" || platformSlug == "gamecube" || platformSlug == "gc") {
            return presetGameCube();
        }
        return presetXbox();
    }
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
    bool allowInsecureTls = false;
    bool autoSyncSaves = true;
    bool azaharCompat3dsSaves = false;
    bool preferGpspOnNew3ds = true;
    bool preferSnes9x2002OnNew3ds = true;
    bool showUnsupportedSystems = true;
    std::string ndsRomsDir = "sdmc:/roms/nds";
    std::string ndsSavesDir = "sdmc:/roms/nds/saves";
    RommTheme theme = RommTheme::RomMulus;
    EmulationVideoOptions video;
    std::unordered_map<std::string, ControllerMapping> controllerMappings;
    std::unordered_map<std::string, StreamButtonMapping> streamMappings;
};

} // namespace romm3ds
