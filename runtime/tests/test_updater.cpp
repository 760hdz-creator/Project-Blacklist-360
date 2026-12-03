#include "check.h"
#include <updater.h>

TEST(updater_compare_versions)
{
    CHECK(updater::CompareVersions("0.2.0", "0.1.9") > 0);
    CHECK(updater::CompareVersions("v0.10.0", "0.9.1") > 0);
    CHECK(updater::CompareVersions("1.0", "1.0.0") == 0);
    CHECK(updater::CompareVersions("0.1.0", "v0.1.0") == 0);
    CHECK(updater::CompareVersions("0.1.0-rc1", "0.1.0") == 0);
    CHECK(updater::CompareVersions("0.1.0", "0.1.1") < 0);
}

TEST(updater_json_string)
{
    const std::string json = R"({"url":"x","author":{"login":"someone"},"tag_name": "v0.2.0","name":"First \"public\" build","draft":false,
        "assets":[{"name":"SCDA_Setup.exe"}]})";
    CHECK_EQ(updater::JsonString(json, "tag_name"), std::string("v0.2.0"));
    CHECK_EQ(updater::JsonString(json, "name"), std::string("First \"public\" build"));
    CHECK_EQ(updater::JsonString(json, "body"), std::string());
    CHECK_EQ(updater::JsonString(json, "draft"), std::string()); // not a string
}

TEST(updater_find_asset)
{
    // Shape of a Forgejo releases/latest answer (trimmed).
    const std::string json = R"({"id":7,"tag_name":"v0.2.0","name":"Second build","body":"Fixes.\r\nMore.","author":{"login":"x","full_name":"y"},
        "assets":[{"id":1,"name":"BlacklistRecomp-0.2.0-Windows-x64.zip","size":10,"browser_download_url":"https://git.8gramlabs.com/a/zip"},
                  {"id":2,"name":"BlacklistRecomp-Setup-0.2.0.exe","size":20,"browser_download_url":"https://git.8gramlabs.com/a/setup.exe"}]})";
    CHECK_EQ(updater::FindAsset(json, "BlacklistRecomp-Setup", ".exe"), std::string("https://git.8gramlabs.com/a/setup.exe"));
    CHECK_EQ(updater::FindAsset(json, "BlacklistRecomp-Linux", ".tar.gz"), std::string());
    CHECK_EQ(updater::FindAsset(R"({"tag_name":"v1"})", "BlacklistRecomp-Setup", ".exe"), std::string());
    CHECK_EQ(updater::JsonString(json, "body"), std::string("Fixes.\r\nMore."));
    CHECK(updater::CompareVersions("0.1.0+abc123", "0.1.0") == 0);
}
