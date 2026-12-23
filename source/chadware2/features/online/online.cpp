#include "online.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../../utils/schema/schema.h"
#include "../skinchanger/item_schema.h"
#include "../skinchanger/skin_application.h"
#include "../skinchanger/knife_model_changer.h"
#include "../skinchanger/glove_changer.h"
#include "../skinchanger/skinchanger.h"
#include "../../config/config.h"
#include "../../interfaces/interfaces.h"
#include "../../profile.h"

#include <cs2/entity/C_CSPlayerPawn/C_CSPlayerPawn.h>
#include <cs2/entity/C_CSWeaponBase/C_CSWeaponBase.h>

namespace
{
#pragma pack(push, 1)
    struct Identity
    {
        int type = 0;
        int size = 0;
        std::uint64_t steamId = 0;
        char rest[120]{};
    };
#pragma pack(pop)
    static_assert(sizeof(Identity) == 136);

    constexpr int IDENTITY_STEAMID = 16;
    constexpr std::size_t MSG_DATA = 0;
    constexpr std::size_t MSG_SIZE = 8;
    constexpr std::size_t MSG_PEER = 16;
    constexpr std::size_t MSG_RELEASE = 184;

    constexpr int SEND_RELIABLE = 8;
    constexpr int RESULT_OK = 1;
    constexpr int CHANNEL = 7417;
    constexpr int kMaxEntities = 4096;

    constexpr std::size_t INFO_SIZE = 1024;
    constexpr std::size_t INFO_END_REASON = 180;
    constexpr std::size_t INFO_END_DEBUG = 184;
    constexpr int STATE_UNREAD = -100;

    using GetInterfaceFn = void* (__cdecl*)();
    using SendFn = int(__cdecl*)(void* self, const Identity* to, const void* data, std::uint32_t size, int flags, int channel);
    using ReceiveFn = int(__cdecl*)(void* self, int channel, void** out, int max);
    using CloseFn = bool(__cdecl*)(void* self, const Identity* who);
    using AcceptFn = bool(__cdecl*)(void* self, const Identity* who);
    using InfoFn = int(__cdecl*)(void* self, const Identity* who, void* info, void* quickStatus);
    using SteamIdFn = std::uint64_t(__cdecl*)(void* user);
    using ReleaseFn = void(__cdecl*)(void* message);

    struct Steam
    {
        bool tried = false;
        bool ok = false;
        void* messages = nullptr;
        void* utils = nullptr;
        bool inProcess = false;
        SendFn send = nullptr;
        ReceiveFn receive = nullptr;
        CloseFn close = nullptr;
        AcceptFn accept = nullptr;
        InfoFn info = nullptr;
        std::uint64_t me = 0;
    } g_steam;

#pragma pack(push, 1)
    struct Header
    {
        char magic[4];
        std::uint8_t version;
        std::uint8_t type;
        std::uint8_t count;
        std::uint8_t flags;
    };

    struct Entry
    {
        std::uint16_t definition;
        std::uint16_t paintKit;
        std::uint32_t seed;
        float wear;
        std::int32_t statTrak;
        std::uint8_t kind;
        std::uint8_t pad[3];
    };
#pragma pack(pop)
    static_assert(sizeof(Header) == 8 && sizeof(Entry) == 20);

    constexpr std::uint8_t VERSION = 2;
    constexpr std::uint8_t KIND_GUN = 0;
    constexpr std::uint8_t KIND_KNIFE = 1;
    constexpr std::uint8_t KIND_GLOVES = 2;
    constexpr std::uint8_t KIND_AGENT = 3;
    constexpr std::uint8_t PACKET_LOADOUT = 1;
    constexpr std::uint8_t FLAG_ANSWER_ME = 1;
    constexpr int MAX_ENTRIES = 64;

    struct Loadout
    {
        std::unordered_map<std::uint16_t, Entry> guns;
        Entry knife{};
        Entry gloves{};
        Entry agent{};

        bool Empty() const { return guns.empty() && !knife.definition && !gloves.definition && !agent.definition; }
    };

    struct Peer
    {
        std::string name;
        std::uint32_t account = 0;
        bool here = false;
        bool lootline = false;
        bool accepted = false;
        ULONGLONG heardAt = 0;
        ULONGLONG sentAt = 0;
        std::uint64_t sentHash = 0;
        Loadout loadout;
        int helloResult = 0;
        int helloAttempts = 0;
        ULONGLONG firstHelloAt = 0;
        ULONGLONG nextHelloAt = 0;
        ULONGLONG nextSessionCheck = 0;
        int state = STATE_UNREAD;
        int endReason = 0;
        int stateLines = 0;
    };

    std::unordered_map<std::uint64_t, Peer> g_peers;
    std::unordered_map<std::uintptr_t, std::uint64_t> g_applied;
    bool g_active = false;

    ULONGLONG g_nextScan = 0;
    ULONGLONG g_nextApply = 0;
    ULONGLONG g_nextView = 0;
    ULONGLONG g_nextReceive = 0;
    ULONGLONG g_nextSend = 0;
    ULONGLONG g_nextSteam = 0;

    std::vector<std::uint8_t> g_packet;
    std::uint64_t g_packetHash = 0;
    std::uint64_t g_lastLoadoutHash = 0;
    Loadout g_mine;

    std::mutex g_viewMutex;
    std::vector<Online::PeerView> g_view;
    std::string g_status = "Off";
    int g_code = 0;
    int g_hereN = 0;
    int g_shareN = 0;

    void SetStatus(const std::string& status)
    {
        const std::lock_guard lock(g_viewMutex);
        g_status = status;
    }

    void SetLive(int code, int here, int share)
    {
        {
            const std::lock_guard lock(g_viewMutex);
            g_code = code;
            g_hereN = here;
            g_shareN = share;
        }

        static ULONGLONG nextFile = 0;
        const ULONGLONG now = GetTickCount64();
        if (now < nextFile)
            return;
        nextFile = now + 1000;
        LarphopProfile::WritePresence(code, here, share);
    }

    void Log(const char* text)
    {
        char line[300];
        snprintf(line, sizeof(line), "online: %s\n", text);
        OutputDebugStringA(line);
    }

    std::uint64_t Hash(const void* data, std::size_t size)
    {
        std::uint64_t hash = 1469598103934665603ull;
        for (std::size_t i = 0; i < size; ++i)
            hash = (hash ^ static_cast<const std::uint8_t*>(data)[i]) * 1099511628211ull;
        return hash;
    }

    bool ResolveSteam()
    {
        if (g_steam.tried)
            return g_steam.ok;

        g_steam.tried = true;
        HMODULE module = GetModuleHandleA("steam_api64.dll");

        if (!module)
        {
            Log("steam_api64.dll isn't loaded - off");
            return false;
        }

        const auto get = [module](const char* name) { return reinterpret_cast<void*>(GetProcAddress(module, name)); };
        const auto messages = reinterpret_cast<GetInterfaceFn>(get("SteamAPI_SteamNetworkingMessages_SteamAPI_v002"));
        const auto user = reinterpret_cast<GetInterfaceFn>(get("SteamAPI_SteamUser_v023"));
        const auto steamId = reinterpret_cast<SteamIdFn>(get("SteamAPI_ISteamUser_GetSteamID"));
        g_steam.send = reinterpret_cast<SendFn>(get("SteamAPI_ISteamNetworkingMessages_SendMessageToUser"));
        g_steam.receive = reinterpret_cast<ReceiveFn>(get("SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel"));
        g_steam.close = reinterpret_cast<CloseFn>(get("SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser"));
        g_steam.accept = reinterpret_cast<AcceptFn>(get("SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser"));
        g_steam.info = reinterpret_cast<InfoFn>(get("SteamAPI_ISteamNetworkingMessages_GetSessionConnectionInfo"));

        if (!messages || !user || !steamId || !g_steam.send || !g_steam.receive || !g_steam.close)
        {
            Log("Steam's networking functions are missing - off");
            return false;
        }

        __try
        {
            g_steam.messages = messages();
            void* steamUser = user();
            g_steam.me = steamUser ? steamId(steamUser) : 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g_steam.messages = nullptr;
        }

        g_steam.ok = g_steam.messages && g_steam.me;
        char line[220];
        snprintf(line, sizeof(line), "Steam P2P %s (your SteamID %llu)",
            g_steam.ok ? "ready" : "not available - off",
            static_cast<unsigned long long>(g_steam.me));
        Log(line);
        return g_steam.ok;
    }

    int SendTo(std::uint64_t steamId, const std::vector<std::uint8_t>& packet)
    {
        Identity to{};
        to.type = IDENTITY_STEAMID;
        to.size = 8;
        to.steamId = steamId;

        __try
        {
            if (!g_steam.send || !g_steam.messages || packet.empty())
                return 0;
            return g_steam.send(g_steam.messages, &to, packet.data(), static_cast<std::uint32_t>(packet.size()), SEND_RELIABLE, CHANNEL);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return 0;
        }
    }

    void AcceptFrom(std::uint64_t steamId)
    {
        if (!g_steam.accept)
            return;

        Identity who{};
        who.type = IDENTITY_STEAMID;
        who.size = 8;
        who.steamId = steamId;

        __try
        {
            g_steam.accept(g_steam.messages, &who);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    bool ReadSession(const Identity& who, std::uint8_t* info, int& state)
    {
        __try
        {
            state = g_steam.info(g_steam.messages, &who, info, nullptr);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    int SessionState(std::uint64_t steamId, int& endReason, char* debug, std::size_t debugSize)
    {
        endReason = 0;
        debug[0] = 0;

        if (!g_steam.info)
            return STATE_UNREAD;

        Identity who{};
        who.type = IDENTITY_STEAMID;
        who.size = 8;
        who.steamId = steamId;
        alignas(8) std::uint8_t info[INFO_SIZE]{};
        int state = STATE_UNREAD;

        if (!ReadSession(who, info, state))
            return STATE_UNREAD;

        endReason = *reinterpret_cast<const int*>(info + INFO_END_REASON);
        snprintf(debug, debugSize, "%.*s", 127, reinterpret_cast<const char*>(info + INFO_END_DEBUG));
        return state;
    }

    const char* StateText(int state)
    {
        switch (state)
        {
        case 0: return "no session";
        case 1: return "connecting";
        case 2: return "finding a route";
        case 3: return "connected";
        case 4: return "closed by them";
        case 5: return "problem on your side";
        case -1: case -2: case -3: return "closing";
        default: return "unknown";
        }
    }

    void CloseWith(std::uint64_t steamId)
    {
        if (!g_steam.close || !g_steam.messages)
            return;

        Identity who{};
        who.type = IDENTITY_STEAMID;
        who.size = 8;
        who.steamId = steamId;

        __try
        {
            g_steam.close(g_steam.messages, &who);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    Entry MakeEntry(std::uint8_t kind, std::uint16_t definition, const Config::item_skin_t* skin)
    {
        Entry entry{};
        entry.kind = kind;
        entry.definition = definition;
        entry.statTrak = -1;

        if (skin && skin->enabled && skin->paintKit > 0)
        {
            entry.paintKit = static_cast<std::uint16_t>(std::clamp(skin->paintKit, 0, 65535));
            entry.seed = static_cast<std::uint32_t>((std::max)(skin->seed, 0));
            entry.wear = std::clamp(skin->wear, 0.0f, 1.0f);
            entry.statTrak = skin->statTrakEnabled ? (std::max)(skin->statTrakKills, 0) : -1;
        }

        return entry;
    }

    template <typename Map>
    const Config::item_skin_t* SkinOf(const Map& map, std::uint16_t definition)
    {
        const auto it = map.find(definition);
        return it != map.end() ? &it->second : nullptr;
    }

    void BuildPacket()
    {
        const Config::skin_changer_t& loadout = Config::GameLive();
        std::vector<Entry> entries;
        Loadout fresh;

        if (loadout.enabled)
        {
            for (const auto& [definition, skin] : loadout.weapons)
            {
                if (!skin.enabled || skin.paintKit <= 0 || entries.size() >= static_cast<std::size_t>(MAX_ENTRIES - 3))
                    continue;

                const Entry entry = MakeEntry(KIND_GUN, definition, &skin);
                entries.push_back(entry);
                fresh.guns[definition] = entry;
            }

            if (loadout.knifeDefinition >= 500)
            {
                fresh.knife = MakeEntry(KIND_KNIFE, loadout.knifeDefinition, SkinOf(loadout.knives, loadout.knifeDefinition));
                entries.push_back(fresh.knife);
            }

            const ItemDefinitionInfo* gloves = loadout.gloveDefinition ? Skins::g_ItemSchema.GetItem(loadout.gloveDefinition) : nullptr;

            if (gloves && gloves->isGlove)
            {
                fresh.gloves = MakeEntry(KIND_GLOVES, loadout.gloveDefinition, SkinOf(loadout.gloves, loadout.gloveDefinition));
                entries.push_back(fresh.gloves);
            }

            const ItemDefinitionInfo* agent = loadout.agentDefinition ? Skins::g_ItemSchema.GetItem(loadout.agentDefinition) : nullptr;

            if (agent && agent->isAgent && agent->hasUsableAgentModel)
            {
                fresh.agent = MakeEntry(KIND_AGENT, loadout.agentDefinition, nullptr);
                entries.push_back(fresh.agent);
            }
        }

        std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
            return a.kind != b.kind ? a.kind < b.kind : a.definition < b.definition;
            });

        const std::uint64_t loadoutHash = Hash(entries.data(), entries.size() * sizeof(Entry));
        if (loadoutHash == g_lastLoadoutHash && !g_packet.empty())
            return;

        g_lastLoadoutHash = loadoutHash;
        g_mine = std::move(fresh);

        Header header{ { 'L', 'O', 'O', 'T' }, VERSION, PACKET_LOADOUT, static_cast<std::uint8_t>(entries.size()), 0 };
        g_packet.resize(sizeof(Header) + entries.size() * sizeof(Entry));
        std::memcpy(g_packet.data(), &header, sizeof(header));
        if (!entries.empty())
            std::memcpy(g_packet.data() + sizeof(Header), entries.data(), entries.size() * sizeof(Entry));

        g_packetHash = Hash(g_packet.data() + sizeof(Header), g_packet.size() - sizeof(Header));
    }

    std::vector<std::uint8_t> WithFlags(std::uint8_t flags)
    {
        std::vector<std::uint8_t> packet = g_packet;
        reinterpret_cast<Header*>(packet.data())->flags = flags;
        return packet;
    }

    void Answer(std::uint64_t steamId, Peer& peer, std::uint8_t flags, ULONGLONG now)
    {
        const int result = SendTo(steamId, WithFlags(flags));
        peer.sentAt = now;

        if (result == RESULT_OK)
            peer.sentHash = g_packetHash;

        if (!(flags & FLAG_ANSWER_ME))
            return;

        peer.helloResult = result;
        if (!peer.firstHelloAt)
            peer.firstHelloAt = now;
    }

    void CheckSession(std::uint64_t steamId, Peer& peer, ULONGLONG now)
    {
        if (peer.lootline || !peer.firstHelloAt || now < peer.nextSessionCheck)
            return;

        peer.nextSessionCheck = now + 30000;

        if (now - peer.firstHelloAt < 10000)
            return;

        int endReason = 0;
        char debug[128];
        const int state = SessionState(steamId, endReason, debug, sizeof(debug));

        if (state == peer.state && endReason == peer.endReason)
            return;

        peer.state = state;
        peer.endReason = endReason;

        if (peer.stateLines >= 4)
            return;

        ++peer.stateLines;
        char line[260];
        snprintf(line, sizeof(line), "no answer from %s yet - session state: %s (%d)",
            peer.name.empty() ? "a player" : peer.name.c_str(), StateText(state), state);
        Log(line);
    }

    void ScanPlayers()
    {
        const std::uint32_t steamOffset = SchemaFinder::GetCached<hash_32_fnv1a_const("CBasePlayerController->m_steamID")>();
        const std::uint32_t nameOffset = SchemaFinder::GetCached<hash_32_fnv1a_const("CBasePlayerController->m_iszPlayerName")>();
        const std::uint32_t pawnOffset = SchemaFinder::GetCached<hash_32_fnv1a_const("CCSPlayerController->m_hPlayerPawn")>();

        for (auto& [id, peer] : g_peers)
            peer.here = false;

        if (!steamOffset || !I::GameEntity || !I::GameEntity->Instance)
            return;

        for (int i = 1; i <= kMaxEntities; ++i)
        {
            C_BaseEntity* entity = I::GameEntity->Instance->Get<C_BaseEntity>(i);
            if (!entity)
                continue;

            bool isController = false;
            std::uint64_t steamId = 0;

            __try
            {
                const auto* controller = reinterpret_cast<const std::uint8_t*>(entity);

                if (pawnOffset)
                {
                    const CBaseHandle pawnHandle = *reinterpret_cast<const CBaseHandle*>(controller + pawnOffset);
                    if (pawnHandle.valid())
                    {
                        C_CSPlayerPawn* pawn = I::GameEntity->Instance->Get<C_CSPlayerPawn>(pawnHandle);
                        if (pawn && I::GameEntity->Instance->Get<C_BaseEntity>(pawn->m_hController()) == entity)
                            isController = true;
                    }
                }

                if (!isController)
                {
                    steamId = *reinterpret_cast<const std::uint64_t*>(controller + steamOffset);
                    if ((steamId >> 52) == 0x011)
                        isController = true;
                }
                else
                {
                    steamId = *reinterpret_cast<const std::uint64_t*>(controller + steamOffset);
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                isController = false;
            }

            if (!isController || steamId == 0 || steamId == g_steam.me || (steamId >> 52) != 0x011)
                continue;

            Peer& peer = g_peers[steamId];
            peer.here = true;
            peer.account = static_cast<std::uint32_t>(steamId & 0xFFFFFFFFull);
            if (!peer.accepted)
            {
                AcceptFrom(steamId);
                peer.accepted = true;
            }

            if (nameOffset)
            {
                char name[64]{};
                __try
                {
                    std::memcpy(name, reinterpret_cast<const std::uint8_t*>(entity) + nameOffset, sizeof(name) - 1);
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    name[0] = 0;
                }
                peer.name = name;
            }
        }
    }

    const char* Take(std::uint64_t steamId, const std::uint8_t* data, int size, ULONGLONG now)
    {
        if (!data || size < static_cast<int>(sizeof(Header)))
            return "too short";

        Header header;
        std::memcpy(&header, data, sizeof(header));

        if (std::memcmp(header.magic, "LOOT", 4) != 0)
            return "not a Lootline packet";

        if (header.version != VERSION)
            return "another Online version";

        if (header.type != PACKET_LOADOUT || header.count > MAX_ENTRIES || size != static_cast<int>(sizeof(Header) + header.count * sizeof(Entry)))
            return "a broken packet";

        Peer& peer = g_peers[steamId];

        if (!peer.accepted)
        {
            AcceptFrom(steamId);
            peer.accepted = true;
        }

        const bool firstTime = !peer.lootline;
        peer.lootline = true;
        peer.heardAt = now;
        peer.account = static_cast<std::uint32_t>(steamId & 0xFFFFFFFFull);
        peer.loadout = {};

        for (int i = 0; i < header.count; ++i)
        {
            Entry entry;
            std::memcpy(&entry, data + sizeof(Header) + static_cast<std::size_t>(i) * sizeof(Entry), sizeof(entry));

            if (entry.definition == 0 || entry.paintKit > 20000 || !std::isfinite(entry.wear) || entry.wear < 0.0f || entry.wear > 1.0f ||
                entry.seed > 100000 || entry.statTrak > 9999999 || entry.statTrak < -1)
                continue;

            const ItemDefinitionInfo* info = Skins::g_ItemSchema.GetItem(entry.definition);
            if (!info)
                continue;

            if (entry.kind == KIND_GUN && entry.paintKit > 0 && !info->isKnife && !info->isGlove && !info->isAgent)
                peer.loadout.guns[entry.definition] = entry;
            else if (entry.kind == KIND_KNIFE && info->isKnife && entry.definition >= 500)
                peer.loadout.knife = entry;
            else if (entry.kind == KIND_GLOVES && info->isGlove)
                peer.loadout.gloves = entry;
            else if (entry.kind == KIND_AGENT && info->isAgent && info->hasUsableAgentModel && entry.paintKit == 0)
                peer.loadout.agent = entry;
        }

        if (firstTime)
        {
            char line[220];
            snprintf(line, sizeof(line), "%s runs Online - %d gun skin(s), knife %u, gloves %u, agent %u (0 = none)",
                peer.name.empty() ? "a player" : peer.name.c_str(), static_cast<int>(peer.loadout.guns.size()),
                static_cast<unsigned>(peer.loadout.knife.definition), static_cast<unsigned>(peer.loadout.gloves.definition),
                static_cast<unsigned>(peer.loadout.agent.definition));
            Log(line);
        }

        if ((header.flags & FLAG_ANSWER_ME) && (firstTime || now - peer.sentAt > 5000) && !g_packet.empty())
            Answer(steamId, peer, 0, now);

        return nullptr;
    }

    int ReceiveSome(void* from, void** messages, int max)
    {
        __try
        {
            return g_steam.receive(from, CHANNEL, messages, max);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return 0;
        }
    }

    bool ReadMessage(void* message, std::uint64_t& from, const std::uint8_t*& data, int& size)
    {
        __try
        {
            const auto* raw = static_cast<const std::uint8_t*>(message);
            const auto* peer = reinterpret_cast<const Identity*>(raw + MSG_PEER);
            from = peer->type == IDENTITY_STEAMID ? peer->steamId : 0;
            data = *reinterpret_cast<const std::uint8_t* const*>(raw + MSG_DATA);
            size = *reinterpret_cast<const int*>(raw + MSG_SIZE);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool CopySafe(void* to, const void* from, std::size_t size)
    {
        __try
        {
            std::memcpy(to, from, size);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    void ReleaseMessage(void* message)
    {
        __try
        {
            if (auto release = *reinterpret_cast<ReleaseFn*>(static_cast<std::uint8_t*>(message) + MSG_RELEASE))
                release(message);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    void Receive(ULONGLONG now)
    {
        if (!g_steam.receive || !g_steam.messages)
            return;

        void* messages[32];

        for (int round = 0; round < 4; ++round)
        {
            const int count = ReceiveSome(g_steam.messages, messages, 32);
            if (count <= 0 || count > 32)
                break;

            for (int i = 0; i < count; ++i)
            {
                std::uint64_t from = 0;
                const std::uint8_t* data = nullptr;
                int size = 0;
                const char* why = "unreadable";

                if (ReadMessage(messages[i], from, data, size) && from && from != g_steam.me && size > 0 && size <= 4096)
                {
                    std::vector<std::uint8_t> copy(static_cast<std::size_t>(size));
                    why = CopySafe(copy.data(), data, static_cast<std::size_t>(size)) ? Take(from, copy.data(), size, now) : "unreadable";
                }

                (void)why;
                ReleaseMessage(messages[i]);
            }

            if (count < 32)
                break;
        }
    }

    void SendDue(ULONGLONG now)
    {
        if (g_packet.empty())
            return;

        for (auto& [steamId, peer] : g_peers)
        {
            if (!peer.here)
                continue;

            if (!peer.lootline)
            {
                if (peer.nextHelloAt == 0)
                    peer.nextHelloAt = now + 1500 + (steamId % 2000);

                if (now >= peer.nextHelloAt)
                {
                    Answer(steamId, peer, FLAG_ANSWER_ME, now);
                    ++peer.helloAttempts;

                    ULONGLONG wait = 10000;
                    if (peer.helloAttempts >= 2) wait = 30000;
                    if (peer.helloAttempts >= 4) wait = 120000;
                    if (peer.helloAttempts >= 6) wait = 300000;
                    peer.nextHelloAt = now + wait;
                }
            }
            else if ((peer.sentHash != g_packetHash || now - peer.sentAt >= 60000) && now - peer.sentAt >= 1500)
            {
                Answer(steamId, peer, 0, now);
            }
        }
    }

    C_EconItemView* ItemOf(C_CSWeaponBase* weapon)
    {
        C_AttributeContainer* attributes = weapon ? weapon->m_AttributeManager() : nullptr;
        return attributes ? attributes->m_Item() : nullptr;
    }

    const Loadout* LoadoutOfController(const std::uint8_t* controller, bool bots)
    {
        const std::uint32_t steamOffset = SchemaFinder::GetCached<hash_32_fnv1a_const("CBasePlayerController->m_steamID")>();

        if (!controller || !steamOffset)
            return nullptr;

        const std::uint64_t steamId = *reinterpret_cast<const std::uint64_t*>(controller + steamOffset);

        if (steamId == 0)
            return bots && !g_mine.Empty() ? &g_mine : nullptr;

        if (steamId == g_steam.me)
            return nullptr;

        const auto it = g_peers.find(steamId);
        return it != g_peers.end() && it->second.lootline && !it->second.loadout.Empty() ? &it->second.loadout : nullptr;
    }

    const Loadout* SkinsFor(C_CSWeaponBase* weapon, C_CSPlayerPawn* localPawn, const std::unordered_map<std::uint32_t, const Peer*>& byAccount, bool bots)
    {
        const std::uint32_t ownerOffset = SchemaFinder::GetCached<hash_32_fnv1a_const("C_EconEntity->m_OriginalOwnerXuidLow")>();
        const std::uint32_t mine = static_cast<std::uint32_t>(g_steam.me & 0xFFFFFFFFull);

        C_BaseEntity* holder = I::GameEntity->Instance->Get<C_BaseEntity>(weapon->m_hOwnerEntity());

        if (holder)
        {
            if (holder == localPawn)
                return nullptr;

            auto* pawn = static_cast<C_CSPlayerPawn*>(holder);
            return LoadoutOfController(reinterpret_cast<const std::uint8_t*>(I::GameEntity->Instance->Get<C_BaseEntity>(pawn->m_hController())), bots);
        }

        if (!ownerOffset)
            return nullptr;

        const std::uint32_t owner = *reinterpret_cast<const std::uint32_t*>(reinterpret_cast<const std::uint8_t*>(weapon) + ownerOffset);

        if (owner == 0 || owner == mine)
            return nullptr;

        const auto it = byAccount.find(owner);
        return it != byAccount.end() ? &it->second->loadout : nullptr;
    }

    struct KnifeOriginal
    {
        std::uint16_t definition = 0;
        std::uint32_t subclass = 0;
        int quality = 0;
    };

    std::unordered_map<std::uintptr_t, KnifeOriginal> g_knives;

    bool HudCopyNew(C_CSWeaponBase* weapon, C_CSPlayerPawn* localPawn, std::uintptr_t key, bool spectating, std::uint32_t& handle)
    {
        (void)weapon; (void)localPawn; (void)key; (void)spectating;
        handle = 0xFFFFFFFFu;
        return false;
    }

    Config::item_skin_t ConfigOf(const Entry& entry)
    {
        Config::item_skin_t config{};
        config.enabled = true;
        config.paintKit = entry.paintKit;
        config.seed = static_cast<int>(entry.seed);
        config.wear = (std::max)(entry.wear, 0.0001f);
        config.statTrakEnabled = entry.statTrak >= 0;
        config.statTrakKills = (std::max)(entry.statTrak, 0);
        return config;
    }

    void KnifeOn(C_CSWeaponBase* weapon, C_EconItemView* item, const Loadout* loadout, C_CSPlayerPawn* localPawn, std::uintptr_t key, bool spectating, int& budget)
    {
        const Entry* knife = loadout && loadout->knife.definition ? &loadout->knife : nullptr;
        const auto original = g_knives.find(key);
        const auto appliedIt = g_applied.find(key);

        if (!knife)
        {
            if ((original != g_knives.end() || appliedIt != g_applied.end()) && budget-- > 0)
            {
                if (weapon->m_nFallbackPaintKit() > 0)
                    SkinApplication::ApplyDefault(weapon, item, localPawn, SkinApplication::ItemKind::Knife);

                if (original != g_knives.end())
                {
                    KnifeModelChanger::Apply(weapon, item, original->second.definition);
                    g_knives.erase(original);
                }

                if (appliedIt != g_applied.end())
                    g_applied.erase(appliedIt);
            }
            return;
        }

        if (item->m_iItemDefinitionIndex() != knife->definition)
        {
            if (!KnifeModelChanger::IsKnifeDefinition(item->m_iItemDefinitionIndex()) || budget-- <= 0)
                return;

            if (original == g_knives.end())
                g_knives[key] = { item->m_iItemDefinitionIndex(), static_cast<std::uint32_t>(weapon->m_nSubclassID()), item->m_iEntityQuality() };

            if (KnifeModelChanger::Apply(weapon, item, knife->definition) && appliedIt != g_applied.end())
                g_applied.erase(appliedIt);
            return;
        }

        if (knife->paintKit == 0)
        {
            if (appliedIt != g_applied.end() && budget-- > 0)
            {
                SkinApplication::ApplyDefault(weapon, item, localPawn, SkinApplication::ItemKind::Knife);
                g_applied.erase(appliedIt);
            }
            return;
        }

        const Config::item_skin_t config = ConfigOf(*knife);
        const std::uint64_t hash = Hash(knife, sizeof(*knife));
        std::uint32_t hud = 0xFFFFFFFFu;
        HudCopyNew(weapon, localPawn, key, spectating, hud);

        if (appliedIt != g_applied.end() && appliedIt->second == hash &&
            !SkinApplication::NeedsUpdate(weapon, item, config, false, SkinApplication::ItemKind::Knife))
            return;

        if (budget-- <= 0)
            return;

        SkinApplication::Apply(weapon, item, config, localPawn, SkinApplication::ItemKind::Knife);
        g_applied[key] = hash;
    }

    bool TryGetWeaponItem(C_BaseEntity* entity, C_EconItemView*& outItem)
    {
        outItem = nullptr;
        __try
        {
            auto* weapon = reinterpret_cast<C_CSWeaponBase*>(entity);
            C_EconItemView* item = ItemOf(weapon);
            if (!item)
                return false;

            const std::uint16_t def = item->m_iItemDefinitionIndex();
            if (def == 0 || def == 0xFFFF)
                return false;

            if (!Skins::g_ItemSchema.GetItem(def))
                return false;

            outItem = item;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    std::vector<int> g_weaponSlots;
    ULONGLONG g_slotsAt = 0;

    void CollectWeaponSlots(bool force)
    {
        const ULONGLONG now = GetTickCount64();
        if (!force && now - g_slotsAt < 100)
            return;
        g_slotsAt = now;
        g_weaponSlots.clear();
        for (int i = 1; i <= kMaxEntities; ++i)
        {
            C_BaseEntity* entity = I::GameEntity->Instance->Get<C_BaseEntity>(i);
            if (!entity)
                continue;
            C_EconItemView* item = nullptr;
            if (TryGetWeaponItem(entity, item))
                g_weaponSlots.push_back(i);
        }
    }

    void ApplyAll(C_CSPlayerPawn* localPawn, bool clearAll)
    {
        if (!localPawn || !I::GameEntity || !I::GameEntity->Instance)
            return;

        const bool bots = !clearAll && Config::onlineBots;
        std::unordered_map<std::uint32_t, const Peer*> byAccount;

        if (!clearAll)
            for (const auto& [id, peer] : g_peers)
                if (peer.lootline && !peer.loadout.Empty())
                    byAccount[peer.account] = &peer;

        if (!clearAll && byAccount.empty() && !bots && g_applied.empty() && g_knives.empty())
            return; // нечего применять — не сканируем 4096 сущностей

        CollectWeaponSlots(clearAll);
        std::vector<C_CSWeaponBase*> weapons;
        weapons.reserve(g_weaponSlots.size());
        for (int slot : g_weaponSlots)
        {
            C_BaseEntity* entity = I::GameEntity->Instance->Get<C_BaseEntity>(slot);
            if (!entity)
                continue;
            C_EconItemView* item = nullptr;
            if (TryGetWeaponItem(entity, item))
                weapons.push_back(reinterpret_cast<C_CSWeaponBase*>(entity));
        }

        std::unordered_set<std::uintptr_t> seen;
        int budget = 48;
        const bool spectating = !clearAll && localPawn->m_iHealth() <= 0;

        for (C_CSWeaponBase* weapon : weapons)
        {
            C_EconItemView* item = ItemOf(weapon);
            const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(weapon);

            if (!item)
                continue;

            seen.insert(key);
            const std::uint16_t definition = item->m_iItemDefinitionIndex();
            const ItemDefinitionInfo* info = Skins::g_ItemSchema.GetItem(definition);

            if (!info)
                continue;

            const Loadout* loadout = clearAll ? nullptr : SkinsFor(weapon, localPawn, byAccount, bots);
            C_CSPlayerPawn* visualPawn = localPawn;
            if (C_BaseEntity* holder = I::GameEntity->Instance->Get<C_BaseEntity>(weapon->m_hOwnerEntity()))
            {
                if (holder != localPawn)
                    visualPawn = static_cast<C_CSPlayerPawn*>(holder);
            }

            if (info->isKnife)
            {
                KnifeOn(weapon, item, loadout, visualPawn, key, spectating, budget);
                continue;
            }

            const auto entryIt = loadout ? loadout->guns.find(definition) : decltype(loadout->guns.end()){};
            const bool has = loadout && entryIt != loadout->guns.end();
            const auto appliedIt = g_applied.find(key);

            if (!has)
            {
                if (appliedIt != g_applied.end() && budget-- > 0)
                {
                    SkinApplication::ApplyDefault(weapon, item, visualPawn, SkinApplication::ItemKind::Weapon);
                    g_applied.erase(appliedIt);
                }
                continue;
            }

            const Entry& entry = entryIt->second;
            const Config::item_skin_t config = ConfigOf(entry);
            const std::uint64_t hash = Hash(&entry, sizeof(entry));
            std::uint32_t hud = 0xFFFFFFFFu;
            HudCopyNew(weapon, localPawn, key, spectating, hud);

            if (appliedIt != g_applied.end() && appliedIt->second == hash &&
                !SkinApplication::NeedsUpdate(weapon, item, config, false, SkinApplication::ItemKind::Weapon))
                continue;

            if (budget-- <= 0)
                continue;

            SkinApplication::Apply(weapon, item, config, visualPawn, SkinApplication::ItemKind::Weapon);
            g_applied[key] = hash;
        }

        for (auto it = g_applied.begin(); it != g_applied.end();)
            it = seen.count(it->first) ? std::next(it) : g_applied.erase(it);

        for (auto it = g_knives.begin(); it != g_knives.end();)
            it = seen.count(it->first) ? std::next(it) : g_knives.erase(it);
    }

    struct PawnLook
    {
        bool seen = false;
        float spawnTime = -1.0f;
        std::uint64_t glovesHash = 0;
        int gloveRepeats = 0;
        std::uint16_t agent = 0;
        std::string ownModel;
        int agentTries = 0;
        std::uint16_t failedAgent = 0;
    };

    std::unordered_map<std::uintptr_t, PawnLook> g_pawns;

    bool EndsWith(const std::string& s, const char* suffix)
    {
        const std::size_t len = std::strlen(suffix);
        return s.size() >= len && s.compare(s.size() - len, len, suffix) == 0;
    }

    bool IsErrorModel(const std::string& model)
    {
        return model == "models/dev/error.vmdl" || EndsWith(model, "/error.vmdl");
    }

    void GlovesOn(C_CSPlayerPawn* pawn, PawnLook& look, const Loadout* loadout, int& budget)
    {
        C_EconItemView* item = pawn->m_EconGloves();
        if (!item)
            return;

        const Entry* gloves = loadout && loadout->gloves.definition ? &loadout->gloves : nullptr;

        if (!gloves)
        {
            if (look.glovesHash && budget-- > 0)
            {
                GloveChanger::ApplyTo(pawn, 0, 0, 0, 0.0f);
                look.glovesHash = 0;
            }
            return;
        }

        const std::uint64_t hash = Hash(gloves, sizeof(*gloves));
        const bool gone = item->m_iItemDefinitionIndex() != gloves->definition || !item->m_bInitialized();

        if (hash == look.glovesHash && !gone && look.gloveRepeats <= 0)
            return;

        if (budget-- <= 0)
            return;

        if (!GloveChanger::ApplyTo(pawn, gloves->definition, gloves->paintKit, static_cast<int>(gloves->seed), gloves->wear))
            return;

        look.gloveRepeats = hash != look.glovesHash || gone ? 2 : look.gloveRepeats - 1;
        look.glovesHash = hash;
    }

    void AgentOn(C_CSPlayerPawn* pawn, PawnLook& look, const Loadout* loadout, int& budget)
    {
        const char* nowName = SkinChanger::ModelNameOf(pawn);
        const std::string current = nowName ? nowName : "";
        const ItemDefinitionInfo* agent = loadout && loadout->agent.definition ? Skins::g_ItemSchema.GetItem(loadout->agent.definition) : nullptr;
        const Team team = pawn->getTeam();

        if (agent && (!agent->isAgent || !agent->hasUsableAgentModel || agent->modelName.empty() || loadout->agent.definition == look.failedAgent ||
            !((team == Team::T && agent->isTerroristAgent) || (team == Team::CT && agent->isCounterTerroristAgent))))
            agent = nullptr;

        if (!agent)
        {
            if (look.agent && !look.ownModel.empty() && current != look.ownModel && budget-- > 0)
                SkinChanger::SetPawnModel(pawn, look.ownModel.c_str());

            look.agent = 0;
            return;
        }

        if (current == agent->modelName)
        {
            look.agent = loadout->agent.definition;
            return;
        }

        if (look.agentTries >= 3 || budget-- <= 0)
            return;

        if (!current.empty() && !IsErrorModel(current))
            look.ownModel = current;

        ++look.agentTries;

        if (SkinChanger::SetPawnModel(pawn, agent->modelName.c_str()))
        {
            look.agent = loadout->agent.definition;
            return;
        }

        if (!look.ownModel.empty())
            SkinChanger::SetPawnModel(pawn, look.ownModel.c_str());

        look.failedAgent = loadout->agent.definition;
    }

    void ApplyPawns(C_CSPlayerPawn* localPawn, bool clearAll)
    {
        const std::uint32_t pawnOffset = SchemaFinder::GetCached<hash_32_fnv1a_const("CCSPlayerController->m_hPlayerPawn")>();

        if (!pawnOffset || !I::GameEntity || !I::GameEntity->Instance)
            return;

        const bool bots = !clearAll && Config::onlineBots;

        bool anyPeerLoadout = false;
        if (!clearAll)
        {
            for (const auto& [id, peer] : g_peers)
                if (peer.lootline && !peer.loadout.Empty())
                {
                    anyPeerLoadout = true;
                    break;
                }
        }

        if (!clearAll && !anyPeerLoadout && !bots && g_pawns.empty())
            return; // нечего применять к пешкам — не сканируем 4096 сущностей

        for (auto& [key, look] : g_pawns)
            look.seen = false;

        int budget = 16;

        for (int i = 1; i <= kMaxEntities; ++i)
        {
            C_BaseEntity* entity = I::GameEntity->Instance->Get<C_BaseEntity>(i);
            if (!entity)
                continue;

            C_CSPlayerPawn* pawn = nullptr;

            __try
            {
                const auto* controller = reinterpret_cast<const std::uint8_t*>(entity);
                const CBaseHandle handle = *reinterpret_cast<const CBaseHandle*>(controller + pawnOffset);

                if (handle.valid())
                    pawn = I::GameEntity->Instance->Get<C_CSPlayerPawn>(handle);

                if (pawn && I::GameEntity->Instance->Get<C_BaseEntity>(pawn->m_hController()) != entity)
                    pawn = nullptr;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                pawn = nullptr;
            }

            if (!pawn || pawn == localPawn)
                continue;

            const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(pawn);
            const Loadout* loadout = clearAll ? nullptr : LoadoutOfController(reinterpret_cast<const std::uint8_t*>(entity), bots);

            if (!loadout && g_pawns.find(key) == g_pawns.end())
                continue;

            PawnLook& look = g_pawns[key];
            look.seen = true;

            if (pawn->m_iHealth() <= 0)
                continue;

            const float spawnTime = pawn->m_flLastSpawnTimeIndex();

            if (spawnTime != look.spawnTime)
            {
                look.spawnTime = spawnTime;
                look.agentTries = 0;
                look.gloveRepeats = look.glovesHash ? 2 : 0;
            }

            GlovesOn(pawn, look, loadout, budget);
            AgentOn(pawn, look, loadout, budget);
        }

        for (auto it = g_pawns.begin(); it != g_pawns.end();)
        {
            const bool keep = it->second.seen && (!clearAll || it->second.glovesHash || it->second.agent);
            it = keep ? std::next(it) : g_pawns.erase(it);
        }
    }

    void PublishView(ULONGLONG now)
    {
        std::vector<Online::PeerView> view;

        for (const auto& [id, peer] : g_peers)
        {
            if (!peer.here && !peer.lootline)
                continue;

            Online::PeerView row;
            row.name = peer.name.empty() ? "(player)" : peer.name;
            row.lootline = peer.lootline;
            row.skins = static_cast<int>(peer.loadout.guns.size());
            row.knife = peer.loadout.knife.definition != 0;
            row.gloves = peer.loadout.gloves.definition != 0;
            row.agent = peer.loadout.agent.definition != 0;
            row.secondsAgo = peer.heardAt ? static_cast<int>((now - peer.heardAt) / 1000) : -1;

            if (!peer.lootline && peer.helloResult && peer.helloResult != RESULT_OK)
                row.steam = "our hello wasn't sent";
            else if (!peer.lootline && peer.state != STATE_UNREAD)
                row.steam = StateText(peer.state);
            view.push_back(std::move(row));
        }

        std::sort(view.begin(), view.end(), [](const Online::PeerView& a, const Online::PeerView& b) { return a.lootline > b.lootline; });

        const std::lock_guard lock(g_viewMutex);
        g_view = std::move(view);
    }

    void Stop(C_CSPlayerPawn* localPawn)
    {
        for (const auto& [id, peer] : g_peers)
            if (peer.accepted || peer.lootline)
                CloseWith(id);

        ApplyAll(localPawn, true);
        ApplyPawns(localPawn, true);
        g_peers.clear();
        g_active = false;
        Log("off");
    }
}

void Online::Tick(C_CSPlayerPawn* localPawn, bool inMatch)
{
    static std::atomic_bool inTick{ false };
    bool entered = false;
    if (!inTick.compare_exchange_strong(entered, true, std::memory_order_acq_rel))
        return;
    struct Leave
    {
        ~Leave() { inTick.store(false, std::memory_order_release); }
    } leave;

    const ULONGLONG now = GetTickCount64();

    // The menu thread flips the switch. A burst of clicks must not open and
    // close Steam sessions, or walk the entity list, on every frame.
    static bool live = Config::onlineOn;
    static bool lastRequested = Config::onlineOn;
    static ULONGLONG edgeAt = 0;
    const bool requested = Config::onlineOn;
    if (requested != lastRequested)
    {
        lastRequested = requested;
        edgeAt = now;
    }
    if (requested != live && (edgeAt == 0 || now - edgeAt >= 400))
        live = requested;

    const bool on = live;

    if (!on)
    {
        if (g_active)
            Stop(localPawn);
        else if ((!g_applied.empty() || !g_knives.empty() || !g_pawns.empty()) && inMatch)
        {
            ApplyAll(localPawn, true);
            ApplyPawns(localPawn, true);
        }

        SetLive(0, 0, 0);
        SetStatus("Off");
        return;
    }

    if (!g_steam.ok && now >= g_nextSteam)
    {
        g_steam.tried = false;
        g_nextSteam = now + 5000;
    }

    const bool steam = ResolveSteam();

    if (!g_active && steam)
    {
        g_active = true;
        Log("on");
    }

    if (!inMatch || !localPawn)
    {
        for (auto& [id, peer] : g_peers)
            peer.here = false;

        if (steam && now >= g_nextReceive)
        {
            g_nextReceive = now + 50;
            Receive(now);
        }

        SetLive(steam ? 2 : 1, 0, 0);
        SetStatus(steam ? "On - waiting for a match" : "Steam P2P isn't available");
        return;
    }

    if (now >= g_nextScan)
    {
        g_nextScan = now + 3000;
        BuildPacket();

        if (steam)
        {
            ScanPlayers();

            for (auto& [id, peer] : g_peers)
                if (peer.here && peer.helloAttempts > 0)
                    CheckSession(id, peer, now);
        }
    }

    if (steam && now >= g_nextReceive)
    {
        g_nextReceive = now + 50;
        Receive(now);
    }

    if (steam && now >= g_nextSend)
    {
        g_nextSend = now + 100;
        SendDue(now);
    }

    ApplyAll(localPawn, false);
    ApplyPawns(localPawn, false);

    if (now >= g_nextView)
    {
        g_nextView = now + 500;
        PublishView(now);

        int lootline = 0, here = 0;
        for (const auto& [id, peer] : g_peers)
        {
            here += peer.here;
            lootline += peer.here && peer.lootline;
        }

        char text[160];
        if (steam)
        {
            snprintf(text, sizeof(text), "On - %d player(s) here, %d with larphop", here, lootline);
            SetLive(3, here, lootline);
        }
        else
        {
            snprintf(text, sizeof(text), "Network isn't available - only the bot preview works");
            SetLive(1, here, lootline);
        }
        SetStatus(text);
    }
}

void Online::Shutdown()
{
    if (g_steam.ok)
        for (const auto& [id, peer] : g_peers)
            if (peer.accepted || peer.lootline)
                CloseWith(id);
}

std::vector<Online::PeerView> Online::Peers()
{
    const std::lock_guard lock(g_viewMutex);
    return g_view;
}

std::string Online::Status()
{
    const std::lock_guard lock(g_viewMutex);
    return g_status;
}

Online::LiveState Online::State()
{
    const std::lock_guard lock(g_viewMutex);
    Online::LiveState state;
    state.code = g_code;
    state.here = g_hereN;
    state.share = g_shareN;
    return state;
}