set(qt_prefix "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
find_package(Qt6 6.12.1 EXACT CONFIG REQUIRED GLOBAL COMPONENTS Widgets Concurrent Network
    PATHS "${qt_prefix}/share/Qt6" NO_DEFAULT_PATH)

add_library(atribox-widgets STATIC
    components/appearance.cpp components/feedback.cpp components/layouts.cpp
    components/motion.cpp components/settings_group.cpp components/widgets.cpp)
set_target_properties(atribox-widgets PROPERTIES AUTOMOC ON)
target_include_directories(atribox-widgets PUBLIC .)
target_link_libraries(atribox-widgets PUBLIC Qt6::Widgets)
qt_add_resources(atribox-widgets controls
    PREFIX "/" BASE components FILES components/controls.qss)

# 预览只链接组件库，按需构建，不安装到玩家目录。
add_executable(atribox-widget-gallery WIN32 EXCLUDE_FROM_ALL gallery.cpp)
target_link_libraries(atribox-widget-gallery PRIVATE atribox-widgets)
set_target_properties(atribox-widget-gallery PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/gallery")
atribox_copy_runtime_dlls(atribox-widget-gallery)
file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/gallery/qt.conf"
    CONTENT "[Paths]\nPlugins=$<TARGET_FILE_DIR:Qt6::QOffscreenIntegrationPlugin>/..\n")

add_library(atribox-desktop STATIC
    accounts.cpp artwork.cpp bangumi.cpp batch_edit.cpp batch_metadata.cpp cast.cpp collections.cpp commands.cpp cover_editor.cpp
    details.cpp detail_tabs.cpp devices.cpp discovery.cpp editor.cpp filters.cpp game_list.cpp home.cpp import.cpp journal.cpp library_window.cpp
    link_review.cpp metadata.cpp metadata_covers.cpp navigation.cpp oauth.cpp preferences.cpp backups.cpp privacy.cpp save_rules.cpp saves.cpp
    sessions.cpp statistics.cpp reports.cpp report_image.cpp png_rows.c sync.cpp sync_center.cpp library_sync.cpp theme.cpp theme_editor.cpp
    ui.cpp)
if(WIN32)
    target_sources(atribox-desktop PRIVATE batch_rules.cpp capture.cpp installation.cpp login.cpp progress.cpp save_monitor.cpp)
    target_link_libraries(atribox-desktop PRIVATE ole32 shell32)
endif()
target_include_directories(atribox-desktop PUBLIC .)
target_link_libraries(atribox-desktop PUBLIC atribox-core atribox-widgets PRIVATE Qt6::Concurrent Qt6::Network PNG::PNG)
# 仅内置公开应用 ID，分发包中不能放入密钥。旧构建目录中已缓存的空值也使用默认配置。
set(default_NEXTMOE_CLIENT_ID "b452c73f31495dd054aab486331af838")
set(default_HIKARINAGI_CLIENT_ID "hkn_0Y_Q_EA0sL9RdOfh")
foreach(site IN ITEMS NEXTMOE HIKARINAGI)
    set(ATRIBOX_${site}_CLIENT_ID "" CACHE STRING "Override public OAuth client ID for ${site}")
    set(client_id "${ATRIBOX_${site}_CLIENT_ID}")
    if("${client_id}" STREQUAL "")
        set(client_id "${default_${site}_CLIENT_ID}")
    endif()
    string(LENGTH "${client_id}" id_length)
    if(id_length GREATER 256 OR NOT "${client_id}" MATCHES "^[A-Za-z0-9._~-]+$" OR
       "${client_id}" MATCHES "^(nmk_|tgal_live_)")
        message(FATAL_ERROR "Invalid public OAuth client ID for ${site}")
    endif()
    list(APPEND oauth_definitions ATRIBOX_${site}_CLIENT_ID="${client_id}")
endforeach()
set_property(SOURCE preferences.cpp APPEND PROPERTY COMPILE_DEFINITIONS ATRIBOX_VERSION="${PROJECT_VERSION}")
set_property(SOURCE oauth.cpp APPEND PROPERTY COMPILE_DEFINITIONS ${oauth_definitions})
qt_add_resources(atribox-desktop pages PREFIX "/" FILES desktop.qss)
qt_add_resources(atribox-desktop brand
    PREFIX "/" BASE "${PROJECT_SOURCE_DIR}/apps" FILES ../icons/carrot.png)
if(APPLE)
    # 让 CMake 统一收集共享库。vcpkg 的应用包副本会把依赖改到 Frameworks，覆盖 CLI 的同名库。
    set(VCPKG_APPLOCAL_DEPS OFF)
endif()
qt_add_executable(ATRIBOX WIN32 MACOSX_BUNDLE main.cpp)
target_link_libraries(ATRIBOX PRIVATE atribox-desktop)
if(WIN32)
    target_link_libraries(ATRIBOX PRIVATE atribox-icon)
    # 提权程序仅链接跟踪代码与系统库，不加载 Qt、档案或共享核心。
    add_executable(atribox-monitor WIN32 ../monitor/main.cpp "${PROJECT_SOURCE_DIR}/src/platform/file_trace_windows.cpp")
    target_include_directories(atribox-monitor PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(atribox-monitor PRIVATE atribox-icon advapi32 tdh)
    if(MSVC)
        target_link_options(atribox-monitor PRIVATE /DEPENDENTLOADFLAG:0x800)
    endif()
    set_target_properties(atribox-monitor PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}"
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_dependencies(ATRIBOX atribox-monitor)
    install(TARGETS atribox-monitor RUNTIME DESTINATION . COMPONENT Desktop)
elseif(APPLE)
    target_sources(ATRIBOX PRIVATE ../icons/carrot.icns)
    set_source_files_properties(../icons/carrot.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    set_target_properties(ATRIBOX PROPERTIES MACOSX_BUNDLE_ICON_FILE carrot.icns)
endif()
set_target_properties(ATRIBOX PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
atribox_copy_runtime_dlls(ATRIBOX)

install(TARGETS ATRIBOX
    RUNTIME_DEPENDENCY_SET atribox-desktop-runtime
    RUNTIME DESTINATION . COMPONENT Desktop
    BUNDLE DESTINATION . COMPONENT Desktop)
# 月幕等来源提供 WebP 封面，部署时只带界面实际使用的插件。
if(NOT TARGET Qt6::QWebpPlugin)
    message(FATAL_ERROR "The vcpkg desktop feature requires qtimageformats[webp]")
endif()
if(WIN32)
    # 直接运行构建目录的程序时也要能加载插件。它们和解码库不在主程序的链接依赖中。
    find_package(libjpeg-turbo CONFIG REQUIRED)
    find_package(WebP CONFIG REQUIRED)
    set(desktop_dir "$<TARGET_FILE_DIR:ATRIBOX>")
    add_custom_target(atribox-qt-plugins
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${desktop_dir}/platforms" "${desktop_dir}/imageformats"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:Qt6::QWindowsIntegrationPlugin>" "${desktop_dir}/platforms"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:Qt6::QJpegPlugin>" "$<TARGET_FILE:Qt6::QWebpPlugin>" "${desktop_dir}/imageformats"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/qt.conf" "$<TARGET_FILE:libjpeg-turbo::jpeg>"
            "$<TARGET_FILE:WebP::webp>" "$<TARGET_FILE:WebP::webpdemux>" "$<TARGET_FILE:WebP::libwebpmux>"
            "$<TARGET_FILE:WebP::sharpyuv>" "${desktop_dir}"
        VERBATIM)
    add_dependencies(ATRIBOX atribox-qt-plugins)

    # Windows 便携模式要求程序、Qt DLL 与 portable.flag 同目录。
    # 插件在运行时加载，单独跟踪它们所依赖的 JPEG 和 WebP 动态库。
    install(IMPORTED_RUNTIME_ARTIFACTS Qt6::QWindowsIntegrationPlugin
        RUNTIME_DEPENDENCY_SET atribox-desktop-runtime DESTINATION platforms COMPONENT Desktop)
    install(IMPORTED_RUNTIME_ARTIFACTS Qt6::QJpegPlugin Qt6::QWebpPlugin
        RUNTIME_DEPENDENCY_SET atribox-desktop-runtime DESTINATION imageformats COMPONENT Desktop)
    install(FILES qt.conf DESTINATION . COMPONENT Desktop)
    file(GLOB notices "${qt_prefix}/share/*/copyright")
    foreach(notice IN LISTS notices)
        cmake_path(GET notice PARENT_PATH port_dir)
        cmake_path(GET port_dir FILENAME port)
        install(FILES "${notice}" DESTINATION "licenses/${port}" COMPONENT Desktop)
    endforeach()
    foreach(port IN ITEMS qtbase qtimageformats)
        install(FILES "${qt_prefix}/share/${port}/vcpkg.spdx.json" DESTINATION "licenses/${port}" COMPONENT Desktop)
    endforeach()
else()
    # 开发安装可复用 SDK，同时从安装目录载入共享核心和 vcpkg 运行库。
    if(APPLE)
        set_property(TARGET ATRIBOX APPEND PROPERTY INSTALL_RPATH "@executable_path/../../../")
        # Qt 库安装到共享目录后，插件仍在构建时使用的 SDK 中。
        set(qt_config "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/qt.conf")
        file(GENERATE OUTPUT "${qt_config}"
            CONTENT "[Paths]\nPlugins=$<TARGET_FILE_DIR:Qt6::QOffscreenIntegrationPlugin>/..\n")
        install(FILES "${qt_config}"
            DESTINATION ATRIBOX.app/Contents/Resources COMPONENT Desktop)
    endif()
    set_property(TARGET ATRIBOX APPEND PROPERTY INSTALL_RPATH "${qt_prefix}/lib")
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
    target_compile_definitions(atribox-desktop-test PRIVATE ${oauth_definitions})
    target_link_libraries(atribox-desktop-test PRIVATE atribox-desktop)
    add_test(NAME desktop.library COMMAND atribox-desktop-test "$<TARGET_FILE:atribox-cli>")
    set_tests_properties(desktop.library PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        TIMEOUT 20)
    if(WIN32)
        # 走真实的 QApplication 启动路径，不借用离屏测试的 SDK 插件目录。
        add_test(NAME desktop.startup COMMAND ATRIBOX --monitor-only --data-dir "${CMAKE_CURRENT_BINARY_DIR}/startup")
        set_tests_properties(desktop.startup PROPERTIES
            ENVIRONMENT_MODIFICATION "QT_QPA_PLATFORM=unset:;QT_PLUGIN_PATH=unset:;QT_QPA_PLATFORM_PLUGIN_PATH=unset:"
            TIMEOUT 10)
        # 只让主程序部署 Qt DLL。测试直接加载当前构建的核心库和 SDK，避免并行覆盖或使用旧副本。
        set_target_properties(atribox-desktop-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tests")
        set_property(TEST desktop.library PROPERTY ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:atribox-core>"
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
            "QT_PLUGIN_PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::QWindowsIntegrationPlugin>/..")
    endif()
endif()
