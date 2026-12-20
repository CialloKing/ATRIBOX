# 07 会话与游玩时长

每次实际运行创建唯一 session_id，关联设备、作品和版本。记录 UTC 起止、运行秒数、revision 与完成状态。前台、最小化、挂机及自动播放均计时，系统睡眠暂停累计。用单调时钟配合平台休眠通知或排除休眠的计数器，不能直接用墙钟差计算。

Windows 使用 [QueryUnbiasedInterruptTime](https://learn.microsoft.com/windows/win32/api/realtimeapiset/nf-realtimeapiset-queryunbiasedinterrupttime) 累计清醒时间。按名称初筛后核对实际路径和当前用户。PID 和 [GetProcessTimes](https://learn.microsoft.com/windows/win32/api/processthreadsapi/nf-processthreadsapi-getprocesstimes) 提供的进程创建时间共同标识一次运行。设置计时程序后使用这些程序替代默认启动程序，避免把启动器驻留时间计入游戏。

| 状态 | 操作 |
|---|---|
| 开始 | 记录进程身份，首次有效运行可将未玩或想玩置为在玩 |
| 运行中 | 同一次游玩的进程集合只累计一次，每 30 秒更新本地检查点 |
| 正常退出 | 最后进程退出时持久化时长和同步任务，随后进行存档检测 |
| 重启恢复 | 进程身份相同则续计，否则按上次有效检查点收尾并标明中断 |
| 手动修订 | 保留修订及来源，按同一 ID 更新，允许修正时长或显式删除 |

同步只传输完成记录和后续修订。作品总秒数为其有效会话的和。同 ID 同修订重投不增加时长，同 ID 并行修订保留冲突。两个独立设备各运行两小时即使重叠一小时也累计四小时，显示重叠提醒。通关由玩家确认。

统计按用户选择的时区划分日、周、月、年，跨日按有效运行区间拆分，保持总秒数守恒。覆盖游玩次数、最长单次、连续天数、设备、标签、厂商、作品排行和通关率。报告可以剔除隐私和指定作品，导出 PNG、独立 HTML、JSON、CSV。
