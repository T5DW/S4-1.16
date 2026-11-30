#pragma once
#include <string_view>
#include <string>
#include <vector>
#include <optional>
namespace overlay {
void install();
void shutdown();
void apply_pending();
void inspect_entries(const std::vector<std::string>& names);
void execute_native(std::string_view text);
void submit(std::string_view text);
std::optional<std::string> read_dvar_on_frame(std::string_view name);
void log(std::string_view text);
bool opened();
void toggle();
}
