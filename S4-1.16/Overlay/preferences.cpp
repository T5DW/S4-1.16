#include "preferences.hpp"
#include "../../common.hpp"
#include "../logger.hpp"
#include "../../../ThirdParty/nlohmann/json.hpp"
#include <fstream>
#include <random>
#include <cmath>
namespace overlay::preferences {
using Color=std::array<float,4>;
namespace {
std::mutex mutex;bool loaded=false;
const std::filesystem::path root="vg-assets/user",settings=root/"ingame_console.json",fonts=root/"fontsforconsole";
std::mt19937 random{std::random_device{}()};FontSelection selected;
Color rgba(const nlohmann::json& value){
    if(!value.is_array()||(value.size()!=3&&value.size()!=4))throw std::runtime_error("color must contain RGB or RGBA");
    Color color{0,0,0,1};for(std::size_t i=0;i<value.size();++i){if(!value[i].is_number())throw std::runtime_error("color values must be numeric");color[i]=value[i].get<float>();}
    if(color[0]==-1&&color[1]==-1&&color[2]==-1)return {0,0,0,0};
    for(const auto c:color)if(!std::isfinite(c)||c<0||c>1)throw std::runtime_error("use RGB/RGBA values from 0 to 1, or -1 -1 -1 for invisible");return color;
}
void save(){
    auto& m=model();Colors colors;bool output;{const std::lock_guard<std::mutex> lock(m.mutex);colors=m.colors;output=m.output_visible;}
    nlohmann::json json={{"version",1},{"output_visible",output},{"font_size",18},{"font_directory",fonts.generic_string()}};
    for(std::size_t i=0;i<color_names.size();++i)json["colors"][color_names[i]]=colors[i];
    std::filesystem::create_directories(fonts);const auto temp=settings.string()+".tmp";
    {std::ofstream stream(temp,std::ios::binary|std::ios::trunc);stream<<json.dump(2)<<'\n';stream.close();if(!stream)throw std::runtime_error("could not write ingame_console.json");}
#ifdef _WIN32
    if(!MoveFileExW(std::filesystem::path(temp).c_str(),settings.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))throw std::runtime_error("could not replace ingame_console.json");
#else
    std::filesystem::rename(temp,settings);
#endif
}
void load(){
    std::filesystem::create_directories(fonts);Colors colors=default_colors;bool output=false;
    if(std::filesystem::exists(settings)){
        try{std::ifstream stream(settings);const auto json=nlohmann::json::parse(stream);output=json.value("output_visible",false);
            if(json.contains("colors"))for(std::size_t i=0;i<color_names.size();++i)if(json["colors"].contains(color_names[i]))colors[i]=rgba(json["colors"][color_names[i]]);
        }catch(const std::exception& e){S4Log("Console settings ignored: %s",e.what());return;}
    }
    auto& m=model();{const std::lock_guard<std::mutex> lock(m.mutex);m.colors=colors;m.output_visible=output;}
    if(!std::filesystem::exists(settings))save();
}
bool valid_font(const std::filesystem::path& path){
    const auto size=std::filesystem::file_size(path);if(size<12||size>32*1024*1024)return false;
    std::ifstream stream(path,std::ios::binary);unsigned char head[12]{};if(!stream.read(reinterpret_cast<char*>(head),12))return false;
    // SFNT TrueType/OpenType fonts. Collection files are omitted to avoid silently choosing a face.
    if(!((head[0]==0&&head[1]==1&&head[2]==0&&head[3]==0)||std::memcmp(head,"OTTO",4)==0||std::memcmp(head,"true",4)==0))return false;
    const unsigned tables=(head[4]<<8)|head[5];if(!tables||tables>4096||12+tables*16>size)return false;
    for(unsigned i=0;i<tables;++i){unsigned char table[16]{};if(!stream.read(reinterpret_cast<char*>(table),16))return false;
        const auto u32=[](const unsigned char* p){return (std::uint32_t(p[0])<<24)|(std::uint32_t(p[1])<<16)|(std::uint32_t(p[2])<<8)|p[3];};
        const auto offset=u32(table+8),length=u32(table+12);if(offset>size||length>size-offset)return false;}
    return true;
}
}
void initialize(){const std::lock_guard<std::mutex> lock(mutex);if(loaded)return;load();loaded=true;}
bool command(std::string_view line){
    std::istringstream input{std::string(line)};std::string name;input>>name;name=lower(name);
    if(name=="console_save"||name=="console_reload"){
        const std::lock_guard<std::mutex> lock(mutex);if(name=="console_reload")load();else save();S4Log("Console settings %s",name=="console_reload"?"loaded":"saved");return true;
    }
    if(name=="console_color"){std::string alias;input>>alias;alias=lower(alias);name=alias=="title"?"con_inputtitlecolor":alias=="input"||alias=="inbox"?"con_inputboxcolor":alias=="output"?"con_outputwindowcolor":alias;}
    std::size_t index=color_names.size();for(std::size_t i=0;i<color_names.size();++i)if(name==lower(color_names[i])){index=i;break;}
    if(index==color_names.size())return false;
    nlohmann::json values=nlohmann::json::array();float value;while(input>>value)values.push_back(value);
    if(!input.eof())throw std::runtime_error("invalid console color value");
    const std::lock_guard<std::mutex> lock(mutex);
    if(values.empty()){Color c;{auto& m=model();const std::lock_guard<std::mutex> model_lock(m.mutex);c=m.colors[index];}S4Log("%s %.3g %.3g %.3g %.3g",color_names[index],c[0],c[1],c[2],c[3]);return true;}
    const auto color=rgba(values);{auto& m=model();const std::lock_guard<std::mutex> model_lock(m.mutex);m.colors[index]=color;}
    save();S4Log("%s saved to vg-assets/user/ingame_console.json",color_names[index]);return true;
}
void toggle_output(){const std::lock_guard<std::mutex> lock(mutex);auto& output=model().output_visible;output=!output.load();save();S4Log("Console output panel: %s",output?"visible":"hidden");}
FontSelection font_selection(){
    const std::lock_guard<std::mutex> lock(mutex);std::filesystem::create_directories(fonts);std::vector<std::filesystem::path> candidates;std::string signature;
    for(const auto& entry:std::filesystem::directory_iterator(fonts)){
        if(!entry.is_regular_file())continue;const auto extension=lower(entry.path().extension().string());if(extension!=".ttf"&&extension!=".otf")continue;
        if(valid_font(entry.path()))candidates.push_back(entry.path());
    }
    std::sort(candidates.begin(),candidates.end());for(const auto& path:candidates)signature+=path.generic_string()+":"+std::to_string(std::filesystem::file_size(path))+":"+std::to_string(static_cast<long long>(std::filesystem::last_write_time(path).time_since_epoch().count()))+";";
    if(signature!=selected.signature){selected.signature=signature;selected.count=candidates.size();selected.path=candidates.empty()?std::filesystem::path{}:candidates[std::uniform_int_distribution<std::size_t>(0,candidates.size()-1)(random)];}
    return selected;
}
}
