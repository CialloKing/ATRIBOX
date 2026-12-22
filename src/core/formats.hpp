#pragma once

namespace atri
{
// 远端协议和快照清单可以独立演进，读写检查与版本查询使用同一份定义。
inline constexpr int sync_protocol_version = 2;
inline constexpr int snapshot_schema_version = 1;
} // namespace atri
