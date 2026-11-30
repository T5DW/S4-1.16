#include "network.hpp"
#include "lan_funcs.hpp"
#include "server_list.hpp"
#include "../party.hpp"
#include "native_party.hpp"
#include "../logger.hpp"
#include "../../Loader/component_loader.hpp"
#include <iphlpapi.h>
#include <unordered_map>
#include <chrono>
namespace network {
namespace {
std::recursive_mutex socket_mutex;
std::mutex callback_mutex;
std::unordered_map<std::string,callback> callbacks;
std::vector<std::array<std::uint8_t,4>> local_addresses;
bool winsock_started=false;
std::uint64_t rate_window=0;
int received_in_window=0;
void local_interfaces(){
    ULONG size=16384;std::vector<unsigned char> bytes(size);ULONG result=ERROR_BUFFER_OVERFLOW;
    for(int retry=0;retry<4&&result==ERROR_BUFFER_OVERFLOW;++retry){
        if(size>1024*1024)return;
        bytes.resize(size);
        result=GetAdaptersAddresses(AF_INET,GAA_FLAG_SKIP_ANYCAST|GAA_FLAG_SKIP_MULTICAST|GAA_FLAG_SKIP_DNS_SERVER,nullptr,reinterpret_cast<IP_ADAPTER_ADDRESSES*>(bytes.data()),&size);
    }
    if(result!=NO_ERROR)return;
    for(auto* adapter=reinterpret_cast<IP_ADAPTER_ADDRESSES*>(bytes.data());adapter;adapter=adapter->Next)
        for(auto* addr=adapter->FirstUnicastAddress;addr;addr=addr->Next)
            if(addr->Address.lpSockaddr&&addr->Address.lpSockaddr->sa_family==AF_INET){
                std::array<std::uint8_t,4> ip{};std::memcpy(ip.data(),&reinterpret_cast<sockaddr_in*>(addr->Address.lpSockaddr)->sin_addr,4);local_addresses.push_back(ip);
            }
}
bool own_packet(const s4::netadr_t& address){
    return address.port_==query_socket_port&&(address.ip_[0]==127||std::find(local_addresses.begin(),local_addresses.end(),address.ip_)!=local_addresses.end());
}
}
std::uint64_t milliseconds(){return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
const char* net_adr_to_string(const s4::netadr_t& address){thread_local std::string text;text=address.to_string_type_ignorant();return text.c_str();}
void on(const std::string& command,const callback& handler){
    if(!wire::command_valid(command)||!handler)throw std::invalid_argument("Invalid LAN callback");
    const std::lock_guard<std::mutex> lock(callback_mutex);callbacks[wire::lower(command)]=handler;
}
bool initialize(){
    const std::lock_guard<std::recursive_mutex> lock(socket_mutex);
    if(query_socket!=INVALID_SOCKET)return true;
    if(!winsock_started){WSADATA data{};const int status=WSAStartup(MAKEWORD(2,2),&data);if(status){S4Log("LAN: WSAStartup failed: %d",status);return false;}winsock_started=true;}
    local_addresses.clear();local_interfaces();lan_funcs::NET_OpenIP();
    if(query_socket==INVALID_SOCKET){WSACleanup();winsock_started=false;return false;}
    on("lanPing",[](const s4::netadr_t& address,const std::string_view& data,int){if(wire::challenge_valid(data))send(address,"lanPong",std::string(data));});
    on("lanPong",[](const s4::netadr_t& address,const std::string_view& data,int){if(wire::challenge_valid(data))S4Log("LAN pong from %s: %.*s",net_adr_to_string(address),static_cast<int>(data.size()),data.data());});
    return true;
}
void shutdown(){
    const std::lock_guard<std::recursive_mutex> lock(socket_mutex);
    if(query_socket!=INVALID_SOCKET){closesocket(query_socket);query_socket=INVALID_SOCKET;}query_socket_port=0;
    local_addresses.clear();if(winsock_started){WSACleanup();winsock_started=false;}
    const std::lock_guard<std::mutex> lock2(callback_mutex);callbacks.clear();
}
void send_data(const s4::netadr_t& input,const std::string& data,std::optional<s4::netadrtype_t> type){
    if(data.size()>wire::max_packet)throw std::invalid_argument("LAN datagram exceeds 1400 bytes");
    auto address=input;if(type)address.type_=*type;
    const std::lock_guard<std::recursive_mutex> lock(socket_mutex);
    if(query_socket==INVALID_SOCKET)return;
    if(lan_funcs::Sys_SendTo(query_socket,data.data(),static_cast<int>(data.size()),address)==SOCKET_ERROR&&WSAGetLastError()!=WSAEWOULDBLOCK)S4Log("LAN send failed: %s",lan_funcs::NET_ErrorString());
}
void send(const s4::netadr_t& address,const std::string& command,const std::string& data,char separator,std::optional<s4::netadrtype_t> type){
    const auto packet=wire::encode(command,data,separator);if(!packet)throw std::invalid_argument("Invalid LAN command/datagram");send_data(address,*packet,type);
}
void pump(){
#ifdef _WIN32
    party::native::try_install();
#endif
    std::array<std::uint8_t,wire::max_packet+1> buffer{};
    for(int i=0;i<32;++i){
        s4::netadr_t from{};s4::msg_t message{buffer.data(),static_cast<int>(buffer.size()),0};int bytes=0;
        {const std::lock_guard<std::recursive_mutex> lock(socket_mutex);if(query_socket==INVALID_SOCKET)return;
         bytes=lan_funcs::Sys_RecvFrom(query_socket,&from,&message);if(bytes<0){if(WSAGetLastError()==WSAEMSGSIZE)continue;break;}
         if(own_packet(from))continue;}
        const auto now=milliseconds();if(now-rate_window>=1000){rate_window=now;received_in_window=0;}if(++received_in_window>64)continue;
        const auto packet=wire::decode(std::string_view(reinterpret_cast<char*>(buffer.data()),static_cast<std::size_t>(bytes)));if(!packet)continue;
        callback handler;{const std::lock_guard<std::mutex> lock(callback_mutex);auto it=callbacks.find(packet->command);if(it!=callbacks.end())handler=it->second;}
        if(handler)try{handler(from,packet->data,static_cast<int>(now&0x7fffffff));}catch(const std::exception& e){S4Log("LAN packet handler failed: %s",e.what());}
    }
    server_list::tick();
    party::tick();
}
bool console_command(std::string_view verb,std::string_view args){
    if(verb=="lan_status"){
        const std::lock_guard<std::recursive_mutex> lock(socket_mutex);
        S4Log("LAN: PID %lu, query port %u, socket %s, servers %d",GetCurrentProcessId(),query_socket_port,query_socket==INVALID_SOCKET?"closed":"open",server_list::get_server_count());return true;
    }
    if(verb=="lan_ping"){
        s4::netadr_t address{};
        if(!lan_funcs::NET_StringToAdr(std::string(args).c_str(),&address)){S4Log("Usage: lan_ping <IPv4-or-hostname:query-port>");return true;}
        send(address,"lanPing",std::to_string(GetCurrentProcessId()));return true;
    }
    if(party::console_command(verb,args))return true;
    return server_list::console_command(verb,args);
}
struct component final:client_component{
    void post_start()override{initialize();server_list::initialize();}
    void pre_destroy()override{party::shutdown();server_list::shutdown();shutdown();}
};
}
REGISTER_COMPONENT(network::component)
// main code from s4-mod