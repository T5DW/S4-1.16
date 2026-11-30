#include "../../common.hpp"
#include "dump.hpp"
#include "dump_store.hpp"
#include "dump_capture.hpp"
#include "lua_vm.hpp"
#include "../logger.hpp"
#include "lua_dump.hpp"
#include <chrono>
#include <fstream>
namespace lua::dump {
namespace {
std::atomic<int> requested{0},watch_mode{0};
std::atomic<bool> busy{false};
std::atomic<unsigned> serial{0};
std::mutex worker_mutex,watch_mutex;
std::thread& writer_thread(){static auto* value=new std::thread;return *value;}
std::unique_ptr<Capture> capture;
thread_local Collection* collecting=nullptr;
constexpr const char* modes[]={"none","all","xp","popups","menus","playlists","ranks","weapon_banner"};
std::filesystem::path new_directory(){
    const auto stamp=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    return std::filesystem::current_path()/"vg-assets"/"dumps"/"lua"/(std::to_string(stamp)+"-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(++serial));
}
void save(Collection collection,const std::filesystem::path& directory){
    const std::lock_guard<std::mutex> lock(worker_mutex);if(writer_thread().joinable())writer_thread().join();
    writer_thread()=std::thread([directory,collection=std::move(collection)]{
        try{
            const auto result=write_collection(directory,collection);
            if(!result.errors.empty()){std::ofstream errors(directory/"write-errors.txt",std::ios::binary);for(const auto& error:result.errors){errors<<error<<'\n';S4Log("Lua dump: %s",error.c_str());}}
            S4Log("Lua dump saved: %s (%zu files, %zu bytes, %zu rejected, %zu write errors)",directory.u8string().c_str(),result.written,collection.bytes,collection.rejected,result.errors.size());
        }catch(const std::exception& e){S4Log("Lua dump write failed: %s",e.what());}
        busy.store(false,std::memory_order_release);
    });
}
int write_bridge(lua_State* state){
    try{if(!collecting||vm::get_stack_size(state)!=2)throw std::runtime_error("Dump writer is inactive");vm::push_boolean(state,collecting->add(vm::get_std_string(state,1),vm::get_std_string(state,2)));}
    catch(const std::exception&){vm::push_boolean(state,false);}return 1;
}
int mode_id(std::string_view mode){for(int i=1;i<=7;++i)if(mode==modes[i])return i;return 0;}
}
bool pending()noexcept{return requested.load(std::memory_order_acquire)!=0;}
void request(std::string_view mode){
    if(mode=="status"){
        const int watching=watch_mode.load();S4Log("Lua dump: %s%s",watching?"watching ":pending()?"queued for a safe UI Lua call":busy.load()?"collecting/writing":"idle",watching?modes[watching]:"");return;
    }
    if(mode=="cancel"){
        const auto old=requested.exchange(0);bool watched=false;
        {const std::lock_guard<std::mutex> lock(watch_mutex);watched=watch_mode.exchange(0)!=0;if(watched)capture.reset();}
        if(old||watched)busy=false;S4Log("Lua dump: %s",old||watched?"queued/watch request cancelled":"active writing completes, or no request is pending");return;
    }
    if(mode=="stop"){
        Collection collection;
        {const std::lock_guard<std::mutex> lock(watch_mutex);if(!watch_mode.exchange(0)||!capture){S4Log("Lua dump: no loader watch is active");return;}collection=capture->finish();capture.reset();}
        try{save(std::move(collection),new_directory());}catch(...){busy=false;throw;}return;
    }
    if(!valid_mode(mode))throw std::invalid_argument("Usage: lua_dump [all|xp|ranks|weapon_banner|popups|menus|playlists|watch [category]|stop|status|cancel]");
    bool expected=false;if(!busy.compare_exchange_strong(expected,true)){S4Log("Lua dump: a request is active; use lua_dump status, stop or cancel");return;}
    if(mode=="watch"||mode.substr(0,6)=="watch "){
        const auto category=mode=="watch"?std::string_view("all"):mode.substr(6);const int id=mode_id(category);
        try{const std::lock_guard<std::mutex> lock(watch_mutex);capture=std::make_unique<Capture>();watch_mode=id;}
        catch(...){busy=false;throw;}
        S4Log("Lua dump: watching %s loader chunks; visit the relevant screens, then lua_dump stop",modes[id]);return;
    }
    const int id=mode_id(mode);if(!id){busy=false;return;}requested.store(id,std::memory_order_release);S4Log("Lua dump: %s queued for the next initialized UI Lua call",modes[id]);
}
void observe_chunk(const char* name,const char* data,std::size_t size,int status)noexcept{
    if(!watch_mode.load(std::memory_order_relaxed)||!name||!data||!size||size>max_file_size)return;
    try{
        std::size_t length=0;while(length<1024&&name[length])++length;if(length==1024)return;
        const std::lock_guard<std::mutex> lock(watch_mutex);const int id=watch_mode.load();
        if(id&&capture)capture->observe(modes[id],std::string_view(name,length),std::string_view(data,size),status);
    }catch(...){}
}
void run_on_ui(lua_State* state){
    const int mode=requested.exchange(0);if(!mode)return;
    try{
        Collection collection;const auto directory=new_directory();const int top=vm::get_stack_size(state);
        vm::push_global(state,"S4ClientDumpWrite",write_bridge);vm::set_stack_size(state,top);collecting=&collection;vm::RunResult result;
        try{result=vm::run_script(state,std::string("local dumpCategory = \"")+modes[mode]+"\"\n"+assets::DumpRuntime,"@S4-Client/lua_dump.lua");}
        catch(...){collecting=nullptr;vm::set_stack_size(state,top);throw;}
        collecting=nullptr;vm::set_stack_size(state,top);
        collection.add("runtime-status.txt",std::string("script_status=")+std::to_string(result.status)+"\nerror="+result.error+"\nqueued_files="+std::to_string(collection.files.size())+"\nrejected_files="+std::to_string(collection.rejected)+"\nbytes="+std::to_string(collection.bytes)+"\n");
        if(result.status)S4Log("Lua dump collection error: %s",result.error.c_str());save(std::move(collection),directory);
    }catch(const std::exception& e){collecting=nullptr;busy=false;S4Log("Lua dump failed: %s",e.what());}
}
void shutdown(){
    requested=0;{const std::lock_guard<std::mutex> lock(watch_mutex);watch_mode=0;capture.reset();}
    const std::lock_guard<std::mutex> lock(worker_mutex);if(writer_thread().joinable())writer_thread().join();busy=false;
}
}
