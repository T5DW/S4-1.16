#pragma once
#include "snapshot.hpp"
#include "../../../ThirdParty/nlohmann/json.hpp"
#include <map>
#include <array>
#include <cmath>
#include <algorithm>

namespace weapons::edit {
using Json=nlohmann::json;
inline constexpr std::size_t damage_base=0xC0, damage_stride=0x28;
inline constexpr std::size_t fire_time=0x150, akimbo_fire_time=0x158;
inline constexpr std::array<const char*,5> damage_names{"minDamage","mid1Damage","mid2Damage","mid3Damage","damage"};
struct RecoilField { const char* name;std::size_t offset; };
inline constexpr std::array<RecoilField,20> recoil_fields{{
    {"adsGunKickPitchMin",0x8C0},{"adsGunKickPitchMax",0x8C4},{"adsGunKickYawMin",0x8C8},{"adsGunKickYawMax",0x8CC},{"adsGunKickMagMin",0x8D0},
    {"adsViewKickPitchMin",0x8E4},{"adsViewKickPitchMax",0x8E8},{"adsViewKickYawMin",0x8EC},{"adsViewKickYawMax",0x8F0},{"adsViewKickMagMin",0x8F4},
    {"hipGunKickPitchMin",0x91C},{"hipGunKickPitchMax",0x920},{"hipGunKickYawMin",0x924},{"hipGunKickYawMax",0x928},{"hipGunKickMagMin",0x92C},
    {"hipViewKickPitchMin",0x940},{"hipViewKickPitchMax",0x944},{"hipViewKickYawMin",0x948},{"hipViewKickYawMax",0x94C},{"hipViewKickMagMin",0x950}
}};
inline constexpr std::array<std::size_t,4> reload_offsets{0x4A,0x50,0x4C,0x52};
inline constexpr std::array<const char*,4> reload_names{"reloadTime","reloadEmptyTime","fastReloadTime","fastReloadEmptyTime"};
inline constexpr std::array<std::size_t,3> package_members{0x90,0x98,0xA0};
inline constexpr std::array<const char*,3> package_names{"default","rightHanded","leftHanded"};
inline constexpr const char* format="vg-weapon-edit-v3";
inline constexpr const char* field_map="vanguard-reload-recoil-v2";
inline std::int32_t get(const snapshot::Record& record,std::size_t offset) {
    if(offset>record.definition.size() || sizeof(std::int32_t)>record.definition.size()-offset)
        throw std::runtime_error("WeaponDef field exceeds definition size");
    std::int32_t value=0;std::memcpy(&value,record.definition.data()+offset,sizeof(value));return value;
}
inline float get_float(const snapshot::Record& record,std::size_t offset){const auto bits=get(record,offset);float value;std::memcpy(&value,&bits,4);return value;}
template<class Read> void collect_reload(std::vector<snapshot::Record>& records,Read read){
    for(auto& r:records){
        r.reload.clear();
        for(const auto member:package_members){
            snapshot::ReloadRecord entry;entry.member=member;
            if(member+8>r.definition.size())continue;
            std::memcpy(&entry.package,r.definition.data()+member,8);
            if(!entry.package || entry.package>UINTPTR_MAX-0x18 || !read(entry.package+0x10,&entry.timers,8) ||
               !entry.timers || entry.timers>UINTPTR_MAX-0x222)continue;
            std::array<unsigned char,0x222> bytes{};if(!read(entry.timers,bytes.data(),bytes.size()))continue;
            for(std::size_t i=0;i<reload_offsets.size();++i)std::memcpy(&entry.values[i],bytes.data()+reload_offsets[i],2);
            r.reload.push_back(entry);
        }
    }
}
inline bool plausible(const snapshot::Record& r) {
    if(get(r,fire_time)<-1 || get(r,fire_time)>60000 || get(r,akimbo_fire_time)<-1 || get(r,akimbo_fire_time)>60000)return false;
    for(std::size_t row=0;row<3;++row)for(std::size_t field=0;field<5;++field) {
        const auto value=get(r,damage_base+row*damage_stride+field*4);
        if(value < -1 || value>1000000)return false;
    }
    return true;
}
inline Json dump(const std::vector<snapshot::Record>& records) {
    Json result={{"format",format},{"fieldMap",field_map},
        {"note","Fire and reload times are milliseconds. Recoil fields are finite floats for base hip/ADS gun/view kick; attachment and angular recoil overrides may still apply. Raw bytes/pointers are never loaded."},
        {"weapons",Json::object()}};
    for(const auto& r:records) {
        if(!plausible(r))continue;
        Json item={{"completeDefSize",snapshot::complete_size},{"weaponDefSize",snapshot::definition_size},
            {"iFireTime",get(r,fire_time)},{"iFireTimeAkimbo",get(r,akimbo_fire_time)}};
        auto& rows=item["damageInfo"]["damageData"];rows=Json::array();
        for(std::size_t row=0;row<3;++row) {
            Json values=Json::object();
            for(std::size_t field=0;field<5;++field)values[damage_names[field]]=get(r,damage_base+row*damage_stride+field*4);
            rows.push_back(std::move(values));
        }
        bool recoil_valid=true;
        for(const auto& field:recoil_fields){const auto value=get_float(r,field.offset);if(!std::isfinite(value) || std::abs(value)>10000)recoil_valid=false;}
        if(recoil_valid)for(const auto& field:recoil_fields)item["recoil"][field.name]=get_float(r,field.offset);
        for(const auto& reload:r.reload){
            const auto slot=std::find(package_members.begin(),package_members.end(),reload.member)-package_members.begin();
            if(static_cast<std::size_t>(slot)>=package_members.size())continue;
            for(std::size_t i=0;i<reload_names.size();++i)item["reload"][package_names[slot]][reload_names[i]]=reload.values[i];
        }
        result["weapons"][r.name]=std::move(item);
    }
    return result;
}
struct PointerLink { std::uintptr_t address=0,expected=0; };
struct Patch { std::uintptr_t address=0,complete=0,definition=0;std::int32_t before=0,after=0;std::string field;std::size_t size=4;std::vector<PointerLink> links; };
struct Plan { std::vector<Patch> patches;std::size_t matching_weapons=0,missing_weapons=0; };
inline std::int32_t integer(const Json& value,const std::string& field) {
    if(!value.is_number_integer())throw std::runtime_error(field+" must be an integer");
    if(value.is_number_unsigned() && value.get<std::uint64_t>()>INT32_MAX)throw std::runtime_error(field+" exceeds int32 range");
    const auto number=value.get<std::int64_t>();
    if(number<INT32_MIN || number>INT32_MAX)throw std::runtime_error(field+" exceeds int32 range");
    return static_cast<std::int32_t>(number);
}
inline Plan plan(const Json& input,const std::vector<snapshot::Record>& records) {
    const auto version=input.is_object()?input.value("format",std::string{}):std::string{};
    const auto mapping=input.is_object()?input.value("fieldMap",std::string{}):std::string{};
    if(!((version==format && mapping==field_map) || (version=="vg-weapon-edit-v2" && mapping=="vanguard-damage-firetime-v1")))
        throw std::runtime_error("Unsupported WeaponDef file/layout. Run dumpweapondef again with this DLL, then edit its named fields");
    if(!input.contains("weapons") || !input["weapons"].is_object())throw std::runtime_error("WeaponDef JSON needs a weapons object");
    std::map<std::string,const snapshot::Record*> current;
    for(const auto& r:records)if(plausible(r))current.emplace(r.name,&r);
    Plan result;std::map<std::uintptr_t,std::size_t> addresses;
    const auto stage_patch=[&](const snapshot::Record& r,std::uintptr_t address,std::int32_t before,std::int32_t desired,std::size_t size,const std::string& field,std::vector<PointerLink> links){
        if(desired==before)return;
        if(!r.definition_address || !r.complete_address || !address || address>UINTPTR_MAX-size)throw std::runtime_error("Live WeaponDef address is invalid");
        auto existing=addresses.find(address);
        if(existing!=addresses.end()) {
            auto& previous=result.patches[existing->second];
            if(previous.after!=desired || previous.size!=size)throw std::runtime_error("Conflicting edits for weapons sharing the same definition/timers");
            previous.links.insert(previous.links.end(),links.begin(),links.end());
            previous.links.push_back({r.complete_address+8,r.definition_address});
            return;
        }
        addresses.emplace(address,result.patches.size());
        result.patches.push_back({address,r.complete_address,r.definition_address,before,desired,r.name+"."+field,size,std::move(links)});
    };
    const auto stage=[&](const snapshot::Record& r,std::size_t offset,const Json& data,bool timing,const std::string& field) {
        const auto desired=integer(data,field),before=get(r,offset);
        if(desired!=before && ((timing && (desired<1 || desired>60000)) || (!timing && (desired<0 || desired>1000000))))
            throw std::runtime_error(field+(timing?" must be 1..60000 milliseconds":" must be 0..1000000 damage"));
        if(r.definition_address>UINTPTR_MAX-offset)throw std::runtime_error("Live WeaponDef address overflow");
        stage_patch(r,r.definition_address+offset,before,desired,4,field,{});
    };
    for(auto it=input["weapons"].begin();it!=input["weapons"].end();++it) {
        auto found=current.find(it.key());if(found==current.end()){++result.missing_weapons;continue;}
        ++result.matching_weapons;const auto& r=*found->second;const auto& item=it.value();
        if(!item.is_object())throw std::runtime_error(it.key()+" must be a weapon object");
        for(auto member=item.begin();member!=item.end();++member) {
            const auto& key=member.key();
            if(key=="completeDefSize" || key=="weaponDefSize") {
                const auto expected=key=="completeDefSize"?snapshot::complete_size:snapshot::definition_size;
                if(integer(member.value(),key)!=static_cast<std::int32_t>(expected))throw std::runtime_error("WeaponDef structure size mismatch");
            } else if(key=="iFireTime")stage(r,fire_time,member.value(),true,key);
            else if(key=="iFireTimeAkimbo")stage(r,akimbo_fire_time,member.value(),true,key);
            else if(key=="recoil") {
                if(!member.value().is_object())throw std::runtime_error("recoil must be an object");
                for(auto f=member.value().begin();f!=member.value().end();++f){
                    const auto field=std::find_if(recoil_fields.begin(),recoil_fields.end(),[&](const auto& candidate){return f.key()==candidate.name;});
                    if(field==recoil_fields.end())throw std::runtime_error("Unsupported recoil field: "+f.key());
                    if(!f.value().is_number())throw std::runtime_error("Recoil values must be numbers");
                    const auto number=f.value().get<double>();const auto old=get_float(r,field->offset);
                    if(!std::isfinite(number) || std::abs(number)>10000 || !std::isfinite(old) || std::abs(old)>10000)
                        throw std::runtime_error("Recoil must be finite and in -10000..10000");
                    if(f.key().find("MagMin")!=std::string::npos && number<0 && number!=old)throw std::runtime_error("Recoil minimum magnitude cannot be negative");
                    const auto value=static_cast<float>(number);std::int32_t bits;std::memcpy(&bits,&value,4);
                    stage_patch(r,r.definition_address+field->offset,get(r,field->offset),bits,4,"recoil."+f.key(),{});
                }
                for(std::size_t base=0;base<recoil_fields.size();base+=5)for(std::size_t axis=0;axis<4;axis+=2){
                    const auto& low=recoil_fields[base+axis];const auto& high=recoil_fields[base+axis+1];
                    const auto minimum=member.value().contains(low.name)?member.value()[low.name].get<double>():get_float(r,low.offset);
                    const auto maximum=member.value().contains(high.name)?member.value()[high.name].get<double>():get_float(r,high.offset);
                    if((minimum!=get_float(r,low.offset) || maximum!=get_float(r,high.offset)) && minimum>maximum)
                        throw std::runtime_error(std::string("Recoil minimum exceeds maximum: ")+low.name);
                }
            }
            else if(key=="reload") {
                if(!member.value().is_object())throw std::runtime_error("reload must be an object");
                for(auto slot=member.value().begin();slot!=member.value().end();++slot){
                    const auto index=std::find(package_names.begin(),package_names.end(),slot.key())-package_names.begin();
                    if(static_cast<std::size_t>(index)>=package_names.size() || !slot.value().is_object())throw std::runtime_error("Unsupported reload package: "+slot.key());
                    const auto entry=std::find_if(r.reload.begin(),r.reload.end(),[&](const auto& candidate){return candidate.member==package_members[index];});
                    if(entry==r.reload.end())throw std::runtime_error("Reload timer package is not currently readable: "+r.name+"."+slot.key());
                    for(auto field=slot.value().begin();field!=slot.value().end();++field){
                        const auto field_index=std::find(reload_names.begin(),reload_names.end(),field.key())-reload_names.begin();
                        if(static_cast<std::size_t>(field_index)>=reload_names.size())throw std::runtime_error("Unsupported reload timer: "+field.key());
                        const auto desired=integer(field.value(),field.key()),before=static_cast<std::int32_t>(entry->values[field_index]);
                        if(desired!=before && (desired<1 || desired>60000))throw std::runtime_error("Changed reload times must be 1..60000 ms; preserve unused 0/65535 sentinels");
                        stage_patch(r,entry->timers+reload_offsets[field_index],before,desired,2,"reload."+slot.key()+"."+field.key(),{{r.definition_address+entry->member,entry->package},{entry->package+0x10,entry->timers}});
                    }
                }
            }
            else if(key=="damageInfo") {
                const auto& damage=member.value();
                if(!damage.is_object() || damage.size()!=1 || !damage.contains("damageData") ||
                    !damage["damageData"].is_array() || damage["damageData"].size()!=3)
                    throw std::runtime_error("damageInfo requires exactly three damageData profile objects");
                for(std::size_t row=0;row<3;++row) {
                    const auto& values=damage["damageData"][row];if(!values.is_object())throw std::runtime_error("Damage profile must be an object");
                    for(auto field=values.begin();field!=values.end();++field) {
                        std::size_t index=0;while(index<damage_names.size() && field.key()!=damage_names[index])++index;
                        if(index==damage_names.size())throw std::runtime_error("Unsupported damage field: "+field.key());
                        stage(r,damage_base+row*damage_stride+index*4,field.value(),false,
                            "damageInfo.damageData["+std::to_string(row)+"]."+field.key());
                    }
                }
            } else throw std::runtime_error("Unsupported/read-only weapon field: "+key);
        }
    }
    return result;
}
template<class Read> bool valid_links(const Patch& p,Read read){
    std::uintptr_t definition=0;
    if(!read(p.complete+8,&definition,8) || definition!=p.definition)return false;
    for(const auto& link:p.links){std::uintptr_t current=0;if(!read(link.address,&current,8) || current!=link.expected)return false;}
    return p.size==2 || p.size==4;
}
template<class Read> bool still_current(const Patch& p,Read read) {
    std::int32_t value=0;
    return valid_links(p,read) && read(p.address,&value,p.size) && value==p.before;
}
template<class Read,class Write> void apply(const Plan& plan,Read read,Write write) {
    for(const auto& p:plan.patches)if(!still_current(p,read))throw std::runtime_error("Weapon definitions changed while preparing edits; no changes applied");
    std::size_t applied=0;
    try {
        for(const auto& p:plan.patches) {
            if(!still_current(p,read) || !write(p.address,&p.after,p.size))
                throw std::runtime_error("Could not apply "+p.field);
            ++applied;
        }
    } catch(const std::exception& e) {
        std::size_t failed=0;
        while(applied) {
            const auto& p=plan.patches[--applied];
            if(!valid_links(p,read) || !write(p.address,&p.before,p.size))++failed;
        }
        throw std::runtime_error(std::string(e.what())+(failed?"; rollback was incomplete":"; earlier changes were rolled back"));
    }
}
}
