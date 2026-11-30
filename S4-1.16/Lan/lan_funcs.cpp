#include "lan_funcs.hpp"
#include "network.hpp"
#include "../logger.hpp"
#include <ws2tcpip.h>
#include <limits>
namespace lan_funcs {
const char* NET_ErrorString(){
    thread_local char text[512];const auto error=WSAGetLastError();
    const auto count=FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM|FORMAT_MESSAGE_IGNORE_INSERTS,nullptr,error,0,text,sizeof(text),nullptr);
    if(!count)std::snprintf(text,sizeof(text),"Winsock error %d",error);
    else for(auto i=count;i>0&&(text[i-1]=='\n'||text[i-1]=='\r');--i)text[i-1]=0;
    return text;
}
bool Sys_StringToAdr(const char* text,s4::netadr_t* out){
    if(!out)return false;
    *out={};
    if(!text||!*text||std::strlen(text)>253)return false;
    for(auto p=text;*p;++p)if(static_cast<unsigned char>(*p)<=32||*p==':'||*p==';'||*p=='"')return false;
    const std::string_view input(text);
    if(std::all_of(input.begin(),input.end(),[](unsigned char c){return (c>='0'&&c<='9')||c=='.';})){
        in_addr numeric{};
        if(InetPtonA(AF_INET,text,&numeric)!=1)return false;
    }
    addrinfo hints{};hints.ai_family=AF_INET;hints.ai_socktype=SOCK_DGRAM;addrinfo* result=nullptr;
    if(getaddrinfo(text,nullptr,&hints,&result)!=0||!result)return false;
    const auto* addr=reinterpret_cast<const sockaddr_in*>(result->ai_addr);
    out->type_=s4::netadrtype_t::NA_IP;std::memcpy(out->ip_.data(),&addr->sin_addr,4);freeaddrinfo(result);
    if(out->ip_==std::array<std::uint8_t,4>{255,255,255,255}||out->ip_==std::array<std::uint8_t,4>{0,0,0,0}){*out={};return false;}
    return true;
}
bool NET_StringToAdr(const char* text,s4::netadr_t* out,std::uint16_t default_port){
    if(!out)return false;
    *out={};if(!text||!*text||std::strlen(text)>270||!default_port)return false;
    std::string value(text);const auto colon=value.find(':');int port=default_port;
    if(colon!=std::string::npos){const auto parsed=network::wire::number(std::string_view(value).substr(colon+1),1,65535);if(!parsed)return false;port=*parsed;value.resize(colon);}
    if(!Sys_StringToAdr(value.c_str(),out))return false;
    out->port_=static_cast<std::uint16_t>(port);return true;
}
ULONG Sys_StringToSockaddr(const char* text,sockaddr* out){
    if(!out)return 0;
    std::memset(out,0,sizeof(sockaddr));s4::netadr_t a{};
    if(!Sys_StringToAdr(text,&a))return 0;
    auto* ip=reinterpret_cast<sockaddr_in*>(out);ip->sin_family=AF_INET;std::memcpy(&ip->sin_addr,a.ip_.data(),4);return 1;
}
SOCKET NET_IPSocket(const char* interface_name,int port){
    if(port< -1||port>65535){WSASetLastError(WSAEINVAL);return INVALID_SOCKET;}
    SOCKET socket=::socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);if(socket==INVALID_SOCKET)return socket;
    u_long nonblocking=1;const BOOL broadcast=TRUE;
    if(ioctlsocket(socket,FIONBIO,&nonblocking)==SOCKET_ERROR||setsockopt(socket,SOL_SOCKET,SO_BROADCAST,reinterpret_cast<const char*>(&broadcast),sizeof(broadcast))==SOCKET_ERROR){auto error=WSAGetLastError();closesocket(socket);WSASetLastError(error);return INVALID_SOCKET;}
    sockaddr_in bind_to{};bind_to.sin_family=AF_INET;
    if(interface_name&&*interface_name&&std::strcmp(interface_name,"localhost")!=0&&std::strcmp(interface_name,"0.0.0.0")!=0){
        s4::netadr_t address{};if(!Sys_StringToAdr(interface_name,&address)){closesocket(socket);WSASetLastError(WSAEADDRNOTAVAIL);return INVALID_SOCKET;}
        std::memcpy(&bind_to.sin_addr,address.ip_.data(),4);
    }
    bind_to.sin_port=htons(static_cast<std::uint16_t>(port<0?0:port));
    if(bind(socket,reinterpret_cast<sockaddr*>(&bind_to),sizeof(bind_to))==SOCKET_ERROR){auto error=WSAGetLastError();closesocket(socket);WSASetLastError(error);return INVALID_SOCKET;}
    return socket;
}
void NET_OpenIP(){
    if(network::query_socket!=INVALID_SOCKET)return;
    for(int port=network::query_socket_port_min;port<=network::query_socket_port_max;++port){
        auto socket=NET_IPSocket("0.0.0.0",port);
        if(socket!=INVALID_SOCKET){network::query_socket=socket;network::query_socket_port=static_cast<std::uint16_t>(port);S4Log("LAN: UDP query socket listening on 0.0.0.0:%d",port);return;}
    }
    S4Log("LAN: could not bind UDP ports 26016-26025: %s",NET_ErrorString());
}
int Sys_RecvFrom(SOCKET socket,s4::netadr_t* from,s4::msg_t* message){
    if(socket==INVALID_SOCKET||!from||!message||!message->data_||message->max_size_<=0)return -1;
    *from={};message->cur_size_=0;sockaddr_in address{};int size=sizeof(address);
    const int bytes=recvfrom(socket,reinterpret_cast<char*>(message->data_),message->max_size_,0,reinterpret_cast<sockaddr*>(&address),&size);
    if(bytes<0)return -1;
    if(size!=sizeof(address)||address.sin_family!=AF_INET)return -1;
    from->type_=s4::netadrtype_t::NA_IP;std::memcpy(from->ip_.data(),&address.sin_addr,4);from->port_=ntohs(address.sin_port);message->cur_size_=bytes;return bytes;
}
int Sys_SendTo(SOCKET socket,const char* data,int length,s4::netadr_t to){
    if(socket==INVALID_SOCKET||!data||length<0||length>static_cast<int>(network::wire::max_packet)||!to.port_)return -1;
    if(to.type_==s4::netadrtype_t::NA_BAD)return -1;
    sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(to.port_);
    if(to.type_==s4::netadrtype_t::NA_LOOPBACK)address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    else if(to.type_==s4::netadrtype_t::NA_BROADCAST)address.sin_addr.s_addr=INADDR_BROADCAST;
    else std::memcpy(&address.sin_addr,to.ip_.data(),4);
    return sendto(socket,data,length,0,reinterpret_cast<sockaddr*>(&address),sizeof(address));
}
}
std::string s4::netadr_t::to_string_type_ignorant()const{
    if(type_==s4::netadrtype_t::NA_BAD)return "bad";
    if(type_==s4::netadrtype_t::NA_LOOPBACK)return "127.0.0.1:"+std::to_string(port_);
    return std::to_string(ip_[0])+"."+std::to_string(ip_[1])+"."+std::to_string(ip_[2])+"."+std::to_string(ip_[3])+":"+std::to_string(port_);
}
// main code from s4-mod