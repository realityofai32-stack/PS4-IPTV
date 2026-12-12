# V7 Player (formerly V7 IPTV, PS4 IPTV) - production application (title IPTV00002).
#
# Playback foundation (Milestone B+): the pPlay stack proven on hardware in Phase 2 - libmpv 0.34.1,
# FFmpeg 5.0, SDL2 2.0.18 PS4 port, libcross2d - found and linked exactly like upstream pPlay.
# Configure with -DCMAKE_TOOLCHAIN_FILE=cmake/ps4-windows.cmake (see scripts/build-ps4iptv.ps1).

cmake_minimum_required(VERSION 3.22)

project(ps4iptv C CXX)

if (NOT PS4)
    message(FATAL_ERROR "PS4 only: configure with -DCMAKE_TOOLCHAIN_FILE=cmake/ps4-windows.cmake")
endif ()

# The application version: written here only. Everything else is derived from it - the in-app "v0.4.0" (About,
# Settings, Diagnostics, log), the User-Agent, and the PS4 APP_VER / VERSION of param.sfo ("XX.YY": MAJOR as two
# digits, then MINOR and PATCH as one digit each: 0.3.0 -> 00.30, 0.4.0 -> 00.40, 1.2.3 -> 01.23). APP_VER must
# grow with every release (the console refuses to install an older APP_VER over a newer one).
set(APP_VERSION "1.0.0")
set(PS4IPTV_CHECKPOINT "" CACHE STRING "Unique identifier of an isolated player checkpoint")
set(PS4IPTV_CHECKPOINT_VERSION "" CACHE STRING "Application version of the checkpoint")
if (PS4IPTV_CHECKPOINT)
    if (NOT PS4IPTV_CHECKPOINT MATCHES "^[A-Za-z0-9][A-Za-z0-9._-]+$" OR NOT PS4IPTV_CHECKPOINT_VERSION)
        message(FATAL_ERROR "A checkpoint requires a filename-safe identifier and an application version")
    endif ()
    set(APP_VERSION "${PS4IPTV_CHECKPOINT_VERSION}")
endif ()
# NG25: a release package's build identity (scripts/build-v7-release.sh: "R<n>-<hash of its inputs>"); it names the
# build in About, the log and the crash guards' records, like a checkpoint's, without a checkpoint's title and ID
set(PS4IPTV_RELEASE_ID "" CACHE STRING "Build identity of a release package (not a checkpoint)")
if (PS4IPTV_RELEASE_ID AND NOT PS4IPTV_RELEASE_ID MATCHES "^[A-Za-z0-9][A-Za-z0-9._-]+$")
    message(FATAL_ERROR "PS4IPTV_RELEASE_ID must be filename-safe")
endif ()
if (PS4IPTV_CHECKPOINT)
    set(PS4IPTV_BUILD_ID "${PS4IPTV_CHECKPOINT}")
else ()
    set(PS4IPTV_BUILD_ID "${PS4IPTV_RELEASE_ID}")
endif ()
include(cmake/app_version.cmake)
app_pkg_version("${APP_VERSION}" APP_PKG_VERSION)   # 0.5.0 -> 00.50 (v0.4.0 was published with 00.40)
# NG25: two editions from one codebase (src/app/edition.h, docs/ng25/EDITIONS.md). Lite (free) keeps the title every
# earlier release used, so it installs over v0.5.0 and the checkpoints; Premium has its own title, so both can be
# installed side by side. Both keep their data in /data/PS4IPTV/ (profiles, settings, history and downloads carry over
# from one to the other). Engineering checkpoints (PS4IPTV_CHECKPOINT) always install as IPTV00002.
set(V7_EDITION "premium" CACHE STRING "V7 Player edition: lite or premium")
set_property(CACHE V7_EDITION PROPERTY STRINGS lite premium)
if (NOT V7_EDITION STREQUAL "lite" AND NOT V7_EDITION STREQUAL "premium")
    message(FATAL_ERROR "V7_EDITION must be lite or premium, not '${V7_EDITION}'")
endif ()
if (V7_EDITION STREQUAL "premium" AND NOT PS4IPTV_CHECKPOINT)
    set(APP_TITLE_ID "IPTV00003")   # V7 Player Premium
    set(APP_PKG_TITLE "V7 Player Premium")
    set(APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon0-premium.png")
else ()
    set(APP_TITLE_ID "IPTV00002")   # unique: not PPLA00001 (pPlay), IPTV00001 (old experiment), IPTT00001 (test)
    set(APP_PKG_TITLE "V7 Player Lite")
    set(APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon0.png")
endif ()
# The content ID's last part stays the one v0.2.0 was published with (IV0001-IPTV00002_00-IPTV000020002000): the
# release PKG keeps its name and installs over v0.2.0 as an update (same content ID, higher APP_VER). add_pkg would
# otherwise derive it from APP_PKG_VERSION.
set(PKG_CONTENT_VERSION "0002000")

set(PLATFORM_PS4 ON CACHE BOOL "Sony PS4 target platform" FORCE)
set(PPLAY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/pplay-reference" CACHE PATH "pPlay checkout")
if (NOT EXISTS "${PPLAY_DIR}/libcross2d/CMakeLists.txt")
    message(FATAL_ERROR "pPlay checkout not found at ${PPLAY_DIR} - run scripts/build-pplay-reference.ps1 first")
endif ()

add_subdirectory("${PPLAY_DIR}/libcross2d" "${CMAKE_BINARY_DIR}/libcross2d")

# Keep the upstream source pristine. Replace only its SDL renderer TU with the
# attributed copy providing explicit, idempotent owner-thread graphics teardown.
get_target_property(_cross2d_sources cross2d SOURCES)
list(FILTER _cross2d_sources EXCLUDE REGEX "sdl2_renderer\\.cpp$")
set_property(TARGET cross2d PROPERTY SOURCES "${_cross2d_sources}")
target_sources(cross2d PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/sdl_renderer.cpp")
# 1.0.0: stb_image v2.34 (one upstream change reverted; third_party/stb/README.V7.txt) in place of libcross2d's v2.23,
# which decodes the posters providers and add-ons serve: found first for libcross2d (gl_texture.cpp compiles the
# decoder) and, through it, the app (src/images/image_decode.cpp). stb_image_write.h stays libcross2d's.
target_include_directories(cross2d BEFORE PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb")

list(APPEND CMAKE_MODULE_PATH "${PPLAY_DIR}/cmake")
find_package(BZip2 REQUIRED)
# NG19: libmpv with picture subtitles drawn as libass-format layers (scripts/mpv-ps4/build-libmpv-v7.sh: PacBrew's
# libmpv.a with only sd_lavc.c rebuilt, src/player/subtitle_layers.cpp supplies the layers). Empty: PacBrew's library,
# where picture subtitles (Blu-ray, DVB, DVD) cannot be drawn on the console (no precompiled shader for them).
set(PS4IPTV_MPV_LIBRARY "" CACHE FILEPATH "Use this libmpv.a instead of the sysroot's")
if (PS4IPTV_MPV_LIBRARY)
    if (NOT EXISTS "${PS4IPTV_MPV_LIBRARY}")
        message(FATAL_ERROR "libmpv not found: ${PS4IPTV_MPV_LIBRARY}")
    endif ()
    set(MPV_LIBRARY_mpv "${PS4IPTV_MPV_LIBRARY}" CACHE FILEPATH "" FORCE)
endif ()
find_package(MPV REQUIRED)
# FFmpeg 5.0 with HTTPS: PacBrew's recipe rebuilt with the https/tls protocols over mbedTLS
# (scripts/build-ffmpeg-tls.sh -> toolchain/ffmpeg-5.0-tls). Same version and options otherwise, so the prebuilt
# libmpv 0.34.1 links against it unchanged. Its libraries are found first (Findffmpeg keeps preset cache values).
# PS4IPTV_HWDEC (experimental HWDEC checkpoints): the FFmpeg variant with V7's h264_ps4 decoder wrapper
# (scripts/build-ffmpeg-tls.sh --hwdec -> toolchain/ffmpeg-5.0-tls-hwdec) and Settings > Playback > Hardware decoding.
option(PS4IPTV_HWDEC "Experimental PS4 hardware H.264 decoding (opt-in setting, off by default)" OFF)
option(PS4IPTV_HWDEC_VALIDATED "Experimental HWDG13-derived optional V7 adapter" OFF)
# NG15: everything for engineering, off in a consumer release: the Validation suite and its benches (src/player/bench),
# the bundled test clips, verbose log lines (LOG_V) and the extra pixel checks the screens run for the suite. The crash
# guards, the build-scoped logs and Settings > Diagnostics > Export diagnostics stay in every build.
option(PS4IPTV_ENGINEERING "Engineering diagnostics and the Validation suite (OFF: consumer release)" ON)
if (PS4IPTV_ENGINEERING AND PS4IPTV_HWDEC_VALIDATED)
    set(PS4IPTV_CONSOLE_TEST_DEFAULT ON)
else ()
    set(PS4IPTV_CONSOLE_TEST_DEFAULT OFF)
endif ()
option(PS4IPTV_CONSOLE_TEST "Show the automated validation suite in Settings" ${PS4IPTV_CONSOLE_TEST_DEFAULT})
if (PS4IPTV_CONSOLE_TEST AND NOT PS4IPTV_ENGINEERING)
    message(FATAL_ERROR "PS4IPTV_CONSOLE_TEST is engineering: it needs PS4IPTV_ENGINEERING")
endif ()
if (PS4IPTV_HWDEC_VALIDATED AND NOT PS4IPTV_HWDEC)
    message(FATAL_ERROR "Validated adapter requires PS4IPTV_HWDEC")
endif ()
set(PS4IPTV_FFMPEG_PREFIX "" CACHE PATH "Override the FFmpeg prefix for an isolated build")
if (PS4IPTV_FFMPEG_PREFIX)
    set(PS4IPTV_FFMPEG_TLS_DIR "${PS4IPTV_FFMPEG_PREFIX}")
elseif (PS4IPTV_HWDEC)
    set(PS4IPTV_FFMPEG_TLS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/toolchain/ffmpeg-5.0-tls-hwdec")
else ()
    set(PS4IPTV_FFMPEG_TLS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/toolchain/ffmpeg-5.0-tls")
endif ()
if (NOT EXISTS "${PS4IPTV_FFMPEG_TLS_DIR}/lib/libavformat.a")
    message(FATAL_ERROR "FFmpeg with HTTPS not found at ${PS4IPTV_FFMPEG_TLS_DIR} - run scripts/build-ffmpeg-tls.sh")
endif ()
foreach (_comp avfilter avcodec avformat avutil swscale swresample)
    set(${_comp}_INCLUDE_DIR "${PS4IPTV_FFMPEG_TLS_DIR}/include" CACHE PATH "" FORCE)
    set(${_comp}_LIBRARY "${PS4IPTV_FFMPEG_TLS_DIR}/lib/lib${_comp}.a" CACHE FILEPATH "" FORCE)
endforeach ()
find_package(ffmpeg COMPONENTS avfilter avcodec avformat avutil swscale swresample)
# V7 Player 1.0.0: PacBrew's FreeType 2.10.1, FriBidi 1.0.4 and libass 0.14.0 rebuilt from PacBrew's own recipes with
# four security fixes (scripts/build-media-libs-patched.sh, scripts/media-libs-patches/; same versions and headers).
# Linked in place of the sysroot's copies: libass by path, FreeType and FriBidi by a library folder searched before
# the sysroot's (libcross2d and libmpv name them as -lfreetype / -lfribidi)
set(PS4IPTV_MEDIA_LIBS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/toolchain/media-libs-ps4/prefix/lib" CACHE PATH
        "scripts/build-media-libs-patched.sh output (prefix/lib)")
foreach (_lib libass.a libfreetype.a libfribidi.a)
    if (NOT EXISTS "${PS4IPTV_MEDIA_LIBS_DIR}/${_lib}")
        message(FATAL_ERROR "the patched subtitle libraries are not built: run "
                "scripts/build-media-libs-patched.sh toolchain/media-libs-ps4 (expected ${PS4IPTV_MEDIA_LIBS_DIR}/${_lib})")
    endif ()
endforeach ()
set(ASS_LIBRARY "${PS4IPTV_MEDIA_LIBS_DIR}/libass.a" CACHE FILEPATH "" FORCE)
if (NOT CMAKE_EXE_LINKER_FLAGS MATCHES "^-L${PS4IPTV_MEDIA_LIBS_DIR} ")
    string(PREPEND CMAKE_EXE_LINKER_FLAGS "-L${PS4IPTV_MEDIA_LIBS_DIR} ")
endif ()
find_package(ass REQUIRED)
# FreeType (font coverage for the fallback fonts) and FriBidi (right-to-left text): already linked for libass
find_package(PkgConfig REQUIRED)
pkg_search_module(FREETYPE2 REQUIRED freetype2)

# build info: regenerated at every build (cmake/build_info.cmake), so the commit shown in About / Diagnostics / the log
# is always the one compiled - also after a commit without a new CMake configure run
set(BUILD_INFO_H "${CMAKE_CURRENT_BINARY_DIR}/generated/build_info.h")
add_custom_target(${PROJECT_NAME}_build_info
        COMMAND ${CMAKE_COMMAND} "-DSRC_DIR=${CMAKE_CURRENT_SOURCE_DIR}" "-DOUT_FILE=${BUILD_INFO_H}"
                "-DAPP_VERSION=${APP_VERSION}" "-DAPP_TITLE_ID=${APP_TITLE_ID}" "-DBUILD_TYPE=${CMAKE_BUILD_TYPE}"
                "-DCHECKPOINT_ID=${PS4IPTV_BUILD_ID}" "-DAPP_PKG_VERSION=${APP_PKG_VERSION}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_info.cmake"
        BYPRODUCTS "${BUILD_INFO_H}"
        VERBATIM)
execute_process(COMMAND ${CMAKE_COMMAND} "-DSRC_DIR=${CMAKE_CURRENT_SOURCE_DIR}" "-DOUT_FILE=${BUILD_INFO_H}"
        "-DAPP_VERSION=${APP_VERSION}" "-DAPP_TITLE_ID=${APP_TITLE_ID}" "-DBUILD_TYPE=${CMAKE_BUILD_TYPE}"
        "-DCHECKPOINT_ID=${PS4IPTV_BUILD_ID}" "-DAPP_PKG_VERSION=${APP_PKG_VERSION}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/build_info.cmake" COMMAND_ERROR_IS_FATAL ANY)

file(GLOB_RECURSE APP_SOURCES CONFIGURE_DEPENDS src/*.cpp)
# NG27-FIX1: the QR code of the Stremio sign-in (MIT, third_party/qrcodegen); it reports a too-long text by throwing,
# caught in src/ui/qr_code.cpp
list(APPEND APP_SOURCES third_party/qrcodegen/qrcodegen.cpp)
set_source_files_properties(third_party/qrcodegen/qrcodegen.cpp src/ui/qr_code.cpp PROPERTIES COMPILE_OPTIONS "-fexceptions")
# NG28: still WebP artwork (libwebp 1.6.0's decoder, BSD-3-Clause, third_party/libwebp/README.V7): compiled as
# upstream's own decoder library is (its warnings are not ours: -w, as stb's); WEBP_USE_THREAD guards its one-time set-up
file(GLOB V7_WEBP_SOURCES CONFIGURE_DEPENDS third_party/libwebp/src/*/*.c)
list(APPEND APP_SOURCES ${V7_WEBP_SOURCES})
set_source_files_properties(${V7_WEBP_SOURCES} PROPERTIES COMPILE_OPTIONS "-w" COMPILE_DEFINITIONS "WEBP_USE_THREAD")
list(FILTER APP_SOURCES EXCLUDE REGEX "/platform/sdl_renderer\\.cpp$")
list(FILTER APP_SOURCES EXCLUDE REGEX "/platform/audio_probe\\.cpp$")
# NG26: the diagnostic screens only builds that can open them have (consumer packages and checkpoints have neither):
# the text rendering test opens at launch in a Debug build with PS4IPTV_TEXT_TEST_AT_START, the hardware decoder's
# step-by-step test from Settings only with the experimental backend (PS4IPTV_HWDEC without HWDEC_VALIDATED)
if (NOT PS4IPTV_TEXT_TEST_AT_START)
    list(FILTER APP_SOURCES EXCLUDE REGEX "/screens/text_test_screen\\.cpp$")
endif ()
if (NOT PS4IPTV_HWDEC OR PS4IPTV_HWDEC_VALIDATED)
    list(FILTER APP_SOURCES EXCLUDE REGEX "/screens/hwdec_test_screen\\.cpp$")
endif ()
if (NOT PS4IPTV_CONSOLE_TEST)
    list(FILTER APP_SOURCES EXCLUDE REGEX "/(screens/console_test_screen|app/console_test)\\.cpp$")
    list(FILTER APP_SOURCES EXCLUDE REGEX "/player/bench/")
endif ()
if (PS4IPTV_HWDEC_VALIDATED)
    list(FILTER APP_SOURCES EXCLUDE REGEX "/hwdec/(broker|ffmpeg_bridge)\\.cpp$")
    list(APPEND APP_SOURCES src/player/hwdec/validated/platform.c src/player/hwdec/validated/native_modules.c)
else ()
    list(FILTER APP_SOURCES EXCLUDE REGEX "/hwdec/validated/")
endif ()
# unmodified pPlay sources needed by the pPlay Mpv wrapper (src/player/pplay)
set(PPLAY_UNMODIFIED_SOURCES "${PPLAY_DIR}/src/media_info.cpp" "${PPLAY_DIR}/src/utility.cpp")

add_executable(${PROJECT_NAME} ${APP_SOURCES} ${PPLAY_UNMODIFIED_SOURCES})
add_dependencies(${PROJECT_NAME} ${PROJECT_NAME}_build_info)
set_source_files_properties(${PPLAY_UNMODIFIED_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wno-extra")
# Video processing: the pixel code in the AVX form of its 128-bit instructions (never wider), for which the console's
# processor needs fewer cycles (10-18 % for most of these loops in llvm-mca's model of it). Only these files:
# session.cpp asks the processor and the system for AVX before it uses them (V7_ENHANCE_AVX).
set_source_files_properties(src/player/enhance/image.cpp src/player/enhance/motion.cpp
        PROPERTIES COMPILE_OPTIONS "-mavx;-mprefer-vector-width=128;-mtune=btver2")
target_compile_definitions(${PROJECT_NAME} PRIVATE V7_ENHANCE_AVX=1)
target_include_directories(${PROJECT_NAME} PRIVATE
        src
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
        "${PPLAY_DIR}/src"
        third_party/libwebp
        ${MPV_INCLUDE_DIRS} ${ASS_INCLUDE_DIRS} ${FFMPEG_INCLUDE_DIRS} ${BZIP2_INCLUDE_DIR} ${FREETYPE2_INCLUDE_DIRS})
target_compile_options(${PROJECT_NAME} PRIVATE -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
# same language level as libcross2d (CMAKE_CXX_STANDARD 17) and the host tests (/std:c++17)
set_target_properties(${PROJECT_NAME} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON)
# text rendering test screen at launch: a Debug-only diagnostic (hardware Checkpoint 1). Release builds never
# open it by themselves (NG26: other builds leave the screen out). scripts/verify-ps4iptv.ps1 checks that a release
# build was configured without it.
option(PS4IPTV_TEXT_TEST_AT_START "Debug builds only: show the text rendering test screen at launch" OFF)
if (PS4IPTV_TEXT_TEST_AT_START)
    if (NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
        message(FATAL_ERROR "PS4IPTV_TEXT_TEST_AT_START is a Debug-only diagnostic and cannot be used in a "
                "${CMAKE_BUILD_TYPE} build")
    endif ()
    target_compile_definitions(${PROJECT_NAME} PRIVATE PS4IPTV_TEXT_TEST_AT_START=1)
endif ()
if (CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_compile_definitions(${PROJECT_NAME} PRIVATE PS4IPTV_DEBUG=1)
endif ()
if (PS4IPTV_HWDEC)
    target_compile_definitions(${PROJECT_NAME} PRIVATE PS4IPTV_HWDEC=1)
endif ()
if (PS4IPTV_CONSOLE_TEST)
    target_compile_definitions(${PROJECT_NAME} PRIVATE PS4IPTV_CONSOLE_TEST=1)
endif ()
if (PS4IPTV_ENGINEERING)
    target_compile_definitions(${PROJECT_NAME} PRIVATE PS4IPTV_ENGINEERING=1)
endif ()

target_compile_definitions(${PROJECT_NAME} PRIVATE V7_EDITION_PREMIUM=$<IF:$<STREQUAL:${V7_EDITION},premium>,1,0>)
if (PS4IPTV_HWDEC_VALIDATED)
    target_compile_definitions(${PROJECT_NAME} PRIVATE PS4IPTV_HWDEC_VALIDATED=1 _GNU_SOURCE)
    target_compile_options(${PROJECT_NAME} PRIVATE -Wno-unused-function -Wno-misleading-indentation)
    target_link_libraries(${PROJECT_NAME} SceSysmodule SceSystemService)
    target_link_options(${PROJECT_NAME} PRIVATE "-Map=${CMAKE_BINARY_DIR}/ps4iptv.map")
    set_target_properties(${PROJECT_NAME} PROPERTIES C_STANDARD 11)
endif ()
if (PS4IPTV_CHECKPOINT)
    set(APP_PKG_TITLE "V7 Player ${PS4IPTV_CHECKPOINT}")
endif ()
# every abort() leaves a record of where it came from (src/platform/termination.cpp)
target_link_options(${PROJECT_NAME} PRIVATE "--wrap=abort")
# NG24 diagnostic (src/player/subtitle_probe.cpp): the console's first subtitle picture of a film and the libc heap
# the fonts folder served from memory (player/subtitle_font_cache.h Folder): ass_set_fonts_dir / ass_set_fonts
foreach (_wrapped sub_get_bitmaps ass_render_frame FT_New_Face FT_New_Memory_Face sceLibcMspaceCreate ass_set_fonts_dir
         ass_set_fonts)
    target_link_options(${PROJECT_NAME} PRIVATE "--wrap=${_wrapped}")
endforeach ()
# NG28FIX1K2 (src/platform/audio_watch.h): SDL's sound thread at V7's priority, and what it gives the sound output
foreach (_wrapped SDL_SetThreadPriority sceAudioOutOpen sceAudioOutOutput)
    target_link_options(${PROJECT_NAME} PRIVATE "--wrap=${_wrapped}")
endforeach ()
# NG27: the native torrent engine - libtorrent-rasterbar 2.0.16 (BSD-3-Clause) with Boost 1.86.0 headers (BSL-1.0),
# built by scripts/build-libtorrent.sh with the PS4 patch. Only src/torrent/engine.cpp includes its headers, and it
# is compiled exactly like the library: the console's network constants forced in front (ps4_net_compat.h: the
# OpenOrbis headers carry Linux values for several socket options) and the same definitions (defines.txt: libtorrent's
# and Asio's ABI depend on them). docs/ng27/TORRENT-ENGINE.md.
set(PS4IPTV_LIBTORRENT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/toolchain/libtorrent-ps4" CACHE PATH
        "scripts/build-libtorrent.sh output (lib/, include/, boost/)")
if (NOT EXISTS "${PS4IPTV_LIBTORRENT_DIR}/lib/libtorrent-rasterbar.a")
    message(FATAL_ERROR "libtorrent for the PS4 is not built: run scripts/build-libtorrent.sh "
            "(expected ${PS4IPTV_LIBTORRENT_DIR}/lib/libtorrent-rasterbar.a)")
endif ()
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/scripts/libtorrent-ps4/defines.txt" _lt_lines)
set(LIBTORRENT_DEFINITIONS "")
foreach (_line ${_lt_lines})
    string(REGEX REPLACE "#.*$" "" _line "${_line}")
    string(STRIP "${_line}" _line)
    if (NOT _line STREQUAL "")
        list(APPEND LIBTORRENT_DEFINITIONS "${_line}")
    endif ()
endforeach ()
# No folder of the build machine in the package (as scripts/build-libtorrent.sh): __FILE__ relative to the repository
# (-fmacro-prefix-map), Boost's error locations empty (BOOST_DISABLE_CURRENT_LOCATION: clang 12 does not remap
# __builtin_FILE())
set_source_files_properties(src/torrent/engine.cpp PROPERTIES
        COMPILE_OPTIONS "-fmacro-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}/=;-include;${CMAKE_CURRENT_SOURCE_DIR}/scripts/libtorrent-ps4/ps4_net_compat.h;-fexceptions;-isystem;${PS4IPTV_LIBTORRENT_DIR}/include;-isystem;${PS4IPTV_LIBTORRENT_DIR}/boost"
        COMPILE_DEFINITIONS "${LIBTORRENT_DEFINITIONS};BOOST_DISABLE_CURRENT_LOCATION")
target_link_libraries(${PROJECT_NAME} "${PS4IPTV_LIBTORRENT_DIR}/lib/libtorrent-rasterbar.a")

# pPlay PS4 link libraries (playback stack) + libcurl/mbedTLS for the Xtream API
target_link_libraries(${PROJECT_NAME}
        cross2d
        ${MPV_LIBRARY} ${ASS_LIBRARIES} ${FFMPEG_LIBRARIES} ${BZIP2_LIBRARIES}
        opus freetype fribidi png bz2
        curl mbedtls mbedx509 mbedcrypto z
        SceNet)

###################
# PKG
###################
set(PKG_ROMFS "${CMAKE_BINARY_DIR}/pkg_romfs")
file(GLOB_RECURSE PKG_PPLAY_INPUTS CONFIGURE_DEPENDS LIST_DIRECTORIES false
        "${PPLAY_DIR}/data/ps4/romfs/sce_module/*" "${PPLAY_DIR}/data/ps4/romfs/sce_sys/about/*")
set(PKG_INPUTS ${PKG_PPLAY_INPUTS}
        "${APP_ICON}"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/pic1.png"
        "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" "${CMAKE_CURRENT_SOURCE_DIR}/NOTICE"
        "${CMAKE_CURRENT_SOURCE_DIR}/docs/SOURCE.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/inter/Inter-Regular.ttf"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/inter/Inter-SemiBold.ttf"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts-fallback/DejaVuSans.ttf"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts-fallback/DroidSansFallback.ttf"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts-subtitles/V7Subtitles.ttf"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cacert/cacert.pem")
add_custom_target(${PROJECT_NAME}_data
        COMMAND ${CMAKE_COMMAND} -E remove_directory "${PKG_ROMFS}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${PKG_ROMFS}/sce_sys" "${PKG_ROMFS}/assets/fonts"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${PPLAY_DIR}/data/ps4/romfs/sce_module" "${PKG_ROMFS}/sce_module"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${PPLAY_DIR}/data/ps4/romfs/sce_sys/about" "${PKG_ROMFS}/sce_sys/about"
        # the home-screen icon and the system's start image (assets/make_brand.sh renders both from the app's own
        # brand geometry; pic1 is the neutral start image)
        COMMAND ${CMAKE_COMMAND} -E copy "${APP_ICON}" "${PKG_ROMFS}/sce_sys/icon0.png"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/assets/pic1.png" "${PKG_ROMFS}/sce_sys/pic1.png"
        COMMAND ${CMAKE_COMMAND} -E copy
                "${CMAKE_CURRENT_SOURCE_DIR}/third_party/inter/Inter-Regular.ttf"
                "${CMAKE_CURRENT_SOURCE_DIR}/third_party/inter/Inter-SemiBold.ttf"
                "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts-fallback/DejaVuSans.ttf"
                "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts-fallback/DroidSansFallback.ttf"
                "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fonts-subtitles/V7Subtitles.ttf"
                "${CMAKE_CURRENT_SOURCE_DIR}/third_party/instrument-serif/InstrumentSerif-Regular.ttf"
                "${PKG_ROMFS}/assets/fonts/"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cacert/cacert.pem" "${PKG_ROMFS}/assets/cacert.pem"
        # NG25: every package carries its licence, the notices and where its source is (GPL-3.0 section 6)
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" "${PKG_ROMFS}/LICENSE.txt"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/NOTICE" "${PKG_ROMFS}/NOTICE.txt"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/docs/SOURCE.txt" "${PKG_ROMFS}/SOURCE.txt"
        VERBATIM)

if (PS4IPTV_HWDEC_VALIDATED AND PS4IPTV_CONSOLE_TEST)   # NG25: the test clips are the Validation suite's only
    set(VALIDATION_README "${CMAKE_CURRENT_SOURCE_DIR}/tests/v7-ng3/README.txt")
    if (PS4IPTV_CHECKPOINT)
        set(VALIDATION_README "${CMAKE_CURRENT_SOURCE_DIR}/tests/v7-ng3-recovery/CONSOLE.txt")
    endif ()
    if (PS4IPTV_CHECKPOINT MATCHES "^NG4-")
        set(VALIDATION_README "${CMAKE_CURRENT_SOURCE_DIR}/tests/v7-ng4/CONSOLE.txt")
    endif ()
    if (PS4IPTV_CHECKPOINT MATCHES "^NG5-")
        set(VALIDATION_README "${CMAKE_CURRENT_SOURCE_DIR}/tests/v7-ng5/CONSOLE.txt")
    endif ()
    file(GLOB_RECURSE PKG_VALIDATION_INPUTS CONFIGURE_DEPENDS LIST_DIRECTORIES false
            "${CMAKE_CURRENT_SOURCE_DIR}/build/v7-hwdec-player-1-media/*")
    list(APPEND PKG_INPUTS ${PKG_VALIDATION_INPUTS} "${VALIDATION_README}")
    add_custom_command(TARGET ${PROJECT_NAME}_data POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
          "${CMAKE_CURRENT_SOURCE_DIR}/build/v7-hwdec-player-1-media" "${PKG_ROMFS}/assets/hw-validation"
        COMMAND ${CMAKE_COMMAND} -E copy "${VALIDATION_README}" "${PKG_ROMFS}/README.txt"
        COMMAND ${CMAKE_COMMAND} -E copy "${VALIDATION_README}" "${PKG_ROMFS}/assets/hw-validation/README.txt"
        VERBATIM)
endif ()
add_self(${PROJECT_NAME})

# credential guard: runs after the executable and the romfs exist, before the PKG is built
add_custom_target(${PROJECT_NAME}_credential_guard
        COMMAND ${CMAKE_COMMAND}
                "-DSCAN_DIR=${PKG_ROMFS}"
                "-DSCAN_FILES=${CMAKE_BINARY_DIR}/eboot.bin|${CMAKE_BINARY_DIR}/${PROJECT_NAME}"
                "-DSECRET_SOURCES=${CMAKE_CURRENT_SOURCE_DIR}/config/test_streams.txt|${CMAKE_CURRENT_SOURCE_DIR}/config/forbidden_strings.txt"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/scan_credentials.cmake"
        VERBATIM)
add_dependencies(${PROJECT_NAME}_credential_guard ${PROJECT_NAME}_data ${PROJECT_NAME}_self)

add_pkg(${PROJECT_NAME} "${PKG_ROMFS}" ${APP_TITLE_ID} "${APP_PKG_TITLE}" ${APP_PKG_VERSION})
add_dependencies(${PROJECT_NAME}_pkg ${PROJECT_NAME}_credential_guard)
