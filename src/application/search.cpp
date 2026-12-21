#include "application/store.hpp"

#include <algorithm>
#include <array>
#include <iterator>

namespace atri::storage
{
namespace
{
using Text = std::u32string_view;

struct Reading
{
    Text syllable;
    Text characters;
};

Text Pinyin(char32_t ch)
{
    if (ch < 0x3400)
    {
        return Text();
    }
    // clang-format off
    static constexpr Reading readings[] =
    {
#include "core/unihan/mandarin.inc"
    };
    // clang-format on
    // 按码点只保存音节下标，首次拼音查询才展开。该表没有玩家数据。
    static const auto lookup = []
    {
        std::vector<std::uint16_t> indices;
        for (std::size_t i = 0; i < std::size(readings); ++i)
        {
            for (const auto c : readings[i].characters)
            {
                if (c >= indices.size())
                {
                    indices.resize(c + 1024);
                }
                indices[c] = static_cast<std::uint16_t>(i + 1);
            }
        }
        return indices;
    }();
    return ch < lookup.size() && lookup[ch] ? readings[lookup[ch] - 1].syllable : Text();
}

char32_t Next(std::string_view& bytes)
{
    const auto first = static_cast<unsigned char>(bytes.front());
    bytes.remove_prefix(1);
    if (first < 128)
    {
        return first;
    }
    if (first < 0xc2 || first > 0xf4)
    {
        return 0xfffd;
    }
    const int rest = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
    char32_t ch = first & (0x3f >> rest);
    for (int i = 0; i < rest; ++i)
    {
        if (bytes.empty() || (bytes.front() & 0xc0) != 0x80)
        {
            return 0xfffd;
        }
        ch = (ch << 6) | (bytes.front() & 0x3f);
        bytes.remove_prefix(1);
    }
    if ((rest == 2 && ch < 0x800) || (rest == 3 && ch < 0x10000) || (ch >= 0xd800 && ch <= 0xdfff) ||
        ch > 0x10ffff)
    {
        return 0xfffd;
    }
    return ch;
}

std::u32string Fold(std::string_view bytes)
{
    constexpr Text narrow = U"。「」、・ヲァィゥェォャュョッーアイウエオカキクケコサシスセソタチツテトナニヌ"
                            U"ネノハヒフヘホマミムメモヤユヨラリルレロワン\u3099\u309a";
    constexpr Text separators = U" \t\r\n　-‐‑–—―_~〜·・:;,.!?\"'()[]{}<>/\\、。…《》【】「」『』〈〉‘’“”";
    static_assert(narrow.size() == 0xff9f - 0xff61 + 1);
    std::u32string text;
    text.reserve(bytes.size());
    while (!bytes.empty())
    {
        auto c = Next(bytes);
        if (c >= 0xff01 && c <= 0xff5e)
        {
            c -= 0xfee0;
        }
        else if (c >= 0xff61 && c <= 0xff9f)
        {
            c = narrow[c - 0xff61];
        }
        if (c >= 'A' && c <= 'Z')
        {
            c += 'a' - 'A';
        }
        if (c < 0x3400 && separators.find(c) != Text::npos)
        {
            continue;
        }
        // 半角浊音由两个字符组成，合并后与标题中的全角假名比较。
        if ((c == 0x3099 || c == 0x309a) && !text.empty())
        {
            const auto base = text.back();
            if (c == 0x3099 && base == U'ウ')
            {
                text.back() = U'ヴ';
                continue;
            }
            if (Text(U"ハヒフヘホ").find(base) != Text::npos ||
                (c == 0x3099 && Text(U"カキクケコサシスセソタチツテト").find(base) != Text::npos))
            {
                text.back() += c == 0x3099 ? 1 : 2;
                continue;
            }
        }
        text.push_back(c == U'ü' || c == U'Ü' ? U'v' : c);
    }
    return text;
}

enum Match
{
    Exact,
    Normalized,
    Substring,
    Fuzzy,
    Missing
};

class Query
{
  public:
    explicit Query(std::string_view query) : literal_(query), key_(Fold(query))
    {
        // 单字母只查原文，避免一个声母命中几乎整个游戏库。
        roman_ = key_.size() >= 2 && std::ranges::all_of(key_,
                                                         [](char32_t c)
                                                         {
                                                             return (c >= 'a' && c <= 'z') ||
                                                                    (c >= '0' && c <= '9');
                                                         });
        while (!query.empty())
        {
            const auto end = query.find(' ');
            auto word = Fold(query.substr(0, end));
            if (!word.empty())
            {
                words_.push_back(std::move(word));
            }
            if (end == std::string_view::npos)
            {
                break;
            }
            query.remove_prefix(end + 1);
        }
    }

    Match Rank(std::string_view value, bool title) const
    {
        if (value == literal_)
        {
            return Exact;
        }
        if (key_.empty())
        {
            return value.find(literal_) != std::string_view::npos ? Substring : Missing;
        }
        const auto folded = Fold(value);
        if (folded == key_)
        {
            return Normalized;
        }
        if (folded.find(key_) != Text::npos)
        {
            return Substring;
        }
        if (!title)
        {
            return Missing;
        }
        if (words_.size() > 1)
        {
            std::size_t position = 0;
            for (const auto& word : words_)
            {
                const auto offset = folded.find(word, position);
                if (offset == Text::npos)
                {
                    position = Text::npos;
                    break;
                }
                position = offset + word.size();
            }
            if (position != Text::npos)
            {
                return Fuzzy;
            }
        }
        if (roman_)
        {
            std::u32string full, initials;
            for (const auto ch : folded)
            {
                const auto syllable = Pinyin(ch);
                if (syllable.empty())
                {
                    full.push_back(ch);
                    initials.push_back(ch);
                }
                else
                {
                    full += syllable;
                    initials.push_back(syllable.front());
                }
            }
            if (full.find(key_) != Text::npos || initials.find(key_) != Text::npos)
            {
                return Fuzzy;
            }
        }
        return Missing;
    }

  private:
    std::string_view literal_;
    std::u32string key_;
    std::vector<std::u32string> words_;
    bool roman_;
};
} // namespace

std::u32string TitleKey(std::string_view text)
{
    return Fold(text);
}

void SearchGames(Database& db, Games& games, const std::string& query)
{
    const Query search(query);
    // 复合主键以 game_id 开头。+field 让 SQLite 每部只扫描一个连续区间，
    // 避免按 IN 中每个字段反复定位，同时不读取简介和图片等大字段。
    auto rows = db.Prepare(R"sql(
        SELECT 'id',external_id FROM external_ids WHERE game_id=?1
        UNION ALL
        SELECT field,value FROM metadata_fields WHERE game_id=?1 AND
            +field IN ('name_cn','original','english','aliases','developer','tags','characters','cast')
    )sql");
    // 只查询已通过访问检查的作品。多字段命中取最佳匹配，级别相同时保留游戏库排序。
    std::array<Games, Missing> groups;
    for (auto& game : games)
    {
        auto best = game.id == query ? Exact : search.Rank(game.title, true);
        rows.Bind(1, game.id);
        while (best != Exact && rows.Step())
        {
            const auto field = rows.Text(0);
            const auto text = rows.Text(1);
            if (field == "id")
            {
                if (text == query)
                {
                    best = Exact;
                }
                continue;
            }
            const bool title =
                field == "name_cn" || field == "original" || field == "english" || field == "aliases";
            if (title && text == game.title)
            {
                continue;
            }
            // 禁止在两行别名之间拼接出不存在的标题。
            std::string_view lines(text);
            while (!lines.empty() && best != Exact)
            {
                const auto end = lines.find('\n');
                best = std::min(best, search.Rank(lines.substr(0, end), title));
                if (end == std::string_view::npos)
                {
                    break;
                }
                lines.remove_prefix(end + 1);
            }
        }
        rows.Reset();
        if (best != Missing)
        {
            groups[best].push_back(std::move(game));
        }
    }
    games.clear();
    for (auto& group : groups)
    {
        std::ranges::move(group, std::back_inserter(games));
    }
}
} // namespace atri::storage
