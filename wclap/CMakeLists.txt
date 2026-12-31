cmake_minimum_required(VERSION 3.25)
project(dexed-wclap VERSION 1.1.1 LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CIRCUIT_FORGE "${CMAKE_CURRENT_LIST_DIR}/../../circuit-forge" CACHE PATH "circuit-forge checkout")

set(CIRCUIT_FORGE_JUCE_DEFINITIONS
    JucePlugin_Name="Dexed" JucePlugin_Desc="Dexed FM Synth" JucePlugin_Manufacturer="Digital Suburban"
    JucePlugin_VersionString="${PROJECT_VERSION}" JucePlugin_IsSynth=1 JucePlugin_WantsMidiInput=1
    JucePlugin_ProducesMidiOutput=0 JucePlugin_IsMidiEffect=0 JucePlugin_EditorRequiresKeyboardFocus=1)
include("${CIRCUIT_FORGE}/cmake/circuit-forge-juce.cmake")

set(ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
set(SOURCE "${ROOT}/source")
set(BUNDLE "${CMAKE_BINARY_DIR}/dexed.wclap")

# In place of assets/builtin_pgm.zip, whose programs have no known licence (NOTES.md)
set(CARTRIDGES "${CMAKE_CURRENT_BINARY_DIR}/builtin_pgm.zip")
add_custom_command(OUTPUT "${CARTRIDGES}"
    COMMAND ${CMAKE_COMMAND} -E tar cf "${CARTRIDGES}" --format=zip --mtime=2020-01-01 Dexed_01.syx
    WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}" DEPENDS "${CMAKE_CURRENT_LIST_DIR}/Dexed_01.syx" VERBATIM)

if(CIRCUIT_FORGE_VARIANT STREQUAL "editor")
    file(GLOB ASSETS "${ROOT}/assets/ui/*.png" "${ROOT}/assets/ui/*.svg" "${ROOT}/assets/ui/*.ttf")
endif()
circuit_forge_binary_data(BINARY_DATA BinaryData "${CARTRIDGES}" ${ASSETS})

# Reading a line is from a gist without a licence in the original: wclap/shim/getline.h does it here, in a copy of the library
set(TUNINGS "${CMAKE_CURRENT_BINARY_DIR}/tuning-library")
foreach(header Tunings.h TuningsConcepts.h TuningsImpl.h)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ROOT}/libs/tuning-library/include/${header}")
    file(READ "${ROOT}/libs/tuning-library/include/${header}" text)
    if(header STREQUAL "TuningsImpl.h")
        string(REPLACE "#include <math.h>\n" "#include <math.h>\n#include \"getline.h\"\n" text "${text}")
        string(REPLACE "// Thank you to: https://gist.github.com/josephwb/df09e3a71679461fc104\ninline std::istream &getlineEndingIndependent(std::istream &is, std::string &t)\n{"
            "#if 0\n{" text "${text}")
        string(REPLACE "inline double locale_atof(" "#endif\ninline double locale_atof(" text "${text}")
        if(NOT text MATCHES "getline\\.h.*#if 0.*#endif" OR text MATCHES "gist")
            message(FATAL_ERROR "tuning-library is not the version this expects")
        endif()
    endif()
    file(CONFIGURE OUTPUT "${TUNINGS}/${header}" CONTENT "${text}" @ONLY)
endforeach()

file(GLOB ENGINE "${SOURCE}/msfa/*.cc" "${SOURCE}/msfa/*.cpp" "${SOURCE}/core/*.cpp" "${SOURCE}/engine/*.cpp"
    "${SOURCE}/midi/*.cpp" "${SOURCE}/parameter/*.cpp" "${SOURCE}/*.cpp")
add_library(dexed_engine OBJECT ${ENGINE} ${BINARY_DATA} midi_devices.cpp
    "${ROOT}/libs/MTS-ESP/Client/libMTSClient.cpp")
target_include_directories(dexed_engine PUBLIC "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_LIST_DIR}/shim"
    "${CMAKE_CURRENT_LIST_DIR}/shim/JuceLibraryCode" "${CMAKE_CURRENT_BINARY_DIR}/generated" "${SOURCE}"
    "${ROOT}/libs/MTS-ESP/Client" "${TUNINGS}" "${ROOT}/libs/surgesynthteam_tuningui")
target_compile_definitions(dexed_engine PUBLIC DEXED_ID=${PROJECT_VERSION}
    $<$<NOT:$<STREQUAL:${CIRCUIT_FORGE_VARIANT},editor>>:DEXED_NO_EDITOR=1>)
target_compile_options(dexed_engine PUBLIC -w -fwrapv) # the oscillators' phases are integers that overflow
target_link_libraries(dexed_engine PUBLIC circuit_forge_juce)

if(CIRCUIT_FORGE_VARIANT STREQUAL "editor")
    file(GLOB INTERFACE "${SOURCE}/ui/*.cpp" "${SOURCE}/ui/window/*.cpp" "${SOURCE}/ui/component/*.cpp")
    add_executable(dexed_editor editor.cpp ${INTERFACE} "${SOURCE}/debugger/ValueTreeDebugger.cpp"
        "${ROOT}/libs/surgesynthteam_tuningui/surgesynthteam_tuningui.cpp")
    target_link_libraries(dexed_editor PRIVATE dexed_engine)
    circuit_forge_editor(dexed_editor BUNDLE "${BUNDLE}" PAGE "${CMAKE_CURRENT_LIST_DIR}/index.html")
else()
    add_executable(dexed_module module.cpp "${CIRCUIT_FORGE}/modules/wclap_juce/plugin.cpp")
    target_link_libraries(dexed_module PRIVATE dexed_engine)
    circuit_forge_module(dexed_module BUNDLE "${BUNDLE}")
    add_custom_command(TARGET dexed_module POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy "${ROOT}/LICENSE" "${BUNDLE}" VERBATIM)
endif()
