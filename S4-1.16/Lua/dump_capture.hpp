#pragma once
#include "dump_store.hpp"
#include <algorithm>
#include <sstream>
#include <iomanip>
#include <unordered_map>
namespace lua::dump {
inline bool category_match(std::string_view category,std::string_view name){
    std::string text(name);for(auto& c:text)if(c>='A'&&c<='Z')c+=32;
    if(text.find("s4-client")!=std::string::npos||text.find("vg-assets/")!=std::string::npos)return false;
    const auto any=[&](std::initializer_list<const char*> words){for(auto* word:words)if(text.find(word)!=std::string::npos)return true;return false;};
    std::string words;for(std::size_t i=0;i<name.size();++i){char c=name[i];const bool upper=c>='A'&&c<='Z';if(i&&upper&&((name[i-1]>='a'&&name[i-1]<='z')||((name[i-1]>='A'&&name[i-1]<='Z')&&i+1<name.size()&&name[i+1]>='a'&&name[i+1]<='z')))words+=' ';words+=upper?char(c+32):c;}
    const auto alnum=[](char c){return (c>='a'&&c<='z')||(c>='0'&&c<='9');};
    bool xp=false;for(std::size_t i=0;i+1<words.size();++i)if(words[i]=='x'&&words[i+1]=='p'&&(i==0||!alnum(words[i-1]))&&(i+2==words.size()||!alnum(words[i+2])))xp=true;
    return ((category=="all"||category=="xp")&&(xp||any({"rank","levelup","level_up","weaponlevel","weapon_level","experience","progression"})))||
        ((category=="all"||category=="popups")&&any({"popup","toast","notification","rankup","rank_up","levelup","level_up"}))||
        ((category=="all"||category=="menus")&&any({"menu","popup","dialog"}))||
        ((category=="all"||category=="playlists")&&any({"playlist","quickplay","quick_play","matchmaking"}));
}
struct Capture {
    Collection collection;
    std::unordered_map<std::string,std::pair<std::size_t,std::size_t>> budgets;
    std::vector<std::pair<std::string,std::string>> known;
    std::string manifest="source\tfile\tbytes\tload_status\n";
    std::size_t sequence=0,dropped=0;
    bool observe(std::string_view category,std::string_view name,std::string_view bytes,int status){
        if(name.size()>1024||!category_match(category,name))return false;
        const bool all=category=="all";
        if(all){for(const auto* value:{"xp","popups","playlists","menus"})if(category_match(value,name)){category=value;break;}}
        auto& budget=budgets[std::string(category)];
        if(budget.first>=(all?56u:224u)||budget.second+bytes.size()>(all?5u:20u)*1024*1024){++dropped;return false;}
        if(bytes.empty()||bytes.size()>max_file_size||collection.files.size()>=224){++dropped;return false;}
        for(const auto& old:known)if(old.first==name){for(const auto& file:collection.files)if(file.name==old.second&&file.data==bytes)return false;}
        const bool lua_bytecode=bytes.size()>=4&&bytes.substr(0,4)==std::string_view("\x1bLua",4);
        const bool binary=static_cast<unsigned char>(bytes.front())==27||bytes.find('\0')!=std::string_view::npos;
        std::ostringstream filename;filename<<"loaded-"<<std::setw(4)<<std::setfill('0')<<++sequence<<(lua_bytecode?".luac":binary?".bin":".lua");
        if(!collection.add(filename.str(),std::string(bytes))){++dropped;return false;}
        std::string source(name);for(auto& c:source)if(static_cast<unsigned char>(c)<32)c=' ';
        ++budget.first;budget.second+=bytes.size();known.emplace_back(std::string(name),filename.str());manifest+=source+'\t'+filename.str()+'\t'+std::to_string(bytes.size())+'\t'+std::to_string(status)+'\n';return true;
    }
    Collection finish(){
        collection.add("loaded-chunks.tsv",manifest);
        std::string stats;for(const auto& item:budgets)stats+=item.first+": files="+std::to_string(item.second.first)+"; bytes="+std::to_string(item.second.second)+"\n";
        collection.add("capture-budgets.txt",stats);
        collection.add("capture-report.txt","Captured loader buffers only; source text and bytecode retain their original bytes.\nCaptured files="+std::to_string(collection.files.size())+"\nDropped="+std::to_string(dropped)+"\nAn empty capture means no matching chunks passed through this loader during the watch window.\n");
        return std::move(collection);
    }
};
}
