# 保持两个程序同目录，便携模式共用 portable.flag。
find_package(Qt6 6.12.0 EXACT REQUIRED COMPONENTS Widgets Concurrent)

add_library(atribox-desktop STATIC artwork.cpp batch_edit.cpp collections.cpp discovery.cpp editor.cpp import.cpp game_list.cpp home.cpp library_window.cpp
                                   preferences.cpp backups.cpp journal.cpp privacy.cpp statistics.cpp
                                   metadata.cpp sessions.cpp saves.cpp save_rules.cpp sync.cpp)
if(WIN32)
    target_sources(atribox-desktop PRIVATE capture.cpp)
endif()
target_include_directories(atribox-desktop PUBLIC .)
target_link_libraries(atribox-desktop PUBLIC atribox-core Qt6::Widgets PRIVATE Qt6::Concurrent)
qt_add_executable(AtriBox WIN32 main.cpp)
target_link_libraries(AtriBox PRIVATE atribox-desktop)
set_target_properties(AtriBox PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

install(TARGETS AtriBox RUNTIME DESTINATION .)
# 月幕等来源提供 WebP 封面，部署时只带界面实际使用的插件。
if(NOT TARGET Qt6::QWebpPlugin)
    message(FATAL_ERROR "Install Qt Image Formats or run cmake -P cmake/prepare-qt.cmake")
endif()
install(FILES $<TARGET_FILE:Qt6::Core> $<TARGET_FILE:Qt6::Gui> $<TARGET_FILE:Qt6::Widgets>
              $<TARGET_FILE:Qt6::Concurrent> DESTINATION .)
install(FILES $<TARGET_FILE:Qt6::QWindowsIntegrationPlugin> DESTINATION platforms)
install(FILES $<TARGET_FILE:Qt6::QJpegPlugin> $<TARGET_FILE:Qt6::QWebpPlugin> DESTINATION imageformats)
install(FILES qt.conf DESTINATION .)

if(BUILD_TESTING)
    add_executable(atribox-desktop-test "${PROJECT_SOURCE_DIR}/tests/desktop.cpp")
    target_link_libraries(atribox-desktop-test PRIVATE atribox-desktop)
    add_test(NAME desktop.library COMMAND atribox-desktop-test "$<TARGET_FILE:atribox-cli>")
    set_tests_properties(desktop.library PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
        TIMEOUT 20)
endif()
