#pragma once
#include <algorithm>
#include <cstdint>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <cctype>
#include <sstream>
#include <iomanip>
#include <functional>
#include <array>
#include <atomic>
namespace overlay {
inline std::string lower(std::string_view s){std::string result(s);for(auto& c:result){if(c>='A'&&c<='Z')c=char(c+32);if(c=='\\')c='/';}return result;}
inline std::uint64_t dvar_hash(std::string_view text){
    if(text.empty())return 0;
    static constexpr std::uint64_t starts[26]={0xCB916A83C4E2C1FFULL,0x0A7346F232F08A1AULL,0x6F089DD565F89E95ULL,0xC95B1F03C4378A70ULL,0xB2298F9C0D67123BULL,0xE3F1CD132FA3E9E6ULL,0x1117FEA825AF9271ULL,0xF5B21BDBA19672ACULL,0xF22A8A5B005B2C47ULL,0xBB734DC77DBA2682ULL,0xD445A5F1C54FD0FDULL,0x210E062374385478ULL,0xBE892DC96DBEA363ULL,0xFD0B3DB05C5751CEULL,0x6CE67972894E8F79ULL,0x9BB2FBC2F42C3B54ULL,0,0x8A43A0A843922A2AULL,0xE3EAD09E517AE525ULL,0x4C6D2A596F87E580ULL,0xA3FBA9FF0FF5F98BULL,0xD567E632548EBBF6ULL,0x9640CCE1A1EA0E41ULL,0xCD3122D9F8CADC3CULL,0,0};
    const auto normalized=lower(text);if(normalized[0]<'a'||normalized[0]>'z')return 0;
    auto hash=starts[normalized[0]-'a'];if(!hash)return 0;
    for(std::size_t i=1;i<normalized.size();++i)hash=(hash^static_cast<unsigned char>(normalized[i]))*0x10000000233ULL;
    return hash;
}
inline std::string hash_name(std::uint64_t hash){std::ostringstream s;s<<"#x3"<<std::uppercase<<std::hex<<std::setw(16)<<std::setfill('0')<<hash<<"u64";return s.str();}
inline std::uint64_t parse_hash(std::string_view name){
    if(name.size()!=22 || name.substr(0,3)!="#x3" || name.substr(19)!="u64")return 0;
    std::uint64_t value=0;for(std::size_t i=3;i<19;++i){const auto c=static_cast<unsigned char>(name[i]);unsigned digit=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:16;if(digit>15)return 0;value=value*16+digit;}return value;
}
// Split separators outside quotes; keep original argument spelling/spacing.
inline std::string translate(std::string_view input,const std::function<bool(std::string_view)>& is_dvar={}){
    if(input.size()>4096 || input.find('\0')!=std::string_view::npos)throw std::invalid_argument("Command exceeds 4096 bytes or contains NUL");
    std::string result;bool quoted=false,escape=false;std::size_t begin=0;
    const auto segment=[&](std::string_view s){
        std::string value(s);std::vector<std::pair<std::size_t,std::size_t>> words;bool quote=false,slash=false;std::size_t start=std::string::npos;
        for(std::size_t i=0;i<=s.size();++i){const char c=i<s.size()?s[i]:' ';if(i<s.size() && static_cast<unsigned char>(c)<32 && c!='\t')throw std::invalid_argument("Control character in command");
            if(!quote && (c==' '||c=='\t')){if(start!=std::string::npos){words.emplace_back(start,i-start);start=std::string::npos;}continue;}
            if(start==std::string::npos)start=i;
            if(c=='"'&&!slash)quote=!quote;
            slash=(c=='\\'&&!slash);
        }
        if(words.empty())return value;
        const auto verb=lower(s.substr(words[0].first,words[0].second));
        const bool indirect=verb=="set"||verb=="seta"||verb=="sets"||verb=="setu"||verb=="reset"||verb=="toggle"||verb=="togglep";
        const auto index=indirect?1u:0u;if(index>=words.size())return value;
        const auto word=s.substr(words[index].first,words[index].second);
        // Ordinary engine verbs must retain their names; direct dvar rewriting
        // is supplied by the live/catalog name resolver below.
        if((indirect || (is_dvar && is_dvar(word))) && word.find('"')==std::string_view::npos && word.substr(0,3)!="#x3")if(const auto hash=dvar_hash(word))value.replace(words[index].first,words[index].second,hash_name(hash));
        return value;
    };
    for(std::size_t i=0;i<input.size();++i){const char c=input[i];if(c=='"'&&!escape)quoted=!quoted;
        if(!quoted&&(c==';'||c=='\n'||c=='\r')){result+=segment(input.substr(begin,i-begin));result+=';';begin=i+1;}
        escape=(c=='\\'&&!escape);
    }
    if(quoted)throw std::invalid_argument("Unclosed command quote");
    result+=segment(input.substr(begin));return result;
}
struct Entry {std::string name,description,current,reset,domain;std::uint64_t hash=0;bool command=false,available=false;std::vector<std::string> arguments;bool current_known=false,reset_known=false;};
inline bool has_default(const Entry& entry){return entry.reset_known||!entry.reset.empty();}
inline std::string default_text(const Entry& entry){if(!has_default(entry))return entry.available?"reading default...":"default unknown";return entry.reset.empty()?"\"\"":entry.reset;}
inline std::string current_text(const Entry& entry){if(entry.available&&(entry.current_known||!entry.current.empty()))return entry.current.empty()?"\"\"":entry.current;return "default: "+default_text(entry);}
inline bool local_command(std::string_view verb){for(const char* name:{"offline","menu","player_name","unlockall","stimboostspeed","dumpweapondef","loadweapondef","auth","lua_reload","lua_dump","rank_popup_test","help"})if(verb==name)return true;return false;}
inline constexpr std::array<const char*,16> color_names{"con_inputBoxColor","con_inputTitleColor","con_inputTextColor","con_inputHintBoxColor","con_inputHintDescColor","con_inputHintDescUnavailableColor","con_inputCmdMatchColor","con_inputDvarMatchColor","con_inputDvarValueColor","con_inputDvarInactiveValueColor","con_outputWindowColor","con_outputBarColor","con_outputSliderColor","con_outputTextColor","con_inputGhostColor","con_inputSelectedColor"};
using Colors=std::array<std::array<float,4>,16>;
inline constexpr Colors default_colors{{{.2f,.2f,.2f,.9f},{.9f,.9f,0,1},{1,1,1,1},{.3f,.3f,.3f,1},{1,1,1,1},{.66f,.66f,.66f,1},{.8f,.8f,1,1},{1,1,.8f,1},{1,1,.8f,1},{.8f,.8f,.8f,1},{.25f,.25f,.25f,.85f},{.5f,.5f,.5f,.6f},{1,1,1,1},{1,1,1,1},{.5f,.5f,.5f,1},{1,.8f,.3f,1}}};
struct Model {
    std::mutex mutex;std::deque<std::string> output,pending;std::vector<Entry> entries;std::vector<std::string> history,inspections;
    Colors colors=default_colors;
    std::atomic<bool> output_visible{false};std::atomic<std::uint64_t> reset_input{0};
    bool dirty=true;
    void log(std::string_view line){const std::lock_guard<std::mutex> lock(mutex);output.emplace_back(line.substr(0,8192));while(output.size()>512)output.pop_front();}
    void queue(std::string input){const std::lock_guard<std::mutex> lock(mutex);if(pending.size()>=128)throw std::runtime_error("Console command queue is full");pending.push_back(std::move(input));}
};
inline Model& model(){static Model* value=new Model;return *value;}
inline std::vector<Entry> matches(const std::vector<Entry>& entries,std::string_view query,std::size_t limit=20){
    const auto key=lower(query);std::vector<Entry> result;if(key.empty())return result;
    for(int pass=0;pass<2;++pass)for(const auto& entry:entries){const auto name=lower(entry.name);const bool prefix=name.compare(0,key.size(),key)==0;
        if((pass==0&&prefix)||(pass==1&&!prefix&&name.find(key)!=std::string::npos)){result.push_back(entry);if(result.size()>=limit)return result;}}
    return result;
}
}
