#include "StringTranslate.h"

#include "GameResources.h"
#include "platform/Log.h"
#include <algorithm>
#include <cstring>
#include <memory>

namespace
{
std::unique_ptr<std::istream> openLanguageResource(const std::string &path)
{
    return GameResources::open(path);
}

bool hasCodepointAtLeast256(const std::string &text)
{
    for (std::size_t i = 0; i < text.size();)
    {
        unsigned char c = (unsigned char)text[i];
        unsigned int codepoint = 0;
        std::size_t length = 1;
        if (c < 0x80)
        {
            codepoint = c;
        }
        else if ((c & 0xe0) == 0xc0 && i + 1 < text.size())
        {
            codepoint = ((c & 0x1f) << 6) | ((unsigned char)text[i + 1] & 0x3f);
            length = 2;
        }
        else if ((c & 0xf0) == 0xe0 && i + 2 < text.size())
        {
            codepoint = ((c & 0x0f) << 12) | (((unsigned char)text[i + 1] & 0x3f) << 6)
                      | ((unsigned char)text[i + 2] & 0x3f);
            length = 3;
        }
        else if ((c & 0xf8) == 0xf0 && i + 3 < text.size())
        {
            codepoint = ((c & 0x07) << 18) | (((unsigned char)text[i + 1] & 0x3f) << 12)
                      | (((unsigned char)text[i + 2] & 0x3f) << 6)
                      | ((unsigned char)text[i + 3] & 0x3f);
            length = 4;
        }
        else
        {
            codepoint = 0x100;
        }
        if (codepoint >= 0x100)
            return true;
        i += length;
    }
    return false;
}

#if defined(PS2_PLATFORM) || defined(DSI_PLATFORM)
// Whole-file version of hasCodepointAtLeast256: true only if every value in
// the file (key=value lines; keys are always plain-ASCII identifiers, so
// only values are worth checking) stays inside codepoints 0..255. A missing
// or unreadable file returns false -- exclude rather than guess.
bool languageFileIsLatin1Only(const std::string &path)
{
    std::unique_ptr<std::istream> owned = openLanguageResource(path);
    std::istream *input = owned.get();
    if (input == nullptr || !(*input))
        return false;

    std::string line;
    while (std::getline(*input, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        if (hasCodepointAtLeast256(line))
            return false;
    }
    return true;
}
#endif
}

#if PLATFORM_DSI
void StringTranslate::Table::clear()
{
    std::vector<char>().swap(text);
    std::vector<std::uint32_t>().swap(keys);
}

void StringTranslate::Table::add(const std::string &key, const std::string &value)
{
    keys.push_back(static_cast<std::uint32_t>(text.size()));
    text.insert(text.end(), key.c_str(), key.c_str() + key.size() + 1);
    text.insert(text.end(), value.c_str(), value.c_str() + value.size() + 1);
}

void StringTranslate::Table::finish()
{
    const char *base = text.data();
    // Entries are added in file order, so among equal keys the later one has
    // the higher offset: sorting by key and then offset puts it last.
    std::sort(keys.begin(), keys.end(), [base](std::uint32_t a, std::uint32_t b)
    {
        const int order = std::strcmp(base + a, base + b);
        return order != 0 ? order < 0 : a < b;
    });
    std::size_t kept = 0;
    for (std::size_t i = 0; i < keys.size(); ++i)
    {
        if (i + 1 < keys.size() && std::strcmp(base + keys[i], base + keys[i + 1]) == 0)
            continue;
        keys[kept++] = keys[i];
    }
    keys.resize(kept);
    keys.shrink_to_fit();
    text.shrink_to_fit();
}

const char *StringTranslate::Table::find(const std::string &key) const
{
    const char *base = text.data();
    std::size_t low = 0, high = keys.size();
    while (low < high)
    {
        const std::size_t middle = (low + high) / 2;
        const int order = std::strcmp(base + keys[middle], key.c_str());
        if (order == 0)
            return base + keys[middle] + key.size() + 1;
        if (order < 0)
            low = middle + 1;
        else
            high = middle;
    }
    return nullptr;
}
#endif

StringTranslate *StringTranslate::instance = nullptr;

StringTranslate::StringTranslate()
    : currentLanguage()
    , unicode(false)
{
    loadLanguageList();
    setLanguage("en_US");
}

StringTranslate *StringTranslate::getInstance()
{
    if (instance == nullptr)
        instance = new StringTranslate();
    return instance;
}

const std::map<std::string, std::string> &StringTranslate::getLanguageList() const
{
    return languageList;
}

void StringTranslate::filterToLatinLanguagesOnPs2()
{
#if defined(PS2_PLATFORM) || defined(DSI_PLATFORM)
    if (latinFiltered)
        return;
    latinFiltered = true;

    for (auto it = languageList.begin(); it != languageList.end(); )
    {
        // en_US is always ASCII by construction (it's the mandatory fallback
        // loaded first in setLanguage()); skip the redundant file read.
        if (it->first == "en_US" || languageFileIsLatin1Only("/lang/" + it->first + ".lang"))
            ++it;
        else
            it = languageList.erase(it);
    }

    if (languageList.find("en_US") == languageList.end())
        languageList["en_US"] = "English (US)";
#endif
}

bool StringTranslate::isLatin1SafeLanguageOnPs2(const std::string &language)
{
#if defined(PS2_PLATFORM) || defined(DSI_PLATFORM)
    if (language == "en_US")
        return true;
    return languageFileIsLatin1Only("/lang/" + language + ".lang");
#else
    (void)language;
    return true;
#endif
}

void StringTranslate::loadLanguageList()
{
    languageList.clear();
    std::unique_ptr<std::istream> owned = openLanguageResource("/lang/languages.txt");
    std::istream *input = owned.get();
    if (input != nullptr)
    {
        std::string line;
        while (std::getline(*input, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            std::size_t equals = line.find('=');
            if (equals == std::string::npos)
                continue;
            std::string key = trim(line.substr(0, equals));
            std::string value = trim(line.substr(equals + 1));
            if (!key.empty() && !value.empty())
                languageList[key] = value;
        }
    }
    if (languageList.empty())
        languageList["en_US"] = "English (US)";
}

void StringTranslate::setLanguage(const std::string &language)
{
    if (language == currentLanguage && !translateTable.empty())
        return;

#if PLATFORM_DSI
    // Moved, not copied.
    Table previous = std::move(translateTable);
#else
    std::map<std::string, std::string> previous = translateTable;
#endif
    std::string previousLanguage = currentLanguage;
    translateTable.clear();

    bool englishLoaded = loadLanguageFile("/lang/en_US.lang");

    // ???? why if it doesn't exists
    //loadLanguageFile("/lang/stats_US.lang");

    if (!englishLoaded && !previous.empty())
        translateTable = previous;

    if (language != "en_US")
    {
        if (!loadLanguageFile("/lang/" + language + ".lang"))
        {
            if (!previous.empty())
            {
                translateTable = previous;
                currentLanguage = previousLanguage;
                updateUnicodeFlag();
                return;
            }
        }
    }

    currentLanguage = language;
#if PLATFORM_DSI
    translateTable.finish();
#endif
    updateUnicodeFlag();
}

const std::string &StringTranslate::getCurrentLanguage() const
{
    return currentLanguage;
}

bool StringTranslate::isUnicode() const
{
    return unicode;
}

bool StringTranslate::isBidirectional(const std::string &language)
{
    return language == "ar_SA" || language == "he_IL";
}

std::string StringTranslate::translateKey(const std::string &s)
{
#if PLATFORM_DSI
    const char *found = translateTable.find(s);
    return found != nullptr ? std::string(found) : s;
#else
    auto it = translateTable.find(s);
    return it != translateTable.end() ? it->second : s;
#endif
}

std::string StringTranslate::translateKeyFormat(const std::string &s, const std::vector<std::string> &args)
{
    std::string result = translateKey(s);
    std::size_t sequentialArg = 0;
    std::size_t searchFrom = 0;
    while (sequentialArg < args.size())
    {
        std::size_t pos = result.find("%s", searchFrom);
        if (pos == std::string::npos)
            break;
        result.replace(pos, 2, args[sequentialArg]);
        searchFrom = pos + args[sequentialArg].length();
        ++sequentialArg;
    }

    for (std::size_t i = 0; i < args.size(); ++i)
    {
        std::string token = "%" + std::to_string(i + 1) + "$s";
        std::size_t pos = 0;
        while ((pos = result.find(token, pos)) != std::string::npos)
        {
            result.replace(pos, token.length(), args[i]);
            pos += args[i].length();
        }
    }
    return result;
}

std::string StringTranslate::translateKeyFormat(const std::string &s, const std::string &arg)
{
    return translateKeyFormat(s, std::vector<std::string>{arg});
}

std::string StringTranslate::translateKeyFormat(const std::string &s, const char *arg)
{
    return translateKeyFormat(s, std::vector<std::string>{arg != nullptr ? arg : ""});
}

std::string StringTranslate::translateNamedKey(const std::string &s)
{
#if PLATFORM_DSI
    const char *found = translateTable.find(s + ".name");
    return found != nullptr ? std::string(found) : std::string();
#else
    auto it = translateTable.find(s + ".name");
    return it != translateTable.end() ? it->second : "";
#endif
}

bool StringTranslate::loadLanguageFile(const std::string &path)
{
    std::unique_ptr<std::istream> owned = openLanguageResource(path);
    std::istream *input = owned.get();
    if (input == nullptr || !(*input))
    {
#ifdef PS2_PLATFORM
        MC_LOG_DEBUG("ps2", "language missing: %s\n", path.c_str());
#endif
        return false;
    }

    std::string line;
    while (std::getline(*input, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        line = trim(line);
        if (line.empty() || line[0] == '#')
            continue;
        std::size_t equals = line.find('=');
        if (equals == std::string::npos)
            continue;
#if PLATFORM_DSI
        translateTable.add(trim(line.substr(0, equals)), trim(line.substr(equals + 1)));
#else
        translateTable[trim(line.substr(0, equals))] = trim(line.substr(equals + 1));
#endif
    }
    return true;
}

std::string StringTranslate::trim(const std::string &s)
{
    std::size_t first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
        return "";
    std::size_t last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

void StringTranslate::updateUnicodeFlag()
{
    unicode = false;
#if PLATFORM_DSI
    // Every key is plain ASCII, so it is enough to look at the text whole.
    unicode = hasCodepointAtLeast256(std::string(translateTable.text.begin(), translateTable.text.end()));
#else
    for (const auto &entry : translateTable)
    {
        if (hasCodepointAtLeast256(entry.second))
        {
            unicode = true;
            break;
        }
    }
#endif
}
