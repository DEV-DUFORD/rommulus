// Native macOS application bundle launcher (RomMulus.app/Contents/MacOS/RomMulus).
//
// Responsibilities (matching packaging/windows/rommulus_launcher.cpp and
// packaging/bin/rommulus):
//   1. Resolve Contents/ relative to the Mach-O executable via _NSGetExecutablePath.
//   2. Seed bundled Contents/app/cores/lib*_core.dylib into
//      ~/Library/Application Support/RomMulus/data/cores unless ROMMULUS_NO_CORE_SEED=1.
//   3. Prepend Contents/MacOS to PATH so rommulus_player is discoverable.
//   4. Exec Contents/runtime/bin/java with macOS Dock/AppKit flags and
//      com.romm.desktop.MainKt, passing through any CLI arguments.
#include <mach-o/dyld.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::string getEnv(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
}

std::string homeDirectory() {
    const std::string home = getEnv("HOME");
    if (!home.empty()) return home;
    const struct passwd* entry = getpwuid(getuid());
    if (entry != nullptr && entry->pw_dir != nullptr) return entry->pw_dir;
    return ".";
}

fs::path currentExecutablePath() {
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size == 0) return fs::path();
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return fs::path();
    std::error_code ec;
    const fs::path canonical = fs::canonical(fs::path(buf.c_str()), ec);
    return ec ? fs::path(buf.c_str()) : canonical;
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

void seedBundledCores(const fs::path& contentsDir) {
    if (getEnv("ROMMULUS_NO_CORE_SEED") == "1") return;
    const fs::path coresSrc = contentsDir / "app" / "cores";
    std::error_code ec;
    if (!fs::is_directory(coresSrc, ec) || ec) return;

    const fs::path dataDir =
        fs::path(homeDirectory()) / "Library" / "Application Support" / "RomMulus" / "data";
    const fs::path coresDest = dataDir / "cores";
    fs::create_directories(coresDest, ec);
    if (ec) return;
    ::chmod(dataDir.c_str(), 0700);
    ::chmod(coresDest.c_str(), 0700);

    for (const auto& entry : fs::directory_iterator(coresSrc, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec) || ec) continue;
        const fs::path src = entry.path();
        if (src.extension() != ".dylib") continue;
        const fs::path dst = coresDest / src.filename();
        if (!filesIdentical(src, dst)) {
            std::error_code copyEc;
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing, copyEc);
        }
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    const fs::path exePath = currentExecutablePath();
    if (exePath.empty()) {
        std::fprintf(stderr, "RomMulus: failed to resolve executable path.\n");
        return 3;
    }

    // Expected layout: RomMulus.app/Contents/MacOS/RomMulus
    const fs::path macOsDir = exePath.parent_path();
    const fs::path contentsDir = macOsDir.parent_path();
    const fs::path javaBin = contentsDir / "runtime" / "bin" / "java";
    const fs::path appJar = contentsDir / "app" / "app.jar";
    const fs::path libDir = contentsDir / "app" / "lib";
    const fs::path iconFile = contentsDir / "Resources" / "rommulus.icns";

    std::error_code ec;
    if (!fs::is_regular_file(javaBin, ec) || !fs::is_regular_file(appJar, ec)) {
        std::fprintf(
            stderr,
            "RomMulus: incomplete bundle under %s (missing runtime/bin/java or app/app.jar).\n",
            contentsDir.c_str());
        return 3;
    }

    seedBundledCores(contentsDir);

    // Prepend Contents/MacOS to PATH so ProcessBuilderPlayerLauncher finds rommulus_player.
    const std::string currentPath = getEnv("PATH");
    const std::string newPath =
        currentPath.empty() ? macOsDir.string() : (macOsDir.string() + ":" + currentPath);
    ::setenv("PATH", newPath.c_str(), 1);

    const std::string classpath = appJar.string() + ":" + (libDir / "*").string();
    std::vector<std::string> args;
    args.push_back(javaBin.string());
    args.push_back("-Xdock:name=RomMulus");
    if (fs::is_regular_file(iconFile, ec)) {
        args.push_back("-Xdock:icon=" + iconFile.string());
    }
    args.push_back("-Dapple.awt.application.name=RomMulus");
    args.push_back("-Dapple.awt.application.appearance=NSAppearanceNameDarkAqua");
    args.push_back("-cp");
    args.push_back(classpath);
    args.push_back("com.romm.desktop.MainKt");
    for (int i = 1; i < argc; ++i) {
        // macOS Finder/LaunchServices passes `-psn_0_...` to launched app bundles; skip it.
        if (std::strncmp(argv[i], "-psn_", 5) == 0) continue;
        args.emplace_back(argv[i]);
    }

    std::vector<char*> execArgs;
    execArgs.reserve(args.size() + 1);
    for (auto& s : args) execArgs.push_back(s.data());
    execArgs.push_back(nullptr);

    ::execv(javaBin.c_str(), execArgs.data());
    std::fprintf(stderr, "RomMulus: execv(%s) failed: %s\n", javaBin.c_str(), std::strerror(errno));
    return 127;
}
