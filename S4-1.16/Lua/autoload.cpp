#include "autoload.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace lua::autoload {
void ensure_directory(const std::filesystem::path& directory, std::string_view default_script,
                      std::string_view legacy_script, const Report& report, std::string_view previous_script, std::string_view previous_script_v4, std::string_view previous_script_v5, std::string_view previous_script_v6) {
    std::filesystem::create_directories(directory);
    const auto legacy = directory/"00_s4_main_menu.lua";
    if (!legacy_script.empty() && std::filesystem::exists(legacy)) {
        std::ifstream input(legacy, std::ios::binary);
        std::ostringstream bytes; bytes << input.rdbuf();
        if (input && bytes.str() == legacy_script) {
            input.close();
            auto backup = legacy; backup += ".disabled";
            unsigned suffix = 0;
            while (std::filesystem::exists(backup)) { backup = legacy; backup += ".disabled."+std::to_string(++suffix); }
            std::filesystem::rename(legacy, backup);
            if (report) report("Disabled the previous stock main-menu addon; backup: "+backup.filename().u8string());
        } else if (report) report("Preserved edited legacy addon 00_s4_main_menu.lua; stock migration skipped");
    }
    const auto path=directory/"SystemLinkLobbyButtons.lua";
    const auto read_code=[](const std::filesystem::path& file){std::ifstream input(file,std::ios::binary);std::ostringstream content;content<<input.rdbuf();if(!input||input.bad())throw std::runtime_error("Cannot read existing Lua addon");return content.str();};
    const auto revision=[&](std::string_view code){
        if(!previous_script.empty()&&code==previous_script)return 3;
        if(!previous_script_v4.empty()&&code==previous_script_v4)return 4;
        if(!previous_script_v5.empty()&&code==previous_script_v5)return 5;
        if(!previous_script_v6.empty()&&code==previous_script_v6)return 6;
        return 0;
    };
    const auto backup=[&](const std::filesystem::path& original,int version){
        auto saved=original;saved += ".v"+std::to_string(version)+".disabled";unsigned suffix=0;
        while(std::filesystem::exists(saved)){saved=original;saved += ".v"+std::to_string(version)+".disabled."+std::to_string(++suffix);}
        std::filesystem::rename(original,saved);
        if(report)report("Migrated stock addon to SystemLinkLobbyButtons.lua; backup: "+saved.filename().u8string());
    };
    const auto old=directory/"00_s4_systemlink_lobby.lua";
    if(std::filesystem::exists(old)){
        const auto version=revision(read_code(old));
        if(version)backup(old,version);
        else if(report)report("Preserved edited 00_s4_systemlink_lobby.lua; legacy file will be skipped while SystemLinkLobbyButtons.lua exists");
    }
    if(std::filesystem::exists(path)){
        const auto code=read_code(path);const auto version=revision(code);
        if(version)backup(path,version);
        else if(code!=default_script&&report)report("Preserved edited SystemLinkLobbyButtons.lua; merge updates from Resources/Lua/SystemLinkLobbyButtons.lua");
    }
    if (!std::filesystem::exists(path)) {
        std::ofstream output(path, std::ios::binary);
        output.write(default_script.data(), static_cast<std::streamsize>(default_script.size()));
        output.close();
        if (!output) throw std::runtime_error("Cannot create default S4-Client menu script");
        if (report) report("Created SystemLinkLobbyButtons.lua");
    }
}
std::vector<Script> discover(const std::filesystem::path& directory, const Report& report) {
    std::vector<std::filesystem::path> paths;
    std::error_code error;
    std::filesystem::recursive_directory_iterator it(directory, error), end;
    if (error) { report("Cannot read Lua autoload directory: " + error.message()); return {}; }
    for (; it != end; it.increment(error)) {
        if (error) { report("Cannot enumerate Lua autoload files: " + error.message()); break; }
        if (!it->is_regular_file(error)) { error.clear(); continue; }
        auto extension = it->path().extension().u8string();
        for (auto& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if(extension==".lua"){
            if(it->path().filename()=="00_s4_systemlink_lobby.lua"&&std::filesystem::exists(directory/"SystemLinkLobbyButtons.lua")){
                if(report)report("Skipped legacy addon 00_s4_systemlink_lobby.lua to prevent duplicate lobby buttons");
                continue;
            }
            paths.push_back(it->path());
        }
    }
    if (error) report("Cannot enumerate Lua autoload files: " + error.message());
    std::sort(paths.begin(), paths.end(), [&](const auto& a, const auto& b) {
        return a.lexically_relative(directory).generic_u8string() < b.lexically_relative(directory).generic_u8string();
    });
    std::vector<Script> scripts;
    for (const auto& path : paths) {
        try {
            std::ifstream input(path, std::ios::binary);
            if (!input) throw std::runtime_error("Cannot open script");
            std::ostringstream bytes; bytes << input.rdbuf();
            if (input.bad()) throw std::runtime_error("Cannot read script");
            auto code = bytes.str();
            if (code.compare(0, 3, "\xEF\xBB\xBF") == 0) code.erase(0, 3);
            scripts.push_back({path, "@vg-assets/lua/autoload/"+path.lexically_relative(directory).generic_u8string(), std::move(code)});
        } catch (const std::exception& e) { report(path.filename().u8string()+": "+e.what()); }
    }
    return scripts;
}
}
