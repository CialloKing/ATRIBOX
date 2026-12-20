# 17 构建和发行

C++20、CMake Presets、Ninja 和固定基线的 vcpkg manifest。开发者用本机环境提供工具链位置，不提交绝对 SDK 路径。核心与 CLI 使用 SQLite3、CLI11、nlohmann/json、BLAKE3、Zstandard、libsodium 和 pugixml。libcurl 启用 SSH 特性，链接 libssh2 与 OpenSSL。Git 是可配置的系统程序。Windows 目标为 MSVC x64，Qt 6.12 Widgets SDK 单独固定补丁版本。引入新 Qt 系列前复核 Windows 10 兼容性。

## 构建与质量

`windows-release` 构建核心、CLI 与用户级后台，`linux-release` 构建核心与 CLI，`windows-desktop` 另带桌面端。Windows 可使用本机 Qt 6.12.0 MSVC x64，也可单独执行 `cmake -P cmake/prepare-qt.cmake` 获取与 CI 同版的 Qt Base。开发安装目录按 CMake 导入目标收集 Core、Gui、Widgets、Concurrent、Windows 平台和 JPEG 插件，使用本机 MSVC 运行库。正式打包另行验收。

Windows 配置和增量构建使用同一控制台编码。输入、输出代码页不一致时，Ninja 可能无法识别本地化的 MSVC 头文件列表。若 `ninja -C build/windows-desktop -t deps` 对包含头文件的目标显示零依赖，可在开发者终端执行 `chcp.com 65001`，再用 `cmake --preset windows-desktop --fresh` 和 `cmake --build --preset windows-desktop --clean-first` 重建依赖。

- Windows 持续编译已交付目标，Linux x64 持续编译无 Qt 核心与 CLI。Release 采用链接时优化与未使用代码消除，按各程序合计大小评估重复链接。Qt 用动态库，其他依赖优先静态，符号独立。不使用 UPX。
- 主要测试入口为 Application API，使用临时真实数据库、文件和隔离 Git 远端。CLI 检查退出码和 JSON，MCP 检查协议边界，GUI 检查启动与关键交互。保留风险高的回归，不测简单访问器。测试目标独立，禁止进包。
- 记录机器、缓存状态、样本量和重复测量结果。初始目标为冷启动 2 秒、热启动 800 毫秒、CLI 简单查询 100 毫秒以内。基础检索 1000 款 50 毫秒、10000 款 200 毫秒以内。后台空闲 CPU 0.2% 和内存 30 MiB，GUI 空闲内存 150 MiB。完整便携 ZIP 争取 50 MiB 内，无 GUI ZIP 争取 15 MiB 内。这些数值是目标。

## 发布验收

使用 windeployqt 收集 Windows Qt 运行库，另查非 Qt 依赖。在干净环境验证安装、便携和无 GUI 三种包。Inno Setup 支持用户或机器范围、快捷方式、可选 PATH、开机启动、协议和右键导入。默认卸载保留用户数据。便携模式通过 portable.flag 选择 userdata，默认不注册系统集成。

GitHub Actions 日常构建与测试。正式版由用户明确触发，包含校验和、依赖与许可证说明。核对可信来源和发布件完整性。GitHub Releases 更新支持稳定与预览频道、跳过版本、手动检测、关闭自动检查与用户确认。更新前备份数据库，保护便携标志和个人数据，失败恢复旧程序。
