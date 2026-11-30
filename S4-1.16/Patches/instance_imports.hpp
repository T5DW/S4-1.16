#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>
namespace patches::dual_instance::imports {
inline constexpr std::array<const char*,4> names{"CreateFileA","CreateFileW","DeleteFileA","DeleteFileW"};
struct slot {std::uintptr_t address=0,original=0;std::size_t api=0;};
struct plan {std::vector<slot> slots;std::string error;};
template<typename Read> plan find(std::uintptr_t base,const Read& read){
    plan result;
    const auto fail=[&](const char* text){result.slots.clear();result.error=text;return result;};
    if(!base||base>std::numeric_limits<std::uintptr_t>::max()-0x100000)return fail("Invalid executable base");
    std::uint16_t dos=0;std::uint32_t pe=0,signature=0;
    if(!read(base,&dos,2)||dos!=0x5a4d||!read(base+0x3c,&pe,4)||pe>0x100000||!read(base+pe,&signature,4)||signature!=0x4550)return fail("Invalid executable headers");
    std::uint16_t machine=0,optional_size=0,magic=0;
    if(!read(base+pe+4,&machine,2)||machine!=0x8664||!read(base+pe+20,&optional_size,2)||optional_size<128||!read(base+pe+24,&magic,2)||magic!=0x20b)return fail("Executable must use PE64 imports");
    std::uint32_t image=0,directories=0,import_rva=0,import_size=0;
    if(!read(base+pe+24+56,&image,4)||image<4096||image>0x7fffffff||base>std::numeric_limits<std::uintptr_t>::max()-image||pe+24u+optional_size>image)return fail("Invalid executable image size");
    const auto relative=[&](std::uint64_t rva,void* output,std::size_t size){return rva<=image&&size<=image-rva&&read(base+static_cast<std::uintptr_t>(rva),output,size);};
    if(!relative(pe+24+108,&directories,4)||directories<2||!relative(pe+24+120,&import_rva,4)||!relative(pe+24+124,&import_size,4)||import_size<20||import_rva>image||import_size>image-import_rva)return fail("Executable import directory unavailable");
    for(std::size_t d=0;d<import_size/20&&d<512;++d){
        std::array<std::uint32_t,5> descriptor{};if(!relative(static_cast<std::uint64_t>(import_rva)+d*20,descriptor.data(),20))return fail("Import descriptor is unreadable");
        const auto original=descriptor[0],first=descriptor[4];if(!original&&!first&&!descriptor[3])break;
        if(!original||!first)continue;
        for(std::size_t i=0;i<32768;++i){
            std::uint64_t symbol=0;if(!relative(static_cast<std::uint64_t>(original)+i*8,&symbol,8))return fail("Import name table is unreadable");if(!symbol)break;if(symbol&(std::uint64_t{1}<<63))continue;
            if(symbol>image||image-symbol<3)return fail("Import symbol is outside executable");
            std::string name;bool complete=false;
            for(std::size_t j=0;j<64;++j){char c=0;if(!relative(symbol+2+j,&c,1))return fail("Import name is unreadable");if(!c){complete=true;break;}name+=c;}
            if(!complete)continue;
            for(std::size_t api=0;api<names.size();++api)if(name==names[api]){
                std::uint64_t current=0;const auto rva=static_cast<std::uint64_t>(first)+i*8;
                if(!relative(rva,&current,8)||!current)return fail("File API import pointer is unreadable");
                const auto address=base+static_cast<std::uintptr_t>(rva);
                bool duplicate=false;for(const auto& old:result.slots)if(old.address==address)duplicate=true;
                if(!duplicate)result.slots.push_back({address,static_cast<std::uintptr_t>(current),api});
                if(result.slots.size()>256)return fail("Too many file API import entries");
            }
        }
    }
    bool creates=false;for(const auto& item:result.slots)if(item.api<2)creates=true;
    if(!creates)return fail("Main executable has no named CreateFileA/CreateFileW imports");
    return result;
}
}
