// The Escape menu's buttons (dao/MainMenu.h).
//
// Notes on the menu: read 2026-11-26 and again 2026-12-07 in mainmenu.gfx as the game takes it
// (packages/core/patch/patch003.erf, decompiled with FFDec 26.3.0), against dev/GUI.md's scenes
// (MainMenu 0x14, opened by "ToggleFullScreenGUIMessage MainMenu") and dev/message_handlers.csv.
// The class MainMenu gives each button its text and its action:
// - ResumeGame_mc: "GameModeController.HideGUIScreen MainMenu".
// - SaveGame_mc: MainMenu.HideContents, "SaveLoad.SetSaveLoadMode 1",
//   "GameModeController.PushGUIScreen SaveLoad". Its init enables it only while
//   SaveLoad.SavingEnabled reads 1, and disables it otherwise.
// - LoadGame_mc: the same with mode 2.
// - Options_mc and Screenshots_mc (the online features): HideContents and PushGUIScreen with
//   Options and GUICommunityFeatures.
// - Exit_mc: Popups.ShowDialogBox with the question and the buttons Exit and Cancel. That is the
//   game's message box: it sets GUIPopupLayer's text, labels and callbacks ("GUI.InvokeCallback
//   mainmenu _root.DialogBoxCallback0" and 1) and sends GUI.ShowDialogBox, so gui::CurrentPopup
//   reads it and gui::PressPopupButton answers it. Exit's callback sends "HideGUIScreen MainMenu"
//   and "GameModeController.ExitToStartMenuMessage".
// HideContents hides _root.Menu_mc, which holds the buttons, and MainMenu.ShowContents shows it
// again as the screen pushed over the menu closes, so Items and Choose ask for Menu_mc shown. A
// button is a SharedLibrary button as the start menu's are (StartMenu.cpp): its text at
// RollOver_mc.ButtonText_MC.TextField.text, `enabled` cleared by Disable, and SimulateButtonPush
// the click, taken only while `enabled`. The buttons sit under clips the movie does not name, so
// they are found by gui::FindParentOf and pressed there.
//
// Seen in play 2026-12-07, Steam's game on Windows 11, a save in Castle Cousland, through the
// Eluvian server: the six buttons under _level0.Menu_mc.instance18, each with its text at that
// path, `_visible` and `enabled` true, Menu_mc shown. Then with examples/mainmenu, a start of the
// game for each: Open in explore mode, the buttons made two frames after the menu came up (Items
// empty before), their six texts read; "savegame" pressed, the save screen up as the full-screen
// interface; "exit" pressed, the game's message box up with "Are you sure you want to quit the game
// in progress and return to the main menu?" and Exit and Cancel, its first button pressed, and the
// game at the start menu; "loadgame" pressed, the save screen up with SaveLoad.Mode 2 and the
// save listed; "playerprofile" pressed, GUICommunityFeatures up; "resume" pressed, the menu closed
// and the game in explore mode. options::Open called in explore mode: the menu opened through
// Open and its Options button pressed through Choose, the Options screen up over it. Save Game
// was not seen disabled.
#include "dao/MainMenu.h"

#include "dao/ClientExoApp.h"
#include "dao/GameModes.h"
#include "dao/Gui.h"
#include "dao/Messages.h"
#include "dao/String.h"

#include <array>
#include <optional>
#include <string>

namespace dao::mainmenu
{

namespace
{

constexpr std::wstring_view kScreen = L"MainMenu";

struct Button
{
    Entry entry;
    std::string_view clip;
};

// From the top, as the menu lays them out.
constexpr std::array<Button, 6> kButtons{{
    {Entry::Resume, "ResumeGame_mc"},
    {Entry::SaveGame, "SaveGame_mc"},
    {Entry::LoadGame, "LoadGame_mc"},
    {Entry::Options, "Options_mc"},
    {Entry::PlayerProfile, "Screenshots_mc"},
    {Entry::Exit, "Exit_mc"},
}};

// The menu's movie while its buttons are shown.
std::optional<gui::Movie> Menu()
{
    if (!Shown())
    {
        return std::nullopt;
    }
    auto menu = gui::ScreenMovie(kScreen);
    if (!menu || !menu->GetBool("_root.Menu_mc._visible").value_or(false))
    {
        return std::nullopt;
    }
    return menu;
}

// The button's path in the movie; nothing when the movie has no such button.
std::optional<std::string> PathOf(gui::Movie &menu, const Button &button)
{
    const auto parent = gui::FindParentOf(menu, button.clip);
    if (!parent)
    {
        return std::nullopt;
    }
    return *parent + "." + std::string(button.clip);
}

Item Read(const gui::Movie &menu, const std::string &path, Entry entry)
{
    Item item;
    item.entry = entry;
    if (const auto label = menu.Get((path + ".RollOver_mc.ButtonText_MC.TextField.text").c_str()))
    {
        item.label = Wide(label->text);
    }
    item.shown = menu.GetBool((path + "._visible").c_str()).value_or(false);
    item.enabled = menu.GetBool((path + ".enabled").c_str()).value_or(false);
    return item;
}

} // namespace

bool Shown()
{
    const auto full = gui::CurrentFullScreen();
    return full && full->name == kScreen;
}

bool Open()
{
    const auto mode = CClientExoApp::CurrentMode();
    return !Shown() && (mode == GameMode::Explore || mode == GameMode::Combat) &&
           messages::SendBinding(L"ToggleFullScreenGUIMessage MainMenu");
}

std::vector<Item> Items()
{
    std::vector<Item> items;
    auto menu = Menu();
    if (!menu)
    {
        return items;
    }
    for (const Button &button : kButtons)
    {
        if (const auto path = PathOf(*menu, button))
        {
            items.push_back(Read(*menu, *path, button.entry));
        }
    }
    return items;
}

Result Choose(Entry entry)
{
    auto menu = Menu();
    if (!menu)
    {
        return Result::NotShown;
    }
    const Button &button = kButtons.at(static_cast<std::size_t>(entry));
    const auto path = PathOf(*menu, button);
    if (!path)
    {
        return Result::NotShown;
    }
    const Item item = Read(*menu, *path, entry);
    if (!item.shown)
    {
        return Result::Hidden;
    }
    if (!item.enabled)
    {
        return Result::Disabled;
    }
    return menu->Invoke((*path + ".SimulateButtonPush").c_str()) ? Result::Chosen : Result::NotShown;
}

} // namespace dao::mainmenu
