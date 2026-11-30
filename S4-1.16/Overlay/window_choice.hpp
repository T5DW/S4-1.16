#pragma once
#include <cstdint>
namespace overlay {
struct WindowCandidate {
    std::uintptr_t handle=0;
    bool same_process=false,console=false,visible=false,foreground=false;
    int width=0,height=0;
};
// Owned top-level windows are valid game windows; ownership is not a rejection.
inline bool better_window(const WindowCandidate& candidate,const WindowCandidate& current){
    if(!candidate.handle||!candidate.same_process||candidate.console||!candidate.visible||candidate.width<32||candidate.height<32)return false;
    if(!current.handle)return true;
    if(candidate.foreground!=current.foreground)return candidate.foreground;
    return static_cast<std::int64_t>(candidate.width)*candidate.height>static_cast<std::int64_t>(current.width)*current.height;
}
}
