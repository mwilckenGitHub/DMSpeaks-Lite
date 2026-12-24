# Qt's default Linux deployment installs symlink chains. On an SMB share
# copy each needed kit file once under the loader's requested SONAME.
cmake_minimum_required(VERSION 3.21)
set(plugins "")
foreach(pattern platforms/libqoffscreen platforms/libqxcb platforms/libqwayland*
        xcbglintegrations/* wayland-*/* imageformats/* tls/* multimedia/libffmpegmediaplugin)
    file(GLOB group "${qt_plugins}/${pattern}.so")
    list(APPEND plugins ${group})
endforeach()
foreach(name platforms/libqoffscreen platforms/libqxcb imageformats/libqjpeg multimedia/libffmpegmediaplugin)
    if(NOT "${qt_plugins}/${name}.so" IN_LIST plugins)
        message(FATAL_ERROR "Required Qt plugin missing: ${name}")
    endif()
endforeach()

file(GET_RUNTIME_DEPENDENCIES
    EXECUTABLES ${programs}
    MODULES ${plugins}
    RESOLVED_DEPENDENCIES_VAR dependencies
    UNRESOLVED_DEPENDENCIES_VAR unresolved)
# On minimal Linux hosts only bundle missing XCB libraries from the
# explicitly supplied support kit. Do not pull in its GL drivers or libc.
foreach(lib IN LISTS unresolved)
    if(NOT x11_dir OR NOT lib MATCHES "^lib(xcb-[a-z-]+|xkbcommon-x11)[.]so[.][0-9]+$" OR
            NOT EXISTS "${x11_dir}/${lib}")
        message(FATAL_ERROR "Missing runtime dependency: ${lib}")
    endif()
    file(REAL_PATH "${x11_dir}/${lib}" real)
    file(INSTALL "${real}" DESTINATION "${CMAKE_INSTALL_PREFIX}/lib" RENAME "${lib}")
endforeach()
file(REAL_PATH "${qt_lib}" kit)
foreach(lib IN LISTS dependencies)
    file(REAL_PATH "${lib}" real)
    cmake_path(IS_PREFIX kit "${real}" NORMALIZE from_kit)
    if(from_kit)
        get_filename_component(soname "${lib}" NAME)
        file(INSTALL "${real}" DESTINATION "${CMAKE_INSTALL_PREFIX}/lib" RENAME "${soname}")
    endif()
endforeach()
foreach(plugin IN LISTS plugins)
    file(RELATIVE_PATH rel "${qt_plugins}" "${plugin}")
    get_filename_component(group "${rel}" DIRECTORY)
    file(INSTALL "${plugin}" DESTINATION "${CMAKE_INSTALL_PREFIX}/plugins/${group}")
endforeach()
