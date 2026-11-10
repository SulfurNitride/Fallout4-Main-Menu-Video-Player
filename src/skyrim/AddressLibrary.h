#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <unordered_map>

namespace Skyrim
{
    class AddressLibrary
    {
      public:
        // Throws on malformed, mismatched or incomplete databases. Only the
        // requested IDs are retained; no permissive nearest-ID lookup.
        void Load(const std::filesystem::path& file,
                  const std::array<std::uint32_t, 4>& runtime,
                  std::span<const std::uint64_t> requestedIDs);
        [[nodiscard]] std::uint64_t Offset(std::uint64_t id) const;

      private:
        std::unordered_map<std::uint64_t, std::uint64_t> offsets_;
    };
}
