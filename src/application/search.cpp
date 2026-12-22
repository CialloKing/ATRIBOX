#include "application/store.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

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

struct Variant
{
    char32_t source;
    char32_t simplified;
};

struct KanaPair
{
    char32_t base;
    char32_t small;
    Text syllable;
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

char32_t Simplified(char32_t ch)
{
    if (ch < 0x3400)
    {
        return ch;
    }
    // Keep only one-target mappings so word-dependent traditional forms remain searchable as written.
    static constexpr Variant variants[] = {
#include "core/unihan/simplified.inc"
    };
    const auto found = std::lower_bound(std::begin(variants), std::end(variants), ch,
                                        [](const Variant& variant, char32_t value)
                                        {
                                            return variant.source < value;
                                        });
    return found != std::end(variants) && found->source == ch ? found->simplified : ch;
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

std::u32string SearchFold(std::string_view bytes)
{
    auto text = Fold(bytes);
    for (auto& ch : text)
    {
        ch = Simplified(ch);
    }
    return text;
}

Text KanaSyllable(char32_t ch)
{
    if (ch >= 0x3041 && ch <= 0x3096)
    {
        ch += 0x60;
    }
    // Hepburn readings cover common kana and voiced forms without adding a runtime dependency.
    static constexpr Reading readings[] = {
        {U"a", U"アァ"},  {U"i", U"イィ"},  {U"u", U"ウゥ"},  {U"e", U"エェ"},  {U"o", U"オォ"},
        {U"ka", U"カ"},   {U"ki", U"キ"},   {U"ku", U"ク"},   {U"ke", U"ケ"},   {U"ko", U"コ"},
        {U"ga", U"ガ"},   {U"gi", U"ギ"},   {U"gu", U"グ"},   {U"ge", U"ゲ"},   {U"go", U"ゴ"},
        {U"sa", U"サ"},   {U"shi", U"シ"},  {U"su", U"ス"},   {U"se", U"セ"},   {U"so", U"ソ"},
        {U"za", U"ザ"},   {U"ji", U"ジヂ"}, {U"zu", U"ズヅ"}, {U"ze", U"ゼ"},   {U"zo", U"ゾ"},
        {U"ta", U"タ"},   {U"chi", U"チ"},  {U"tsu", U"ツ"},  {U"te", U"テ"},   {U"to", U"ト"},
        {U"da", U"ダ"},   {U"de", U"デ"},   {U"do", U"ド"},   {U"na", U"ナ"},   {U"ni", U"ニ"},
        {U"nu", U"ヌ"},   {U"ne", U"ネ"},   {U"no", U"ノ"},   {U"ha", U"ハ"},   {U"hi", U"ヒ"},
        {U"fu", U"フ"},   {U"he", U"ヘ"},   {U"ho", U"ホ"},   {U"ba", U"バ"},   {U"bi", U"ビ"},
        {U"bu", U"ブ"},   {U"be", U"ベ"},   {U"bo", U"ボ"},   {U"pa", U"パ"},   {U"pi", U"ピ"},
        {U"pu", U"プ"},   {U"pe", U"ペ"},   {U"po", U"ポ"},   {U"ma", U"マ"},   {U"mi", U"ミ"},
        {U"mu", U"ム"},   {U"me", U"メ"},   {U"mo", U"モ"},   {U"ya", U"ヤャ"}, {U"yu", U"ユュ"},
        {U"yo", U"ヨョ"}, {U"ra", U"ラ"},   {U"ri", U"リ"},   {U"ru", U"ル"},   {U"re", U"レ"},
        {U"ro", U"ロ"},   {U"wa", U"ワ"},   {U"o", U"ヲ"},    {U"n", U"ン"},    {U"vu", U"ヴ"},
        {U"ka", U"ヵ"},   {U"ke", U"ヶ"},
    };
    for (const auto& reading : readings)
    {
        if (reading.characters.find(ch) != Text::npos)
        {
            return reading.syllable;
        }
    }
    return Text();
}

Text KanaCombination(char32_t base, char32_t small)
{
    if (base >= 0x3041 && base <= 0x3096)
    {
        base += 0x60;
    }
    if (small >= 0x3041 && small <= 0x3096)
    {
        small += 0x60;
    }
    static constexpr KanaPair pairs[] = {
        {U'ウ', U'ィ', U"wi"},  {U'ウ', U'ェ', U"we"},  {U'ウ', U'ォ', U"wo"},  {U'ヴ', U'ァ', U"va"},
        {U'ヴ', U'ィ', U"vi"},  {U'ヴ', U'ェ', U"ve"},  {U'ヴ', U'ォ', U"vo"},  {U'シ', U'ェ', U"she"},
        {U'ジ', U'ェ', U"je"},  {U'チ', U'ェ', U"che"}, {U'ツ', U'ァ', U"tsa"}, {U'ツ', U'ィ', U"tsi"},
        {U'ツ', U'ェ', U"tse"}, {U'ツ', U'ォ', U"tso"}, {U'テ', U'ィ', U"ti"},  {U'テ', U'ュ', U"tyu"},
        {U'デ', U'ィ', U"di"},  {U'デ', U'ュ', U"dyu"}, {U'ト', U'ゥ', U"tu"},  {U'ド', U'ゥ', U"du"},
        {U'フ', U'ァ', U"fa"},  {U'フ', U'ィ', U"fi"},  {U'フ', U'ェ', U"fe"},  {U'フ', U'ォ', U"fo"},
        {U'イ', U'ェ', U"ye"},
    };
    for (const auto& pair : pairs)
    {
        if (pair.base == base && pair.small == small)
        {
            return pair.syllable;
        }
    }
    return Text();
}

std::pair<std::u32string, std::u32string> KanaReadings(Text text)
{
    std::u32string full;
    std::u32string initials;
    bool geminate = false;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        auto ch = text[i];
        if (ch >= 0x3041 && ch <= 0x3096)
        {
            ch += 0x60;
        }
        if (ch == U'ッ')
        {
            geminate = true;
            continue;
        }
        if (ch == U'ー')
        {
            const auto vowel = std::find_if(full.rbegin(), full.rend(),
                                            [](char32_t value)
                                            {
                                                return value == U'a' || value == U'e' || value == U'i' ||
                                                       value == U'o' || value == U'u';
                                            });
            if (vowel != full.rend())
            {
                full.push_back(*vowel);
            }
            continue;
        }
        if ((ch < 0x3041 || ch > 0x3096) && (ch < 0x30a1 || ch > 0x30f6))
        {
            geminate = false;
            full.push_back(ch);
            initials.push_back(ch);
            continue;
        }
        auto syllable = std::u32string(KanaSyllable(ch));
        if (syllable.empty())
        {
            geminate = false;
            full.push_back(ch);
            initials.push_back(ch);
            continue;
        }
        if (i + 1 < text.size())
        {
            auto small = text[i + 1];
            if (small >= 0x3041 && small <= 0x3096)
            {
                small += 0x60;
            }
            const auto combined = KanaCombination(ch, small);
            if (!combined.empty())
            {
                syllable = std::u32string(combined);
                ++i;
            }
            else if ((small == U'ャ' || small == U'ュ' || small == U'ョ') && syllable.back() == U'i')
            {
                syllable.back() = small == U'ャ' ? U'a' : small == U'ュ' ? U'u' : U'o';
                ++i;
            }
        }
        if (geminate)
        {
            if (syllable.size() > 1 && syllable[0] == U'c' && syllable[1] == U'h')
            {
                full.push_back(U't');
            }
            else
            {
                const auto consonant = std::find_if(syllable.begin(), syllable.end(),
                                                    [](char32_t value)
                                                    {
                                                        return value != U'a' && value != U'e' &&
                                                               value != U'i' && value != U'o' &&
                                                               value != U'u';
                                                    });
                if (consonant != syllable.end())
                {
                    full.push_back(*consonant);
                }
            }
            geminate = false;
        }
        full.append(syllable);
        initials.push_back(syllable.front());
    }
    return {std::move(full), std::move(initials)};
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
    explicit Query(std::string_view query) : literal_(query), key_(SearchFold(query))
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
            auto word = SearchFold(query.substr(0, end));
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

    Match Rank(std::string_view value, bool title, bool exactTitle) const
    {
        if (value == literal_)
        {
            return Exact;
        }
        if (key_.empty())
        {
            return !exactTitle && value.find(literal_) != std::string_view::npos ? Substring : Missing;
        }
        const auto folded = SearchFold(value);
        if (folded == key_)
        {
            return Normalized;
        }
        if (exactTitle)
        {
            return Missing;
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
            const auto [kana, kanaInitials] = KanaReadings(folded);
            if (kana.find(key_) != Text::npos || kanaInitials.find(key_) != Text::npos)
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

void SearchGames(Database& db, Games& games, const std::string& query, bool exactTitle)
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
        auto best = !exactTitle && game.id == query ? Exact : search.Rank(game.title, true, exactTitle);
        rows.Bind(1, game.id);
        while (best != Exact && rows.Step())
        {
            const auto field = rows.Text(0);
            const auto text = rows.Text(1);
            if (field == "id")
            {
                if (!exactTitle && text == query)
                {
                    best = Exact;
                }
                continue;
            }
            const bool title =
                field == "name_cn" || field == "original" || field == "english" || field == "aliases";
            // 浏览关联作品时，同名角色、厂商和编号都不能算作已入库。
            if ((title && text == game.title) || (exactTitle && !title))
            {
                continue;
            }
            // 禁止在两行别名之间拼接出不存在的标题。
            std::string_view lines(text);
            while (!lines.empty() && best != Exact)
            {
                const auto end = lines.find('\n');
                best = std::min(best, search.Rank(lines.substr(0, end), title, exactTitle));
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
