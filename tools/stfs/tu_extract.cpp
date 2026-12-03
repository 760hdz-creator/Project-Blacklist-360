// tu_extract <package> <out dir>: writes every file of a Blacklist STFS package: the title update (content type
// 0xB0000) or a marketplace content package (type 2, e.g. the disc 2 HD Texture Pack). For a content package
// <out dir>.header gets the XCONTENT_DATA the runtime's content enumerator lists (device 1, type, display name,
// file name = the out dir's name), so extract it to assets/content_packages/00000002/<package file name>.
#include "stfs.h"
#include <cstring>
#include <fstream>

constexpr uint32_t kTitleId = 0x555308B6;    // Splinter Cell: Blacklist
constexpr uint32_t kTitleUpdate = 0xB0000, kMarketplaceContent = 2;

// XCONTENT_DATA: DeviceID @0, ContentType @4 (BE), wchar DisplayName[128] @8 (BE), char FileName[42] @0x108.
static bool WriteContentHeader(const StfsPackage& p, const std::filesystem::path& out)
{
    const std::string name = out.filename().string();
    if (name.empty() || name.size() > 42) // package names are 42 hex digits: the whole field, no terminator
        return false;
    uint8_t record[0x134] = {};
    const uint8_t be[8] = { 0, 0, 0, 1, uint8_t(p.ContentType() >> 24), uint8_t(p.ContentType() >> 16),
        uint8_t(p.ContentType() >> 8), uint8_t(p.ContentType()) };
    memcpy(record, be, 8);
    memcpy(record + 8, p.DisplayName().data(), 0x100);
    memcpy(record + 0x108, name.data(), name.size());
    std::ofstream f(out.parent_path() / (name + ".header"), std::ios::binary);
    return bool(f.write((const char*)record, sizeof(record)));
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 3)
    {
        printf("usage: tu_extract <tu file> <out dir>\n");
        return 1;
    }
    StfsPackage p;
    std::string err;
    if (!p.Open(argv[1], &err))
    {
        printf("ERROR: %s\n", err.c_str());
        return 1;
    }
    printf("title=0x%08X media=0x%08X content_type=0x%X\n", p.TitleId(), p.MediaId(), p.ContentType());
    if (p.TitleId() != kTitleId || (p.ContentType() != kTitleUpdate && p.ContentType() != kMarketplaceContent))
    {
        printf("ERROR: title 0x%08X content type 0x%X, expected 555308B6 title update (0xB0000) or content (2)\n", p.TitleId(), p.ContentType());
        return 1;
    }

    std::filesystem::path out = std::filesystem::weakly_canonical(argv[2]);
    if (p.ContentType() == kMarketplaceContent)
    {
        std::filesystem::create_directories(out);
        if (!WriteContentHeader(p, out))
        {
            printf("ERROR: cannot write the content header for %s\n", out.string().c_str());
            return 1;
        }
    }
    std::vector<uint8_t> data;
    for (auto& e : p.Entries())
    {
        // Names are checked by StfsPackage::Open; keep every target under `out` regardless.
        auto target = std::filesystem::weakly_canonical(out / std::filesystem::path(e.path));
        auto rel = target.lexically_relative(out);
        if (rel.empty() || *rel.begin() == "..")
        {
            printf("ERROR: entry escapes the output folder: %s\n", e.path.c_str());
            return 1;
        }
        if (e.isDir)
        {
            std::filesystem::create_directories(target);
            continue;
        }
        if (!p.Read(e, data, &err))
        {
            printf("ERROR: %s\n", err.c_str());
            return 1;
        }
        std::filesystem::create_directories(target.parent_path());
        std::ofstream f(target, std::ios::binary);
        if (!f.write((const char*)data.data(), data.size()))
        {
            printf("ERROR: cannot write %s\n", e.path.c_str());
            return 1;
        }
        printf("%10u  %s\n", e.size, e.path.c_str());
    }
    return 0;
}
