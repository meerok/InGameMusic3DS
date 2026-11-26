/*
 * InGameMusic3DS by Meer - listen to your MP3s while you play.
 *
 * In game:  L+R+Down  play / pause      L+R+Right  next song
 *           L+R+Left  previous song     L+R+Up     show what's playing
 *           L+R+X     volume up         L+R+Y      volume down
 * Press SELECT to open the plugin menu (pick a song, shuffle, volume, rescan).
 */
#include <3ds.h>
#include <CTRPluginFramework.hpp>
#include <string>
#include <vector>
#include "player.h"

namespace CTRPluginFramework
{
    static MenuEntry *volumeEntry = nullptr;
    static MenuEntry *shuffleEntry = nullptr;

    static std::string VolumeName(void) { return "Volume: " + std::to_string(mp_volume()) + "%"; }
    static std::string ShuffleName(void) { return std::string("Shuffle: ") + (mp_shuffle() ? "On" : "Off"); }

    static void ShowNotices(void)
    {
        char msg[96];
        if (mp_take_notice(msg, sizeof(msg)))
            OSD::Notify(msg);
    }

    static void ShowNowPlaying(void)
    {
        int c = mp_current();
        if (c < 0)
            OSD::Notify(mp_is_ready() ? "InGameMusic: nothing playing (L+R+Down)" : "InGameMusic: loading songs...");
        else
            OSD::Notify(std::string(mp_is_playing() ? "Playing: " : "Paused: ") + mp_name(c));
    }

    static void ChangeVolume(int delta)
    {
        mp_set_volume(mp_volume() + delta);
        OSD::Notify("Music volume: " + std::to_string(mp_volume()) + "%");
        if (volumeEntry)
            volumeEntry->Name() = VolumeName();
    }

    /* always-on entry: hotkeys while the game runs */
    static void Hotkeys(MenuEntry *entry)
    {
        (void)entry;
        ShowNotices();
        if (!Controller::IsKeysDown(Key::L | Key::R))
            return;
        if (Controller::IsKeyPressed(Key::DPadDown))  mp_toggle();
        if (Controller::IsKeyPressed(Key::DPadRight)) mp_next();
        if (Controller::IsKeyPressed(Key::DPadLeft))  mp_prev();
        if (Controller::IsKeyPressed(Key::DPadUp))    ShowNowPlaying();
        if (Controller::IsKeyPressed(Key::X))         ChangeVolume(10);
        if (Controller::IsKeyPressed(Key::Y))         ChangeVolume(-10);
    }

    static void PickSong(MenuEntry *entry)
    {
        (void)entry;
        int n = mp_count();
        if (n <= 0)
        {
            MessageBox("InGameMusic3DS", mp_is_ready() ? "No .mp3 files found on your SD card.\nCopy some music to it and choose Rescan."
                                                : "Still looking for your music, try again in a moment.")();
            return;
        }
        std::vector<std::string> names;
        names.reserve(n);
        for (int i = 0; i < n; i++)
            names.push_back(mp_name(i));
        Keyboard kb("Pick a song");
        kb.Populate(names);
        int choice = kb.Open();
        if (choice >= 0)
            mp_play_index(choice);
    }

    static void PickVolume(MenuEntry *entry)
    {
        std::vector<std::string> opts;
        for (int v = 100; v >= 0; v -= 10)
            opts.push_back(std::to_string(v) + "%");
        Keyboard kb("Music volume\n(the game's sound isn't changed)");
        kb.Populate(opts);
        int choice = kb.Open();
        if (choice >= 0)
        {
            mp_set_volume(100 - choice * 10);
            entry->Name() = VolumeName();
        }
    }

    static void ToggleShuffle(MenuEntry *entry)
    {
        mp_set_shuffle(!mp_shuffle());
        entry->Name() = ShuffleName();
    }

    static void InitMenu(PluginMenu &menu)
    {
        MenuEntry *hot = new MenuEntry("Music hotkeys", Hotkeys,
            "Keep this on to control the music in game:\n"
            "L+R+Down  play / pause\n"
            "L+R+Right  next song\n"
            "L+R+Left  previous song\n"
            "L+R+Up  show the current song\n"
            "L+R+X / L+R+Y  volume up / down");
        menu += hot;
        hot->Enable();

        menu += new MenuEntry("Play / pause", nullptr, [](MenuEntry *) { mp_toggle(); }, "Pause or resume the music.");
        menu += new MenuEntry("Pick a song", nullptr, PickSong, "Choose a song from your SD card.");
        menu += new MenuEntry("Next song", nullptr, [](MenuEntry *) { mp_next(); });
        menu += new MenuEntry("Previous song", nullptr, [](MenuEntry *) { mp_prev(); });
        shuffleEntry = new MenuEntry(ShuffleName(), nullptr, ToggleShuffle, "Play songs in a random order.");
        menu += shuffleEntry;
        volumeEntry = new MenuEntry(VolumeName(), nullptr, PickVolume, "Music volume. The console's volume slider changes both.");
        menu += volumeEntry;
        menu += new MenuEntry("Rescan SD card", nullptr, [](MenuEntry *) { mp_rescan(); },
            "Look for .mp3 files again (after adding music).");
    }

    void PatchProcess(FwkSettings &settings)
    {
        (void)settings;
    }

    void OnProcessExit(void)
    {
        mp_exit();     // stop the sound so it doesn't keep looping after the game closes
    }

    int main(void)
    {
        PluginMenu *menu = new PluginMenu("InGameMusic3DS", 1, 0, 0,
            "InGameMusic3DS by Meer\n\n"
            "Listen to the MP3s on your SD card while you play.\n"
            "Hotkeys: hold L+R and press the D-Pad.\n"
            "Uses the song list from the 3DStify app if you have it.");
        menu->SynchronizeWithFrame(true);
        mp_init();
        InitMenu(*menu);
        menu->Run();
        delete menu;
        return 0;
    }
}
