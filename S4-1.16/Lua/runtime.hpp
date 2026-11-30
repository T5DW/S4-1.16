#pragma once
#include <string_view>
namespace lua::runtime {
bool try_install() noexcept;
void shutdown();
void request_reload();
void request_progression_popup(std::string_view weapon={},int level=2);
void request_dump(std::string_view mode);
}
