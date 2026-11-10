#include "skyrim/AddressLibrary.h"
#include "skyrim/Runtime.h"
#include "skyrim/SKSEMinimal.h"

#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    void Require(bool valid, const char* message)
    {
        if (!valid) throw std::runtime_error(message);
    }
    template <class T> void Append(std::vector<unsigned char>& bytes, T value)
    {
        for (std::size_t i = 0; i < sizeof(value); ++i)
            bytes.push_back(static_cast<unsigned char>(value >> (i * 8U)));
    }
    auto Header(std::uint32_t format, std::array<std::uint32_t, 4> version, std::uint32_t count)
    {
        std::vector<unsigned char> bytes;
        Append(bytes, format);
        for (auto v : version) Append(bytes, v);
        constexpr char name[] = "SkyrimSE.exe";
        if (format != 5) Append(bytes, std::uint32_t(sizeof(name)));
        bytes.insert(bytes.end(), name, name + sizeof(name));
        if (format == 5) bytes.resize(84, 0);
        Append(bytes, std::uint32_t(8));
        if (format == 5) Append(bytes, std::uint32_t(0));
        Append(bytes, count);
        return bytes;
    }
    void Save(const std::filesystem::path& path, const std::vector<unsigned char>& bytes)
    {
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        Require(bool(file), "Could not write fixture");
    }
}

int main(int argc, char** argv)
{
    try {
        Require(Skyrim::Supports(Skyrim::Version(5, 97)), "Missing SE runtime");
        Require(Skyrim::Supports(Skyrim::Version(6, 353)), "Missing early AE runtime");
        Require(Skyrim::Supports(Skyrim::Version(6, 1179)), "Missing GOG runtime");
        Require(Skyrim::Supports(Skyrim::Version(7, 104)), "Missing current AE runtime");
        Require(!Skyrim::Supports(Skyrim::Version(7, 105)), "Unlisted runtime reported as tested");
        Require(Skyrim::IsModernLine(Skyrim::Version(7, 105)) && Skyrim::IsModernLine(Skyrim::Version(8, 1)),
                "Future AE-line runtime not attempted");
        Require(Skyrim::IsModernLine(Skyrim::Version(6, 700)), "Unlisted 1.6 runtime not attempted");
        Require(!Skyrim::IsModernLine(Skyrim::Version(6, 628)) && !Skyrim::IsModernLine(Skyrim::Version(5, 98)),
                "Pre-629 AE or unlisted SE runtime attempted");
        Require(!Skyrim::Supports(Skyrim::Version(4, 15)), "VR runtime accepted");
        Require(Skyrim::IDs(Skyrim::Version(6, 629)).musicBootCall == 0x22, "629 music call layout");
        Require(Skyrim::IDs(Skyrim::Version(6, 1170)).musicBootCall == 0x2A, "Modern AE music call layout");
        const auto path = std::filesystem::temp_directory_path() / "mmvp-address-smoke.bin";
        struct Remove { std::filesystem::path path; ~Remove() { std::error_code ec; std::filesystem::remove(path, ec); } } remove{path};
        const std::array<std::uint32_t, 4> version{1, 6, 1170, 0};
        const std::array<std::uint64_t, 2> requested{10, 11};
        for (auto format : {1U, 2U, 5U}) {
            auto bytes = Header(format, version, format == 5 ? 12 : 2);
            if (format == 5) {
                for (std::uint32_t i = 0; i < 10; ++i) Append(bytes, std::uint32_t(0));
                Append(bytes, std::uint32_t(0x1000));
                Append(bytes, std::uint32_t(0x1010));
            } else {
                bytes.push_back(0); // absolute 64-bit ID and offset
                Append(bytes, std::uint64_t(10));
                Append(bytes, std::uint64_t(0x1000));
                bytes.push_back(0xA1); // next ID; offset delta +2 in pointer units
                bytes.push_back(2);
            }
            Save(path, bytes);
            Skyrim::AddressLibrary db;
            db.Load(path, version, requested);
            Require(db.Offset(10) == 0x1000 && db.Offset(11) == 0x1010, "Wrong decoded addresses");
            bool rejected{};
            try { db.Load(path, {1, 5, 97, 0}, requested); }
            catch (const std::exception&) { rejected = true; }
            Require(rejected, "Runtime mismatch accepted");
            const std::array<std::uint64_t, 1> missing{9};
            rejected = false;
            try { db.Load(path, version, missing); }
            catch (const std::exception&) { rejected = true; }
            Require(rejected, "Missing ID accepted");
            bytes.pop_back();
            Save(path, bytes);
            rejected = false;
            try { db.Load(path, version, requested); }
            catch (const std::exception&) { rejected = true; }
            Require(rejected, "Truncated file accepted");
        }
        std::cout << "Runtime allowlist, V1/V2/V5 decoding and fail-closed checks passed\n";
        // Optional real Address Library fixtures, with exact runtime components.
        // Usage: smoke path 1 5 97 0 [path 1 6 1170 0 ...]
        Require((argc - 1) % 5 == 0, "Expected groups of: path major minor patch build");
        for (int i = 1; i < argc; i += 5) {
            std::array<std::uint32_t, 4> runtime{};
            for (int j = 0; j < 4; ++j) runtime[j] = static_cast<std::uint32_t>(std::stoul(argv[i + 1 + j]));
            const auto ids = Skyrim::IDs(Skyrim::Version(runtime[1], runtime[2]));
            const std::array required{ids.mainMenu, ids.loadingMenu, ids.console,
                ids.renderer, ids.rendererEnd, ids.musicBoot, ids.musicReturn};
            Skyrim::AddressLibrary db;
            db.Load(argv[i], runtime, required);
            std::cout << argv[i];
            for (auto id : required) std::cout << " " << id << "=0x" << std::hex << db.Offset(id) << std::dec;
            std::cout << '\n';
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
