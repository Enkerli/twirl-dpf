# Twirl on Apple platforms: DPF's CLAP (the sound, parameters, state and MIDI,
# without DPF's UI), a window of our own (TwirlGlue.cpp, TwirlPageApple.mm),
# and clap-wrapper for the formats:
#   macOS:  CLAP, VST3, AUv2 (and the AUv3, with -G Xcode)
#   iPadOS: the AUv3, in an app that is also a standalone Twirl (-G Xcode)
#
#   cmake -S apple -B build-mac -G Xcode && cmake --build build-mac --config Release
#   cmake -S apple -B build-ios -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DTWIRL_IOS_TEAM=XXXXXXXXXX
#   cmake --build build-ios --config Release -- -allowProvisioningUpdates
#
# Twirl's page comes from a music-suite checkout beside this one (MUSIC_SUITE).
# clap-wrapper from a checkout beside this one, else fetched (its `next`).
# The glue, the CLAP entry, the iPad's scene delegate and the page embedding
# are enkerli-dpf's (the submodule, shared with Consort and GloriArp).

cmake_minimum_required(VERSION 3.21)

if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(CMAKE_OSX_DEPLOYMENT_TARGET "16.0" CACHE STRING "iPadOS version")
else()
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "macOS version")
endif()

project(Twirl VERSION 0.1.1 LANGUAGES C CXX OBJC OBJCXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(TWIRL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(DPF "${TWIRL_ROOT}/dpf")
set(TWIRL_SRC "${TWIRL_ROOT}/plugins/Twirl")

option(TWIRL_INSTALL "Copy the macOS plug-ins into ~/Library/Audio/Plug-Ins" ON)
set(TWIRL_IOS_TEAM "" CACHE STRING "Apple team that signs the iPad app")

if(NOT EXISTS "${TWIRL_ROOT}/enkerli-dpf/apple/EnkerliDpf.cmake")
    message(FATAL_ERROR "enkerli-dpf not found in ${TWIRL_ROOT}/enkerli-dpf: git submodule update --init enkerli-dpf")
endif()

# ── enkerli-dpf: the glue, entry, scene and page helpers the DPF plugins share
include("${TWIRL_ROOT}/enkerli-dpf/apple/EnkerliDpf.cmake")

# ── clap-wrapper ─────────────────────────────────────────────────────────────
set(CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES TRUE CACHE BOOL "")
if(EXISTS "${TWIRL_ROOT}/../clap-wrapper/CMakeLists.txt")
    add_subdirectory("${TWIRL_ROOT}/../clap-wrapper" clap-wrapper)
else()
    include(FetchContent)
    FetchContent_Declare(clap-wrapper GIT_REPOSITORY https://github.com/free-audio/clap-wrapper GIT_TAG next)
    FetchContent_MakeAvailable(clap-wrapper)
endif()

# ── The page, built in ───────────────────────────────────────────────────────
# The suite checkout: $MTILT_SUITE, else a sibling mtilt-suite (the repo's name
# since its rename), else a sibling music-suite. -DMUSIC_SUITE= still overrides.
if(NOT "$ENV{MTILT_SUITE}" STREQUAL "")
    set(_suite_default "$ENV{MTILT_SUITE}")
elseif(EXISTS "${TWIRL_ROOT}/../mtilt-suite/apps/twirl/index.html")
    set(_suite_default "${TWIRL_ROOT}/../mtilt-suite")
else()
    set(_suite_default "${TWIRL_ROOT}/../music-suite")
endif()
set(MUSIC_SUITE "${_suite_default}" CACHE PATH "MTILT Suite checkout (for apps/twirl/index.html)")
set(TWIRL_PAGE "${MUSIC_SUITE}/apps/twirl/index.html")
if(NOT EXISTS "${TWIRL_PAGE}")
    message(FATAL_ERROR "Twirl's page not found at ${TWIRL_PAGE}: set MTILT_SUITE (or -DMUSIC_SUITE=)")
endif()
enkerli_dpf_embed_page(twirl "${TWIRL_PAGE}" TWIRL_PAGE_C)   # twirl_page_html[]
enkerli_dpf_entry_source(twirl TWIRL_ENTRY)                  # exports clap_entry

# ── The plugin: DPF's CLAP and the window ────────────────────────────────────
add_library(twirl-impl STATIC
    "${DPF}/distrho/DistrhoPluginMain.cpp"
    "${TWIRL_SRC}/TwirlPlugin.cpp"
    "${TWIRL_SRC}/TwirlPageApple.mm"
    TwirlGlue.cpp
    "${TWIRL_PAGE_C}")
target_include_directories(twirl-impl PRIVATE "${TWIRL_SRC}" "${DPF}/distrho")
target_compile_definitions(twirl-impl PRIVATE TWIRL_APPLE=1 DISTRHO_PLUGIN_TARGET_CLAP=1)
# DPF's entry, renamed (twirl_dpf_clap_entry): TwirlGlue.cpp wraps it, and
# the entry from enkerli_dpf_entry_source is the one exported.
enkerli_dpf_glue(twirl-impl twirl "${DPF}")
set_source_files_properties("${TWIRL_SRC}/TwirlPageApple.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc"
    COMPILE_DEFINITIONS "TWIRL_APP_BUNDLE_ID=\"com.enkerli.twirl\";TWIRL_APP_GROUP=\"group.com.enkerli.twirl\"")   # the iPad app's (below)
target_link_libraries(twirl-impl PUBLIC clap clap-wrapper-extensions "-framework Foundation" "-framework WebKit")
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    target_link_libraries(twirl-impl PUBLIC "-framework UIKit")
    set(TWIRL_FORMATS CLAP AUV3)
    set(TWIRL_INSTALL OFF)   # the iPad gets the app (twirl_ios_host), not a Plug-Ins folder
else()
    target_link_libraries(twirl-impl PUBLIC "-framework AppKit")
    set(TWIRL_FORMATS CLAP VST3 AUV2)
    if(CMAKE_GENERATOR STREQUAL "Xcode")
        list(APPEND TWIRL_FORMATS AUV3)
    endif()
endif()

make_clapfirst_plugins(
    TARGET_NAME twirl
    IMPL_TARGET twirl-impl
    OUTPUT_NAME "Twirl"
    ENTRY_SOURCE "${TWIRL_ENTRY}"
    BUNDLE_IDENTIFIER "com.enkerli.twirl"
    BUNDLE_VERSION ${PROJECT_VERSION}
    COPY_AFTER_BUILD ${TWIRL_INSTALL}
    PLUGIN_FORMATS ${TWIRL_FORMATS}
    AUV2_MANUFACTURER_NAME "Enkerli"
    AUV2_MANUFACTURER_CODE "Enke"
    AUV2_SUBTYPE_CODE "Twrl"
    AUV2_INSTRUMENT_TYPE "aumu")

# ── The iPad's app: holds the AUv3, and is a standalone Twirl ───────────────
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    add_executable(twirl_ios_host)
    # TwirlSceneDelegate (enkerli-dpf): iPadOS 27 stops apps without a scene at launch.
    target_sources(twirl_ios_host PRIVATE "${TWIRL_ENTRY}")
    enkerli_dpf_ios_scene(twirl_ios_host TwirlSceneDelegate TWIRL_SCENE_PLIST)
    target_link_libraries(twirl_ios_host PRIVATE twirl-impl)
    target_add_auv3_standalone_ios_wrapper(
        TARGET twirl_ios_host
        AUV3_TARGET twirl_auv3
        OUTPUT_NAME "Twirl"
        BUNDLE_IDENTIFIER "com.enkerli.twirl"
        BUNDLE_VERSION ${PROJECT_VERSION}
        AU_TYPE "aumu"
        AU_SUBTYPE "Twrl"
        AU_MANUFACTURER "Enke"
        DEVELOPMENT_TEAM "${TWIRL_IOS_TEAM}"
        ICON_ASSET_CATALOG "${CMAKE_CURRENT_SOURCE_DIR}/Assets.xcassets"   # twirl.svg (music-suite docs/assets/icons), full-bleed
        EXTRA_INFO_PLIST_ENTRIES "${TWIRL_SCENE_PLIST}")
    # The AUv3 shows Twirl's icon too (in AUM and other hosts), as the app does.
    target_sources(twirl_auv3 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Assets.xcassets")
    set_target_properties(twirl_auv3 PROPERTIES XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME "AppIcon")
    # The app and its AUv3 share Twirl's files in an App Group (TwirlFiles.hpp).
    foreach(t twirl_ios_host twirl_auv3)
        set_target_properties(${t} PROPERTIES
            XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS "${CMAKE_CURRENT_SOURCE_DIR}/Twirl-iOS.entitlements")
    endforeach()
endif()
