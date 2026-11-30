#pragma once
#include <optional>
#include <string>
#include <string_view>
namespace patches::dual_instance {
template<typename Char> std::optional<std::basic_string<Char>> redirect_instance_name(std::basic_string_view<Char> path){
    const auto slash=path.find_last_of(std::basic_string<Char>{Char('/'),Char('\\')});
    const auto offset=slash==std::basic_string_view<Char>::npos?0:slash+1;
    const auto filename=path.substr(offset);constexpr std::string_view expected="__vanguard";
    if(filename.size()!=expected.size())return {};
    for(std::size_t i=0;i<filename.size();++i){auto ch=filename[i];if(ch>=Char('A')&&ch<=Char('Z'))ch+=Char('a'-'A');if(ch!=Char(expected[i]))return {};}
    std::basic_string<Char> result(path.substr(0,offset));for(char ch:std::string_view("__Vanguard-2"))result+=Char(ch);return result;
}
inline bool dual_flag(std::wstring_view value){return value==L"-dual"||value==L"--dual";}
bool install();
void shutdown();
}
