#include "server_list.hpp"
#include "network.hpp"
#include "lan_funcs.hpp"
#include "../logger.hpp"
#include "../party.hpp"
#include "../Overlay/model.hpp"
#include "../Overlay/overlay.hpp"
#include <bcrypt.h>
#include <sstream>
#include <unordered_map>
namespace server_list {
namespace {
std::mutex mutex;
std::vector<server_info> servers;
std::optional<server_info> hosted;
struct request {s4::netadr_t address;std::uint64_t started;bool broadcast;};
std::unordered_map<std::string,request> requests;
std::optional<s4::netadr_t> master;
constexpr std::string_view protocol="vg-client-lan-1";
std::string challenge(){
    std::array<unsigned char,16> random{};
    if(BCryptGenRandom(nullptr,random.data(),static_cast<ULONG>(random.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0)throw std::runtime_error("Cannot generate LAN challenge");
    static constexpr char digits[]="0123456789abcdef";std::string result;result.reserve(32);for(auto b:random){result+=digits[b>>4];result+=digits[b&15];}return result;
}
std::string trim(std::string_view value){const auto a=value.find_first_not_of(" \t\r\n");if(a==std::string_view::npos)return {};return std::string(value.substr(a,value.find_last_not_of(" \t\r\n")-a+1));}
bool native_connect_available(){auto& model=overlay::model();const std::lock_guard<std::mutex> lock(model.mutex);for(const auto& entry:model.entries)if(entry.command&&entry.description=="Native game command"&&overlay::lower(entry.name)=="connect")return true;return false;}
}
void configure_master_server(std::optional<s4::netadr_t> address){
    if(address&&(address->type_==s4::netadrtype_t::NA_BAD||!address->port_))throw std::invalid_argument("Invalid master address");
    const std::lock_guard<std::mutex> lock(mutex);master=address;
}
bool get_master_server(s4::netadr_t& address){const std::lock_guard<std::mutex> lock(mutex);address=master.value_or(s4::netadr_t{});return master.has_value();}
std::vector<server_info> snapshot(){const std::lock_guard<std::mutex> lock(mutex);return servers;}
int get_server_count(){const std::lock_guard<std::mutex> lock(mutex);return static_cast<int>(servers.size());}
int get_player_count(){const std::lock_guard<std::mutex> lock(mutex);int count=0;for(const auto& server:servers)count+=server.clients-server.bots;return count;}
std::optional<server_info> host_configuration(){const std::lock_guard<std::mutex> lock(mutex);return hosted;}
void set_host(std::optional<server_info> info){
    if(info&&(info->game_port==0||info->host_name.size()>64||info->clients<0||info->max_clients<1||info->max_clients>200||info->clients>info->max_clients||info->bots<0||info->bots>info->clients))throw std::invalid_argument("Invalid LAN host metadata");
    if(info){utils::info_string fields;fields.set("hostname",info->host_name);fields.set("mapname",info->map_name);fields.set("gametype",info->game_type);}
    const std::lock_guard<std::mutex> lock(mutex);hosted=std::move(info);
}
void query(const s4::netadr_t& address){
    const auto token=challenge();
    {const std::lock_guard<std::mutex> lock(mutex);if(requests.size()>=256)return;requests.emplace(token,request{address,network::milliseconds(),address.type_==s4::netadrtype_t::NA_BROADCAST});}
    network::send(address,"getInfo",token);
}
void refresh(){
    {const std::lock_guard<std::mutex> lock(mutex);servers.clear();requests.clear();}
    for(int port=network::query_socket_port_min;port<=network::query_socket_port_max;++port){
        s4::netadr_t address{};address.type_=s4::netadrtype_t::NA_BROADCAST;address.ip_.fill(255);address.port_=static_cast<std::uint16_t>(port);query(address);
        address.type_=s4::netadrtype_t::NA_IP;address.ip_={127,0,0,1};query(address);
    }
    S4Log("LAN discovery: queried ports 26016-26025; use lan_servers to view replies");
}
void tick(){const auto now=network::milliseconds();const std::lock_guard<std::mutex> lock(mutex);for(auto i=requests.begin();i!=requests.end();)if(now-i->second.started>5000)i=requests.erase(i);else ++i;
    servers.erase(std::remove_if(servers.begin(),servers.end(),[&](const auto& s){return now-s.last_seen>30000;}),servers.end());}
void handle_info_response(const s4::netadr_t& address,const utils::info_string& info){
    if(!info.valid()||info.get("gamename")!="S4"||info.get("protocol")!=protocol)return;
    auto clients=network::wire::number(info.get("clients"),0,200),max=network::wire::number(info.get("sv_maxclients"),1,200),bots=network::wire::number(info.get("bots"),0,200),port=network::wire::number(info.get("gameport"),1,65535);
    if(!clients||!max||!bots||!port||*clients>*max||*bots>*clients||info.get("hostname").empty()||info.get("hostname").size()>64)return;
    const auto now=network::milliseconds();const std::lock_guard<std::mutex> lock(mutex);
    auto pending=requests.find(info.get("challenge"));if(pending==requests.end()||now-pending->second.started>5000||(!pending->second.broadcast&&pending->second.address!=address))return;
    server_info server{};server.address=address;server.game_port=static_cast<std::uint16_t>(*port);server.clients=*clients;server.max_clients=*max;server.bots=*bots;
    server.host_name=info.get("hostname");server.map_name=info.get("mapname");server.game_type=info.get("gametype");server.in_game=info.get("inlobby")=="0";server.ping=static_cast<int>(std::min<std::uint64_t>(now-pending->second.started,999));server.last_seen=now;
    if(!pending->second.broadcast)requests.erase(pending);
    auto existing=std::find_if(servers.begin(),servers.end(),[&](const auto& s){return s.address==address;});
    if(existing!=servers.end())*existing=server;else if(servers.size()<256)servers.push_back(server);
    std::stable_sort(servers.begin(),servers.end(),[](const auto& a,const auto& b){if(a.clients-a.bots!=b.clients-b.bots)return a.clients-a.bots>b.clients-b.bots;return a.ping<b.ping;});
    S4Log("LAN server: %s at %s, game port %u",server.host_name.c_str(),address.to_string_type_ignorant().c_str(),server.game_port);
}
bool join(std::string_view target){
    s4::netadr_t address{};std::optional<s4::netadr_t> query_target;const auto text=trim(target);
    const auto index=network::wire::number(text,0,255);
    if(index){const auto list=snapshot();if(static_cast<std::size_t>(*index)>=list.size()){S4Log("LAN join: server index not found");return false;}address=list[*index].address;query_target=address;address.port_=list[*index].game_port;}
    else if(!lan_funcs::NET_StringToAdr(text.c_str(),&address)){S4Log("Usage: lan_join <server-index|IPv4:port>; party adapter uses query port, native connect fallback uses game port");return false;}
    if(party::native_adapter_ready()){
        return party::connect(query_target.value_or(address));
    }
    if(!native_connect_available()){S4Log("LAN join unavailable: game has no registered native connect command; party/session connection adapter is required");return false;}
    overlay::submit("connect "+address.to_string_type_ignorant());
    S4Log("LAN join: native connect queued for %s; waiting for game session connection",address.to_string_type_ignorant().c_str());return true;
}
void initialize(){
    network::on("getInfo",[](const s4::netadr_t& address,const std::string_view& data,int){
        if(!network::wire::challenge_valid(data))return;
        std::optional<server_info> host;{const std::lock_guard<std::mutex> lock(mutex);host=hosted;}if(!host)return;
        utils::info_string info;info.set("gamename","S4");info.set("protocol",std::string(protocol));info.set("challenge",std::string(data));info.set("hostname",host->host_name);info.set("mapname",host->map_name);info.set("gametype",host->game_type);info.set("clients",std::to_string(host->clients));info.set("sv_maxclients",std::to_string(host->max_clients));info.set("bots",std::to_string(host->bots));info.set("gameport",std::to_string(host->game_port));info.set("inlobby",host->in_game?"0":"1");party::append_local_session(info);network::send(address,"infoResponse",info.build());
    });
    network::on("infoResponse",[](const s4::netadr_t& address,const std::string_view& data,int){const utils::info_string info(data);handle_info_response(address,info);party::handle_info_response(address,info);});
}
void shutdown(){const std::lock_guard<std::mutex> lock(mutex);servers.clear();requests.clear();hosted.reset();master.reset();}
bool console_command(std::string_view verb,std::string_view args){
    if(verb=="lan_scan"||verb=="server_list_testrefreshserverlist"){refresh();return true;}
    if(verb=="lan_query"){s4::netadr_t a{};if(lan_funcs::NET_StringToAdr(trim(args).c_str(),&a))query(a);else S4Log("Usage: lan_query <IPv4:query-port>");return true;}
    if(verb=="lan_servers"){
        const auto list=snapshot();for(std::size_t i=0;i<list.size();++i){const auto& s=list[i];S4Log("[%zu] %s | %s | %s | %d/%d (%d bots) | %dms | query %s | game port %u",i,s.host_name.c_str(),s.map_name.c_str(),s.game_type.c_str(),s.clients,s.max_clients,s.bots,s.ping,s.address.to_string_type_ignorant().c_str(),s.game_port);}S4Log("LAN: %zu server(s), %d player(s)",list.size(),get_player_count());return true;
    }
    if(verb=="lan_advertise"){
        std::istringstream in{std::string(args)};std::string port,name;in>>port;std::getline(in,name);const auto number=network::wire::number(port,1,65535);name=trim(name);
        if(!number){S4Log("Usage: lan_advertise <actual-game-port> [server name] (advertises an existing native lobby)");return true;}
        server_info info;info.game_port=static_cast<std::uint16_t>(*number);info.host_name=name.empty()?"S4 LAN Host":name;set_host(info);S4Log("LAN: advertising '%s' on query port %u; native game port %u must already be listening",info.host_name.c_str(),network::query_socket_port,info.game_port);return true;
    }
    if(verb=="lan_stopadvertise"){set_host(std::nullopt);S4Log("LAN: advertisement stopped");return true;}
    if(verb=="lan_join"){join(args);return true;}
    return false;
}
}
// main code from s4-mod