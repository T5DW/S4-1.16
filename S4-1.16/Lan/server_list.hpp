#pragma once
#include "types.hpp"
#include "protocol.hpp"
#include <vector>
#include <optional>
namespace server_list {
struct server_info {
    int clients=0,max_clients=12,bots=0,ping=0;
    std::string host_name,map_name,game_type;
    bool in_game=false,is_private=false;
    s4::netadr_t address{};
    std::uint16_t game_port=0;
    std::uint64_t last_seen=0;
};
bool get_master_server(s4::netadr_t& address);
void configure_master_server(std::optional<s4::netadr_t> address);
void handle_info_response(const s4::netadr_t& address,const utils::info_string& info);
int get_player_count();
int get_server_count();
std::vector<server_info> snapshot();
void initialize();
void shutdown();
void tick();
void refresh();
void query(const s4::netadr_t& address);
void set_host(std::optional<server_info> info);
std::optional<server_info> host_configuration();
bool join(std::string_view target);
bool console_command(std::string_view verb,std::string_view args);
}
