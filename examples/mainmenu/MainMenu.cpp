// Example: the Escape menu's buttons (dao/MainMenu.h).
//
// Each time the menu opens, its buttons are logged from the top with their texts and whether the
// menu shows each and lets it be pressed. What it logs goes to example_mainmenu.log.
//
// To have it press something, with nobody at the keyboard, put a button's name as
// dao::mainmenu::Name gives it ("resume", "savegame", "options", "exit" ...) in a file named
// example_mainmenu.choose beside the logs before the game starts: the first time the game is in
// explore mode the menu is opened, and the button pressed once it is up. For "exit", the message
// box that asks is logged with its buttons, and its first pressed.
#include "dao/MainMenu.h"
#include "dao/ClientExoApp.h"
#include "dao/Frame.h"
#include "dao/Gui.h"
#include "dao/Log.h"
#include "dao/Plugin.h"
#include "dao/String.h"

#include <spdlog/spdlog.h>

#include <cstdint>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace
{

namespace menu = dao::mainmenu;

std::string g_choice; // the file's line, emptied once acted on
bool g_opened = false;
bool g_answerBox = false; // Exit pressed, its box not yet answered
bool g_waiting = false;   // the menu opened, its buttons not yet logged
std::uint64_t g_openedAt = 0;

std::string_view Said(menu::Result result)
{
    switch (result)
    {
    case menu::Result::Chosen:
        return "chosen";
    case menu::Result::Hidden:
        return "refused: the menu does not show it";
    case menu::Result::Disabled:
        return "refused: the menu shows it disabled";
    default:
        return "refused: the menu is not up";
    }
}

// Each frame from the menu's opening until its buttons are made: they are logged, and the file's
// button pressed.
void LogButtons()
{
    const std::vector<menu::Item> items = menu::Items();
    if (items.empty())
    {
        return;
    }
    g_waiting = false;
    spdlog::info("the menu's buttons, {} frames after it opened:", dao::FrameCount() - g_openedAt);
    for (const menu::Item &item : items)
    {
        spdlog::info("{}: {}{}{}", menu::Name(item.entry), dao::Utf8(item.label), item.shown ? "" : ", hidden",
                     item.enabled ? "" : ", disabled");
    }
    const std::string choice = std::exchange(g_choice, {});
    for (const menu::Item &item : items)
    {
        if (menu::Name(item.entry) == choice)
        {
            const menu::Result result = menu::Choose(item.entry);
            spdlog::info("{}: {}", choice, Said(result));
            g_answerBox = item.entry == menu::Entry::Exit && result == menu::Result::Chosen;
        }
    }
}

void AnswerBox()
{
    const auto box = dao::gui::CurrentPopup();
    if (!box)
    {
        return;
    }
    g_answerBox = false;
    spdlog::info("the box asks: {}", dao::Utf8(box->text));
    for (const dao::gui::Popup::Button &button : box->buttons)
    {
        spdlog::info("  button: {}", dao::Utf8(button.label));
    }
    spdlog::info("its first button pressed: {}", dao::gui::PressPopupButton(0));
}

void Frame()
{
    if (g_waiting)
    {
        LogButtons();
    }
    if (g_answerBox)
    {
        AnswerBox();
    }
    if (!g_choice.empty() && !g_opened && dao::CClientExoApp::CurrentMode() == dao::GameMode::Explore)
    {
        g_opened = true;
        spdlog::info("in explore mode; the menu opened: {}", menu::Open());
    }
}

} // namespace

extern "C" __declspec(dllexport) bool __cdecl DAOLib_Load(const dao::LoaderInfo *info)
{
    dao::OpenLog("example_mainmenu");
    if (info == nullptr || info->apiVersion != dao::kPluginApiVersion || !info->knownExecutable)
    {
        spdlog::error("not the loader or the game this was built for");
        return false;
    }
    std::ifstream file(dao::LogDirectory() / L"example_mainmenu.choose");
    std::getline(file, g_choice);
    dao::OnFrame(&Frame);
    dao::gui::OnFullScreen([](std::wstring_view name, bool shown) {
        spdlog::info("{} {}", dao::Utf8(name), shown ? "opened" : "closed");
        g_waiting = shown && name == L"MainMenu";
        g_openedAt = dao::FrameCount();
    });
    return true;
}
