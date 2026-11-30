#include "../common.hpp"
#include "stimboost.hpp"
#include "logger.hpp"
#include "offsets.hpp"
#include <chrono>
#include <filesystem>

namespace stimboost {
namespace {
std::mutex mutex;
std::optional<float> pending;
void* dvar=nullptr;
float applied=1.5f;
std::chrono::steady_clock::time_point next_probe{};
constexpr std::uint64_t name_hash() {
    std::uint64_t h=0xE3EAD09E517AE525ULL;
    for(char c:std::string_view("timboostspeed"))h=(h^static_cast<unsigned char>(c))*0x10000000233ULL;
    return h;
}
void verify(std::uintptr_t address,const unsigned char* expected,std::size_t size) {
    MEMORY_BASIC_INFORMATION info{};
    if(!VirtualQuery(reinterpret_cast<void*>(address),&info,sizeof(info)) || info.State!=MEM_COMMIT ||
       (info.Protect&(PAGE_NOACCESS|PAGE_GUARD)) || address<reinterpret_cast<std::uintptr_t>(info.BaseAddress) ||
       size>info.RegionSize || address-reinterpret_cast<std::uintptr_t>(info.BaseAddress)>info.RegionSize-size ||
       std::memcmp(reinterpret_cast<void*>(address),expected,size))
        throw std::runtime_error("stimboostspeed native dvar target differs from verified dump");
}
void* register_native(std::uint64_t hash,float value,float minimum,float maximum,unsigned flags,const char* description) {
    const auto address=s4::offsets::Resolve(s4::offsets::Dvar_RegisterFloat);
    static constexpr unsigned char prefix[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x18,0x48,0x89,0x74,0x24,0x20};
    verify(address,prefix,sizeof(prefix));
    return reinterpret_cast<void*(*)(std::uint64_t,float,float,float,unsigned,const char*)>(address)(hash,value,minimum,maximum,flags,description);
}
void set_native(void* variable,float value,int source) {
    const auto address=s4::offsets::Resolve(s4::offsets::Dvar_SetFloat_Internal);
    static constexpr unsigned char prefix[]={0x40,0x53,0x55,0x56,0x57,0x41,0x56,0x48,0x81,0xEC,0x80,0,0,0,0x48,0x8B};
    verify(address,prefix,sizeof(prefix));
    reinterpret_cast<void(*)(void*,float,int)>(address)(variable,value,source);
}
struct Native {
    decltype(&register_native) register_float=&register_native;
    decltype(&set_native) set_float=&set_native;
} native;
void ensure_registered() {
    if(dvar)return;
    auto* result=native.register_float(name_hash(),1.5f,1.1f,3.0f,0,"Cheatmatch stim movement multiplier");
    MEMORY_BASIC_INFORMATION info{};
    const auto pointer=reinterpret_cast<std::uintptr_t>(result);
    if(!result || !VirtualQuery(result,&info,sizeof(info)) || info.State!=MEM_COMMIT ||
       (info.Protect&(PAGE_NOACCESS|PAGE_GUARD)) || pointer<reinterpret_cast<std::uintptr_t>(info.BaseAddress) ||
       0x16>info.RegionSize || pointer-reinterpret_cast<std::uintptr_t>(info.BaseAddress)>info.RegionSize-0x16 ||
       *reinterpret_cast<const unsigned char*>(pointer+0x15)!=1)
        throw std::runtime_error("stimboostspeed registration did not return a readable float dvar");
    dvar=result;S4Log("stimboostspeed registered: default=1.5, range=1.1..3.0; Cheatmatch detected");
}
}
bool available() {
    std::error_code error;
    return std::filesystem::is_regular_file("vg-assets/gsc/cheatmatch.gscbin",error);
}
void request(float value) {
    if(!valid(value))throw std::invalid_argument("stimboostspeed must be between 1.1 and 3.0");
    if(!available())throw std::runtime_error("stimboostspeed unavailable: vg-assets/gsc/cheatmatch.gscbin is missing");
    const std::lock_guard<std::mutex> lock(mutex);pending=value;next_probe={};
    S4Log("stimboostspeed %.3g queued for the game frame",static_cast<double>(value));
}
void status() {
    if(!available())throw std::runtime_error("stimboostspeed unavailable: vg-assets/gsc/cheatmatch.gscbin is missing");
    const std::lock_guard<std::mutex> lock(mutex);
    S4Log("stimboostspeed %.3g (range 1.1..3.0)%s",static_cast<double>(pending.value_or(applied)),pending?" [pending]":"");
}
void apply_pending() {
    const std::lock_guard<std::mutex> lock(mutex);
    const auto now=std::chrono::steady_clock::now();
    if((!pending && dvar) || now<next_probe)return;
    next_probe=now+std::chrono::seconds(1);
    if(!available()) {
        if(pending){pending.reset();S4Log("stimboostspeed canceled: cheatmatch.gscbin is missing");}
        return;
    }
    try {
        ensure_registered();if(!pending)return;
        native.set_float(dvar,*pending,0);
        applied=*pending;pending.reset();S4Log("stimboostspeed %.3g applied",static_cast<double>(applied));
    } catch(const std::exception& e){S4Log("stimboostspeed deferred: %s",e.what());}
}
void clear_pending(){const std::lock_guard<std::mutex> lock(mutex);pending.reset();}
}
