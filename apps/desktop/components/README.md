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

切换浅色和深色，点「强调色」预览自定义配色。悬停可查看对比度校正后的颜色。按 Tab 检查焦点，点击按钮或图标预览通知。在搜索框中输入「详细」，可以检查按下拉选项筛选设置的效果。在「快照预览」中选择一行，点「确认示例…」检查危险操作的样式和默认取消键。所有操作仅影响预览窗口。

需要对照截图时可用离屏模式。下列命令会导出整页 PNG，包含滚动区域下方的示例。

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
| 表格外观、单选和多选预览 | [widgets.hpp](widgets.hpp) | [扫描](../discovery.cpp)、[会话](../sessions.cpp)、[同步中心](../sync_center.cpp) |
| 默认取消或选否的确认框 | [confirmation.hpp](confirmation.hpp) | [存档规则](../save_rules.cpp)、[隐私](../privacy.cpp)、[移除操作](../removal.hpp) |
| 自适应工具行、分段按钮、指标和内容卡片 | [layouts.hpp](layouts.hpp) | [游戏库](../library_window.cpp)、[首页](../home.cpp)、[统计](../statistics.cpp) |
| 可拖动分栏 `Columns`、布局容器 `Pane` 和宽度记忆 `RememberWidths` | [layouts.hpp](layouts.hpp) | [设置分类](../preferences.cpp)、[批量核对](../batch_metadata.cpp)、[组合筛选](../filters.cpp) |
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
- `Label` 默认显示单行辅助文字，正文指定 `TextRole::Body`。换行正文用 `Message`，换行说明用 `Caption`，已有的 `QLabel` 用 `SetupMessage`。这些接口均按纯文本显示，作品名和路径直接传原文。页面通过 `Ui` 提供中、英、日文案。
- `SetupSearch` 为搜索框设置图标、清除按钮和无障碍名称。可编辑的下拉框传入 `*combo.lineEdit()`。页面负责筛选和联网时机。
- `SetupTable` 设置交替行底色并隐藏网格，保留编辑和选择方式。`SetupRowPreview` 额外禁止直接编辑单元格，默认单选整行。多选传入 `QAbstractItemView::ExtendedSelection`。各页保留行号、列宽、勾选框和下拉框配置。
- `Confirm` 返回是否选了“是”。需要展示详情、影响范围或复选框时用 `Confirmation`。默认按钮为“取消”，需要“否”时显式传入 `QMessageBox::No`。危险操作使用 `ButtonRole::Destructive`，不改变回车行为。
- 新建内容卡片用 `AddCard`。已有 `QFrame` 的页面可用 `SetupCard`，例如[账号面板](../accounts.cpp)保留了每个站点的对象名和可搜索的标题。
- `SettingsGroup` 构造时加入传入的纵向布局。`Add` 接收字段和可选说明，复选框显示为开关。`Filter` 匹配组名、行文字和下拉选项，传入空串恢复显示。账号页仍单独筛选公开信息。

## 页面边界

- 主窗口和启动前的[设备选择](../devices.cpp)、[只读恢复](../backups.cpp)通过 [`ApplyUiSettings`](../ui.cpp) 加载档案语言和主题。数据目录不可用时使用默认配色。
- Qt 标准按钮、文件选择、输入和简单消息框沿用原生控件。带特殊操作的弹窗保留自己的按钮组合和默认键，例如关闭主窗口时的托盘选择。
- [封面墙](../game_list.cpp)、[统计图](../statistics.cpp)和[报告图片](../report_image.cpp)保留专用绘制。[主题编辑器](../theme_editor.cpp)的局部样式只预览尚未保存的颜色。

组件只负责显示和交互。档案读写、权限检查、异步请求和封面隐私处理留在调用方。改动公共组件后，重新构建桌面并运行 `ctest --preset windows-desktop -R desktop.library`，复核实际页面的快捷键、焦点和窄窗口布局。
