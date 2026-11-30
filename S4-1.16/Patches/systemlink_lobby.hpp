#include "../../common.hpp"
#include "../PartyData.hpp"
#pragma once
namespace s4::patches::systemlink_lobby {
bool is_in_lobby();
s4::PartyData* game_party();
void install();
void shutdown();
}
