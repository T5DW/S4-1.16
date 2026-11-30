#pragma once
#include <cstdint>
#include <cstddef>
#include <array>
#include <algorithm>
namespace patches::dual_instance::imports {
struct write_result {bool ok=false;bool rollback_ok=true;const char* stage="";};
struct region_span {std::uintptr_t address;std::size_t size;};
inline std::array<region_span,2> pointer_regions(std::uintptr_t address,std::size_t page_size){
    const auto first=std::min<std::size_t>(sizeof(std::uintptr_t),page_size-address%page_size);
    return {{{address,first},{address+first,sizeof(std::uintptr_t)-first}}};
}
template<typename Read,typename Write>
write_result update_pointer(std::uintptr_t address,std::uintptr_t expected,std::uintptr_t replacement,const Read& read,const Write& write)noexcept{
    std::uintptr_t observed=0;
    if(!read(address,&observed,sizeof(observed)))return {false,true,"reading original import pointer"};
    if(observed!=expected)return {false,true,"checking original import pointer"};
    const auto rollback=[&](){std::uintptr_t restored=0;return write(address,&expected,sizeof(expected))&&read(address,&restored,sizeof(restored))&&restored==expected;};
    if(!write(address,&replacement,sizeof(replacement)))return {false,rollback(),"writing import pointer"};
    if(!read(address,&observed,sizeof(observed))||observed!=replacement)return {false,rollback(),"verifying import pointer"};
    return {true,true,""};
}
}
