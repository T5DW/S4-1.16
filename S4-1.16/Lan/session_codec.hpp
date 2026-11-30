#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <stdexcept>
namespace party::codec {
inline constexpr std::size_t max_session_size=384;
inline std::string encode(const std::uint8_t* data,std::size_t size){
    if(!data||size==0||size>max_session_size)throw std::invalid_argument("Invalid session size");
    constexpr char hex[]="0123456789ABCDEF";std::string result;result.reserve(size*2);
    for(std::size_t i=0;i<size;++i){result+=hex[data[i]>>4];result+=hex[data[i]&15];}return result;
}
inline std::optional<std::vector<std::uint8_t>> decode(std::string_view text,std::size_t expected_size){
    if(!expected_size||expected_size>max_session_size||text.size()!=expected_size*2)return {};
    const auto digit=[](unsigned char c)->int{if(c>='0'&&c<='9')return c-'0';if(c>='A'&&c<='F')return c-'A'+10;if(c>='a'&&c<='f')return c-'a'+10;return -1;};
    std::vector<std::uint8_t> result(expected_size);
    for(std::size_t i=0;i<expected_size;++i){int high=digit(text[i*2]),low=digit(text[i*2+1]);if(high<0||low<0)return {};result[i]=static_cast<std::uint8_t>((high<<4)|low);}
    return result;
}
}
