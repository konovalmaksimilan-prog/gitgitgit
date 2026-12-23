#pragma once

#include <cstdint>
#include <string>
#include <vector>

class C_CSPlayerPawn;

// larphop shared looks: players on the same server who run larphop see each other's gun skins,
// knife, gloves and agent. No server of ours. CS2's steam_api64.dll (ISteamNetworkingMessages)
// carries the packets. The packet magic stays "LOOT" so a previous build still answers.
// Test without a friend: Settings -> Shared look -> "Preview on bots".
namespace Online
{
    void Tick(C_CSPlayerPawn* localPawn, bool inMatch);
    void Shutdown();

    struct PeerView
    {
        std::string name;
        bool lootline = false;
        int skins = 0;
        bool knife = false;
        bool gloves = false;
        bool agent = false;
        int secondsAgo = -1;
        std::string steam;
    };

    struct LiveState
    {
        int code = 0;   // 0 off, 1 network unavailable, 2 waiting for a match, 3 in a match
        int here = 0;
        int share = 0;
    };

    std::vector<PeerView> Peers();
    std::string Status();
    LiveState State();
}