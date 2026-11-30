#pragma once
#include <cstdint>
#include <optional>

namespace weapons {
struct FileStamp {
    std::int64_t modified=0;
    std::uintmax_t size=0;
    bool operator==(const FileStamp& other)const{return modified==other.modified && size==other.size;}
    bool operator!=(const FileStamp& other)const{return !(*this==other);}
};
// A stable save is consumed once, including malformed saves. A later save retries.
// Entering another match reapplies an existing file after the settle interval.
class SaveWatcher {
    std::optional<FileStamp> previous;
    bool was_active=false,pending=false;
    std::uint64_t changed_at=0;
public:
    static constexpr std::uint64_t settle_ms=750;
    bool observe(const std::optional<FileStamp>& current,bool active,std::uint64_t now) {
        if(current!=previous){previous=current;pending=current.has_value();changed_at=now;}
        if(active && !was_active && current){pending=true;changed_at=now;}
        was_active=active;
        if(!active || !pending || now-changed_at<settle_ms)return false;
        pending=false;return true;
    }
    void accept(const std::optional<FileStamp>& current,bool active,std::uint64_t now){previous=current;was_active=active;pending=false;changed_at=now;}
    void reset(){*this=SaveWatcher{};}
};
}
