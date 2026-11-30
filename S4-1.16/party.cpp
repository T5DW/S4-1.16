#include "../common.hpp"
#include "party.hpp"
#include "Lan/network.hpp"
#include "Lan/lan_funcs.hpp"
#include "logger.hpp"
#include <bcrypt.h>
namespace party {
namespace {
std::mutex mutex;
std::shared_ptr<const native_adapter> adapter;
connection_state pending;
std::uint64_t generation=0,last_host_poll=0;
std::string stored_challenge,last_host_session;
bool published_native_host=false,queued_ready=false;
std::string new_challenge(){
    std::array<std::uint8_t,16> bytes{};if(BCryptGenRandom(nullptr,bytes.data(),static_cast<ULONG>(bytes.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0)throw std::runtime_error("Cannot generate party challenge");
    return codec::encode(bytes.data(),bytes.size());
}
std::shared_ptr<const native_adapter> binding(){const std::lock_guard<std::mutex> lock(mutex);return adapter;}
void clear_session(connection_state& state){std::fill(state.session_info.begin(),state.session_info.end(),0);state.session_info.clear();}
void fail_locked(std::string error){clear_session(pending);pending.challenge.clear();pending.phase=join_phase::failed;pending.error=std::move(error);}
std::optional<host_session> local_host(const std::shared_ptr<const native_adapter>& native){
    if(!native)return {};
    auto result=native->read_host_session();
    if(result&&result->session.size()!=native->session_size)throw std::runtime_error("Native host session size differs from configured layout");
    return result;
}
}
void configure_native_adapter(std::optional<native_adapter> value){
    if(value&&(value->session_size==0||value->session_size>codec::max_session_size||value->game_protocol.empty()||value->game_protocol.size()>64||!value->read_host_session||!value->accept_invite))throw std::invalid_argument("Party adapter needs exact session size, protocol, host reader and invite callback");
    if(value){utils::info_string test;test.set("gameprotocol",value->game_protocol);}
    auto replacement=value?std::make_shared<const native_adapter>(std::move(*value)):std::shared_ptr<const native_adapter>{};
    bool clear_host=false;
    {const std::lock_guard<std::mutex> lock(mutex);clear_session(pending);pending={};queued_ready=false;++generation;adapter=std::move(replacement);last_host_poll=0;clear_host=published_native_host;published_native_host=false;last_host_session.clear();}
    if(clear_host)server_list::set_host(std::nullopt);
}
bool native_adapter_ready(){return static_cast<bool>(binding());}
s4::PartyData* get_active_party(){const auto native=binding();return native&&native->active_party?native->active_party():nullptr;}
std::string session_info_to_bytes(s4::XSESSION_INFO& session){const auto native=binding();if(!native)throw std::runtime_error("Native session layout is not configured");return codec::encode(reinterpret_cast<const std::uint8_t*>(&session),native->session_size);}
bool session_info_from_bytes(s4::XSESSION_INFO* session,std::string bytes){
    const auto native=binding();if(!session||!native)return false;const auto decoded=codec::decode(bytes,native->session_size);if(!decoded)return false;std::memcpy(session,decoded->data(),decoded->size());return true;
}
void reset_server_connection_state(){const std::lock_guard<std::mutex> lock(mutex);clear_session(pending);pending={};queued_ready=false;++generation;}
connection_state status(){const std::lock_guard<std::mutex> lock(mutex);return pending;}
bool connect(const s4::netadr_t& address){
    if(!native_adapter_ready()){S4Log("Party connect unavailable: exact native session layout and accept-invite adapter are not installed");return false;}
    if(!address.port_||(address.type_!=s4::netadrtype_t::NA_IP&&address.type_!=s4::netadrtype_t::NA_RAW&&address.type_!=s4::netadrtype_t::NA_LOOPBACK)){S4Log("Party connect: expected one host query endpoint");return false;}
    if(network::query_socket==INVALID_SOCKET){S4Log("Party connect: LAN query socket is unavailable");return false;}
    auto host=address;
    if(host.type_==s4::netadrtype_t::NA_LOOPBACK){host.type_=s4::netadrtype_t::NA_IP;host.ip_={127,0,0,1};}
    const auto token=new_challenge();
    {const std::lock_guard<std::mutex> lock(mutex);clear_session(pending);pending={};queued_ready=false;pending.host=host;pending.challenge=token;pending.started=network::milliseconds();pending.phase=join_phase::waiting_for_info;++generation;}
    network::send(host,"getInfo",token,' ',s4::netadrtype_t::NA_RAW);
    S4Log("Party: requesting session from %s",address.to_string_type_ignorant().c_str());return true;
}
void handle_info_response(const s4::netadr_t& address,const utils::info_string& info){
    if(!info.valid())return;
    const auto now=network::milliseconds();
    const std::lock_guard<std::mutex> lock(mutex);
    if(!adapter||pending.phase!=join_phase::waiting_for_info||address!=pending.host)return;
    if(now-pending.started>5000){fail_locked("Session response timed out");return;}
    if(info.get("challenge")!=pending.challenge||info.get("gamename")!="S4"||info.get("protocol")!="vg-client-lan-1"||info.get("gameprotocol")!=adapter->game_protocol)return;
    const auto session=codec::decode(info.get("sessioninfo"),adapter->session_size);
    if(!session){fail_locked("Host returned invalid or incompatible session data");S4Log("Party join rejected: %s",pending.error.c_str());return;}
    pending.session_info=*session;pending.challenge.clear();pending.phase=join_phase::queued;queued_ready=false;
    S4Log("Party: host and challenge validated; native invite queued");
}
void append_local_session(utils::info_string& info){
    const auto native=binding();const auto host=local_host(native);if(!host)return;
    info.set("gameprotocol",native->game_protocol);info.set("sessioninfo",codec::encode(host->session.data(),host->session.size()));
}
void send_heartbeat(){
    s4::netadr_t master{};if(!server_list::get_master_server(master)){S4Log("Party heartbeat: no master configured");return;}
    std::string token;{const std::lock_guard<std::mutex> lock(mutex);if(stored_challenge.empty())stored_challenge=new_challenge();token=stored_challenge;}
    network::send(master,"heartbeat","S4 "+token);
}
void tick(){
    const auto now=network::milliseconds();session_bytes session;std::shared_ptr<const native_adapter> native,prepare;std::uint64_t ticket=0;
    {const std::lock_guard<std::mutex> lock(mutex);
     if(pending.phase==join_phase::waiting_for_info&&now-pending.started>5000){fail_locked("Session response timed out");S4Log("Party join: session response timed out");}
     if(pending.phase==join_phase::queued&&adapter){if(!queued_ready){queued_ready=true;prepare=adapter;ticket=generation;}else{native=adapter;session=pending.session_info;clear_session(pending);pending.phase=join_phase::invite_requested;ticket=generation;}}}
    if(prepare&&prepare->prepare_invite){
        try{prepare->prepare_invite();}
        catch(const std::exception& e){const std::lock_guard<std::mutex> lock(mutex);if(ticket==generation){fail_locked(e.what());S4Log("Party invite preparation failed: %s",e.what());}}
    }
    if(native){
        try{const bool accepted=native->accept_invite(session);const std::lock_guard<std::mutex> lock(mutex);
            if(ticket==generation){if(!accepted)fail_locked("Native invite callback declined the session");S4Log("Party: %s",accepted?"native invite requested; awaiting game connection":"native invite callback declined the session");}}
        catch(const std::exception& e){const std::lock_guard<std::mutex> lock(mutex);if(ticket==generation){fail_locked(e.what());S4Log("Party invite failed: %s",e.what());}}
        std::fill(session.begin(),session.end(),0);
    }
    bool poll=false;{const std::lock_guard<std::mutex> lock(mutex);if(now-last_host_poll>=1000){last_host_poll=now;poll=true;}}
    if(!poll)return;
    native=binding();if(!native)return;
    try{
        auto host=local_host(native);
        if(host){const auto encoded=codec::encode(host->session.data(),host->session.size());server_list::set_host(host->info);bool changed=false;
            {const std::lock_guard<std::mutex> lock(mutex);changed=encoded!=last_host_session;last_host_session=encoded;published_native_host=true;}
            if(changed){s4::netadr_t master{};if(server_list::get_master_server(master))send_heartbeat();}}
        else{bool clear=false;{const std::lock_guard<std::mutex> lock(mutex);clear=published_native_host;published_native_host=false;last_host_session.clear();}if(clear)server_list::set_host(std::nullopt);}
    }catch(const std::exception& e){S4Log("Party host snapshot failed: %s",e.what());}
}
void shutdown(){configure_native_adapter(std::nullopt);const std::lock_guard<std::mutex> lock(mutex);stored_challenge.clear();}
bool console_command(std::string_view verb,std::string_view args){
    if(verb=="party_connect"){
        s4::netadr_t address{};if(!lan_funcs::NET_StringToAdr(std::string(args).c_str(),&address))S4Log("Usage: party_connect <IPv4:query-port>");else connect(address);return true;
    }
    if(verb=="party_cancel"){reset_server_connection_state();S4Log("Party: pending join cancelled");return true;}
    if(verb=="party_status"){const auto current=status();S4Log("Party: adapter %s, phase %d, host %s, error %s",native_adapter_ready()?"ready":"missing",static_cast<int>(current.phase),current.host.to_string_type_ignorant().c_str(),current.error.c_str());return true;}
    if(verb=="heartbeat"){send_heartbeat();return true;}
    if(verb=="party_getsessioninfo"){
        const auto native=binding();const auto host=local_host(native);if(host)S4Log("Party session: %s",codec::encode(host->session.data(),host->session.size()).c_str());else S4Log("Party: no native host session available");return true;
    }
    if(verb=="party_joinsession"){
        const auto native=binding();if(!native){S4Log("Party: native session adapter is missing");return true;}const auto session=codec::decode(args,native->session_size);
        if(!session){S4Log("Party: session hex is malformed or has the wrong size");return true;}
        const std::lock_guard<std::mutex> lock(mutex);clear_session(pending);pending={};pending.session_info=*session;pending.phase=join_phase::queued;queued_ready=false;++generation;return true;
    }
    return false;
}
}
