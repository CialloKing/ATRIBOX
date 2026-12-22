#include "sync/payload.hpp"
#include "core/formats.hpp"

#include <algorithm>
#include <fstream>
#include <set>

namespace atri::sync
{
namespace
{
namespace fs = std::filesystem;
constexpr std::uint64_t block = 16 * 1024 * 1024;

std::string Chunk(const std::string& digest, std::size_t i)
{
    return "parts/" + digest + "/" + std::to_string(i);
}

} // namespace

void ValidateSnapshot(const Json& item)
{
    Require(item.size() == 13 && item.at("schema_version") == snapshot_schema_version &&
            Identifier(item.at("id")) && Identifier(item.at("edition_id")) &&
            Identifier(item.at("game_id")) && Identifier(item.at("device_id")) &&
            (item.at("parent_id") == "" || Identifier(item.at("parent_id"))) &&
            item.at("id") != item.at("parent_id") && item.at("seconds").is_number_unsigned() &&
            item.at("rule_revision").is_number_unsigned() && item.at("created_at").is_string() &&
            (item.at("kind") == "manual" || item.at("kind") == "automatic") && item.at("roots").is_object() &&
            item.at("entries").is_object());
    for (const auto& [key, type] : item.at("roots").items())
    {
        RequireComponent(key);
        Require(type == "file" || type == "directory" || type == "registry");
    }
    std::uint64_t total = 0;
    for (const auto& [path, entry] : item.at("entries").items())
    {
        Require(path.size() < 32768 && std::ranges::count(path, '/') < 128);
        const auto split = path.find('/');
        Require(split != std::string::npos);
        const auto& type = item.at("roots").at(path.substr(0, split));
        Require(type == "directory" || path.substr(split + 1) == (type == "file" ? "file" : "registry.cbor"));
        std::size_t offset = 0;
        for (;;)
        {
            const auto slash = path.find('/', offset);
            const auto part = path.substr(offset, slash - offset);
            RequireComponent(part);
            Require(part != ".git");
            if (slash == std::string::npos)
            {
                break;
            }
            offset = slash + 1;
        }
        Require(entry.size() == 2 && ValidDigest(entry.at("digest")) &&
                entry.at("size").is_number_unsigned());
        const auto size = entry.at("size").get<std::uint64_t>();
        Require(size <= UINT64_MAX - total);
        total += size;
    }
    Require(item.at("size") == total);
}

namespace
{
std::string ReadPart(const Repository& git, const Index& files, const std::string& digest, const Json& parts,
                     std::size_t i)
{
    auto bytes = git.Read(files.at(Chunk(digest, i)));
    const auto& part = parts.at(i);
    Require(part.at("digest") == Digest(bytes) && part.at("size") == bytes.size());
    return bytes;
}

void RestoreParts(const Repository& git, const save::Objects& objects, const Json& entry, const Json& parts,
                  const Index& files)
{
    const auto digest = entry.at("digest").get<std::string>();
    const auto path = objects.Path(digest);
    if (fs::exists(path))
    {
        objects.Verify(entry);
        return;
    }
    fs::create_directories(path.parent_path());
    const auto temp = Below(path.parent_path(), NewId() + ".partial");
    try
    {
        std::ofstream output(temp, std::ios::binary);
        for (std::size_t i = 0; i < parts.size(); ++i)
        {
            const auto bytes = ReadPart(git, files, digest, parts, i);
            output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
        output.close();
        if (!output)
        {
            throw Error(9, "WRITE_FAILED", "无法暂存 Git 存档分块");
        }
        Require(objects.Put(temp, false) == entry);
        objects.Put(temp, true);
        fs::remove(temp);
    }
    catch (...)
    {
        std::error_code ignored;
        fs::remove(temp, ignored);
        throw;
    }
}
} // namespace

std::string StoreTree(const Repository& git, const save::Objects& objects, const Json& manifest)
{
    Index files;
    auto info = manifest;
    auto& chunks = info["chunks"] = Json::object();
    for (const auto& [name, entry] : manifest.at("entries").items())
    {
        const auto digest = entry.at("digest").get<std::string>();
        const auto size = entry.at("size").get<std::uint64_t>();
        if (chunks.contains(digest))
        {
            continue;
        }
        const auto source = objects.Verify(entry);
        std::ifstream input(source, std::ios::binary);
        std::uint64_t remaining = size;
        do
        {
            std::string bytes(static_cast<std::size_t>(std::min(remaining, block)), '\0');
            if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
            {
                throw Error(9, "READ_FAILED", "存档对象读取中断");
            }
            const auto blob = git.Blob(bytes);
            if (size <= block)
            {
                Require(Digest(bytes) == digest);
                files["files/" + name] = blob;
            }
            else
            {
                auto& parts = chunks[digest];
                files[Chunk(digest, parts.size())] = blob;
                Json part;
                part["digest"] = Digest(bytes);
                part["size"] = bytes.size();
                parts.push_back(std::move(part));
            }
            remaining -= bytes.size();
        } while (remaining);
        if (size > block)
        {
            objects.Verify(entry);
        }
    }
    files["manifest.json"] = git.Blob(info.dump());
    return git.Tree(files);
}

Json ReadTree(const Repository& git, const std::string& tree, const save::Objects* destination, Sizes* sizes,
              bool verify)
{
    const auto files = git.Files(tree);
    Require(files.contains("manifest.json"));
    auto manifest = Json::parse(git.Read(files.at("manifest.json")));
    const auto chunks = manifest.at("chunks");
    manifest.erase("chunks");
    ValidateSnapshot(manifest);
    Require(chunks.is_object());
    std::size_t count = 1;
    std::set<std::string> segmented;
    for (const auto& [path, entry] : manifest.at("entries").items())
    {
        const auto digest = entry.at("digest").get<std::string>();
        const auto size = entry.at("size").get<std::uint64_t>();
        if (size <= block)
        {
            const auto name = "files/" + path;
            Require(files.contains(name));
            if (sizes)
            {
                sizes->emplace(files.at(name), size);
            }
            ++count;
            if (verify)
            {
                const auto bytes = git.Read(files.at(name));
                Require(bytes.size() == size && Digest(bytes) == digest);
            }
            if (destination)
            {
                if (fs::exists(destination->Path(digest)))
                {
                    destination->Verify(entry);
                }
                else
                {
                    const auto bytes = git.Read(files.at(name));
                    Require(destination->PutBytes(bytes, false) == entry);
                    destination->PutBytes(bytes, true);
                }
            }
        }
        else if (segmented.insert(digest).second)
        {
            const auto& parts = chunks.at(digest);
            Require(parts.is_array() && parts.size() == 1 + (size - 1) / block);
            std::uint64_t remaining = size;
            std::size_t i = 0;
            for (const auto& part : parts)
            {
                const auto length = std::min(remaining, block);
                Require(part.size() == 2 && part.at("size") == length && ValidDigest(part.at("digest")) &&
                        files.contains(Chunk(digest, i++)));
                remaining -= length;
                if (sizes)
                {
                    sizes->emplace(files.at(Chunk(digest, i - 1)), length);
                }
                ++count;
            }
            if (verify)
            {
                const auto content = HashParts(parts.size(),
                                               [&](std::size_t index)
                                               {
                                                   return ReadPart(git, files, digest, parts, index);
                                               });
                Require(content.size == size && content.digest == digest);
            }
            if (destination)
            {
                RestoreParts(git, *destination, entry, parts, files);
            }
        }
    }
    Require(files.size() == count && segmented.size() == chunks.size());
    return manifest;
}
} // namespace atri::sync
