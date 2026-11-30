#include "../common.hpp"
#include "commands.hpp"
#include <cctype>
#include <charconv>
#include "stimboost.hpp"

namespace client::commands {
namespace {
std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
std::string_view trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}
}
Command parse(std::string_view input) {
    input = trim(input);
    if (input.empty()) return {Kind::Empty, {}};
    const auto split = input.find_first_of(" \t");
    const auto verb = lower(input.substr(0, split));
    const auto argument = split == std::string_view::npos ? std::string_view{} : trim(input.substr(split + 1));
    if(verb=="rank_popup_test"){
        if(argument.empty())return {Kind::ProgressionPopup,{},2};
        const auto split=argument.find_first_of(" \t");const auto weapon=argument.substr(0,split);
        if(weapon.empty()||weapon.size()>128)return {Kind::Unknown,{}};
        for(unsigned char c:weapon)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='.'||c=='/'||c==':'||c=='-'))return {Kind::Unknown,{}};
        int level=2;
        if(split!=std::string_view::npos){const auto text=trim(argument.substr(split+1));const auto parsed=std::from_chars(text.data(),text.data()+text.size(),level);if(parsed.ec!=std::errc{}||parsed.ptr!=text.data()+text.size()||level<1||level>5001)return {Kind::Unknown,{}};}
        return {Kind::ProgressionPopup,std::string(weapon),static_cast<float>(level)};
    }
    if (verb == "lua_dump") {
        const auto mode=argument.empty()?std::string("all"):lower(argument);
        for(const char* value:{"all","xp","ranks","weapon_banner","popups","menus","playlists","status","cancel","watch","stop","watch all","watch xp","watch popups","watch menus","watch playlists"})if(mode==value)return {Kind::LuaDump,mode};
        return {Kind::Unknown,{}};
    }
    if (verb == "stimboostspeed") {
        if(argument.empty())return {Kind::StimBoostStatus,{}};
        float value=0;const auto parsed=std::from_chars(argument.data(),argument.data()+argument.size(),value);
        if(parsed.ec!=std::errc{} || parsed.ptr!=argument.data()+argument.size() || !stimboost::valid(value))
            return {Kind::Unknown,{}};
        return {Kind::StimBoostSpeed,{},value};
    }
    if (verb == "unlockall") {
        if (argument.empty()) return {Kind::Help, {}};
        if (argument != "0" && argument != "1") return {Kind::Unknown, {}};
        return {Kind::UnlockAll, std::string(argument)};
    }
    if (verb == "player_name") {
        if (argument.empty()) return {Kind::Help, {}};
        if (argument.size() > 35) return {Kind::Unknown, {}};
        for (const unsigned char c : argument) if (c < 32 || c == 127) return {Kind::Unknown, {}};
        return {Kind::PlayerName, std::string(argument)};
    }
    if (verb == "menu") {
        if (argument.empty()) return {Kind::Help, {}};
        for (const unsigned char c : argument) if (c < 32 || c == 127) return {Kind::Unknown, {}};
        const auto target = lower(argument);
        return {Kind::Menu, target == "mainmenu offline" ? "MainMenuOffline" : std::string(argument)};
    }
    if (!argument.empty()) return {Kind::Unknown, {}};
    if (verb == "loadweapondef") return {Kind::LoadWeaponDef,{}};
    if (verb == "dumpweapondef") return {Kind::DumpWeaponDef,{}};
    if (verb == "offline") return {Kind::Menu, "MainMenuOffline"};
    if (verb == "lua_reload") return {Kind::LuaReload, {}};
    if (verb == "auth") return {Kind::Auth, {}};
    if (verb == "help") return {Kind::Help, {}};
    return {Kind::Unknown, {}};
}
}
