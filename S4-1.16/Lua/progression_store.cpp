#include "progression_store.hpp"
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <mutex>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
namespace lua::progression {
namespace {
constexpr std::size_t max_size=1024*1024;
std::mutex save_mutex;
std::string read_unlocked(const std::filesystem::path& path){
    if(!std::filesystem::exists(path))return {};
    if(std::filesystem::file_size(path)>max_size)throw std::runtime_error("Progression save is too large");
    std::ifstream input(path,std::ios::binary);if(!input)throw std::runtime_error("Cannot read progression save");
    std::string text((std::istreambuf_iterator<char>(input)),{});if(input.bad())throw std::runtime_error("Progression read failed");return text;
}
}
std::string read_save(const std::filesystem::path& path){const std::lock_guard<std::mutex> lock(save_mutex);return read_unlocked(path);}
bool write_save(const std::filesystem::path& path,std::string_view text,std::string_view expected){
    if(text.size()>max_size||expected.size()>max_size||text.substr(0,8)!="S4PROG1\n")return false;
    for(unsigned char c:text)if(c!=9&&c!=10&&(c<32||c>126))return false;
    const std::lock_guard<std::mutex> lock(save_mutex);
    std::filesystem::create_directories(path.parent_path());
#ifdef _WIN32
    auto lock_path=path;lock_path+=L".lock";
    HANDLE handle=CreateFileW(lock_path.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(handle==INVALID_HANDLE_VALUE)return false;
    struct Close{HANDLE handle;~Close(){CloseHandle(handle);}} close{handle};
#endif
    if(read_unlocked(path)!=expected)return false;
    auto temporary=path;temporary+=".tmp";
    {std::ofstream output(temporary,std::ios::binary|std::ios::trunc);output.write(text.data(),static_cast<std::streamsize>(text.size()));output.close();if(!output){std::filesystem::remove(temporary);return false;}}
#ifdef _WIN32
    if(!MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){std::filesystem::remove(temporary);return false;}
#else
    std::filesystem::rename(temporary,path);
#endif
    return true;
}
}
