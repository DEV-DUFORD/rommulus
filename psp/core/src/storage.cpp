#include "rommpsp/storage.hpp"
#include "rommpsp/crypto_utils.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <nlohmann/json.hpp>
#include <sys/stat.h>
#include <unistd.h>

namespace rommpsp {

namespace {

using json = nlohmann::json;

int64_t gHttpClockOffsetSec = 0;
bool gHasSyncedHttpClock = false;

int monthFromAbbr(const char* m) {
    static const char* kMonths[12] = {
        "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"
    };
    for (int i = 0; i < 12; ++i) {
        if (std::strncmp(m, kMonths[i], 3) == 0) return i;
    }
    return -1;
}

int64_t daysFromCivil(int y, unsigned m, unsigned d) {
    y -= (m <= 2) ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<int64_t>(era) * 146097LL + static_cast<int64_t>(doe) - 719468LL;
}

std::string formatUtcEpoch(int64_t epochSec) {
    if (epochSec < 0) epochSec = 0;
    std::time_t tt = static_cast<std::time_t>(epochSec);
    struct tm* utc = std::gmtime(&tt);
    if (!utc) return "1970-01-01T00:00:00Z";
    char buf[80];
    std::snprintf(
        buf, sizeof(buf),
        "%04d-%02d-%02dT%02d:%02d:%02dZ",
        (utc->tm_year + 1900) % 10000, (utc->tm_mon + 1) % 100, utc->tm_mday % 100,
        utc->tm_hour % 100, utc->tm_min % 100, utc->tm_sec % 100
    );
    return buf;
}

std::string jStr(const json& obj, const char* key, const std::string& def = "") {
    if (!obj.is_object() || !obj.contains(key) || !obj[key].is_string()) return def;
    return obj[key].get<std::string>();
}

int64_t jInt64(const json& obj, const char* key, int64_t def = 0) {
    if (!obj.is_object() || !obj.contains(key)) return def;
    if (obj[key].is_number_integer()) return obj[key].get<int64_t>();
    if (obj[key].is_number_float()) return static_cast<int64_t>(obj[key].get<double>());
    return def;
}

bool jBool(const json& obj, const char* key, bool def = false) {
    if (!obj.is_object() || !obj.contains(key) || !obj[key].is_boolean()) return def;
    return obj[key].get<bool>();
}

int streamJpegQuality(const json& doc) {
    if (doc.contains("stream_jpeg_quality")) {
        return static_cast<int>(std::clamp<int64_t>(jInt64(doc, "stream_jpeg_quality", 65), 1, 100));
    }
    // Older builds stored JPEG quality as a shared bitrate preset.
    const auto rate = jInt64(doc, "stream_bitrate_kbps", 1250);
    if (rate <= 500) return 38;
    if (rate <= 750) return 48;
    if (rate <= 1000) return 58;
    if (rate <= 1250) return 65;
    if (rate <= 1500) return 74;
    return 84;
}

} // namespace

StorageManager::StorageManager(const std::string& baseDir) : baseDir_(baseDir) {
    while (baseDir_.size() > 1 && baseDir_.back() == '/') {
        baseDir_.pop_back();
    }
}

bool StorageManager::ensureDirectories() const {
    bool ok = true;
    ok &= mkdirRecursive(baseDir_);
    ok &= mkdirRecursive(coverCacheDir());
    ok &= mkdirRecursive(emulatorsDir());
    ok &= mkdirRecursive(tmpDir());
    ok &= mkdirRecursive(baseDir_ + "/backups");
    return ok;
}

std::string StorageManager::configPath() const { return baseDir_ + "/config.json"; }
std::string StorageManager::cachedRomsIndexPath() const { return baseDir_ + "/cached_roms.json"; }
std::string StorageManager::saveReplicasIndexPath() const { return baseDir_ + "/save_replicas.json"; }
std::string StorageManager::pendingReturnSyncPath() const { return baseDir_ + "/pending_sync.json"; }
std::string StorageManager::coverCacheDir() const { return baseDir_ + "/cache/covers"; }
std::string StorageManager::coverCachePath(const std::string& url) const {
    return coverCacheDir() + "/" + Md5Hasher::hashHex(url) + ".ptex";
}
std::string StorageManager::emulatorsDir() const { return baseDir_ + "/emulators"; }
std::string StorageManager::tmpDir() const { return baseDir_ + "/tmp"; }
std::string StorageManager::backupDir(int64_t romId) const {
    std::string d = baseDir_ + "/backups/" + std::to_string(romId);
    mkdirRecursive(d);
    return d;
}

AppSettings StorageManager::loadSettings() const {
    AppSettings s;
    std::string text;
    if (!readFileText(configPath(), text)) {
        s.clientDeviceIdentifier = generateDeviceUuid();
        return s;
    }
    auto doc = json::parse(text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) {
        s.clientDeviceIdentifier = generateDeviceUuid();
        return s;
    }

    s.serverOrigin = jStr(doc, "server_origin");
    s.username = jStr(doc, "username");
    s.bearerToken = jStr(doc, "bearer_token");
    s.sessionCookie = jStr(doc, "session_cookie");
    s.deviceId = jStr(doc, "device_id");
    s.clientDeviceIdentifier = jStr(doc, "client_device_identifier");
    if (s.clientDeviceIdentifier.empty()) s.clientDeviceIdentifier = generateDeviceUuid();
    s.serverVersion = jStr(doc, "server_version");
    s.isAdmin = jBool(doc, "is_admin", false);
    s.allowInsecureTls = true; // Always allow self-signed TLS certs for configured RomM server
    s.autoSyncSaves = jBool(doc, "auto_sync_saves", true);
    s.showUnsupportedSystems = jBool(doc, "show_unsupported_systems", false);
    s.preferStandaloneGba = jBool(doc, "prefer_standalone_gba", true);
    s.preferStandaloneGenesis = jBool(doc, "prefer_standalone_genesis", true);
    s.preferQuickNes = jBool(doc, "prefer_quicknes", true);
    s.storageRoot = jStr(doc, "storage_root", "ms0:");
    s.pspIsoDir = jStr(doc, "psp_iso_dir", s.storageRoot + "/ISO");
    s.psxGamesDir = jStr(doc, "psx_games_dir", s.storageRoot + "/PSP/GAME");
    s.romsRootDir = jStr(doc, "roms_root_dir", s.storageRoot + "/ROMS");
    s.selfEbootPath = jStr(doc, "self_eboot_path", s.storageRoot + "/PSP/GAME/RomMulus/EBOOT.PBP");
    s.theme = themeFromStorage(jStr(doc, "theme", "RomMulus"));
    s.streamWidth = static_cast<int>(jInt64(doc, "stream_width", 480));
    s.streamHeight = static_cast<int>(jInt64(doc, "stream_height", 272));
    s.streamJpegQuality = streamJpegQuality(doc);
    s.streamSwapFaceButtons = jBool(doc, "stream_swap_face_buttons", false);
    s.streamStretchFull = jBool(doc, "stream_stretch_full", false);
    s.streamShowHud = jBool(doc, "stream_show_hud", false);
    return s;
}

bool StorageManager::saveSettings(const AppSettings& s) const {
    ensureDirectories();
    json doc = json::object();
    doc["server_origin"] = s.serverOrigin;
    doc["username"] = s.username;
    doc["bearer_token"] = s.bearerToken;
    doc["session_cookie"] = s.sessionCookie;
    doc["device_id"] = s.deviceId;
    doc["client_device_identifier"] = s.clientDeviceIdentifier;
    doc["server_version"] = s.serverVersion;
    doc["is_admin"] = s.isAdmin;
    doc["allow_insecure_tls"] = true;
    doc["auto_sync_saves"] = s.autoSyncSaves;
    doc["show_unsupported_systems"] = s.showUnsupportedSystems;
    doc["prefer_standalone_gba"] = s.preferStandaloneGba;
    doc["prefer_standalone_genesis"] = s.preferStandaloneGenesis;
    doc["prefer_quicknes"] = s.preferQuickNes;
    doc["storage_root"] = s.storageRoot;
    doc["psp_iso_dir"] = s.pspIsoDir;
    doc["psx_games_dir"] = s.psxGamesDir;
    doc["roms_root_dir"] = s.romsRootDir;
    doc["self_eboot_path"] = s.selfEbootPath;
    doc["theme"] = themeStorageKey(s.theme);
    doc["stream_width"] = s.streamWidth;
    doc["stream_height"] = s.streamHeight;
    doc["stream_jpeg_quality"] = s.streamJpegQuality;
    doc["stream_swap_face_buttons"] = s.streamSwapFaceButtons;
    doc["stream_stretch_full"] = s.streamStretchFull;
    doc["stream_show_hud"] = s.streamShowHud;
    return writeFileAtomic(configPath(), doc.dump(2, ' ', false, json::error_handler_t::replace));
}

std::vector<CachedRomRecord> StorageManager::loadCachedRoms() const {
    std::vector<CachedRomRecord> out;
    std::string text;
    if (!readFileText(cachedRomsIndexPath(), text)) return out;
    auto doc = json::parse(text, nullptr, false);
    if (doc.is_discarded() || !doc.is_array()) return out;
    for (const auto& item : doc) {
        if (!item.is_object()) continue;
        CachedRomRecord r;
        r.romId = jInt64(item, "rom_id");
        r.title = jStr(item, "title");
        r.fsName = jStr(item, "fs_name");
        r.platformSlug = jStr(item, "platform_slug");
        r.platformDisplayName = jStr(item, "platform_display_name");
        r.localPath = jStr(item, "local_path");
        r.coverPath = jStr(item, "cover_path");
        r.discId = jStr(item, "disc_id");
        r.fileSizeBytes = jInt64(item, "file_size_bytes");
        r.cachedAtEpoch = jInt64(item, "cached_at_epoch");
        r.isNativePspOrPsx = jBool(item, "is_native_psp_or_psx", false);
        if (r.romId > 0 && !r.localPath.empty() && fileExists(r.localPath)) {
            out.push_back(std::move(r));
        }
    }
    return out;
}

bool StorageManager::upsertCachedRom(const CachedRomRecord& record) const {
    ensureDirectories();
    auto list = loadCachedRoms();
    bool updated = false;
    for (auto& r : list) {
        if (r.romId == record.romId) {
            r = record;
            updated = true;
            break;
        }
    }
    if (!updated) list.push_back(record);

    json arr = json::array();
    for (const auto& r : list) {
        json entry = json::object();
        entry["rom_id"] = r.romId;
        entry["title"] = r.title;
        entry["fs_name"] = r.fsName;
        entry["platform_slug"] = r.platformSlug;
        entry["platform_display_name"] = r.platformDisplayName;
        entry["local_path"] = r.localPath;
        entry["cover_path"] = r.coverPath;
        entry["disc_id"] = r.discId;
        entry["file_size_bytes"] = r.fileSizeBytes;
        entry["cached_at_epoch"] = r.cachedAtEpoch;
        entry["is_native_psp_or_psx"] = r.isNativePspOrPsx;
        arr.push_back(std::move(entry));
    }
    return writeFileAtomic(cachedRomsIndexPath(), arr.dump(2, ' ', false, json::error_handler_t::replace));
}

bool StorageManager::removeCachedRom(int64_t romId) const {
    auto list = loadCachedRoms();
    list.erase(
        std::remove_if(list.begin(), list.end(), [&](const CachedRomRecord& r) { return r.romId == romId; }),
        list.end()
    );
    json arr = json::array();
    for (const auto& r : list) {
        json entry = json::object();
        entry["rom_id"] = r.romId;
        entry["title"] = r.title;
        entry["fs_name"] = r.fsName;
        entry["platform_slug"] = r.platformSlug;
        entry["platform_display_name"] = r.platformDisplayName;
        entry["local_path"] = r.localPath;
        entry["cover_path"] = r.coverPath;
        entry["disc_id"] = r.discId;
        entry["file_size_bytes"] = r.fileSizeBytes;
        entry["cached_at_epoch"] = r.cachedAtEpoch;
        entry["is_native_psp_or_psx"] = r.isNativePspOrPsx;
        arr.push_back(std::move(entry));
    }
    return writeFileAtomic(cachedRomsIndexPath(), arr.dump(2, ' ', false, json::error_handler_t::replace));
}

std::optional<CachedRomRecord> StorageManager::findCachedRom(int64_t romId) const {
    for (const auto& r : loadCachedRoms()) {
        if (r.romId == romId) return r;
    }
    return std::nullopt;
}

int64_t StorageManager::totalCoverCacheBytes() const {
    int64_t total = 0;
    DIR* d = opendir(coverCacheDir().c_str());
    if (!d) return 0;
    while (struct dirent* ent = readdir(d)) {
        if (ent->d_name[0] == '.') continue;
        int64_t sz = fileSize(coverCacheDir() + "/" + ent->d_name);
        if (sz > 0) total += sz;
    }
    closedir(d);
    return total;
}

bool StorageManager::clearCoverCache() const {
    removeDirectoryRecursive(coverCacheDir());
    return mkdirRecursive(coverCacheDir());
}

int64_t StorageManager::pruneCoverCacheIfNeeded(int64_t maxBytes) const {
    struct Entry { std::string path; int64_t sz; time_t mtime; };
    std::vector<Entry> files;
    int64_t total = 0;
    DIR* d = opendir(coverCacheDir().c_str());
    if (!d) return 0;
    while (struct dirent* ent = readdir(d)) {
        if (ent->d_name[0] == '.') continue;
        std::string p = coverCacheDir() + "/" + ent->d_name;
        struct stat st{};
        if (stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
            total += static_cast<int64_t>(st.st_size);
            files.push_back({std::move(p), static_cast<int64_t>(st.st_size), st.st_mtime});
        }
    }
    closedir(d);
    if (total <= maxBytes) return total;
    std::sort(files.begin(), files.end(), [](const Entry& a, const Entry& b) { return a.mtime < b.mtime; });
    int64_t target = (maxBytes * 3) / 4;
    for (const auto& f : files) {
        if (total <= target) break;
        if (removeFile(f.path)) total -= f.sz;
    }
    return total;
}

std::vector<SaveReplicaRecord> StorageManager::loadSaveReplicas() const {
    std::vector<SaveReplicaRecord> out;
    std::string text;
    if (!readFileText(saveReplicasIndexPath(), text)) return out;
    auto doc = json::parse(text, nullptr, false);
    if (doc.is_discarded() || !doc.is_array()) return out;
    for (const auto& item : doc) {
        if (!item.is_object()) continue;
        SaveReplicaRecord r;
        r.romId = jInt64(item, "rom_id");
        r.slot = jStr(item, "slot");
        r.emulator = jStr(item, "emulator");
        r.localPath = jStr(item, "local_path");
        r.fileName = jStr(item, "file_name");
        r.contentMd5 = jStr(item, "content_md5");
        r.fileSizeBytes = jInt64(item, "file_size_bytes");
        r.updatedAtIso = jStr(item, "updated_at_iso");
        r.serverSaveId = jInt64(item, "server_save_id");
        r.serverContentHash = jStr(item, "server_content_hash");
        r.pendingUpload = jBool(item, "pending_upload", false);
        if (r.romId > 0) out.push_back(std::move(r));
    }
    return out;
}

bool StorageManager::upsertSaveReplica(const SaveReplicaRecord& record) const {
    ensureDirectories();
    auto list = loadSaveReplicas();
    bool updated = false;
    for (auto& r : list) {
        if (r.romId == record.romId && r.slot == record.slot) {
            r = record;
            updated = true;
            break;
        }
    }
    if (!updated) list.push_back(record);

    json arr = json::array();
    for (const auto& r : list) {
        json entry = json::object();
        entry["rom_id"] = r.romId;
        entry["slot"] = r.slot;
        entry["emulator"] = r.emulator;
        entry["local_path"] = r.localPath;
        entry["file_name"] = r.fileName;
        entry["content_md5"] = r.contentMd5;
        entry["file_size_bytes"] = r.fileSizeBytes;
        entry["updated_at_iso"] = r.updatedAtIso;
        entry["server_save_id"] = r.serverSaveId;
        entry["server_content_hash"] = r.serverContentHash;
        entry["pending_upload"] = r.pendingUpload;
        arr.push_back(std::move(entry));
    }
    return writeFileAtomic(saveReplicasIndexPath(), arr.dump(2, ' ', false, json::error_handler_t::replace));
}

std::optional<SaveReplicaRecord> StorageManager::findSaveReplica(int64_t romId, const std::string& slot) const {
    for (const auto& r : loadSaveReplicas()) {
        if (r.romId == romId && r.slot == slot) return r;
    }
    return std::nullopt;
}

std::optional<PendingReturnSync> StorageManager::loadPendingReturnSync() const {
    std::string text;
    if (!readFileText(pendingReturnSyncPath(), text)) return std::nullopt;
    auto doc = json::parse(text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return std::nullopt;
    PendingReturnSync p;
    p.active = jBool(doc, "active", false);
    p.romId = jInt64(doc, "rom_id");
    p.romTitle = jStr(doc, "rom_title");
    p.platformSlug = jStr(doc, "platform_slug");
    p.emulatorTag = jStr(doc, "emulator_tag");
    p.slot = jStr(doc, "slot", "autosave");
    p.savePath = jStr(doc, "save_path");
    p.discId = jStr(doc, "disc_id");
    p.isDirectorySave = jBool(doc, "is_directory_save", false);
    p.uploadFileName = jStr(doc, "upload_file_name");
    p.preLaunchMd5 = jStr(doc, "pre_launch_md5");
    p.preLaunchSizeBytes = jInt64(doc, "pre_launch_size_bytes");
    p.deferredPopsSaveId = jInt64(doc, "deferred_pops_save_id");
    p.launchedAtIso = jStr(doc, "launched_at_iso");
    if (!p.active || p.romId <= 0 || p.savePath.empty()) return std::nullopt;
    return p;
}

bool StorageManager::savePendingReturnSync(const PendingReturnSync& p) const {
    ensureDirectories();
    json doc = json::object();
    doc["active"] = p.active;
    doc["rom_id"] = p.romId;
    doc["rom_title"] = p.romTitle;
    doc["platform_slug"] = p.platformSlug;
    doc["emulator_tag"] = p.emulatorTag;
    doc["slot"] = p.slot;
    doc["save_path"] = p.savePath;
    doc["disc_id"] = p.discId;
    doc["is_directory_save"] = p.isDirectorySave;
    doc["upload_file_name"] = p.uploadFileName;
    doc["pre_launch_md5"] = p.preLaunchMd5;
    doc["pre_launch_size_bytes"] = p.preLaunchSizeBytes;
    if (p.deferredPopsSaveId > 0) doc["deferred_pops_save_id"] = p.deferredPopsSaveId;
    doc["launched_at_iso"] = p.launchedAtIso;
    return writeFileAtomic(pendingReturnSyncPath(), doc.dump(2, ' ', false, json::error_handler_t::replace));
}

bool StorageManager::clearPendingReturnSync() const {
    return removeFile(pendingReturnSyncPath());
}

bool StorageManager::writeFileAtomic(const std::string& path, const uint8_t* data, size_t len) {
    size_t slash = path.rfind('/');
    if (slash != std::string::npos) {
        mkdirRecursive(path.substr(0, slash));
    }
    std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = true;
    if (len > 0 && std::fwrite(data, 1, len, f) != len) ok = false;
    if (std::fflush(f) != 0) ok = false;
    if (std::fclose(f) != 0) ok = false;
    if (!ok) {
        std::remove(tmp.c_str());
        return false;
    }
    // FAT32 on PSP requires removing existing destination before rename()
    if (fileExists(path)) std::remove(path.c_str());
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::remove(tmp.c_str());
        // Direct write fallback
        FILE* d = std::fopen(path.c_str(), "wb");
        if (!d) return false;
        bool dok = (len == 0 || std::fwrite(data, 1, len, d) == len);
        dok &= (std::fflush(d) == 0);
        dok &= (std::fclose(d) == 0);
        return dok;
    }
    return true;
}

bool StorageManager::writeFileAtomic(const std::string& path, const std::string& text) {
    return writeFileAtomic(path, reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

bool StorageManager::readFileBytes(const std::string& path, std::vector<uint8_t>& out) {
    out.clear();
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    if (std::fseek(f, 0, SEEK_END) != 0) { std::fclose(f); return false; }
    long sz = std::ftell(f);
    if (sz < 0 || sz > 16L * 1024L * 1024L) { std::fclose(f); return false; }
    if (std::fseek(f, 0, SEEK_SET) != 0) { std::fclose(f); return false; }
    out.resize(static_cast<size_t>(sz));
    if (sz > 0 && std::fread(out.data(), 1, static_cast<size_t>(sz), f) != static_cast<size_t>(sz)) {
        std::fclose(f);
        out.clear();
        return false;
    }
    std::fclose(f);
    return true;
}

bool StorageManager::readFileText(const std::string& path, std::string& out) {
    std::vector<uint8_t> bytes;
    if (!readFileBytes(path, bytes)) return false;
    out.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return true;
}

bool StorageManager::fileExists(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

int64_t StorageManager::fileSize(const std::string& path) {
    struct stat st{};
    if (stat(path.c_str(), &st) != 0) return -1;
    return static_cast<int64_t>(st.st_size);
}

bool StorageManager::mkdirRecursive(const std::string& dir) {
    if (dir.empty()) return false;
    std::string clean = dir;
    while (clean.size() > 1 && clean.back() == '/') clean.pop_back();
    struct stat st{};
    if (stat(clean.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) return true;

    size_t start = 0;
    size_t colon = clean.find(':');
    if (colon != std::string::npos) {
        start = colon + 1;
        if (start < clean.size() && clean[start] == '/') ++start;
    } else if (clean[0] == '/') {
        start = 1;
    }

    for (size_t pos = start; pos <= clean.size(); ++pos) {
        if (pos == clean.size() || clean[pos] == '/') {
            std::string sub = clean.substr(0, pos);
            if (!sub.empty() && sub.back() != ':') {
                if (stat(sub.c_str(), &st) != 0) {
                    mkdir(sub.c_str(), 0777);
                }
            }
        }
    }
    return stat(clean.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool StorageManager::removeFile(const std::string& path) {
    if (!fileExists(path)) return true;
    return std::remove(path.c_str()) == 0;
}

bool StorageManager::removeEmptyDirectory(const std::string& dir) {
    if (dir.empty()) return false;
    std::string clean = dir;
    while (clean.size() > 1 && clean.back() == '/') clean.pop_back();
    struct stat st{};
    if (stat(clean.c_str(), &st) != 0) return true;
    if (!S_ISDIR(st.st_mode)) return false;
    return rmdir(clean.c_str()) == 0;
}

bool StorageManager::removeDirectoryRecursive(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return true;
    struct dirent* ent = nullptr;
    while ((ent = readdir(d)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        std::string full = dir + "/" + name;
        struct stat st{};
        if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            removeDirectoryRecursive(full);
        } else {
            std::remove(full.c_str());
        }
    }
    closedir(d);
    return rmdir(dir.c_str()) == 0;
}

std::string StorageManager::sanitizeFileName(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (unsigned char c : name) {
        if (c < 0x20 || c == '<' || c == '>' || c == ':' || c == '"' ||
            c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out.empty()) out = "rom";
    return out;
}

std::string StorageManager::makePspGameFolderName(const std::string& rawName) {
    // Sony PSP XMB marks PSP/GAME/<folder>/EBOOT.PBP as "Corrupted Data" when <folder> exceeds 31 chars.
    constexpr size_t kMaxXmbFolderLen = 31;
    std::string clean = sanitizeFileName(rawName);
    for (char& ch : clean) {
        unsigned char c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c > 0x7E) ch = '_';
    }
    while (!clean.empty() && (clean.front() == ' ' || clean.front() == '.')) clean.erase(clean.begin());
    while (!clean.empty() && (clean.back() == ' ' || clean.back() == '.')) clean.pop_back();
    if (clean.empty()) clean = "PSXGAME";
    if (clean.size() <= kMaxXmbFolderLen) return clean;

    const std::string hash6 = Md5Hasher::hashHex(clean).substr(0, 6);
    std::string prefix = clean.substr(0, kMaxXmbFolderLen - 1 - hash6.size());
    while (!prefix.empty() &&
           (prefix.back() == ' ' || prefix.back() == '.' || prefix.back() == '_' || prefix.back() == '-')) {
        prefix.pop_back();
    }
    if (prefix.empty()) prefix = "PSX";
    return prefix + "_" + hash6;
}

void StorageManager::syncClockFromHttpDate(const std::string& httpDate) {
    // RFC 7231: "Mon, 28 Dec 2026 21:15:00 GMT"
    if (httpDate.size() < 25) return;
    size_t comma = httpDate.find(',');
    if (comma == std::string::npos || comma + 2 >= httpDate.size()) return;
    const char* p = httpDate.c_str() + comma + 2;
    int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
    char monStr[4] = {};
    if (std::sscanf(p, "%d %3s %d %d:%d:%d", &day, monStr, &year, &hh, &mm, &ss) != 6) return;
    int mon = monthFromAbbr(monStr);
    if (mon < 0 || year < 2020 || year > 2100) return;
    int64_t days = daysFromCivil(year, static_cast<unsigned>(mon + 1), static_cast<unsigned>(day));
    int64_t serverEpoch = days * 86400LL + hh * 3600LL + mm * 60LL + ss;
    int64_t localEpoch = static_cast<int64_t>(std::time(nullptr));
    gHttpClockOffsetSec = serverEpoch - localEpoch;
    gHasSyncedHttpClock = true;
}

bool StorageManager::hasSyncedHttpClock() {
    return gHasSyncedHttpClock;
}

int64_t StorageManager::currentUtcEpoch() {
    return static_cast<int64_t>(std::time(nullptr)) + gHttpClockOffsetSec;
}

std::string StorageManager::iso8601UtcFromLocalEpoch(int64_t epochSeconds) {
    return formatUtcEpoch(epochSeconds + gHttpClockOffsetSec);
}

std::string StorageManager::currentIso8601Utc(int64_t deltaSeconds) {
    return iso8601UtcFromLocalEpoch(static_cast<int64_t>(std::time(nullptr)) + deltaSeconds);
}

std::string StorageManager::fileMtimeIso8601Utc(const std::string& path) {
    struct stat st{};
    if (stat(path.c_str(), &st) != 0 || st.st_mtime <= 0) return "";
    return iso8601UtcFromLocalEpoch(st.st_mtime);
}

std::string StorageManager::generateDeviceUuid() {
    uint64_t t = static_cast<uint64_t>(std::time(nullptr));
    uint64_t r = static_cast<uint64_t>(std::rand()) ^ (t << 17);
    std::string seed = "rommulus-psp-" + std::to_string(t) + "-" + std::to_string(r);
    std::string h = Md5Hasher::hashHex(seed);
    if (h.size() < 32) return "00000000-0000-4000-8000-000000000000";
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-4" + h.substr(13, 3) + "-8" + h.substr(17, 3) + "-" + h.substr(20, 12);
}

} // namespace rommpsp
