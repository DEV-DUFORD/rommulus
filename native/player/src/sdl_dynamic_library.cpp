// sdl_dynamic_library.cpp — OS dynamic-loader implementation of the
// engine's DynamicLibrary seam (POSIX dlopen on Linux/macOS, Win32
// LoadLibraryW on Windows).
#include "native/player/sdl_dynamic_library.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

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

std::string formatWin32Error(DWORD code) {
    if (code == 0) return "unknown Win32 loader failure";
    char* buffer = nullptr;
    const DWORD length = FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPSTR>(&buffer), 0, nullptr);
    std::string message;
    if (length > 0 && buffer != nullptr) {
        message.assign(buffer, length);
        while (!message.empty() &&
               (message.back() == '\r' || message.back() == '\n' || message.back() == ' ')) {
            message.pop_back();
        }
    } else {
        message = "Win32 error " + std::to_string(code);
    }
    if (buffer != nullptr) LocalFree(buffer);
    return message;
}

}  // namespace

namespace romm::player {

bool SdlDynamicLibrary::open(const std::string& path) {
    const std::wstring wide = utf8ToWide(path);
    if (wide.empty()) {
        lastError_ = "empty or invalid UTF-8 library path";
        return false;
    }
    HMODULE module = LoadLibraryExW(
        wide.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (module == nullptr) {
        // Fallback for relative or unusual paths where LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR
        // is rejected by Windows.
        module = LoadLibraryW(wide.c_str());
    }
    if (module == nullptr) {
        lastError_ = formatWin32Error(GetLastError());
        return false;
    }
    handle_ = reinterpret_cast<void*>(module);
    lastError_.clear();
    return true;
}

std::optional<void*> SdlDynamicLibrary::resolve(const std::string& symbol) {
    if (handle_ == nullptr) {
        return std::nullopt;
    }
    FARPROC proc = GetProcAddress(reinterpret_cast<HMODULE>(handle_), symbol.c_str());
    if (proc == nullptr) {
        lastError_ = formatWin32Error(GetLastError());
        return std::nullopt;
    }
    return reinterpret_cast<void*>(proc);
}

void SdlDynamicLibrary::close() {
    if (handle_ != nullptr) {
        FreeLibrary(reinterpret_cast<HMODULE>(handle_));
        handle_ = nullptr;
    }
}

std::string SdlDynamicLibrary::lastError() const {
    return lastError_;
}

}  // namespace romm::player

#else

#include <dlfcn.h>

namespace romm::player {

bool SdlDynamicLibrary::open(const std::string& path) {
    // Clear any stale error from a previous operation before we start, so
    // a failure here is attributed to this open() and not to history.
    dlerror();
    handle_ = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle_ == nullptr) {
        // Capture ONCE: dlerror() returns the pending error and clears it.
        const char* error = dlerror();
        lastError_ = error != nullptr ? error : "unknown dlopen failure";
        return false;
    }
    lastError_.clear();
    return true;
}

std::optional<void*> SdlDynamicLibrary::resolve(const std::string& symbol) {
    if (handle_ == nullptr) {
        return std::nullopt;
    }
    // dlsym may legitimately return nullptr for a missing symbol, and
    // nullptr is also its error indicator — the documented disambiguation
    // is to clear dlerror() first and re-check after the lookup.
    dlerror();
    void* address = dlsym(handle_, symbol.c_str());
    const char* error = dlerror();
    if (address == nullptr && error != nullptr) {
        // Capture ONCE (see class comment); a missing symbol is not fatal
        // to the handle, only to this lookup.
        lastError_ = error;
        return std::nullopt;
    }
    return address;
}

void SdlDynamicLibrary::close() {
    if (handle_ != nullptr) {
        dlclose(handle_);
        handle_ = nullptr;
    }
}

std::string SdlDynamicLibrary::lastError() const {
    // Returns the string captured by the most recent failed operation.
    // Never calls dlerror() here: by the time the caller asks, the pending
    // error has long since been consumed, and re-reading would return an
    // empty or unrelated message.
    return lastError_;
}

}  // namespace romm::player

#endif
