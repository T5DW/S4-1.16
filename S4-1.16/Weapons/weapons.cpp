#include "../../common.hpp"
#include "weapons.hpp"
#include "snapshot.hpp"
#include "edit.hpp"
#include "watch.hpp"
#include <chrono>
#include <mutex>
#include "../logger.hpp"
#include "../offsets.hpp"
#include "../Gsc/targets.hpp"
#include "targets.hpp"
#include <filesystem>
#include <fstream>

namespace weapons {
namespace {
std::atomic<bool> dump_requested{false},load_requested{false};
std::mutex pending_mutex;
SaveWatcher watcher;
bool watch_error_reported=false;
std::uint64_t next_poll=0;
bool migration_checked=false;
const std::filesystem::path weapon_path=std::filesystem::path("vg-assets")/"weapondef"/"weapondef.json";
std::uint64_t now_ms(){return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
std::optional<FileStamp> file_stamp(){
    std::error_code error;
    const auto time=std::filesystem::last_write_time(weapon_path,error);if(error)return {};
    const auto size=std::filesystem::file_size(weapon_path,error);if(error)return {};
    return FileStamp{static_cast<std::int64_t>(time.time_since_epoch().count()),size};
}
void migrate_legacy_file(){
    if(migration_checked)return;
    migration_checked=true;
    if(std::filesystem::exists(weapon_path))return;
    const auto legacy=std::filesystem::path("vg-client")/"weapondef"/"weapondef.json";
    if(!std::filesystem::exists(legacy))return;
    std::filesystem::create_directories(weapon_path.parent_path());
    std::filesystem::copy_file(legacy,weapon_path,std::filesystem::copy_options::none);
    S4Log("WeaponDef: copied existing JSON to %s",std::filesystem::absolute(weapon_path).string().c_str());
}
bool read(std::uintptr_t address,void* output,std::size_t size) {
    SIZE_T copied=0;
    return address && ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),output,size,&copied) && copied==size;
}
void verify(std::uintptr_t address,const unsigned char* prefix,std::size_t size) {
    std::vector<unsigned char> current(size);
    if(!read(address,current.data(),size)||std::memcmp(current.data(),prefix,size))
        throw std::runtime_error("Weapon dump target differs from verified Vanguard dump");
}
bool in_frontend() {
    const auto frontend=s4::offsets::Resolve(gsc::targets::Com_FrontEnd_IsInFrontEnd.rva);
    verify(frontend,gsc::targets::Com_FrontEnd_IsInFrontEnd.prefix.data(),8);
    return reinterpret_cast<bool(*)()>(frontend)();
}
std::vector<snapshot::Record> live_records() {
    if(in_frontend())throw std::runtime_error("Must be in-game to use WeaponDef commands");
    verify(s4::offsets::Resolve(targets::pool_reference_rva),targets::pool_reference_prefix.data(),targets::pool_reference_prefix.size());
    verify(s4::offsets::Resolve(targets::load_complete_rva),targets::load_complete_prefix.data(),targets::load_complete_prefix.size());
    verify(s4::offsets::Resolve(targets::load_definition_rva),targets::load_definition_prefix.data(),targets::load_definition_prefix.size());
    verify(s4::offsets::Resolve(targets::damage_member_rva),targets::damage_member_prefix.data(),targets::damage_member_prefix.size());
    verify(s4::offsets::Resolve(targets::mode_name_member_rva),targets::mode_name_member_prefix.data(),targets::mode_name_member_prefix.size());
    verify(s4::offsets::Resolve(targets::damage_load_call_rva),targets::damage_load_call_prefix.data(),targets::damage_load_call_prefix.size());
    verify(s4::offsets::Resolve(targets::damage_size_rva),targets::damage_size_prefix.data(),targets::damage_size_prefix.size());
    verify(s4::offsets::Resolve(targets::damage_extra_asset_rva),targets::damage_extra_asset_prefix.data(),targets::damage_extra_asset_prefix.size());
    for(const auto& check:targets::field_checks)verify(s4::offsets::Resolve(check.rva),check.bytes.data(),check.size);
    snapshot::Pool pool{};
    const auto slot=s4::offsets::Resolve(targets::asset_pools_rva)+snapshot::asset_type*sizeof(snapshot::Pool);
    if(!read(slot,&pool,sizeof(pool)))throw std::runtime_error("Vanguard weapon pool is not readable");
    auto records=snapshot::collect(pool,read);
    edit::collect_reload(records,read);
    return records;
}
void dump() {
    const auto records=live_records();
    const auto data=edit::dump(records);
    if(data["weapons"].empty())throw std::runtime_error("No weapon definitions passed layout/value checks; existing JSON was preserved");
    const auto folder=weapon_path.parent_path();
    std::filesystem::create_directories(folder);
    const auto destination=folder/"weapondef.json",temporary=folder/"weapondef.json.tmp";
    {
        std::ofstream out(temporary,std::ios::binary|std::ios::trunc);
        out<<data.dump(2)<<"\n";out.flush();
        if(!out)throw std::runtime_error("Could not write complete WeaponDef JSON");
    }
    if(!MoveFileExW(temporary.c_str(),destination.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Could not replace weapondef.json; the temporary dump remains available");
    watcher.accept(file_stamp(),true,now_ms());
    S4Log("dumpweapondef: wrote %zu editable Vanguard definitions to %s",data["weapons"].size(),std::filesystem::absolute(destination).string().c_str());
    S4Log("Edit fire times, damageInfo.damageData, reload package times (ms), and recoil floats; saving auto-loads");
}
bool write(std::uintptr_t address,const void* input,std::size_t size) {
    MEMORY_BASIC_INFORMATION info{};
    if((size!=2 && size!=4) || !VirtualQuery(reinterpret_cast<void*>(address),&info,sizeof(info)) ||
       info.State!=MEM_COMMIT || (info.Protect&(PAGE_NOACCESS|PAGE_GUARD)) ||
       !(info.Protect&(PAGE_READWRITE|PAGE_WRITECOPY|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)))return false;
    SIZE_T copied=0;
    return WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),input,size,&copied) && copied==size;
}
void load() {
    const auto records=live_records();
    const auto& path=weapon_path;
    const auto initial_stamp=file_stamp();
    std::error_code error;const auto size=std::filesystem::file_size(path,error);
    if(error)throw std::runtime_error("weapondef.json is missing; use dumpweapondef while in-game first");
    if(size>8*1024*1024)throw std::runtime_error("weapondef.json exceeds the 8 MiB limit");
    std::ifstream in(path,std::ios::binary);std::string content(static_cast<std::size_t>(size),'\0');
    if(!in || !in.read(content.data(),static_cast<std::streamsize>(content.size())))throw std::runtime_error("Could not read complete weapondef.json");
    const auto input=edit::Json::parse(content);
    const auto changes=edit::plan(input,records);
    if(!changes.matching_weapons)throw std::runtime_error("No editable weapon names in the JSON are loaded in this match");
    if(file_stamp()!=initial_stamp)throw std::runtime_error("weapondef.json changed during import; waiting for the next stable save");
    edit::apply(changes,read,write);
    S4Log("loadweapondef: applied %zu field edits; %zu matching weapons, %zu unloaded names skipped",
        changes.patches.size(),changes.matching_weapons,changes.missing_weapons);
    if(changes.patches.empty())S4Log("No values changed. Edit the named damage/fire-time/reload/recoil fields and run loadweapondef again");
    else S4Log("Weapon stats loaded. Native caches may require switching weapons or respawning to reflect all changes");
}
}
void request_dump(){dump_requested=true;S4Log("dumpweapondef queued for the game frame");}
void request_load(){load_requested=true;S4Log("loadweapondef queued for the game frame");}
void apply_pending(){
    const std::lock_guard<std::mutex> lock(pending_mutex);
    try{migrate_legacy_file();}catch(const std::exception& e){S4Log("WeaponDef migration: %s",e.what());}
    if(dump_requested.exchange(false))try{dump();}catch(const std::exception& e){S4Log("dumpweapondef: %s",e.what());}
    if(load_requested.exchange(false))try{load();watcher.accept(file_stamp(),true,now_ms());}catch(const std::exception& e){S4Log("loadweapondef: %s",e.what());}
    const auto now=now_ms();
    if(now<next_poll)return;
    next_poll=now+250;
    try {
        const auto stamp=file_stamp();
        const bool active=stamp.has_value() && !in_frontend();
        const bool reload=watcher.observe(stamp,active,now);
        watch_error_reported=false;
        if(reload) {
            S4Log("WeaponDef: stable saved file detected; running loadweapondef");
            load();
        }
    } catch(const std::exception& e){if(!watch_error_reported)S4Log("WeaponDef auto-load: %s (save again or use loadweapondef to retry)",e.what());watch_error_reported=true;}
}
void clear_pending(){const std::lock_guard<std::mutex> lock(pending_mutex);dump_requested=false;load_requested=false;watcher.reset();next_poll=0;migration_checked=false;watch_error_reported=false;}
}
