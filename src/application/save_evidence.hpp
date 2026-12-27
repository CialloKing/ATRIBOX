#pragma once

#include <string_view>

namespace atri::save
{
// 只检查转为 ASCII 小写的单个目录名，避免把图形驱动写入算进采集上限。
inline bool GraphicsCache(std::string_view name)
{
    return name.find("nvidia") != name.npos || name == "nv_cache" || name == "dxcache" || name == "glcache" ||
           name == "d3dscache" || name == "computecache" || name == "shadercache" || name == "shadercaches";
}

enum class Hint
{
    None,
    Data,
    Save
};

inline Hint FolderHint(std::string_view name)
{
    if (name.find("save") != name.npos)
    {
        return Hint::Save;
    }
    // AppData 等公共路径和资源元数据目录本身不能说明游戏在存档。
    if (name == "appdata" || name == "programdata" || name.ends_with("metadata"))
    {
        return Hint::None;
    }
    return name.ends_with("data") || name.starts_with("data_") || name.starts_with("data-") ? Hint::Data
                                                                                            : Hint::None;
}

inline bool SaveExtension(std::string_view name)
{
    return name.ends_with(".sav") || name.ends_with(".save") || name.ends_with(".rpgsave") ||
           name.ends_with(".rmmzsave") || name.ends_with(".ksd") || name.ends_with(".asd") ||
           name.ends_with(".lsd") || name.ends_with(".sl2");
}

inline Hint FileHint(Hint folder, std::string_view name)
{
    if (folder == Hint::Save || SaveExtension(name) || name.find("save") != name.npos ||
        name.starts_with("slot") || name == "persistent")
    {
        return Hint::Save;
    }
    // Data 常被用来放游戏资源，不能仅凭目录名把整个资源目录当成存档。
    if (folder == Hint::Data && (name.ends_with(".bin") || name.ends_with(".dat") ||
                                 name.ends_with(".json") || name.find('.') == name.npos))
    {
        return name.starts_with("state") || name.starts_with("progress") ? Hint::Save : Hint::Data;
    }
    return Hint::None;
}
} // namespace atri::save
