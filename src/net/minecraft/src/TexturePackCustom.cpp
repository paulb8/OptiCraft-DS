#include "platform/Log.h"
#include "TexturePackCustom.h"
#include "java/String.h"
#include "java/BufferedImage.h"

#include <iostream>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <limits>
#include <vector>
#include "Minecraft.h"
#include "RenderEngine.h"
#include "platform/RenderAPI.h"

#ifdef MCBETA_HAVE_LIBZIP
namespace
{
// Texture packs are untrusted input. Bound allocations and require complete
// reads so corrupt/truncated ZIP entries never become partially decoded data.
bool readTexturePackEntry(zip_t *archive, const char *name,
    std::size_t maxBytes, std::string &contents)
{
    if (archive == nullptr || name == nullptr)
        return false;

    zip_stat_t stat;
    zip_stat_init(&stat);
    if (zip_stat(archive, name, 0, &stat) != 0 ||
        (stat.valid & ZIP_STAT_SIZE) == 0 ||
        stat.size > static_cast<zip_uint64_t>(maxBytes) ||
        stat.size > static_cast<zip_uint64_t>(std::numeric_limits<std::size_t>::max()))
        return false;

    zip_file_t *entry = zip_fopen(archive, name, 0);
    if (entry == nullptr)
        return false;

    std::string data;
    data.resize(static_cast<std::size_t>(stat.size));
    std::size_t offset = 0;
    bool complete = true;
    while (offset < data.size())
    {
        const zip_int64_t bytesRead = zip_fread(entry, &data[offset],
            static_cast<zip_uint64_t>(data.size() - offset));
        if (bytesRead <= 0)
        {
            complete = false;
            break;
        }
        offset += static_cast<std::size_t>(bytesRead);
    }
    if (zip_fclose(entry) != 0)
        complete = false;

    if (!complete || offset != data.size())
        return false;
    contents.swap(data);
    return true;
}
}
#endif

TexturePackCustom::TexturePackCustom(const std::string &file) :
    texturePackZipFile(nullptr),
    texturePackName(-1),
    texturePackThumbnail(nullptr),
    texturePackFile(file)
{
    texturePackFileName = file;
}

TexturePackCustom::~TexturePackCustom()
{
    // The pack may still be selected when Minecraft tears down. Do not leave
    // a libzip archive open past the owning TexturePackCustom instance.
    closeTexturePackFile();
}

std::string TexturePackCustom::truncateString(const std::string &s)
{
    const jstring value(s);
    return String::utf16Length(value) > 34 ? String::substringUtf16(value, 0, 34) : value;
}

void TexturePackCustom::getTexturePackFolder(Minecraft *minecraft)
{
    (void)minecraft;
#ifdef MCBETA_HAVE_LIBZIP
    int err = 0;
    zip_t *zipfile = zip_open(texturePackFile.c_str(), 0, &err);
    if (!zipfile)
    {
        MC_LOG_ERROR("resources", "Failed to open texture pack: %s\\n", texturePackFile.c_str());
        return;
    }

    std::string description;
    if (readTexturePackEntry(zipfile, "pack.txt", 1024u * 1024u, description))
    {
        std::istringstream iss(description);
        std::string line;
        if (std::getline(iss, line))
            firstDescriptionLine = truncateString(line);
        if (std::getline(iss, line))
            secondDescriptionLine = truncateString(line);
    }

    // Read pack.png through the same image decoder used by the rest of Minecraft.
    texturePackThumbnail.reset();
    std::string thumbnail;
    if (readTexturePackEntry(zipfile, "pack.png", 16u * 1024u * 1024u, thumbnail))
    {
        try
        {
            std::istringstream imageStream(thumbnail, std::ios::in | std::ios::binary);
            texturePackThumbnail.reset(new BufferedImage(BufferedImage::ImageIO_read(imageStream)));
        }
        catch (...)
        {
            texturePackThumbnail.reset();
        }
    }

    zip_close(zipfile);
#endif
}

void TexturePackCustom::getResourceAsStream(Minecraft *minecraft)
{
    if (minecraft != nullptr && minecraft->renderEngine != nullptr && texturePackName >= 0)
    {
        minecraft->renderEngine->deleteTexture(texturePackName);
        texturePackName = -1;
    }
    closeTexturePackFile();
}

void TexturePackCustom::bindThumbnailTexture(Minecraft *minecraft)
{
    if (minecraft == nullptr || minecraft->renderEngine == nullptr)
        return;

#ifdef MCBETA_HAVE_LIBZIP
    if (texturePackThumbnail != nullptr && texturePackName < 0)
        texturePackName = minecraft->renderEngine->allocateAndSetupTexture(texturePackThumbnail.get());
    if (texturePackThumbnail != nullptr && texturePackName >= 0)
    {
        minecraft->renderEngine->bindTexture(texturePackName);
        return;
    }
#endif

    renderBindTexture(minecraft->renderEngine->getTexture("/gui/unknown_pack.png"));
}

void TexturePackCustom::loadTexturePack()
{
#ifdef MCBETA_HAVE_LIBZIP
    closeTexturePackFile();
    int err = 0;
    texturePackZipFile = zip_open(texturePackFile.c_str(), 0, &err);
    if (texturePackZipFile == nullptr)
        MC_LOG_ERROR("resources", "Failed to load texture pack: %s\\n", texturePackFile.c_str());
#endif
}

void TexturePackCustom::closeTexturePackFile()
{
#ifdef MCBETA_HAVE_LIBZIP
    if (texturePackZipFile)
    {
        zip_close(texturePackZipFile);
        texturePackZipFile = nullptr;
    }
#endif
}

std::istream* TexturePackCustom::getResourceAsStream(const std::string &s)
{
#ifdef MCBETA_HAVE_LIBZIP
    if (texturePackZipFile != nullptr)
    {
        // Resource paths are normally absolute in the legacy API, but accept
        // relative paths too and avoid substr(1) on an empty string.
        const std::size_t first = s.find_first_not_of('/');
        const std::string entryName = first == std::string::npos ? std::string() : s.substr(first);
        std::string contents;
        if (!entryName.empty() &&
            readTexturePackEntry(texturePackZipFile, entryName.c_str(),
                64u * 1024u * 1024u, contents))
            return new std::istringstream(contents, std::ios::in | std::ios::binary);
    }
#endif
    return TexturePackBase::getResourceAsStream(s);
}

std::vector<std::string> TexturePackCustom::listResources(const std::string &prefix, const std::string &suffix)
{
#ifdef MCBETA_HAVE_LIBZIP
    std::vector<std::string> result;
    if (texturePackZipFile == nullptr)
        return result;
    std::string normalizedPrefix = prefix;
    while (!normalizedPrefix.empty() && normalizedPrefix.front() == '/')
        normalizedPrefix.erase(normalizedPrefix.begin());
    const zip_int64_t count = zip_get_num_entries(texturePackZipFile, 0);
    if (count < 0)
        return result;
    for (zip_uint64_t i = 0; i < static_cast<zip_uint64_t>(count); ++i)
    {
        const char *rawName = zip_get_name(texturePackZipFile, i, 0);
        if (rawName == nullptr)
            continue;
        const std::string name(rawName);
        // ZIP directory entries are not resources.
        if (!name.empty() && name.back() == '/')
            continue;
        if (name.rfind(normalizedPrefix, 0) != 0)
            continue;
        if (!suffix.empty() && (name.size() < suffix.size() ||
            name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0))
            continue;
        result.push_back('/' + name);
    }
    std::sort(result.begin(), result.end());
    return result;
#else
    return TexturePackBase::listResources(prefix, suffix);
#endif
}
