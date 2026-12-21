find_package(Qt6 6.12.0 EXACT REQUIRED COMPONENTS Widgets Concurrent)

add_library(atribox-desktop STATIC artwork.cpp batch_edit.cpp batch_metadata.cpp collections.cpp commands.cpp cover_editor.cpp discovery.cpp editor.cpp filters.cpp import.cpp link_review.cpp game_list.cpp home.cpp library_window.cpp
                                   preferences.cpp backups.cpp journal.cpp privacy.cpp statistics.cpp
                                   metadata.cpp sessions.cpp saves.cpp save_rules.cpp sync.cpp)
if(WIN32)
    target_sources(atribox-desktop PRIVATE capture.cpp)
endif()
target_include_directories(atribox-desktop PUBLIC .)
target_link_libraries(atribox-desktop PUBLIC atribox-core Qt6::Widgets PRIVATE Qt6::Concurrent)
qt_add_executable(AtriBox WIN32 MACOSX_BUNDLE main.cpp)
target_link_libraries(AtriBox PRIVATE atribox-desktop)
set_target_properties(AtriBox PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

install(TARGETS AtriBox RUNTIME DESTINATION . BUNDLE DESTINATION .)
# 月幕等来源提供 WebP 封面，部署时只带界面实际使用的插件。
if(NOT TARGET Qt6::QWebpPlugin)
    message(FATAL_ERROR "Install Qt Image Formats or run cmake -P cmake/prepare-qt.cmake")
endif()
if(WIN32)
    # Windows 便携模式要求程序、Qt DLL 与 portable.flag 同目录。
    install(FILES $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Gui> $<TARGET_FILE:Qt6::Widgets>
                  $<TARGET_FILE:Qt6::Concurrent> DESTINATION .)
    install(FILES $<TARGET_FILE:Qt6::QWindowsIntegrationPlugin> DESTINATION platforms)
    install(FILES $<TARGET_FILE:Qt6::QJpegPlugin> $<TARGET_FILE:Qt6::QWebpPlugin> DESTINATION imageformats)
    install(FILES qt.conf DESTINATION .)
else()
    # 开发安装使用构建时的 Qt SDK，保留其库搜索路径。
    set_property(TARGET AtriBox PROPERTY INSTALL_RPATH "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_LIBS}")
endif()

if(BUILD_TESTING)
    add_executable(atribox-desktop-test "${PROJECT_SOURCE_DIR}/tests/desktop.cpp")
    target_link_libraries(atribox-desktop-test PRIVATE atribox-desktop)
    add_test(NAME desktop.library COMMAND atribox-desktop-test "$<TARGET_FILE:atribox-cli>")
    set_tests_properties(desktop.library PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        TIMEOUT 20)
    if(WIN32)
        set_tests_properties(desktop.library PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
    endif()
endif()
