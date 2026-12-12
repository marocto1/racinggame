cmake_minimum_required(VERSION 3.16)
project(DriftEngine C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

# ---------------------------------------------------------------- engine
# Windows: Win32 + Direct3D 11 + XAudio2.
# Android: NativeActivity + OpenGL ES 3 + AAudio (built as libmain.so).
# Other (Linux): headless + OpenGL ES 3 through Mesa EGL, for automated tests.
set(ENGINE_COMMON
    engine/render/mesh.cpp
    engine/render/gltf.cpp
    engine/render/image.cpp
    engine/physics/collision.cpp
    engine/net/socket.cpp)
set(GAME_SOURCES
    game/main.cpp
    game/vehicle.cpp
    game/track.cpp
    game/city.cpp
    game/textures.cpp
    game/city_textures.cpp
    game/car_model.cpp
    game/car_sound.cpp
    game/net_session.cpp
    game/touch_controls.cpp)

if(WIN32)
    add_library(DriftEngineCore STATIC ${ENGINE_COMMON}
        engine/platform/platform_win32.cpp
        engine/render/renderer_d3d11.cpp
        engine/audio/audio_xaudio2.cpp)
    target_link_libraries(DriftEngineCore PUBLIC d3d11 dxgi d3dcompiler ole32 user32 gdi32 shell32 ws2_32)
elseif(ANDROID)
    add_library(native_app_glue STATIC ${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c)
    target_include_directories(native_app_glue PUBLIC ${ANDROID_NDK}/sources/android/native_app_glue)
    add_library(DriftEngineCore STATIC ${ENGINE_COMMON}
        engine/platform/platform_android.cpp
        engine/render/renderer_gles3.cpp
        engine/audio/audio_aaudio.cpp)
    target_link_libraries(DriftEngineCore PUBLIC native_app_glue android log EGL GLESv3 aaudio)
else()
    add_library(DriftEngineCore STATIC ${ENGINE_COMMON}
        engine/platform/platform_headless.cpp
        engine/render/renderer_gles3.cpp
        engine/audio/audio_null.cpp)
    target_link_libraries(DriftEngineCore PUBLIC EGL GLESv2)
endif()
target_include_directories(DriftEngineCore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# ---------------------------------------------------------------- game
if(ANDROID)
    add_library(main SHARED ${GAME_SOURCES})
    set(GAME_TARGET main)
    # The glue's entry point must survive linking.
    target_link_options(main PRIVATE -u ANativeActivity_onCreate -Wl,-z,max-page-size=16384)
elseif(WIN32)
    add_executable(DriftProject WIN32 ${GAME_SOURCES})
    set(GAME_TARGET DriftProject)
else()
    add_executable(DriftProject ${GAME_SOURCES})
    set(GAME_TARGET DriftProject)
endif()
target_link_libraries(${GAME_TARGET} PRIVATE DriftEngineCore)

if(MSVC)
    target_compile_options(DriftEngineCore PRIVATE /utf-8 /W3)
    target_compile_options(DriftProject PRIVATE /utf-8 /W3)
    target_compile_definitions(DriftEngineCore PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(DriftEngineCore PRIVATE -Wall)
    target_compile_options(${GAME_TARGET} PRIVATE -Wall)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        # Platform/audio classes keep fields that only one backend uses.
        target_compile_options(DriftEngineCore PRIVATE -Wno-unused-private-field)
        target_compile_options(${GAME_TARGET} PRIVATE -Wno-unused-private-field)
    endif()
    if(WIN32)
        target_link_options(DriftProject PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
endif()

# Copy the car models and sounds next to the executable (desktop builds).
if(NOT ANDROID)
    add_custom_command(TARGET ${GAME_TARGET} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/assets/models $<TARGET_FILE_DIR:${GAME_TARGET}>/models
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/assets/sounds $<TARGET_FILE_DIR:${GAME_TARGET}>/sounds)
endif()
