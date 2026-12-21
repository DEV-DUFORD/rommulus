#pragma once

#include "romm_types.hpp"
#include <string>
#include <vector>

namespace romm3ds {

struct CoreDescriptor {
    std::string coreId;
    std::string displayName;
    std::vector<std::string> supportedSystems;
    std::vector<std::string> supportedExtensions;
    std::vector<std::string> requiredFirmware;
    std::vector<std::string> optionalFirmware;
    bool needsFullPath = false;
    bool recommendNew3ds = false;
};

class CoreManifest {
public:
    static const std::vector<CoreDescriptor>& allCores();
    static std::string canonicalSystemSlug(const std::string& rawSlug);
    static const CoreDescriptor* coreForId(const std::string& coreId);
    static const CoreDescriptor* coreForPlatformSlug(const std::string& rawSlug);
    static SystemKind classifySystem(const std::string& rawSlug);
    static bool isNintendo3DS(const std::string& rawSlug);
    static bool isNintendoDS(const std::string& rawSlug);
    static bool isNativelyEmulated(const std::string& rawSlug);
    static bool requiresBios(const std::string& rawSlug);
    static ControllerMapping defaultMappingForSystem(const std::string& rawSlug);
};

} // namespace romm3ds
