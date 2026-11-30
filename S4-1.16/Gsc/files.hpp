#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace gsc {
constexpr std::size_t max_file_size = 64 * 1024 * 1024;
struct Binary {
    std::string name;
    std::int32_t source_length = 0;
    std::vector<char> compressed;
    std::vector<unsigned char> bytecode;
};
inline std::string key(std::string name) {
    for (char& c : name) {
        if (c == '\\') c = '/';
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    }
    if (name.size() > 4 && name.substr(name.size()-4) == ".gsc") name.resize(name.size()-4);
    return name;
}
inline Binary parse(const std::vector<char>& bytes) {
    if (bytes.size() > max_file_size) throw std::runtime_error("gscbin exceeds 64 MiB");
    const auto end = std::find(bytes.begin(), bytes.end(), '\0');
    const auto n = static_cast<std::size_t>(end-bytes.begin());
    if (end == bytes.end() || n == 0 || n > 1024 || bytes.size()-n-1 < 12)
        throw std::runtime_error("gscbin requires a bounded NUL-terminated script name and three lengths");
    auto read = [&](std::size_t pos) {
        std::uint32_t v = 0;
        for (unsigned i=0; i<4; ++i) v |= std::uint32_t(static_cast<unsigned char>(bytes[pos+i])) << (8*i);
        if (v > std::uint32_t(std::numeric_limits<std::int32_t>::max()))
            throw std::runtime_error("negative or overflowing gscbin length");
        return static_cast<std::int32_t>(v);
    };
    const auto compressed = read(n+1), source = read(n+5), code = read(n+9);
    const auto offset = n+13;
    if (static_cast<std::size_t>(compressed) > bytes.size()-offset ||
        static_cast<std::size_t>(code) != bytes.size()-offset-static_cast<std::size_t>(compressed) ||
        code == 0 || source > static_cast<std::int32_t>(max_file_size))
        throw std::runtime_error("gscbin lengths do not match its payload or exceed limits");
    Binary result;
    result.name.assign(bytes.begin(),end); result.source_length=source;
    result.compressed.assign(bytes.begin()+offset, bytes.begin()+offset+compressed);
    result.bytecode.assign(bytes.begin()+offset+compressed,bytes.end());
    return result;
}
using Catalog = std::map<std::string, std::shared_ptr<const Binary>>;
template<class Log> Catalog scan(const std::filesystem::path& root, Log log) {
    std::filesystem::create_directories(root);
    std::vector<std::filesystem::path> paths;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (entry.is_symlink() || !entry.is_regular_file()) continue;
        auto ext=entry.path().extension().string();
        for (auto& c:ext) if(c>='A'&&c<='Z') c+='a'-'A';
        if(ext==".gscbin") paths.push_back(entry.path());
    }
    std::sort(paths.begin(),paths.end());
    Catalog result;
    for (const auto& path:paths) {
        try {
            const auto size=std::filesystem::file_size(path);
            if(size>max_file_size) throw std::runtime_error("gscbin exceeds 64 MiB");
            std::ifstream in(path,std::ios::binary);
            std::vector<char> bytes(static_cast<std::size_t>(size));
            if(!in || !in.read(bytes.data(),static_cast<std::streamsize>(bytes.size())))
                throw std::runtime_error("could not read complete gscbin");
            auto binary=std::make_shared<Binary>(parse(bytes));
            // Standard gsc-tool files use GSC as a format marker, not an asset name.
            if (binary->name == "GSC") {
                binary->name=path.lexically_relative(root).generic_string();
                binary->name.resize(binary->name.size()-7); // .gscbin
            }
            if (!result.emplace(key(binary->name),binary).second)
                throw std::runtime_error("duplicate embedded script name; earlier lexical filename wins");
            log(path.string()+" -> "+binary->name);
        } catch(const std::exception& e) { log(path.string()+": "+e.what()); }
    }
    return result;
}
}
