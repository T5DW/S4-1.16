#include "dump_store.hpp"
#include <algorithm>
#include <fstream>
namespace lua::dump {
bool valid_mode(std::string_view mode){for(const auto* value:{"all","xp","ranks","weapon_banner","popups","menus","playlists","status","cancel","watch","stop","watch all","watch xp","watch popups","watch menus","watch playlists"})if(mode==value)return true;return false;}
bool valid_name(std::string_view name){
    if(name.empty()||name.size()>128||name.front()=='.'||name.find("..")!=std::string_view::npos)return false;
    for(unsigned char c:name)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.'))return false;
    const auto dot=name.rfind('.');if(dot==std::string_view::npos)return false;
    const auto ext=name.substr(dot);if(ext!=".lua"&&ext!=".txt"&&ext!=".tsv"&&ext!=".luac"&&ext!=".bin")return false;
    std::string stem(name.substr(0,name.find('.')));for(auto& c:stem)if(c>='a'&&c<='z')c-=32;
    if(stem=="CON"||stem=="PRN"||stem=="AUX"||stem=="NUL")return false;
    if(stem.size()==4&&(stem.substr(0,3)=="COM"||stem.substr(0,3)=="LPT")&&stem[3]>='0'&&stem[3]<='9')return false;
    return true;
}
bool Collection::add(std::string name,std::string data){
    if(!valid_name(name)||data.size()>max_file_size||data.size()>max_total_size-bytes||files.size()>=max_files||std::any_of(files.begin(),files.end(),[&](const auto& f){return f.name==name;})){++rejected;return false;}
    bytes+=data.size();files.push_back({std::move(name),std::move(data)});return true;
}
WriteResult write_collection(const std::filesystem::path& directory,const Collection& collection){
    WriteResult result;std::error_code error;
    if(!std::filesystem::create_directories(directory,error)&&error){result.errors.push_back("Cannot create dump directory: "+error.message());return result;}
    for(const auto& file:collection.files){
        if(!valid_name(file.name)){result.errors.push_back("Invalid dump filename");continue;}
        const auto path=directory/file.name;
        if(std::filesystem::exists(path)){result.errors.push_back("Refused to overwrite existing dump file: "+file.name);continue;}
        std::ofstream output(path,std::ios::binary|std::ios::out);output.write(file.data.data(),static_cast<std::streamsize>(file.data.size()));output.close();
        if(!output)result.errors.push_back("Could not write "+file.name);else ++result.written;
    }
    return result;
}
}
