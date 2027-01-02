#include "rommdsi/storage.hpp"
#include "rommdsi/crypto_utils.hpp"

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

namespace rommdsi {

namespace {

using json = nlohmann::json;

int64_t gHttpClockOffsetSec = 0;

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

// Type-safe JSON accessors (never call nlohmann::json::value() under -DJSON_NOEXCEPTION, which calls std::abort() on type mismatch!)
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
    return coverCacheDir() + "/" + Md5Hasher::hashHex(url) + ".dtex";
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

    auto str = [&](const char* k, const std::string& def = "") -> std::string {
        return (doc.contains(k) && doc[k].is_string()) ? doc[k].get<std::string>() : def;
    };
    auto bl = [&](const char* k, bool def) -> bool {
        return (doc.contains(k) && doc[k].is_boolean()) ? doc[k].get<bool>() : def;
    };

    s.serverOrigin = str("server_origin");
    s.username = str("username");
    s.bearerToken = str("bearer_token");
    s.sessionCookie = str("session_cookie");
    s.deviceId = str("device_id");
    s.clientDeviceIdentifier = str("client_device_identifier");
    if (s.clientDeviceIdentifier.empty()) s.clientDeviceIdentifier = generateDeviceUuid();
    s.serverVersion = str("server_version");
    s.isAdmin = bl("is_admin", false);
    s.allowInsecureTls = bl("allow_insecure_tls", false);
    s.autoSyncSaves = bl("auto_sync_saves", true);
    s.showStreamableGames = bl("show_streamable_games", true);
    s.showUnsupportedSystems = bl("show_unsupported_systems", false);
    s.ndsBoostCpu = bl("nds_boost_cpu", true);
    s.ndsBoostVram = bl("nds_boost_vram", true);
    s.preferPicoDriveForMd = bl("prefer_picodrive_md", false);
    s.streamHudMode = std::clamp(static_cast<int>(jInt64(doc, "stream_hud_mode", 0)), 0, 2);
    s.streamTouchDeck = std::clamp(static_cast<int>(jInt64(doc, "stream_touch_deck", 0)), 0, 2);
    s.streamAudioEnabled = bl("stream_audio_enabled", true);
    s.romsRootDir = str("roms_root_dir", "sd:/roms");
    s.ndsRomsDir = str("nds_roms_dir", "sd:/roms/nds");
    s.ndsSavesDir = str("nds_saves_dir", "sd:/roms/nds/saves");
    s.selfNdsPath = str("self_nds_path", "sd:/RomMulus.nds");
    s.theme = themeFromStorage(str("theme", "RomMulus"));
    return s;
}

bool StorageManager::saveSettings(const AppSettings& s) const {
    ensureDirectories();
    // Incremental key assignments avoid a large braced initializer_list on DSi's 9.6 KB DTCM stack
    json doc = json::object();
    doc["server_origin"] = s.serverOrigin;
    doc["username"] = s.username;
    doc["bearer_token"] = s.bearerToken;
    doc["session_cookie"] = s.sessionCookie;
    doc["device_id"] = s.deviceId;
    doc["client_device_identifier"] = s.clientDeviceIdentifier;
    doc["server_version"] = s.serverVersion;
    doc["is_admin"] = s.isAdmin;
    doc["allow_insecure_tls"] = s.allowInsecureTls;
    doc["auto_sync_saves"] = s.autoSyncSaves;
    doc["show_streamable_games"] = s.showStreamableGames;
    doc["show_unsupported_systems"] = s.showUnsupportedSystems;
    doc["nds_boost_cpu"] = s.ndsBoostCpu;
    doc["nds_boost_vram"] = s.ndsBoostVram;
    doc["prefer_picodrive_md"] = s.preferPicoDriveForMd;
    doc["stream_hud_mode"] = s.streamHudMode;
    doc["stream_touch_deck"] = s.streamTouchDeck;
    doc["stream_audio_enabled"] = s.streamAudioEnabled;
    doc["roms_root_dir"] = s.romsRootDir;
    doc["nds_roms_dir"] = s.ndsRomsDir;
    doc["nds_saves_dir"] = s.ndsSavesDir;
    doc["self_nds_path"] = s.selfNdsPath;
    doc["theme"] = themeStorageKey(s.theme);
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
        r.fileSizeBytes = jInt64(item, "file_size_bytes");
        r.cachedAtEpoch = jInt64(item, "cached_at_epoch");
        r.isInstalledNds = jBool(item, "is_installed_nds", false);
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
        entry["file_size_bytes"] = r.fileSizeBytes;
        entry["cached_at_epoch"] = r.cachedAtEpoch;
        entry["is_installed_nds"] = r.isInstalledNds;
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
        entry["file_size_bytes"] = r.fileSizeBytes;
        entry["cached_at_epoch"] = r.cachedAtEpoch;
        entry["is_installed_nds"] = r.isInstalledNds;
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
        std::string p = coverCacheDir() + "/" + ent->d_name;
        int64_t sz = fileSize(p);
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
    p.uploadFileName = jStr(doc, "upload_file_name");
    p.preLaunchMd5 = jStr(doc, "pre_launch_md5");
    p.preLaunchSizeBytes = jInt64(doc, "pre_launch_size_bytes");
    p.launchedAtIso = jStr(doc, "launched_at_iso");
    if (!p.active || p.romId <= 0) return std::nullopt;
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
    doc["upload_file_name"] = p.uploadFileName;
    doc["pre_launch_md5"] = p.preLaunchMd5;
    doc["pre_launch_size_bytes"] = p.preLaunchSizeBytes;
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
    std::string tmpPath = path + ".tmp";
    FILE* f = std::fopen(tmpPath.c_str(), "wb");
    if (!f) return false;
    bool ok = (len == 0) || (std::fwrite(data, 1, len, f) == len);
    if (ok && std::fflush(f) != 0) ok = false;
    if (std::fclose(f) != 0) ok = false;
    if (!ok) {
        std::remove(tmpPath.c_str());
        return false;
    }

    // Crash-safe replace on FatFs (which rejects rename() onto an existing destination):
    // move old file to .old first, rename .tmp -> path, then remove .old; restore .old on failure!
    std::string oldPath = path + ".old";
    bool hadExisting = fileExists(path);
    if (hadExisting) {
        std::remove(oldPath.c_str());
        if (std::rename(path.c_str(), oldPath.c_str()) != 0) {
            std::remove(tmpPath.c_str());
            return false;
        }
    }
    if (std::rename(tmpPath.c_str(), path.c_str()) != 0) {
        if (hadExisting) {
            std::rename(oldPath.c_str(), path.c_str());
        }
        return false;
    }
    if (hadExisting) {
        std::remove(oldPath.c_str());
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
    std::fseek(f, 0, SEEK_END);
    long len = std::ftell(f);
    if (len < 0) {
        std::fclose(f);
        return false;
    }
    std::fseek(f, 0, SEEK_SET);
    out.resize(static_cast<size_t>(len));
    size_t got = (len > 0) ? std::fread(out.data(), 1, static_cast<size_t>(len), f) : 0;
    std::fclose(f);
    if (got != static_cast<size_t>(len)) {
        out.clear();
        return false;
    }
    return true;
}

bool StorageManager::readFileText(const std::string& path, std::string& out) {
    out.clear();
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
    if (clean == "sd:" || clean == "fat:" || clean == "/") return true;

    struct stat st{};
    if (stat(clean.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) return true;

    size_t start = 0;
    size_t colon = clean.find(':');
    if (colon != std::string::npos) {
        start = colon + 1;
        if (start < clean.size() && clean[start] == '/') ++start;
    } else if (!clean.empty() && clean[0] == '/') {
        start = 1;
    }

    for (size_t i = start; i <= clean.size(); ++i) {
        if (i == clean.size() || clean[i] == '/') {
            std::string sub = clean.substr(0, i);
            if (!sub.empty() && sub != "sd:" && sub != "fat:") {
                mkdir(sub.c_str(), 0777);
            }
        }
    }
    return stat(clean.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool StorageManager::removeFile(const std::string& path) {
    return std::remove(path.c_str()) == 0;
}

bool StorageManager::removeDirectoryRecursive(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return true;
    std::vector<std::string> entries;
    while (struct dirent* ent = readdir(d)) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) continue;
        entries.emplace_back(ent->d_name);
    }
    closedir(d);
    for (const auto& name : entries) {
        std::string full = dir + "/" + name;
        struct stat st{};
        if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            removeDirectoryRecursive(full);
        } else {
            std::remove(full.c_str());
        }
    }
    return rmdir(dir.c_str()) == 0;
}

std::string StorageManager::sanitizeFileName(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (unsigned char c : name) {
        if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out.empty()) out = "file";
    return out;
}

void StorageManager::syncClockFromHttpDate(const std::string& httpDate) {
    // Parse RFC 7231 HTTP-date: "Fri, 25 Dec 2026 00:19:57 GMT"
    char dow[8] = {}, monStr[8] = {};
    int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
    if (std::sscanf(httpDate.c_str(), "%3s, %d %3s %d %d:%d:%d", dow, &day, monStr, &year, &hh, &mm, &ss) == 7) {
        int mon = monthFromAbbr(monStr);
        if (mon >= 0 && year >= 2000 && day >= 1 && day <= 31) {
            int64_t days = daysFromCivil(year, static_cast<unsigned>(mon + 1), static_cast<unsigned>(day));
            int64_t serverEpoch = days * 86400LL + hh * 3600LL + mm * 60LL + ss;
            int64_t localEpoch = static_cast<int64_t>(std::time(nullptr));
            gHttpClockOffsetSec = serverEpoch - localEpoch;
        }
    }
}

std::string StorageManager::currentIso8601Utc(int64_t deltaSeconds) {
    int64_t now = static_cast<int64_t>(std::time(nullptr)) + gHttpClockOffsetSec + deltaSeconds;
    return formatUtcEpoch(now);
}

std::string StorageManager::fileMtimeIso8601Utc(const std::string& path) {
    struct stat st{};
    if (stat(path.c_str(), &st) != 0 || st.st_mtime <= 0) return {};
    int64_t adjusted = static_cast<int64_t>(st.st_mtime) + gHttpClockOffsetSec;
    return formatUtcEpoch(adjusted);
}

std::string StorageManager::generateDeviceUuid() {
    uint64_t seed = static_cast<uint64_t>(std::time(nullptr)) ^ 0x524D4C5344534901ULL;
    seed ^= static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&seed)) << 13;
    auto next64 = [&]() -> uint64_t {
        seed ^= seed >> 12;
        seed ^= seed << 25;
        seed ^= seed >> 27;
        return seed * 0x2545F4914F6CDD1DULL;
    };
    uint64_t a = next64();
    uint64_t b = next64();
    char buf[40];
    std::snprintf(
        buf, sizeof(buf),
        "%08x-%04x-4%03x-%04x-%012llx",
        static_cast<unsigned>((a >> 32) & 0xFFFFFFFFu),
        static_cast<unsigned>((a >> 16) & 0xFFFFu),
        static_cast<unsigned>(a & 0x0FFFu),
        static_cast<unsigned>(0x8000u | ((b >> 48) & 0x3FFFu)),
        static_cast<unsigned long long>(b & 0xFFFFFFFFFFFFULL)
    );
    return buf;
}

} // namespace rommdsi
