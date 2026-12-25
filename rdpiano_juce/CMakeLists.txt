# CLAP version of the plugin, built with clap-juce-extensions from the shared
# code library of the Projucer build (all other formats come from the Projucer
# projects). Build the Projucer project (Release) first, then run
# build/build-clap.sh, which fetches clap-juce-extensions and runs:
#
#   cmake -B build-clap -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-clap --config Release --target rdpiano_juce_CLAP
#
# Result: build-clap/rdpiano_juce_artefacts/Release/rdpiano_juce.clap
# Windows ARM64: pass -A ARM64 and
#   -DPLUGIN_LIBRARY_PATH=<...>/Builds/VisualStudio2022/ARM64/Release/Shared Code/rdpiano_juce.lib
# macOS and Linux need xmllint (libxml2-utils on Linux).

cmake_minimum_required(VERSION 3.22)

# as in rdpiano_juce.jucer
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13" CACHE STRING "Minimum macOS version")
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "macOS architectures")
set(CMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_REQUIRED "NO")
set(CMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO")

# the plugin version is set once, in rdpiano_juce.jucer
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/rdpiano_juce.jucer" JUCER_PROJECT)
string(REGEX MATCH "<JUCERPROJECT[^>]* version=\"([0-9.]+)\"" _ "${JUCER_PROJECT}")
set(RDPIANO_VERSION "${CMAKE_MATCH_1}")
if (NOT RDPIANO_VERSION)
    message(FATAL_ERROR "No version in rdpiano_juce.jucer")
endif ()
message(STATUS "RdPiano version ${RDPIANO_VERSION}")

project(RdPianoCLAP VERSION ${RDPIANO_VERSION})

set(PATH_TO_JUCE "${CMAKE_CURRENT_SOURCE_DIR}/JUCE")
set(PATH_TO_CLAP_EXTENSIONS "${CMAKE_CURRENT_SOURCE_DIR}/clap-juce-extensions")

if (APPLE)
    set(JUCER_GENERATOR "Xcode")
elseif (WIN32)
    set(JUCER_GENERATOR "VisualStudio2022")
else ()
    set(JUCER_GENERATOR "LinuxMakefile")
endif ()

include(${PATH_TO_CLAP_EXTENSIONS}/cmake/JucerClap.cmake)
create_jucer_clap_target(
    TARGET rdpiano_juce
    PLUGIN_NAME "RdPiano"
    BINARY_NAME "rdpiano_juce"
    MANUFACTURER_NAME "Giulio Zausa"
    MANUFACTURER_CODE GlZs
    PLUGIN_CODE RDPN
    VERSION_STRING "${RDPIANO_VERSION}"
    CLAP_ID "com.GiulioZausa.rdpiano"
    CLAP_FEATURES instrument piano synthesizer stereo
    CLAP_MANUAL_URL "https://github.com/Timpanus/rdpiano"
    CLAP_SUPPORT_URL "https://github.com/Timpanus/rdpiano/issues"
    EDITOR_NEEDS_KEYBOARD_FOCUS FALSE
)
