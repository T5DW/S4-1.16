#pragma once
#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <map>
#include <stdexcept>
namespace network::wire {
inline constexpr std::size_t max_packet = 1400;
inline std::string lower(std::string_view input){std::string out(input);for(auto& c:out)if(c>='A'&&c<='Z')c+=32;return out;}
inline bool command_valid(std::string_view name){
    if(name.empty()||name.size()>32)return false;
    for(unsigned char c:name)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'))return false;
    return true;
}
struct packet { std::string command; std::string_view data; };
inline std::optional<packet> decode(std::string_view data){
    if(data.size()<8||data.size()>max_packet||data.substr(0,4)!=std::string(4,'\xFF')||data.substr(data.size()-3)!=std::string(3,'\xFF'))return {};
    data=data.substr(4,data.size()-7);
    const auto sep=data.find_first_of(" \n");
    if(sep==std::string_view::npos||!command_valid(data.substr(0,sep)))return {};
    return packet{lower(data.substr(0,sep)),data.substr(sep+1)};
}
inline std::optional<std::string> encode(std::string_view command,std::string_view data,char separator=' '){
    if(!command_valid(command)||(separator!=' '&&separator!='\n')||command.size()+data.size()+8>max_packet)return {};
    std::string out(4,'\xFF');out.append(command);out.push_back(separator);out.append(data);out.append(3,'\xFF');return out;
}
inline std::optional<int> number(std::string_view value,int min,int max){
    int result=0;if(value.empty())return {};auto parsed=std::from_chars(value.data(),value.data()+value.size(),result);
    if(parsed.ec!=std::errc{}||parsed.ptr!=value.data()+value.size()||result<min||result>max)return {};
    return result;
}
inline bool challenge_valid(std::string_view value){
    if(value.empty()||value.size()>64)return false;
    for(unsigned char c:value)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))return false;
    return true;
}
}
namespace utils {
class info_string {
    std::map<std::string,std::string> values_;
    bool valid_=true;
    static bool clean(std::string_view s){for(unsigned char c:s)if(c<32||c>126||c=='\\')return false;return true;}
public:
    info_string()=default;
    explicit info_string(std::string_view input){
        if(input.size()>1200){valid_=false;return;}
        if(!input.empty()&&input.front()=='\\')input.remove_prefix(1);
        while(!input.empty()){
            auto sep=input.find('\\');if(sep==std::string_view::npos){valid_=false;break;}
            auto key=input.substr(0,sep);input.remove_prefix(sep+1);sep=input.find('\\');
            auto value=input.substr(0,sep);
            if(key.empty()||key.size()>32||value.size()>(key=="sessioninfo"?768u:256u)||!clean(key)||!clean(value)||values_.count(std::string(key))||values_.size()>=32){valid_=false;break;}
            values_.emplace(key,value);
            if(sep==std::string_view::npos)break;
            input.remove_prefix(sep+1);
        }
    }
    bool valid()const{return valid_;}
    std::string get(std::string_view key)const{auto it=values_.find(std::string(key));return it==values_.end()?std::string{}:it->second;}
    void set(std::string key,std::string value){if(key.empty()||key.size()>32||value.size()>(key=="sessioninfo"?768u:256u)||!clean(key)||!clean(value))throw std::invalid_argument("Invalid LAN info field");values_[std::move(key)]=std::move(value);}
    std::string build()const{std::string out;for(const auto& kv:values_){out+='\\';out+=kv.first;out+='\\';out+=kv.second;}if(out.size()>1200)throw std::invalid_argument("LAN info too long");return out;}
};
}
