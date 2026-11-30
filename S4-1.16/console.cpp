#include "commands.hpp"
#include "Lua/runtime.hpp"
#include "auth_extensions.hpp"
#include "logger.hpp"
#include "../common.hpp"
#include "postload.hpp"
#include "loot.hpp"
#include "stimboost.hpp"
#include "Weapons/weapons.hpp"
#include <MinHook.h>
#include "Overlay/overlay.hpp"
#include "Overlay/model.hpp"

void mh_init()
{
    S4Log("Initializing MinHook\n");
    const auto status = MH_Initialize();
    if (status == MH_OK || status == MH_ERROR_ALREADY_INITIALIZED)
        S4Log("MinHook initialized successfully\n");
    else {
        S4Log("MinHook initialization failed: %s", MH_StatusToString(status));
        MessageBoxA(0, "Failed to init minhook!", "Fatal error", MB_ICONERROR);
    }
}

HANDLE createConsole()
{
    AllocConsole();
    FILE* stream;
    HANDLE consoleHandle = GetStdHandle(STD_OUTPUT_HANDLE);
    freopen_s(&stream, "CONOUT$", "w", stdout);
    freopen_s(&stream, "CONOUT$", "w", stderr);
    freopen_s(&stream, "CONIN$", "r", stdin);

    SetConsoleTitleA("S4-Client -V (NOT EVEN DONE!) -T5DW & XER0");
    DWORD consoleMode;
    if (GetConsoleMode(consoleHandle, &consoleMode))
        SetConsoleMode(consoleHandle, consoleMode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    return consoleHandle;
}

static std::atomic<bool> console_stopping{false};
static HANDLE command_thread = nullptr;
static bool oneconsole = false;

void ExecuteClientCommand(std::string_view input) { overlay::submit(input); }

void ExecuteClientCommandOnFrame(std::string_view input)
{
    const auto command = client::commands::parse(input);
    switch (command.kind) {
    case client::commands::Kind::Empty: break;
    case client::commands::Kind::Menu: LUI_OpenMenu(command.menu.c_str()); break;
    case client::commands::Kind::PlayerName:
        auth::set_player_name(command.menu);
        S4Log("Player name saved: %s (vg-assets/user/user.json). Restart the game to refresh cached player data.", command.menu.c_str());
        break;
    case client::commands::Kind::LoadWeaponDef: weapons::request_load(); break;
    case client::commands::Kind::DumpWeaponDef: weapons::request_dump(); break;
    case client::commands::Kind::StimBoostSpeed: stimboost::request(command.value); break;
    case client::commands::Kind::StimBoostStatus: stimboost::status(); break;
    case client::commands::Kind::LuaReload: lua::runtime::request_reload(); break;
    case client::commands::Kind::ProgressionPopup: lua::runtime::request_progression_popup(command.menu,static_cast<int>(command.value)); break;
    case client::commands::Kind::LuaDump: lua::runtime::request_dump(command.menu); break;
    case client::commands::Kind::UnlockAll:
        loot::set_enabled(command.menu == "1");
        S4Log("unlockall %d: loot quantity=%d (native Loot.IsOwned unchanged)",
            loot::is_enabled() ? 1 : 0, loot::is_enabled() ? 1 : 0);
        break;
    case client::commands::Kind::Auth: AuthCommand(); break;
    case client::commands::Kind::Help:
        S4Log("Commands: offline | menu <name> | player_name <name> | unlockall <1|0> | stimboostspeed <1.1..3> | dumpweapondef | loadweapondef | auth | lua_reload | lua_dump [all|xp|ranks|weapon_banner|popups|menus|playlists|watch [category]|stop|status|cancel] | rank_popup_test | help | clear | history | dvarinfo | dvarlist | cmdlist | console (other commands use native Cbuf)"); break;
    default: {
        const auto trimmed=input.substr(input.find_first_not_of(" \t\r\n"));
        const auto verb=overlay::lower(trimmed.substr(0,trimmed.find_first_of(" \t")));
        bool reserved=false;for(const char* name:{"offline","menu","player_name","unlockall","stimboostspeed","dumpweapondef","loadweapondef","auth","lua_reload","lua_dump","rank_popup_test","help"})if(verb==name)reserved=true;
        if(reserved)S4Log("Invalid arguments for client command '%s'; use help",verb.c_str());
        else overlay::execute_native(input);
        break;
    }
    }
}

void consoleCommandLoop()
{
    std::string input;
    while (!console_stopping && std::getline(std::cin, input)) {
        if (console_stopping) break;
        try {
            ExecuteClientCommand(input);
        } catch (const std::exception& error) { S4Log("Command failed: %s", error.what()); }
    }
}

static DWORD WINAPI commandLoop(LPVOID)
{
    consoleCommandLoop();
    return 0;
}

DWORD WINAPI console(LPVOID)
{
    if (oneconsole) return 0;
    oneconsole = true;
    createConsole();
    S4Log("S4-Client -V (NOT EVEN DONE!) -T5DW & XER0\n");
    mh_init();
     
     
    command_thread = CreateThread(nullptr, 0, commandLoop, nullptr, 0, nullptr);
    return command_thread ? 0 : 1;
}

void StopComponentConsole()
{
    console_stopping = true;
    if (!command_thread) return;
    for (int attempt = 0; attempt < 40; ++attempt) {
        CancelSynchronousIo(command_thread);
        if (WaitForSingleObject(command_thread, 50) == WAIT_OBJECT_0) {
            CloseHandle(command_thread);
            command_thread = nullptr;
            return;
        }
    }
     
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                      reinterpret_cast<LPCWSTR>(&StopComponentConsole), &self);
    S4Log("Console input did not stop; DLL retained until process exit.\n");
}
