#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <sstream>
#include <iomanip>
#include <stdexcept>
#include <cstring>
#include <set>
#include <array>

namespace weapons::snapshot {
constexpr std::uint32_t asset_type=45,complete_size=0x278,definition_size=0x16F0;
struct Pool { std::uintptr_t entries,free_head; std::uint32_t count,element_size; };
static_assert(sizeof(Pool)==24);
struct ReloadRecord { std::size_t member=0;std::uintptr_t package=0,timers=0;std::array<std::uint16_t,4> values{}; };
struct Record { std::uintptr_t complete_address=0,definition_address=0; std::string name; std::vector<unsigned char> complete,definition;std::vector<ReloadRecord> reload; };
inline std::string hex(const std::vector<unsigned char>& bytes) {
    static constexpr char digits[]="0123456789abcdef";std::string result;result.reserve(bytes.size()*2);
    for(auto c:bytes){result.push_back(digits[c>>4]);result.push_back(digits[c&15]);}return result;
}
inline bool weapon_name_char(unsigned char c) {
    return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='/'||c=='\\'||c=='-'||c=='.';
}
template<class Read> std::vector<Record> collect(const Pool& pool,Read read) {
    if(pool.element_size!=complete_size || pool.count>16384 || !pool.entries)
        throw std::runtime_error("Vanguard weapon pool layout/count is not valid");
    std::vector<Record> result;
    std::set<std::string> seen;
    for(std::uint32_t i=0;i<pool.count;++i) {
        if(pool.entries>UINTPTR_MAX-std::uintptr_t(i)*pool.element_size)break;
        const auto address=pool.entries+std::uintptr_t(i)*pool.element_size;
        Record record;record.complete.resize(complete_size);record.definition.resize(definition_size);
        if(!read(address,record.complete.data(),record.complete.size()))continue;
        std::uintptr_t name=0,definition=0;
        std::memcpy(&name,record.complete.data(),sizeof(name));std::memcpy(&definition,record.complete.data()+8,sizeof(definition));
        bool terminated=false;
        for(unsigned x=0;x<256 && name && name<=UINTPTR_MAX-x;++x) {
            unsigned char c=0;if(!read(name+x,&c,1))break;
            if(!c){terminated=true;break;}
            if(!weapon_name_char(c))break;
            record.name.push_back(static_cast<char>(c));
        }
        if(!terminated || record.name.size()<3 || !definition || !read(definition,record.definition.data(),record.definition.size()))continue;
        record.complete_address=address;record.definition_address=definition;
        if(!seen.insert(record.name).second)continue;
        result.push_back(std::move(record));
    }
    return result;
}
inline std::string json(const std::vector<Record>& records) {
    std::ostringstream out;
    out<<"{\n  \"format\": \"vg-weapon-snapshot-v1\",\n  \"namedFieldsVerified\": false,\n"
          "  \"note\": \"Read-only raw snapshot. Named IW8 fields are not mapped to Vanguard.\",\n"
          "  \"weapons\": {\n";
    bool first=true;
    for(const auto& r:records) {
        if(!first)out<<",\n";
        first=false;
        std::string name;for(char c:r.name){if(c=='\\')name+="\\\\";else name+=c;}
        out<<"    \""<<name<<"\": {\"completeDefSize\": "<<complete_size<<", \"weaponDefSize\": "<<definition_size
           <<", \"rawCompleteDefHex\": \""<<hex(r.complete)<<"\", \"rawWeaponDefHex\": \""<<hex(r.definition)<<"\"}";
    }
    out<<"\n  }\n}\n";return out.str();
}
}
