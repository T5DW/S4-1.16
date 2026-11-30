#include "../../common.hpp"
#include "../Lan/network.hpp"
#include "overlay.hpp"
#include "model.hpp"
#include "preferences.hpp"
#include "script_names.hpp"
#include "bridge.hpp"
#include "cbuf.hpp"
#include "targets.hpp"
#include "../offsets.hpp"
#include "../console.hpp"
#include "../logger.hpp"
#include "../../../Resources/Console/dvars.hpp"
#include "../../../ThirdParty/nlohmann/json.hpp"
#include <MinHook.h>
#include <unordered_map>
#include <unordered_set>
#include <chrono>
#include <cmath>
#include <fstream>
#include <filesystem>
#include <cfloat>
#include <climits>
namespace overlay {
namespace {
std::mutex runtime_mutex;
std::atomic<bool> native_stopping{false};
void* bridge_memory=nullptr;void* tail_original=nullptr;bool initialized=false;std::uint64_t next_scan=0,next_init=0;
std::unordered_map<std::uint64_t,Entry> catalog,value_cache;std::deque<std::string> default_scan;std::vector<Entry> unhashed_catalog;
std::array<std::uintptr_t,16> color_dvars{};
std::unordered_map<std::uint64_t,std::string> script_names;std::unordered_map<std::string,long long> script_files;
using Clock=std::chrono::steady_clock;
std::uint64_t ms(){return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count());}
bool read(std::uintptr_t address,void* output,std::size_t size){SIZE_T done=0;return address&&ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),output,size,&done)&&done==size;}
std::uintptr_t address(std::uint32_t rva){return s4::offsets::Resolve(rva);}
void verify(const targets::Target& t){std::array<unsigned char,16> bytes{};if(!read(address(t.rva),bytes.data(),t.size)||std::memcmp(bytes.data(),t.prefix.data(),t.size))throw std::runtime_error("Native console target differs from verified Vanguard dump");}
std::string read_string(std::uintptr_t pointer,std::size_t limit=1024){std::string result;for(std::size_t i=0;pointer && i<limit;++i){char c=0;if(!read(pointer+i,&c,1))return "<unreadable>";if(!c)return result;result+=c;}return result.empty()?"<unavailable>":result+"...";}
struct AppendRequest {const std::string* text=nullptr;bool visited=false,ok=false;std::uintptr_t buffer=0;std::int32_t before=0,after=0;};
struct BufferProbe {std::uintptr_t buffer;std::int32_t after;std::uint64_t sequence,time;};
std::vector<BufferProbe> probes;std::uint64_t sequence=0;
void buffer_trace(const std::string& message){std::error_code error;std::filesystem::create_directories("vg-assets/logs",error);if(error)return;std::ofstream file("vg-assets/logs/command-buffer.log",std::ios::app);if(file)file<<ms()<<" "<<message<<"\n";}
void poll_buffer(){for(auto it=probes.begin();it!=probes.end();){std::int32_t size=0;if(read(it->buffer+0x10004,&size,4)&&size>=0&&size<it->after){buffer_trace("request "+std::to_string(it->sequence)+": native buffer drained/advanced");it=probes.erase(it);}else if(ms()-it->time>2000){buffer_trace("request "+std::to_string(it->sequence)+": buffer consumption not observed within 2 seconds");it=probes.erase(it);}else ++it;}}

thread_local AppendRequest* current_request=nullptr;
bool append_buffer(std::uintptr_t buffer) noexcept {
    if(!current_request)return false;
    auto& request=*current_request;request.visited=true;request.buffer=buffer;
    auto enter=reinterpret_cast<void(*)(int)>(address(targets::Sys_EnterCriticalSection.rva));
    auto leave=reinterpret_cast<void(*)(int)>(address(targets::Sys_LeaveCriticalSection.rva));
    enter(0x26);
    read(buffer+0x10004,&request.before,4);
    if(request.text)request.ok=cbuf::append(buffer,*request.text,read,[](std::uintptr_t target,const void* data,std::size_t size){SIZE_T done=0;return WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(target),data,size,&done)&&done==size;});
    read(buffer+0x10004,&request.after,4);
    leave(0x26);return true;
}
void initialize(){
    if(initialized)return;
    for(const auto* t:{&targets::GScr_EndLobby,&targets::Cbuf_append_tail,&targets::Cbuf_append_epilogue,&targets::Sys_EnterCriticalSection,&targets::Sys_LeaveCriticalSection,&targets::Dvar_FindMalleableVar,&targets::Dvar_ValueToString,&targets::Dvar_RegisterVec4,&targets::Dvar_bucket_reference,&targets::Dvar_read_lock,&targets::Dvar_write_flag,&targets::Dvar_hash_read,&targets::Dvar_next_read,&targets::KeyCatchers_reference,&targets::CmdList_reference})verify(*t);
    auto status=MH_Initialize();if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED)throw std::runtime_error("Could not initialize native command-buffer bridge");
    // MinHook validates BOTH target and detour as executable at CreateHook.
    // Keep the hook disabled while changing the bridge RX -> RW -> RX.
    bridge_memory=VirtualAlloc(nullptr,4096,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READ);if(!bridge_memory)throw std::runtime_error("Could not allocate command-buffer bridge");
    const auto target=reinterpret_cast<void*>(address(targets::Cbuf_append_tail.rva));
    status=MH_CreateHook(target,bridge_memory,&tail_original);
    if(status!=MH_OK){VirtualFree(bridge_memory,0,MEM_RELEASE);bridge_memory=nullptr;throw std::runtime_error(MH_StatusToString(status));}
    DWORD old=0;
    if(!VirtualProtect(bridge_memory,4096,PAGE_READWRITE,&old)){MH_RemoveHook(target);VirtualFree(bridge_memory,0,MEM_RELEASE);bridge_memory=nullptr;throw std::runtime_error("Could not prepare command-buffer bridge for writing");}
    const auto bytes=bridge::make(reinterpret_cast<std::uintptr_t>(&append_buffer),reinterpret_cast<std::uintptr_t>(tail_original),reinterpret_cast<std::uintptr_t>(bridge_memory)+1024);
    std::memcpy(bridge_memory,bytes.data(),bytes.size());
    static constexpr unsigned char cleanup[]={0x48,0x81,0xC4,0x80,0,0,0,0x5F,0x5B,0x5D,0xC3};
    std::memcpy(static_cast<unsigned char*>(bridge_memory)+1024,cleanup,sizeof(cleanup));
    if(!VirtualProtect(bridge_memory,4096,PAGE_EXECUTE_READ,&old)){MH_RemoveHook(target);VirtualFree(bridge_memory,0,MEM_RELEASE);bridge_memory=nullptr;throw std::runtime_error("Could not protect command-buffer bridge");}
    FlushInstructionCache(GetCurrentProcess(),bridge_memory,4096);status=MH_EnableHook(target);
    if(status!=MH_OK){MH_RemoveHook(target);VirtualFree(bridge_memory,0,MEM_RELEASE);bridge_memory=nullptr;throw std::runtime_error(MH_StatusToString(status));}
    const auto json=nlohmann::json::parse(vg_dvar_catalog);
    for(const auto& item:json){Entry entry;entry.name=item.value("name","");entry.hash=dvar_hash(entry.name);if(item.contains("desc")&&item["desc"].is_string())entry.description=item["desc"].get<std::string>();if(entry.hash)catalog[entry.hash]=std::move(entry);else unhashed_catalog.push_back(std::move(entry));}
    const auto register_color=reinterpret_cast<void*(*)(std::uint64_t,float,float,float,float,float,float,unsigned,const char*)>(address(targets::Dvar_RegisterVec4.rva));
    for(std::size_t i=0;i<color_names.size();++i){Colors theme;{auto& m=model();const std::lock_guard<std::mutex> lock(m.mutex);theme=m.colors;}const auto& value=theme[i];color_dvars[i]=reinterpret_cast<std::uintptr_t>(register_color(dvar_hash(color_names[i]),value[0],value[1],value[2],value[3],0,1,0,"VG console RGBA color"));Entry entry;entry.name=color_names[i];entry.description="VG console RGBA color (0..1)";entry.hash=dvar_hash(entry.name);catalog[entry.hash]=entry;}
    HMODULE self=nullptr;GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&initialize),&self);
    initialized=true;S4Log("Native Cbuf bridge ready; %zu known dvar names loaded",catalog.size());
}
std::uintptr_t find(std::uint64_t hash){return hash?reinterpret_cast<std::uintptr_t(*)(std::uint64_t)>(address(targets::Dvar_FindMalleableVar.rva))(hash):0;}
Entry inspect(std::string name){
    const auto hash=parse_hash(name)?parse_hash(name):dvar_hash(name);Entry item;item.name=std::move(name);item.hash=hash;
    const auto found=catalog.find(hash);if(found!=catalog.end())item=found->second;else {const auto named=script_names.find(hash);if(named!=script_names.end())item.name=named->second;}
    const auto cached=value_cache.find(hash);
    if(cached!=value_cache.end()){const auto name=item.name,description=item.description;item=cached->second;item.name=name;if(!description.empty())item.description=description;item.available=false;item.current_known=false;item.current.clear();}
    const auto pointer=find(hash);if(!pointer)return item;
    std::array<unsigned char,0x90> data{};if(!read(pointer,data.data(),data.size())||data[0x15]>11)return item;
    item.available=true;
    auto value=reinterpret_cast<const char*(*)(void*,const void*)>(address(targets::Dvar_ValueToString.rva));
    item.current=read_string(reinterpret_cast<std::uintptr_t>(value(reinterpret_cast<void*>(pointer),reinterpret_cast<void*>(pointer+0x18))));
    item.reset=read_string(reinterpret_cast<std::uintptr_t>(value(reinterpret_cast<void*>(pointer),reinterpret_cast<void*>(pointer+0x58))));
    item.current_known=item.current!="<unreadable>"&&item.current!="<unavailable>";
    item.reset_known=item.reset!="<unreadable>"&&item.reset!="<unavailable>";
    if(!item.current_known)item.current.clear();
    if(!item.reset_known){item.reset.clear();if(cached!=value_cache.end()){item.reset=cached->second.reset;item.reset_known=cached->second.reset_known;}}
    item.arguments.clear();
    const auto type=data[0x15];std::ostringstream domain;
    if(type==0)domain<<"Domain is 0 or 1";
    else if(type==1 || type==2 || type==3 || type==4 || type==11){
        float bounds[2];std::memcpy(bounds,data.data()+0x78,8);
        const bool vector=type!=1;
        if(vector)domain<<"Domain is any "<<(type==11?3:static_cast<int>(type))<<"D vector with components ";else domain<<"Domain is any number";
        if(bounds[0]==-FLT_MAX&&bounds[1]==FLT_MAX){if(vector)domain<<"in the range -FLT_MAX to FLT_MAX";}
        else if(bounds[0]==-FLT_MAX)domain<<(vector?"":" ")<<bounds[1]<<" or smaller";
        else if(bounds[1]==FLT_MAX)domain<<(vector?"":" ")<<bounds[0]<<" or bigger";
        else domain<<(vector?"from ":" from ")<<bounds[0]<<" to "<<bounds[1];
    }
    else if(type==5){std::int32_t bounds[2];std::memcpy(bounds,data.data()+0x78,8);domain<<"Domain is any integer";if(bounds[0]==INT_MIN&&bounds[1]==INT_MAX){}else if(bounds[0]==INT_MIN)domain<<" "<<bounds[1]<<" or smaller";else if(bounds[1]==INT_MAX)domain<<" "<<bounds[0]<<" or bigger";else domain<<" from "<<bounds[0]<<" to "<<bounds[1];}
    else if(type==6){std::int64_t bounds[2];std::memcpy(bounds,data.data()+0x78,16);domain<<"Domain is any integer from "<<bounds[0]<<" to "<<bounds[1];}
    else if(type==7){std::uint64_t bounds[2];std::memcpy(bounds,data.data()+0x78,16);domain<<"Domain is any integer from "<<bounds[0]<<" to "<<bounds[1];}
    else if(type==8){int count=0;std::uintptr_t strings=0;std::memcpy(&count,data.data()+0x78,4);std::memcpy(&strings,data.data()+0x80,8);domain<<"Domain is one of the following:";if(count>=0&&count<=256)for(int i=0;i<count;++i){std::uintptr_t value=0;if(!read(strings+static_cast<std::uintptr_t>(i)*8,&value,8))break;const auto text=read_string(value,256);if(text=="<unreadable>")continue;item.arguments.push_back(text);domain<<"\n  "<<std::setw(2)<<i<<": "<<text;}}
    else if(type==9)domain<<"Domain is any text";
    else if(type==10)domain<<"Domain is any 4-component color, in RGBA format";
    else domain<<"unhandled dvar type '"<<static_cast<unsigned>(type)<<"'";
    item.domain=domain.str();value_cache[hash]=item;return item;
}
void scan_script_names(){
    const std::filesystem::path root="vg-assets/gsc";if(!std::filesystem::is_directory(root))return;std::size_t count=0;
    for(const auto& file:std::filesystem::recursive_directory_iterator(root)){
        if(++count>256)break;if(file.is_symlink()||!file.is_regular_file())continue;
        const auto extension=lower(file.path().extension().string());if(extension!=".gsc"&&extension!=".gscbin")continue;
        const auto name=file.path().generic_string();const auto stamp=static_cast<long long>(file.last_write_time().time_since_epoch().count());
        const auto found=script_files.find(name);if(found!=script_files.end()&&found->second==stamp)continue;
        try{collect_script_names(file.path(),script_names);script_files[name]=stamp;}catch(const std::exception& e){S4Log("Console GSC name scan: %s",e.what());}
    }
}
void refresh(){
    scan_script_names();
    std::unordered_map<std::uint64_t,Entry> collected=catalog;
    for(const auto& pair:value_cache){auto& entry=collected[pair.first];const auto name=entry.name,description=entry.description;entry=pair.second;if(!name.empty())entry.name=name;if(!description.empty())entry.description=description;entry.available=false;entry.current_known=false;entry.current.clear();}

    auto* readers=reinterpret_cast<volatile LONG*>(address(targets::dvar_readers));
    InterlockedIncrement(readers);
    bool locked=true;const auto release=[&]{if(locked){InterlockedDecrement(readers);locked=false;}};
    try {
        const auto deadline=ms()+30;LONG writer=0;
        while(read(address(targets::dvar_writer),&writer,4)&&writer){if(ms()>deadline){release();return;}SwitchToThread();}
        std::vector<std::uintptr_t> buckets(0x2335);if(!read(address(targets::dvar_buckets),buckets.data(),buckets.size()*8))throw std::runtime_error("Dvar buckets unreadable");
        std::unordered_set<std::uintptr_t> seen;
        for(auto pointer:buckets)while(pointer){
            if(seen.size()>=100000||!seen.insert(pointer).second)break;
            std::array<unsigned char,24> data{};if(!read(pointer,data.data(),data.size()))break;
            std::uint64_t hash=0;std::uintptr_t next=0;std::memcpy(&hash,data.data(),8);std::memcpy(&next,data.data()+8,8);
            if(hash&&data[0x15]<=11){auto& entry=collected[hash];if(entry.name.empty()){const auto named=script_names.find(hash);entry.name=named==script_names.end()?hash_name(hash):named->second;entry.description=named==script_names.end()?"Live engine dvar":"Live dvar discovered from GSC/console names";}entry.hash=hash;entry.available=true;}
            pointer=next;
        }
        release();
    }catch(...){release();throw;}
    default_scan.clear();for(const auto& pair:collected)if(pair.second.available)default_scan.push_back(pair.second.name);
    std::vector<Entry> entries=unhashed_catalog;entries.reserve(collected.size()+512);for(auto& pair:collected)entries.push_back(std::move(pair.second));
    std::uintptr_t command=0;read(address(targets::cmd_head),&command,8);std::unordered_set<std::uintptr_t> seen;
    while(command&&seen.size()<8192&&seen.insert(command).second){std::uintptr_t node[3]{};if(!read(command,node,sizeof(node)))break;auto name=read_string(node[1],128);if(name!="<unreadable>"&&!name.empty())entries.push_back({name,"Native game command",{},{},{},0,true,true});command=node[0];}
    for(const char* name:{"offline","menu","player_name","unlockall","stimboostspeed","dumpweapondef","loadweapondef","auth","lua_reload","lua_dump","rank_popup_test","help","clear","history","dvarinfo","dvarlist","cmdlist","console","cbuf","console_color","console_save","console_reload","lan_status","lan_ping","lan_scan","lan_query","lan_servers","lan_advertise","lan_stopadvertise","lan_join","party_connect","party_status","party_cancel","party_getsessioninfo","party_joinsession","heartbeat"})entries.push_back({name,"VG-CLIENT command",{},{},{},0,true,true});
    std::stable_sort(entries.begin(),entries.end(),[](const auto& a,const auto& b){return lower(a.name)<lower(b.name);});
    auto& m=model();const std::lock_guard<std::mutex> lock(m.mutex);m.entries=std::move(entries);m.dirty=true;
}
void query(std::string name){const auto info=inspect(std::move(name));S4Log("%s = %s | default: %s | %s",info.name.c_str(),current_text(info).c_str(),default_text(info).c_str(),info.domain.c_str());auto& m=model();const std::lock_guard<std::mutex> lock(m.mutex);for(auto& entry:m.entries)if(!entry.command&&entry.hash==info.hash){entry=info;break;}}
}
std::optional<std::string> read_dvar_on_frame(std::string_view name){
    if(!initialized||native_stopping)return {};
    const auto value=inspect(std::string(name));
    if(!value.available||!value.current_known)return {};
    return value.current;
}
void execute_native(std::string_view input){
    if(!initialized)throw std::runtime_error("Native command buffer not ready");
    auto text=translate(input,[&](std::string_view name){
        // The engine resolves commands before dvars with the same spelling.
        {auto& m=model();const std::lock_guard<std::mutex> lock(m.mutex);for(const auto& entry:m.entries)if(entry.command&&entry.description=="Native game command"&&lower(entry.name)==lower(name))return false;}
        return find(parse_hash(name)?parse_hash(name):dvar_hash(name))!=0;
    });
    if(text.size()>60000)throw std::runtime_error("Translated command is too long");text+=" \n";
    const auto token=input.substr(0,input.find_first_of(" \t;\r\n"));if(token.size()==input.size() && find(parse_hash(token)?parse_hash(token):dvar_hash(token)))query(std::string(token));
    AppendRequest request{&text};current_request=&request;
    reinterpret_cast<void(*)(void*)>(address(targets::GScr_EndLobby.rva))(nullptr);
    current_request=nullptr;
    if(!request.visited || !request.ok){buffer_trace("append rejected: resolver "+std::string(request.visited?"reached":"not reached")+", before="+std::to_string(request.before)+", after="+std::to_string(request.after));throw std::runtime_error("Native command buffer unavailable/full; command was not appended");}
    const auto id=++sequence;buffer_trace("request "+std::to_string(id)+": appended "+std::to_string(text.size())+" bytes; used "+std::to_string(request.before)+" -> "+std::to_string(request.after));
    if(probes.size()<128)probes.push_back({request.buffer,request.after,id,ms()});
}
void submit(std::string_view text){const auto start=text.find_first_not_of(" \t\r\n");if(start==std::string_view::npos)return;text=text.substr(start,text.find_last_not_of(" \t\r\n")-start+1);if(text.empty())return;if(preferences::command(text))return;if(text.size()>4096)throw std::invalid_argument("Console input exceeds 4096 bytes");auto& m=model();const std::lock_guard<std::mutex> lock(m.mutex);if(m.pending.size()>=128)throw std::runtime_error("Console command queue is full");m.pending.emplace_back(text);if(m.history.empty()||m.history.back()!=text)m.history.emplace_back(text);if(m.history.size()>256)m.history.erase(m.history.begin());}
void log(std::string_view text){model().log(text);}
void apply_pending(){
    const std::lock_guard<std::mutex> runtime_lock(runtime_mutex);
    if(native_stopping)return;
    network::pump();
    poll_buffer();
    if(!initialized && ms()>=next_init){next_init=ms()+1000;try{initialize();}catch(const std::exception& e){static bool reported=false;if(!reported){reported=true;S4Log("Native console waiting: %s",e.what());}}}
    std::vector<std::string> inspections;{auto& m=model();const std::lock_guard<std::mutex> lock(m.mutex);inspections.swap(m.inspections);}
    if(initialized)for(const auto& name:inspections)try{const auto value=inspect(name);auto& m=model();const std::lock_guard<std::mutex> lock(m.mutex);for(auto& item:m.entries)if(!item.command&&item.hash==value.hash){item=value;break;}}catch(const std::exception&){}
    if(!initialized)return; // Keep UI commands queued until the native buffer is ready.
    std::deque<std::string> commands;{auto& m=model();const std::lock_guard<std::mutex> lock(m.mutex);commands.swap(m.pending);}
    for(const auto& line:commands)try {
        collect_identifiers(line,script_names);
        if(preferences::command(line))continue;
        S4Log("]%s",line.c_str());const auto split=line.find_first_of(" \t");const auto verb=lower(line.substr(0,split));const auto arg=split==std::string::npos?std::string{}:line.substr(split+1);
        if(verb=="clear"){auto& m=model();const std::lock_guard<std::mutex> lock(m.mutex);m.output.clear();m.history.clear();++m.reset_input;}
        else if(verb=="console")toggle();
        else if(network::console_command(verb,arg)){}
        else if(verb=="cbuf")execute_native(arg);
        else if(verb=="dvarinfo")query(arg);
        else if(verb=="dvarlist"||verb=="cmdlist"){std::vector<Entry> rows;{auto& m=model();const std::lock_guard<std::mutex> lock(m.mutex);for(const auto& e:m.entries)if(e.command==(verb=="cmdlist")&&lower(e.name).find(lower(arg))!=std::string::npos)rows.push_back(e);}for(const auto& e:rows)S4Log("%s%s",e.name.c_str(),e.available?"":" [not registered]");S4Log("%zu matches",rows.size());}
        else if(verb=="history"){std::vector<std::string> history;{auto& m=model();const std::lock_guard<std::mutex> lock(m.mutex);history=m.history;}for(const auto& item:history)S4Log("%s",item.c_str());}
        else {
            if(local_command(verb))ExecuteClientCommandOnFrame(line);
            else execute_native(line);
        }
    }catch(const std::exception& e){S4Log("Console: %s",e.what());}
    if(initialized && ms()>=next_scan){next_scan=ms()+5000;try{refresh();}catch(const std::exception& e){S4Log("Dvar catalog refresh: %s",e.what());}}
    const auto deadline=ms()+2;std::vector<Entry> snapshots;
    for(int i=0;i<32&&!default_scan.empty()&&(i==0||ms()<deadline);++i){auto name=std::move(default_scan.front());default_scan.pop_front();try{snapshots.push_back(inspect(std::move(name)));}catch(const std::exception&){}}
    if(!snapshots.empty()){auto& m=model();const std::lock_guard<std::mutex> lock(m.mutex);for(const auto& value:snapshots)for(auto& entry:m.entries)if(!entry.command&&entry.hash==value.hash){entry=value;break;}}

}
void inspect_entries(const std::vector<std::string>& names){
    const std::lock_guard<std::mutex> runtime_lock(runtime_mutex);if(!initialized||native_stopping)return;
    std::vector<Entry> values;for(const auto& name:names)try{values.push_back(inspect(name));}catch(const std::exception&){}
    auto& m=model();const std::lock_guard<std::mutex> lock(m.mutex);
    for(const auto& value:values)for(auto& item:m.entries)if(!item.command&&item.hash==value.hash){item=value;break;}
}
void shutdown_native(){native_stopping=true;const std::lock_guard<std::mutex> lock(runtime_mutex);if(initialized){const auto target=reinterpret_cast<void*>(address(targets::Cbuf_append_tail.rva));MH_DisableHook(target);initialized=false;}/* bridge retained with pinned module for in-flight native callbacks */}
}
