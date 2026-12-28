# ATRIBOX 桌面组件库

`atribox-widgets` 是只链接 Qt 6 Widgets 的静态库。桌面应用和[组件预览窗口](../gallery.cpp)共用这一份实现。预览只用示例数据，不打开玩家档案。它按需构建，不参与安装。

## 打开预览

在仓库根目录使用 [Windows 桌面开发环境](../../../docs/development/README.md#windows-桌面)。修改组件后只需重新构建预览目标。

```powershell
cmake --preset windows-desktop
cmake --build --preset windows-desktop --target atribox-widget-gallery
$gallery = '.\build\windows-desktop\gallery\atribox-widget-gallery.exe'
& $gallery
```

切换浅色和深色，点「强调色」预览自定义配色。悬停可查看对比度校正后的颜色。按 Tab 检查焦点，点击按钮或图标预览通知。在搜索框中输入「详细」，可以检查按下拉选项筛选设置的效果。所有操作仅影响预览窗口。

需要对照截图时可用离屏模式。下列命令会写入指定的 PNG 文件。

```powershell
& $gallery -platform offscreen --snapshot build/light.png
& $gallery -platform offscreen --dark --snapshot build/dark.png
```

Linux 和 macOS 使用对应的[桌面预设](../../../docs/development/README.md#构建)，运行 `build/<预设名>/gallery/atribox-widget-gallery`。预览通过构建目录的 `qt.conf` 加载 Qt 插件，请保留该目录的 vcpkg 安装树。

## 改动入口

| 需要调整的内容 | 入口 | 使用位置 |
| --- | --- | --- |
| 明暗配色、对比度、下拉框和勾选标记 | [appearance.cpp](appearance.cpp) | [主题设置适配](../theme.cpp) |
| 通用控件的字体、圆角、内边距、悬停、禁用和焦点 | [controls.qss](controls.qss) | 预览和所有桌面页面 |
| 标题栏、侧栏、作品卡片等页面专属样式 | [desktop.qss](../desktop.qss) | 仅桌面应用 |
| 按钮、文字、搜索框、分隔线 | [widgets.hpp](widgets.hpp) | [作品详情](../details.cpp)、[命令面板](../commands.cpp) |
| 自适应工具行、分段按钮、指标和内容卡片 | [layouts.hpp](layouts.hpp) | [游戏库](../library_window.cpp)、[首页](../home.cpp)、[统计](../statistics.cpp) |
| 设置分组、可点击的开关标签、行筛选 | [settings_group.hpp](settings_group.hpp) | [设置](../preferences.cpp) |
| 图标、短通知与动画 | [feedback.hpp](feedback.hpp)、[motion.hpp](motion.hpp) | [导航](../navigation.cpp) |

两份 QSS 都由 CMake 编入程序，使用同一套颜色变量。添加通用颜色时在 `ApplyWidgetTheme` 中处理变量，避免在页面里硬编码明暗色。使用原生 Qt 输入框、下拉框、勾选框和标准对话框即可继承样式。

## 接入页面

以下示例把标题和现有菜单操作放在同一工具行。窗口缩窄时两组控件会分行。

```cpp
#include "components/layouts.hpp"
#include "components/widgets.hpp"
#include "ui.hpp"

void AddHeader(QVBoxLayout& page, QAction& refresh)
{
    using namespace desktop;
    auto* row = new ToolRow;
    row->first->addWidget(Label(Ui("游戏库", "Library", "ライブラリ"), TextRole::Heading));
    row->first->addStretch();
    row->second->addWidget(ActionButton(refresh, "refreshLibrary", ButtonRole::Tertiary));
    page.addWidget(row);
}
```

- 工厂返回的控件应立即加入布局，由 Qt 父控件管理。已有成员或栈上控件可直接调用 `desktop::SetRole(save, desktop::ButtonRole::Primary)`，运行中切换也会刷新样式。
- `objectName` 用于定位控件，样式由角色决定。保留已有控件标识、命令 ID 和可访问名称。`ActionButton` 跟随原操作的文案、图标和可用性。页面仍负责操作注册、可见性和确认流程。
- `Label` 始终使用纯文本，默认是辅助文字。正文指定 `TextRole::Body`，需要换行的说明用 `Caption`。页面通过 `Ui` 提供中、英、日文案。
- `SettingsGroup` 构造时加入传入的纵向布局。`Add` 接收字段和可选说明，复选框显示为开关。`Filter` 匹配组名、行文字和下拉选项，传入空串恢复显示。账号页仍单独筛选公开信息。

组件只负责显示和交互。档案读写、权限检查、异步请求和封面隐私处理留在调用方。改动公共组件后，重新构建桌面并运行 `ctest --preset windows-desktop -R desktop.library`，复核实际页面的快捷键、焦点和窄窗口布局。
