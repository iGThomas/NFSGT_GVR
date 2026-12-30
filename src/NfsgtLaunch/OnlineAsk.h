// OnlineAsk.h - the first-start question about online multiplayer (GVR build standard "online-ask").
// Once per install: "Play online with other players? Yes / No". Yes = [Multiplayer] Mode = online,
// No = off; the answer is kept as [Multiplayer] Asked = yes / no, so it is not asked again (an update
// that brings this question asks existing players once too). Skipped in cabinet mode and when Mode is
// already lan or online. Header only, so Tools\Test\online_ask_test.cpp can try every case.
#pragma once
#include <windows.h>
#include <string.h>

// ask(text, title) returns IDYES or IDNO (MessageBox in the launcher, a stand-in in the test).
typedef int (*AskFn)(const char* text, const char* title);

// Returns what happened: 0 = not asked, 1 = asked, answer Yes, 2 = asked, answer No.
inline int online_first_start_question(const char* ini, AskFn ask)
{
    char v[32] = "";
    GetPrivateProfileStringA("General", "Mode", "game", v, sizeof v, ini);
    if (_stricmp(v, "cabinet") == 0) return 0;                       // a real cabinet: no questions
    GetPrivateProfileStringA("Multiplayer", "Asked", "", v, sizeof v, ini);
    if (v[0]) return 0;                                              // answered before
    GetPrivateProfileStringA("Multiplayer", "Mode", "off", v, sizeof v, ini);
    if (_stricmp(v, "lan") == 0 || _stricmp(v, "online") == 0 || _stricmp(v, "lobby") == 0) {
        WritePrivateProfileStringA("Multiplayer", "Asked", "yes", ini);   // chose multiplayer already
        return 0;
    }
    int r = ask("Play online with other players?\n\n"
                "Yes: you play as usual. When other players are online at the same time,\n"
                "the menus can find them and you race together, like linked arcade cabinets.\n"
                "No: you always race alone against the computer cars.\n\n"
                "Windows may ask to let the game through the firewall: click Allow.\n\n"
                "You can change this later in nfsgt_settings.ini, section [Multiplayer]:\n"
                "Mode = online, lan (your own network) or off.",
                "NFS GT - online multiplayer");
    bool yes = r == IDYES;
    WritePrivateProfileStringA("Multiplayer", "Mode", yes ? "online" : "off", ini);
    WritePrivateProfileStringA("Multiplayer", "Asked", yes ? "yes" : "no", ini);
    return yes ? 1 : 2;
}
