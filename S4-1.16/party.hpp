#pragma once
#include "Lan/server_list.hpp"
#include "Lan/session_codec.hpp"
#include <functional>
#include <memory>
namespace s4 {struct PartyData;struct XSESSION_INFO;}
namespace party {
using session_bytes=std::vector<std::uint8_t>;
enum class join_phase {idle,waiting_for_info,queued,invite_requested,failed};
struct connection_state {
    s4::netadr_t host{};
    session_bytes session_info;
    std::string challenge;
    bool queued_online_custom_game=false;
    join_phase phase=join_phase::idle;
    std::uint64_t started=0;
    std::string error;
};
struct host_session {
    server_list::server_info info;
    session_bytes session;
};
struct native_adapter {
    std::size_t session_size=0;
    std::string game_protocol;
    std::function<std::optional<host_session>()> read_host_session;
    std::function<bool(const session_bytes&)> accept_invite;
    std::function<void()> prepare_invite;
    std::function<s4::PartyData*()> active_party;
};
void configure_native_adapter(std::optional<native_adapter> adapter);
bool native_adapter_ready();
s4::PartyData* get_active_party();
std::string session_info_to_bytes(s4::XSESSION_INFO& session);
bool session_info_from_bytes(s4::XSESSION_INFO* session,std::string bytes);
void reset_server_connection_state();
bool connect(const s4::netadr_t& address);
void send_heartbeat();
void tick();
void shutdown();
connection_state status();
void handle_info_response(const s4::netadr_t& address,const utils::info_string& info);
void append_local_session(utils::info_string& info);
bool console_command(std::string_view verb,std::string_view args);
}
