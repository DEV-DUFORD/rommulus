// Native Windows GUI launcher (RomMulus.exe).
//
// Embedded with packaging/windows/rommulus.ico so Windows Explorer, Start Menu
// shortcuts, Desktop shortcuts, and taskbar pinning display the RomMulus icon
// with zero console window flash.
//
// Responsibilities (matching packaging/bin/rommulus.cmd):
//   1. Resolve APP_ROOT relative to RomMulus.exe (root or bin\ subdirectory).
//   2. Seed bundled lib\rommulus\cores\*.dll into %LOCALAPPDATA%\RomMulus\data\cores
//      unless ROMMULUS_NO_CORE_SEED=1.
//   3. Prepend APP_ROOT\bin to PATH so rommulus_player.exe is discoverable.
//   4. Launch lib\runtime\bin\javaw.exe (or java.exe if ROMMULUS_CONSOLE=1)
//      with com.romm.desktop.MainKt and pass through any CLI arguments.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <shobjidl.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::wstring getEnv(const wchar_t* name) {
    DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0) return L"";
    std::wstring value(needed, L'\0');
    DWORD written = GetEnvironmentVariableW(name, value.data(), needed);
    if (written == 0) return L"";
    value.resize(written);
    return value;
}

fs::path currentExePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return fs::path();
        if (len < buf.size()) {
            buf.resize(len);
            return fs::path(buf);
        }
        buf.resize(buf.size() * 2);
    }
}

bool filesIdentical(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (!fs::is_regular_file(b, ec) || ec) return false;
    if (fs::file_size(a, ec) != fs::file_size(b, ec) || ec) return false;
    std::ifstream fa(a, std::ios::binary);
    std::ifstream fb(b, std::ios::binary);
    if (!fa || !fb) return false;
    std::vector<char> ba(64 * 1024);
    std::vector<char> bb(64 * 1024);
    while (fa && fb) {
        fa.read(ba.data(), static_cast<std::streamsize>(ba.size()));
        fb.read(bb.data(), static_cast<std::streamsize>(bb.size()));
        const std::streamsize ra = fa.gcount();
        const std::streamsize rb = fb.gcount();
        if (ra != rb) return false;
        if (ra > 0 && std::memcmp(ba.data(), bb.data(), static_cast<size_t>(ra)) != 0) {
            return false;
        }
    }
    return true;
}

void seedBundledCores(const fs::path& appRoot) {
    if (getEnv(L"ROMMULUS_NO_CORE_SEED") == L"1") return;
    const fs::path coresSrc = appRoot / L"lib" / L"rommulus" / L"cores";
    std::error_code ec;
    if (!fs::is_directory(coresSrc, ec) || ec) return;

    std::wstring localAppData = getEnv(L"LOCALAPPDATA");
    if (localAppData.empty()) {
        const std::wstring profile = getEnv(L"USERPROFILE");
        if (profile.empty()) return;
        localAppData = (fs::path(profile) / L"AppData" / L"Local").wstring();
    }
    const fs::path coresDest = fs::path(localAppData) / L"RomMulus" / L"data" / L"cores";
    fs::create_directories(coresDest, ec);
    if (ec) return;

    for (const auto& entry : fs::directory_iterator(coresSrc, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec) || ec) continue;
        const fs::path src = entry.path();
        if (src.extension() != L".dll" && src.extension() != L".DLL") continue;
        const fs::path dst = coresDest / src.filename();
        if (!filesIdentical(src, dst)) {
            std::error_code copyEc;
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing, copyEc);
        }
    }
}

std::wstring quoteArg(const std::wstring& arg) {
    if (arg.empty()) return L"\"\"";
    if (arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    size_t backslashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            ++backslashes;
        } else if (c == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            out.append(backslashes, L'\\');
            out.push_back(c);
            backslashes = 0;
        }
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

void showError(const std::wstring& message) {
    MessageBoxW(nullptr, message.c_str(), L"RomMulus", MB_OK | MB_ICONERROR);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetCurrentProcessExplicitAppUserModelID(L"com.devduford.rommulus");

    const fs::path exePath = currentExePath();
    if (exePath.empty()) {
        showError(L"Could not determine the RomMulus installation directory.");
        return 3;
    }

    fs::path appRoot = exePath.parent_path();
    std::error_code ec;
    if (!fs::is_regular_file(appRoot / L"lib" / L"rommulus" / L"app.jar", ec)) {
        // Also support running from <APP_ROOT>\bin\RomMulus.exe.
        const fs::path parent = appRoot.parent_path();
        if (fs::is_regular_file(parent / L"lib" / L"rommulus" / L"app.jar", ec)) {
            appRoot = parent;
        } else {
            showError(L"RomMulus installation is incomplete: missing lib\\rommulus\\app.jar.");
            return 3;
        }
    }

    const fs::path binDir = appRoot / L"bin";
    if (!fs::is_regular_file(binDir / L"rommulus_player.exe", ec)) {
        showError(L"RomMulus installation is incomplete: missing bin\\rommulus_player.exe.");
        return 3;
    }

    const bool consoleMode = getEnv(L"ROMMULUS_CONSOLE") == L"1";
    const std::wstring javaName = consoleMode ? L"java.exe" : L"javaw.exe";
    fs::path javaExe = appRoot / L"lib" / L"runtime" / L"bin" / javaName;
    if (!fs::is_regular_file(javaExe, ec)) {
        javaExe = appRoot / L"lib" / L"runtime" / L"bin" / L"java.exe";
    }
    if (!fs::is_regular_file(javaExe, ec)) {
        const std::wstring javaHome = getEnv(L"JAVA_HOME");
        if (!javaHome.empty()) {
            const fs::path candidate = fs::path(javaHome) / L"bin" / javaName;
            if (fs::is_regular_file(candidate, ec)) javaExe = candidate;
        }
    }
    if (!fs::is_regular_file(javaExe, ec)) {
        showError(L"No usable Java runtime found under lib\\runtime\\bin.");
        return 5;
    }

    seedBundledCores(appRoot);

    // Prepend <APP_ROOT>\bin to PATH so rommulus_player.exe is discovered.
    const std::wstring existingPath = getEnv(L"PATH");
    const std::wstring newPath =
        existingPath.empty() ? binDir.wstring() : (binDir.wstring() + L";" + existingPath);
    SetEnvironmentVariableW(L"PATH", newPath.c_str());

    const fs::path runtimeDir = appRoot / L"lib" / L"runtime";
    if (fs::is_directory(runtimeDir, ec)) {
        SetEnvironmentVariableW(L"JAVA_HOME", runtimeDir.wstring().c_str());
    }

    const std::wstring classpath =
        (appRoot / L"lib" / L"rommulus" / L"app.jar").wstring() + L";" +
        (appRoot / L"lib" / L"rommulus" / L"lib" / L"*").wstring();

    std::wstring cmdLine =
        quoteArg(javaExe.wstring()) +
        L" -cp " + quoteArg(classpath) +
        L" com.romm.desktop.MainKt";

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv != nullptr) {
        for (int i = 1; i < argc; ++i) {
            cmdLine += L" ";
            cmdLine += quoteArg(argv[i]);
        }
        LocalFree(argv);
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');

    const DWORD flags = consoleMode ? 0 : CREATE_NO_WINDOW;
    if (!CreateProcessW(
            javaExe.c_str(), mutableCmd.data(), nullptr, nullptr, FALSE, flags,
            nullptr, appRoot.c_str(), &si, &pi)) {
        showError(L"Failed to start RomMulus JVM (Win32 error " +
                  std::to_wstring(GetLastError()) + L").");
        return 1;
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
