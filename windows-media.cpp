#include "pxe.h"

#include <array>
#include <cstring>
#include <string_view>
#include <vector>

namespace
{
    // Windows CDIMAGE media use a single physical UDF partition with 2048-byte blocks.
    constexpr unsigned blockSize = 2048;
    using Block                  = std::array<unsigned char, blockSize>;

    template <typename T>
    T Field(const unsigned char* descriptor, size_t offset)
    {
        T value;
        std::memcpy(&value, descriptor + offset, sizeof(value));
        return value;
    }

    struct Udf
    {
        HANDLE             iso;
        unsigned long long size;
        unsigned           partition{};

        bool Read(unsigned long long offset, void* data, DWORD length) const
        {
            LARGE_INTEGER position{};
            position.QuadPart = offset;
            DWORD count       = 0;
            return offset <= size && length <= size - offset
                   && SetFilePointerEx(iso, position, nullptr, FILE_BEGIN)
                   && ReadFile(iso, data, length, &count, nullptr) && count == length;
        }

        bool Descriptor(unsigned long long block, unsigned tag, Block& data) const
        {
            return Read(1ULL * block * blockSize, data.data(), blockSize)
                   && Field<WORD>(data.data(), 0) == tag;
        }

        unsigned Root()
        {
            Block data;
            if (!Descriptor(256, 2, data))
                return 0;
            const auto start  = Field<DWORD>(data.data(), 20);
            const auto blocks = Field<DWORD>(data.data(), 16) / blockSize;
            if (blocks > 256 || start > MAXDWORD - blocks)
                return 0;
            unsigned fileSet = 0;
            for (unsigned index = 0; index < blocks; ++index)
            {
                if (!Read(1ULL * (start + index) * blockSize, data.data(), blockSize))
                    return 0;
                const auto tag = Field<WORD>(data.data(), 0);
                if (tag == 8)
                    break;
                if (tag == 5)
                    partition = Field<DWORD>(data.data(), 188);
                if (tag == 6)
                {
                    if (Field<DWORD>(data.data(), 212) != blockSize
                        || Field<DWORD>(data.data(), 268) != 1 || data[440] != 1)
                        return 0;
                    fileSet = Field<DWORD>(data.data(), 252);
                }
            }
            if (!partition || !Descriptor(1ULL * partition + fileSet, 256, data))
                return 0;
            return Field<DWORD>(data.data(), 404);
        }

        ImageFile Entry(unsigned block, bool directory) const
        {
            Block data;
            if (!block || !Descriptor(1ULL * partition + block, 261, data)
                || data[27] != (directory ? 4 : 5))
                return {};
            const auto     type       = Field<WORD>(data.data(), 34) & 7;
            const auto     attributes = Field<DWORD>(data.data(), 168);
            const auto     length     = Field<DWORD>(data.data(), 172);
            const unsigned stride     = type == 0 ? 8 : 16;
            if (type > 1 || attributes > blockSize - 176 || length > blockSize - 176 - attributes
                || !length || length % stride)
                return {};

            // Large WIMs span multiple allocation descriptors. Only serve contiguous data.
            const auto*        extents = data.data() + 176 + attributes;
            ImageFile          file{ (1ULL * partition + Field<DWORD>(extents, 4)) * blockSize,
                            Field<ULONGLONG>(data.data(), 56) };
            unsigned long long total = 0;
            for (unsigned pos = 0; pos < length; pos += stride)
            {
                const auto bytes  = Field<DWORD>(extents + pos, 0);
                const auto offset = (1ULL * partition + Field<DWORD>(extents + pos, 4)) * blockSize;
                if (bytes >> 30 || offset != file.offset + total)
                    return {};
                total += bytes;
            }
            if (file.offset > size || file.size > size - file.offset || file.size > total)
                return {};
            return file;
        }

        unsigned Find(unsigned directory, std::string_view name) const
        {
            const auto file = Entry(directory, true);
            if (!file.size || file.size > 4 * 1024 * 1024)
                return 0;
            std::vector<unsigned char> data(static_cast<size_t>(file.size));
            if (!Read(file.offset, data.data(), static_cast<DWORD>(data.size())))
                return 0;
            for (size_t pos = 0; pos + 38 <= data.size();)
            {
                const auto*    entry  = data.data() + pos;
                const unsigned length = entry[19];
                const unsigned start  = 38 + Field<WORD>(entry, 36);
                if (Field<WORD>(entry, 0) != 257 || pos + start + length > data.size())
                    return 0;
                if (length && !(entry[18] & 12))
                {
                    const auto*    id    = entry + start;
                    const unsigned width = id[0] == 8 ? 1 : id[0] == 16 ? 2 : 0;
                    if (width && length == 1 + width * name.size())
                    {
                        bool match = true;
                        for (size_t i = 0; i < name.size(); ++i)
                        {
                            const auto c = id[(i + 1) * width];
                            if ((width == 2 && id[2 * i + 1])
                                || (c != name[i] && c != name[i] - 'a' + 'A'))
                                match = false;
                        }
                        if (match)
                            return Field<DWORD>(entry, 24);
                    }
                }
                pos += (start + length + 3) & ~3U;
            }
            return 0;
        }
    };
}  // namespace

bool ReadWindowsMedia(HANDLE iso, unsigned long long size, WindowsMedia& media)
{
    Udf        udf{ iso, size };
    const auto sources = udf.Find(udf.Root(), "sources");
    if (!sources)
        return false;
    media.boot    = udf.Entry(udf.Find(sources, "boot.wim"), false);
    media.install = udf.Entry(udf.Find(sources, "install.wim"), false);
    media.esd     = !media.install.size;
    if (media.esd)
        media.install = udf.Entry(udf.Find(sources, "install.esd"), false);
    for (const auto& file : { media.boot, media.install })
    {
        char magic[8];
        if (file.size < sizeof(magic) || !udf.Read(file.offset, magic, sizeof(magic))
            || std::memcmp(magic, "MSWIM\0\0\0", sizeof(magic)))
            return false;
    }
    return true;
}
