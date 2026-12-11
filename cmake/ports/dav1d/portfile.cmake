# Upstream dav1d, but configured as a Meson cross build. vcpkg's Meson helper decides whether to
# cross-compile by matching CPU families ("x86_64" matches "x86"), so it treats a Windows target
# built on Linux as native: Meson then links its test program with the host linker and tries to
# run it. This replaces only the configure step with one that passes a cross file built from the
# triplet's toolchain (the flags vcpkg detects from it), compiling through bin/clang-cl.
# On a Windows host (CI) the upstream port works as is, so it is used unchanged.
set(_upstream_port "${VCPKG_ROOT_DIR}/ports/dav1d")
file(READ "${_upstream_port}/portfile.cmake" _portfile)
if(CMAKE_HOST_WIN32)
    set(_patched_portfile "${CURRENT_BUILDTREES_DIR}/mmvp-portfile.cmake")
    string(REPLACE "\${CMAKE_CURRENT_LIST_DIR}" "${_upstream_port}" _portfile "${_portfile}")
    file(WRITE "${_patched_portfile}" "${_portfile}")
    set(CURRENT_PORT_DIR "${_upstream_port}")
    include("${_patched_portfile}")
    return()
endif()
string(REPLACE "vcpkg_configure_meson(" "mmvp_configure_meson_cross(" _portfile "${_portfile}")
string(REPLACE "\${CMAKE_CURRENT_LIST_DIR}" "${_upstream_port}" _portfile "${_portfile}")

function(mmvp_meson_array out_var flags)
    separate_arguments(items NATIVE_COMMAND "${flags}")
    set(result ${ARGN})
    foreach(item IN LISTS items)
        string(REPLACE "'" "\\'" item "${item}")
        list(APPEND result "'${item}'")
    endforeach()
    list(JOIN result ", " result)
    set(${out_var} "[${result}]" PARENT_SCOPE)
endfunction()

function(mmvp_configure_meson_cross)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "SOURCE_PATH" "OPTIONS")
    if(NOT VCPKG_BUILD_TYPE STREQUAL "release")
        message(FATAL_ERROR "The MMVP dav1d overlay builds release only (set VCPKG_BUILD_TYPE release).")
    endif()

    vcpkg_cmake_get_vars(cmake_vars_file)
    include("${cmake_vars_file}")
    vcpkg_find_acquire_program(MESON)
    vcpkg_find_acquire_program(NINJA)
    get_filename_component(ninja_dir "${NINJA}" DIRECTORY)
    vcpkg_add_to_path(PREPEND "${ninja_dir}")

    if(VCPKG_TARGET_ARCHITECTURE STREQUAL "x86")
        set(cpu_family x86)
        set(cpu i686)
    elseif(VCPKG_TARGET_ARCHITECTURE STREQUAL "x64")
        set(cpu_family x86_64)
        set(cpu x86_64)
    else()
        message(FATAL_ERROR "Unsupported architecture ${VCPKG_TARGET_ARCHITECTURE}")
    endif()

    # The flags go into the compiler command itself: Meson runs some probes (the /showIncludes
    # prefix) with the bare compiler, which needs the target and the MSVC include paths.
    mmvp_meson_array(c_command "${VCPKG_DETECTED_CMAKE_C_FLAGS} ${VCPKG_DETECTED_CMAKE_C_FLAGS_RELEASE}"
        "'${CMAKE_CURRENT_FUNCTION_LIST_DIR}/bin/clang-cl'")
    mmvp_meson_array(c_link_args
        "${VCPKG_DETECTED_CMAKE_EXE_LINKER_FLAGS} ${VCPKG_DETECTED_CMAKE_EXE_LINKER_FLAGS_RELEASE}")

    set(cross_file "${CURRENT_BUILDTREES_DIR}/meson-cross-${TARGET_TRIPLET}.ini")
    file(WRITE "${cross_file}" "\
[binaries]
c = ${c_command}
c_ld = '${VCPKG_DETECTED_CMAKE_LINKER}'
ar = '${VCPKG_DETECTED_CMAKE_AR}'
nasm = 'nasm'

[host_machine]
system = 'windows'
cpu_family = '${cpu_family}'
cpu = '${cpu}'
endian = 'little'

[properties]
needs_exe_wrapper = true

[built-in options]
c_link_args = ${c_link_args}
b_vscrt = 'md'
")

    set(build_dir "${CURRENT_BUILDTREES_DIR}/${TARGET_TRIPLET}-rel")
    file(REMOVE_RECURSE "${build_dir}")
    file(MAKE_DIRECTORY "${build_dir}")
    message(STATUS "Configuring ${TARGET_TRIPLET}-rel (Meson cross build)")
    vcpkg_execute_required_process(
        COMMAND ${MESON} setup ${arg_OPTIONS}
            --cross-file "${cross_file}"
            --backend ninja --wrap-mode nodownload
            -Dbuildtype=plain -Ddebug=false -Doptimization=plain
            --prefix "${CURRENT_PACKAGES_DIR}" --libdir lib
            "${arg_SOURCE_PATH}"
        WORKING_DIRECTORY "${build_dir}"
        LOGNAME config-${TARGET_TRIPLET}-rel
        SAVE_LOG_FILES meson-logs/meson-log.txt
    )
endfunction()

set(_patched_portfile "${CURRENT_BUILDTREES_DIR}/mmvp-portfile.cmake")
file(WRITE "${_patched_portfile}" "${_portfile}")
set(CURRENT_PORT_DIR "${_upstream_port}")
include("${_patched_portfile}")
