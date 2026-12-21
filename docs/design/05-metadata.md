# 05 元数据与匹配

## 已接入的来源

在“资料与来源”中选定站点，输入检索词或外部 ID，预览条目后确认关联。每次检索只访问所选站点。同一作品可关联多个站点，每站一个 ID。相同标题不会触发自动绑定，外部 ID 不替代作品 UUID。关联和刷新都保留登记标题、安装路径和本地展示封面。

| 来源 | 标识 | ID 示例 | 可补充的资料 |
|---|---|---|---|
| [Bangumi](https://bangumi.github.io/api/) | `bangumi` | `297264` | 游戏条目的原名、中文名、简介、标签和站点评分 |
| [VNDB](https://api.vndb.org/kana) | `vndb` | `v27448` | 多语言标题、开发商、标签和站点评分 |
| [Steam](https://store.steampowered.com/) | `steam` | `1230140` | 商店简介、开发商、发售日和背景图 |
| [CnGal](https://github.com/CnGal/CnGalWebSite) | `cngal` | `91` | 国产作品、制作组、正式发售日、角色和声优 |
| [NextMoe](https://developer.nextmoe.dev/docs/quickstart) | `nextmoe` | `12` | 多语言标题、开发商、标签、角色和声优。简中机翻简介会注明来源，封面优先选非重绘竖图 |
| [月幕 Galgame](https://www.ymgal.games/developer) | `ymgal` | `35584` | 中外文标题、简介、发售日、角色和声优 |

以上来源均可返回封面地址，实际字段依条目而定。预览不会写入资料，确认后可离线查看。需要更换展示封面时单独下载，桌面保存本地 PNG 副本。Windows 的资料请求与封面下载沿用[系统代理规则](13-cli.md)。

Bangumi 的检索请求超时后，改用同站的[备用搜索接口](https://github.com/bangumi/api/blob/master/docs-raw/Search-API.md)再查一次。该接口把编码后的关键词放入 HTTPS 请求路径，候选字段可能较少。预览和绑定仍使用原详情接口，详情超时后重试一次。收到 HTTP 错误（包括限流）时不自动重发。

月幕开放接口仅限非商业用途。AtriBox 使用站点公布的共享客户端，进程内串行请求并复用临时令牌，无需填写个人账号。静态图片按需下载到本机。请勿并发抓取或批量轮询。Steam 商店接口的返回格式可能变化。

## 字段合并

手工锁定优先。解锁后手工值仍保留在来源明细中。未锁定的字段按下表从左到右选取有值的来源。表内三站均缺失时，依次取 CnGal、月幕 Galgame 和 NextMoe。某次刷新缺少字段时保留该站上一次成功取得的值。

| 字段 | 优先顺序 |
|---|---|
| 英文名、厂商、发行版本 | VNDB → Steam → Bangumi |
| 背景图 | Steam → Bangumi → VNDB |
| 其他普通字段，包括简介、封面、角色、声优 | Bangumi → VNDB → Steam |

标签逐行合并去重。站点评分按来源和原量表保留在 `alternatives.rating`，不合成个人评分。

## 接入新来源

1. 在 [sources 目录](../../src/application/sources/) 增加一个适配器，在 [provider.hpp](../../src/application/sources/provider.hpp) 声明查询函数并将实现文件加入 [atribox-core](../../CMakeLists.txt)。`exact=false` 时用 `EncodeQuery` 处理 URL 中的检索词，返回候选。当 `exact=true` 时按已校验的外部 ID 取详情。可参考 [CnGal](../../src/application/sources/cngal.cpp)。
2. 复用 `Request`、`Field`、`Text` 和 `Lines` 解析返回值，只填写 `Subject.external_id` 和已支持的字段。过滤非游戏条目。缺失字段留空。固定接口地址，避免把用户输入作为请求地址。
3. 在 [sources.cpp](../../src/application/sources.cpp) 的 `providers` 登记一次。填写唯一且稳定的标识、显示名、示例 ID、校验函数、查询函数、三个优先级和允许的 HTTPS 封面地址前缀。保留 `manual`、`merged` 两个内部标识。数组顺序决定下拉顺序，权重按常规、发行、背景排列，值越大越优先。
4. 注册表统一写入来源、检查 ID 与封面地址，生成桌面选项、CLI 帮助及 CLI/MCP 的来源枚举。重新构建后运行 `library.lifecycle`，用临时档案核对检索、预览、关联和刷新。同步更新来源说明及站点要求的署名。

## 后续设计

识别链为本地身份映射 → 名称拆分 → 规范化 → 数据源检索 → 候选比较 → 确认绑定。保留原始标题供展示，检索副本清理日期、版本后缀与组名，支持全半角、繁简、罗马音和别名。续作、FD 和重制版保留区别。阈值由样本校准，低置信度保持本地条目。计划允许用户逐字段调整来源优先级。

未登录时只请求可公开访问的资料。Bangumi 登录可选，按实际权限返回结果。首次读取收藏生成差异清单，映射想玩、在玩、玩过、搁置、抛弃，未游玩不强行建收藏。开启写回后分别选择状态、评分、短评和标签，展示首次写入预览。隐私作品默认排除。认证失效只暂停该数据源。

## 验收

离线创建的作品稍后可以补全资料。刷新时保留手工简介，单个来源超时不清空封面。两个相同标题的不同发行版不得靠名称自动合并。
