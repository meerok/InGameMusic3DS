/*
 * InGameMusic3DS by Meer - listen to your MP3s while you play.
 *
 * SELECT opens the music player (the game pauses while it's open).
 * Quick keys in game: hold L+R and press D-Pad Down (play/pause),
 * Right (next) or Left (previous).
 */
#include <3ds.h>
#include <CTRPluginFramework.hpp>
#include <cmath>
#include <string>
#include <vector>
#include "player.h"

namespace CTRPluginFramework
{
    /* ------------------------------------------------------------ look */
    static const Color BG(18, 18, 18);
    static const Color CARD(40, 40, 40);
    static const Color CARD_HI(62, 62, 62);
    static const Color GREEN(30, 215, 96);
    static const Color WHITE(255, 255, 255);
    static const Color GREY(179, 179, 179);
    static const Color DIM(83, 83, 83);
    static const Color BLACK(0, 0, 0);

    static volatile bool openRequested = false;

    static std::string FmtTime(double s)
    {
        if (s < 0) s = 0;
        int t = (int)s;
        char b[16];
        snprintf(b, sizeof(b), "%d:%02d", t / 60, t % 60);
        return b;
    }

    /* cut text to fit a width in pixels (system font) */
    static std::string Fit(const std::string &s, float maxw)
    {
        if (OSD::GetTextWidth(true, s) <= maxw) return s;
        std::string t = s;
        while (!t.empty() && OSD::GetTextWidth(true, t + "...") > maxw)
        {
            t.pop_back();
            while (!t.empty() && (t.back() & 0xC0) == 0x80) t.pop_back();   /* whole UTF-8 characters */
        }
        return t + "...";
    }

    static void SplitName(const std::string &name, std::string &title, std::string &artist)
    {
        size_t p = name.rfind(" - ");
        if (p == std::string::npos) { title = name; artist = ""; }
        else { title = name.substr(0, p); artist = name.substr(p + 3); }
    }

    /* --------------------------------------------------------- shapes */
    static void Disc(const Screen &s, int cx, int cy, int r, const Color &c)
    {
        for (int y = -r; y <= r; y++)
        {
            int w = (int)std::sqrt((float)(r * r - y * y));
            s.DrawRect(cx - w, cy + y, 2 * w + 1, 1, c);
        }
    }

    static void TriRight(const Screen &s, int x, int cy, int h, const Color &c)
    {
        for (int i = 0; i <= h; i++)
        {
            int len = h - std::abs(i - h / 2) * 2;
            if (len > 0) s.DrawRect(x, cy - h / 2 + i, len * 2 / 3 + 1, 1, c);
        }
    }

    static void TriLeft(const Screen &s, int xr, int cy, int h, const Color &c)
    {
        for (int i = 0; i <= h; i++)
        {
            int len = (h - std::abs(i - h / 2) * 2) * 2 / 3 + 1;
            if (len > 1) s.DrawRect(xr - len, cy - h / 2 + i, len, 1, c);
        }
    }

    static void IconPlay(const Screen &s, int cx, int cy, int sz, const Color &c) { TriRight(s, cx - sz / 3, cy, sz, c); }
    static void IconPause(const Screen &s, int cx, int cy, int sz, const Color &c)
    {
        s.DrawRect(cx - sz / 2, cy - sz / 2, sz / 3, sz, c);
        s.DrawRect(cx + sz / 6, cy - sz / 2, sz / 3, sz, c);
    }
    static void IconNext(const Screen &s, int cx, int cy, int sz, const Color &c)
    {
        TriRight(s, cx - sz / 2, cy, sz, c);
        s.DrawRect(cx + sz / 4, cy - sz / 2, 3, sz + 1, c);
    }
    static void IconPrev(const Screen &s, int cx, int cy, int sz, const Color &c)
    {
        TriLeft(s, cx + sz / 2, cy, sz, c);
        s.DrawRect(cx - sz / 4 - 3, cy - sz / 2, 3, sz + 1, c);
    }

    static void Note(const Screen &s, int cx, int cy, int sz, const Color &c)
    {
        Disc(s, cx - sz / 6, cy + sz / 4, sz / 5, c);
        s.DrawRect(cx - sz / 6 + sz / 5 - 3, cy - sz / 2, 3, sz * 3 / 4, c);
        s.DrawRect(cx - sz / 6 + sz / 5 - 3, cy - sz / 2, sz / 3, 3, c);
    }

    static void Bar(const Screen &s, int x, int y, int w, int h, float f, const Color &fill)
    {
        if (f < 0) f = 0;
        if (f > 1) f = 1;
        s.DrawRect(x, y, w, h, DIM);
        int fw = (int)(w * f);
        if (fw > 0) s.DrawRect(x, y, fw, h, fill);
    }

    static void Button(const Screen &s, int x, int y, int w, int h, bool pressed, const Color &c = CARD)
    {
        s.DrawRect(x, y, w, h, pressed ? CARD_HI : c);
    }

    static void TextCenter(const Screen &s, const std::string &t, int cx, int y, const Color &c)
    {
        int w = (int)OSD::GetTextWidth(true, t);
        s.DrawSysfont(t, cx - w / 2, y, c);
    }

    static Color ArtColor(const std::string &name)
    {
        u32 h = 2166136261u;
        for (char ch : name) { h ^= (u8)ch; h *= 16777619u; }
        static const Color pal[] = { Color(80, 56, 160), Color(160, 60, 90), Color(40, 110, 150), Color(30, 120, 80),
                                     Color(170, 100, 40), Color(110, 60, 140), Color(60, 90, 110), Color(150, 50, 50) };
        return pal[h % 8];
    }

    /* ----------------------------------------------------- the player */
    struct Box { int x, y, w, h; bool In(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; } };

    enum Mode { CONTROLS, LIST };

    static const Box R_PREV{ 16, 14, 88, 64 }, R_PLAY{ 116, 14, 88, 64 }, R_NEXT{ 216, 14, 88, 64 };
    static const Box R_MV_DN{ 16, 98, 40, 30 }, R_MV_UP{ 264, 98, 40, 30 };
    static const Box R_GV_DN{ 16, 140, 40, 30 }, R_GV_UP{ 264, 140, 40, 30 };
    static const Box R_SHUF{ 16, 182, 140, 30 }, R_LIST{ 164, 182, 140, 30 };
    static const int LIST_Y = 30, ROW_H = 21, ROWS = 9;

    static void DrawTop(const Screen &t)
    {
        t.DrawRect(0, 0, 400, 240, BG);
        t.DrawSysfont("InGameMusic3DS", 14, 8, GREEN);
        std::string paused = "Game paused";
        t.DrawSysfont(paused, 386 - (int)OSD::GetTextWidth(true, paused), 8, GREY);

        int c = mp_current();
        std::string name = c >= 0 ? mp_name(c) : "";
        std::string title, artist;
        SplitName(name, title, artist);

        /* cover-style square */
        Color art = c >= 0 ? ArtColor(name) : CARD;
        t.DrawRect(16, 38, 104, 104, art);
        Note(t, 68, 90, 54, WHITE);

        if (c < 0)
        {
            t.DrawSysfont(mp_is_ready() ? "Nothing playing" : "Loading your songs...", 136, 52, WHITE);
            t.DrawSysfont(mp_count() ? "Press A or tap play to start" : (mp_is_ready() ? "No .mp3 files on the SD card" : ""), 136, 76, GREY);
        }
        else
        {
            t.DrawSysfont(Fit(title, 248), 136, 46, WHITE);
            if (!artist.empty()) t.DrawSysfont(Fit(artist, 248), 136, 68, GREY);
            std::string st = mp_is_playing() ? "Playing" : "Paused";
            if (mp_shuffle()) st += "  -  Shuffle on";
            t.DrawSysfont(st, 136, 98, mp_is_playing() ? GREEN : GREY);
        }

        double el = mp_elapsed(), du = mp_duration();
        Bar(t, 16, 160, 368, 4, du > 0 ? (float)(el / du) : 0.f, WHITE);
        t.DrawSysfont(FmtTime(el), 16, 170, GREY);
        if (du > 0)
        {
            std::string d = FmtTime(du);
            t.DrawSysfont(d, 384 - (int)OSD::GetTextWidth(true, d), 170, GREY);
        }

        t.DrawSysfont("Music " + std::to_string(mp_volume()) + "%", 16, 208, WHITE);
        std::string g;
        int gs = mp_game_volume_state();
        if (gs < 0) g = "Game sound: can't change in this game";
        else g = "Game sound while playing " + std::to_string(mp_game_volume()) + "%";
        t.DrawSysfont(Fit(g, 250), 384 - (int)OSD::GetTextWidth(true, Fit(g, 250)), 208, gs < 0 ? DIM : GREY);
    }

    static void DrawControls(const Screen &b, int touchX, int touchY, bool touching)
    {
        auto pressed = [&](const Box &r) { return touching && r.In(touchX, touchY); };
        b.DrawRect(0, 0, 320, 240, BG);

        Button(b, R_PREV.x, R_PREV.y, R_PREV.w, R_PREV.h, pressed(R_PREV));
        IconPrev(b, R_PREV.x + R_PREV.w / 2, R_PREV.y + R_PREV.h / 2, 22, WHITE);
        Button(b, R_PLAY.x, R_PLAY.y, R_PLAY.w, R_PLAY.h, pressed(R_PLAY), GREEN);
        if (mp_is_playing()) IconPause(b, R_PLAY.x + R_PLAY.w / 2, R_PLAY.y + R_PLAY.h / 2, 24, BLACK);
        else IconPlay(b, R_PLAY.x + R_PLAY.w / 2 + 3, R_PLAY.y + R_PLAY.h / 2, 26, BLACK);
        Button(b, R_NEXT.x, R_NEXT.y, R_NEXT.w, R_NEXT.h, pressed(R_NEXT));
        IconNext(b, R_NEXT.x + R_NEXT.w / 2, R_NEXT.y + R_NEXT.h / 2, 22, WHITE);

        /* music volume */
        Button(b, R_MV_DN.x, R_MV_DN.y, R_MV_DN.w, R_MV_DN.h, pressed(R_MV_DN));
        TextCenter(b, "-", R_MV_DN.x + R_MV_DN.w / 2, R_MV_DN.y + 6, WHITE);
        Button(b, R_MV_UP.x, R_MV_UP.y, R_MV_UP.w, R_MV_UP.h, pressed(R_MV_UP));
        TextCenter(b, "+", R_MV_UP.x + R_MV_UP.w / 2, R_MV_UP.y + 6, WHITE);
        b.DrawSysfont("Music volume", 64, 96, WHITE);
        b.DrawSysfont(std::to_string(mp_volume()) + "%", 222, 96, GREY);
        Bar(b, 64, 118, 192, 5, mp_volume() / 100.f, GREEN);

        /* game sound */
        int gs = mp_game_volume_state();
        Color gc = gs < 0 ? DIM : WHITE;
        Button(b, R_GV_DN.x, R_GV_DN.y, R_GV_DN.w, R_GV_DN.h, pressed(R_GV_DN));
        TextCenter(b, "-", R_GV_DN.x + R_GV_DN.w / 2, R_GV_DN.y + 6, gc);
        Button(b, R_GV_UP.x, R_GV_UP.y, R_GV_UP.w, R_GV_UP.h, pressed(R_GV_UP));
        TextCenter(b, "+", R_GV_UP.x + R_GV_UP.w / 2, R_GV_UP.y + 6, gc);
        b.DrawSysfont(gs < 0 ? "Game sound (n/a here)" : "Game sound", 64, 138, gc);
        if (gs >= 0) b.DrawSysfont(std::to_string(mp_game_volume()) + "%", 222, 138, GREY);
        Bar(b, 64, 160, 192, 5, mp_game_volume() / 100.f, gs < 0 ? CARD_HI : WHITE);

        Button(b, R_SHUF.x, R_SHUF.y, R_SHUF.w, R_SHUF.h, pressed(R_SHUF), mp_shuffle() ? Color(20, 80, 45) : CARD);
        TextCenter(b, mp_shuffle() ? "Shuffle: On" : "Shuffle: Off", R_SHUF.x + R_SHUF.w / 2, R_SHUF.y + 7, mp_shuffle() ? GREEN : WHITE);
        Button(b, R_LIST.x, R_LIST.y, R_LIST.w, R_LIST.h, pressed(R_LIST));
        TextCenter(b, "Song list", R_LIST.x + R_LIST.w / 2, R_LIST.y + 7, WHITE);

        b.Draw("A Play  </> Skip  ^/v Volume  L/R Game", 8, 220, GREY, BG);
        b.Draw("X Shuffle  Y Songs  B Close", 8, 230, GREY, BG);
    }

    static void DrawList(const Screen &b, int scroll, int sel, bool cursor)
    {
        b.DrawRect(0, 0, 320, 240, BG);
        int n = mp_count();
        b.DrawSysfont("Songs (" + std::to_string(n) + ")", 10, 6, WHITE);
        b.DrawSysfont("B Back", 310 - (int)OSD::GetTextWidth(true, "B Back"), 6, GREY);
        int cur = mp_current();
        for (int r = 0; r < ROWS; r++)
        {
            int i = scroll + r;
            if (i >= n) break;
            int y = LIST_Y + r * ROW_H;
            if (cursor && i == sel) b.DrawRect(4, y, 312, ROW_H - 1, CARD_HI);
            b.DrawSysfont(Fit(mp_name(i), 280), 12, y + 2, i == cur ? GREEN : WHITE);
        }
        if (n > ROWS)
        {
            int track = ROWS * ROW_H;
            int th = track * ROWS / n;
            if (th < 10) th = 10;
            int ty = LIST_Y + (track - th) * scroll / (n - ROWS);
            b.DrawRect(316, LIST_Y, 2, track, CARD);
            b.DrawRect(316, ty, 2, th, GREY);
        }
        if (n == 0) b.DrawSysfont(mp_is_ready() ? "No .mp3 files found." : "Looking for music...", 12, LIST_Y + 4, GREY);
        b.Draw("A Play  ^/v Move  L/R Page  X Rescan  B Back", 8, 230, GREY, BG);
    }

    static void RunPlayer(void)
    {
        Process::Pause();
        Mode mode = CONTROLS;
        int sel = mp_current() >= 0 ? mp_current() : 0, scroll = 0;
        bool touchWas = false;
        int tx = 0, ty = 0, startX = 0, startY = 0, scrollStart = 0;
        bool dragged = false;
        u64 holdTick = 0, lastRepeat = 0;
        u32 holdKey = 0;

        /* swallow the SELECT press that opened us */
        for (int i = 0; i < 30 && Controller::IsKeyDown(Key::Select); i++) { Controller::Update(); Sleep(Milliseconds(16)); }

        bool open = true;
        while (open)
        {
            Controller::Update();
            u32 down = Controller::GetKeysPressed();
            u32 held = Controller::GetKeysDown(false);
            bool touching = Touch::IsDown();
            if (touching) { UIntVector p = Touch::GetPosition(); tx = (int)p.x; ty = (int)p.y; }

            /* key repeat for the D-Pad */
            u32 rep = down;
            u32 dirs = (u32)(Key::DPadUp | Key::DPadDown);
            u64 now = svcGetSystemTick();
            if (held & dirs)
            {
                u32 k = held & dirs;
                if (k != holdKey) { holdKey = k; holdTick = now; lastRepeat = now; }
                else if (now - holdTick > SYSCLOCK_ARM11 * 35 / 100 && now - lastRepeat > SYSCLOCK_ARM11 * 6 / 100)
                { rep |= k; lastRepeat = now; }
            }
            else holdKey = 0;

            int n = mp_count();
            if (mode == CONTROLS)
            {
                if (down & (Key::B | Key::Select | Key::Start)) open = false;
                if (down & Key::A) mp_toggle();
                if (down & Key::DPadRight) mp_next();
                if (down & Key::DPadLeft) mp_prev();
                if (rep & Key::DPadUp) mp_set_volume(mp_volume() + 10);
                if (rep & Key::DPadDown) mp_set_volume(mp_volume() - 10);
                if (down & Key::R) mp_set_game_volume(mp_game_volume() + 10);
                if (down & Key::L) mp_set_game_volume(mp_game_volume() - 10);
                if (down & Key::X) mp_set_shuffle(!mp_shuffle());
                if (down & Key::Y) { mode = LIST; sel = mp_current() >= 0 ? mp_current() : 0; scroll = sel - ROWS / 2; }

                /* a tap acts when the finger lifts on the same button */
                if (!touching && touchWas)
                {
                    if (R_PREV.In(tx, ty)) mp_prev();
                    else if (R_PLAY.In(tx, ty)) mp_toggle();
                    else if (R_NEXT.In(tx, ty)) mp_next();
                    else if (R_MV_DN.In(tx, ty)) mp_set_volume(mp_volume() - 10);
                    else if (R_MV_UP.In(tx, ty)) mp_set_volume(mp_volume() + 10);
                    else if (R_GV_DN.In(tx, ty)) mp_set_game_volume(mp_game_volume() - 10);
                    else if (R_GV_UP.In(tx, ty)) mp_set_game_volume(mp_game_volume() + 10);
                    else if (R_SHUF.In(tx, ty)) mp_set_shuffle(!mp_shuffle());
                    else if (R_LIST.In(tx, ty)) { mode = LIST; sel = mp_current() >= 0 ? mp_current() : 0; scroll = sel - ROWS / 2; }
                }
            }
            else
            {
                if (down & (Key::B | Key::Select)) mode = CONTROLS;
                if (rep & Key::DPadUp) sel--;
                if (rep & Key::DPadDown) sel++;
                if (down & Key::L) sel -= ROWS;
                if (down & Key::R) sel += ROWS;
                if (sel < 0) sel = 0;
                if (sel > n - 1) sel = n - 1;
                if (sel < scroll) scroll = sel;
                if (sel >= scroll + ROWS) scroll = sel - ROWS + 1;
                if ((down & Key::A) && n > 0) { mp_play_index(sel); mode = CONTROLS; }
                if (down & Key::X) { mp_rescan(); sel = 0; scroll = 0; }

                /* drag to scroll, tap to play */
                if (touching && !touchWas) { startX = tx; startY = ty; scrollStart = scroll; dragged = false; }
                if (touching && std::abs(ty - startY) > 8) dragged = true;
                if (touching && dragged) scroll = scrollStart - (ty - startY) / ROW_H;
                if (!touching && touchWas && !dragged && ty >= LIST_Y)
                {
                    int i = scroll + (ty - LIST_Y) / ROW_H;
                    if (i >= 0 && i < n) { sel = i; mp_play_index(i); mode = CONTROLS; }
                }
                if (!touching && touchWas && !dragged && ty < LIST_Y && tx > 240) mode = CONTROLS;
            }
            if (scroll > n - ROWS) scroll = n - ROWS;
            if (scroll < 0) scroll = 0;
            touchWas = touching;
            (void)startX;

            DrawTop(OSD::GetTopScreen());
            if (mode == CONTROLS) DrawControls(OSD::GetBottomScreen(), tx, ty, touching);
            else DrawList(OSD::GetBottomScreen(), scroll, sel, true);
            OSD::SwapBuffers();
            Sleep(Milliseconds(16));
        }

        /* let go of every button before the game sees input again */
        for (int i = 0; i < 120; i++)
        {
            Controller::Update();
            if (Controller::GetKeysDown(false) == 0 && !Touch::IsDown()) break;
            Sleep(Milliseconds(16));
        }
        Process::Play();
    }

    /* runs every frame while the game runs */
    static void GameLoop(MenuEntry *entry)
    {
        (void)entry;
        if (openRequested)
        {
            openRequested = false;
            RunPlayer();
            return;
        }
        char msg[96];
        if (mp_take_notice(msg, sizeof(msg)))
            OSD::Notify(msg, WHITE, Color(20, 80, 45));

        if (Controller::IsKeysDown(Key::L | Key::R))
        {
            if (Controller::IsKeyPressed(Key::DPadDown))  mp_toggle();
            if (Controller::IsKeyPressed(Key::DPadRight)) mp_next();
            if (Controller::IsKeyPressed(Key::DPadLeft))  mp_prev();
        }
    }

    /* SELECT opens our player instead of the usual plugin menu */
    static bool OnMenuOpening(void)
    {
        openRequested = true;
        return false;
    }

    void PatchProcess(FwkSettings &settings)
    {
        (void)settings;
    }

    void OnProcessExit(void)
    {
        mp_exit();     // stops the music thread before the plugin's memory goes away
    }

    int main(void)
    {
        PluginMenu *menu = new PluginMenu("InGameMusic3DS", 1, 1, 0,
            "InGameMusic3DS by Meer\n\nPress SELECT in game to open the music player.");
        menu->SynchronizeWithFrame(true);
        menu->ShowWelcomeMessage(false);
        menu->OnOpening = OnMenuOpening;

        MenuEntry *loop = new MenuEntry("Music", GameLoop, "");
        *menu += loop;
        loop->Enable();

        mp_init();
        OSD::Notify("InGameMusic3DS: press SELECT for music", WHITE, Color(20, 80, 45));
        menu->Run();
        delete menu;
        return 0;
    }
}
