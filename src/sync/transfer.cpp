#include "sync/transfer.hpp"
#include "core/content.hpp"
#include "core/formats.hpp"
#include "core/path.hpp"
#include "sync/identity.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <zstd.h>

namespace atri::sync
{
namespace fs = std::filesystem;
namespace
{
constexpr std::size_t average = 1024 * 1024, minimum = average / 4, maximum = average * 4;
const std::string rootPrefix = "a6-v" + std::to_string(sync_protocol_version) + "-root-";

bool OtherProtocol(std::string_view name)
{
    // 只有带数字版本的根标识才表示协议不兼容，普通外部文件仍按外来目录处理。
    if (!name.starts_with("a6-v") || name.starts_with(rootPrefix))
    {
        return false;
    }
    const auto end = name.find_first_not_of("0123456789", 4);
    return end != std::string_view::npos && end > 4 && name.substr(end).starts_with("-root-");
}

// 用固定种子生成 Gear 表，确保跨设备、编译器和版本的切点可复现。
constexpr auto Gear()
{
    std::array<std::uint64_t, 256> result;
    std::uint64_t x = 0x1392fdb7ac891ea5ULL;
    for (auto& item : result)
    {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        item = x;
    }
    return result;
}

std::size_t FastCDC(std::string_view data)
{
    static constexpr auto gear = Gear();
    std::uint64_t hash = 0;
    for (std::size_t i = minimum; i < data.size(); ++i)
    {
        hash = (hash << 1) + gear[static_cast<unsigned char>(data[i])];
        // 在目标长度前收紧切点条件，之后放宽，限制极短和极长块的比例。
        const auto mask = i < average ? 2 * average - 1 : average / 2 - 1;
        if ((hash & mask) == 0)
        {
            return i;
        }
    }
    return data.size();
}

std::string Pack(std::string_view data)
{
    std::string packed(ZSTD_compressBound(data.size()) + 1, 'Z');
    const auto n = ZSTD_compress(packed.data() + 1, packed.size() - 1, data.data(), data.size(), 3);
    if (ZSTD_isError(n) || n >= data.size())
    {
        return "R" + std::string(data);
    }
    packed.resize(n + 1);
    return packed;
}

std::string Unpack(std::string bytes, std::size_t length)
{
    Require(!bytes.empty() && length <= maximum);
    if (bytes.front() == 'R')
    {
        Require(bytes.size() == length + 1);
        return bytes.substr(1);
    }
    std::string plain(length, '\0');
    Require(bytes.front() == 'Z' &&
            ZSTD_decompress(plain.data(), length, bytes.data() + 1, bytes.size() - 1) == length);
    return plain;
}

std::string Domain(const std::string& marker)
{
    const auto end = marker.find('-', 5);
    Require(marker.starts_with("a6-d-") && end != std::string::npos && ValidDigest(marker.substr(end + 1)));
    const auto domain = marker.substr(5, end - 5);
    Require(domain == "game" || domain == "sessions" || domain == "saves" || domain == "library");
    return domain;
}

void Cache(const fs::path& dest, const std::string& bytes)
{
    fs::create_directories(dest.parent_path());
    const auto temp = Below(dest.parent_path(), NewId() + ".partial");
    WriteNew(temp, bytes);
    CheckPath(dest);
    fs::rename(temp, dest);
}
} // namespace

TransferStore::TransferStore(const fs::path& profile, const Json& target, bool preview,
                             TransferActivity* activity, const std::string& modules)
    : preview_(preview), activity_(activity), store_(OpenStorage(target)),
      names_(
          [&]
          {
              store_->traffic = activity ? &activity->bytes : nullptr;
              return store_->List();
          }()),
      // 首次建立目标要确认完整加密策略。已存在的明文模块不解锁其他模块的密钥。
      cipher_(target.at("options"), names_.empty() ? "all" : modules),
      policy_(target.at("options").at("encrypt"))
{
    fresh = names_.empty();
    for (const auto& name : names_)
    {
        if (OtherProtocol(name))
        {
            throw Error(11, "UNSUPPORTED_SYNC_PROTOCOL", "同步协议版本不兼容，请保留原目录并使用匹配的程序");
        }
        if (name.starts_with(rootPrefix))
        {
            Require(repository.empty() && name.size() == rootPrefix.size() + 36 + 1 + 64);
            repository = name.substr(rootPrefix.size(), 36);
            Require(Identifier(repository) && name.at(rootPrefix.size() + 36) == '-');
            const auto bytes = store_->Read(name);
            Require(name.ends_with(Digest(bytes)));
            received_ += bytes.size();
            markers.insert(name);
            const auto header = Json::parse(bytes);
            const auto mode = header.at("encrypt").get<std::string>();
            Require(header.size() == 3 && header.at("repository_id") == repository &&
                    ValidEncryption(mode, false) && ValidDigest(header.at("check")));
            // 未选模块的密码校验值只随根标识核对，已选加密模块仍要求完整策略和密钥一致。
            const bool protectedData = Encrypted(mode, modules) || Encrypted(policy_, modules);
            if ((policy_ != "none" && mode != policy_) ||
                ((protectedData || mode == "none" || modules == "all") && bytes != Header()))
            {
                throw UnlockError(11, "AUTHENTICATION_FAILED", "密钥或加密范围与目标不匹配。");
            }
        }
        else if (name.starts_with("a6-d-"))
        {
            Domain(name);
            markers.insert(name);
        }
        else if (!name.starts_with("a6-b-") && !name.starts_with("a6-o-"))
        {
            throw Error(7, "FOREIGN_REPOSITORY", "请选择空目录或独立的 ATRIBOX 目标");
        }
    }
    if (!fresh && repository.empty())
    {
        throw Error(7, "REPOSITORY_CHANGED", "目标身份缺失");
    }
    if (target.at("repository_id") != "" && target.at("repository_id") != repository)
    {
        throw Error(7, "REPOSITORY_CHANGED", "同步目标被替换或清空");
    }
    if (fresh)
    {
        repository = NewId();
    }
    cache_ = Below(profile, "transfers/" + target.at("id").get<std::string>() + "/" + repository);
}

std::string TransferStore::Header() const
{
    Json header;
    header["repository_id"] = repository;
    header["encrypt"] = policy_;
    header["check"] = cipher_.Identity(repository, policy_);
    return header.dump();
}

void TransferStore::Initialize()
{
    if (fresh && !preview_)
    {
        const auto bytes = Header();
        const auto root = rootPrefix + repository + "-" + Digest(bytes);
        Put(root, bytes);
        const auto entries = store_->List();
        Require(entries.contains(root));
        markers.insert(root);
        for (const auto& name : entries)
        {
            if (name.starts_with(rootPrefix) && name != root)
            {
                throw Error(7, "REMOTE_CHANGED", "多个设备同时初始化了目标，请检查空目录");
            }
        }
    }
}

void TransferStore::Put(const std::string& name, const std::string& bytes)
{
    if (bytes.size() > maxObject)
    {
        throw Error(11, "OBJECT_TOO_LARGE", "同步清单超过单次传输上限");
    }
    try
    {
        store_->Write(name, bytes);
    }
    catch (const Error& e)
    {
        // 连接断开时服务端可能已经收齐。只在回读完全相同的情况下确认。
        if (!e.retryable || !store_->List().contains(name))
        {
            throw;
        }
    }
    Require(store_->Read(name) == bytes);
    names_.insert(name);
    sent_ += bytes.size();
}

std::string TransferStore::Fetch(const std::string& name, const std::string& id, bool cache)
{
    Require(names_.contains(name) && ValidDigest(id));
    const auto path = Below(cache_, id);
    if (cache && fs::exists(path))
    {
        auto bytes = ReadFileBytes(path);
        if (Digest(bytes) == id)
        {
            ++reused_;
            return bytes;
        }
    }
    auto bytes = store_->Read(name);
    if (Digest(bytes) != id)
    {
        throw Error(11, "DAMAGED_OBJECT", "远端内容校验失败");
    }
    received_ += bytes.size();
    if (cache && !preview_)
    {
        ++downloaded_;
        Cache(path, bytes);
    }
    return bytes;
}

Json TransferStore::Manifest(const std::string& marker)
{
    const auto domain = Domain(marker);
    const auto hash = marker.substr(marker.size() - 64);
    const auto body = Fetch("a6-b-" + domain + "-" + hash, hash, false);
    auto document = Json::parse(cipher_.Decode(domain, repository + "/manifest", body));
    CheckProtocol(document);
    Require(document.at("repository_id") == repository && document.at("type") == domain &&
            Identifier(document.at("device_id")) &&
            (domain == "library" || Identifier(document.at("edition_id"))) &&
            Identifier(document.at("game_id")));
    if (activity_)
    {
        // 清单读取也产生流量，之后隐藏或排除其中任一作品时不能展示整批数字。
        activity_->games.insert(document.at("game_id"));
    }
    return document;
}

std::string TransferStore::Publish(const std::string& domain, Json document)
{
    document["protocol_version"] = sync_protocol_version;
    document["repository_id"] = repository;
    document["type"] = domain;
    const auto bytes = cipher_.Encode(domain, repository + "/manifest", document.dump());
    const auto suffix = domain + "-" + Digest(bytes);
    const auto marker = "a6-d-" + suffix;
    if (!preview_ && !markers.contains(marker))
    {
        Put("a6-b-" + suffix, bytes);
        // 发布标志是空文件，列表中可见即完整。没有共享索引，也不覆盖其他设备的批次。
        Put(marker, "");
        markers.insert(marker);
    }
    return marker;
}

Json TransferStore::Block(const std::string& domain, std::string_view bytes)
{
    const auto digest = Digest(bytes);
    const auto context = repository + "/" + digest;
    const auto key = domain + "/" + digest;
    std::string id;
    if (const auto match = known_.find(key); match != known_.end())
    {
        id = match->second;
        ++reused_;
    }
    else
    {
        // 中断后复用带随机 nonce 的同一密文，避免再次上传已验证的块。
        const auto path = Below(cache_, "out-" + Digest(key));
        std::string wire;
        if (fs::exists(path))
        {
            wire = ReadFileBytes(path);
            Require(Unpack(cipher_.Decode(domain, context, wire), bytes.size()) == bytes);
        }
        else
        {
            wire = cipher_.Encode(domain, context, Pack(bytes));
            if (!preview_)
            {
                Cache(path, wire);
            }
        }
        id = Digest(wire);
        const auto name = "a6-o-" + domain + "-" + id;
        if (names_.contains(name) && store_->Read(name) == wire)
        {
            ++reused_;
        }
        else
        {
            if (!preview_)
            {
                Put(name, wire);
            }
            ++uploaded_;
            uploadBytes_ += wire.size();
        }
        // 分类内其他作品会继续传输，只有写入并回读成功的块才能供后续作品复用。
        known_.emplace(key, id);
    }
    Json part;
    part["digest"] = digest;
    part["size"] = bytes.size();
    part["object"] = id;
    return part;
}

Json TransferStore::UploadBytes(const std::string& domain, std::string_view bytes)
{
    // 封面只传输已完成解码检查的同一份字节，不能在上传时重新打开可能已替换的路径。
    if (KeyMaterial(bytes))
    {
        throw Error(11, "PRIVATE_FILE", "待传输文件含有 ATRIBOX 密钥，请移出同步范围");
    }
    Json file;
    file["digest"] = Digest(bytes);
    file["size"] = bytes.size();
    auto& parts = file["parts"] = Json::array();
    while (!bytes.empty())
    {
        const auto length = FastCDC(bytes.substr(0, maximum));
        parts.push_back(Block(domain, bytes.substr(0, length)));
        bytes.remove_prefix(length);
    }
    return file;
}

Json TransferStore::Upload(const std::string& domain, const fs::path& source)
{
    CheckPath(source);
    const auto before = fs::last_write_time(source);
    Json file;
    auto& parts = file["parts"] = Json::array();
    std::string pending;
    const auto flush = [&]
    {
        const auto view = std::string_view(pending).substr(0, maximum);
        const auto length = FastCDC(view);
        parts.push_back(Block(domain, view.substr(0, length)));
        pending.erase(0, length);
    };
    // 摘要与分块消费同一字节流，避免大文件重复读取或校验到另一个版本。
    const auto content =
        HashFile(source,
                 [&](std::string_view bytes)
                 {
                     if (parts.empty() && pending.empty() && KeyMaterial(bytes))
                     {
                         throw Error(11, "PRIVATE_FILE", "待传输文件含有 ATRIBOX 密钥，请移出同步范围");
                     }
                     pending.append(bytes);
                     if (pending.size() >= maximum)
                     {
                         flush();
                     }
                 });
    while (!pending.empty())
    {
        flush();
    }
    file["digest"] = content.digest;
    file["size"] = content.size;
    if (fs::last_write_time(source) != before || fs::file_size(source) != content.size)
    {
        throw Error(7, "SOURCE_CHANGED", "传输期间本机文件变化，未发布清单", true);
    }
    return file;
}

std::string TransferStore::ReadPart(const std::string& domain, const Json& part, bool cache)
{
    const auto id = part.at("object").get<std::string>();
    const auto digest = part.at("digest").get<std::string>();
    auto bytes = Fetch("a6-o-" + domain + "-" + id, id, cache);
    auto plain = Unpack(cipher_.Decode(domain, repository + "/" + digest, bytes), part.at("size"));
    Require(Digest(plain) == digest);
    return plain;
}

void TransferStore::ValidateFile(const std::string& domain, const Json& file, Diagnosis diagnosis)
{
    Require(file.size() == 3 && file.at("size").is_number_unsigned() && ValidDigest(file.at("digest")) &&
            file.at("parts").is_array());
    auto left = file.at("size").get<std::uint64_t>();
    const auto& parts = file.at("parts");
    bool missing = false;
    for (const auto& part : parts)
    {
        const auto id = part.at("object").get<std::string>();
        const auto digest = part.at("digest").get<std::string>();
        const auto n = part.at("size").get<std::uint64_t>();
        Require(part.size() == 3 && part.at("size").is_number_unsigned() && n && n <= maximum && n <= left &&
                (n == left || n >= minimum) && ValidDigest(id) && ValidDigest(digest));
        missing |= !names_.contains("a6-o-" + domain + "-" + id);
        left -= n;
        known_.emplace(domain + "/" + digest, id);
    }
    Require(left == 0);
    if (missing)
    {
        throw Error(11, "MISSING_OBJECT", "远端清单引用的分块缺失");
    }
    if (diagnosis == Diagnosis::Full)
    {
        // 诊断必须读目标本身，不能用已下载的正确副本掩盖远端损坏。
        const auto actual = HashParts(parts.size(),
                                      [&](std::size_t index)
                                      {
                                          return ReadPart(domain, parts.at(index), false);
                                      });
        if (file.at("digest") != actual.digest || file.at("size") != actual.size)
        {
            throw Error(11, "DAMAGED_OBJECT", "远端文件校验失败");
        }
    }
}

void TransferStore::Download(const std::string& domain, const Json& file, const fs::path& destination)
{
    CheckPath(destination);
    if (fs::exists(destination) ||
        fs::space(destination.parent_path()).available < file.at("size").get<std::uint64_t>())
    {
        throw Error(9, "DESTINATION_UNAVAILABLE", "目标文件已存在或空间不足");
    }
    std::ofstream output(destination, std::ios::binary);
    for (const auto& part : file.at("parts"))
    {
        const auto plain = ReadPart(domain, part, true);
        output.write(plain.data(), static_cast<std::streamsize>(plain.size()));
    }
    output.close();
    if (!output)
    {
        throw Error(9, "WRITE_FAILED", "无法暂存完整文件");
    }
    const auto actual = HashFile(destination);
    Require(file.at("digest") == actual.digest && file.at("size") == actual.size);
}

Json TransferStore::Counts() const
{
    Json result;
    result["uploaded_chunks"] = uploaded_;
    result["upload_bytes"] = uploadBytes_;
    result["downloaded_chunks"] = downloaded_;
    result["reused_chunks"] = reused_;
    result["published_bytes"] = sent_;
    result["received_bytes"] = received_;
    return result;
}
} // namespace atri::sync
