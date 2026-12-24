#include "catalog/game_items.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <unordered_map>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "catalog/zstd_decoder.h"

namespace LootCatalog
{
    namespace
    {
        constexpr char kIndexFile[] = "enshrouded.kfc";
        constexpr char kResourceFile[] = "enshrouded.kfc_resources";
        constexpr std::uint32_t kItemInfo = 0xB5CE8765;      // FNV-1a32 of the type name keen::ItemInfo
        constexpr std::uint32_t kTextCollection = 0x3F13FF35; // keen::LocaTagCollectionResource
        constexpr std::uint32_t kEnglish = 1, kGerman = 3;   // keen::LanguageId

        constexpr std::uint64_t kMaxIndexBytes = 64u << 20;
        constexpr std::uint32_t kMaxChunkBytes = 16u << 20;
        constexpr std::size_t kMaxChunks = 8;                // today three of 8 MB are needed
        constexpr std::uint32_t kMaxResourceBytes = 1u << 20;
        constexpr std::size_t kMaxItems = 65536;             // today 4386
        constexpr std::uint32_t kMaxTextBytes = 32u << 20;
        constexpr std::size_t kMaxNameBytes = 240;

        struct View
        {
            const std::uint8_t* data = nullptr;
            std::size_t size = 0;

            bool Has(std::uint64_t offset, std::uint64_t count) const { return offset <= size && count <= size - offset; }
            template <typename T>
            bool Get(std::uint64_t offset, T& value) const
            {
                if (!Has(offset, sizeof(T)))
                    return false;
                std::memcpy(&value, data + offset, sizeof(T));
                return true;
            }
            // {int32 distance from here, uint32 count}: a table of `count` entries of `stride` bytes.
            bool Table(std::uint64_t at, std::uint32_t stride, std::uint64_t& offset, std::uint32_t& count) const
            {
                std::int32_t distance = 0;
                if (!Get(at, distance) || !Get(at + 4, count))
                    return false;
                const std::int64_t start = static_cast<std::int64_t>(at) + distance;
                offset = static_cast<std::uint64_t>(start);
                return start >= 0 && Has(offset, static_cast<std::uint64_t>(count) * stride);
            }
            bool Text(std::uint64_t at, std::string& text) const
            {
                std::uint64_t offset = 0;
                std::uint32_t length = 0;
                if (!Table(at, 1, offset, length))
                    return false;
                text.assign(reinterpret_cast<const char*>(data + offset), length);
                return true;
            }
        };

        struct Hash16
        {
            std::uint8_t bytes[16];
        };

        std::uint32_t Fnv32(const Hash16& value)
        {
            std::uint32_t hash = 0x811C9DC5;
            for (const std::uint8_t byte : value.bytes)
                hash = (hash ^ byte) * 0x01000193;
            return hash;
        }

        // One line without the game's <markup>. Empty when it is no valid UTF-8 or too long.
        std::string CleanName(const std::string& raw)
        {
            std::string text;
            for (std::size_t i = 0; i < raw.size(); ++i)
            {
                const std::size_t end = raw[i] == '<' ? raw.find('>', i) : std::string::npos;
                if (end != std::string::npos)
                    i = end;
                else
                    text.push_back(static_cast<unsigned char>(raw[i]) < 0x20 ? ' ' : raw[i]);
            }
            text.erase(0, text.find_first_not_of(' '));
            text.erase(text.find_last_not_of(' ') + 1);
            if (text.empty() || text.size() > kMaxNameBytes ||
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0) == 0)
                return std::string();
            return text;
        }

        class Reader
        {
        public:
            Reader(FileSource& source, std::vector<SourceFile>& files, std::string& error) : m_source(source), m_files(files), m_error(error) {}

            bool Items(std::vector<GameItem>& items)
            {
                if (!OpenIndex())
                    return false;
                std::vector<std::uint8_t> blob;
                std::vector<Resource> infos;
                std::unordered_map<std::uint32_t, std::string> english, german;
                for (std::uint32_t i = 0; i < m_resourceCount; ++i)
                {
                    std::uint32_t type = 0;
                    Resource resource{};
                    if (!m_view.Get(m_resourceKeys + 32ull * i + 16, type) || !m_view.Get(m_resourcePlaces + 8ull * i, resource))
                        return Fail("resource table");
                    if (type == kItemInfo && infos.size() < kMaxItems)
                        infos.push_back(resource);
                    else if (type == kTextCollection && (!ReadResource(resource, blob) || !Texts(View{ blob.data(), blob.size() }, english, german)))
                        return Fail("texts");
                }
                for (const Resource& resource : infos)
                {
                    if (!ReadResource(resource, blob))
                        return Fail("item data");
                    const View view{ blob.data(), blob.size() };
                    GameItem item;
                    Hash16 object{}, name{};
                    // The id is a hash of the object id. An item where that is not so has another layout.
                    if (!view.Get(0, item.id) || !view.Get(4, object) || !view.Get(0x14, item.stack) || !view.Get(0x48, name) ||
                        !view.Text(0x820, item.key) || item.id == 0 || item.id != Fnv32(object))
                        continue;
                    item.key = CleanName(item.key);
                    const std::uint32_t tag = Fnv32(name);
                    const auto de = german.find(tag), en = english.find(tag);
                    item.de = de != german.end() ? CleanName(de->second) : std::string();
                    item.en = en != english.end() ? CleanName(en->second) : std::string();
                    items.push_back(std::move(item));
                }
                std::sort(items.begin(), items.end(), [](const GameItem& a, const GameItem& b) { return a.id < b.id; });
                items.erase(std::unique(items.begin(), items.end(), [](const GameItem& a, const GameItem& b) { return a.id == b.id; }), items.end());
                return !items.empty() || Fail("no item in the known layout");
            }

        private:
            struct Resource { std::uint32_t offset, size; };      // in the unpacked data of all chunks
            struct Chunk { std::uint32_t fileOffset, reserved, packedSize, offset, size; };

            bool Fail(const char* what)
            {
                if (m_error.empty())
                    m_error = what;
                return false;
            }

            bool Open(const std::string& name, std::uint64_t& size)
            {
                SourceFile file;
                if (!m_source.Stat(name, file))
                    return Fail(("cannot open " + name).c_str());
                size = file.size;
                if (std::find(m_files.begin(), m_files.end(), file) == m_files.end())
                    m_files.push_back(file);
                return true;
            }

            bool OpenIndex()
            {
                std::uint64_t size = 0, resourceBytes = 0;
                if (!Open(kIndexFile, size) || !Open(kResourceFile, resourceBytes))
                    return false;
                if (size > kMaxIndexBytes)
                    return Fail("enshrouded.kfc is too large");
                m_index.resize(static_cast<std::size_t>(size));
                if (!m_source.Read(kIndexFile, 0, m_index.data(), m_index.size()))
                    return Fail("cannot read enshrouded.kfc");
                m_view = View{ m_index.data(), m_index.size() };
                std::uint32_t magic = 0, places = 0, hashPlaces = 0;
                if (!m_view.Get(0, magic) || magic != 0x3443464B ||   // "KFC4"
                    !m_view.Table(0x48, 16, m_hashes, m_hashCount) || !m_view.Table(0x50, 16, m_hashPlaces, hashPlaces) || hashPlaces != m_hashCount ||
                    !m_view.Table(0x60, 32, m_resourceKeys, m_resourceCount) || !m_view.Table(0x68, 8, m_resourcePlaces, places) || places != m_resourceCount ||
                    !m_view.Table(0x88, sizeof(Chunk), m_chunks, m_chunkCount))
                    return Fail("enshrouded.kfc has an unknown layout");
                return true;
            }

            // The unpacked chunk that holds `offset`.
            const std::vector<std::uint8_t>* ChunkAt(std::uint32_t offset, Chunk& chunk)
            {
                for (std::uint32_t i = 0; i < m_chunkCount; ++i)
                {
                    if (!m_view.Get(m_chunks + sizeof(Chunk) * i, chunk) || offset < chunk.offset || offset - chunk.offset >= chunk.size)
                        continue;
                    std::vector<std::uint8_t>& data = m_unpacked[i];
                    if (!data.empty())
                        return &data;
                    if (chunk.size > kMaxChunkBytes || chunk.packedSize > kMaxChunkBytes || m_unpacked.size() > kMaxChunks)
                        return nullptr;
                    std::vector<std::uint8_t> packed(chunk.packedSize);
                    data.resize(chunk.size);
                    if (m_source.Read(kResourceFile, chunk.fileOffset, packed.data(), packed.size()) &&
                        DecodeZstd(packed.data(), packed.size(), data.data(), data.size()))
                        return &data;
                    data.clear();
                    return nullptr;
                }
                return nullptr;
            }

            bool ReadResource(const Resource& resource, std::vector<std::uint8_t>& blob)
            {
                blob.clear();
                if (resource.size > kMaxResourceBytes)
                    return false;
                while (blob.size() < resource.size)
                {
                    const std::uint64_t at = std::uint64_t{ resource.offset } + blob.size();
                    Chunk chunk{};
                    const std::vector<std::uint8_t>* const data = at <= UINT32_MAX ? ChunkAt(static_cast<std::uint32_t>(at), chunk) : nullptr;
                    if (data == nullptr)
                        return false;
                    const std::size_t from = static_cast<std::size_t>(at) - chunk.offset;
                    const std::size_t count = (std::min)(data->size() - from, resource.size - blob.size());
                    blob.insert(blob.end(), data->begin() + from, data->begin() + from + count);
                }
                return true;
            }

            // The tag collection names one block of texts per language.
            bool Texts(const View& collection, std::unordered_map<std::uint32_t, std::string>& english, std::unordered_map<std::uint32_t, std::string>& german)
            {
                std::uint64_t table = 0;
                std::uint32_t count = 0;
                if (!collection.Table(0x20, 0x28, table, count))
                    return false;
                for (std::uint32_t i = 0; i < count; ++i)
                {
                    std::uint32_t language = 0;
                    Hash16 content{};
                    if (!collection.Get(table + 0x28ull * i, language) || !collection.Get(table + 0x28ull * i + 8, content))
                        return false;
                    if ((language == kEnglish || language == kGerman) && !Language(content, language == kEnglish ? english : german))
                        return false;
                }
                return true;
            }

            bool Language(const Hash16& content, std::unordered_map<std::uint32_t, std::string>& texts)
            {
                std::uint32_t entry = 0, size = 0, offset = 0;
                std::uint16_t file = 0;
                while (entry < m_hashCount && std::memcmp(m_view.data + m_hashes + 16ull * entry, &content, 16) != 0)
                    ++entry;
                if (entry == m_hashCount || !m_view.Get(m_hashPlaces + 16ull * entry, offset) || !m_view.Get(m_hashPlaces + 16ull * entry + 6, file))
                    return false;
                std::memcpy(&size, content.bytes, sizeof(size));      // the hash starts with the size
                char name[32];
                std::snprintf(name, sizeof(name), "enshrouded_%03u.dat", file);
                std::uint64_t fileSize = 0;
                if (size > kMaxTextBytes || !Open(name, fileSize) || offset > fileSize || size > fileSize - offset)
                    return false;
                std::vector<std::uint8_t> data(size);
                if (!m_source.Read(name, offset, data.data(), data.size()))
                    return false;
                const View view{ data.data(), data.size() };
                std::uint64_t table = 0;
                std::uint32_t count = 0;
                if (!view.Table(0, 0x18, table, count))
                    return false;
                for (std::uint32_t i = 0; i < count; ++i)
                {
                    std::uint32_t tag = 0;
                    std::uint64_t textAt = 0;
                    std::uint32_t length = 0;
                    const std::uint64_t at = table + 0x18ull * i;
                    if (!view.Get(at, tag) || !view.Table(at + 4, 1, textAt, length))
                        return false;
                    if (length <= 4 * kMaxNameBytes)                  // the long ones are dialogues and books
                        texts[tag].assign(reinterpret_cast<const char*>(data.data() + textAt), length);
                }
                return true;
            }

            FileSource& m_source;
            std::vector<SourceFile>& m_files;
            std::string& m_error;
            std::vector<std::uint8_t> m_index;
            View m_view;
            std::uint64_t m_hashes = 0, m_hashPlaces = 0, m_resourceKeys = 0, m_resourcePlaces = 0, m_chunks = 0;
            std::uint32_t m_hashCount = 0, m_resourceCount = 0, m_chunkCount = 0;
            std::map<std::uint32_t, std::vector<std::uint8_t>> m_unpacked;
        };
    }

    bool ReadBuild(FileSource& source, std::string& build)
    {
        SourceFile file;
        if (!source.Stat(kIndexFile, file))
            return false;
        std::vector<std::uint8_t> head(static_cast<std::size_t>((std::min)(file.size, std::uint64_t{ 1024 })));
        if (!source.Read(kIndexFile, 0, head.data(), head.size()) || !View{ head.data(), head.size() }.Text(0x10, build))
            return false;
        build = CleanName(build);
        return !build.empty();
    }

    bool ReadGameItems(FileSource& source, std::vector<GameItem>& items, std::vector<SourceFile>& files, std::string& error)
    {
        items.clear();
        files.clear();
        error.clear();
        return Reader(source, files, error).Items(items);
    }
}
