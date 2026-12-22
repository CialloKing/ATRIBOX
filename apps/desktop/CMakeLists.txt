find_package(Qt6 6.12.0 EXACT REQUIRED GLOBAL COMPONENTS Widgets Concurrent)

add_library(atribox-desktop STATIC
    artwork.cpp batch_edit.cpp batch_metadata.cpp collections.cpp commands.cpp cover_editor.cpp
    discovery.cpp editor.cpp filters.cpp game_list.cpp home.cpp import.cpp journal.cpp library_window.cpp
    link_review.cpp metadata.cpp preferences.cpp backups.cpp privacy.cpp save_rules.cpp saves.cpp
    sessions.cpp statistics.cpp sync.cpp)
if(WIN32)
    target_sources(atribox-desktop PRIVATE capture.cpp)
endif()
target_include_directories(atribox-desktop PUBLIC .)
target_link_libraries(atribox-desktop PUBLIC atribox-core Qt6::Widgets PRIVATE Qt6::Concurrent)
qt_add_executable(AtriBox WIN32 MACOSX_BUNDLE main.cpp)
target_link_libraries(AtriBox PRIVATE atribox-desktop)
set_target_properties(AtriBox PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
atribox_copy_runtime_dlls(AtriBox)

install(TARGETS AtriBox
    RUNTIME_DEPENDENCY_SET atribox-desktop-runtime
    RUNTIME DESTINATION . COMPONENT Desktop
    BUNDLE DESTINATION . COMPONENT Desktop)
# 月幕等来源提供 WebP 封面，部署时只带界面实际使用的插件。
if(NOT TARGET Qt6::QWebpPlugin)
    message(FATAL_ERROR "Install Qt Image Formats or run cmake -P cmake/prepare-qt.cmake")
endif()
if(WIN32)
    # Windows 便携模式要求程序、Qt DLL 与 portable.flag 同目录。
    install(FILES $<TARGET_FILE:Qt6::QWindowsIntegrationPlugin> DESTINATION platforms COMPONENT Desktop)
    install(FILES $<TARGET_FILE:Qt6::QJpegPlugin> $<TARGET_FILE:Qt6::QWebpPlugin>
        DESTINATION imageformats COMPONENT Desktop)
    install(FILES qt.conf DESTINATION . COMPONENT Desktop)
else()
    # 开发安装可复用 SDK，同时从安装目录载入共享核心和 vcpkg 运行库。
    if(APPLE)
        set_property(TARGET AtriBox APPEND PROPERTY INSTALL_RPATH "@executable_path/../../../")
    endif()
    set_property(TARGET AtriBox APPEND PROPERTY INSTALL_RPATH "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_LIBS}")
    if(UNIX AND NOT APPLE)
        # 平台插件通过相对目录查找，安装后启动和无显示器检查都需要随包提供。
        install(FILES
            $<TARGET_FILE:Qt6::QOffscreenIntegrationPlugin>
            $<TARGET_FILE:Qt6::QXcbIntegrationPlugin>
            DESTINATION platforms COMPONENT Desktop)
    endif()
endif()

if(BUILD_TESTING)
    add_executable(atribox-desktop-test "${PROJECT_SOURCE_DIR}/tests/desktop.cpp")
    target_link_libraries(atribox-desktop-test PRIVATE atribox-desktop)
    add_test(NAME desktop.library COMMAND atribox-desktop-test "$<TARGET_FILE:atribox-cli>")
    set_tests_properties(desktop.library PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        TIMEOUT 20)
    if(WIN32)
        # 只让主程序部署 Qt DLL。测试直接加载当前构建的核心库和 SDK，避免并行覆盖或使用旧副本。
        set_target_properties(atribox-desktop-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tests")
        set_property(TEST desktop.library PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:atribox-core>"
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
            "QT_PLUGIN_PATH=path_list_prepend:${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}")
    endif()
endif()
