#pragma once
#include "model.hpp"
#include "../Gsc/files.hpp"
#include "../../../ThirdParty/miniz/miniz_tinfl.h"
#include <unordered_map>
namespace overlay {
inline void collect_identifiers(std::string_view text,std::unordered_map<std::uint64_t,std::string>& names){
    const auto alpha=[](unsigned char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||c=='_';};
    for(std::size_t i=0;i<text.size()&&names.size()<65536;){if(!alpha(text[i])){++i;continue;}const auto first=i++;
        while(i<text.size()&&(alpha(text[i])||(text[i]>='0'&&text[i]<='9')))++i;
        if(i-first>127)continue;const auto name=text.substr(first,i-first);if(const auto hash=dvar_hash(name))names.emplace(hash,std::string(name));}
}
inline void collect_script_names(const std::filesystem::path& path,std::unordered_map<std::uint64_t,std::string>& names){
    const auto size=std::filesystem::file_size(path);if(size>16*1024*1024)return;
    std::ifstream stream(path,std::ios::binary);std::vector<char> bytes(static_cast<std::size_t>(size));if(!stream.read(bytes.data(),bytes.size()))return;
    if(lower(path.extension().string())==".gsc"){collect_identifiers({bytes.data(),bytes.size()},names);return;}
    const auto binary=gsc::parse(bytes);if(binary.source_length<=0||binary.source_length>16*1024*1024)return;
    std::vector<char> stack(static_cast<std::size_t>(binary.source_length));
    const auto length=tinfl_decompress_mem_to_mem(stack.data(),stack.size(),binary.compressed.data(),binary.compressed.size(),TINFL_FLAG_PARSE_ZLIB_HEADER);
    if(length==stack.size())collect_identifiers({stack.data(),stack.size()},names);
}
}
