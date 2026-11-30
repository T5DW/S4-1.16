#pragma once
#include "model.hpp"
#include <filesystem>
namespace overlay::preferences {
void initialize();
bool command(std::string_view line);
void toggle_output();
struct FontSelection {std::filesystem::path path;std::string signature;std::size_t count=0;};
FontSelection font_selection();
}
