#include "sync/library_cover.hpp"
#include "core/content.hpp"

#include <png.h>

namespace atri::sync
{
namespace fs = std::filesystem;
namespace
{
constexpr std::size_t limit = 16 * 1024 * 1024;

void CheckCover(const std::string& bytes)
{
    png_image image = {};
    image.version = PNG_IMAGE_VERSION;
    // 远端 PNG 的长度和尺寸都不可信。完整解码成功后才允许替换旧封面。
    const std::unique_ptr<png_image, decltype(&png_image_free)> guard(&image, png_image_free);
    if (png_image_begin_read_from_memory(&image, bytes.data(), bytes.size()) && image.width <= 4096 &&
        image.height <= 4096)
    {
        image.format = PNG_FORMAT_RGBA;
        std::vector<png_byte> pixels(PNG_IMAGE_SIZE(image));
        if (png_image_finish_read(&image, nullptr, pixels.data(), 0, nullptr))
        {
            return;
        }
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
    CheckCover(bytes);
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
        CheckCover(ReadFileBytes(staged_, limit));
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
} // namespace atri::sync
