#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace rommdsi {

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
    NintendoDS,         // First-class DS via nds-bootstrap (QUIT_PATH -> RomMulus)
    ThirdPartyEmulator, // Non-DS console via third-party DS/DSi .nds emulator + argv + save sync
    Unsupported         // Heavy consoles (PS2, GameCube, 3DS, etc.) — browseable metadata & 3D box art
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

    // Match 3DS port: prefer real box2dFront art when RomM provides it, falling back to coverSmall/coverLarge
    std::string bestThumbnailUrl() const {
        if (!box2dFront.empty()) return box2dFront;
        if (!coverSmall.empty()) return coverSmall;
        return coverLarge;
    }

    std::string bestFrontUrl() const {
        if (!box2dFront.empty()) return box2dFront;
        if (!coverLarge.empty()) return coverLarge;
        return coverSmall;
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

// Persisted right before chainloading nds-bootstrap or any third-party emulator so that
// when the user returns to RomMulus, modified saves are automatically synced back to RomM!
struct PendingReturnSync {
    bool active = false;
    int64_t romId = 0;
    std::string romTitle;
    std::string platformSlug;
    std::string emulatorTag;
    std::string slot;
    std::string savePath;
    std::string uploadFileName;
    std::string preLaunchMd5;
    int64_t preLaunchSizeBytes = 0;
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
    int64_t fileSizeBytes = 0;
    int64_t cachedAtEpoch = 0;
    bool isInstalledNds = false;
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
    bool showStreamableGames = true;     // Show platforms/games playable via WebRTC streaming
    bool showUnsupportedSystems = false; // Default to playable DSi/DS/retro systems for a crisp library
    bool ndsBoostCpu = true;             // 133 MHz TWL CPU boost in nds-bootstrap
    bool ndsBoostVram = true;            // TWL VRAM boost in nds-bootstrap
    bool preferPicoDriveForMd = false;   // jEnesisDSPlus has full speed & audio; PicoDriveTWL is optional for >7.5 MB ROMs
    int streamHudMode = 0;               // 0 = Off, 1 = Mini, 2 = Full Debug
    int streamTouchDeck = 0;             // 0 = Standard, 1 = Aim (Right Stick), 2 = Minimal
    bool streamAudioEnabled = true;      // Remembers stream audio preference (24 FPS audio / 30 FPS muted)
    std::string romsRootDir = "sd:/roms";
    std::string ndsRomsDir = "sd:/roms/nds";
    std::string ndsSavesDir = "sd:/roms/nds/saves";
    std::string selfNdsPath = "sd:/RomMulus.nds"; // Updated from argv[0] for nds-bootstrap QUIT_PATH & bootstub
    RommTheme theme = RommTheme::RomMulus;
};

} // namespace rommdsi
