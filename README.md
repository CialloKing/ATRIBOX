# ATRIBOX

本地优先的 Galgame 管理器。同一作品可以有多个发行版本和安装实例，启动时可选择对应的本机程序。

（本项目纯AI制作，绝无手写代码）

**P9 · 1.0.0 候选版**　[产品规格](docs/spec.md) · [GitHub Issue #1](https://github.com/CialloKing/ATRIBOX/issues/1) · [路线图](ROADMAP.md) · [English](README.en.md)

**macOS**　GitHub 托管的 macOS ARM64 运行器容量不足，任务曾排队超时，因此 macOS CI 默认关闭，仅在手动勾选 `macos` 时运行。官方 macOS 二进制包仍暂停发布。Apple Silicon 用户可[从源码编译](#linux-和-macos-桌面)桌面版或无界面版。

Qt 桌面和 CLI 共用离线游戏库。可以发现本机程序和 Steam 安装，登记多版本与安装实例，按标题、别名、标签或状态查找作品。桌面提供封面墙、列表、分栏、命令面板和存档快照时间线。Windows 独立后台负责进程计时、目录监听与自动备份。支持私人 Git、本地目录、SMB、WebDAV、S3 和 SFTP。在侧栏“同步中心”分别同步游戏时间和存档。所有目标可选客户端加密，非 Git 目标还支持游戏本体增量传输。CLI 可独立管理档案，提供本地 MCP、按范围授权、批量任务和脱敏审计。

## Windows x64 候选包

安装版可选当前用户或整机安装，卸载保留档案。便携版解压到可写目录，`portable.flag` 让程序使用旁边的 `userdata`。无界面版提供 CLI、MCP 和后台，无需 Qt。使用 Git 同步时另装 Git。三个包均附 `update.ps1`，手动检查更新，明确传入 `-Apply` 才会执行。详见[安装与更新](docs/design/17-build-release.md#安装与更新)。

当前为本机验证的候选版，干净系统验收待办，正式发布另行触发。

## 构建

需要 C++20 编译器、CMake 3.25+、Ninja、Git 与可用的 vcpkg。桌面预设还使用同一工具链的 C 编译器写入 PNG 长图。将环境变量 VCPKG_ROOT 指向 vcpkg 根目录。首次构建需要获取清单中的依赖。Windows 使用 Visual Studio 的 x64 开发者 PowerShell。

```powershell
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
```

各平台都能单独构建无界面版，无需 Qt。桌面版额外启用 `ATRIBOX_DESKTOP=ON`。构建目录为 `build/<预设名>`。

| 平台 | 无界面版 | Qt 桌面版 |
|---|---|---|
| Windows x64 | `windows-release` | `windows-desktop` |
| Linux x64 | `linux-release` | `linux-desktop` |
| macOS Apple Silicon（自行编译） | `macos-release` | `macos-desktop` |

三个平台的预设均使用动态链接 vcpkg triplet。`atribox-core` 作为共享库供 CLI、Windows 后台和桌面程序共同使用。安装阶段收集程序实际依赖的共享库，Windows 候选包将它们与程序放在同一目录。可执行文件和共享库按版本成套交付，升级时一并替换。

从旧版静态构建目录切换时，首次配置加 `--fresh`，清除旧依赖路径缓存。

桌面预设构建一次后，可分别安装无界面版和完整桌面版。`Headless` 包含核心、CLI、Windows 后台、依赖库、文档与 Skill，`Desktop` 追加 Qt 程序和运行库。不指定组件时安装两者。

```powershell
cmake --install build/windows-desktop --prefix build/stage-headless --component Headless
cmake --install build/windows-desktop --prefix build/stage-desktop
```

Linux 和 macOS 使用对应桌面预设的构建目录。两种安装复用同一批核心和 CLI 二进制，无界面目录不包含 Qt。Linux 和 macOS 的桌面开发安装仍需保留 vcpkg 安装树。

CI 默认验证 Windows 和 Linux。每次推送或提交 PR 时，两端各构建一次桌面预设并检查两种安装结果。每周单独验证无 Qt 构建。

手动运行工作流时，勾选 `macos` 可额外验证 macOS ARM64。勾选 `headless` 时，所有选中的平台只验证无 Qt 构建。未勾选 `headless` 时会验证桌面构建，并生成和验收 Windows 候选包。

## Linux 和 macOS 桌面

在 Ubuntu 24.04 安装构建工具和 Qt 所需的系统库。仅构建无界面版时可以省略第二条命令。

```sh
sudo apt-get install autoconf autoconf-archive automake libtool
sudo apt-get install libgl-dev libegl-dev libopengl-dev libglu1-mesa-dev libx11-xcb-dev \
  libxrender-dev libxi-dev libxkbcommon-dev libxkbcommon-x11-dev libxcb-cursor-dev libxcb-util-dev \
  libxcb-icccm4-dev libxcb-keysyms1-dev libxcb-shape0-dev libxcb-randr0-dev libxcb-xkb-dev \
  libxcb-image0-dev libxcb-render-util0-dev libxcb-xinerama0-dev libxcb-xinput-dev libxcb-sync-dev \
  libxcb-xfixes0-dev libxcb-glx0-dev libsm-dev libwayland-dev wayland-protocols \
  libfontconfig1-dev libxext-dev libxfixes-dev libxrandr-dev libxcursor-dev \
  libltdl-dev nasm \
  gperf fonts-noto-cjk
```

macOS 安装 Xcode 命令行工具并运行 `brew install autoconf autoconf-archive automake libtool cmake ninja`。桌面预设由 vcpkg 从源码编译 Qt 6.12.1，后续构建可复用二进制缓存。

```sh
preset=linux-desktop   # macOS 桌面版用 macos-desktop，无界面版用 macos-release
cmake --preset "$preset"
cmake --build --preset "$preset"
ctest --preset "$preset"
cmake --install "build/$preset" --prefix "build/stage-$preset"
```

运行 `build/stage-linux-desktop/ATRIBOX` 或打开 `build/stage-macos-desktop/ATRIBOX.app`。开发安装会收集共享库，需保留构建目录中的 vcpkg 安装树以加载 Qt 插件。桌面与 CLI 共用 `$XDG_DATA_HOME/atribox`，未设置时使用 `$HOME/.local/share/atribox`，也可用 `--data-dir` 指定档案。

Linux 和 macOS 可整理作品、查看会话、直接启动已登记的本机程序、手动备份和导出快照、管理同步目标。扫描仍识别 Windows 游戏目录和 `.exe`。Steam 协议启动、具名启动方案、进程计时、目录监听、自动备份、窗口截图、注册表和覆盖恢复依赖 Windows。Linux 和 macOS 的直接启动不会自动创建会话或计时。

## Windows 桌面

桌面预设通过 vcpkg 的 `desktop` 特性构建 Qt 6.12.1、JPEG 与 WebP 插件。使用 Visual Studio 集成的 vcpkg，或将独立 vcpkg 检出至 `vcpkg.json` 的 `builtin-baseline` 并引导工具。首次从旧 SDK 切换时，配置命令加 `--fresh`。Windows x64 使用 `x64-windows-release`，相同工具链和依赖配置可复用用户级二进制缓存。

```powershell
cmake --preset windows-desktop
cmake --build --preset windows-desktop
ctest --preset windows-desktop
cmake --install build/windows-desktop --prefix build/stage-desktop
& .\build\stage-desktop\ATRIBOX.exe
```

从安装目录运行，旁边的 `atribox-cli.exe` 使用相同的档案选择规则。

从侧栏切换首页、游戏库、统计、同步中心和设置。点“返回”、按 Esc 或用鼠标后退键回到上一页。点击顶部“添加作品”或按 Ctrl+N 直接添加，下拉菜单可选择程序、文件夹、扫描游戏库、导入 Steam 或手动建档。

桌面默认用识别出的标题查询 Bangumi。若要完全离线，先展开“添加作品 → 更换匹配与高级选项”，把资料来源改为“离线添加”。当前档案会记住选择，拖入时也会沿用。

1. 把游戏文件夹、`.exe` 或 `.lnk` 拖到主页、游戏库或“添加作品”窗口。每个文件夹按一部作品处理。系统会隐藏维护工具，预选唯一或特征明确的启动程序。若有多个相近的程序，按相对路径选择。可随时改选，也可点“显示全部程序”查看隐藏的工具。
2. 搜索完成后自动预览第一项的封面和简介。点击其他候选可切换预览，也可以换来源、从检索词下拉框选择其他识别结果，或修改检索词再搜索。
3. 同时查多个站点时，选择“混合搜索”，勾选站点并搜索。选定主条目后点击“核对多站关联”，查看匹配依据，勾选其他条目并检查合并预览。
4. 选择“确认添加并关联”保存作品和资料。也可随时选“仅本地添加”，稍后从“资料与来源”补全。还没有安装时，选择“手动建档”只填标题即可。

预览时保留英文原名。日文原名优先用中文译名，没有中文译名时依次用英文名、原名。标题和版本可单独修改，切换候选时保留手动改过的标题。

识别到同名作品时，可点“关联已有作品…”核对版本和作品编号，再选已有版本或输入新版本名。点“保存”才会关联。直接添加会新建独立作品。

展开启动按钮旁的菜单，选择要启动的版本和本机安装实例。未安装时可直接关联程序，也可从作品菜单进入“更多操作 → 管理程序 → 关联程序”。选择已有版本或输入新版本名。把游戏的 `.exe` 拖到窗口内任意位置，或点“浏览…”选择程序。核对路径后点“保存”完成关联。

桌面按作品记住选择，在作品主页的“概览 → 安装路径与标识”中可以复制作品、版本和安装 ID。移动程序后用“重新定位所选程序”保留配置。只需解除一个安装关联时，用“解绑所选程序”核对将清除的本机配置，游戏文件、版本、会话和快照均保留。

在游戏库的右侧详情点“封面…”选择本地 PNG、JPEG 或 WebP。可预览 3:4、2:3、1:1、16:9 或原始比例，调整缩放和位置后点“保存”。“撤销裁剪”恢复完整画面，保存后生效。更换图片会重置取景。裁剪保存在当前档案，不修改原文件。

在“设置”中搜索选项或服务名，如“托盘”“主题”或 GitHub。界面语言和托盘在“常规”，资料语言在“作品资料”。在“档案与隐私”管理截图、封面模糊和隐私解锁。设备和缓存位于“高级”，数据库备份与恢复位于“同步与备份”。

详情页的“路线与笔记”可关联同一作品的快照，路线通关与作品通关分别确认。启用截图后，在已登记的游戏窗口按 Ctrl+Alt+F9。截图保存在本机，可在图库缩放、导出、标记剧透或设为详情背景。选中快照后点击“应用”即可关联，时间线可反查相关的非剧透截图。换机时，在非 Git 目标的“个人游戏库”中单独勾选“截图与快照关联”，会包含剧透原图。普通存档同步不传输图库。

未设置关闭行为时，点击主窗口右上角的 ×，可选择“最小化到系统托盘”或“退出程序”。选择托盘后，主窗口从任务栏消失。点击任务栏右下角的 ATRIBOX 图标即可恢复窗口，也可右键点击图标选择“退出”。如果图标被折叠，先点击任务栏上的 ∧。

取消勾选“记住我的选择”只执行这一次。之后可在“设置 → 常规 → 点击关闭按钮时”更改选择或设为“每次询问”。

Windows 可分别设置登录时启动和启动时进入托盘。托盘菜单可继续最近游玩的可见作品或退出桌面程序。移动便携目录前，先关闭登录启动，到新位置后再按需启用。

点侧栏“统计”查看最近 7、30 或 90 天的游玩趋势、排行和最近会话。悬停年度热力图可查看每天的时长。点“筛选”选择年份、UTC 偏移和排除作品。“统计详情”和 PNG 长图、HTML、JSON、CSV 导出均按年汇总。本机存档和截图占用移至“设置 → 存储管理”，可按需扫描安装目录统计本体。

报告始终排除隐私作品。右键“更多操作 → 隐藏作品”首次设置本机口令，在“设置”中解锁和单独授权同步目标。隐藏后仍会计时和备份，已有远端副本需另行清理。口令仅控制应用内可见性，档案文件仍需系统权限保护。详见[隐私说明](docs/design/11-security.md)。

“首页”展示可见作品数、累计、今日和本周时长。可切换最近游玩的作品并继续游玩。随机挑选只打开详情。空库可添加作品、扫描游戏库、导入 Steam 或从数据库备份恢复到新档案。在“设置 → 首页”分别开关统计卡片、最近添加、宽屏最近活动、随机推荐、收藏作品和继续游玩背景。

作品主页或“记录与截图”菜单中的“个人评价与笔记”支持 1 到 10 分、每行一个个人标签和整部作品的笔记。选择未评分或清空对应输入框即可移除。刷新站点资料不会更改个人内容。

在作品详情可直接修改游玩状态，标记通关需要确认。只有一项可选时省略版本选择框，程序失效时点击“修复游戏路径”重新定位。右键可打开游戏目录。

点击“收藏”或“分类…”整理作品。左侧可以新建分类，右键改名或删除。拖动调整自定义分类和分类内的作品顺序。删除分类会保留作品和游戏文件。

在搜索框输入标题、别名、全拼或拼音首字母。例如，输入 `xingkong` 或 `xk` 都能找到“星空”。只记得标题中的几段文字时，用空格分开，按原顺序输入。搜索在本机完成，多音字采用单字默认读音。

点击“筛选”可组合关键词、状态、安装、来源、开发商、评分、时长、发售时间和标签。填写名称后“另存为”智能分类，之后可从左侧重新打开。在筛选窗口修改条件或名称后点击“保存修改”。删除规则会保留作品。

左侧“开发商”按已保存的资料自动分组。点选后可继续搜索和排序，点击“游戏库”退出分组。

在封面墙、列表或分栏中按住 Ctrl 点选、Shift 连选，或按 Ctrl+A 选择当前结果。选中多部作品后，可同步所选作品、补全资料、取消多选或批量修改游玩状态、收藏、分类和个人标签。预览时按作品核对差异，确认后可单独勾选失败项重新预览。

选择“修改同步策略”可按所选作品限制 Git 和标准存储目标的传输方向、会话与存档范围、同步时机。先选分类再按 Ctrl+A 可一次选中当前筛选结果。预览时核对作品设置和实际范围，确认后只保存设置。

Windows 还可选择“修改存档规则”，批量调整退出备份、变更备份、快捷键、定时间隔或自动快照保留数。点击“预览差异”，按安装实例核对路径和新旧值，取消勾选要跳过的实例，再确认修改。首次设置请在单部作品中确认存档位置。

三种视图切换时保留选择，分别记住排序字段和方向。可按登记标题、添加时间、最近游玩、累计时长或发售日期升降序排列。首次切换沿用当前排序。按住 Ctrl 滚动可调整封面大小或列表行高，分栏可拖动中间的分隔条。普通分类仍保留手动顺序。

**默认单击封面墙卡片打开作品主页**。列表和分栏单击更新右侧详情，双击列表缩略图或右侧封面也可打开主页。主页分为概览、角色、记录、存档、笔记和截图。未安装的作品也能查看已有资料。返回时保留原来的选择和筛选。

在“设置 → 外观与标题”选择极简、标准或详细卡片，切换收藏置顶或关闭单击打开。关闭“界面动效”或打开性能模式，再保存即可停用界面过渡。只需模糊某部作品时，右键选“资料与封面 → 模糊此作品封面”。

点击“更多 → 命令面板”或按 Ctrl+K，在当前可用操作中搜索名称或 ID，例如 `game.update`。按上下键选择，Enter 执行，Esc 取消。面板只调用桌面已有的按钮和菜单。其他[键盘操作](docs/design/12-gui.md#键盘与命令面板)如下。

| 快捷键 | 操作 |
|---|---|
| Ctrl+1 / Ctrl+2 | 打开首页 / 游戏库 |
| Ctrl+F / Ctrl+N / F5 | 搜索 / 添加 / 刷新。在搜索框按 Enter 将焦点移到结果 |
| Shift+方向键 / Ctrl+方向键 | 连选 / 只移动焦点，Ctrl+空格切换焦点项的选中状态 |
| 空格 / Esc | 预览单部作品封面 / 关闭预览、退出多选或返回 |
| Enter | Windows 下在作品列表中启动已选的单个安装实例，运行中请求切回游戏 |

Windows 下点击“启动游戏”、悬停封面后点击播放图标、在作品列表中按 Enter 或双击列表与分栏中的标题，都可以启动游戏。正在启动时会阻止连击。

Windows 可在启动菜单中新建启动参数方案，也可以在添加作品的高级选项中勾选“添加后设置启动参数”。每行一个参数，含空格时无需加引号。新方案首次使用前需审阅。Steam 使用自己的启动方式。右键“更多操作 → 创建作品主页快捷方式…”可保存新的快捷方式，打开时仅查看可见作品的主页。

**批量导入**时，点击“添加作品 → 扫描游戏库”打开“扫描与导入”，在该窗口选择或拖入游戏库目录。设置深度、忽略项和 Steam 清单选项后，点击窗口里的“扫描”。若要一次读取多个 Steam 库，请选择 Steam 主目录，勾选“读取 Steam 清单”和“扫描清单中的其他库”。后台监听需逐个库设置。Steam 扫描时每个 AppID 占一行，已有安装实例会保留原绑定。请核对同名作品的编号，再选择登记目标和版本。

普通扫描按程序所在目录列出。可在“启动程序”列改选预选项。标有“请选择启动程序”的行需先选定程序，再联网匹配或导入。只发现维护工具的目录默认跳过，勾选“显示全部程序”后重新扫描可手动选择。

可双击修改标题和版本，逐行选择新建或关联已有作品。需要资料时点击“联网匹配所选…”，选择站点并预览，逐项核对候选后勾选关联。回到清单选中要登记的行，点击“确认导入所选”。勾选“只看待处理”集中处理异常。未确认的匹配可改为“仅本地添加”。“导入已核对项”会一起处理已确认匹配和已明确选择离线添加的行，跳过已登记和仍需核对的项目。移动游戏后，在详情的更多操作中选择“重新定位所选程序”。

“更多 → 补全资料”可检查所选作品或全部可见作品。选择站点和字段后联网预览，默认只填缺项。核对原值和建议值，勾选确认后逐部写入。可以停止任务并单独重试失败及已取消的作品。手填资料和本地展示封面会保留。

在“资料与来源”中选择[资料站点](docs/design/05-metadata.md)，搜索作品或输入外部 ID，预览后确认关联。同一作品可分别关联多个来源，在“各来源的内容”中逐字段比较。选取来源可将该值复制到编辑框，保存并锁定后仅对当前作品生效。打开“档案字段来源顺序”可离线预览、调整或恢复九个字段的来源顺序，保存后对当前档案生效。

在作品主页点击关联作品标题，先看库内同名和别名匹配，也可以联网只读预览。右键选择“资料与封面 → 角色与声优”，可按来源查看配音关系并单独下载 VNDB 角色图片。已下载的图片可离线查看。

- Bangumi、VNDB、Steam、CnGal、鲲 Galgame / NextMoe、月幕 Galgame、Hikarinagi、DLsite 和 2DFan 都可按名称或 ID 查询。VNDB 作品和发行版分别使用 `v` 和 `r` 编号，可与 Steam 商店资料同时保留。月幕开放接口仅限非商业用途。
- 选择“批评空间（经 NextMoe）”时，检索词或 ErogameScape ID 会发给 NextMoe。可在“评分”中查看该目录收录的批评空间分数。
- [TouchGal](https://developer.touchgal.com/) 需要个人 API 令牌。在“设置 → 外部账号”中选择“设置令牌”，再点“检查授权”。Bangumi 公开检索无需登录。要同步[游戏收藏](docs/design/05-metadata.md#关联-bangumi-账号)，在同一页设置 Bangumi 令牌并选择“验证并关联账号”，初始权限为只读。
- 在“设置 → 外部账号”选择“鲲 Galgame 论坛”或“Hikarinagi OAuth”，点击[浏览器登录](docs/design/12-gui.md#浏览器登录)即可授权读取账号和作品资料。无需注册开发者应用或填写 Client ID。未登录时也可查询公开资料。
- 在“设置 → 外部账号 → VNDB Token”获取并填写个人令牌，点击“检查授权”查看账号和列表权限。公开查询无需此令牌。

Windows 将令牌保存在当前用户的凭据管理器中，所有档案共用。Linux 和 macOS 桌面输入的令牌仅本次运行有效。也可为相应进程设置 `ATRIBOX_TOUCHGAL_TOKEN`、`ATRIBOX_BANGUMI_TOKEN` 或 `ATRIBOX_VNDB_TOKEN`。详见[外部账号](docs/design/12-gui.md#外部账号)。

在“资料与来源 → 本地资料”中编辑或比较各来源的字段。切换字段或页签会保留草稿，点“保存并锁定”只保存当前字段。关闭窗口时可以放弃未保存的草稿。联网检索和关联在“关联来源”页签中进行。手工编辑并锁定的字段会在刷新时保留。解锁后恢复[来源优先级](docs/design/05-metadata.md#字段合并)。

**切换封面**时，打开“资料与来源”，在“展示封面”页签选择来源，与左侧的当前封面对比。切换已关联的资料站时，有已保存的封面地址就会自动预览。新条目可先点“预览条目”。选好图片后点“设为展示封面”，立即替换本地图片并重置裁剪。单独换图会保留字段锁定和来源顺序，仅刷新资料也会保留原图。

在 Windows 上，检索资料、预览条目和下载封面会自动使用系统代理及其例外规则。如果已设置 `HTTPS_PROXY` 或 `ALL_PROXY`，则优先使用环境变量。`NO_PROXY` 可指定直连的站点。

点击“游玩记录与计时”查看记录、修正已结束的会话。若游戏有启动器，请选中安装实例后指定实际游戏程序。启动游戏时会按需运行同目录的 `atriboxd.exe`。需要从资源管理器或 Steam 单独启动时，可先开启“持续监听”。在“扫描”中也可以添加要监听的目录，发现的新游戏目录只会列为待确认。关闭桌面窗口不会停止后台。停止后台会结束本档案的计时，游戏继续运行。

在作品主页的“存档”页可立即备份、查看快照和打开存档目录。选择已关联的同步目标，点击“核对远端”对照本地和远端历史。用“处理所选快照…”核对传输。仅远端的快照须先下载到时间线，恢复前另行确认。

选择安装实例后，在“存档与快照”中打开“存档规则”，核对候选位置或手动添加目录、文件和当前用户注册表项。保存后默认在游戏退出且写入稳定时备份。时间线支持比较、命名、锁定、导出和恢复。恢复前会保留本机进度，Steam 默认仅备份。详见[存档规则与恢复](docs/design/08-save-management.md)。

Windows 桌面启动尚未确认存档位置的安装实例时，默认会为 `atribox-monitor.exe` 申请管理员权限。拒绝授权仍会启动游戏。允许后，在启动按钮下方看到“存档监控中”时，请在游戏里存档一次。退出游戏或点“停止并查看”，勾选存档目录或单个文件，点“添加所选候选”，再“预览并保存”。同一安装实例确认规则后就不再自动申请。

监控结果按目录树展示。点击左侧箭头或双击文件夹名可以展开、收起。勾选候选目录会自动勾选下方全部文件，整个目录只占一个存档位置，也会备份以后新增的槽位。取消勾选部分文件后，目录显示半选，只备份仍勾选的项目。要保留目录规则并跳过缓存等无关文件，可在预览前设置“排除项”。

保存后发现选错了位置，可在“存档与快照 → 存档规则”选中错误项，点右上角[重新监控游戏进程](docs/design/08-save-management.md#更正选错的存档位置)。监控中存档一次，勾选正确的目录或文件和“替换原位置”，点“应用到列表”，核对后再“预览并保存”。

在“设置 → 游戏启动”可关闭“未设置存档位置时，启动游戏自动申请管理员权限监控存档”。想手动查找时，打开“存档规则”中的[监控游戏进程](docs/design/08-save-management.md#监控游戏进程)。普通权限可选“游戏运行期间监听目录”，结果可能包含其他程序修改的文件。

## 同步中心

从侧栏打开“同步中心”，选择服务，点“添加同步服务”填写私人目标。保存后可点“测试连接”只读检查远端。点“同步记录”可按年和目标查看已测上传、下载、未计量次数、失败和重试，展开目标查看每日明细。

先选“游戏时间”“游戏存档”或两者，再选全部作品、选中作品、分类、版本、安装实例、未同步或已修改的作品。桌面新增目标默认仅同步会话。每个目标按策略范围记住勾选的内容，若存档选项不可用，请先核对“同步策略”。仅勾选“游戏时间”后点“立即同步”，已同步过的版本如身份一致、无需联网补全资料、没有会话删除和冲突，就会直接同步。其他情况仍先确认。“预览同步”始终可查看计划，在“作品与版本明细”中核对逐版本状态。各目标的游戏时间与存档分别显示状态，点“检查待下载”更新已关联版本的待下载数。

游戏库右键“更多操作 → 同步此作品…”或多选后点“同步所选作品…”可带入同步范围。非 Git 目标的“资料与截图…”单独预览和确认传输。已安装的作品可从“同步目标”直接选择数据并预览。需要手动关联或取回单个快照时点“检查目标”。要单独导入作品，在同步中心选“恢复与导入”。

在 Windows 上，Git HTTPS、WebDAV 和 S3 的手动同步与后台同步都沿用资料检索的[系统代理和例外规则](docs/design/13-cli.md#系统代理)。无需重新添加目标。SSH、SFTP 和共享目录仍沿用原有连接设置。

GitHub 私人仓库建议使用 `https://github.com/所有者/仓库.git`。已安装 GitHub CLI 时优先使用 `gh` 登录，未提供凭据时使用系统 Git 的凭据。可在终端用 `gh auth status --hostname github.com` 核对账号。SSH 仍使用本机 SSH 配置。[按错误码排查](docs/design/16-error-recovery.md#git-同步错误)。

只想在另一台电脑查看游戏库和时长时，添加同一目标，方向选“仅下载”，常规同步选“仅会话”。即使本机没有安装游戏，也能用“全部作品”取回作品、版本和会话。无需存档规则和存档密钥。若会话本身加密，仍需相应密钥。以下命令假设已登记名为 `github` 的私人目标。

```powershell
atribox-cli sync run --remote github --modules sessions --selection all --dry-run
atribox-cli sync run --remote github --modules sessions --selection all --yes
atribox-cli sync status --remote github --json
```

上传前已确认资料条目时，接收端的桌面应用会按原站点和条目 ID [自动补全资料和封面](docs/design/05-metadata.md#接收同步作品后补全资料)。已有作品还在显示默认封面时，在“同步中心”选“游戏时间”和“全部作品”，确认一次允许下载的同步即可，无需删除作品或重新上传。Git 仓库不保存封面图片。

**恢复已移出的作品**时，在“同步中心”选择允许下载的目标、游戏时间和全部作品，点“预览同步”。确认“恢复入库”的作品后，原有版本、会话和个人资料会重新显示，无需安装游戏。只想恢复一部时，使用“恢复与导入”。这两种操作都不会重新关联旧程序路径。

本机没有关联程序或所有关联路径都已失效时，封面以 50% 不透明度显示。为任一版本关联可用程序后，封面恢复正常。

只传存档可用 `atribox-cli sync run --remote github --modules saves --edition <版本ID> --yes`。从“存档与快照”仍可打开单个安装实例的“同步目标”。不同存档路线会分别保留，下载的快照进入时间线，游戏目录保持原样。

Windows 桌面启动前可[核对远端进度](docs/design/08-save-management.md#启动前选择进度)。仅有一个已关联且允许下载存档的普通目标时自动检查，多个或手动目标需自行选择。发现更新或分叉时，核对文件差异后可选“备份并恢复后启动”。离线时可直接使用本机进度。Steam 安装实例默认仅备份。

在“同步策略”中设置方向、范围、触发方式和每版本自动快照保留数。默认手动发起。Windows 用户可先同步一次建立版本关联，再用 `atribox-cli daemon start` 开启常驻后台。选“Windows 常驻后台按事件同步”可分别配置会话或快照变化、游戏退出、桌面启动和退出、定时同步。启动时只下载游戏时间或检查存档。变更按目标合并，失败后按条件重试。详见[范围和触发方式](docs/design/13-cli.md#按模块和范围同步)。

用 [`remote route`](docs/design/13-cli.md#按作品限制普通同步) 可以进一步限制单部作品、多部作品或当前分类成员的会话和存档同步。桌面从“同步目标”进入“作品同步策略”可单独调整当前作品。先离线预览，再确认。分类以后新增的成员不会自动套用本次设置。

在新设备上可从“设置 → 档案与隐私 → 从同步目标导入作品”取回作品、版本和会话，再关联本机程序。

[Git 数据仓库](docs/design/09-git-storage.md)和标准存储采用同步协议 v1。首次使用请登记空目标。开发期不迁移旧数据库或旧目标，即使格式号相同也请保留旧数据，使用新档案和新目标。标题、资料来源 ID、程序摘要等身份信息随记录同步，跨设备按作品汇总时长，存档按版本隔离。请勿使用源码仓库或公开仓库。所有目标都可按需启用[客户端加密](docs/design/13-cli.md#标准存储与密钥)。常规同步不包含本体。如需上传本体，请先确认存档规则，再展开预览详情核对文件。下载只导出到新目录，不会启动程序。

## 试用本地游戏库

以下 PowerShell 命令在临时目录中创建一个独立的示例库。仅登记标题即可使用，传入 `--executable` 可以同时登记已有的程序。

```powershell
$cli = '.\build\windows-release\atribox-cli.exe'
$demo = Join-Path $env:TEMP ('atribox-demo-' + [guid]::NewGuid())
& $cli agent capabilities --json
$game = (& $cli --data-dir $demo game add --title '夏日' --edition '原版' --json | ConvertFrom-Json).data
& $cli --data-dir $demo game update --id $game.id --if-revision $game.revision --status playing
& $cli --data-dir $demo game search --query '夏'
& $cli --data-dir $demo game remove --id $game.id --dry-run --json
```

预览不会删除记录。要移出库，使用 `--yes` 确认，可用 `--if-revision` 指定已审阅的修订。磁盘文件会保留。更多参数与退出码见 [CLI 协议](docs/design/13-cli.md)。

Windows 默认数据库为 `%LOCALAPPDATA%\ATRIBOX\data\atri.db`。在程序旁放置 `portable.flag` 可改用同级 `userdata`。显式传入 `--data-dir` 的优先级最高。便携档案换机时请先运行 `ATRIBOX.exe --choose-device` 核对身份，或使用 `device list` 和 `device select`。参阅[换机与重新授权](docs/design/03-database.md#便携档案换机)。活动数据库请存放在本机磁盘。

程序只打开格式版本为 1 且与当前建表定义匹配的数据库。开发期不迁移旧库。若出现 `UNSUPPORTED_SCHEMA`，请保留原库，用 `--data-dir` 指定新目录。详细规则见[数据库设计](docs/design/03-database.md#开发期数据库)。

在“设置”中打开“数据库备份与恢复”，或运行 `atribox-cli database backup --json` 手动保留一份。日、周和升级前副本分别保留 7、4、3 份。副本包含隐私记录，请另行离线保存整个档案和密钥。桌面启动检查失败时进入只读恢复窗口。恢复只写新目录，参见[备份命令](docs/design/13-cli.md#数据库备份与恢复)和[恢复范围](docs/design/16-error-recovery.md)。

在 Windows 上，可以用 `& .\build\stage-desktop\ATRIBOX.exe --data-dir $demo` 查看上面的示例库。要登记并预览自己信任的本机程序，请把下例中的路径换成实际路径。

```powershell
& $cli --data-dir $demo game install --id $game.id --edition '原版' --executable 'D:\Games\夏日\game.exe'
$plan = (& $cli --data-dir $demo game launch --id $game.id --dry-run --json | ConvertFrom-Json).data
$plan
```

核对 `executable` 与 `working_directory` 后，明确要启动时再执行下面的命令。返回 PID 表示系统已创建进程。启动不会修改游玩状态。

```powershell
& $cli --data-dir $demo game launch --id $game.id --installation $plan.installation_id --if-revision $plan.revision --yes
```

## 自动化与 MCP

先运行 `atribox-cli agent capabilities --json` 和 `atribox-cli schema show --operation game.list --json`。将 `atribox-cli --data-dir <档案目录> mcp serve` 配置为宿主的 stdio 子进程，默认仅开放本机只读查询。普通 CLI 默认拥有档案所有者权限，助手使用独立受限入口。

- [批量处理、分页和退出码](docs/design/13-cli.md#自动化入口)
- [MCP 工具和资源](docs/design/14-mcp.md)
- [授权、一次性审批、任务和撤销](docs/design/15-agent.md)
- [随包 ATRIBOX Skill](skills/atribox/SKILL.md)

用 `atribox-cli version --json` 核对应用、数据库、同步协议、快照清单、CLI 和 Agent API 的版本。整库备份和恢复只开放给本机所有者。

## 设计文档

- [01 产品边界与术语](docs/design/01-product.md)
- [02 核心与进程](docs/design/02-architecture.md)
- [03 本地数据模型](docs/design/03-database.md)
- [04 游戏库与导入](docs/design/04-game-library.md)
- [05 元数据与匹配](docs/design/05-metadata.md)
- [06 启动方案与监控](docs/design/06-launcher.md)
- [07 会话与游玩时长](docs/design/07-playtime.md)
- [08 存档规则、快照与恢复](docs/design/08-save-management.md)
- [09 Git 数据仓库](docs/design/09-git-storage.md)
- [10 多目标同步协议](docs/design/10-sync-protocol.md)
- [11 授权、凭据与隐私](docs/design/11-security.md)
- [12 桌面交互](docs/design/12-gui.md)
- [13 命令行协议](docs/design/13-cli.md)
- [14 MCP 接入](docs/design/14-mcp.md)
- [15 Agent 与审批](docs/design/15-agent.md)
- [16 异常恢复与诊断](docs/design/16-error-recovery.md)
- [17 构建和发行](docs/design/17-build-release.md)
- [18 分期交付与验收](docs/archive/18-implementation-plan.md)

## 贡献

遵循 [开发约定](AGENTS.md)。许可证见 [GNU GPL v3](LICENSE)。
