# Android app build (PS2_ANDROID=ON, configured with the NDK toolchain file; see
# scripts/build-android.sh). Produces libmain.so: the shared library SDL2's Android
# port loads under SDLActivity, holding the runtime, the game library (when
# PS2_GENERATED names one) and the shared SDL2 front end, entered through
# android/android_entry.cpp's SDL_main. M1 shape, per the Dec 27 route audit:
# PS2_NO_LIVE=1 (the pre-generated game library route, as on Switch), no PS2_GPU
# and no PS2_DEKO, so the picture is the CPU rasteriser presented through the
# SDL renderer path. Nothing here runs unless PS2_ANDROID is on: the desktop and
# Switch configures are untouched.

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Android")
    message(FATAL_ERROR "PS2_ANDROID needs the Android NDK toolchain file (CMAKE_SYSTEM_NAME is ${CMAKE_SYSTEM_NAME}); scripts/build-android.sh configures it")
endif()

# The live translators shell out to a host compiler and dlopen the result; that
# cannot ship on Android. The Switch build answers with the same define and the
# fully pre-generated game library.
target_compile_definitions(ps2runtime PUBLIC PS2_NO_LIVE=1)

# The quick menu's settings file, as on Switch: PS2_CONFIG_FILE makes ps2::os keep its settings in a
# KEY=VALUE file and flush the menu's changes to it, so the next-start rows (the DISPLAY page's Widescreen
# first among them) persist across launches instead of resetting, and the entry can honour them when it
# builds the argument list. The file's path is the entry's to name at run time (os.hpp's
# config_file_path reads the PS2_CONFIG_PATH environment variable on Android, because the app's files
# folder belongs to the package and is only known then); the build-time value here is the fallback no
# Android run should reach.
target_compile_definitions(ps2runtime PUBLIC PS2_CONFIG_FILE=1 PS2_CONFIG_PATH="config.txt")

# SDL2, the front end's framework on every target, built from the pinned source
# release (the same 2.32.10 scripts/fetch_sdl2.sh pins for the Windows package;
# the SHA-256 is GitHub's published digest for this asset).
include(FetchContent)
FetchContent_Declare(sdl2
    URL https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-2.32.10.tar.gz
    URL_HASH SHA256=5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165)
set(SDL_SHARED ON CACHE BOOL "SDL2 as the shared library the Android app loads" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(sdl2)
if(TARGET SDL2::SDL2)
    set(PS2_SDL_TARGET SDL2::SDL2)
elseif(TARGET SDL2)
    set(PS2_SDL_TARGET SDL2)
else()
    message(FATAL_ERROR "SDL2 built but no SDL2 target exists")
endif()
if(TARGET SDL2::SDL2main)
    set(PS2_SDLMAIN_TARGET SDL2::SDL2main)
elseif(TARGET SDL2main)
    set(PS2_SDLMAIN_TARGET SDL2main)
else()
    set(PS2_SDLMAIN_TARGET "")
endif()

# The game library, when a generated folder is named: the same recipe the main
# CMakeLists uses for it (lowopt units, the game direct flags behind their
# option), defined here because the Android build returns before that block.
set(PS2_GAME_TARGET "")
if(PS2_GENERATED)
    file(GLOB PS2_UNITS CONFIGURE_DEPENDS "${PS2_GENERATED}/*.cpp")
    add_library(ps2game STATIC ${PS2_UNITS})
    include("${CMAKE_SOURCE_DIR}/cmake/lowopt.cmake")
    ps2_lowopt_apply(ps2game)
    target_include_directories(ps2game PRIVATE "${PS2_GENERATED}")
    target_link_libraries(ps2game PUBLIC ps2runtime)
    target_compile_options(ps2game PRIVATE -Wno-unused-label -Wno-unused-variable)
    target_compile_definitions(ps2game PRIVATE PS2_NO_LIVE=1)
    if(PS2_GAME_DIRECT_FLAGS)
        target_compile_options(ps2game PRIVATE "SHELL:-mllvm -disable-constant-hoisting" -fdirect-access-external-data)
    endif()
    set(PS2_GAME_TARGET ps2game)
else()
    message(WARNING "PS2_GENERATED is empty: libmain.so links without the game library, so register_generated_code/register_generated_vu stay undefined and the app cannot boot a game yet")
endif()

# The app library. host/main.cpp keeps its own main renamed, as on Switch;
# android_entry.cpp provides SDL_main. The front-end sources are the desktop
# window set (PS2_WINDOW), unchanged. Work item 2 adds the in-app import:
# android/jni_import.cpp bridges SetupActivity to the extractor's setup core,
# so the core's sources (the same set switch/first_run.cpp links on Switch)
# are part of the app library too. Work item 3 adds the touch pad's seam:
# android/android_touch.cpp holds the Java pad's state and flags, which
# host/window.cpp merges into its pad poll (its JNI entries are
# CttrActivity's, declared beside SetupActivity's in the shell).
add_library(main SHARED
    android/android_entry.cpp
    android/jni_import.cpp
    android/android_touch.cpp
    extractor/src/setup_core.cpp
    extractor/src/iso9660.cpp
    extractor/src/pnach.cpp
    extractor/src/sha256.cpp
    host/main.cpp
    host/crash.cpp
    host/window.cpp
    host/keymap.cpp
    host/quickmenu.cpp
    host/cheats.cpp
    host/stretch.cpp)
set_source_files_properties(host/main.cpp PROPERTIES COMPILE_DEFINITIONS "main=ps2_host_main")
target_compile_definitions(main PRIVATE PS2_WINDOW PS2_NO_LIVE=1)
target_include_directories(main PRIVATE "${CMAKE_SOURCE_DIR}/host" "${CMAKE_SOURCE_DIR}/runtime/src" "${CMAKE_SOURCE_DIR}/extractor/src")
target_link_libraries(main PRIVATE ${PS2_GAME_TARGET} ps2runtime ${PS2_SDL_TARGET} ${PS2_SDLMAIN_TARGET} log)
