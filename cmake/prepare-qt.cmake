cmake_minimum_required(VERSION 3.25)

# 单独执行，常规配置（尤其是无界面构建）不下载 Qt。
set(sdk "${CMAKE_CURRENT_LIST_DIR}/../build/qt-6.12.0")
set(archive "${sdk}/qtbase.7z")
set(repository "https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/qt6_6120")
set(package "qt6_6120_msvc2022_64/qt.qt6.6120.win64_msvc2022_64")
set(filename "6.12.0-0-202609280346qtbase-Windows-Windows_11_24H2-MSVC2022-Windows-Windows_11_24H2-X86_64.7z")
file(MAKE_DIRECTORY "${sdk}")
file(DOWNLOAD "${repository}/${package}/${filename}" "${archive}"
    EXPECTED_HASH SHA256=219d1b86def3be418e31d704572bc4acc91b2ec373c65595c9fb12b42bf098dc
    TLS_VERIFY ON TIMEOUT 180 SHOW_PROGRESS)
file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${sdk}")
file(WRITE "${sdk}/bin/qt.conf" "[Paths]\nPrefix=..\n")
