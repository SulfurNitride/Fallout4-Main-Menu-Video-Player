#include "AddressLibrary.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace
{
    struct Reader
    {
        std::ifstream input;
        explicit Reader(const std::filesystem::path& path)
            : input(path, std::ios::binary)
        {
            if (!input) throw std::runtime_error("Cannot open Address Library");
        }
        template <class T> T Read()
        {
            static_assert(std::is_unsigned_v<T>);
            T value{};
            for (std::size_t i = 0; i < sizeof(T); ++i) {
                const int byte = input.get();
                if (byte < 0) throw std::runtime_error("Truncated Address Library");
                value |= static_cast<T>(static_cast<T>(byte) << (i * 8U));
            }
            return value;
        }
        std::string Name(std::size_t size)
        {
            if (size == 0 || size > 260) {
                throw std::runtime_error("Invalid Address Library name length");
            }
            std::string name(size, '\0');
            if (!input.read(name.data(), static_cast<std::streamsize>(size))) {
                throw std::runtime_error("Truncated Address Library name");
            }
            name.resize(name.find('\0') == std::string::npos
                            ? name.size() : name.find('\0'));
            return name;
        }
    };

    std::uint64_t Add(std::uint64_t base, std::uint64_t delta)
    {
        if (delta > std::numeric_limits<std::uint64_t>::max() - base)
            throw std::runtime_error("Address Library delta overflow");
        return base + delta;
    }
    std::uint64_t Subtract(std::uint64_t base, std::uint64_t delta)
    {
        if (delta > base) throw std::runtime_error("Address Library delta underflow");
        return base - delta;
    }
    std::uint64_t Decode(Reader& reader, unsigned encoding, std::uint64_t previous)
    {
        switch (encoding) {
        case 0: return reader.Read<std::uint64_t>();
        case 1: return Add(previous, 1);
        case 2: return Add(previous, reader.Read<std::uint8_t>());
        case 3: return Subtract(previous, reader.Read<std::uint8_t>());
        case 4: return Add(previous, reader.Read<std::uint16_t>());
        case 5: return Subtract(previous, reader.Read<std::uint16_t>());
        case 6: return reader.Read<std::uint16_t>();
        case 7: return reader.Read<std::uint32_t>();
        default: throw std::runtime_error("Invalid Address Library encoding");
        }
    }
}

void Skyrim::AddressLibrary::Load(
    const std::filesystem::path& file,
    const std::array<std::uint32_t, 4>& runtime,
    const std::span<const std::uint64_t> requestedIDs)
{
    offsets_.clear();
    Reader reader(file);
    const auto format = reader.Read<std::uint32_t>();
    if (format != 1 && format != 2 && format != 5)
        throw std::runtime_error("Unsupported Address Library format");
    for (auto component : runtime) {
        if (component != reader.Read<std::uint32_t>())
            throw std::runtime_error("Address Library runtime mismatch");
    }
    auto name = reader.Name(format == 5 ? 64 : reader.Read<std::uint32_t>());
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (name != "skyrimse.exe")
        throw std::runtime_error("Address Library is not for SkyrimSE.exe");
    const auto pointerSize = reader.Read<std::uint32_t>();
    if (pointerSize != 8) throw std::runtime_error("Address Library is not x64");
    // V5: fixed 96-byte header, followed by a dense array indexed by ID.
    if (format == 5 && reader.Read<std::uint32_t>() != 0)
        throw std::runtime_error("Unsupported V5 address data format");
    const auto count = reader.Read<std::uint32_t>();
    if (count == 0 || count > 10000000)
        throw std::runtime_error("Invalid Address Library entry count");

    std::unordered_map<std::uint64_t, std::uint64_t> found;
    std::uint64_t id = 0, offset = 0;
    for (std::uint32_t index = 0; index < count; ++index) {
        if (format == 5) {
            id = index;
            offset = reader.Read<std::uint32_t>();
        } else {
            const auto type = reader.Read<std::uint8_t>();
            id = Decode(reader, type & 15U, id);
            const bool scaled = (type & 128U) != 0;
            offset = Decode(reader, (type >> 4U) & 7U,
                            scaled ? offset / pointerSize : offset);
            if (scaled) {
                if (offset > std::numeric_limits<std::uint64_t>::max() / pointerSize)
                    throw std::runtime_error("Address Library offset overflow");
                offset *= pointerSize;
            }
        }
        if (std::find(requestedIDs.begin(), requestedIDs.end(), id) != requestedIDs.end()) {
            if (offset == 0 || !found.emplace(id, offset).second)
                throw std::runtime_error("Missing or duplicate Address Library ID");
        }
    }
    for (auto requested : requestedIDs) {
        if (!found.contains(requested)) {
            throw std::runtime_error("Address Library lacks required ID " +
                                     std::to_string(requested));
        }
    }
    offsets_ = std::move(found);
}

std::uint64_t Skyrim::AddressLibrary::Offset(std::uint64_t id) const
{
    return offsets_.at(id);
}
