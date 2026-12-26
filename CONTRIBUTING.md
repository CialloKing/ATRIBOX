# 参与 ATRIBOX

欢迎报告问题、改进使用说明、补充翻译或提交代码。开始前可先看[已有反馈](https://github.com/CialloKing/ATRIBOX/issues)和[路线图](ROADMAP.md)。最初的产品讨论见 [Issue #1](https://github.com/CialloKing/ATRIBOX/issues/1)。

## 报告问题

请注明操作系统、安装方式、发布标签或提交号，写出复现步骤、预期结果和实际结果。启动程序识别问题可以提供脱敏后的文件名和目录层级。同步问题请说明目标类型、传输方向、勾选的数据和错误码。

请勿上传私人游戏文件、完整档案、存档、令牌、密钥或含个人信息的日志。截图前检查用户名、路径、远端地址和隐藏作品。

## 修改文档

- 首页面向初次使用的玩家。具体操作放在[使用指南](docs/user/README.md)，编译和自动化放在[开发文档](docs/development/README.md)。
- 当前行为与设计见[设计文档](docs/design/README.md)。已结束的计划和验收记录放在[历史归档](docs/archive/README.md)。
- 更新入口名称时核对中英文文档和相关链接。截图使用临时示例库。

## 修改代码

1. 阅读[开发约定](AGENTS.md)、[产品规格](docs/spec.md)和涉及的设计。共用 Application API，保持核心、CLI、后台和 MCP 独立于 Qt。
2. 按[构建指南](docs/development/README.md)选择平台预设。使用仓库的 clang-format 配置，提交前复核差异。
3. 用临时档案和隔离的同步目标复现问题，按风险补充必要的测试。改变业务操作时核对 CLI、MCP、文档和 [Skill](skills/atribox/SKILL.md)。
4. 每次提交聚焦一项改动，使用中文提交信息。拉取请求中说明用户可见变化、验证结果和未验证的环境。

项目按 [GNU GPL v3](LICENSE) 分发。
