cmake_minimum_required(VERSION 3.24)

project(
    MainMenuVideoPlayer
    VERSION 0.3.1
    LANGUAGES CXX RC
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# CMake's llvm-rc wrapper does not inherit clang-cl's /imsvc search paths.
# Expose the SDK headers normally as well so version resources can preprocess.
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND MSVC)
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        set(MMVP_MSVC_SDK "/opt/msvc-x86/sdk")
    else()
        set(MMVP_MSVC_SDK "/usr/share/msvc/sdk")
    endif()
    include_directories(SYSTEM
        "${MMVP_MSVC_SDK}/include/um"
        "${MMVP_MSVC_SDK}/include/shared"
        "${MMVP_MSVC_SDK}/include/winrt"
    )
endif()

find_package(minhook CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_path(FFMPEG_INCLUDE_DIR "libavcodec/avcodec.h" REQUIRED)
find_library(AVFORMAT_LIBRARY NAMES avformat REQUIRED)
find_library(AVCODEC_LIBRARY NAMES avcodec REQUIRED)
find_library(AVFILTER_LIBRARY NAMES avfilter REQUIRED)
find_library(AVUTIL_LIBRARY NAMES avutil REQUIRED)
find_library(SWRESAMPLE_LIBRARY NAMES swresample REQUIRED)
find_library(SWSCALE_LIBRARY NAMES swscale REQUIRED)
find_library(ZIMG_LIBRARY NAMES zimg REQUIRED)
# Software AV1 decoding for libavcodec (FFmpeg's native AV1 decoder is hardware-only).
find_library(DAV1D_LIBRARY NAMES dav1d REQUIRED)

set(MMVP_CORE_SOURCES
    src/AudioDecoder.cpp
    src/AudioDecoder.h
    src/AudioOutput.cpp
    src/AudioOutput.h
    src/Config.cpp
    src/Config.h
    src/FfmpegSupport.cpp
    src/FfmpegSupport.h
    src/FrameScaler.cpp
    src/FrameScaler.h
    src/HardwareDecoder.cpp
    src/HardwareDecoder.h
    src/HelpCard.cpp
    src/HelpCard.h
    src/InputRouter.cpp
    src/InputRouter.h
    src/Log.cpp
    src/Log.h
    src/MainMenuMedia.cpp
    src/MainMenuMedia.h
    src/MediaLibrary.cpp
    src/MediaLibrary.h
    src/MenuPlayback.cpp
    src/MenuPlayback.h
    src/PlaybackGate.cpp
    src/PlaybackGate.h
    src/ScalingAlgorithm.h
    src/VideoFrame.h
    src/VideoLayout.cpp
    src/VideoLayout.h
    src/VideoPlayer.cpp
    src/VideoPlayer.h
    src/VideoScaling.cpp
    src/VideoScaling.h
)

# Only the Linux-hosted clang-cl cross-build needs this fallback. Native MSVC
# lowers MinHook's __movsb intrinsic itself.
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    list(APPEND MMVP_CORE_SOURCES src/CompatIntrinsics.cpp)
    set_source_files_properties(
        src/CompatIntrinsics.cpp
        PROPERTIES SKIP_PRECOMPILE_HEADERS ON
    )
endif()

add_library(mmvp_core STATIC ${MMVP_CORE_SOURCES})

target_compile_features(mmvp_core PUBLIC cxx_std_23)
target_include_directories(mmvp_core
    PUBLIC "${CMAKE_SOURCE_DIR}/src"
    PRIVATE "${FFMPEG_INCLUDE_DIR}"
)
target_precompile_headers(mmvp_core PRIVATE src/PCH.h)
target_link_libraries(mmvp_core
    PUBLIC
        spdlog::spdlog
    PRIVATE
        ${AVFORMAT_LIBRARY}
        ${AVCODEC_LIBRARY}
        ${AVFILTER_LIBRARY}
        ${AVUTIL_LIBRARY}
        ${SWRESAMPLE_LIBRARY}
        ${SWSCALE_LIBRARY}
        ${ZIMG_LIBRARY}
        ${DAV1D_LIBRARY}
        bcrypt
        crypt32
        gdi32
        mfplat
        mfuuid
        ncrypt
        ole32
        secur32
        strmiids
        user32
        ws2_32
        xaudio2
)

if(MSVC)
    target_compile_options(mmvp_core PRIVATE
        /W4
        /permissive-
        /EHsc
        /utf-8
        /wd4200
        /wd4201
        /wd4324
    )
endif()

# The Fallout 4 and Skyrim adapters target x64 engines. The 32-bit D3D9 games (New Vegas,
# Fallout 3, Oblivion) build only the shared core and its smoke tests for now.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
# Fallout's Bink adapter is separate from the shared Windows media player.
add_library(mmvp_fallout4 STATIC
    src/BinkFrameCompositor.cpp
    src/BinkFrameCompositor.h
    src/BinkFrameScaler.cpp
    src/BinkFrameScaler.h
    src/BinkHook.cpp
    src/BinkHook.h
    src/EngineSettings.cpp
    src/EngineSettings.h
    src/F4SEMinimal.h
)
target_link_libraries(mmvp_fallout4 PUBLIC mmvp_core PRIVATE minhook::minhook)
target_precompile_headers(mmvp_fallout4 PRIVATE src/PCH.h)
if(MSVC)
    target_compile_options(mmvp_fallout4 PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()

function(add_mmvp_variant target runtime_define output_suffix)
    set(variant_sources src/Plugin.cpp cmake/version.rc)

    add_library(${target} SHARED
        ${variant_sources}
    )

    target_compile_features(${target} PRIVATE cxx_std_23)
    target_precompile_headers(${target} PRIVATE src/PCH.h)
    target_compile_definitions(${target} PRIVATE
        ${runtime_define}=1
        MMVP_VERSION="${PROJECT_VERSION}"
        MMVP_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
        MMVP_VERSION_MINOR=${PROJECT_VERSION_MINOR}
        MMVP_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    )
    target_link_libraries(${target} PRIVATE mmvp_fallout4)
    set_target_properties(${target} PROPERTIES
        OUTPUT_NAME "MainMenuVideoPlayer-${output_suffix}"
        PREFIX ""
    )

    if(MSVC)
        target_compile_options(${target} PRIVATE
            /W4
            /permissive-
            /EHsc
            /utf-8
            /wd4200
            /wd4201
            /wd4324
        )
    endif()
endfunction()

add_mmvp_variant(MainMenuVideoPlayerOG MMVP_RUNTIME_OG OG)
add_mmvp_variant(MainMenuVideoPlayerNG MMVP_RUNTIME_NG NG)
add_mmvp_variant(MainMenuVideoPlayerAE MMVP_RUNTIME_AE AE)

add_library(MainMenuVideoPlayerSkyrim SHARED
    src/skyrim/Plugin.cpp
    src/skyrim/Runtime.h
    src/skyrim/SKSEMinimal.h
    src/skyrim/AddressLibrary.cpp
    src/skyrim/AddressLibrary.h
    src/skyrim/Renderer.cpp
    src/skyrim/Renderer.h
    cmake/version.rc
)
target_precompile_headers(MainMenuVideoPlayerSkyrim PRIVATE src/PCH.h)
target_compile_definitions(MainMenuVideoPlayerSkyrim PRIVATE
    MMVP_SKYRIM=1
    MMVP_VERSION="${PROJECT_VERSION}"
    MMVP_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    MMVP_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    MMVP_VERSION_PATCH=${PROJECT_VERSION_PATCH}
)
target_link_libraries(MainMenuVideoPlayerSkyrim PRIVATE
    mmvp_core minhook::minhook d3d11 d3dcompiler gdi32
)
set_target_properties(MainMenuVideoPlayerSkyrim PROPERTIES
    OUTPUT_NAME "MainMenuVideoPlayer-Skyrim" PREFIX ""
)
if(MSVC)
    target_compile_options(MainMenuVideoPlayerSkyrim PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()

add_executable(mmvp_skyrim_runtime_smoke EXCLUDE_FROM_ALL
    tools/SkyrimRuntimeSmoke.cpp src/skyrim/AddressLibrary.cpp
)
target_include_directories(mmvp_skyrim_runtime_smoke PRIVATE src)

endif()

add_executable(mmvp_media_smoke EXCLUDE_FROM_ALL tools/MediaSmoke.cpp)
target_precompile_headers(mmvp_media_smoke PRIVATE src/PCH.h)
target_link_libraries(mmvp_media_smoke PRIVATE mmvp_core)
if(MSVC)
    target_compile_options(mmvp_media_smoke PRIVATE /utf-8)
endif()

add_executable(mmvp_menu_smoke EXCLUDE_FROM_ALL tools/MenuPlaybackSmoke.cpp)
target_precompile_headers(mmvp_menu_smoke PRIVATE src/PCH.h)
target_link_libraries(mmvp_menu_smoke PRIVATE mmvp_core)
if(MSVC)
    target_compile_options(mmvp_menu_smoke PRIVATE /utf-8)
endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
add_executable(mmvp_skyrim_renderer_smoke EXCLUDE_FROM_ALL
    tools/SkyrimRendererSmoke.cpp src/skyrim/Renderer.cpp
)
target_include_directories(mmvp_skyrim_renderer_smoke PRIVATE src)
target_precompile_headers(mmvp_skyrim_renderer_smoke PRIVATE src/PCH.h)
target_link_libraries(mmvp_skyrim_renderer_smoke PRIVATE spdlog::spdlog d3d11 d3dcompiler gdi32 user32)
if(MSVC)
    target_compile_options(mmvp_skyrim_renderer_smoke PRIVATE /utf-8)
endif()

set(SKYRIM_PACKAGE "${CMAKE_BINARY_DIR}/package-skyrim")
set(SKYRIM_ARCHIVE "${CMAKE_BINARY_DIR}/MainMenuVideoPlayer-Skyrim-${PROJECT_VERSION}.zip")
add_custom_target(package_skyrim
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${SKYRIM_PACKAGE}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_SOURCE_DIR}/package/skyrim" "${SKYRIM_PACKAGE}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:MainMenuVideoPlayerSkyrim>"
        "${SKYRIM_PACKAGE}/SKSE/Plugins/MainMenuVideoPlayer.dll"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_SOURCE_DIR}/LICENSE" "${SKYRIM_PACKAGE}/LICENSE"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_SOURCE_DIR}/THIRD_PARTY_NOTICES.txt"
        "${SKYRIM_PACKAGE}/THIRD_PARTY_NOTICES.txt"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_SOURCE_DIR}/licenses" "${SKYRIM_PACKAGE}/licenses"
    COMMAND "${CMAKE_COMMAND}" -E chdir "${SKYRIM_PACKAGE}"
        "${CMAKE_COMMAND}" -E tar cf "${SKYRIM_ARCHIVE}" --format=zip --
        SKSE MainMenuVideos MainMenuAudio README.md LICENSE THIRD_PARTY_NOTICES.txt licenses
    DEPENDS MainMenuVideoPlayerSkyrim
    BYPRODUCTS "${SKYRIM_ARCHIVE}"
    VERBATIM
)

endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 4)
add_library(MainMenuVideoPlayerOblivion SHARED
    src/oblivion/Plugin.cpp
    src/oblivion/MenuMusic.cpp
    src/oblivion/MenuMusic.h
    src/oblivion/OBSEMinimal.h
    cmake/version.rc
)
target_precompile_headers(MainMenuVideoPlayerOblivion PRIVATE src/PCH.h)
target_compile_definitions(MainMenuVideoPlayerOblivion PRIVATE
    MMVP_OBLIVION=1
    MMVP_VERSION="${PROJECT_VERSION}"
    MMVP_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    MMVP_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    MMVP_VERSION_PATCH=${PROJECT_VERSION_PATCH}
)
target_link_libraries(MainMenuVideoPlayerOblivion PRIVATE mmvp_core minhook::minhook)
set_target_properties(MainMenuVideoPlayerOblivion PROPERTIES
    OUTPUT_NAME "MainMenuVideoPlayer-Oblivion" PREFIX ""
)
if(MSVC)
    target_compile_options(MainMenuVideoPlayerOblivion PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()
set(OBLIVION_PACKAGE "${CMAKE_BINARY_DIR}/package-oblivion")
set(OBLIVION_ARCHIVE "${CMAKE_BINARY_DIR}/MainMenuVideoPlayer-Oblivion-${PROJECT_VERSION}.zip")
add_custom_target(package_oblivion
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${OBLIVION_PACKAGE}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_SOURCE_DIR}/package/oblivion" "${OBLIVION_PACKAGE}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:MainMenuVideoPlayerOblivion>"
        "${OBLIVION_PACKAGE}/OBSE/Plugins/MainMenuVideoPlayer.dll"
    # Black 3840x2160 60 fps Bink 1 carrier (the Fallout 4 one is also Bink 1) for the intro logo and
    # the menu loop: the menu's textures take the movie's size, and the logo's timing its frame rate.
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${OBLIVION_PACKAGE}/Video"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_SOURCE_DIR}/package/common/Video/MainMenuLoop.bk2"
        "${OBLIVION_PACKAGE}/Video/Map loop.bik"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_SOURCE_DIR}/package/common/Video/MainMenuLoop.bk2"
        "${OBLIVION_PACKAGE}/Video/Oblivion iv logo.bik"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_SOURCE_DIR}/LICENSE" "${OBLIVION_PACKAGE}/LICENSE"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_SOURCE_DIR}/THIRD_PARTY_NOTICES.txt"
        "${OBLIVION_PACKAGE}/THIRD_PARTY_NOTICES.txt"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_SOURCE_DIR}/licenses" "${OBLIVION_PACKAGE}/licenses"
    COMMAND "${CMAKE_COMMAND}" -E chdir "${OBLIVION_PACKAGE}"
        "${CMAKE_COMMAND}" -E tar cf "${OBLIVION_ARCHIVE}" --format=zip --
        OBSE Video MainMenuVideos MainMenuAudio README.md LICENSE THIRD_PARTY_NOTICES.txt licenses
    DEPENDS MainMenuVideoPlayerOblivion
    BYPRODUCTS "${OBLIVION_ARCHIVE}"
    VERBATIM
)
endif()

add_executable(mmvp_decode_smoke EXCLUDE_FROM_ALL
    tools/DecodeSmoke.cpp
    tools/SmokePath.h
    src/FrameScaler.cpp
    src/FrameScaler.h
    src/ScalingAlgorithm.h
    src/VideoScaling.cpp
    src/VideoScaling.h
)

add_executable(mmvp_layout_smoke EXCLUDE_FROM_ALL
    tools/AspectLayoutSmoke.cpp
    src/VideoLayout.cpp
    src/VideoLayout.h
)
add_executable(mmvp_sws_benchmark EXCLUDE_FROM_ALL
    tools/SwsThreadBenchmark.cpp
)
add_executable(mmvp_scaler_smoke EXCLUDE_FROM_ALL
    tools/FrameScalerSmoke.cpp
    src/FrameScaler.cpp
    src/FrameScaler.h
    src/ScalingAlgorithm.h
    src/VideoScaling.cpp
    src/VideoScaling.h
)
target_include_directories(mmvp_layout_smoke PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_include_directories(mmvp_sws_benchmark PRIVATE "${FFMPEG_INCLUDE_DIR}")
target_include_directories(mmvp_scaler_smoke PRIVATE
    "${FFMPEG_INCLUDE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
if(MSVC)
    # Both smoke targets compile FrameScaler.cpp without mmvp_core's options.
    # PCH.h includes fmt, which requires UTF-8 source/execution encodings.
    target_compile_options(mmvp_decode_smoke PRIVATE /utf-8)
    target_compile_options(mmvp_scaler_smoke PRIVATE /utf-8)
endif()
target_link_libraries(mmvp_scaler_smoke PRIVATE
    ${AVFORMAT_LIBRARY}
    ${AVCODEC_LIBRARY}
    ${AVFILTER_LIBRARY}
    ${AVUTIL_LIBRARY}
    ${SWRESAMPLE_LIBRARY}
    ${SWSCALE_LIBRARY}
    ${ZIMG_LIBRARY}
    ${DAV1D_LIBRARY}
    bcrypt
    crypt32
    mfplat
    mfuuid
    ncrypt
    ole32
    secur32
    strmiids
    user32
    ws2_32
)
target_link_libraries(mmvp_sws_benchmark PRIVATE
    ${AVUTIL_LIBRARY}
    ${SWSCALE_LIBRARY}
    bcrypt
    crypt32
    ncrypt
    secur32
    user32
    ws2_32
)
target_include_directories(mmvp_decode_smoke PRIVATE
    "${FFMPEG_INCLUDE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(mmvp_decode_smoke PRIVATE
    ${AVFORMAT_LIBRARY}
    ${AVCODEC_LIBRARY}
    ${AVFILTER_LIBRARY}
    ${AVUTIL_LIBRARY}
    ${SWRESAMPLE_LIBRARY}
    ${SWSCALE_LIBRARY}
    ${ZIMG_LIBRARY}
    ${DAV1D_LIBRARY}
    bcrypt
    crypt32
    mfplat
    mfuuid
    ncrypt
    ole32
    secur32
    strmiids
    user32
    ws2_32
)

# Decode and scale throughput, measured separately (not run by the smoke tests).
add_executable(mmvp_decode_benchmark EXCLUDE_FROM_ALL
    tools/DecodeBenchmark.cpp
    tools/SmokePath.h
    src/FrameScaler.cpp
    src/VideoScaling.cpp
)
get_target_property(MMVP_DECODE_SMOKE_INCLUDES mmvp_decode_smoke INCLUDE_DIRECTORIES)
get_target_property(MMVP_DECODE_SMOKE_LIBS mmvp_decode_smoke LINK_LIBRARIES)
get_target_property(MMVP_DECODE_SMOKE_OPTIONS mmvp_decode_smoke COMPILE_OPTIONS)
target_include_directories(mmvp_decode_benchmark PRIVATE ${MMVP_DECODE_SMOKE_INCLUDES})
target_link_libraries(mmvp_decode_benchmark PRIVATE ${MMVP_DECODE_SMOKE_LIBS})
if(MMVP_DECODE_SMOKE_OPTIONS)
    target_compile_options(mmvp_decode_benchmark PRIVATE ${MMVP_DECODE_SMOKE_OPTIONS})
endif()

add_executable(mmvp_audio_smoke EXCLUDE_FROM_ALL
    tools/AudioDecodeSmoke.cpp
    tools/SmokePath.h
)
target_include_directories(mmvp_audio_smoke PRIVATE "${FFMPEG_INCLUDE_DIR}")
target_link_libraries(mmvp_audio_smoke PRIVATE
    ${AVFORMAT_LIBRARY}
    ${AVCODEC_LIBRARY}
    ${AVUTIL_LIBRARY}
    ${SWRESAMPLE_LIBRARY}
    ${DAV1D_LIBRARY}
    bcrypt
    crypt32
    mfplat
    mfuuid
    ncrypt
    ole32
    secur32
    strmiids
    user32
    ws2_32
)

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
set(PACKAGE_ROOT "${CMAKE_BINARY_DIR}/package")
set(PACKAGE_INSTALLER "${PACKAGE_ROOT}/installer")
set(PACKAGE_COMMON "${CMAKE_SOURCE_DIR}/package/common")
set(PACKAGE_ARCHIVE
    "${CMAKE_BINARY_DIR}/${PROJECT_NAME}-${PROJECT_VERSION}-FOMOD.zip")
file(MAKE_DIRECTORY "${PACKAGE_ROOT}")

configure_file(
    "${CMAKE_SOURCE_DIR}/package/fomod/info.xml.in"
    "${CMAKE_BINARY_DIR}/generated-fomod/info.xml"
    @ONLY
)

add_custom_target(package_mod
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${PACKAGE_ROOT}"
    COMMAND "${CMAKE_COMMAND}" -E rm -f "${PACKAGE_ARCHIVE}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${PACKAGE_INSTALLER}/common"
            "${PACKAGE_INSTALLER}/fomod"
            "${PACKAGE_INSTALLER}/legal/licenses"
            "${PACKAGE_INSTALLER}/runtime/OG/F4SE/Plugins"
            "${PACKAGE_INSTALLER}/runtime/NG/F4SE/Plugins"
            "${PACKAGE_INSTALLER}/runtime/AE/F4SE/Plugins"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${PACKAGE_COMMON}"
            "${PACKAGE_INSTALLER}/common"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_SOURCE_DIR}/README.md"
            "${PACKAGE_INSTALLER}/common/README.md"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_SOURCE_DIR}/LICENSE"
            "${PACKAGE_INSTALLER}/legal/LICENSE"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_SOURCE_DIR}/THIRD_PARTY_NOTICES.txt"
            "${PACKAGE_INSTALLER}/legal/THIRD_PARTY_NOTICES.txt"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${CMAKE_SOURCE_DIR}/licenses"
            "${PACKAGE_INSTALLER}/legal/licenses"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_BINARY_DIR}/generated-fomod/info.xml"
            "${PACKAGE_INSTALLER}/fomod/info.xml"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_SOURCE_DIR}/package/fomod/ModuleConfig.xml"
            "${PACKAGE_INSTALLER}/fomod/ModuleConfig.xml"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:MainMenuVideoPlayerOG>"
            "${PACKAGE_INSTALLER}/runtime/OG/F4SE/Plugins/MainMenuVideoPlayer.dll"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:MainMenuVideoPlayerNG>"
            "${PACKAGE_INSTALLER}/runtime/NG/F4SE/Plugins/MainMenuVideoPlayer.dll"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:MainMenuVideoPlayerAE>"
            "${PACKAGE_INSTALLER}/runtime/AE/F4SE/Plugins/MainMenuVideoPlayer.dll"
    COMMAND "${CMAKE_COMMAND}" -E chdir "${PACKAGE_INSTALLER}"
            "${CMAKE_COMMAND}" -E tar cf "${PACKAGE_ARCHIVE}" --format=zip --
            fomod common legal runtime
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    BYPRODUCTS "${PACKAGE_ARCHIVE}"
    DEPENDS
        MainMenuVideoPlayerOG
        MainMenuVideoPlayerNG
        MainMenuVideoPlayerAE
    COMMENT "Packaging the OG, NG, and AE DLLs in one FOMOD"
    VERBATIM
)
endif()
