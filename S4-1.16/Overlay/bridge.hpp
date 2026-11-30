#pragma once
#include <vector>
#include <cstdint>
#include <cstring>
namespace overlay::bridge {
// Mid-function Windows x64 bridge: preserve flags, volatile GPRs and XMM0..5.
// Entry is at a call-aligned stack position. Callback receives the native RBX.
inline std::vector<unsigned char> make(std::uintptr_t callback,std::uintptr_t normal,std::uintptr_t handled){
    std::vector<unsigned char> out{0x9C,0x50,0x51,0x52,0x41,0x50,0x41,0x51,0x41,0x52,0x41,0x53,0x48,0x81,0xEC,0x80,0,0,0};
    auto imm=[&](std::uintptr_t value){for(int i=0;i<8;++i)out.push_back(static_cast<unsigned char>(value>>(i*8)));};
    auto xmm=[&](bool load,int index){out.insert(out.end(),{0xF3,0x0F,static_cast<unsigned char>(load?0x6F:0x7F),static_cast<unsigned char>(0x44+index*8),0x24,static_cast<unsigned char>(0x20+index*16)});};
    for(int i=0;i<6;++i)xmm(false,i);
    out.insert(out.end(),{0x48,0x89,0xD9,0x48,0xB8});imm(callback);out.insert(out.end(),{0xFF,0xD0,0x84,0xC0,0x0F,0x84});
    const auto branch=out.size();out.resize(out.size()+4);
    auto finish=[&](std::uintptr_t target){
        for(int i=0;i<6;++i)xmm(true,i);
        out.insert(out.end(),{0x48,0x81,0xC4,0x80,0,0,0,0x41,0x5B,0x41,0x5A,0x41,0x59,0x41,0x58,0x5A,0x59,0x58,0x9D,0xFF,0x25,0,0,0,0});imm(target);
    };
    finish(handled);const auto distance=static_cast<std::int32_t>(out.size()-branch-4);std::memcpy(out.data()+branch,&distance,4);finish(normal);return out;
}
}
