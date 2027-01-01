cmake_minimum_required(VERSION 3.25)
if(POLICY CMP0207)
    cmake_policy(SET CMP0207 NEW)
endif()
# vcpkg 在 project() 加载工具链时读取特性，无界面构建不安装 Qt。
option(ATRIBOX_DESKTOP "Build the Qt desktop application" OFF)
if(ATRIBOX_DESKTOP)
    list(APPEND VCPKG_MANIFEST_FEATURES desktop)
    # Qt 6.12 的 syncqt 会把源码路径直接用作正则，C++ 目录需要独立的临时构建树。
    if(CMAKE_HOST_WIN32 AND CMAKE_BINARY_DIR MATCHES "[+]" AND NOT VCPKG_INSTALL_OPTIONS MATCHES "--x-buildtrees-root")
        string(SHA256 build_id "${CMAKE_BINARY_DIR}")
        string(SUBSTRING "${build_id}" 0 12 build_id)
        file(TO_CMAKE_PATH "$ENV{LOCALAPPDATA}/vcpkg/blds/${build_id}" qt_buildtrees)
        list(APPEND VCPKG_INSTALL_OPTIONS "--x-buildtrees-root=${qt_buildtrees}")
    endif()
    # 长图按行写入，libpng 的错误跳转只在 C 栈帧内处理。
    set(atribox_image_language C)
endif()
project(ATRIBOX VERSION 1.0.0 LANGUAGES ${atribox_image_language} CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
include(CTest)

if(APPLE)
    set(CMAKE_INSTALL_RPATH "@loader_path")
elseif(UNIX)
    set(CMAKE_INSTALL_RPATH "$ORIGIN")
endif()

function(atribox_copy_runtime_dlls target)
    if(WIN32)
        # CTest launches binaries directly, so keep their shared dependencies beside the executable.
        add_custom_command(TARGET "${target}" POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                $<TARGET_RUNTIME_DLLS:${target}> "$<TARGET_FILE_DIR:${target}>"
            COMMAND_EXPAND_LISTS
            VERBATIM)
    endif()
endfunction()

find_package(unofficial-sqlite3 CONFIG REQUIRED)
find_package(blake3 CONFIG REQUIRED)
find_package(CLI11 CONFIG REQUIRED)
find_package(CURL CONFIG REQUIRED)
find_package(pugixml CONFIG REQUIRED)
find_package(PNG REQUIRED)
find_package(unofficial-sodium CONFIG REQUIRED)
find_package(zstd CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

if(MSVC)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    add_link_options("$<$<CONFIG:Release>:/OPT:REF,ICF>")
    add_compile_options(/utf-8 /W4 "$<$<COMPILE_LANGUAGE:CXX>:/permissive-;/Zc:__cplusplus>")
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

add_library(atribox-core SHARED
    src/application/accounts.cpp
    src/application/approval.cpp
    src/application/audit.cpp
    src/application/automation.cpp
    src/application/backups.cpp
    src/application/batch_edit.cpp
    src/application/bangumi.cpp
    src/application/bangumi_collection.cpp
    src/application/batch_metadata.cpp
    src/application/collections.cpp
    src/application/doctor.cpp
    src/application/tasks.cpp
    src/application/grants.cpp
    src/application/devices.cpp
    src/application/discovery.cpp
    src/application/steam_manifest.cpp
    src/application/recognition.cpp
    src/application/search.cpp
    src/application/library.cpp
    src/application/journal.cpp
    src/application/filter.cpp
    src/application/game_transfer.cpp
    src/application/installation.cpp
    src/application/metadata.cpp
    src/application/oauth.cpp
    src/application/profile.cpp
    src/application/privacy.cpp
    src/application/remotes.cpp
    src/application/routes.cpp
    src/application/save_rules.cpp
    src/application/save_detection.cpp
    src/application/snapshot.cpp
    src/application/save_files.cpp
    src/application/restore.cpp
    src/application/sessions.cpp
    src/application/source_order.cpp
    src/application/sources.cpp
    src/application/sources/json.cpp
    src/application/sources/page.cpp
    src/application/sources/bangumi.cpp
    src/application/sources/vndb.cpp
    src/application/sources/steam.cpp
    src/application/sources/cngal.cpp
    src/application/sources/nextmoe.cpp
    src/application/sources/ymgal.cpp
    src/application/sources/touchgal.cpp
    src/application/sources/2dfan.cpp
    src/application/sources/dlsite.cpp
    src/application/sources/hikarinagi.cpp
    src/application/store.cpp
    src/application/sync.cpp
    src/application/sync_metadata.cpp
    src/application/sync_records.cpp
    src/application/sync_selection.cpp
    src/application/sync_status.cpp
    src/application/progress.cpp
    src/application/standard.cpp
    src/application/library_sync.cpp
    src/application/library_fields.cpp
    src/application/statistics.cpp
    src/application/traffic.cpp
    src/core/content.cpp
    src/database/database.cpp
    src/platform/credential.cpp
    src/platform/git.cpp
    src/platform/http.cpp
    src/platform/portable.cpp
    src/platform/remote.cpp
    src/sync/git_errors.cpp
    src/sync/repository.cpp
    src/sync/records.cpp
    src/sync/identity.cpp
    src/application/sync_identity.cpp
    src/sync/payload.cpp
    src/sync/snapshots.cpp
    src/sync/storage.cpp
    src/sync/cipher.cpp
    src/sync/transfer.cpp
    src/sync/catalog.cpp
    src/sync/library.cpp
    src/sync/library_images.cpp
)
set_target_properties(atribox-core PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)
target_include_directories(atribox-core PUBLIC src)
target_compile_definitions(atribox-core PRIVATE ATRIBOX_CORE_BUILD ATRIBOX_VERSION="${PROJECT_VERSION}")
# Database 的公开 RAII 类型使用 SQLite 句柄删除器，调用者也需要相应头文件和导入库。
target_link_libraries(atribox-core PUBLIC nlohmann_json::nlohmann_json unofficial::sqlite3::sqlite3
                      PRIVATE CURL::libcurl BLAKE3::blake3
                              pugixml::pugixml unofficial-sodium::sodium zstd::libzstd PNG::PNG)
install(TARGETS atribox-core
    RUNTIME_DEPENDENCY_SET atribox-headless-runtime
    RUNTIME DESTINATION . COMPONENT Headless
    LIBRARY DESTINATION . COMPONENT Headless)
if(WIN32)
    target_link_libraries(atribox-core PRIVATE winhttp version crypt32 advapi32 tdh shell32 ole32)
    target_sources(atribox-core PRIVATE src/application/launch_windows.cpp src/application/presets_windows.cpp
                                        src/platform/process_windows.cpp
                                        src/platform/file_monitor_windows.cpp src/platform/file_trace_windows.cpp
                                        src/platform/trace_client_windows.cpp
                                        src/platform/registry_windows.cpp
                                        src/application/autosave_windows.cpp
                                        src/application/worker_windows.cpp src/application/watch_windows.cpp)
    add_executable(atriboxd apps/daemon/main.cpp)
    target_link_libraries(atriboxd PRIVATE atribox-core CLI11::CLI11)
    install(TARGETS atriboxd RUNTIME_DEPENDENCY_SET atribox-headless-runtime
        RUNTIME DESTINATION . COMPONENT Headless)
elseif(UNIX)
    target_sources(atribox-core PRIVATE src/application/launch_posix.cpp src/platform/process_posix.cpp)
endif()

add_executable(atribox-cli apps/cli/main.cpp apps/cli/metadata.cpp apps/cli/sessions.cpp apps/cli/saves.cpp
                           apps/cli/sync.cpp apps/cli/library.cpp apps/cli/journal.cpp apps/cli/catalog.cpp
                           apps/cli/worker.cpp apps/cli/mcp.cpp apps/cli/runtime.cpp apps/cli/output.cpp)
target_link_libraries(atribox-cli PRIVATE atribox-core CLI11::CLI11 nlohmann_json::nlohmann_json)
target_compile_definitions(atribox-cli PRIVATE ATRIBOX_VERSION="${PROJECT_VERSION}")
atribox_copy_runtime_dlls(atribox-cli)
install(TARGETS atribox-cli RUNTIME_DEPENDENCY_SET atribox-headless-runtime
    RUNTIME DESTINATION . COMPONENT Headless)
install(FILES LICENSE docs/design/05-metadata.md docs/design/08-save-management.md docs/design/13-cli.md
              docs/design/14-mcp.md docs/design/15-agent.md docs/design/16-error-recovery.md
              DESTINATION . COMPONENT Headless)
install(FILES src/core/unihan/LICENSE.txt DESTINATION licenses RENAME Unicode-17.0.0.txt COMPONENT Headless)
install(FILES skills/atribox/SKILL.md DESTINATION skills/atribox COMPONENT Headless)
foreach(dependency IN ITEMS blake3 cli11 curl libpng libsodium libssh2 nlohmann-json openssl pugixml sqlite3 zlib zstd)
    install(FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/${dependency}/copyright"
            DESTINATION "licenses/${dependency}" COMPONENT Headless)
endforeach()

if(WIN32)
    # 三个入口共用一份原生图标，无界面构建不引入 Qt。
    add_library(atribox-icon OBJECT apps/icons/atribox.rc)
    target_include_directories(atribox-icon PRIVATE apps/icons)
    set_source_files_properties(apps/icons/atribox.rc PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/apps/icons/carrot.ico")
    target_link_libraries(atribox-cli PRIVATE atribox-icon)
    target_link_libraries(atriboxd PRIVATE atribox-icon)
endif()

if(ATRIBOX_DESKTOP)
    add_subdirectory(apps/desktop)
endif()

set(_atribox_runtime_directories
    "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin"
    "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib")
set(_atribox_pre_exclude_regexes)
set(_atribox_post_exclude_regexes)
if(WIN32)
    list(APPEND _atribox_pre_exclude_regexes "api-ms-" "ext-ms-")
    list(APPEND _atribox_post_exclude_regexes ".*[Ss]ystem32.*" ".*[Ww]indows/SysWOW64/.*")
elseif(APPLE)
    list(APPEND _atribox_post_exclude_regexes "^/System/Library/.*" "^/usr/lib/.*")
else()
    list(APPEND _atribox_post_exclude_regexes "^/lib/.*" "^/usr/lib/.*")
endif()
set(_atribox_runtime_components Headless)
if(ATRIBOX_DESKTOP)
    list(APPEND _atribox_runtime_components Desktop)
endif()
foreach(component IN LISTS _atribox_runtime_components)
    # 分开扫描入口的依赖，避免从桌面构建导出无界面包时带入 Qt。
    string(TOLOWER "${component}" runtime)
    set(directories ${_atribox_runtime_directories})
    if(WIN32 AND component STREQUAL "Desktop")
        # 插件和主程序须解析到同一份 Qt DLL，否则 CMake 会报告同名库冲突。
        list(PREPEND directories "$<TARGET_FILE_DIR:ATRIBOX>")
    endif()
    install(RUNTIME_DEPENDENCY_SET atribox-${runtime}-runtime
        PRE_EXCLUDE_REGEXES ${_atribox_pre_exclude_regexes}
        POST_EXCLUDE_REGEXES ${_atribox_post_exclude_regexes}
        DIRECTORIES ${directories}
        RUNTIME DESTINATION . COMPONENT ${component}
        LIBRARY DESTINATION . COMPONENT ${component}
        FRAMEWORK DESTINATION . COMPONENT ${component})
endforeach()

if(BUILD_TESTING)
    add_executable(atribox-library-test tests/library.cpp)
    target_link_libraries(atribox-library-test PRIVATE atribox-core)
    add_test(NAME library.lifecycle COMMAND atribox-library-test)
    if(WIN32)
        add_dependencies(atribox-library-test atriboxd)
        # 启动测试会把自身复制为临时游戏程序，子进程仍需找到构建目录中的共享库。
        set_tests_properties(library.lifecycle PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:atribox-core>")
    endif()
    if(UNIX)
        add_executable(atribox-launch-fixture tests/launch_fixture.cpp)
        add_executable(atribox-launch-test tests/launch.cpp)
        target_link_libraries(atribox-launch-test PRIVATE atribox-core)
        add_dependencies(atribox-launch-test atribox-launch-fixture)
        add_test(NAME launch.lifecycle COMMAND atribox-launch-test $<TARGET_FILE:atribox-launch-fixture>)
        set_tests_properties(launch.lifecycle PROPERTIES TIMEOUT 15)
    endif()
    add_test(NAME cli.contract COMMAND ${CMAKE_COMMAND}
        "-DCLI=$<TARGET_FILE:atribox-cli>" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli.cmake")
    add_test(NAME automation.contract COMMAND ${CMAKE_COMMAND}
        "-DCLI=$<TARGET_FILE:atribox-cli>" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/automation.cmake")
    add_test(NAME storage.roundtrip COMMAND ${CMAKE_COMMAND}
        "-DCLI=$<TARGET_FILE:atribox-cli>" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/storage.cmake")
    find_program(ATRIBOX_GIT git)
    if(ATRIBOX_GIT)
        add_test(NAME git.snapshots COMMAND ${CMAKE_COMMAND}
            "-DCLI=$<TARGET_FILE:atribox-cli>" "-DGIT=${ATRIBOX_GIT}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/git.cmake")
        set_tests_properties(git.snapshots PROPERTIES TIMEOUT 90)
    endif()
endif()
