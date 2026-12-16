# Dolphin (GameCube), Linux x86_64 only.
#
# Dolphin is intentionally built as an isolated CMake project: its upstream
# build uses CMAKE_SOURCE_DIR to locate its own Externals tree, so it cannot be
# safely included with add_subdirectory() under native/player.
include(ExternalProject)

set(DOLPHIN_DIR ${ROMM_REPO_ROOT}/third_party/cores/dolphin)
if(NOT EXISTS "${DOLPHIN_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "Dolphin source is missing. Run: git submodule update --init --recursive")
endif()
if(NOT EXISTS "${DOLPHIN_DIR}/Externals/fmt/fmt/CMakeLists.txt")
    message(FATAL_ERROR
        "Dolphin dependencies are missing. Run: git submodule update --init --recursive")
endif()

set(DOLPHIN_BUILD_PARALLEL_JOBS "2" CACHE STRING
    "Parallel job count for the Dolphin libretro core build. Kept low by \
default (see BUILD_COMMAND below for why); override with \
-DDOLPHIN_BUILD_PARALLEL_JOBS=<N> on machines with more cores/RAM \
(e.g. CI runners) to speed up this step.")

set(DOLPHIN_BUILD_DIR ${CMAKE_CURRENT_BINARY_DIR}/dolphin-build)
if(WIN32)
    set(DOLPHIN_BUILT_LIB Binaries/dolphin_libretro.dll)
    set(DOLPHIN_CORE_OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/libdolphin_core.dll)
    set(DOLPHIN_EXTRA_CMAKE_ARGS
        -G Ninja
        -DENABLE_QT=OFF
        -DENABLE_TESTS=OFF
        -DENABLE_CLI_TOOL=OFF
        -DENABLE_NOGUI=OFF
        -DENABLE_ANALYTICS=OFF
        -DENABLE_AUTOUPDATE=OFF
        -DUSE_DISCORD_PRESENCE=OFF
        -DUSE_MGBA=ON
        -DUSE_RETRO_ACHIEVEMENTS=OFF
        -DENABLE_SDL=OFF
        -DENABLE_LLVM=OFF
        -DENABLE_CUBEB=OFF
        -DUSE_UPNP=OFF
        -DENCODE_FRAMEDUMPS=OFF
        -DUSE_SYSTEM_LIBS=OFF
        "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-Bstatic,--whole-archive -lwinpthread -Wl,--no-whole-archive,-Bdynamic"
    )
else()
    set(DOLPHIN_BUILT_LIB dolphin_libretro.so)
    set(DOLPHIN_CORE_OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/libdolphin_core.so)
    set(DOLPHIN_EXTRA_CMAKE_ARGS
        -DENABLE_EGL=OFF
        -DENABLE_X11=OFF
        -DUSE_SYSTEM_LIBS=AUTO
    )
endif()
set(DOLPHIN_ASSET_OUTPUT
    ${CMAKE_CURRENT_BINARY_DIR}/share/rommulus/dolphin-emu/Sys)
if(CMAKE_C_COMPILER_LAUNCHER)
    list(APPEND DOLPHIN_EXTRA_CMAKE_ARGS
        -DCMAKE_C_COMPILER_LAUNCHER=${CMAKE_C_COMPILER_LAUNCHER})
endif()
if(CMAKE_CXX_COMPILER_LAUNCHER)
    list(APPEND DOLPHIN_EXTRA_CMAKE_ARGS
        -DCMAKE_CXX_COMPILER_LAUNCHER=${CMAKE_CXX_COMPILER_LAUNCHER})
endif()
find_program(DOLPHIN_C_COMPILER gcc REQUIRED)
find_program(DOLPHIN_CXX_COMPILER g++ REQUIRED)
find_program(DOLPHIN_GIT git REQUIRED)

set(DOLPHIN_PATCH_COMMAND
    ${CMAKE_COMMAND}
    -DGIT_EXECUTABLE=${DOLPHIN_GIT}
    -DSOURCE_DIR=${DOLPHIN_DIR}
    -DPATCH_FILE=${ROMM_REPO_ROOT}/native/cmake/patches/dolphin-save-memory.patch
    -P ${ROMM_REPO_ROOT}/native/cmake/apply-git-patch.cmake
)
if(WIN32)
    list(APPEND DOLPHIN_PATCH_COMMAND
        COMMAND
        ${CMAKE_COMMAND}
        -DGIT_EXECUTABLE=${DOLPHIN_GIT}
        -DSOURCE_DIR=${DOLPHIN_DIR}/Externals/wil
        -DPATCH_FILE=${ROMM_REPO_ROOT}/native/cmake/patches/dolphin-wil-mingw14.patch
        -P ${ROMM_REPO_ROOT}/native/cmake/apply-git-patch.cmake
    )
endif()

ExternalProject_Add(dolphin_core
    SOURCE_DIR ${DOLPHIN_DIR}
    BINARY_DIR ${DOLPHIN_BUILD_DIR}
    PATCH_COMMAND ${DOLPHIN_PATCH_COMMAND}
    CMAKE_ARGS
        -DCMAKE_BUILD_TYPE=Release
        # GCC supplies the C++23 std::expected implementation used by current
        # Dolphin; Clang 18 with Ubuntu 24.04's libstdc++ does not expose it.
        -DCMAKE_C_COMPILER=${DOLPHIN_C_COMPILER}
        -DCMAKE_CXX_COMPILER=${DOLPHIN_CXX_COMPILER}
        -DLIBRETRO=ON
        -DENABLE_VULKAN=OFF
        ${DOLPHIN_EXTRA_CMAKE_ARGS}
    # Capped at 2 parallel jobs: Dolphin's VideoCommon/DolphinLibretro
    # translation units are memory-heavy in Release builds (heavy shader-gen
    # templates), and unbounded --parallel on a standard 4-core/16GB CI
    # runner reliably OOM-kills cc1plus once several of them compile at once.
    BUILD_COMMAND
        ${CMAKE_COMMAND} --build <BINARY_DIR> --target dolphin_libretro --parallel ${DOLPHIN_BUILD_PARALLEL_JOBS}
    INSTALL_COMMAND
        ${CMAKE_COMMAND} -E copy_if_different
        <BINARY_DIR>/${DOLPHIN_BUILT_LIB}
        ${DOLPHIN_CORE_OUTPUT}
    BUILD_BYPRODUCTS ${DOLPHIN_CORE_OUTPUT}
    USES_TERMINAL_CONFIGURE TRUE
    USES_TERMINAL_BUILD TRUE
)

ExternalProject_Add_Step(dolphin_core copy_system_data
    COMMAND ${CMAKE_COMMAND} -E make_directory ${DOLPHIN_ASSET_OUTPUT}
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${DOLPHIN_DIR}/Data/Sys
        ${DOLPHIN_ASSET_OUTPUT}
    DEPENDEES install
)
