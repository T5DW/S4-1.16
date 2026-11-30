#pragma once
namespace overlay {
// Share one edge latch across raw, legacy and physical polling input.
class ToggleKeys {
    bool down[3]{};
public:
    bool event(unsigned key,bool pressed,bool& change){
        const int index=key==0xC0?0:key==0x2D?1:key==0x24?2:-1;
        change=false;if(index<0)return false;change=pressed&&!down[index];down[index]=pressed;return true;
    }
    void reset(){for(auto& value:down)value=false;}
};
inline unsigned normalize_console_key(unsigned key,unsigned scan){return (scan&0xFF)==0x29?0xC0:key;}
}
