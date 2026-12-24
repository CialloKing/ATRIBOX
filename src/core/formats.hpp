#pragma once

namespace atri
{
// 各格式独立演进，读写和版本查询共用同一份定义。
inline constexpr int database_schema_version = 1;
inline constexpr int sync_protocol_version = 1;
inline constexpr int snapshot_schema_version = 1;
inline constexpr int cli_schema_version = 1;
inline constexpr int agent_api_version = 1;
} // namespace atri
