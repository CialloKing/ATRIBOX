cmake_minimum_required(VERSION 3.25)

# 单独执行，常规配置（尤其是无界面构建）不下载 Qt。
set(sdk "${CMAKE_CURRENT_LIST_DIR}/../build/qt-6.12.0")
set(repository "https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/qt6_6120/qt6_6120_msvc2022_64")
file(MAKE_DIRECTORY "${sdk}")
function(prepare_module module package sha256)
    set(archive "${sdk}/${module}.7z")
    set(filename "6.12.0-0-202609280346${module}-Windows-Windows_11_24H2-MSVC2022-Windows-Windows_11_24H2-X86_64.7z")
    file(DOWNLOAD "${repository}/qt.qt6.6120.${package}win64_msvc2022_64/${filename}" "${archive}"
        EXPECTED_HASH SHA256=${sha256} TLS_VERIFY ON TIMEOUT 180 SHOW_PROGRESS)
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${sdk}")
endfunction()

prepare_module(qtbase "" 219d1b86def3be418e31d704572bc4acc91b2ec373c65595c9fb12b42bf098dc)
prepare_module(qtimageformats "addons.qtimageformats." b5a5729e0dab582a3676bf82ffc77b9de5f95bb9d0a60226f730d97fad2db448)
file(WRITE "${sdk}/bin/qt.conf" "[Paths]\nPrefix=..\n")
