#pragma once
#include "../../common.hpp"
#include "types.hpp"
#include "protocol.hpp"
namespace network {
using callback=std::function<void(const s4::netadr_t&,const std::string_view&,int)>;
inline constexpr int query_socket_port_min=26016, query_socket_port_max=26025;
inline SOCKET query_socket=INVALID_SOCKET;
inline std::uint16_t query_socket_port=0;
inline std::string last_error_code,last_error_message;
inline bool should_report_error=false;
bool initialize();
void shutdown();
void pump();
void on(const std::string& command,const callback& callback);
void send(const s4::netadr_t& address,const std::string& command,const std::string& data={},char separator=' ',std::optional<s4::netadrtype_t> type=std::nullopt);
void send_data(const s4::netadr_t& address,const std::string& data,std::optional<s4::netadrtype_t> type=std::nullopt);
const char* net_adr_to_string(const s4::netadr_t& address);
std::uint64_t milliseconds();
bool console_command(std::string_view verb,std::string_view args);
}
// main code from s4-mod