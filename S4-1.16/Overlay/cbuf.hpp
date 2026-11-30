#pragma once
#include <cstdint>
#include <string>
#include <limits>
namespace overlay::cbuf {
template<class Read,class Write> bool append(std::uintptr_t buffer,const std::string& text,Read read,Write write){
    if(!buffer || buffer>UINTPTR_MAX-0x10008)return false;
    std::int32_t cap=0,size=0;
    if(!read(buffer+0x10000,&cap,4)||!read(buffer+0x10004,&size,4)||cap<=0||cap>65536||size<0||size>=cap||text.size()>=static_cast<std::size_t>(cap-size))return false;
    if(!write(buffer+static_cast<std::size_t>(size),text.c_str(),text.size()+1))return false;
    size+=static_cast<std::int32_t>(text.size());return write(buffer+0x10004,&size,4);
}
}
