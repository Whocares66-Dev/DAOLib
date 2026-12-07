// The menu Escape opens in a game (the game calls it MainMenu): its buttons as it shows them, and
// one pressed as a click presses it.
//
//   dao::mainmenu::Open();
//   for (const dao::mainmenu::Item &item : dao::mainmenu::Items())
//       log(item.label, item.enabled);
//   dao::mainmenu::Choose(dao::mainmenu::Entry::SaveGame);
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dao::mainmenu
{

// The menu's buttons, from the top.
enum class Entry : std::uint8_t
{
    Resume,        // closes the menu
    SaveGame,      // opens the save screen; disabled where the game allows no save
    LoadGame,      // opens the load screen
    Options,       // opens the options screen
    PlayerProfile, // opens the online features' screen
    Exit,          // asks, in the game's message box, whether to leave for the start menu
};

// Returns "resume", "savegame", "loadgame", "options", "playerprofile" or "exit", for logging.
constexpr std::string_view Name(Entry entry)
{
    switch (entry)
    {
    case Entry::Resume:
        return "resume";
    case Entry::SaveGame:
        return "savegame";
    case Entry::LoadGame:
        return "loadgame";
    case Entry::Options:
        return "options";
    case Entry::PlayerProfile:
        return "playerprofile";
    default:
        return "exit";
    }
}

// One of the menu's buttons.
struct Item
{
    Entry entry = Entry::Exit;
    std::wstring label;   // the button's text, in the player's language
    bool shown = false;   // the menu draws it
    bool enabled = false; // a click presses it; a disabled one is drawn greyed
};

// Returns whether the menu is the full-screen interface that is up.
//
// Call it, and the rest, on the game thread.
bool Shown();

// Opens the menu as the Escape key does. The game pauses and enters its GUI mode.
// @return false, with nothing done, when the menu is up already or the game is not in its explore
// or combat mode
bool Open();

// Returns the menu's six buttons from the top, as it shows them.
// @return the buttons; empty when the menu is not Shown, in the frames before the menu has made
// its buttons, or while a screen it opened is over it
std::vector<Item> Items();

// What a choice did.
enum class Result : std::uint8_t
{
    Chosen,   // pressed, as a click presses it
    Hidden,   // the menu does not show that button, so nothing was done
    Disabled, // the menu shows that button greyed, so nothing was done
    NotShown, // the menu is not up, or a screen it opened is over it, so nothing was done
};

// Presses one of the menu's buttons, as a click does. Exit puts the menu's question up in the
// game's message box (gui::CurrentPopup); its first button leaves for the start menu.
Result Choose(Entry entry);

} // namespace dao::mainmenu
