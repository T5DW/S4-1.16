#include "../../common.hpp"
#include "files.hpp"
#include "loader.hpp"
#include "targets.hpp"
#include "../logger.hpp"
#include "../stimboost.hpp"
#include "../offsets.hpp"
#include "../platform_detour.hpp"
#include <cstddef>

namespace gsc {
namespace {
struct ScriptFile {
    const char* name;
    std::uint64_t name_metadata;
    std::int32_t compressed_length, source_length, bytecode_length;
    std::uint32_t padding;
    const char* compressed;
    unsigned char* bytecode;
};
static_assert(offsetof(ScriptFile,compressed_length)==0x10);
static_assert(offsetof(ScriptFile,compressed)==0x20 && sizeof(ScriptFile)==0x30);
struct Block { unsigned char* data; std::uint64_t size; };
struct Blocks { Block blocks[11]; };
static_assert(sizeof(Block)==0x10 && sizeof(Blocks)==0xB0);
struct Payload { Binary binary; ScriptFile asset{}; };
struct Entry { std::string name; std::uint32_t main=0, init=0; };
constexpr std::size_t arena_size=1024*1024;
struct API {
    void* (*server)()=nullptr;
    bool (*frontend)()=nullptr;
    std::size_t (*load_script)(void*,const char*)=nullptr;
    std::size_t (*function)(void*,const char*,std::uint32_t)=nullptr;
    std::uint32_t (*exec)(void*,int,std::uint32_t)=nullptr;
    void (*free_thread)(void*,std::uint32_t)=nullptr;
    void (*process_file)(void*,ScriptFile*)=nullptr;
} api;
s4::hooks::Detour alloc_hook, alloc_internal_hook, process_hook, begin_hook, end_hook, spawn_hook, mp_shutdown_hook, sp_shutdown_hook;
std::mutex lifecycle_mutex;
std::shared_ptr<const Catalog> catalog=std::make_shared<const Catalog>();
std::map<std::string,std::unique_ptr<Payload>> loaded;
std::vector<Entry> entries;
std::atomic<unsigned char*> arena{nullptr};
std::size_t used=0;
void* active_context=nullptr;
bool installed=false, reserve_extended=false, cycle_ready=false, executed=false;
thread_local bool inside_outer_alloc=false;
std::uint64_t generation=0;

void rescan() {
    const auto root=std::filesystem::absolute("vg-assets/gsc");
    auto next=std::make_shared<const Catalog>(scan(root,[](const std::string& line){S4Log("GSC file: %s",line.c_str());}));
    const auto count=next->size();std::atomic_store(&catalog,std::move(next));
    S4Log("GSC: scanned %s; %zu compiled scripts",root.string().c_str(),count);
}
bool reserve_for(const char* name) { return name && key(name)=="code_post_gfx"; }
template<class Native> void extend_block(std::uint64_t* sizes,const char* name,Blocks* blocks,Native native) {
    const bool extend=sizes && blocks && reserve_for(name) &&
        sizes[8]<=std::numeric_limits<std::uint64_t>::max()-arena_size;
    const auto original=extend?sizes[8]:0;
    if(extend) sizes[8]+=arena_size;
    try { native(); }
    catch(...) { if(extend)sizes[8]=original;throw; }
    if(!extend)return;
    sizes[8]=original;
    if(!blocks->blocks[8].data || blocks->blocks[8].size<original+arena_size) {
        S4Log("GSC: native allocation did not supply custom script memory; autoload disabled");return;
    }
    arena.store(blocks->blocks[8].data+original);
    S4Log("GSC: reserved %zu bytes of native script memory before match loading",arena_size);
}
void allocate(std::uint64_t* sizes,const char* name,void* zone,Blocks* blocks) {
    const bool previous=inside_outer_alloc;inside_outer_alloc=true;
    struct Reset {bool previous;~Reset(){inside_outer_alloc=previous;}} reset{previous};
    extend_block(sizes,name,blocks,[&]{
        reinterpret_cast<void(*)(std::uint64_t*,const char*,void*,Blocks*)>(alloc_hook.original())(sizes,name,zone,blocks);
    });
}
void allocate_internal(std::uint64_t* sizes,const char* name,void* zone,Blocks* blocks,int type) {
    const auto native=[&]{reinterpret_cast<void(*)(std::uint64_t*,const char*,void*,Blocks*,int)>(
        alloc_internal_hook.original())(sizes,name,zone,blocks,type);};
    if(!inside_outer_alloc && type==1)extend_block(sizes,name,blocks,native);else native();
}
Payload* payload(const std::string& name) {
    const auto normalized=key(name);
    const auto existing=loaded.find(normalized);if(existing!=loaded.end())return existing->second.get();
    auto snapshot=std::atomic_load(&catalog);auto it=snapshot->find(normalized);
    if(it==snapshot->end())return nullptr;
    auto* memory=arena.load();if(!memory || !cycle_ready)return nullptr;
    const auto size=it->second->bytecode.size();
    const auto aligned=(used+15)&~std::size_t(15);
    if(aligned>arena_size || size>=arena_size-aligned)
        throw std::runtime_error("custom GSC bytecode exceeds 1 MiB native script arena");
    auto result=std::make_unique<Payload>();result->binary=*it->second;
    auto& b=result->binary;auto& a=result->asset;
    auto* code=memory+aligned;
    std::memcpy(code,b.bytecode.data(),size);code[size]=0;
    a.name=b.name.c_str();a.compressed_length=static_cast<std::int32_t>(b.compressed.size());
    a.source_length=b.source_length;a.bytecode_length=static_cast<std::int32_t>(size);
    a.compressed=b.compressed.data();a.bytecode=code;
    auto* pointer=result.get();loaded.emplace(normalized,std::move(result));used=aligned+size+1;
    return pointer;
}
void process(void* context,const char* name) {
    if(context==active_context && cycle_ready && name && !api.frontend()) {
        Payload* custom=nullptr;
        try { custom=payload(name); }
        catch(const std::exception& e){S4Log("GSC: cannot prepare %s: %s",name,e.what());}
        if(custom) {
            S4Log("GSC: processing custom script %s before match",name);
            api.process_file(context,&custom->asset);return;
        }
    }
    reinterpret_cast<void(*)(void*,const char*)>(process_hook.original())(context,name);
}
void begin(void* context,unsigned char mode,std::uint32_t third) {
    reinterpret_cast<void(*)(void*,unsigned char,std::uint32_t)>(begin_hook.original())(context,mode,third);
    if(context!=api.server() || api.frontend())return;
    active_context=context;cycle_ready=false;executed=false;entries.clear();loaded.clear();used=0;++generation;
    try { rescan(); }
    catch(const std::exception& e){S4Log("GSC: pre-match scan failed: %s",e.what());return;}
    auto snapshot=std::atomic_load(&catalog);
    if(snapshot->empty()){S4Log("GSC: no .gscbin files found for this match");return;}
    auto* memory=arena.load();
    if(!memory){S4Log("GSC: custom script memory was not reserved; restart the game with this DLL installed");return;}
    // Scr_GetFunctionHandle requires bytecode to reside in this native program range.
    std::uintptr_t program_base=0;std::uint32_t program_size=0;
    std::memcpy(&program_base,static_cast<unsigned char*>(context)+0x3B48,sizeof(program_base));
    std::memcpy(&program_size,static_cast<unsigned char*>(context)+0x1270,sizeof(program_size));
    const auto address=reinterpret_cast<std::uintptr_t>(memory);
    if(address<program_base || address-program_base>program_size || arena_size>program_size-(address-program_base)) {
        S4Log("GSC: reserved memory is outside the native program range; custom scripts skipped");return;
    }
    cycle_ready=true;
    stimboost::apply_pending();
    S4Log("GSC: pre-match script load #%llu starting (%zu files)",static_cast<unsigned long long>(generation),snapshot->size());
    // Materialize the whole set before native loading can follow dependencies.
    // If the budget is exceeded, do not leave some custom includes unresolved.
    try {
        for(const auto& item:*snapshot)
            if(!payload(item.first))throw std::runtime_error("custom payload unavailable");
    } catch(const std::exception& e) {
        cycle_ready=false;loaded.clear();used=0;
        S4Log("GSC: custom script set skipped before native loading: %s",e.what());return;
    }
    for(const auto& item:*snapshot) {
        const auto& name=item.first;
        S4Log("GSC: requesting %s",name.c_str());
        if(!api.load_script(context,name.c_str())){S4Log("GSC: Scr_LoadScript failed for %s",name.c_str());continue;}
        Entry entry{name,static_cast<std::uint32_t>(api.function(context,name.c_str(),targets::main_token)),
            static_cast<std::uint32_t>(api.function(context,name.c_str(),targets::init_token))};
        S4Log("GSC: loaded %s; main=%u init=%u",name.c_str(),entry.main,entry.init);
        if(!entry.main && !entry.init)
            S4Log("GSC: %s has no main/init entry point; loaded without automatic execution",name.c_str());
        entries.push_back(std::move(entry));
    }
}
void end(void* context) {
    reinterpret_cast<void(*)(void*)>(end_hook.original())(context);
    if(context==active_context)
        S4Log("GSC: native pre-match script loading finished; %zu custom scripts prepared",entries.size());
}
void spawn() {
    auto* context=api.server();
    if(!api.frontend() && cycle_ready && context==active_context && !executed) {
        executed=true;
        const auto run=[&](const Entry& e,std::uint32_t handle,const char* entry) {
            if(!handle)return;
            S4Log("GSC: executing %s::%s before match start",e.name.c_str(),entry);
            const auto thread=api.exec(context,static_cast<int>(handle),0);
            if(thread)api.free_thread(context,thread);
        };
        for(const auto& e:entries)run(e,e.main,"main");
        for(const auto& e:entries)run(e,e.init,"init");
    }
    reinterpret_cast<void(*)()>(spawn_hook.original())();
}
void reset_cycle() {
    cycle_ready=false;executed=false;active_context=nullptr;entries.clear();loaded.clear();used=0;
}
void mp_shutdown(int clear) {
    reinterpret_cast<void(*)(int)>(mp_shutdown_hook.original())(clear);
    if(clear)reset_cycle();
}
void sp_shutdown(int clear,bool dvars) {
    reinterpret_cast<void(*)(int,bool)>(sp_shutdown_hook.original())(clear,dvars);
    if(clear)reset_cycle();
}
void readable(std::uintptr_t address,std::size_t size,bool executable) {
    MEMORY_BASIC_INFORMATION info{};
    if(!VirtualQuery(reinterpret_cast<void*>(address),&info,sizeof(info)) || info.State!=MEM_COMMIT ||
       (info.Protect&(PAGE_GUARD|PAGE_NOACCESS)) ||
       (executable && !(info.Protect&(PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))) ||
       address<reinterpret_cast<std::uintptr_t>(info.BaseAddress) || size>info.RegionSize ||
       address-reinterpret_cast<std::uintptr_t>(info.BaseAddress)>info.RegionSize-size)
        throw std::runtime_error("GSC target memory is not ready");
}
std::uintptr_t checked(const targets::Target& target) {
    const auto address=s4::offsets::Resolve(target.rva);readable(address,target.size,true);
    if(std::memcmp(reinterpret_cast<void*>(address),target.prefix.data(),target.size))
        throw std::runtime_error("GSC hook bytes differ from verified dump");
    return address;
}
void clear_hooks() {
    sp_shutdown_hook.clear();mp_shutdown_hook.clear();spawn_hook.clear();end_hook.clear();begin_hook.clear();process_hook.clear();
    alloc_internal_hook.clear();alloc_hook.clear();
}
}
void install() {
    const std::lock_guard<std::mutex> lock(lifecycle_mutex);if(installed)return;
    // Validate every function before creating any hooks or changing reserve sizes.
    const auto alloc=checked(targets::DB_AllocXZoneMemory),internal=checked(targets::DB_AllocXZoneMemoryInternal);
    const auto proc=checked(targets::ProcessScript),first=checked(targets::Scr_BeginLoadScripts);
    const auto last=checked(targets::Scr_EndLoadScripts),start=checked(targets::G_Spawn_LoadStructs);
    const auto mp=checked(targets::G_MainMP_ShutdownGame),sp=checked(targets::G_MainSP_ShutdownGame);
    api.frontend=reinterpret_cast<decltype(api.frontend)>(checked(targets::Com_FrontEnd_IsInFrontEnd));
    api.server=reinterpret_cast<decltype(api.server)>(checked(targets::ScriptContext_Server));
    api.load_script=reinterpret_cast<decltype(api.load_script)>(checked(targets::Scr_LoadScript));
    api.function=reinterpret_cast<decltype(api.function)>(checked(targets::Scr_GetFunctionHandle));
    api.exec=reinterpret_cast<decltype(api.exec)>(checked(targets::Scr_ExecThread));
    api.free_thread=reinterpret_cast<decltype(api.free_thread)>(checked(targets::Scr_FreeThread));
    api.process_file=reinterpret_cast<decltype(api.process_file)>(checked(targets::ProcessScriptFile));
    auto* reserve=reinterpret_cast<std::size_t*>(s4::offsets::Resolve(targets::reserve_sizes))+1;
    readable(reinterpret_cast<std::uintptr_t>(reserve),sizeof(*reserve),false);
    rescan();
    HMODULE self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(&install),&self))throw std::runtime_error("Could not retain GSC loader module");
    if(!reserve_extended) {
        if(*reserve>std::numeric_limits<std::size_t>::max()-arena_size)throw std::runtime_error("GSC reserve size overflow");
        DWORD protect=0,ignored=0;
        if(!VirtualProtect(reserve,sizeof(*reserve),PAGE_EXECUTE_READWRITE,&protect))throw std::runtime_error("GSC reserve is not writable");
        *reserve+=arena_size;reserve_extended=true;
        if(!VirtualProtect(reserve,sizeof(*reserve),protect,&ignored))throw std::runtime_error("GSC reserve protection restore failed");
    }
    try {
        alloc_hook.create(reinterpret_cast<void*>(alloc),reinterpret_cast<void*>(&allocate));
        alloc_internal_hook.create(reinterpret_cast<void*>(internal),reinterpret_cast<void*>(&allocate_internal));
        process_hook.create(reinterpret_cast<void*>(proc),reinterpret_cast<void*>(&process));
        begin_hook.create(reinterpret_cast<void*>(first),reinterpret_cast<void*>(&begin));
        end_hook.create(reinterpret_cast<void*>(last),reinterpret_cast<void*>(&end));
        spawn_hook.create(reinterpret_cast<void*>(start),reinterpret_cast<void*>(&spawn));
        mp_shutdown_hook.create(reinterpret_cast<void*>(mp),reinterpret_cast<void*>(&mp_shutdown));
        sp_shutdown_hook.create(reinterpret_cast<void*>(sp),reinterpret_cast<void*>(&sp_shutdown));installed=true;
    } catch(...) { clear_hooks();throw; }
    S4Log("GSC: pre-match loader installed; scans vg-assets/gsc and starts main/init during server initialization");
}
bool try_install() noexcept {
    try { install();return true; }
    catch(const std::exception& e) {
        static std::atomic<bool> reported{false};
        if(!reported.exchange(true))S4Log("GSC: waiting for unpacked script functions: %s",e.what());
        return false;
    }
}
void shutdown() {
    const std::lock_guard<std::mutex> lock(lifecycle_mutex);clear_hooks();installed=false;cycle_ready=false;
    // The module and payload storage remain alive for any existing VM references.
}
}
