# Desktop companion only. Never stage a game archive, user roster or profiles.
set(lite_programs dmspeaks_lite dmspeaks_speech dmspeaks_voices)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_target_properties(${lite_programs} PROPERTIES
        INSTALL_RPATH "$ORIGIN/../lib")
endif()
install(TARGETS ${lite_programs} RUNTIME DESTINATION "bin")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/studio_request_limits.json"
        DESTINATION "bin")

# A trusted, explicit Windows CLI directory is optional. Qt Multimedia's
# decoder libraries are separate from the FFmpeg executables used for speech.
if(WIN32)
    set(LITE_FFMPEG_BIN "" CACHE PATH "Trusted directory containing ffmpeg.exe and ffprobe.exe")
    if(LITE_FFMPEG_BIN)
        foreach(tool ffmpeg ffprobe)
            if(NOT EXISTS "${LITE_FFMPEG_BIN}/${tool}.exe")
                message(FATAL_ERROR "Missing ${tool}.exe in LITE_FFMPEG_BIN")
            endif()
            install(PROGRAMS "${LITE_FFMPEG_BIN}/${tool}.exe"
                    DESTINATION "bin")
        endforeach()
        # Name encoding uses the application folder, even in a build-tree
        # test. Stage only the explicitly configured tools, never a PATH hit.
        add_custom_target(lite_speech_tools
            COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:dmspeaks_lite>"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${LITE_FFMPEG_BIN}/ffmpeg.exe" "${LITE_FFMPEG_BIN}/ffprobe.exe"
                "$<TARGET_FILE_DIR:dmspeaks_lite>"
            VERBATIM)
        add_dependencies(dmspeaks_lite lite_speech_tools)
    endif()
    qt_generate_deploy_app_script(
        TARGET dmspeaks_lite OUTPUT_SCRIPT lite_deploy NO_TRANSLATIONS
        DEPLOY_TOOL_OPTIONS --include-plugins qoffscreen)
    install(SCRIPT "${lite_deploy}")
else()
    set(LITE_X11_LIB_DIR "" CACHE PATH "Optional supplemental Linux XCB runtime library directory")
    # The build tree uses the development kit. Only the installed tree has
    # plugins relative to bin. Keep the two configurations separate.
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/qt.conf"
        CONTENT "[Paths]\nPrefix = $<TARGET_FILE_DIR:Qt6::Core>/..\nPlugins = plugins\n")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/installed-qt.conf" "[Paths]\nPrefix = ..\nPlugins = plugins\n")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/installed-qt.conf" DESTINATION bin RENAME qt.conf)
    install(CODE "
        set(x11_dir \"${LITE_X11_LIB_DIR}\")
        set(qt_lib \"$<TARGET_FILE_DIR:Qt6::Core>\")
        set(qt_plugins \"$<TARGET_FILE_DIR:Qt6::Core>/../plugins\")
        set(programs \"$<TARGET_FILE:dmspeaks_lite>\" \"$<TARGET_FILE:dmspeaks_voices>\" \"$<TARGET_FILE:dmspeaks_speech>\")
        include(\"${CMAKE_CURRENT_LIST_DIR}/deploy_linux.cmake\")
    ")
endif()
