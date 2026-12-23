# Opus and Vorbis (BSD-3-Clause) for the codec preview, from Xiph's own sources, linked
# in statically. Every symbol stays hidden, so a host with its own copy never meets ours.

function(keel_add_codec_libraries)
    # Seen by Opus's own CMakeLists.txt; ordinary variables, so nothing here reaches the rest.
    set(BUILD_TESTING OFF)
    set(BUILD_SHARED_LIBS OFF)
    set(OPUS_BUILD_TESTING OFF)
    set(OPUS_BUILD_PROGRAMS OFF)
    set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF)
    set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF)
    # Plain C everywhere: one source for both halves of a universal Mac build, and the same
    # decoded samples on every machine.
    set(OPUS_DISABLE_INTRINSICS ON)
    set(OPUS_STATIC_RUNTIME ON)

    FetchContent_Declare(opus
        GIT_REPOSITORY https://github.com/xiph/opus.git
        GIT_TAG        v1.6.1
        GIT_SHALLOW    TRUE
        EXCLUDE_FROM_ALL)
    # Ogg and Vorbis are fetched only: their CMake files want an installed Ogg.
    FetchContent_Declare(ogg
        GIT_REPOSITORY https://github.com/xiph/ogg.git
        GIT_TAG        v1.3.6
        GIT_SHALLOW    TRUE
        SOURCE_SUBDIR  fetched-only)
    FetchContent_Declare(vorbis
        GIT_REPOSITORY https://github.com/xiph/vorbis.git
        GIT_TAG        v1.3.7
        GIT_SHALLOW    TRUE
        SOURCE_SUBDIR  fetched-only)
    FetchContent_MakeAvailable(opus ogg vorbis)

    # What Ogg's configure step would write (used on Linux only; the other systems' types
    # are in Ogg's own os_types.h).
    set(INCLUDE_INTTYPES_H 0)
    set(INCLUDE_STDINT_H 1)
    set(INCLUDE_SYS_TYPES_H 0)
    foreach(bits 16 32 64)
        set(SIZE${bits} int${bits}_t)
        set(USIZE${bits} uint${bits}_t)
    endforeach()
    configure_file(${ogg_SOURCE_DIR}/include/ogg/config_types.h.in
                   ${CMAKE_BINARY_DIR}/ogg-config/ogg/config_types.h @ONLY)

    set(sources ${ogg_SOURCE_DIR}/src/bitwise.c ${ogg_SOURCE_DIR}/src/framing.c)
    foreach(name mdct smallft block envelope window lsp lpc analysis synthesis psy info floor1
                 floor0 res0 mapping0 registry codebook sharedbook lookup bitrate vorbisenc)
        list(APPEND sources ${vorbis_SOURCE_DIR}/lib/${name}.c)
    endforeach()
    add_library(keel_vorbis STATIC ${sources})
    target_include_directories(keel_vorbis
        SYSTEM PUBLIC ${ogg_SOURCE_DIR}/include ${vorbis_SOURCE_DIR}/include ${CMAKE_BINARY_DIR}/ogg-config
        PRIVATE ${vorbis_SOURCE_DIR}/lib)
    if(NOT MSVC)
        target_link_libraries(keel_vorbis PUBLIC m)
    endif()

    # opus.h marks its functions exported; ours must not leave the plug-in.
    target_compile_definitions(opus PRIVATE "OPUS_EXPORT=")

    foreach(library opus keel_vorbis)
        set_target_properties(${library} PROPERTIES C_VISIBILITY_PRESET hidden POSITION_INDEPENDENT_CODE ON)
        if(MSVC)
            target_compile_options(${library} PRIVATE /w)
        else()
            target_compile_options(${library} PRIVATE -w)
            # Old C with its own arithmetic habits: memory errors still count here, UB style doesn't.
            if(KEEL_SANITIZE MATCHES "undefined")
                target_compile_options(${library} PRIVATE -fno-sanitize=undefined)
            endif()
        endif()
    endforeach()
endfunction()

keel_add_codec_libraries()
