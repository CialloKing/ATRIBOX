# 05 元数据与匹配

## 添加时匹配

桌面添加单部作品时，默认用识别出的标题检索 Bangumi。拖入文件夹后，只有一个可用启动程序时自动识别并检索，有多个时等待用户选择。没有可靠标题时可手动搜索。资料来源可换成下表中的站点或“离线添加”，当前档案会记住选择。选择或拖入程序、文件夹前切换为离线即可全程不联网。检索只发送标题检索词，预览按条目 ID 读取详情和可用的封面，程序文件和路径留在本机。更换文件夹、程序、来源或检索词会丢弃旧结果，已经发出的请求无法撤回。

检索词与登记标题分开。自动检索会处理下划线和包围副标题的连字符。比较时忽略英文大小写、空格、下划线和连字符，逐项核对原名、中文名、英文名和别名。仅在候选中唯一完整匹配且名称足够长时预选条目。多个同名结果或仅有近似匹配时由玩家选择。

候选列表和导入预览把建议登记的标题放在首位，跳过空白和重复项。英文原名直接保留，例如《ATRI -My Dear Moments-》。判断时看原名本身，至少要有一个拉丁字母，且不能含汉字、假名或其他非拉丁文字。数字和标点不影响判断。其余作品优先用中文译名，其次用英文名，最后用原名。

选中候选时先用搜索结果填写标题，详情返回后补充译名。同一语言以详情为准，缺少时只从同一来源、同一 ID 的搜索结果中补足。详情读取失败时仍可用候选标题仅本地添加。未标明语言的别名只用于匹配。没有可用标题时保留本地识别结果，手动修改过的登记标题不会被后到的资料覆盖。

“确认添加并关联”会保存所选条目和已预览的封面。封面写入独立于数据库事务，获取失败或跳过封面仍能添加资料。选择“仅本地添加”可直接用表单中的标题和版本登记，不关联站点或保存下载图片。之后仍可手动补充。

## 已接入的来源

在“资料与来源”中选定站点，输入检索词或外部 ID，预览条目后确认关联。每次检索只请求所选来源，批评空间的查询由 NextMoe 提供。同一作品可关联多个站点，每站一个 ID。相同标题不会触发自动绑定，外部 ID 不替代作品 UUID。关联和刷新都保留登记标题、安装路径和本地展示封面。

| 来源 | 标识 | ID 示例 | 可补充的资料 |
|---|---|---|---|
| [Bangumi](https://bangumi.github.io/api/) | `bangumi` | `297264` | 游戏条目的原名、中文名、资料栏中标明的英文名、简介、标签和站点评分 |
| [VNDB](https://api.vndb.org/kana) | `vndb` | `v27448` | 多语言标题、开发商、标签和站点评分 |
| [Steam](https://store.steampowered.com/) | `steam` | `1230140` | 商店简介、开发商、发售日和背景图 |
| [CnGal](https://github.com/CnGal/CnGalWebSite) | `cngal` | `91` | 国产作品、制作组、正式发售日、角色和声优 |
| [鲲 Galgame / NextMoe](https://developer.nextmoe.dev/docs/quickstart) | `nextmoe` | `12` | 多语言标题、开发商、标签、角色、声优、关联游戏和本站评分。简中机翻简介会注明来源，封面优先选非重绘竖图 |
| [月幕 Galgame](https://www.ymgal.games/developer) | `ymgal` | `35584` | 中外文标题、简介、发售日、角色和声优 |
| [ErogameScape 批评空间（经 NextMoe）](https://developer.nextmoe.dev/docs/quickstart) | `erogamescape` | `29089` | 目录中的多语言标题和批评空间评分 |
| [Hikarinagi](https://www.hikarinagi.org/) | `hikarinagi` | `38` | 中外文标题、简介、开发商、发售日、非剧透标签、角色、声优、关联游戏和评分 |
| [DLsite](https://www.dlsite.com/soft/) | `dlsite` | `VJ014002` | 商业和同人游戏的名称、品牌、简介、商店上架日、标签和评分 |
| [2DFan](https://github.com/2dfan/domains) | `2dfan` | `8641` | 游戏名称、品牌、发售日、简介、声优、标签和评分 |
| [TouchGal](https://developer.touchgal.com/docs/api) | `touchgal` | `abcd1234`（格式示例） | 名称、别名、简介、发售日、会社、标签、横幅地址和评分。需要个人令牌 |

除批评空间和 TouchGal 外，各来源均可返回封面地址，实际字段依条目而定。预览不会写入资料，确认后可离线查看。需要更换展示封面时单独下载，桌面保存本地 PNG 副本。Windows 的资料请求与封面下载沿用[系统代理规则](13-cli.md)。

Bangumi 的检索请求超时后，改用同站的[备用搜索接口](https://github.com/bangumi/api/blob/master/docs-raw/Search-API.md)再查一次。该接口把编码后的关键词放入 HTTPS 请求路径，候选字段可能较少。预览和绑定仍使用原详情接口，详情超时后重试一次。收到 HTTP 错误（包括限流）时不自动重发。

月幕开放接口仅限非商业用途。AtriBox 使用站点公布的共享客户端，进程内串行请求并复用临时令牌，无需填写个人账号。静态图片按需下载到本机。请勿并发抓取或批量轮询。Steam 商店接口的返回格式可能变化。

## 查询范围与凭据

- 鲲 Galgame 和 NextMoe 共用 `nextmoe`，沿用原来的绑定。关联作品只显示标题，不会自动关联其他作品。
- 选择批评空间时，检索词或批评空间 ID 发送到 `api.nextmoe.dev`。通过 `refs` 复核 ID，只接收带有唯一批评空间编号和有效批评空间评分的游戏。标题来自 NextMoe，评分来自其中标记为 `erogamescape` 的记录。收录范围和更新时间取决于目录。此操作不访问批评空间主站，也不绑定 NextMoe。
- Hikarinagi、DLsite 和 2DFan 读取公开页面。2DFan 使用[官方公布](https://github.com/2dfan/domains)的 `acgfan.top`，仅对登记的 2DFan 图片请求附加该站首页作为来源。页面结构变化或访问验证可能导致查询失败。未请求付费内容、资源链接或补丁。
- [TouchGal 搜索](https://developer.touchgal.com/docs/api/games-search)要求 3 至 100 个字符，使用默认的全年龄筛选。搜索返回名称和八位 ID，预览再读取[详情](https://developer.touchgal.com/docs/api/game-detail)。在开发者门户申请并创建令牌后，按[凭据说明](13-cli.md)配置。令牌只放在该站 API 的请求头中，不写入作品库、命令参数或 MCP 工具结果。

## 字段合并

手工锁定优先。解锁后手工值仍保留在来源明细中。未锁定的字段按下表从左到右选取有值的来源。表内三站均缺失时，依次取 CnGal、月幕 Galgame、鲲 Galgame / NextMoe、Hikarinagi、2DFan、DLsite、TouchGal 和批评空间的目录标题。某次刷新缺少字段时保留该站上一次成功取得的值。

| 字段 | 优先顺序 |
|---|---|
| 英文名、厂商、发行版本 | VNDB → Steam → Bangumi |
| 背景图 | Steam → Bangumi → VNDB |
| 其他普通字段，包括简介、封面、角色、声优 | Bangumi → VNDB → Steam |

标签逐行合并去重。站点评分按来源和原量表保留在 `alternatives.rating`，不合成个人评分。

## 接入新来源

1. 在 [sources 目录](../../src/application/sources/) 增加一个适配器，在 [provider.hpp](../../src/application/sources/provider.hpp) 声明查询函数并将实现文件加入 [atribox-core](../../CMakeLists.txt)。`exact=false` 时用 `EncodeQuery` 处理 URL 中的检索词，返回候选。当 `exact=true` 时按已校验的外部 ID 取详情。可参考 [CnGal](../../src/application/sources/cngal.cpp)。
2. 复用 `Request`、`Field`、`Text` 和 `Lines` 解析返回值，只填写 `Subject.external_id` 和已支持的字段。公开页面可使用 `RequestText` 和[页面解析工具](../../src/application/sources/page.hpp)，Nuxt 数据表按字段解引用，不执行网页脚本。过滤非游戏条目。缺失字段留空。固定接口地址，避免把用户输入作为请求地址。
3. 在 [sources.cpp](../../src/application/sources.cpp) 的 `providers` 登记一次。填写唯一且稳定的标识、显示名、示例 ID、校验函数、查询函数、三个优先级和允许的 HTTPS 封面地址前缀。如图床需要来源页，可在同一项填写固定的封面请求头，勿附加凭据。保留 `manual`、`merged` 两个内部标识。数组顺序决定下拉顺序，权重按常规、发行、背景排列，值越大越优先。
4. 注册表统一写入来源、检查 ID 与封面地址，生成桌面选项、CLI 帮助及 CLI/MCP 的来源枚举。重新构建后运行 `library.lifecycle`，用临时档案核对检索、预览、关联和刷新。同步更新来源说明及站点要求的署名。

## 后续设计

计划继续完善全半角、繁简和罗马音匹配，结合厂商和发售日校准候选排序，允许用户逐字段调整来源优先级。

未登录时只请求可公开访问的资料。Bangumi 登录可选，按实际权限返回结果。首次读取收藏生成差异清单，映射想玩、在玩、玩过、搁置、抛弃，未游玩不强行建收藏。开启写回后分别选择状态、评分、短评和标签，展示首次写入预览。隐私作品默认排除。认证失效只暂停该数据源。

## 验收

离线创建的作品稍后可以补全资料。刷新时保留手工简介，单个来源超时不清空封面。两个相同标题的不同发行版不得靠名称自动合并。
