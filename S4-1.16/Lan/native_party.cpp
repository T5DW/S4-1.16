#include "../../common.hpp"
#include "native_party.hpp"
#include "native_targets.hpp"
#include "network.hpp"
#include "../party.hpp"
#include "../Patches/systemlink_lobby.hpp"
#include "../Overlay/overlay.hpp"
#include "../auth_extensions.hpp"
#include "../offsets.hpp"
#include "../logger.hpp"
#include "../../Loader/component_loader.hpp"
#include "engine/s4/PartyData.hpp"
namespace party::native {
namespace {
std::atomic<bool> enabled{false};
std::uint64_t next_attempt=0;
std::string last_error;
s4::XSESSION_INFO invite_storage{};
using protocol_function=int(*)();
using host_function=bool(*)(const s4::PartyData*);
using count_function=std::uint32_t(*)(const s4::PartyData*);
using gametype_function=const char*(*)();
using invite_function=void(*)(int,const s4::XSESSION_INFO*,std::uint64_t,int,int);
bool read(std::uintptr_t address,void* output,std::size_t size){SIZE_T done=0;return address&&ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),output,size,&done)&&done==size;}
std::uintptr_t resolve(const overlay::targets::Target& target){return s4::offsets::Resolve(target.rva);}
void verify(const char* name,const overlay::targets::Target& target){
    std::array<unsigned char,16> bytes{};
    if(!read(resolve(target),bytes.data(),target.size)||std::memcmp(bytes.data(),target.prefix.data(),target.size))throw std::runtime_error(std::string(name)+" differs from the verified Vanguard dump");
}
std::optional<int> dvar_integer(std::string_view name,int min,int max){const auto value=overlay::read_dvar_on_frame(name);return value?network::wire::number(*value,min,max):std::nullopt;}
std::optional<std::string> native_string(const char* text){
    if(!text)return {};std::string result;
    for(std::size_t i=0;i<64;++i){char c=0;if(!read(reinterpret_cast<std::uintptr_t>(text)+i,&c,1))return {};if(!c)return result;if(static_cast<unsigned char>(c)<32||c=='\\'||static_cast<unsigned char>(c)>126)return {};result+=c;}
    return {};
}
std::optional<host_session> read_host(){
    auto* active=s4::patches::systemlink_lobby::game_party();if(!active)return {};
    s4::SessionData* session=nullptr;if(!read(reinterpret_cast<std::uintptr_t>(active),&session,sizeof(session))||!session)return {};
    if(!reinterpret_cast<host_function>(resolve(targets::Party_AreWeServer))(active))return {};
    s4::SessionData snapshot{};if(!read(reinterpret_cast<std::uintptr_t>(session),&snapshot,sizeof(snapshot))||!snapshot.dyn_.session_info_.is_valid_session_id())return {};
    const auto max_clients=dvar_integer("party_maxplayers",1,200);
    auto game_port=dvar_integer("net_port",1,65535);
    if(!game_port){const auto configured=server_list::host_configuration();if(configured&&configured->game_port)game_port=configured->game_port;}
    if(!game_port){static bool reported=false;if(!reported){reported=true;S4Log("Native LAN host: net_port unavailable; use lan_advertise <actual-game-port> [name] to supply it");}return {};}
    if(!max_clients)return {};
    const auto clients=reinterpret_cast<count_function>(resolve(targets::Party_CountAllMembersEvenIfInactive))(active);if(clients>static_cast<unsigned>(*max_clients))return {};
    const auto map=overlay::read_dvar_on_frame("ui_mapname");
    const auto gametype=native_string(reinterpret_cast<gametype_function>(resolve(targets::Party_GetGametype))());
    if(!map||map->empty()||map->size()>64||!gametype||gametype->empty())return {};
    auto name=auth::local_profile().name;if(name.empty())name="S4 Host";name.resize(std::min<std::size_t>(name.size(),64));
    for(auto& c:name)if(static_cast<unsigned char>(c)<32||static_cast<unsigned char>(c)>126||c=='\\')c='?';
    host_session host;host.info.host_name=name;host.info.map_name=*map;host.info.game_type=*gametype;
    host.info.clients=static_cast<int>(clients);host.info.max_clients=*max_clients;host.info.game_port=static_cast<std::uint16_t>(*game_port);
    host.info.in_game=dvar_integer("cl_ingame",0,1).value_or(0)!=0;
    const auto* bytes=reinterpret_cast<const std::uint8_t*>(&snapshot.dyn_.session_info_);host.session.assign(bytes,bytes+sizeof(s4::XSESSION_INFO));return host;
}
}
void try_install(){
    if(!enabled.load(std::memory_order_acquire)||party::native_adapter_ready())return;
    const auto now=network::milliseconds();if(now<next_attempt)return;next_attempt=now+1000;
    try{
        verify("GetProtocolVersion",targets::GetProtocolVersion);
        verify("Party_AreWeServer",targets::Party_AreWeServer);
        verify("Party_CountAllMembersEvenIfInactive",targets::Party_CountAllMembersEvenIfInactive);
        verify("Party_GetGametype",targets::Party_GetGametype);
        verify("PartyAtomic_AcceptInviteMP",targets::PartyAtomic_AcceptInviteMP);
        const int protocol=reinterpret_cast<protocol_function>(resolve(targets::GetProtocolVersion))();
        if(protocol<=0)throw std::runtime_error("Native game protocol is not initialized");
        native_adapter adapter;adapter.session_size=sizeof(s4::XSESSION_INFO);adapter.game_protocol=std::to_string(protocol);
        adapter.read_host_session=read_host;
        adapter.active_party=[] {return s4::patches::systemlink_lobby::game_party();};
        adapter.prepare_invite=[] {overlay::execute_native("set onlinegame 0; set systemlink 1; set xblive_privatematch 0; set ui_opensummary 0");};
        adapter.accept_invite=[](const session_bytes& session){
            if(session.size()!=sizeof(invite_storage))return false;
            std::memcpy(&invite_storage,session.data(),session.size());if(!invite_storage.is_valid_session_id())return false;
            reinterpret_cast<invite_function>(resolve(targets::PartyAtomic_AcceptInviteMP))(0,&invite_storage,0,0,0);return true;
        };
        configure_native_adapter(std::move(adapter));last_error.clear();
        S4Log("Native party adapter ready: XSESSION_INFO=0x6C, SessionData=0x70, protocol=%d",protocol);
    }catch(const std::exception& e){if(last_error!=e.what()){last_error=e.what();S4Log("Native party adapter waiting: %s",e.what());}}
}
struct component final:client_component {
    component_priority priority()const override{return component_priority::lua_hook;}
    void post_unpack()override{enabled.store(true,std::memory_order_release);}
    void pre_destroy()override{enabled.store(false,std::memory_order_release);party::shutdown();}
};
}
REGISTER_COMPONENT(party::native::component)
