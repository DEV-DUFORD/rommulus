#include "romm3ds/storage.hpp"
#include "romm3ds/core_manifest.hpp"
#include "romm3ds/crypto_utils.hpp"
#include <nlohmann/json.hpp>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <mutex>
#include <random>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __3DS__
extern "C" {
#include <3ds/result.h>
#include <3ds/archive.h>
}
#endif

namespace romm3ds {

namespace {
using json = nlohmann::json;

std::string joinPath(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (a.back() == '/') return a + b;
    return a + "/" + b;
}

// libctru's sdmc stat() zeroes struct stat and never populates st_mtime;
// archive_getmtime() queries FSUSER_ControlArchive(ARCHIVE_ACTION_GET_TIMESTAMP)
// and returns Unix-epoch seconds in the same 3DS RTC clock domain as time(nullptr).
int64_t readFileMtimeEpoch(const std::string& path) {
#ifdef __3DS__
    u64 mtime = 0;
    if (R_SUCCEEDED(archive_getmtime(path.c_str(), &mtime)) && mtime > 0) {
        return static_cast<int64_t>(mtime);
    }
#endif
    struct stat st{};
    if (stat(path.c_str(), &st) == 0 && st.st_mtime > 0) {
        return static_cast<int64_t>(st.st_mtime);
    }
    return 0;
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
    ok &= mkdirRecursive(joinPath(baseDir_, "cache/roms"));
    ok &= mkdirRecursive(joinPath(baseDir_, "saves"));
    ok &= mkdirRecursive(joinPath(baseDir_, "states"));
    ok &= mkdirRecursive(biosDir());
    ok &= mkdirRecursive(tmpDir());
    ok &= mkdirRecursive(joinPath(baseDir_, "backups"));
    return ok;
}

std::string StorageManager::configPath() const { return joinPath(baseDir_, "config.json"); }
std::string StorageManager::cachedRomsIndexPath() const { return joinPath(baseDir_, "cached_roms.json"); }
std::string StorageManager::saveReplicasIndexPath() const { return joinPath(baseDir_, "save_replicas.json"); }
std::string StorageManager::coverCacheDir() const { return joinPath(baseDir_, "cache/covers"); }
std::string StorageManager::coverCachePath(const std::string& url) const {
    return joinPath(coverCacheDir(), Md5Hasher::hashHex(url) + ".img");
}
std::string StorageManager::romCacheDir(int64_t romId) const {
    return joinPath(baseDir_, "cache/roms/" + std::to_string(romId));
}
std::string StorageManager::saveDir(int64_t romId) const {
    return joinPath(baseDir_, "saves/" + std::to_string(romId));
}
std::string StorageManager::savePath(int64_t romId, const std::string& slot) const {
    std::string cleanSlot = sanitizeFileName(slot.empty() ? "autosave" : slot);
    return joinPath(saveDir(romId), cleanSlot + ".sav");
}
std::string StorageManager::statePath(int64_t romId, int stateSlot) const {
    return joinPath(baseDir_, "states/" + std::to_string(romId) + "/slot" + std::to_string(stateSlot) + ".state");
}
std::string StorageManager::biosDir() const { return joinPath(baseDir_, "bios"); }
std::string StorageManager::biosFilePath(const std::string& fileName) const {
    return joinPath(biosDir(), sanitizeFileName(fileName));
}
std::string StorageManager::tmpDir() const { return joinPath(baseDir_, "tmp"); }
std::string StorageManager::backupDir(int64_t romId) const {
    return joinPath(baseDir_, "backups/" + std::to_string(romId));
}

AppSettings StorageManager::loadSettings() const {
    AppSettings s;
    std::string text;
    json doc;
    bool parsed = false;
    // Try primary config.json, then recover from .bak or .tmp if sudden power loss (dead battery!) interrupted a write!
    const std::string candidates[3] = {configPath(), configPath() + ".bak", configPath() + ".tmp"};
    for (const auto& p : candidates) {
        if (readFileText(p, text)) {
            auto j = json::parse(text, nullptr, false);
            if (!j.is_discarded() && j.is_object()) {
                doc = std::move(j);
                parsed = true;
                if (p != configPath()) {
                    writeFileAtomic(configPath(), text);
                }
                break;
            }
        }
    }
    if (!parsed) {
        s.clientDeviceIdentifier = generateDeviceUuid();
        return s;
    }

    auto getStr = [&](const char* k, const std::string& def = "") -> std::string {
        return (doc.contains(k) && doc[k].is_string()) ? doc[k].get<std::string>() : def;
    };
    auto getBool = [&](const char* k, bool def = false) -> bool {
        return (doc.contains(k) && doc[k].is_boolean()) ? doc[k].get<bool>() : def;
    };

    s.serverOrigin = getStr("serverOrigin");
    s.username = getStr("username");
    s.bearerToken = getStr("bearerToken");
    s.sessionCookie = getStr("sessionCookie");
    s.deviceId = getStr("deviceId");
    s.clientDeviceIdentifier = getStr("clientDeviceIdentifier");
    if (s.clientDeviceIdentifier.empty()) s.clientDeviceIdentifier = generateDeviceUuid();
    s.serverVersion = getStr("serverVersion");
    s.isAdmin = getBool("isAdmin", false);
    s.allowInsecureTls = getBool("allowInsecureTls", false);
    s.autoSyncSaves = getBool("autoSyncSaves", true);
    s.azaharCompat3dsSaves = getBool("azaharCompat3dsSaves", false);
    s.preferGpspOnNew3ds = getBool("preferGpspOnNew3ds", true);
    s.preferSnes9x2002OnNew3ds = getBool("preferSnes9x2002OnNew3ds", true);
    s.showUnsupportedSystems = getBool("showUnsupportedSystems", true);
    s.ndsRomsDir = getStr("ndsRomsDir", "sdmc:/roms/nds");
    s.ndsSavesDir = getStr("ndsSavesDir", "sdmc:/roms/nds/saves");
    s.theme = themeFromStorage(getStr("theme", "RomMulus"));

    if (doc.contains("video") && doc["video"].is_object()) {
        const auto& v = doc["video"];
        auto vBool = [&](const char* k, bool def) {
            return (v.contains(k) && v[k].is_boolean()) ? v[k].get<bool>() : def;
        };
        s.video.integerScaling = vBool("integerScaling", false);
        s.video.sharpFilter = vBool("sharpFilter", false);
        s.video.scanlinesEnabled = vBool("scanlinesEnabled", false);
        s.video.stretchFull = vBool("stretchFull", false);
        s.video.dimBottomScreen = vBool("dimBottomScreen", false);
        s.video.enableStereo3dUi = vBool("enableStereo3dUi", true);
    }

    if (doc.contains("controllerMappings") && doc["controllerMappings"].is_object()) {
        for (auto it = doc["controllerMappings"].begin(); it != doc["controllerMappings"].end(); ++it) {
            if (!it.value().is_object()) continue;
            const auto& m = it.value();
            auto mInt = [&](const char* k, int def) {
                return (m.contains(k) && m[k].is_number_integer()) ? m[k].get<int>() : def;
            };
            ControllerMapping cm;
            cm.mapA = mInt("A", cm.mapA);
            cm.mapB = mInt("B", cm.mapB);
            cm.mapX = mInt("X", cm.mapX);
            cm.mapY = mInt("Y", cm.mapY);
            cm.mapL = mInt("L", cm.mapL);
            cm.mapR = mInt("R", cm.mapR);
            cm.mapZL = mInt("ZL", cm.mapZL);
            cm.mapZR = mInt("ZR", cm.mapZR);
            cm.mapSelect = mInt("SELECT", cm.mapSelect);
            cm.mapStart = mInt("START", cm.mapStart);
            s.controllerMappings[it.key()] = cm;
        }
    }

    if (doc.contains("streamMappings") && doc["streamMappings"].is_object()) {
        for (auto it = doc["streamMappings"].begin(); it != doc["streamMappings"].end(); ++it) {
            if (!it.value().is_object()) continue;
            const auto& m = it.value();
            auto mInt = [&](const char* k, int def) {
                return (m.contains(k) && m[k].is_number_integer()) ? m[k].get<int>() : def;
            };
            StreamButtonMapping sm = StreamButtonMapping::defaultForPlatform(it.key());
            sm.mapA = mInt("A", sm.mapA);
            sm.mapB = mInt("B", sm.mapB);
            sm.mapX = mInt("X", sm.mapX);
            sm.mapY = mInt("Y", sm.mapY);
            sm.mapL = mInt("L", sm.mapL);
            sm.mapR = mInt("R", sm.mapR);
            sm.mapZL = mInt("ZL", sm.mapZL);
            sm.mapZR = mInt("ZR", sm.mapZR);
            sm.mapSelect = mInt("SELECT", sm.mapSelect);
            sm.mapStart = mInt("START", sm.mapStart);
            s.streamMappings[it.key()] = sm;
        }
    }

    return s;
}

bool StorageManager::saveSettings(const AppSettings& s) const {
    ensureDirectories();
    json mappings = json::object();
    for (const auto& kv : s.controllerMappings) {
        const auto& cm = kv.second;
        mappings[kv.first] = {
            {"A", cm.mapA}, {"B", cm.mapB}, {"X", cm.mapX}, {"Y", cm.mapY},
            {"L", cm.mapL}, {"R", cm.mapR}, {"ZL", cm.mapZL}, {"ZR", cm.mapZR},
            {"SELECT", cm.mapSelect}, {"START", cm.mapStart}
        };
    }
    json sMappings = json::object();
    for (const auto& kv : s.streamMappings) {
        const auto& sm = kv.second;
        sMappings[kv.first] = {
            {"A", sm.mapA}, {"B", sm.mapB}, {"X", sm.mapX}, {"Y", sm.mapY},
            {"L", sm.mapL}, {"R", sm.mapR}, {"ZL", sm.mapZL}, {"ZR", sm.mapZR},
            {"SELECT", sm.mapSelect}, {"START", sm.mapStart}
        };
    }

    json doc = {
        {"serverOrigin", s.serverOrigin},
        {"username", s.username},
        {"bearerToken", s.bearerToken},
        {"sessionCookie", s.sessionCookie},
        {"deviceId", s.deviceId},
        {"clientDeviceIdentifier", s.clientDeviceIdentifier.empty() ? generateDeviceUuid() : s.clientDeviceIdentifier},
        {"serverVersion", s.serverVersion},
        {"isAdmin", s.isAdmin},
        {"allowInsecureTls", s.allowInsecureTls},
        {"autoSyncSaves", s.autoSyncSaves},
        {"azaharCompat3dsSaves", s.azaharCompat3dsSaves},
        {"preferGpspOnNew3ds", s.preferGpspOnNew3ds},
        {"preferSnes9x2002OnNew3ds", s.preferSnes9x2002OnNew3ds},
        {"showUnsupportedSystems", s.showUnsupportedSystems},
        {"ndsRomsDir", s.ndsRomsDir},
        {"ndsSavesDir", s.ndsSavesDir},
        {"theme", themeStorageKey(s.theme)},
        {"video", {
            {"integerScaling", s.video.integerScaling},
            {"sharpFilter", s.video.sharpFilter},
            {"scanlinesEnabled", s.video.scanlinesEnabled},
            {"stretchFull", s.video.stretchFull},
            {"dimBottomScreen", s.video.dimBottomScreen},
            {"enableStereo3dUi", s.video.enableStereo3dUi}
        }},
        {"controllerMappings", mappings},
        {"streamMappings", sMappings}
    };
    std::string serialized = doc.dump(2);
    // Keep a durable .bak copy before replacing config.json so sudden battery loss never wipes login!
    std::string existing;
    if (readFileText(configPath(), existing) && !existing.empty()) {
        writeFileAtomic(configPath() + ".bak", existing);
    }
    return writeFileAtomic(configPath(), serialized);
}

std::vector<CachedRomRecord> StorageManager::loadCachedRoms() const {
    std::vector<CachedRomRecord> out;
    std::string text;
    if (!readFileText(cachedRomsIndexPath(), text)) return out;
    auto doc = json::parse(text, nullptr, false);
    if (doc.is_discarded() || !doc.is_array()) return out;
    for (const auto& item : doc) {
        if (!item.is_object()) continue;
        try {
            auto jStr = [&](const char* k) -> std::string {
                return (item.contains(k) && item[k].is_string()) ? item[k].get<std::string>() : "";
            };
            auto jI64 = [&](const char* k) -> int64_t {
                return (item.contains(k) && item[k].is_number_integer()) ? item[k].get<int64_t>() : 0;
            };
            auto jBool = [&](const char* k) -> bool {
                return (item.contains(k) && item[k].is_boolean()) ? item[k].get<bool>() : false;
            };
            CachedRomRecord r;
            r.romId = jI64("romId");
            r.title = jStr("title");
            r.fsName = jStr("fsName");
            r.platformSlug = jStr("platformSlug");
            r.platformDisplayName = jStr("platformDisplayName");
            r.localPath = jStr("localPath");
            r.coverPath = jStr("coverPath");
            r.fileSizeBytes = jI64("fileSizeBytes");
            r.cachedAtEpoch = jI64("cachedAtEpoch");
            r.isInstalled3ds = jBool("isInstalled3ds");
            r.isInstalledNds = jBool("isInstalledNds");
            r.titleId = jStr("titleId");
            if (r.romId > 0) out.push_back(std::move(r));
        } catch (const json::exception&) {
            continue;
        }
    }
    return out;
}

bool StorageManager::upsertCachedRom(const CachedRomRecord& record) const {
    ensureDirectories();
    auto list = loadCachedRoms();
    bool replaced = false;
    for (auto& r : list) {
        if (r.romId == record.romId) {
            r = record;
            replaced = true;
            break;
        }
    }
    if (!replaced) list.push_back(record);

    json arr = json::array();
    for (const auto& r : list) {
        arr.push_back({
            {"romId", r.romId},
            {"title", r.title},
            {"fsName", r.fsName},
            {"platformSlug", r.platformSlug},
            {"platformDisplayName", r.platformDisplayName},
            {"localPath", r.localPath},
            {"coverPath", r.coverPath},
            {"fileSizeBytes", r.fileSizeBytes},
            {"cachedAtEpoch", r.cachedAtEpoch},
            {"isInstalled3ds", r.isInstalled3ds},
            {"isInstalledNds", r.isInstalledNds},
            {"titleId", r.titleId}
        });
    }
    return writeFileAtomic(cachedRomsIndexPath(), arr.dump(2));
}

bool StorageManager::removeCachedRom(int64_t romId) const {
    auto list = loadCachedRoms();
    json arr = json::array();
    for (const auto& r : list) {
        if (r.romId == romId) {
            removeDirectoryRecursive(romCacheDir(romId));
            continue;
        }
        arr.push_back({
            {"romId", r.romId},
            {"title", r.title},
            {"fsName", r.fsName},
            {"platformSlug", r.platformSlug},
            {"platformDisplayName", r.platformDisplayName},
            {"localPath", r.localPath},
            {"coverPath", r.coverPath},
            {"fileSizeBytes", r.fileSizeBytes},
            {"cachedAtEpoch", r.cachedAtEpoch},
            {"isInstalled3ds", r.isInstalled3ds},
            {"isInstalledNds", r.isInstalledNds},
            {"titleId", r.titleId}
        });
    }
    return writeFileAtomic(cachedRomsIndexPath(), arr.dump(2));
}

std::optional<CachedRomRecord> StorageManager::findCachedRom(int64_t romId) const {
    for (const auto& r : loadCachedRoms()) {
        if (r.romId == romId) return r;
    }
    return std::nullopt;
}

int64_t StorageManager::totalRomCacheBytes() const {
    int64_t total = 0;
    for (const auto& r : loadCachedRoms()) {
        if (!r.isInstalled3ds && !r.isInstalledNds) {
            total += r.fileSizeBytes;
        }
    }
    return total;
}

int64_t StorageManager::totalCoverCacheBytes() const {
    int64_t total = 0;
    const std::string dir = coverCacheDir();
    DIR* d = opendir(dir.c_str());
    if (!d) {
        cachedCoverBytes_.store(0, std::memory_order_relaxed);
        saveCoverCacheBytes();
        return 0;
    }
    while (struct dirent* ent = readdir(d)) {
        if (ent->d_name[0] == '.') continue;
        int64_t sz = fileSize(joinPath(dir, ent->d_name));
        if (sz > 0) total += sz;
    }
    closedir(d);
    cachedCoverBytes_.store(total, std::memory_order_relaxed);
    saveCoverCacheBytes();
    return total;
}

int64_t StorageManager::cachedCoverCacheBytes() const {
    int64_t v = cachedCoverBytes_.load(std::memory_order_relaxed);
    return v >= 0 ? v : 0;
}

void StorageManager::loadSavedCoverCacheBytes() const {
    std::string txt;
    if (readFileText(joinPath(baseDir_, "cover_cache_bytes.txt"), txt) && !txt.empty()) {
        char* end = nullptr;
        long long val = std::strtoll(txt.c_str(), &end, 10);
        if (end != txt.c_str() && val >= 0) {
            cachedCoverBytes_.store(static_cast<int64_t>(val), std::memory_order_relaxed);
            return;
        }
    }
    // On fresh installs (no persisted counter yet), seed to 0 if coverCacheDir is empty
    // so automatic 128 MB LRU pruning works from day one without manual Recalculate!
    DIR* d = opendir(coverCacheDir().c_str());
    if (d) {
        bool empty = true;
        while (struct dirent* ent = readdir(d)) {
            if (ent->d_name[0] != '.') { empty = false; break; }
        }
        closedir(d);
        if (empty) {
            cachedCoverBytes_.store(0, std::memory_order_relaxed);
        }
    }
}

void StorageManager::saveCoverCacheBytes() const {
    static std::mutex sCoverMetaMutex;
    std::lock_guard<std::mutex> lk(sCoverMetaMutex);
    int64_t v = cachedCoverBytes_.load(std::memory_order_relaxed);
    if (v >= 0) {
        writeFileAtomic(joinPath(baseDir_, "cover_cache_bytes.txt"), std::to_string(v));
    }
}

void StorageManager::addCoverCacheBytes(int64_t delta) const {
    int64_t cur = cachedCoverBytes_.load(std::memory_order_relaxed);
    if (cur < 0) {
        // Lazy one-time measurement if upgrading from an older install without cover_cache_bytes.txt
        totalCoverCacheBytes();
        cur = cachedCoverBytes_.load(std::memory_order_relaxed);
        if (cur < 0) return;
    }
    while (true) {
        int64_t next = cur + delta;
        if (next < 0) next = 0;
        if (cachedCoverBytes_.compare_exchange_weak(cur, next, std::memory_order_relaxed)) {
            break;
        }
    }
}

int64_t StorageManager::totalSdCacheBytes() const {
    return totalRomCacheBytes() + totalCoverCacheBytes();
}

bool StorageManager::clearCoverCache() const {
    const std::string dir = coverCacheDir();
    removeDirectoryRecursive(dir);
    mkdirRecursive(dir);
    cachedCoverBytes_.store(0, std::memory_order_relaxed);
    saveCoverCacheBytes();
    return true;
}

int64_t StorageManager::pruneCoverCacheIfNeeded(int64_t maxBytes) const {
    if (maxBytes <= 0) return 0;
    int64_t cur = cachedCoverBytes_.load(std::memory_order_relaxed);
    // Fast O(1) path: do zero SD I/O while under the cap (or if size hasn't been measured yet)
    if (cur < 0 || cur <= maxBytes) return 0;

    const std::string dir = coverCacheDir();
    DIR* d = opendir(dir.c_str());
    if (!d) return 0;

    struct CoverEntry {
        std::string path;
        int64_t size = 0;
        time_t mtime = 0;
    };
    std::vector<CoverEntry> entries;
    int64_t total = 0;
    while (struct dirent* ent = readdir(d)) {
        if (ent->d_name[0] == '.') continue;
        std::string name(ent->d_name);
        if (name == "_fetch_tmp.bin") continue;
        std::string full = joinPath(dir, name);
        struct stat st{};
        if (stat(full.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
            int64_t sz = static_cast<int64_t>(st.st_size);
            int64_t mt = readFileMtimeEpoch(full);
            total += sz;
            entries.push_back({std::move(full), sz, static_cast<time_t>(mt)});
        }
    }
    closedir(d);

    int64_t freed = 0;
    if (total > maxBytes) {
        // Evict oldest covers until down to 80% of cap to avoid repeated pruning
        int64_t target = (maxBytes * 4) / 5;
        std::sort(entries.begin(), entries.end(), [](const CoverEntry& a, const CoverEntry& b) {
            return a.mtime < b.mtime;
        });
        for (const auto& e : entries) {
            if (total <= target) break;
            if (std::remove(e.path.c_str()) == 0) {
                total -= e.size;
                freed += e.size;
            }
        }
    }
    if (total < 0) total = 0;
    cachedCoverBytes_.store(total, std::memory_order_relaxed);
    saveCoverCacheBytes();
    return freed;
}

bool StorageManager::clearRomCache() const {
    // Only remove cached retro ROMs under cache/roms; preserve saves/, states/, bios/, and installed 3DS/DS records
    auto list = loadCachedRoms();
    json kept = json::array();
    for (const auto& r : list) {
        if (r.isInstalled3ds || r.isInstalledNds) {
            kept.push_back({
                {"romId", r.romId},
                {"title", r.title},
                {"fsName", r.fsName},
                {"platformSlug", r.platformSlug},
                {"platformDisplayName", r.platformDisplayName},
                {"localPath", r.localPath},
                {"coverPath", r.coverPath},
                {"fileSizeBytes", r.fileSizeBytes},
                {"cachedAtEpoch", r.cachedAtEpoch},
                {"isInstalled3ds", r.isInstalled3ds},
                {"isInstalledNds", r.isInstalledNds},
                {"titleId", r.titleId}
            });
        } else {
            removeDirectoryRecursive(romCacheDir(r.romId));
        }
    }
    removeDirectoryRecursive(joinPath(baseDir_, "cache/roms"));
    mkdirRecursive(joinPath(baseDir_, "cache/roms"));
    return writeFileAtomic(cachedRomsIndexPath(), kept.dump(2));
}

std::vector<SaveReplicaRecord> StorageManager::loadSaveReplicas() const {
    std::vector<SaveReplicaRecord> out;
    std::string text;
    if (!readFileText(saveReplicasIndexPath(), text)) return out;
    auto doc = json::parse(text, nullptr, false);
    if (doc.is_discarded() || !doc.is_array()) return out;
    for (const auto& item : doc) {
        if (!item.is_object()) continue;
        try {
            auto jStr = [&](const char* k) -> std::string {
                return (item.contains(k) && item[k].is_string()) ? item[k].get<std::string>() : "";
            };
            auto jI64 = [&](const char* k) -> int64_t {
                return (item.contains(k) && item[k].is_number_integer()) ? item[k].get<int64_t>() : 0;
            };
            auto jBool = [&](const char* k) -> bool {
                return (item.contains(k) && item[k].is_boolean()) ? item[k].get<bool>() : false;
            };
            SaveReplicaRecord r;
            r.romId = jI64("romId");
            r.slot = jStr("slot");
            r.emulator = jStr("emulator");
            r.localPath = jStr("localPath");
            r.fileName = jStr("fileName");
            r.contentMd5 = jStr("contentMd5");
            r.fileSizeBytes = jI64("fileSizeBytes");
            r.updatedAtIso = jStr("updatedAtIso");
            r.serverSaveId = jI64("serverSaveId");
            r.serverContentHash = jStr("serverContentHash");
            r.pendingUpload = jBool("pendingUpload");
            if (r.romId > 0) out.push_back(std::move(r));
        } catch (const json::exception&) {
            continue;
        }
    }
    return out;
}

bool StorageManager::upsertSaveReplica(const SaveReplicaRecord& record) const {
    ensureDirectories();
    auto list = loadSaveReplicas();
    bool replaced = false;
    for (auto& r : list) {
        if (r.romId == record.romId && r.slot == record.slot) {
            r = record;
            replaced = true;
            break;
        }
    }
    if (!replaced) list.push_back(record);

    json arr = json::array();
    for (const auto& r : list) {
        arr.push_back({
            {"romId", r.romId},
            {"slot", r.slot},
            {"emulator", r.emulator},
            {"localPath", r.localPath},
            {"fileName", r.fileName},
            {"contentMd5", r.contentMd5},
            {"fileSizeBytes", r.fileSizeBytes},
            {"updatedAtIso", r.updatedAtIso},
            {"serverSaveId", r.serverSaveId},
            {"serverContentHash", r.serverContentHash},
            {"pendingUpload", r.pendingUpload}
        });
    }
    return writeFileAtomic(saveReplicasIndexPath(), arr.dump(2));
}

std::optional<SaveReplicaRecord> StorageManager::findSaveReplica(int64_t romId, const std::string& slot) const {
    for (const auto& r : loadSaveReplicas()) {
        if (r.romId == romId && r.slot == slot) return r;
    }
    return std::nullopt;
}

bool StorageManager::hasBiosFile(const std::string& fileName) const {
    return fileExists(biosFilePath(fileName));
}

std::vector<std::string> StorageManager::missingBiosFiles(const std::string& platformSlug) const {
    std::vector<std::string> missing;
    if (!CoreManifest::requiresBios(platformSlug)) return missing;
    const auto* core = CoreManifest::coreForPlatformSlug(platformSlug);
    if (!core || core->requiredFirmware.empty()) return missing;
    // Sega CD only needs at least one regional BIOS (U, E, or J) present rather than all three.
    if (CoreManifest::canonicalSystemSlug(platformSlug) == "segacd") {
        for (const auto& req : core->requiredFirmware) {
            if (hasBiosFile(req)) return missing;
        }
        missing.push_back(core->requiredFirmware.front());
        return missing;
    }
    for (const auto& req : core->requiredFirmware) {
        if (!hasBiosFile(req)) missing.push_back(req);
    }
    return missing;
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
    if (std::fflush(f) != 0) ok = false;
    if (::fsync(fileno(f)) != 0) {
        // Some virtual filesystems ignore fsync, only fail on actual I/O errors (EIO/ENOSPC)
        if (errno == EIO || errno == ENOSPC) ok = false;
    }
    if (std::fclose(f) != 0) ok = false;
    if (!ok) {
        std::remove(tmpPath.c_str());
        return false;
    }
    // FAT32 rename fails if destination exists: move old file to .old first so a failed
    // rename restores the previous file cleanly instead of losing both!
    std::string oldPath = path + ".old";
    bool hadOld = false;
    if (fileExists(path)) {
        std::remove(oldPath.c_str());
        if (std::rename(path.c_str(), oldPath.c_str()) == 0) {
            hadOld = true;
        } else {
            std::remove(path.c_str());
        }
    }
    if (std::rename(tmpPath.c_str(), path.c_str()) != 0) {
        if (hadOld) {
            std::rename(oldPath.c_str(), path.c_str());
        }
        std::remove(tmpPath.c_str());
        return false;
    }
    if (hadOld) {
        std::remove(oldPath.c_str());
    }
    return true;
}

bool StorageManager::writeFileAtomic(const std::string& path, const std::string& text) {
    return writeFileAtomic(path, reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

bool StorageManager::readFileBytes(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    std::streamsize sz = in.tellg();
    if (sz < 0) return false;
    in.seekg(0, std::ios::beg);
    out.resize(static_cast<size_t>(sz));
    if (sz > 0 && !in.read(reinterpret_cast<char*>(out.data()), sz)) {
        out.clear();
        return false;
    }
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
    struct stat st{};
    if (stat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) return true;

    std::string cur;
    size_t i = 0;
    // Preserve scheme prefix like "sdmc:" on 3DS
    size_t colon = dir.find(':');
    if (colon != std::string::npos) {
        cur = dir.substr(0, colon + 1);
        i = colon + 1;
    }
    if (i < dir.size() && dir[i] == '/') {
        cur.push_back('/');
        ++i;
    }
    while (i < dir.size()) {
        size_t next = dir.find('/', i);
        std::string part = (next == std::string::npos) ? dir.substr(i) : dir.substr(i, next - i);
        if (!part.empty()) {
            if (!cur.empty() && cur.back() != '/' && cur.back() != ':') cur.push_back('/');
            cur += part;
            if (stat(cur.c_str(), &st) != 0) {
                mkdir(cur.c_str(), 0755);
            }
        }
        if (next == std::string::npos) break;
        i = next + 1;
    }
    return stat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool StorageManager::removeFile(const std::string& path) {
    return std::remove(path.c_str()) == 0;
}

bool StorageManager::removeDirectoryRecursive(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return false;
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        std::string name(ent->d_name);
        if (name == "." || name == "..") continue;
        std::string child = joinPath(dir, name);
        struct stat st{};
        if (stat(child.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            removeDirectoryRecursive(child);
        } else {
            std::remove(child.c_str());
        }
    }
    closedir(d);
    return rmdir(dir.c_str()) == 0;
}

std::string StorageManager::sanitizeFileName(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (unsigned char c : name) {
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|' || c < 32) {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    while (!out.empty() && (out.front() == '.' || out.front() == ' ')) out.erase(out.begin());
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.empty()) out = "file";
    return out;
}

namespace {

std::atomic<int64_t> gServerClockOffsetSec{0};
std::atomic<bool> gHasServerClock{false};

int64_t daysFromCivil(int y, unsigned m, unsigned d) {
    y -= (m <= 2) ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

} // namespace

void StorageManager::syncClockFromHttpDate(const std::string& httpDate) {
    // Parse RFC 7231 IMF-fixdate: "Sat, 19 Dec 2026 19:48:40 GMT"
    char dow[16] = {0}, monStr[16] = {0};
    int day = 0, year = 0, hour = 0, minute = 0, second = 0;
    if (std::sscanf(httpDate.c_str(), "%15[^,], %d %15s %d %d:%d:%d",
                    dow, &day, monStr, &year, &hour, &minute, &second) != 7) {
        return;
    }
    static const char* kMonths[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    int month = 0;
    for (int i = 0; i < 12; ++i) {
        if (std::strncmp(monStr, kMonths[i], 3) == 0) {
            month = i + 1;
            break;
        }
    }
    if (month == 0 || year < 2020 || day < 1 || day > 31) return;

    int64_t serverEpoch = daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day)) * 86400LL
                        + hour * 3600LL + minute * 60LL + second;
    int64_t localEpoch = static_cast<int64_t>(std::time(nullptr));
    gServerClockOffsetSec.store(serverEpoch - localEpoch, std::memory_order_release);
    gHasServerClock.store(true, std::memory_order_release);
}

std::string StorageManager::currentIso8601Utc(int64_t deltaSeconds) {
    int64_t off = gHasServerClock.load(std::memory_order_acquire)
        ? gServerClockOffsetSec.load(std::memory_order_acquire)
        : 0;
    int64_t epoch = static_cast<int64_t>(std::time(nullptr)) + off + deltaSeconds;
    std::time_t t = static_cast<std::time_t>(epoch);
    struct tm utc{};
    gmtime_r(&t, &utc);
    char buf[80];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                  utc.tm_hour, utc.tm_min, utc.tm_sec);
    return std::string(buf);
}

std::string StorageManager::fileMtimeIso8601Utc(const std::string& path) {
    int64_t rawMtime = readFileMtimeEpoch(path);
    if (rawMtime <= 0) {
        return {};
    }
    int64_t off = gHasServerClock.load(std::memory_order_acquire)
        ? gServerClockOffsetSec.load(std::memory_order_acquire)
        : 0;
    int64_t epoch = rawMtime + off;
    std::time_t mt = static_cast<std::time_t>(epoch);
    struct tm utc{};
    gmtime_r(&mt, &utc);
    char buf[80];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                  utc.tm_hour, utc.tm_min, utc.tm_sec);
    return std::string(buf);
}

std::string StorageManager::generateDeviceUuid() {
    std::random_device rd;
    std::mt19937_64 gen(rd() ^ static_cast<uint64_t>(std::time(nullptr)));
    uint64_t a = gen();
    uint64_t b = gen();
    // Set UUID v4 variant/version bits
    a = (a & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;
    b = (b & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;
    char buf[37];
    std::snprintf(
        buf, sizeof(buf),
        "%08x-%04x-%04x-%04x-%012llx",
        static_cast<unsigned>((a >> 32) & 0xFFFFFFFFU),
        static_cast<unsigned>((a >> 16) & 0xFFFFU),
        static_cast<unsigned>(a & 0xFFFFU),
        static_cast<unsigned>((b >> 48) & 0xFFFFU),
        static_cast<unsigned long long>(b & 0xFFFFFFFFFFFFULL)
    );
    return std::string(buf);
}

} // namespace romm3ds
