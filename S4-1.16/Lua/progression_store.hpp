#pragma once
#include <filesystem>
#include <string>
#include <string_view>
namespace lua::progression {
std::string read_save(const std::filesystem::path& path);
bool write_save(const std::filesystem::path& path,std::string_view text,std::string_view expected);
}
