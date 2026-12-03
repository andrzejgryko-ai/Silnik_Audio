cmake_minimum_required(VERSION 3.22)
project(MyDAWEngine VERSION 1.0.0 LANGUAGES C CXX)

# Silnik audio MyDAW Studio jako biblioteka (mydaw_engine.dll), ładowana przez program w Pythonie.
#   -DMYDAW_WITH_JUCE=ON  (domyślnie): karta dźwiękowa + wtyczki VST3 przez JUCE
#   -DMYDAW_WITH_JUCE=OFF            : sam rdzeń (miksowanie, efekty) — do testów bez JUCE

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(MYDAW_WITH_JUCE "Karta dźwiękowa i wtyczki VST3 przez JUCE" ON)

set(MYDAW_CORE_SOURCES
    src/capi.cpp
    src/core/Engine.cpp
    src/core/Dsp.cpp)

if(MYDAW_WITH_JUCE)
    # JUCE: 1) katalog ./JUCE obok tego pliku, 2) -DJUCE_SOURCE_DIR=..., 3) pobranie z GitHuba (jak w DrawTune)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/JUCE/CMakeLists.txt")
        add_subdirectory(JUCE)
    elseif(JUCE_SOURCE_DIR AND EXISTS "${JUCE_SOURCE_DIR}/CMakeLists.txt")
        add_subdirectory("${JUCE_SOURCE_DIR}" JUCE)
    else()
        include(FetchContent)
        FetchContent_Declare(JUCE
            GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
            GIT_TAG 8.0.8
            GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(JUCE)
    endif()
endif()

add_library(mydaw_engine SHARED ${MYDAW_CORE_SOURCES})
set_target_properties(mydaw_engine PROPERTIES
    PREFIX ""                       # mydaw_engine.dll (bez „lib”)
    OUTPUT_NAME "mydaw_engine"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
target_include_directories(mydaw_engine PRIVATE src include)

if(MSVC)
    # źródła w UTF-8 (polskie napisy), duże pliki obiektów (JUCE / VST3 SDK)
    target_compile_options(mydaw_engine PRIVATE /utf-8 /bigobj /MP)
    # biblioteka uruchomieniowa w DLL — jak Python
    set_property(TARGET mydaw_engine PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

if(MYDAW_WITH_JUCE)
    target_sources(mydaw_engine PRIVATE src/juce/JuceHost.cpp)
    target_compile_definitions(mydaw_engine PRIVATE
        MYDAW_WITH_JUCE=1
        JUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1
        JUCE_STANDALONE_APPLICATION=0
        JUCE_PLUGINHOST_VST3=1
        JUCE_PLUGINHOST_VST=0
        JUCE_PLUGINHOST_AU=0
        JUCE_PLUGINHOST_LADSPA=0
        JUCE_PLUGINHOST_LV2=0
        JUCE_PLUGINHOST_ARA=0
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_WASAPI=1
        JUCE_DIRECTSOUND=1
        JUCE_ASIO=0
        JUCE_MODAL_LOOPS_PERMITTED=1
        JUCE_DISPLAY_SPLASH_SCREEN=0
        JUCE_REPORT_APP_USAGE=0
        JUCE_SILENCE_XCODE_15_LINKER_WARNING=1)
    target_link_libraries(mydaw_engine PRIVATE
        juce::juce_audio_processors
        juce::juce_audio_devices
        juce::juce_gui_basics
        juce::juce_recommended_config_flags)
endif()

# Testy rdzenia (bez JUCE): mały program uruchamiany w CI
option(MYDAW_BUILD_TESTS "Testy rdzenia" OFF)
if(MYDAW_BUILD_TESTS)
    add_executable(mydaw_core_test tests/core_test.cpp src/core/Engine.cpp src/core/Dsp.cpp)
    target_include_directories(mydaw_core_test PRIVATE src)
    if(MSVC)
        target_compile_options(mydaw_core_test PRIVATE /utf-8)
    endif()
endif()
