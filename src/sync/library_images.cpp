#include "sync/library_images.hpp"
#include "core/content.hpp"

#include <png.h>

namespace atri::sync
{
namespace fs = std::filesystem;
namespace
{
constexpr std::size_t limit = 16 * 1024 * 1024;

void CheckPng(const std::string& bytes, bool screenshot = false)
{
    png_image image = {};
    image.version = PNG_IMAGE_VERSION;
    // 远端 PNG 的长度和尺寸都不可信。完整解码成功后才允许发布到档案。
    const std::unique_ptr<png_image, decltype(&png_image_free)> guard(&image, png_image_free);
    if (png_image_begin_read_from_memory(&image, bytes.data(), bytes.size()) &&
        (screenshot ? std::uint64_t(image.width) * image.height <= 64000000
                    : image.width <= 4096 && image.height <= 4096))
    {
        image.format = PNG_FORMAT_RGBA;
        std::vector<png_byte> pixels(PNG_IMAGE_SIZE(image));
        if (png_image_finish_read(&image, nullptr, pixels.data(), 0, nullptr))
        {
            return;
        }
    }
    if (screenshot)
    {
        throw Error(11, "INVALID_SCREENSHOT", "截图应为不超过 6400 万像素的完整 PNG 图片");
    }
    throw Error(11, "INVALID_COVER", "封面应为完整的 PNG 图片，宽高均不超过 4096 像素");
}

std::string ReadCover(const fs::path& path)
{
    CheckPath(path);
    if (!fs::exists(path))
    {
        return "";
    }
    auto bytes = ReadFileBytes(path, limit);
    CheckPng(bytes);
    return bytes;
}

void Discard(const fs::path& path)
{
    if (!path.empty())
    {
        std::error_code ignored;
        fs::remove(path, ignored);
    }
}
} // namespace

LibraryCover::LibraryCover(const fs::path& profile, const std::string& game, bool selected)
{
    if (selected)
    {
        path_ = Below(profile, "covers/" + game + ".png");
        const auto bytes = ReadCover(path_);
        if (!bytes.empty())
        {
            // 分类预览可能包含数千张封面。只保留摘要，用到该作品时再读原件。
            original_ = Digest(bytes);
        }
    }
}

LibraryCover::~LibraryCover()
{
    Discard(staged_);
}

void LibraryCover::Read(Records& fields) const
{
    if (!original_.empty())
    {
        fields["cover"] = original_;
    }
}

void LibraryCover::Add(TransferStore& store, const Json& batch)
{
    const auto& file = batch.at("cover");
    const auto& value = batch.at("fields").at("cover").at("value");
    Require(file.at("digest") == value && file.at("size") > 0 && file.at("size") <= limit);
    store.ValidateFile("library", file, Diagnosis::None);
    files_.try_emplace(value.get<std::string>(), file);
}

void LibraryCover::Prepare(TransferStore& store, const LibraryPlan& plan, bool preview, Json& batch)
{
    if (plan.download.contains("cover") && !preview)
    {
        const auto& file = files_.at(plan.download.at("cover").get<std::string>());
        fs::create_directories(path_.parent_path());
        staged_ = Below(path_.parent_path(), NewId() + ".partial");
        store.Download("library", file, staged_);
        CheckPng(ReadFileBytes(staged_, limit));
    }
    if (plan.upload.contains("cover"))
    {
        // 冲突选择远端已有封面时只合并父事件，无需重新上传图片。
        const auto digest = plan.upload.at("cover").at("value").get<std::string>();
        if (files_.contains(digest))
        {
            batch["cover"] = files_.at(digest);
        }
        else
        {
            const auto bytes = ReadCover(path_);
            if (bytes.empty() || Digest(bytes) != digest)
            {
                throw Error(7, "PLAN_CHANGED", "本机封面已变化，请重新预览");
            }
            batch["cover"] = store.UploadBytes("library", bytes);
        }
    }
}

bool LibraryCover::PrepareMissing(const std::string& png)
{
    if (path_.empty() || !original_.empty() || png.empty())
    {
        return false;
    }
    CheckPng(png);
    fs::create_directories(path_.parent_path());
    staged_ = Below(path_.parent_path(), NewId() + ".partial");
    WriteNew(staged_, png);
    return true;
}

void LibraryCover::Apply(Transaction& tx)
{
    if (staged_.empty())
    {
        tx.Commit();
        return;
    }
    CheckPath(path_);
    const auto previous = fs::exists(path_) ? ReadFileBytes(path_, limit) : std::string();
    if (fs::exists(path_) != !original_.empty() || (!original_.empty() && Digest(previous) != original_))
    {
        throw Error(7, "PLAN_CHANGED", "本机封面已变化，请重新预览");
    }
    if (original_.empty())
    {
        PublishNew(staged_, path_);
    }
    else
    {
        fs::rename(staged_, path_);
    }
    staged_.clear();
    try
    {
        tx.Commit();
    }
    catch (...)
    {
        // SQLite 提交失败时还原同一份展示副本，避免基线和封面分离。
        if (original_.empty())
        {
            fs::remove(path_);
        }
        else
        {
            staged_ = Below(path_.parent_path(), NewId() + ".partial");
            WriteNew(staged_, previous);
            fs::rename(staged_, path_);
            staged_.clear();
        }
        throw;
    }
}
namespace
{
constexpr std::size_t screenshotLimit = 128 * 1024 * 1024;

void VerifyScreenshot(const std::string& bytes, const Json& value)
{
    if (value.at("bytes") != bytes.size() || value.at("digest") != Digest(bytes))
    {
        throw Error(7, "SCREENSHOT_CHANGED", "截图文件与登记内容不符，已保留本机文件");
    }
    CheckPng(bytes, true);
}
} // namespace

Names LibraryScreenshots::Missing(const Records& values) const
{
    Names missing;
    for (const auto& [field, value] : values)
    {
        if (field.starts_with("screenshot.") && !fs::exists(Below(directory_, field.substr(11) + ".png")))
        {
            missing.insert(field);
        }
    }
    return missing;
}

void LibraryScreenshots::Add(TransferStore& store, const Json& batch, const std::string& field)
{
    const auto& file = batch.at("screenshots").at(field.substr(11));
    const auto& value = batch.at("fields").at(field).at("value");
    Require(file.at("digest") == value.at("digest") && file.at("size") == value.at("bytes"));
    store.ValidateFile("library", file, Diagnosis::None);
    files_.try_emplace(value.at("digest").get<std::string>(), file);
}

void LibraryScreenshots::Repair(LibraryPlan& plan, const Records& values, const Names& missing) const
{
    // 本机只丢失 PNG 时，字段事件可能已经同步。仍要列入预览，不能把丢图当作删除。
    for (const auto& field : missing)
    {
        const auto& value = values.at(field);
        if (!plan.conflicts.contains(field) && files_.contains(value.at("digest").get<std::string>()))
        {
            plan.download.try_emplace(field, value);
        }
    }
}

void LibraryScreenshots::Upload(TransferStore& store, const LibraryPlan& plan, Json& batch) const
{
    for (const auto& [field, event] : plan.upload)
    {
        if (!field.starts_with("screenshot."))
        {
            continue;
        }
        const auto id = field.substr(11);
        const auto& value = event.at("value");
        const auto known = files_.find(value.at("digest").get<std::string>());
        if (known != files_.end())
        {
            batch["screenshots"][id] = known->second;
            continue;
        }
        const auto bytes = ReadFileBytes(Below(directory_, id + ".png"), screenshotLimit);
        VerifyScreenshot(bytes, value);
        batch["screenshots"][id] = store.UploadBytes("library", bytes);
    }
}

void LibraryScreenshots::Download(TransferStore& store, const LibraryPlan& plan)
{
    for (const auto& [field, value] : plan.download)
    {
        if (!field.starts_with("screenshot."))
        {
            continue;
        }
        const auto path = Below(directory_, field.substr(11) + ".png");
        if (fs::exists(path))
        {
            VerifyScreenshot(ReadFileBytes(path, screenshotLimit), value);
            continue;
        }
        fs::create_directories(directory_);
        const auto& file = files_.at(value.at("digest").get<std::string>());
        auto& item = pending_.emplace_back(Below(directory_, NewId() + ".partial"), path);
        store.Download("library", file, item.temporary);
        VerifyScreenshot(ReadFileBytes(item.temporary, screenshotLimit), value);
    }
}

void LibraryScreenshots::Apply(LibraryCover& cover, Transaction& tx)
{
    for (auto& item : pending_)
    {
        PublishNew(item.temporary, item.target);
        item.published = true;
    }
    // 封面与所有截图使用同一个作品事务。提交失败时仅撤销本次新建的文件。
    cover.Apply(tx);
    pending_.clear();
}

LibraryScreenshots::~LibraryScreenshots()
{
    for (const auto& item : pending_)
    {
        Discard(item.published ? item.target : item.temporary);
    }
}
} // namespace atri::sync
