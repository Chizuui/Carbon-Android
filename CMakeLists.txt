# Need for Speed: Most Wanted (original Xbox), statically recompiled, as an Android library: libmain.so, loaded by SDL's activity.
# The x86 code is recompiled on the PC first (build.bat): this build takes generated/game as it is, with the SDK's
# portable runtime, the game's sources in src and the Android host in native.

cmake_minimum_required(VERSION 3.22)
project(mostwanted_android LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(REPO ${CMAKE_CURRENT_SOURCE_DIR})
set(NATIVE ${CMAKE_CURRENT_SOURCE_DIR}/native)
set(GAME ${CMAKE_CURRENT_SOURCE_DIR}/src)  # the game's hooks, sound, Direct3D 8 and settings

# the SDK: sdk/ in the repo, a checkout beside it, else downloaded
include(FetchContent)
if(EXISTS ${REPO}/sdk/cmake/XbeRecomp.cmake)
    set(SDK ${REPO}/sdk)
elseif(EXISTS ${REPO}/../XboxXBE-Recomp/cmake/XbeRecomp.cmake)
    get_filename_component(SDK ${REPO}/../XboxXBE-Recomp ABSOLUTE)
else()
    FetchContent_Declare(xbe_sdk GIT_REPOSITORY https://github.com/TGP482/XboxXBE-Recomp.git GIT_TAG main)
    FetchContent_MakeAvailable(xbe_sdk)
    set(SDK ${xbe_sdk_SOURCE_DIR})
endif()

# the recompiled code and the xbe it came from
set(XBE_GENERATED ${REPO}/generated/game CACHE PATH "the recompiled code of default.xbe")
set(XBE_IMAGE ${REPO}/assets/default.xbe CACHE FILEPATH "the xbe it was recompiled from")
set(XBE_CONFIG ${REPO}/config/game.toml CACHE FILEPATH "the recompiler input used to make XBE_GENERATED")
set(XBE_CONFIG ${XBE_CONFIG} CACHE PATH "" FORCE)
set(GEN ${XBE_GENERATED})
set(XBE ${XBE_IMAGE})
if(NOT EXISTS ${GEN}/x86_func_mapping.cpp OR NOT EXISTS ${XBE})
    message(FATAL_ERROR "No recompiled code: put the game in assets/ or iso/ and run build.bat, it writes generated/game")
endif()
file(STRINGS ${XBE_CONFIG} GAME_PARTITIONS REGEX "^partitions *=")
string(REGEX MATCH "[0-9]+" GAME_PARTITIONS "${GAME_PARTITIONS}")
math(EXPR last "${GAME_PARTITIONS} - 1")
set(GEN_SOURCES ${GEN}/x86_func_mapping.cpp)
foreach(i RANGE ${last})
    list(APPEND GEN_SOURCES ${GEN}/x86_recomp.${i}.cpp)
endforeach()
file(SHA1 ${XBE} xbe_sha1)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/image_sha1.cpp CONTENT "extern const char kImageSha1[] = \"${xbe_sha1}\";\n")
# the build's version for the log: refreshed on every build so incremental builds never stay on a stale commit
set(BUILD_INFO_HEADER ${CMAKE_CURRENT_BINARY_DIR}/build_info.h)
set(BUILD_VERSION_FILE ${REPO}/app/build/build_version.txt)
execute_process(COMMAND ${CMAKE_COMMAND}
                -DREPO=${REPO}
                -DOUT=${BUILD_INFO_HEADER}
                -DVER_FILE=${BUILD_VERSION_FILE}
                -P ${REPO}/cmake/gen_build_info.cmake)
add_custom_target(update_build_info ALL
                  COMMAND ${CMAKE_COMMAND}
                          -DREPO=${REPO}
                          -DOUT=${BUILD_INFO_HEADER}
                          -DVER_FILE=${BUILD_VERSION_FILE}
                          -P ${REPO}/cmake/gen_build_info.cmake
                  BYPRODUCTS ${BUILD_INFO_HEADER}
                  COMMENT "Updating build_info.h")

# dependencies: SDL3 from the checkout Gradle makes (its Java side goes into the APK), the rest fetched
set(SDL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/SDL)
if(NOT EXISTS ${SDL_DIR}/CMakeLists.txt)
    message(FATAL_ERROR "SDL3 is missing from ${SDL_DIR}: the Gradle build clones it")
endif()
set(SDL_SHARED ON CACHE BOOL "" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_RENDER OFF CACHE BOOL "" FORCE)
set(SDL_GPU OFF CACHE BOOL "" FORCE)
set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
add_subdirectory(${SDL_DIR} ${CMAKE_CURRENT_BINARY_DIR}/SDL EXCLUDE_FROM_ALL)

set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
set(ENABLE_HLSL ON CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
set(ENABLE_SPVREMAPPER OFF CACHE BOOL "" FORCE)
set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glslang GIT_REPOSITORY https://github.com/KhronosGroup/glslang.git GIT_TAG 16.0.0 GIT_SHALLOW TRUE)
FetchContent_Declare(tomlplusplus GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git GIT_TAG v3.4.0 GIT_SHALLOW TRUE)
FetchContent_Declare(imgui GIT_REPOSITORY https://github.com/ocornut/imgui.git GIT_TAG v1.91.0 GIT_SHALLOW TRUE)
FetchContent_Declare(volk GIT_REPOSITORY https://github.com/zeux/volk.git GIT_TAG vulkan-sdk-1.3.296.0 GIT_SHALLOW TRUE)
FetchContent_Declare(adrenotools GIT_REPOSITORY https://github.com/bylaws/libadrenotools.git GIT_TAG master GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(glslang tomlplusplus imgui volk adrenotools)

# the SDK's runtime but its Windows parts, and those the game replaces (src/sound, src/d3d)
file(GLOB RUNTIME_SOURCES ${SDK}/runtime/*/*.cpp)
list(FILTER RUNTIME_SOURCES EXCLUDE REGEX
     "/runtime/app/|/core/input\\.cpp$|/gpu/(d3d12|render_thread)\\.cpp$|/audio/xaudio2\\.cpp$|/xdk/(dsound|d3d8)\\.cpp$")
# the game's sources: Direct3D 8, sound and settings, plus the per-game hooks in src/<XBE_GAME_DIR> (game: Most Wanted)
set(XBE_GAME_DIR game CACHE STRING "the per-game hook directory under src")
# and the HUD layout when the game folder has one (Most Wanted's stays its own, unbuilt: its FEng is not hooked)
file(GLOB GAME_HOST_SOURCES CONFIGURE_DEPENDS ${GAME}/d3d/*.cpp ${GAME}/sound/*.cpp ${GAME}/common/*.cpp ${GAME}/${XBE_GAME_DIR}/*.cpp)
if(EXISTS ${GAME}/${XBE_GAME_DIR}/dump.h)
    list(APPEND GAME_HOST_SOURCES ${GAME}/${XBE_GAME_DIR}/hud_layout.cpp)
endif()
file(GLOB ANDROID_SOURCES CONFIGURE_DEPENDS ${NATIVE}/*.cpp)
set(IMGUI_SOURCES ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp)

add_library(main SHARED ${RUNTIME_SOURCES} ${GAME_HOST_SOURCES} ${ANDROID_SOURCES} ${GEN_SOURCES} ${IMGUI_SOURCES}
            ${volk_SOURCE_DIR}/volk.c ${CMAKE_CURRENT_BINARY_DIR}/image_sha1.cpp)
add_dependencies(main update_build_info)
# compat/ for the SDK's x86 header, the SDK harness's for the Winsock and DXGI names its portable runtime uses
target_include_directories(main PRIVATE ${NATIVE}/compat ${SDK}/harness/compat ${NATIVE} ${GAME} ${SDK}/runtime ${GEN}
                           ${CMAKE_CURRENT_BINARY_DIR} ${glslang_SOURCE_DIR} ${volk_SOURCE_DIR}
                           ${adrenotools_SOURCE_DIR}/include)
target_include_directories(main SYSTEM PRIVATE ${imgui_SOURCE_DIR})
# x86 chars are signed, as the game's code and the runtime were written for
set(XBE_PGO_MODE "" CACHE STRING "PGO mode: generate or use")
set(XBE_PGO_PROFILE "" CACHE FILEPATH "Merged .profdata path for XBE_PGO_MODE=use")
if(XBE_PGO_MODE STREQUAL "generate")
    target_compile_options(main PRIVATE -fno-strict-aliasing -fsigned-char -ffunction-sections -fdata-sections -fprofile-generate)
    target_compile_definitions(main PRIVATE XBE_PGO_GENERATE=1)
elseif(XBE_PGO_MODE STREQUAL "use")
    if(NOT XBE_PGO_PROFILE OR NOT EXISTS "${XBE_PGO_PROFILE}")
        message(FATAL_ERROR "XBE_PGO_MODE=use requires existing XBE_PGO_PROFILE")
    endif()
    target_compile_options(main PRIVATE -fno-strict-aliasing -fsigned-char -ffunction-sections -fdata-sections -flto=thin
                           -fprofile-use=${XBE_PGO_PROFILE} -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date
                           -fsplit-machine-functions)
else()
    target_compile_options(main PRIVATE -fno-strict-aliasing -fsigned-char -ffunction-sections -fdata-sections -flto=thin)
endif()
# the recompiled functions' stack is the guest's own: the canaries guarded nothing of the title's
target_compile_options(main PRIVATE -fno-stack-protector)
set(HOST_SOURCES ${RUNTIME_SOURCES} ${GAME_HOST_SOURCES} ${ANDROID_SOURCES})
set_source_files_properties(${HOST_SOURCES} PROPERTIES COMPILE_OPTIONS "-include;${NATIVE}/compat/crt.h")
set_source_files_properties(${GEN_SOURCES} PROPERTIES
    COMPILE_OPTIONS "-O2;-w;-fno-strict-aliasing;-fsigned-char")
set_source_files_properties(${NATIVE}/vk_shader.cpp PROPERTIES COMPILE_DEFINITIONS ENABLE_HLSL)
set_source_files_properties(${NATIVE}/vulkan.cpp ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp ${volk_SOURCE_DIR}/volk.c
    PROPERTIES COMPILE_DEFINITIONS "VK_NO_PROTOTYPES;VK_USE_PLATFORM_ANDROID_KHR;IMGUI_IMPL_VULKAN_NO_PROTOTYPES")
target_link_libraries(main PRIVATE SDL3::SDL3 tomlplusplus::tomlplusplus glslang glslang-default-resource-limits
                      adrenotools dl android log)
# -PverboseLog: the info lines in the log of a release build too
option(XBE_VERBOSE_LOG "log info lines in a release build" OFF)
if(XBE_VERBOSE_LOG)
    target_compile_definitions(main PRIVATE XBE_VERBOSE_LOG)
endif()
option(XBE_GLASS_DIAGNOSTIC "log Carbon window material draws" OFF)
if(XBE_GLASS_DIAGNOSTIC AND XBE_GAME_DIR STREQUAL "carbon")
    target_compile_definitions(main PRIVATE XBE_GLASS_DIAGNOSTIC)
endif()
option(XBE_RIM_DIAGNOSTIC "log Carbon car material draws" OFF)
if(XBE_RIM_DIAGNOSTIC AND XBE_GAME_DIR STREQUAL "carbon")
    set_property(SOURCE ${GAME}/d3d/d3d8.cpp APPEND PROPERTY COMPILE_DEFINITIONS XBE_RIM_DIAGNOSTIC)
endif()
option(XBE_RIM_HIGHLIGHT "test Carbon wheel paint tint on the shaded rim" OFF)
if(XBE_RIM_HIGHLIGHT AND XBE_GAME_DIR STREQUAL "carbon")
    set_property(SOURCE ${GAME}/d3d/d3d8.cpp APPEND PROPERTY COMPILE_DEFINITIONS XBE_RIM_HIGHLIGHT)
endif()
# the game's folder, name, settings file and log prefix (app/build.gradle's -Pgame); without them Most Wanted's
if(XBE_SHARED_DIR)
    target_compile_definitions(main PRIVATE XBE_SHARED_DIR="${XBE_SHARED_DIR}" XBE_GAME_LABEL="${XBE_GAME_LABEL}"
                               XBE_SETTINGS="${XBE_SETTINGS}" XBE_LOG="${XBE_LOG}")
endif()
# 16 KB pages, as Android 15 devices may have
if(XBE_PGO_MODE STREQUAL "generate")
    target_link_options(main PRIVATE -Wl,-z,max-page-size=16384 -Wl,--gc-sections -fprofile-generate)
elseif(XBE_PGO_MODE STREQUAL "use")
    target_link_options(main PRIVATE -Wl,-z,max-page-size=16384 -Wl,--gc-sections -flto=thin -Wl,--icf=safe
                        -Wl,--thinlto-cache-dir=${CMAKE_CURRENT_BINARY_DIR}/thinlto-cache
                        -fprofile-use=${XBE_PGO_PROFILE} -fsplit-machine-functions)
else()
    target_link_options(main PRIVATE -Wl,-z,max-page-size=16384 -Wl,--gc-sections -flto=thin -Wl,--icf=safe
                        -Wl,--thinlto-cache-dir=${CMAKE_CURRENT_BINARY_DIR}/thinlto-cache)
endif()
