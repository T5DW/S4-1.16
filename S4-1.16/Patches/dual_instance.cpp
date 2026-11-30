#include "../../common.hpp" // main code from s4-mod
#include "instance_path.hpp"
#include "instance_imports.hpp"
#include "instance_pointer.hpp"
#include "../logger.hpp"
#include "../../Loader/component_loader.hpp"
#include <shellapi.h>
#include <tlhelp32.h>
#include <cstdarg>
namespace patches::dual_instance {
namespace {
using create_a=HANDLE(WINAPI*)(LPCSTR,DWORD,DWORD,LPSECURITY_ATTRIBUTES,DWORD,DWORD,HANDLE);
using create_w=HANDLE(WINAPI*)(LPCWSTR,DWORD,DWORD,LPSECURITY_ATTRIBUTES,DWORD,DWORD,HANDLE);
using delete_a=BOOL(WINAPI*)(LPCSTR);
using delete_w=BOOL(WINAPI*)(LPCWSTR);
std::array<void*,4> originals{};
std::vector<imports::slot> active_slots;
std::mutex install_mutex;
bool attempted=false,installed=false;
HANDLE boot_log=INVALID_HANDLE_VALUE;
void trace(const char* format,...)noexcept{
    const DWORD saved=GetLastError();
    char text[768]{};const int prefix=std::snprintf(text,sizeof(text),"[%llu] PID %lu TID %lu ",static_cast<unsigned long long>(GetTickCount64()),GetCurrentProcessId(),GetCurrentThreadId());
    if(prefix>0&&static_cast<std::size_t>(prefix)<sizeof(text)){
        va_list args;va_start(args,format);std::vsnprintf(text+prefix,sizeof(text)-prefix,format,args);va_end(args);
        auto length=std::strlen(text);if(length+2<sizeof(text)){text[length++]='\r';text[length++]='\n';text[length]=0;}
        if(boot_log!=INVALID_HANDLE_VALUE){DWORD written=0;WriteFile(boot_log,text,static_cast<DWORD>(length),&written,nullptr);FlushFileBuffers(boot_log);}
        OutputDebugStringA(text);
    }
    SetLastError(saved);
}
void open_trace()noexcept{
    if(boot_log!=INVALID_HANDLE_VALUE)return;
    const DWORD saved=GetLastError();
    try{
        std::array<wchar_t,32768> module{};const auto length=GetModuleFileNameW(nullptr,module.data(),static_cast<DWORD>(module.size()));
        if(length&&length<module.size()){
            std::wstring folder(module.data(),length);const auto slash=folder.find_last_of(L"\\/");
            if(slash!=std::wstring::npos){folder.resize(slash);folder+=L"\\vg-assets";CreateDirectoryW(folder.c_str(),nullptr);folder+=L"\\logs";CreateDirectoryW(folder.c_str(),nullptr);
                const auto path=folder+L"\\dual-startup-"+std::to_wstring(GetCurrentProcessId())+L".log";
                boot_log=CreateFileW(path.c_str(),FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
            }
        }
    }catch(...){OutputDebugStringA("S4-Client: could not create dual startup trace\n");}
    SetLastError(saved);
}
bool enabled_by_flag(){
    int count=0;auto args=CommandLineToArgvW(GetCommandLineW(),&count);if(!args){trace("CommandLineToArgvW failed, error %lu",GetLastError());return false;}
    bool found=false;for(int i=1;i<count;++i)if(dual_flag(args[i]))found=true;
    LocalFree(args);return found;
}
template<typename Char,typename Function,typename... Args>
auto call_path(const Char* name,Function function,const char* api,Args... args){
    const auto incoming=GetLastError();std::optional<std::basic_string<Char>> path;
    if(name)try{path=redirect_instance_name<Char>(name);}catch(...){}
    SetLastError(incoming);auto result=function(path?path->c_str():name,args...);const auto error=GetLastError();
    if(path)trace("%s redirected __Vanguard to __Vanguard-2; result=0x%llx error=%lu",api,static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(result)),error);
    path.reset();SetLastError(error);return result;
}
template<typename Char,typename Function>
BOOL delete_path(const Char* name,Function function,const char* api){
    const auto incoming=GetLastError();std::optional<std::basic_string<Char>> path;
    if(name)try{path=redirect_instance_name<Char>(name);}catch(...){}
    SetLastError(incoming);const BOOL result=function(path?path->c_str():name);const auto error=GetLastError();
    if(path)trace("%s redirected __Vanguard to __Vanguard-2; result=%d error=%lu",api,result,error);
    path.reset();SetLastError(error);return result;
}
HANDLE WINAPI create_a_stub(LPCSTR n,DWORD a,DWORD s,LPSECURITY_ATTRIBUTES sec,DWORD d,DWORD attr,HANDLE t){return call_path(n,reinterpret_cast<create_a>(originals[0]),"CreateFileA",a,s,sec,d,attr,t);}
HANDLE WINAPI create_w_stub(LPCWSTR n,DWORD a,DWORD s,LPSECURITY_ATTRIBUTES sec,DWORD d,DWORD attr,HANDLE t){return call_path(n,reinterpret_cast<create_w>(originals[1]),"CreateFileW",a,s,sec,d,attr,t);}
BOOL WINAPI delete_a_stub(LPCSTR n){return delete_path(n,reinterpret_cast<delete_a>(originals[2]),"DeleteFileA");}
BOOL WINAPI delete_w_stub(LPCWSTR n){return delete_path(n,reinterpret_cast<delete_w>(originals[3]),"DeleteFileW");}
std::array<void*,4> replacements(){return {reinterpret_cast<void*>(&create_a_stub),reinterpret_cast<void*>(&create_w_stub),reinterpret_cast<void*>(&delete_a_stub),reinterpret_cast<void*>(&delete_w_stub)};}
struct paused_threads {
    struct item {HANDLE handle;bool suspended=false;};
    std::vector<item> threads;
    DWORD error=0;
    const char* stage="";
    ~paused_threads(){resume();for(const auto& thread:threads)CloseHandle(thread.handle);}
    bool capture(){
        HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);
        if(snapshot==INVALID_HANDLE_VALUE){error=GetLastError();stage="thread snapshot";return false;}
        std::vector<DWORD> ids;
        THREADENTRY32 entry{};entry.dwSize=sizeof(entry);
        if(!Thread32First(snapshot,&entry)){error=GetLastError();CloseHandle(snapshot);stage="thread enumeration";return false;}
        do{if(entry.th32OwnerProcessID==GetCurrentProcessId()&&entry.th32ThreadID!=GetCurrentThreadId())ids.push_back(entry.th32ThreadID);entry.dwSize=sizeof(entry);}while(Thread32Next(snapshot,&entry));
        const auto last=GetLastError();CloseHandle(snapshot);
        if(last!=ERROR_NO_MORE_FILES){error=last;stage="thread enumeration";return false;}
        threads.reserve(ids.size());
        for(const auto id:ids){
            HANDLE handle=OpenThread(THREAD_SUSPEND_RESUME|THREAD_GET_CONTEXT|THREAD_QUERY_INFORMATION,FALSE,id);
            if(!handle){if(GetLastError()==ERROR_INVALID_PARAMETER)continue;error=GetLastError();stage="opening a game thread";return false;}
            threads.push_back({handle,false});
        }
        return true;
    }
    bool pause()noexcept{
        for(auto& thread:threads){
            if(SuspendThread(thread.handle)==DWORD(-1)){
                const auto failure=GetLastError();DWORD exit=STILL_ACTIVE;if(GetExitCodeThread(thread.handle,&exit)&&exit!=STILL_ACTIVE)continue;
                error=failure;stage="pausing a game thread";resume();return false;
            }
            thread.suspended=true;
            CONTEXT context{};context.ContextFlags=CONTEXT_CONTROL;
            if(!GetThreadContext(thread.handle,&context)){error=GetLastError();stage="synchronizing a paused thread";resume();return false;}
        }
        return true;
    }
    void resume()noexcept{
        for(auto i=threads.rbegin();i!=threads.rend();++i)if(i->suspended){
            if(ResumeThread(i->handle)!=DWORD(-1))i->suspended=false;
            else{DWORD exit=STILL_ACTIVE;if(GetExitCodeThread(i->handle,&exit)&&exit!=STILL_ACTIVE)i->suspended=false;}
        }
    }
};
struct swap_result {bool ok=false;DWORD error=0;const char* stage="";};
swap_result swap_quiet(const imports::slot& item,void* expected,void* replacement,DWORD page_size)noexcept{
    struct region {std::uintptr_t address;SIZE_T size;DWORD old=0;bool changed=false;};
    const auto spans=imports::pointer_regions(item.address,page_size);
    std::array<region,2> regions{{{spans[0].address,spans[0].size},{spans[1].address,spans[1].size}}};
    swap_result result;
    const auto restore=[&](){bool success=true;for(auto i=regions.rbegin();i!=regions.rend();++i)if(i->changed){DWORD ignored=0;if(!VirtualProtect(reinterpret_cast<void*>(i->address),i->size,i->old,&ignored))success=false;}return success;};
    for(auto& region:regions)if(region.size){
        if(!VirtualProtect(reinterpret_cast<void*>(region.address),region.size,PAGE_READWRITE,&region.old)){result.error=GetLastError();result.stage="making import slot writable";restore();return result;}region.changed=true;
    }
    DWORD access_error=0;
    const auto update=imports::update_pointer(item.address,reinterpret_cast<std::uintptr_t>(expected),reinterpret_cast<std::uintptr_t>(replacement),
        [&](std::uintptr_t address,void* output,std::size_t size){SIZE_T done=0;const bool ok=ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),output,size,&done)&&done==size;if(!ok)access_error=GetLastError();return ok;},
        [&](std::uintptr_t address,const void* input,std::size_t size){SIZE_T done=0;const bool ok=WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),input,size,&done)&&done==size;if(!ok)access_error=GetLastError();return ok;});
    if(!update.ok){result.error=access_error;result.stage=update.rollback_ok?update.stage:"restoring failed import write";restore();return result;}
    if(!restore()){
        result.error=GetLastError();result.stage="restoring import protection";
        for(auto& region:regions)if(region.size){DWORD ignored=0;VirtualProtect(reinterpret_cast<void*>(region.address),region.size,PAGE_READWRITE,&ignored);}
        const auto old=reinterpret_cast<std::uintptr_t>(expected);SIZE_T done=0;
        WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(item.address),&old,sizeof(old),&done);restore();return result;
    }
    result.ok=true;return result;
}
bool change_slots(const std::vector<imports::slot>& slots,bool activate){
    if(slots.empty())return true;
    const auto hooks=replacements();SYSTEM_INFO system{};GetSystemInfo(&system);
    if(!system.dwPageSize){trace("Invalid memory page size; import update refused");return false;}
    paused_threads paused;
    if(!paused.capture()){trace("Import update failed during %s, error=%lu",paused.stage,paused.error);return false;}
    trace("Preparing %zu import updates; pausing %zu existing sibling threads",slots.size(),paused.threads.size());
    if(!paused.pause()){trace("Import update failed during %s, error=%lu",paused.stage,paused.error);return false;}
    std::size_t completed=0;swap_result result{true,0,""};bool rollback_ok=true;
    for(;completed<slots.size();++completed){const auto& item=slots[completed];
        result=swap_quiet(item,activate?reinterpret_cast<void*>(item.original):hooks[item.api],activate?hooks[item.api]:reinterpret_cast<void*>(item.original),system.dwPageSize);
        if(!result.ok)break;
    }
    if(!result.ok){
        for(std::size_t i=completed;i>0;--i){const auto& item=slots[i-1];
            if(!swap_quiet(item,activate?hooks[item.api]:reinterpret_cast<void*>(item.original),activate?reinterpret_cast<void*>(item.original):hooks[item.api],system.dwPageSize).ok)rollback_ok=false;
        }
    }
    paused.resume();
    if(!result.ok){trace("Import update failed at %s during %s, error=%lu; prior updates restored=%s",imports::names[slots[completed].api],result.stage,result.error,rollback_ok?"yes":"no");return false;}
    trace("Import updates completed; sibling threads resumed");return true;
}
void rollback(){if(change_slots(active_slots,false))active_slots.clear();installed=false;}

}
bool install(){
    try{
        const std::lock_guard<std::mutex> lock(install_mutex);
        if(attempted)return installed;attempted=true;open_trace();trace("dual IAT startup build 3: entered preparation before normal logger");
        if(!enabled_by_flag()){trace("-dual absent; file imports unchanged");return false;}
        trace("-dual detected; inspecting main executable imports");
        const auto base=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        const auto plan=imports::find(base,[](std::uintptr_t address,void* output,std::size_t size){SIZE_T read=0;return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),output,size,&read)&&read==size;});
        if(!plan.error.empty()){trace("Import inspection failed: %s",plan.error.c_str());return false;}
        for(const auto& item:plan.slots){
            if(item.address%alignof(void*)!=0)trace("Unaligned %s import slot detected; paused-thread update will be used",imports::names[item.api]);
            const auto original=reinterpret_cast<void*>(item.original);
            MEMORY_BASIC_INFORMATION info{};
            if(!VirtualQuery(original,&info,sizeof(info))||info.State!=MEM_COMMIT||(info.Protect&(PAGE_NOACCESS|PAGE_GUARD))||!(info.Protect&(PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))){trace("Original %s import is not executable; activation refused",imports::names[item.api]);return false;}
            if(originals[item.api]&&originals[item.api]!=original){trace("Conflicting originals for %s; activation refused",imports::names[item.api]);return false;}
            originals[item.api]=original;
        }
        HMODULE self=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,reinterpret_cast<LPCWSTR>(&install),&self)){trace("Could not retain client module, error %lu",GetLastError());return false;}
        auto candidate_slots=plan.slots;
        if(!change_slots(candidate_slots,true))return false;
        active_slots.swap(candidate_slots);
        installed=true;trace("ACTIVE: %zu executable import slots redirected",active_slots.size());return true;
    }catch(const std::exception& e){trace("Dual startup exception: %s",e.what());rollback();return false;}
    catch(...){trace("Unknown dual startup exception");rollback();return false;}
}
void shutdown(){const std::lock_guard<std::mutex> lock(install_mutex);rollback();}
struct component final:client_component{
    void post_start()override{const bool active=install();S4Log("Dual instance: %s; startup traces are vg-assets/logs/dual-startup-<PID>.log",active?"main-executable file redirection active":"redirection inactive (normal launch or see startup trace)");}
    void pre_destroy()override{shutdown();}
};
}
REGISTER_COMPONENT(patches::dual_instance::component)
extern "C" void S4ClientPrepareInstance(){patches::dual_instance::install();}
