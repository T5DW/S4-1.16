#pragma once
#include "../lua.hpp"
#include <string_view>
#include <cstddef>
namespace lua::dump {
void request(std::string_view mode);
bool pending()noexcept;
void run_on_ui(lua_State* state);
void observe_chunk(const char* name,const char* data,std::size_t size,int status)noexcept;
void shutdown();
}
