#pragma once
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
namespace lua::dump {
inline constexpr std::size_t max_file_size=1024*1024,max_total_size=24*1024*1024,max_files=256;
struct File {std::string name,data;};
struct Collection {
    std::vector<File> files;
    std::size_t bytes=0,rejected=0;
    bool add(std::string name,std::string data);
};
struct WriteResult {std::size_t written=0;std::vector<std::string> errors;};
bool valid_name(std::string_view name);
bool valid_mode(std::string_view mode);
WriteResult write_collection(const std::filesystem::path& directory,const Collection& collection);
}
