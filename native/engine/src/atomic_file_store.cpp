#include "atomic_file_store.h"

#include <native/engine/LogSink.h>

#include <cstdio>
#include <cerrno>
#include <cstdarg>
#include <cstring>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <unistd.h>
#include <sys/stat.h>
#endif

#define LOG_TAG "romm_atomic_file_store"

namespace {

// Formats printf-style arguments for the platform-neutral engine log sink
// (LINUX_X64.md section 14, Phase 7 Wave 1).
std::string formatLog(const char* format, ...) {
    va_list args;
    va_start(args, format);
    const int len = std::vsnprintf(nullptr, 0, format, args);
    va_end(args);
    if (len < 0) return std::string();
    std::string message(static_cast<std::size_t>(len), '\0');
    va_start(args, format);
    std::vsnprintf(message.data(), static_cast<std::size_t>(len) + 1, format, args);
    va_end(args);
    return message;
}

}  // namespace

#define LOGE(...) \
    romm::log::sink().log(romm::log::Severity::Error, LOG_TAG, formatLog(__VA_ARGS__))

#ifdef _WIN32
namespace {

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

FILE* openFileUtf8(const std::string& path, const wchar_t* mode) {
    const std::wstring wide = utf8ToWide(path);
    if (wide.empty()) return nullptr;
    return _wfopen(wide.c_str(), mode);
}

void removeFileUtf8(const std::string& path) {
    const std::wstring wide = utf8ToWide(path);
    if (!wide.empty()) DeleteFileW(wide.c_str());
}

}  // namespace
#endif

namespace romm {

bool atomicWriteFile(const std::string& path, const void* data, size_t size) {
    std::string tmpPath = path + ".tmp";

#ifdef _WIN32
    FILE* f = openFileUtf8(tmpPath, L"wb");
#else
    FILE* f = fopen(tmpPath.c_str(), "wb");
#endif
    if (f == nullptr) {
        LOGE("atomicWriteFile: fopen(%s) failed: %s", tmpPath.c_str(), strerror(errno));
        return false;
    }

    size_t written = fwrite(data, 1, size, f);
    if (written != size) {
        LOGE("atomicWriteFile: fwrite short write (%zu of %zu)", written, size);
        fclose(f);
#ifdef _WIN32
        removeFileUtf8(tmpPath);
#else
        remove(tmpPath.c_str());
#endif
        return false;
    }

    if (fflush(f) != 0) {
        LOGE("atomicWriteFile: fflush failed: %s", strerror(errno));
        fclose(f);
#ifdef _WIN32
        removeFileUtf8(tmpPath);
#else
        remove(tmpPath.c_str());
#endif
        return false;
    }

    // fsync the temp file's contents before rename, so a crash between these
    // two steps never leaves a renamed-but-not-durable file.
#ifdef _WIN32
    if (_commit(_fileno(f)) != 0) {
        LOGE("atomicWriteFile: _commit failed: %s", strerror(errno));
        fclose(f);
        removeFileUtf8(tmpPath);
        return false;
    }
#else
    if (fsync(fileno(f)) != 0) {
        LOGE("atomicWriteFile: fsync failed: %s", strerror(errno));
        fclose(f);
        remove(tmpPath.c_str());
        return false;
    }
#endif

    if (fclose(f) != 0) {
        LOGE("atomicWriteFile: fclose failed: %s", strerror(errno));
#ifdef _WIN32
        removeFileUtf8(tmpPath);
#else
        remove(tmpPath.c_str());
#endif
        return false;
    }

#ifdef _WIN32
    const std::wstring wideTmp = utf8ToWide(tmpPath);
    const std::wstring wideDst = utf8ToWide(path);
    if (!MoveFileExW(wideTmp.c_str(), wideDst.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        LOGE("atomicWriteFile: MoveFileExW(%s -> %s) failed: win32=%lu",
             tmpPath.c_str(), path.c_str(), static_cast<unsigned long>(GetLastError()));
        removeFileUtf8(tmpPath);
        return false;
    }
#else
    if (rename(tmpPath.c_str(), path.c_str()) != 0) {
        LOGE("atomicWriteFile: rename(%s -> %s) failed: %s", tmpPath.c_str(), path.c_str(),
             strerror(errno));
        remove(tmpPath.c_str());
        return false;
    }
#endif

    return true;
}

bool readFileExact(const std::string& path, void* data, size_t size) {
#ifdef _WIN32
    FILE* f = openFileUtf8(path, L"rb");
#else
    FILE* f = fopen(path.c_str(), "rb");
#endif
    if (f == nullptr) {
        return false;  // not an error — "no existing save" is a normal, common case
    }

#ifdef _WIN32
    struct _stat64 st {};
    if (_fstat64(_fileno(f), &st) != 0 || static_cast<size_t>(st.st_size) != size) {
#else
    struct stat st {};
    if (fstat(fileno(f), &st) != 0 || static_cast<size_t>(st.st_size) != size) {
#endif
        LOGE("readFileExact: %s size mismatch (expected %zu, got %lld)", path.c_str(), size,
             static_cast<long long>(st.st_size));
        fclose(f);
        return false;
    }

    size_t readBytes = fread(data, 1, size, f);
    fclose(f);

    if (readBytes != size) {
        LOGE("readFileExact: short read (%zu of %zu) from %s", readBytes, size, path.c_str());
        return false;
    }

    return true;
}

bool readWholeFile(const std::string& path, std::vector<uint8_t>& out) {
#ifdef _WIN32
    FILE* f = openFileUtf8(path, L"rb");
#else
    FILE* f = fopen(path.c_str(), "rb");
#endif
    if (f == nullptr) {
        LOGE("readWholeFile: fopen(%s) failed: %s", path.c_str(), strerror(errno));
        return false;
    }

#ifdef _WIN32
    struct _stat64 st {};
    if (_fstat64(_fileno(f), &st) != 0 || st.st_size < 0) {
#else
    struct stat st {};
    if (fstat(fileno(f), &st) != 0 || st.st_size < 0) {
#endif
        LOGE("readWholeFile: fstat(%s) failed: %s", path.c_str(), strerror(errno));
        fclose(f);
        return false;
    }

    out.assign(static_cast<size_t>(st.st_size), 0);
    size_t readBytes = out.empty() ? 0 : fread(out.data(), 1, out.size(), f);
    fclose(f);

    if (readBytes != out.size()) {
        LOGE("readWholeFile: short read (%zu of %zu) from %s", readBytes, out.size(), path.c_str());
        out.clear();
        return false;
    }

    return true;
}

}  // namespace romm
