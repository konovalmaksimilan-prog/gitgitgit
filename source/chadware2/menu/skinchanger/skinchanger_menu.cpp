#include "skinchanger_menu.h"
#include "images/skin_images.h"

#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <unordered_set>
#include <unordered_map>
#include <fstream>
#include <type_traits>
#include "../../features/skinchanger/agent_voice_changer.h"
#include "../../config/config.h"
#include "../../features/skinchanger/custom_color.h"
#include "../../features/skinchanger/glove_changer.h"
#include "../../features/skinchanger/item_schema.h"
#include "../../features/skinchanger/music_kit_changer.h"
#include "../../features/skinchanger/skinchanger.h"
#include "../../features/skinchanger/sticker_placement.h"
#include "../../features/model_preview/model_preview.h"
#include "../../features/model_preview/model_preview_widget.h"
#include "../../globals/globals.h"
#include "../../../cs2/entity/C_CSPlayerPawn/C_CSPlayerPawn.h"
#include "../localization.h"

enum SkinChangerTab {
    SKIN_TAB_ALL = 0,
    SKIN_TAB_KNIVES,
    SKIN_TAB_WEAPONS,
    SKIN_TAB_GLOVES,
    SKIN_TAB_AGENTS,
    SKIN_TAB_MUSIC
};

static SkinChangerTab g_skinChangerTab = SKIN_TAB_ALL;

static const std::unordered_set<std::uint16_t> tOnlyWeapons = {
    4, 7, 11, 13, 17, 29, 30, 39
};

static const std::unordered_set<std::uint16_t> ctOnlyWeapons = {
    3, 8, 10, 16, 27, 32, 34, 38, 60, 61
};

int g_editTeam = Config::TEAM_CT;
Config::skin_changer_t* g_cfg = &Config::loadouts[Config::TEAM_CT];

#define cfg (*g_cfg)

namespace
{
    constexpr float SKIN_PREVIEW_SCALE = 1.15f;
    constexpr float ASSET_CARD_HEIGHT_BASE = 132.0f;
    constexpr int STICKER_CACHE_OVERSCAN_ROWS = 2;

    inline float AssetCardHeight() { return UiScale(ASSET_CARD_HEIGHT_BASE); }

    // ================= RARITY =================
    enum class SkinRarity
    {
        Default = 0,
        Consumer,
        Industrial,
        MilSpec,
        Restricted,
        Classified,
        Covert,
        Contraband,
        Extraordinary
    };

    inline ImU32 WithAlpha(ImU32 col, int alpha)
    {
        const ImU32 a = static_cast<ImU32>(std::clamp(alpha, 0, 255)) << 24;
        return (col & 0x00FFFFFFu) | a;
    }

    inline ImU32 RarityColorU32(SkinRarity r)
    {
        switch (r)
        {
        case SkinRarity::Consumer:      return IM_COL32(176, 195, 217, 255);
        case SkinRarity::Industrial:    return IM_COL32(94, 152, 217, 255);
        case SkinRarity::MilSpec:       return IM_COL32(75, 105, 255, 255);
        case SkinRarity::Restricted:    return IM_COL32(136, 71, 255, 255);
        case SkinRarity::Classified:    return IM_COL32(211, 44, 230, 255);
        case SkinRarity::Covert:        return IM_COL32(235, 75, 75, 255);
        case SkinRarity::Contraband:    return IM_COL32(228, 174, 57, 255);
        case SkinRarity::Extraordinary: return IM_COL32(255, 215, 0, 255);
        default:                        return IM_COL32(150, 155, 170, 255);
        }
    }

    inline const char* RarityDisplayName(SkinRarity r)
    {
        switch (r)
        {
        case SkinRarity::Consumer:      return Tr("Ширпотреб", "Consumer Grade");
        case SkinRarity::Industrial:    return Tr("Промышленное", "Industrial Grade");
        case SkinRarity::MilSpec:       return Tr("Армейское", "Mil-Spec Grade");
        case SkinRarity::Restricted:    return Tr("Запрещённое", "Restricted");
        case SkinRarity::Classified:    return Tr("Засекреченное", "Classified");
        case SkinRarity::Covert:        return Tr("Тайное", "Covert");
        case SkinRarity::Contraband:    return Tr("Контрабанда", "Contraband");
        case SkinRarity::Extraordinary: return Tr("Исключительное", "Extraordinary");
        default:                        return "";
        }
    }

    inline SkinRarity RarityFromInt(int v)
    {
        switch (v)
        {
        case 1: return SkinRarity::Consumer;
        case 2: return SkinRarity::Industrial;
        case 3: return SkinRarity::MilSpec;
        case 4: return SkinRarity::Restricted;
        case 5: return SkinRarity::Classified;
        case 6: return SkinRarity::Covert;
        case 7: return SkinRarity::Extraordinary;
        default: return SkinRarity::Default;
        }
    }

    inline SkinRarity ParseRarityString(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
            });

        if (s == "common" || s == "consumer") return SkinRarity::Consumer;
        if (s == "uncommon" || s == "industrial") return SkinRarity::Industrial;
        if (s == "rare" || s == "milspec" || s == "mil-spec") return SkinRarity::MilSpec;
        if (s == "mythical" || s == "restricted") return SkinRarity::Restricted;
        if (s == "legendary" || s == "classified") return SkinRarity::Classified;
        if (s == "ancient" || s == "covert") return SkinRarity::Covert;
        if (s == "contraband") return SkinRarity::Contraband;
        if (s == "extraordinary" || s == "knife" || s == "glove") return SkinRarity::Extraordinary;

        if (!s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
            return RarityFromInt(std::atoi(s.c_str()));

        return SkinRarity::Default;
    }

    template<typename T>
    inline constexpr bool HasRarityMember = requires(const T & t) { t.rarity; };

    template<typename T>
    inline SkinRarity RarityFromStructField(const T& obj)
    {
        if constexpr (HasRarityMember<T>)
        {
            using R = std::decay_t<decltype(obj.rarity)>;
            if constexpr (std::is_integral_v<R>)
                return RarityFromInt(static_cast<int>(obj.rarity));
            else if constexpr (std::is_same_v<R, std::string> || std::is_same_v<R, const char*> || std::is_same_v<R, char*>)
                return ParseRarityString(std::string(obj.rarity ? obj.rarity : ""));
            else
                return SkinRarity::Default;
        }
        else
        {
            return SkinRarity::Default;
        }
    }

    struct ItemsGameRarityCache
    {
        std::unordered_map<int, SkinRarity> byId;
        std::unordered_map<std::string, SkinRarity> byName;
        bool loaded = false;
    };

    static ItemsGameRarityCache& GetRarityCache()
    {
        static ItemsGameRarityCache cache;
        if (cache.loaded)
            return cache;
        cache.loaded = true;

        auto readFileToString = [](const std::string& path, std::string& out) -> bool {
            std::ifstream f(path, std::ios::binary);
            if (!f.is_open()) return false;
            f.seekg(0, std::ios::end);
            std::streamoff sz = f.tellg();
            if (sz <= 0 || sz > 64 * 1024 * 1024) return false;
            f.seekg(0, std::ios::beg);
            out.resize(static_cast<std::size_t>(sz));
            f.read(out.data(), sz);
            return f.good() || f.eof();
            };

        std::string content;
        char exePath[MAX_PATH]{};
        GetModuleFileNameA(nullptr, exePath, MAX_PATH);
        std::string exeDir(exePath);
        const auto slash = exeDir.find_last_of("\\/");
        if (slash != std::string::npos)
            exeDir.resize(slash);

        const char* candidates[] = {
            "\\..\\..\\..\\csgo\\scripts\\items\\items_game.txt",
            "\\..\\..\\..\\..\\csgo\\scripts\\items\\items_game.txt",
            "\\..\\..\\csgo\\scripts\\items\\items_game.txt",
            "\\..\\..\\..\\scripts\\items\\items_game.txt",
            "\\..\\..\\..\\..\\scripts\\items\\items_game.txt",
            "\\csgo\\scripts\\items\\items_game.txt",
            "\\scripts\\items\\items_game.txt"
        };

        for (const char* rel : candidates)
        {
            if (readFileToString(exeDir + rel, content))
                break;
        }
        if (content.empty())
        {
            for (const char* direct : {
                "game/csgo/scripts/items/items_game.txt",
                "csgo/scripts/items/items_game.txt",
                "scripts/items/items_game.txt"
                })
            {
                if (readFileToString(direct, content))
                    break;
            }
        }
        if (content.empty())
            return cache;

        auto nextToken = [&](std::size_t& pos, std::string& token) -> bool {
            const std::size_t n = content.size();
            while (pos < n)
            {
                unsigned char c = static_cast<unsigned char>(content[pos]);
                if (std::isspace(c)) { ++pos; continue; }
                if (c == '/' && pos + 1 < n && content[pos + 1] == '/')
                {
                    while (pos < n && content[pos] != '\n') ++pos;
                    continue;
                }
                break;
            }
            if (pos >= n) return false;
            if (content[pos] == '{' || content[pos] == '}')
            {
                token.assign(1, content[pos]);
                ++pos;
                return true;
            }
            if (content[pos] == '"')
            {
                ++pos;
                token.clear();
                while (pos < n && content[pos] != '"')
                {
                    if (content[pos] == '\\' && pos + 1 < n)
                    {
                        ++pos;
                    }
                    token.push_back(content[pos++]);
                }
                if (pos < n && content[pos] == '"') ++pos;
                return true;
            }
            token.clear();
            while (pos < n && !std::isspace(static_cast<unsigned char>(content[pos])) &&
                content[pos] != '{' && content[pos] != '}')
            {
                token.push_back(content[pos++]);
            }
            return !token.empty();
            };

        std::string tok;
        std::size_t pos = 0;
        bool inPaintKits = false;
        int depth = 0;
        int currentId = -1;
        std::string currentName;
        SkinRarity currentRarity = SkinRarity::Default;
        bool inEntry = false;

        while (nextToken(pos, tok))
        {
            if (!inPaintKits)
            {
                if (tok == "paint_kits")
                {
                    std::string brace;
                    if (nextToken(pos, brace) && brace == "{")
                    {
                        inPaintKits = true;
                        depth = 1;
                    }
                }
                continue;
            }

            if (tok == "{")
            {
                ++depth;
                continue;
            }
            if (tok == "}")
            {
                if (depth == 2 && inEntry)
                {
                    if (currentId >= 0 && currentRarity != SkinRarity::Default)
                        cache.byId[currentId] = currentRarity;
                    if (!currentName.empty() && currentRarity != SkinRarity::Default)
                        cache.byName[currentName] = currentRarity;
                    inEntry = false;
                    currentId = -1;
                    currentName.clear();
                    currentRarity = SkinRarity::Default;
                }
                --depth;
                if (depth <= 0)
                    break;
                continue;
            }

            if (depth == 1)
            {
                currentId = std::atoi(tok.c_str());
                std::string brace;
                if (nextToken(pos, brace) && brace == "{")
                {
                    ++depth;
                    inEntry = true;
                    currentName.clear();
                    currentRarity = SkinRarity::Default;
                }
                continue;
            }

            if (depth == 2 && inEntry)
            {
                std::string key = tok;
                std::string val;
                if (!nextToken(pos, val))
                    break;
                if (val == "{")
                {
                    int sub = 1;
                    while (sub > 0 && nextToken(pos, val))
                    {
                        if (val == "{") ++sub;
                        else if (val == "}") --sub;
                    }
                    continue;
                }
                if (key == "name")
                {
                    currentName = val;
                    if (currentRarity != SkinRarity::Default)
                        cache.byName[currentName] = currentRarity;
                }
                else if (key == "rarity")
                {
                    currentRarity = ParseRarityString(val);
                }
            }
        }

        return cache;
    }

    inline SkinRarity GetPaintKitRarity(const PaintKitInfo& paintKit, const ItemDefinitionInfo* itemInfo)
    {
        if (itemInfo && (itemInfo->isKnife || itemInfo->isGlove))
            return SkinRarity::Extraordinary;

        if (paintKit.id == 0)
            return SkinRarity::Default;

        SkinRarity fromField = RarityFromStructField(paintKit);
        if (fromField != SkinRarity::Default)
            return fromField;

        auto& cache = GetRarityCache();
        auto it = cache.byId.find(paintKit.id);
        if (it != cache.byId.end())
            return it->second;

        if (!paintKit.name.empty())
        {
            auto itName = cache.byName.find(paintKit.name);
            if (itName != cache.byName.end())
                return itName->second;
        }

        return SkinRarity::Default;
    }

    void QueueAgentSwitch(std::uint16_t newDefinition);
    void CancelPendingAgent();
    [[nodiscard]] std::uint16_t PendingAgent();

    struct StickerBrowserState
    {
        bool open = false;
        std::uint16_t weaponDefinition = 0;
        int slot = 0;
        std::string search;
        std::string appliedSearch;
        std::vector<const StickerKitInfo*> filtered;
        bool filterInitialized = false;
        bool resetScroll = false;
    };

    StickerBrowserState g_stickerBrowser;

    enum class WeaponCategory {
        Pistols = 0,
        Rifles,
        SniperRifles,
        SMGs,
        Shotguns,
        MachineGuns,
        Equipment,
        Other
    };

    inline const char* GetCategoryName(WeaponCategory cat) {
        switch (cat) {
        case WeaponCategory::Pistols:      return Tr("Пистолеты", "Pistols");
        case WeaponCategory::Rifles:       return Tr("Винтовки", "Rifles");
        case WeaponCategory::SniperRifles: return Tr("Снайперские винтовки", "Sniper Rifles");
        case WeaponCategory::SMGs:         return Tr("ПП", "SMGs");
        case WeaponCategory::Shotguns:     return Tr("Дробовики", "Shotguns");
        case WeaponCategory::MachineGuns:  return Tr("Пулемёты", "Machine Guns");
        case WeaponCategory::Equipment:    return Tr("Снаряжение", "Equipment");
        default:                           return Tr("Другое", "Other");
        }
    }

    const WeaponCategory kWeaponCategories[] = {
        WeaponCategory::Pistols,
        WeaponCategory::Rifles,
        WeaponCategory::SniperRifles,
        WeaponCategory::SMGs,
        WeaponCategory::Shotguns,
        WeaponCategory::MachineGuns,
        WeaponCategory::Equipment
    };

    bool IsWeaponAllowedForTeam(std::uint16_t definitionIndex, int team)
    {
        if (team == Config::TEAM_T)
            return ctOnlyWeapons.find(definitionIndex) == ctOnlyWeapons.end();

        if (team == Config::TEAM_CT)
            return tOnlyWeapons.find(definitionIndex) == tOnlyWeapons.end();

        return true;
    }

    std::string ToLower(std::string value)
    {
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c)
            {
                return static_cast<char>(std::tolower(c));
            });

        return value;
    }

    bool IsAscii(const std::string& value)
    {
        for (unsigned char c : value)
        {
            if (c >= 0x80)
                return false;
        }
        return true;
    }

    bool MatchesSearch(const std::string& search, const std::string& value)
    {
        if (search.empty())
            return true;

        return ToLower(value).find(ToLower(search)) != std::string::npos;
    }

    bool DisplayNameLess(const std::string& lhs, const std::string& rhs)
    {
        return ToLower(lhs) < ToLower(rhs);
    }

    std::string HumanizeInternalName(std::string value)
    {
        if (value.empty())
            return "Unknown";

        static constexpr const char* prefixes[] =
        {
            "weapon_", "cu_", "gs_", "hy_", "sp_", "am_", "aa_", "aq_",
            "an_", "so_", "ht_", "hye_", "cue_", "agent_", "customplayer_"
        };

        for (const char* prefix : prefixes)
        {
            if (value.rfind(prefix, 0) == 0)
            {
                value.erase(0, std::strlen(prefix));
                break;
            }
        }

        for (char& c : value)
        {
            if (c == '_' || c == '-')
                c = ' ';
        }

        bool upperNext = true;

        for (char& c : value)
        {
            if (c == ' ')
            {
                upperNext = true;
                continue;
            }

            if (upperNext)
            {
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                upperNext = false;
            }
        }

        return value;
    }

    const char* GetWeaponDisplayName(uint16_t definitionIndex) {
        switch (definitionIndex) {
        case 1:  return Tr("Пустынный орёл", "Desert Eagle");
        case 2:  return Tr("Двойные беретты", "Dual Berettas");
        case 3:  return Tr("Five-SeveN", "Five-SeveN");
        case 4:  return Tr("Glock-18", "Glock-18");
        case 7:  return Tr("AK-47", "AK-47");
        case 8:  return Tr("AUG", "AUG");
        case 9:  return Tr("AWP", "AWP");
        case 10: return Tr("FAMAS", "FAMAS");
        case 11: return Tr("G3SG1", "G3SG1");
        case 13: return Tr("Galil AR", "Galil AR");
        case 14: return Tr("M4A4", "M4A4");
        case 16: return Tr("M4A1-S", "M4A1-S");
        case 17: return Tr("MAC-10", "MAC-10");
        case 19: return Tr("P90", "P90");
        case 23: return Tr("MP5-SD", "MP5-SD");
        case 24: return Tr("UMP-45", "UMP-45");
        case 25: return Tr("XM1014", "XM1014");
        case 26: return Tr("PP-Bizon", "PP-Bizon");
        case 27: return Tr("MAG-7", "MAG-7");
        case 28: return Tr("Negev", "Negev");
        case 29: return Tr("Sawed-Off", "Sawed-Off");
        case 30: return Tr("Tec-9", "Tec-9");
        case 31: return Tr("Zeus x27", "Zeus x27");
        case 32: return Tr("P2000", "P2000");
        case 33: return Tr("MP7", "MP7");
        case 34: return Tr("MP9", "MP9");
        case 35: return Tr("Nova", "Nova");
        case 36: return Tr("P250", "P250");
        case 37: return Tr("SCAR-20", "SCAR-20");
        case 38: return Tr("SG 553", "SG 553");
        case 39: return Tr("SSG 08", "SSG 08");
        case 40: return Tr("M249", "M249");
        case 60: return Tr("M4A1-S", "M4A1-S");
        case 61: return Tr("USP-S", "USP-S");
        case 63: return Tr("CZ75-Auto", "CZ75-Auto");
        case 64: return Tr("R8 Revolver", "R8 Revolver");
        default: return nullptr;
        }
    }

    const char* GetKnifeDisplayName(std::uint16_t definitionIndex)
    {
        switch (definitionIndex)
        {
        case 500: return Tr("Штык-нож", "Bayonet");
        case 503: return Tr("Классический нож", "Classic Knife");
        case 505: return Tr("Нож-бабочка Flip", "Flip Knife");
        case 506: return Tr("Нож Gut", "Gut Knife");
        case 507: return Tr("Керамбит", "Karambit");
        case 508: return Tr("Штык-нож M9", "M9 Bayonet");
        case 509: return Tr("Охотничий нож", "Huntsman Knife");
        case 512: return Tr("Нож Falchion", "Falchion Knife");
        case 514: return Tr("Нож Bowie", "Bowie Knife");
        case 515: return Tr("Нож-бабочка", "Butterfly Knife");
        case 516: return Tr("Тени", "Shadow Daggers");
        case 517: return Tr("Паракорд", "Paracord Knife");
        case 518: return Tr("Нож выживания", "Survival Knife");
        case 519: return Tr("Нож Ursus", "Ursus Knife");
        case 520: return Tr("Нож Navaja", "Navaja Knife");
        case 521: return Tr("Нож Nomad", "Nomad Knife");
        case 522: return Tr("Стилет", "Stiletto Knife");
        case 523: return Tr("Коготь", "Talon Knife");
        case 525: return Tr("Скелет", "Skeleton Knife");
        case 526: return Tr("Нож Kukri", "Kukri Knife");
        default: return nullptr;
        }
    }

    const char* GetGloveDisplayName(std::uint16_t definitionIndex)
    {
        switch (definitionIndex)
        {
        case 4725: return Tr("Перчатки Broken Fang", "Broken Fang Gloves");
        case 5027: return Tr("Перчатки Bloodhound", "Bloodhound Gloves");
        case 5030: return Tr("Спортивные перчатки", "Sport Gloves");
        case 5031: return Tr("Перчатки водителя", "Driver Gloves");
        case 5032: return Tr("Обмотки рук", "Hand Wraps");
        case 5033: return Tr("Мотоциклетные перчатки", "Moto Gloves");
        case 5034: return Tr("Перчатки специалиста", "Specialist Gloves");
        case 5035: return Tr("Перчатки Hydra", "Hydra Gloves");
        default: return nullptr;
        }
    }

    std::string GetItemDisplayName(const ItemDefinitionInfo& item)
    {
        if (item.isKnife)
        {
            if (const char* name = GetKnifeDisplayName(item.definitionIndex))
                return name;
        }

        if (item.isGlove)
        {
            if (const char* name = GetGloveDisplayName(item.definitionIndex))
                return name;
        }

        if (item.isAgent)
        {
            if (g_Language == Language::RU && !item.displayName.empty())
                return item.displayName;

            if (!item.displayName.empty() && IsAscii(item.displayName))
                return item.displayName;

            if (!item.itemName.empty())
                return HumanizeInternalName(item.itemName);

            return item.displayName.empty() ? "Unknown Agent" : item.displayName;
        }

        if (const char* name = GetWeaponDisplayName(item.definitionIndex))
            return name;

        if (g_Language == Language::RU && !item.displayName.empty())
            return item.displayName;

        if (!item.displayName.empty() && IsAscii(item.displayName))
            return item.displayName;

        if (!item.itemName.empty())
            return HumanizeInternalName(item.itemName);

        return "Unknown";
    }

    std::string GetPaintKitDisplayName(const PaintKitInfo& paintKit)
    {
        if (paintKit.id == 0)
            return Tr("Стандартный", "Default");

        switch (paintKit.id)
        {
        case 415: return Tr("Doppler - Рубин", "Doppler - Ruby");
        case 416: return Tr("Doppler - Сапфир", "Doppler - Sapphire");
        case 417: return Tr("Doppler - Чёрная жемчужина", "Doppler - Black Pearl");
        case 418: return "Doppler - Phase 1";
        case 419: return "Doppler - Phase 2";
        case 420: return "Doppler - Phase 3";
        case 421: return "Doppler - Phase 4";
        case 568: return Tr("Gamma Doppler - Изумруд", "Gamma Doppler - Emerald");
        case 569: return "Gamma Doppler - Phase 1";
        case 570: return "Gamma Doppler - Phase 2";
        case 571: return "Gamma Doppler - Phase 3";
        case 572: return "Gamma Doppler - Phase 4";
        case 1119: return Tr("Gamma Doppler - Изумруд", "Gamma Doppler - Emerald");
        case 1120: return "Gamma Doppler - Phase 1";
        case 1121: return "Gamma Doppler - Phase 2";
        case 1122: return "Gamma Doppler - Phase 3";
        case 1123: return "Gamma Doppler - Phase 4";
        default:
            break;
        }

        if (g_Language == Language::RU)
        {
            if (!paintKit.displayName.empty())
                return paintKit.displayName;
        }
        else
        {
            if (!paintKit.displayName.empty() && IsAscii(paintKit.displayName))
                return paintKit.displayName;
        }

        if (!paintKit.name.empty())
            return HumanizeInternalName(paintKit.name);

        if (!paintKit.displayName.empty())
            return paintKit.displayName;

        return "Unknown";
    }

    const std::string& GetStickerDisplayName(const StickerKitInfo& sticker)
    {
        return sticker.displayName;
    }

    const std::vector<const StickerKitInfo*>& GetAlphabeticalStickerKits()
    {
        static std::vector<const StickerKitInfo*> sorted;
        static const StickerKitInfo* cachedData = nullptr;
        static std::size_t cachedSize = 0;

        const auto& stickers = Skins::g_ItemSchema.GetStickerKits();
        const StickerKitInfo* data = stickers.empty() ? nullptr : stickers.data();

        if (cachedData == data && cachedSize == stickers.size())
            return sorted;

        sorted.clear();
        sorted.reserve(stickers.size());

        for (const StickerKitInfo& sticker : stickers)
            sorted.emplace_back(&sticker);

        std::sort(sorted.begin(), sorted.end(), [](const StickerKitInfo* lhs, const StickerKitInfo* rhs)
            {
                if (!lhs || !rhs)
                    return lhs != nullptr;
                return lhs->sortName < rhs->sortName;
            });

        cachedData = data;
        cachedSize = stickers.size();
        return sorted;
    }

    WeaponCategory GetWeaponCategory(const ItemDefinitionInfo& item)
    {
        if (item.itemName == "weapon_taser")
            return WeaponCategory::Equipment;

        const std::string& type = item.typeName;

        if (type.find("Pistol") != std::string::npos)
            return WeaponCategory::Pistols;
        if (type.find("Sniper") != std::string::npos)
            return WeaponCategory::SniperRifles;
        if (type.find("Rifle") != std::string::npos)
            return WeaponCategory::Rifles;
        if (type.find("SubMachinegun") != std::string::npos || type.find("SMG") != std::string::npos)
            return WeaponCategory::SMGs;
        if (type.find("Shotgun") != std::string::npos)
            return WeaponCategory::Shotguns;
        if (type.find("Machinegun") != std::string::npos || type.find("MachineGun") != std::string::npos)
            return WeaponCategory::MachineGuns;

        return WeaponCategory::Other;
    }

    void DrawImagePlaceholder(const ImVec2& min, const ImVec2& max)
    {
        ImDrawList* draw = ImGui::GetWindowDrawList();

        ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
        bg.w *= 0.65f;

        draw->AddRectFilled(min, max, ImGui::GetColorU32(bg), UiScale(8.0f));
        draw->AddRect(min, max, ImGui::GetColorU32(ImGuiCol_Border), UiScale(8.0f));

        DrawCenteredIcon(
            draw, ImGui::GetFont(), ImGui::GetFontSize() * 1.35f, ICON_SKINS,
            min, max, ImGui::GetColorU32(ImGuiCol_TextDisabled));
    }

    void DrawAssetImage(const SkinImages::Image* image, const ImVec2& min, const ImVec2& max, float imageScale = 1.0f)
    {
        if (!image || !image->texture || image->width == 0 || image->height == 0)
        {
            DrawImagePlaceholder(min, max);
            return;
        }

        ImDrawList* draw = ImGui::GetWindowDrawList();

        ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
        bg.w *= 0.65f;

        draw->AddRectFilled(min, max, ImGui::GetColorU32(bg), UiScale(8.0f));

        const float availableWidth = max.x - min.x - UiScale(10.0f);
        const float availableHeight = max.y - min.y - UiScale(10.0f);
        const float imageWidth = static_cast<float>(image->width);
        const float imageHeight = static_cast<float>(image->height);
        const float scale = (std::min)(availableWidth / imageWidth, availableHeight / imageHeight) * imageScale;

        const ImVec2 drawSize(imageWidth * scale, imageHeight * scale);
        const ImVec2 drawMin(
            min.x + ((max.x - min.x) - drawSize.x) * 0.5f,
            min.y + ((max.y - min.y) - drawSize.y) * 0.5f);
        const ImVec2 drawMax(drawMin.x + drawSize.x, drawMin.y + drawSize.y);

        draw->PushClipRect(min, max, true);
        draw->AddImage(reinterpret_cast<ImTextureID>(image->texture), drawMin, drawMax);
        draw->PopClipRect();

        draw->AddRect(min, max, ImGui::GetColorU32(ImGuiCol_Border), UiScale(8.0f));
    }

    std::string TruncateCardText(const std::string& text, float maxWidth)
    {
        if (text.empty() || maxWidth <= 0.0f)
            return {};

        if (ImGui::CalcTextSize(text.c_str()).x <= maxWidth)
            return text;

        constexpr const char* ELLIPSIS = "...";

        if (ImGui::CalcTextSize(ELLIPSIS).x >= maxWidth)
            return ELLIPSIS;

        const char* begin = text.data();
        const char* end = begin + text.size();
        const char* cursor = begin;
        const char* lastFit = begin;

        while (cursor < end)
        {
            const char* next = cursor + 1;

            while (next < end && (static_cast<unsigned char>(*next) & 0xC0) == 0x80)
                ++next;

            std::string candidate(begin, next);
            candidate += ELLIPSIS;

            if (ImGui::CalcTextSize(candidate.c_str()).x > maxWidth)
                break;

            lastFit = next;
            cursor = next;
        }

        std::string result(begin, lastFit);

        while (!result.empty() && result.back() == ' ')
            result.pop_back();

        result += ELLIPSIS;
        return result;
    }

    bool AssetCard(
        const char* id,
        const std::string& title,
        const std::string& subtitle,
        bool selected,
        float width,
        const SkinImages::Image* image = nullptr,
        float imageScale = 1.0f,
        ImU32 rarityColor = 0,
        SkinRarity rarity = SkinRarity::Default)
    {
        ImGui::PushID(id);

        const float padding = UiScale(7.0f);
        const float imageHeight = UiScale(76.0f);
        const float cardRounding = UiScale(10.0f);

        ImGui::InvisibleButton("##AssetCard", ImVec2(width, AssetCardHeight()));

        if (!ImGui::IsItemVisible())
        {
            ImGui::PopID();
            return false;
        }

        const bool hovered = ImGui::IsItemHovered();
        const bool pressed = ImGui::IsItemClicked(ImGuiMouseButton_Left);

        ImDrawList* draw = ImGui::GetWindowDrawList();

        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();

        const bool hasRarity = (rarityColor != 0 && rarity != SkinRarity::Default);
        const ImVec4 accent = LarphopAccent::Vec();

        ImVec4 bg;

        if (selected)
        {
            bg = accent;
            bg.w = hovered ? 0.24f : 0.15f;
        }
        else if (hovered)
        {
            bg = accent;
            bg.w = 0.18f;
        }
        else
        {
            bg = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
            bg.w *= 0.70f;
        }

        draw->AddRectFilled(min, max, ImGui::GetColorU32(bg), cardRounding);

        const ImU32 borderCol = (selected || hovered)
            ? LarphopAccent::U32(selected ? 210 : 175)
            : ImGui::GetColorU32(ImGuiCol_Border);
        const float borderThickness = selected ? 1.5f : (hovered ? 1.35f : 1.0f);

        if (selected || hovered)
        {
            const float glow = UiScale(hovered ? 1.6f : 1.0f);
            draw->AddRect(
                ImVec2(min.x - glow, min.y - glow),
                ImVec2(max.x + glow, max.y + glow),
                LarphopAccent::U32(hovered ? 72 : 42), cardRounding + glow, 0, 1.4f);
        }

        draw->AddRect(min, max, borderCol, cardRounding, 0, borderThickness);

        const ImVec2 imageMin(min.x + padding, min.y + padding);
        const ImVec2 imageMax(max.x - padding, min.y + padding + imageHeight);

        DrawAssetImage(image, imageMin, imageMax, imageScale);

        const float textWidth = (max.x - min.x) - padding * 2.0f;
        const std::string visibleTitle = TruncateCardText(title, textWidth);
        const ImVec2 titleSize = ImGui::CalcTextSize(visibleTitle.c_str());
        const float titleX = min.x + ((max.x - min.x) - titleSize.x) * 0.5f;
        const float titleY = imageMax.y + UiScale(5.0f);

        draw->PushClipRect(ImVec2(min.x + padding, titleY), ImVec2(max.x - padding, max.y), true);
        draw->AddText(ImVec2(titleX, titleY), ImGui::GetColorU32(ImGuiCol_Text), visibleTitle.c_str());

        if (!subtitle.empty())
        {
            const std::string visibleSubtitle = TruncateCardText(subtitle, textWidth);
            const ImVec2 subtitleSize = ImGui::CalcTextSize(visibleSubtitle.c_str());
            const float subtitleX = min.x + ((max.x - min.x) - subtitleSize.x) * 0.5f;

            draw->AddText(ImVec2(subtitleX, imageMax.y + UiScale(24.0f)), ImGui::GetColorU32(ImGuiCol_TextDisabled), visibleSubtitle.c_str());
        }

        draw->PopClipRect();

        if (hasRarity)
        {
            const ImU32 barCol = hovered ? rarityColor : WithAlpha(rarityColor, 140);
            draw->AddRectFilled(
                ImVec2(min.x + UiScale(14.0f), max.y - UiScale(3.5f)),
                ImVec2(max.x - UiScale(14.0f), max.y - UiScale(1.0f)),
                barCol, UiScale(1.5f));
        }

        if (hovered)
        {
            const ImVec4 ink = ImGui::GetStyleColorVec4(ImGuiCol_Text);
            const bool lightUi = (ink.x + ink.y + ink.z) < 1.5f;
            const ImVec4 popupBg = lightUi
                ? ImVec4(0.99f * 0.86f + accent.x * 0.14f, 0.98f * 0.86f + accent.y * 0.14f, 1.00f * 0.84f + accent.z * 0.16f, 0.98f)
                : LarphopAccent::MacCard(true);
            const ImVec4 popupBorder = ImVec4(accent.x, accent.y, accent.z, 0.90f);

            ImGui::PushStyleColor(ImGuiCol_PopupBg, popupBg);
            ImGui::PushStyleColor(ImGuiCol_Border, popupBorder);
            ImGui::PushStyleColor(ImGuiCol_Text, lightUi ? ink : ImVec4(0.96f, 0.95f, 0.98f, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(UiScale(10.0f), UiScale(8.0f)));
            ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, UiScale(10.0f));

            ImGui::BeginTooltip();
            ImGui::TextUnformatted(title.c_str());

            if (!subtitle.empty())
                ImGui::TextDisabled("%s", subtitle.c_str());

            if (hasRarity)
            {
                const ImVec4 rc = ImGui::ColorConvertU32ToFloat4(rarityColor);
                ImGui::Spacing();
                ImGui::TextColored(rc, "%s", RarityDisplayName(rarity));
            }

            ImGui::EndTooltip();

            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor(3);
        }

        ImGui::PopID();
        return pressed;
    }

    template <typename T, typename DrawFn>
    void RenderAssetGrid(const char* id, const std::vector<T>& entries, DrawFn drawFn)
    {
        if (entries.empty())
            return;

        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float desiredWidth = UiScale(145.0f);

        const float available = ImGui::GetContentRegionAvail().x;
        const int columns = (std::max)(1, static_cast<int>((available + spacing) / (desiredWidth + spacing)));
        const float cardWidth = (available - spacing * static_cast<float>(columns - 1)) / static_cast<float>(columns);

        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(spacing * 0.5f, spacing * 0.5f));

        if (ImGui::BeginTable(id, columns, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings))
        {
            for (const T& entry : entries)
            {
                ImGui::TableNextColumn();
                drawFn(entry, cardWidth);
            }

            ImGui::EndTable();
        }

        ImGui::PopStyleVar();
    }

    void RenderSearchBox(const char* id, std::string& search, const char* hint)
    {
        ImGui::PushID(id);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##Search", hint, &search);
        ImGui::PopID();
    }

    void RenderMutedWrappedText(const char* text)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }

    bool RenderItemSettings(const char* cardId, Config::item_skin_t& skin, bool showStatTrak = true, bool showCustomName = true)
    {
        bool changed = false;

        if (MenuUI::BeginCard(cardId, Tr("Настройки предмета", "Item Settings")))
        {
            if (showStatTrak)
            {
                ImGui::PushID("StatTrakRow");

                if (MenuUI::Switch("StatTrak", &skin.statTrakEnabled))
                    changed = true;

                ImGui::SameLine();

                const float killsLabelWidth = ImGui::CalcTextSize(Tr("Убийства", "Kills")).x;
                const float killsInputWidth = UiScale(100.0f);
                const float killsStart = MenuUI::RightAlignedControlX(killsLabelWidth + ImGui::GetStyle().ItemInnerSpacing.x + killsInputWidth);

                ImGui::SetCursorPosX(killsStart);
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(Tr("Убийства", "Kills"));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(killsInputWidth);
                ImGui::BeginDisabled(!skin.statTrakEnabled);

                if (ImGui::InputInt("##Kills", &skin.statTrakKills, 1, 100))
                {
                    skin.statTrakKills = (std::max)(0, skin.statTrakKills);
                    changed = true;
                }

                ImGui::EndDisabled();
                ImGui::PopID();
            }

            if (showCustomName)
            {
                ImGui::TextUnformatted(Tr("Своё название", "Custom Name"));
                ImGui::SetNextItemWidth(-FLT_MIN);

                if (ImGui::InputText("##CustomName", &skin.customName))
                {
                    if (skin.customName.size() > 160)
                        skin.customName.resize(160);

                    changed = true;
                }
            }

            if (ImGui::BeginTable("##WearSeedRow", 2, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings))
            {
                ImGui::TableSetupColumn("##WearColumn", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("##SeedColumn", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableNextRow();

                ImGui::TableSetColumnIndex(0);

                ImGui::TextUnformatted(Tr("Износ / Float", "Wear / Float"));
                ImGui::SetNextItemWidth(-FLT_MIN);

                if (ImGui::SliderFloat("##Wear", &skin.wear, 0.0001f, 1.0f, "%.6f"))
                    changed = true;

                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(Tr("Сид паттерна", "Pattern Seed"));
                ImGui::SetNextItemWidth(-FLT_MIN);

                if (ImGui::InputInt("##Seed", &skin.seed))
                {
                    skin.seed = std::clamp(skin.seed, 0, 1000);
                    changed = true;
                }

                ImGui::EndTable();
            }
        }

        MenuUI::EndCard();

        if (changed)
            skin.enabled = true;

        return changed;
    }

    void OpenStickerBrowser(std::uint16_t weaponDefinition, int slot)
    {
        if (g_stickerBrowser.weaponDefinition != weaponDefinition)
        {
            g_stickerBrowser.search.clear();
            g_stickerBrowser.appliedSearch.clear();
            g_stickerBrowser.filtered.clear();
            g_stickerBrowser.filterInitialized = false;
            g_stickerBrowser.resetScroll = true;
        }

        g_stickerBrowser.open = true;
        g_stickerBrowser.weaponDefinition = weaponDefinition;
        g_stickerBrowser.slot = slot;
    }

    void CloseStickerBrowser()
    {
        g_stickerBrowser.open = false;
        g_stickerBrowser.filtered.clear();
        g_stickerBrowser.filterInitialized = false;
        g_stickerBrowser.resetScroll = false;
        SkinImages::ClearStickerCache();
    }

    void RefreshStickerFilter()
    {
        if (g_stickerBrowser.filterInitialized && g_stickerBrowser.appliedSearch == g_stickerBrowser.search)
            return;

        g_stickerBrowser.appliedSearch = g_stickerBrowser.search;
        g_stickerBrowser.filtered.clear();
        g_stickerBrowser.filterInitialized = true;

        const auto& sorted = GetAlphabeticalStickerKits();
        const std::string search = ToLower(g_stickerBrowser.search);
        g_stickerBrowser.filtered.reserve(sorted.size());

        for (const StickerKitInfo* sticker : sorted)
        {
            if (!sticker)
                continue;

            if (!search.empty() && sticker->searchText.find(search) == std::string::npos)
                continue;

            g_stickerBrowser.filtered.emplace_back(sticker);
        }
    }

    bool RenderVirtualStickerGrid(const std::vector<const StickerKitInfo*>& entries, int selectedKit, int& selectedKitOut)
    {
        selectedKitOut = selectedKit;

        if (entries.empty())
        {
            SkinImages::ClearStickerCache();
            RenderMutedWrappedText(Tr("Нет наклеек по текущему поиску.", "No stickers match the current search."));
            return false;
        }

        const ImGuiStyle& style = ImGui::GetStyle();
        const float spacingX = style.ItemSpacing.x;
        const float spacingY = style.ItemSpacing.y;
        const float desiredWidth = UiScale(145.0f);

        const float childHeight = (std::max)(UiScale(280.0f), ImGui::GetContentRegionAvail().y);

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(UiScale(6.0f), UiScale(6.0f)));
        const bool visible = ImGui::BeginChild("##StickerGridViewport", ImVec2(0.0f, childHeight), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoNavFocus);

        bool changed = false;

        if (visible)
        {
            if (g_stickerBrowser.resetScroll)
            {
                ImGui::SetScrollY(0.0f);
                g_stickerBrowser.resetScroll = false;
            }

            const float available = ImGui::GetContentRegionAvail().x;
            const int columns = (std::max)(1, static_cast<int>((available + spacingX) / (desiredWidth + spacingX)));
            const float cardWidth = (available - spacingX * static_cast<float>(columns - 1)) / static_cast<float>(columns);
            const float rowStride = AssetCardHeight() + spacingY;
            const int rowCount = static_cast<int>((entries.size() + static_cast<std::size_t>(columns) - 1) / static_cast<std::size_t>(columns));

            const float scrollY = ImGui::GetScrollY();
            const float viewportHeight = ImGui::GetWindowHeight() - style.WindowPadding.y * 2.0f;
            const int lastRow = (std::max)(0, rowCount - 1);
            const int viewportFirstRow = static_cast<int>(std::floor(scrollY / rowStride));
            const int viewportLastRow = static_cast<int>(std::floor((scrollY + viewportHeight) / rowStride));
            const int firstVisibleRow = std::clamp(viewportFirstRow, 0, lastRow);
            const int lastVisibleRow = std::clamp(viewportLastRow, firstVisibleRow, lastRow);
            const int firstCacheRow = (std::max)(0, firstVisibleRow - STICKER_CACHE_OVERSCAN_ROWS);
            const int lastCacheRow = (std::min)(rowCount - 1, lastVisibleRow + STICKER_CACHE_OVERSCAN_ROWS);

            std::vector<const StickerKitInfo*> cacheWindow;
            cacheWindow.reserve(static_cast<std::size_t>((lastCacheRow - firstCacheRow + 1) * columns));

            const auto appendRows = [&](int firstRow, int lastRowIn)
                {
                    for (int row = firstRow; row <= lastRowIn; ++row)
                    {
                        for (int column = 0; column < columns; ++column)
                        {
                            const std::size_t index = static_cast<std::size_t>(row * columns + column);

                            if (index >= entries.size())
                                break;

                            cacheWindow.emplace_back(entries[index]);
                        }
                    }
                };

            appendRows(firstVisibleRow, lastVisibleRow);

            if (firstCacheRow < firstVisibleRow)
                appendRows(firstCacheRow, firstVisibleRow - 1);

            if (lastVisibleRow < lastCacheRow)
                appendRows(lastVisibleRow + 1, lastCacheRow);

            SkinImages::UpdateStickerCache(cacheWindow);

            const float baseX = ImGui::GetCursorPosX();
            const float baseY = ImGui::GetCursorPosY();

            for (int row = firstVisibleRow; row <= lastVisibleRow; ++row)
            {
                for (int column = 0; column < columns; ++column)
                {
                    const std::size_t index = static_cast<std::size_t>(row * columns + column);

                    if (index >= entries.size())
                        break;

                    const StickerKitInfo* sticker = entries[index];

                    if (!sticker)
                        continue;

                    ImGui::SetCursorPos(ImVec2(
                        baseX + static_cast<float>(column) * (cardWidth + spacingX),
                        baseY + static_cast<float>(row) * rowStride));

                    char id[48]{};
                    snprintf(id, sizeof(id), "Sticker_%d", sticker->id);

                    const std::string title = GetStickerDisplayName(*sticker);
                    const std::string subtitle = "ID " + std::to_string(sticker->id);
                    const SkinImages::Image* image = SkinImages::GetStickerImage(*sticker);

                    if (AssetCard(id, title, subtitle, selectedKit == sticker->id, cardWidth, image))
                    {
                        selectedKitOut = sticker->id;
                        changed = true;
                    }
                }
            }

            ImGui::SetCursorPos(ImVec2(baseX, baseY + static_cast<float>(rowCount) * rowStride));
            ImGui::Dummy(ImVec2(1.0f, 1.0f));
        }

        ImGui::EndChild();
        ImGui::PopStyleVar();
        return changed;
    }

    void RenderStickerBrowser(const ItemDefinitionInfo& item, Config::item_skin_t& skin)
    {
        g_stickerBrowser.slot = std::clamp(g_stickerBrowser.slot, 0, static_cast<int>(skin.stickers.size()) - 1);

        if (ImGui::Button(Tr("< Назад к оружию", "< Back to Weapon")))
        {
            CloseStickerBrowser();
            return;
        }

        ImGui::SameLine();

        if (g_FontContentBold)
            ImGui::PushFont(g_FontContentBold);

        ImGui::Text("%s - %s", GetItemDisplayName(item).c_str(), Tr("Браузер наклеек", "Sticker Browser"));

        if (g_FontContentBold)
            ImGui::PopFont();

        ImGui::Spacing();
        ImGui::TextUnformatted(Tr("Слот наклейки", "Sticker Slot"));

        for (int i = 0; i < static_cast<int>(skin.stickers.size()); ++i)
        {
            if (i > 0)
                ImGui::SameLine();

            ImGui::PushID(i);

            char label[8]{};
            snprintf(label, sizeof(label), "%d", i + 1);

            if (ImGui::RadioButton(label, g_stickerBrowser.slot == i))
                g_stickerBrowser.slot = i;

            ImGui::PopID();
        }

        auto& sticker = skin.stickers[g_stickerBrowser.slot];

        ImGui::SameLine();

        if (ImGui::Button(Tr("Очистить наклейку", "Clear Sticker")))
        {
            const bool wasEffective = sticker.enabled && sticker.kit > 0;
            sticker.kit = 0;

            if (wasEffective)
            {
                skin.enabled = true;
                SkinChanger::ForceUpdate();
            }
        }

        const StickerKitInfo* current = Skins::g_ItemSchema.GetStickerKit(sticker.kit);

        if (current)
        {
            const std::string currentText =
                std::string(Tr("Текущая: ", "Current: ")) + GetStickerDisplayName(*current) + " (ID " + std::to_string(current->id) + ")";
            RenderMutedWrappedText(currentText.c_str());
        }
        else if (sticker.kit > 0)
        {
            const std::string currentText = std::string(Tr("Текущий ID: ", "Current ID: ")) + std::to_string(sticker.kit);
            RenderMutedWrappedText(currentText.c_str());
        }

        ImGui::Spacing();

        const std::string previousSearch = g_stickerBrowser.search;
        RenderSearchBox("StickerBrowserSearch", g_stickerBrowser.search, Tr("Поиск наклеек по имени или ID...", "Search stickers by name or ID..."));

        if (previousSearch != g_stickerBrowser.search)
        {
            g_stickerBrowser.filterInitialized = false;
            g_stickerBrowser.resetScroll = true;
        }

        RefreshStickerFilter();

        if (Skins::g_ItemSchema.GetStickerKits().empty())
        {
            SkinImages::ClearStickerCache();
            ImGui::Spacing();
            RenderMutedWrappedText(Tr("Каталог наклеек не загружен из scripts/items/items_game.txt.", "The sticker catalogue could not be loaded from scripts/items/items_game.txt."));
            return;
        }

        ImGui::Spacing();
        ImGui::TextDisabled("%zu %s", g_stickerBrowser.filtered.size(), Tr("наклеек - А-Я", "stickers - A-Z"));
        ImGui::Spacing();

        int selectedKit = sticker.kit;

        if (RenderVirtualStickerGrid(g_stickerBrowser.filtered, sticker.kit, selectedKit))
        {
            sticker.kit = selectedKit;
            sticker.enabled = true;
            skin.enabled = true;
            SkinChanger::ForceUpdate();
        }
    }

    bool RenderStickerSettings(const ItemDefinitionInfo& item, Config::item_skin_t& skin)
    {
        static std::uint16_t lastDefinitionIndex = 0;
        static int selectedSlot = 0;

        if (lastDefinitionIndex != item.definitionIndex)
        {
            lastDefinitionIndex = item.definitionIndex;
            selectedSlot = 0;
        }

        selectedSlot = std::clamp(selectedSlot, 0, static_cast<int>(skin.stickers.size()) - 1);
        bool changed = false;

        if (MenuUI::BeginCard("##Stickers", Tr("Наклейки", "Stickers")))
        {
            RenderMutedWrappedText(Tr("Используйте Offset X / Offset Y для точного размещения наклейки.", "Use Offset X / Offset Y for precise sticker placement."));
            ImGui::Spacing();

            ImGui::TextUnformatted(Tr("Слот наклейки", "Sticker Slot"));

            for (int i = 0; i < static_cast<int>(skin.stickers.size()); ++i)
            {
                if (i > 0)
                    ImGui::SameLine();

                ImGui::PushID(i);

                char label[8]{};
                snprintf(label, sizeof(label), "%d", i + 1);

                if (ImGui::RadioButton(label, selectedSlot == i))
                    selectedSlot = i;

                ImGui::PopID();
            }

            ImGui::Spacing();

            auto& sticker = skin.stickers[selectedSlot];
            ImGui::PushID(selectedSlot);

            const bool stickerWasEffective = sticker.enabled && sticker.kit > 0;
            const bool toggleChanged = MenuUI::ToggleRow("Enabled", Tr("Включено", "Enabled"), &sticker.enabled);
            const bool stickerIsEffective = sticker.enabled && sticker.kit > 0;

            if (toggleChanged && stickerWasEffective != stickerIsEffective)
                changed = true;

            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(Tr("ID наклейки", "Sticker Kit ID"));
            ImGui::SameLine();

            const float inputWidth = UiScale(120.0f);
            ImGui::SetCursorPosX(MenuUI::RightAlignedControlX(inputWidth));
            ImGui::SetNextItemWidth(inputWidth);

            const bool kitEdited = ImGui::InputInt("##StickerKit", &sticker.kit);
            const bool kitCommitted = ImGui::IsItemDeactivatedAfterEdit();

            if (kitEdited)
                sticker.kit = (std::max)(0, sticker.kit);

            if (kitCommitted && sticker.enabled)
                changed = true;

            if (const StickerKitInfo* stickerInfo = Skins::g_ItemSchema.GetStickerKit(sticker.kit))
                RenderMutedWrappedText(GetStickerDisplayName(*stickerInfo).c_str());
            else if (sticker.kit > 0)
                RenderMutedWrappedText(Tr("Неизвестный ID наклейки.", "Unknown sticker ID."));

            if (ImGui::Button(Tr("Выбрать наклейку...", "Browse Stickers..."), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
                OpenStickerBrowser(item.definitionIndex, selectedSlot);

            ImGui::BeginDisabled(!sticker.enabled || sticker.kit <= 0);

            const bool stickerEffectiveNow = sticker.enabled && sticker.kit > 0;

            MenuUI::SliderFloat("StickerWear", Tr("Износ", "Wear"), &sticker.wear, 0.0f, 1.0f, "%.3f");
            if (ImGui::IsItemDeactivatedAfterEdit() && stickerEffectiveNow)
                changed = true;

            MenuUI::SliderFloat("StickerRotation", Tr("Поворот", "Rotation"), &sticker.rotation, -180.0f, 180.0f, "%.0f deg");
            if (ImGui::IsItemDeactivatedAfterEdit() && stickerEffectiveNow)
                changed = true;

            MenuUI::SliderFloat("StickerOffsetX", Tr("Смещение X", "Offset X"), &sticker.offsetX, StickerPlacement::MIN_OFFSET, StickerPlacement::MAX_OFFSET, "%.3f");
            if (ImGui::IsItemDeactivatedAfterEdit() && stickerEffectiveNow)
                changed = true;

            MenuUI::SliderFloat("StickerOffsetY", Tr("Смещение Y", "Offset Y"), &sticker.offsetY, StickerPlacement::MIN_OFFSET, StickerPlacement::MAX_OFFSET, "%.3f");
            if (ImGui::IsItemDeactivatedAfterEdit() && stickerEffectiveNow)
                changed = true;

            if (ImGui::Button(Tr("Сбросить позицию", "Reset Position")))
            {
                if (sticker.offsetX != 0.0f || sticker.offsetY != 0.0f)
                {
                    sticker.offsetX = 0.0f;
                    sticker.offsetY = 0.0f;

                    if (stickerEffectiveNow)
                        changed = true;
                }
            }

            ImGui::EndDisabled();
            ImGui::PopID();
        }

        MenuUI::EndCard();
        return changed;
    }

    bool RenderAttachmentSettings(Config::item_skin_t& skin)
    {
        bool changed = false;
        auto& keychain = skin.keychain;

        if (MenuUI::BeginCard("##Attachments", Tr("Брелок", "Charm")))
        {
            const bool keychainWasEffective = keychain.enabled && keychain.id > 0;
            const bool keychainToggleChanged = MenuUI::ToggleRow("KeychainEnabled", Tr("Включено", "Enabled"), &keychain.enabled);
            const bool keychainIsEffective = keychain.enabled && keychain.id > 0;

            if (keychainToggleChanged && keychainWasEffective != keychainIsEffective)
                changed = true;

            ImGui::BeginDisabled(!keychain.enabled);

            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(Tr("ID брелока", "Charm ID"));
            ImGui::SameLine();

            const float inputWidth = UiScale(120.0f);

            ImGui::SetCursorPosX(MenuUI::RightAlignedControlX(inputWidth));
            ImGui::SetNextItemWidth(inputWidth);

            const bool keychainIdEdited = ImGui::InputInt("##KeychainID", &keychain.id);
            const bool keychainIdCommitted = ImGui::IsItemDeactivatedAfterEdit();

            if (keychainIdEdited)
                keychain.id = (std::max)(0, keychain.id);

            if (keychainIdCommitted && keychain.enabled)
                changed = true;

            if (keychain.enabled && keychain.id <= 0)
                ImGui::TextDisabled(Tr("Укажите ID брелока больше 0.", "Select a charm ID above 0 to apply this slot."));

            const bool keychainEffectiveNow = keychain.enabled && keychain.id > 0;

            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(Tr("Сид паттерна", "Pattern Seed"));
            ImGui::SameLine();

            ImGui::SetCursorPosX(MenuUI::RightAlignedControlX(inputWidth));
            ImGui::SetNextItemWidth(inputWidth);

            const bool keychainSeedEdited = ImGui::InputInt("##KeychainSeed", &keychain.seed);
            const bool keychainSeedCommitted = ImGui::IsItemDeactivatedAfterEdit();

            if (keychainSeedEdited)
                keychain.seed = std::clamp(keychain.seed, 0, 100000);

            if (keychainSeedCommitted && keychainEffectiveNow)
                changed = true;

            MenuUI::SliderFloat("KeychainOffsetX", Tr("Смещение X", "Offset X"), &keychain.offsetX, -20.0f, 20.0f, "%.3f");
            if (ImGui::IsItemDeactivatedAfterEdit() && keychainEffectiveNow)
                changed = true;

            MenuUI::SliderFloat("KeychainOffsetY", Tr("Смещение Y", "Offset Y"), &keychain.offsetY, -20.0f, 20.0f, "%.3f");
            if (ImGui::IsItemDeactivatedAfterEdit() && keychainEffectiveNow)
                changed = true;

            MenuUI::SliderFloat("KeychainOffsetZ", Tr("Смещение Z", "Offset Z"), &keychain.offsetZ, -20.0f, 20.0f, "%.3f");
            if (ImGui::IsItemDeactivatedAfterEdit() && keychainEffectiveNow)
                changed = true;

            RenderMutedWrappedText(Tr("Подсветка отключена до проверки нативного uint32.", "Highlight is disabled until its native uint32 representation is verified."));

            ImGui::EndDisabled();
        }

        MenuUI::EndCard();
        return changed;
    }

    void RenderSkinGrid(std::uint16_t definitionIndex, Config::item_skin_t& skin, std::string& skinSearch, bool gloveUpdate = false)
    {
        const std::vector<PaintKitInfo>* paintKits = Skins::g_ItemSchema.GetPaintKitsForItem(definitionIndex);

        if (!paintKits)
        {
            ImGui::TextDisabled(Tr("Нет совместимых скинов.", "No compatible skins found."));
            return;
        }

        const ItemDefinitionInfo* itemInfo = Skins::g_ItemSchema.GetItem(definitionIndex);

        std::vector<const PaintKitInfo*> filtered;
        filtered.reserve(paintKits->size());

        for (const auto& paintKit : *paintKits)
        {
            const std::string displayName = GetPaintKitDisplayName(paintKit);

            if (!MatchesSearch(skinSearch, displayName) && !MatchesSearch(skinSearch, paintKit.name) && !MatchesSearch(skinSearch, paintKit.descriptionTag))
                continue;

            filtered.emplace_back(&paintKit);
        }

        std::sort(filtered.begin(), filtered.end(), [](const PaintKitInfo* lhs, const PaintKitInfo* rhs)
            {
                if (!lhs || !rhs)
                    return lhs != nullptr;

                if (lhs->id == 0)
                    return rhs->id != 0;

                if (rhs->id == 0)
                    return false;

                return DisplayNameLess(GetPaintKitDisplayName(*lhs), GetPaintKitDisplayName(*rhs));
            });

        if (filtered.empty())
        {
            ImGui::TextDisabled(Tr("Скины не найдены.", "No skins match the search."));
            return;
        }

        RenderAssetGrid("##SkinGrid", filtered, [&](const PaintKitInfo* paintKit, float cardWidth)
            {
                const std::string displayName = GetPaintKitDisplayName(*paintKit);
                const bool selected = skin.paintKit == paintKit->id;

                char id[64]{};
                snprintf(id, sizeof(id), "Skin_%d", paintKit->id);

                std::string subtitle;

                if (paintKit->id != 0)
                    subtitle = "ID " + std::to_string(paintKit->id);

                const SkinImages::Image* image = itemInfo ? SkinImages::GetPaintKitImage(*itemInfo, *paintKit) : nullptr;

                const SkinRarity rarity = GetPaintKitRarity(*paintKit, itemInfo);
                const ImU32 rarityColor = RarityColorU32(rarity);

                if (AssetCard(id, displayName, subtitle, selected, cardWidth, image, SKIN_PREVIEW_SCALE, rarityColor, rarity))
                {
                    bool changed = false;

                    if (skin.paintKit != paintKit->id)
                    {
                        skin.paintKit = paintKit->id;
                        changed = true;
                    }

                    if (!skin.enabled)
                    {
                        skin.enabled = true;
                        changed = true;
                    }

                    if (changed)
                    {
                        if (gloveUpdate)
                            GloveChanger::ForceUpdate();
                        else
                            SkinChanger::ForceUpdate();
                    }
                }
            });
    }

    void RenderWeaponCard(const ItemDefinitionInfo* item, std::uint16_t& selectedWeapon, float cardWidth)
    {
        if (!item)
            return;

        const std::string displayName = GetItemDisplayName(*item);

        char id[64]{};
        snprintf(id, sizeof(id), "Weapon_%u", static_cast<unsigned int>(item->definitionIndex));

        const auto configIt = cfg.weapons.find(item->definitionIndex);
        const bool configured =
            configIt != cfg.weapons.end() &&
            configIt->second.enabled &&
            configIt->second.paintKit > 0;

        const SkinImages::Image* image = SkinImages::GetModelPreview(*item);

        SkinRarity rarity = SkinRarity::Default;
        if (item->isKnife || item->isGlove)
        {
            rarity = SkinRarity::Extraordinary;
        }
        else if (configured)
        {
            if (const auto* pks = Skins::g_ItemSchema.GetPaintKitsForItem(item->definitionIndex))
            {
                for (const auto& pk : *pks)
                {
                    if (pk.id == configIt->second.paintKit)
                    {
                        rarity = GetPaintKitRarity(pk, item);
                        if (const SkinImages::Image* skinImg = SkinImages::GetPaintKitImage(*item, pk))
                            image = skinImg;
                        break;
                    }
                }
            }
        }

        if (AssetCard(id, displayName, configured ? Tr("Готово", "Ready") : "", selectedWeapon == item->definitionIndex, cardWidth, image, 1.0f, RarityColorU32(rarity), rarity))
            selectedWeapon = item->definitionIndex;
    }

    void RenderCurrentInventory(std::uint16_t& selectedWeapon, const std::string& search)
    {
        const std::vector<std::uint16_t> ownedWeapons = SkinChanger::GetOwnedWeaponDefinitionIndices();

        std::vector<const ItemDefinitionInfo*> entries;
        entries.reserve(ownedWeapons.size());

        for (const std::uint16_t definitionIndex : ownedWeapons)
        {
            const ItemDefinitionInfo* item = Skins::g_ItemSchema.GetItem(definitionIndex);

            if (!item || !item->isWeapon)
                continue;

            if (item->isKnife)
                continue;

            if (!IsWeaponAllowedForTeam(definitionIndex, g_editTeam))
                continue;

            const std::string displayName = GetItemDisplayName(*item);

            if (!MatchesSearch(search, displayName) && !MatchesSearch(search, item->itemName))
                continue;

            entries.emplace_back(item);
        }

        std::sort(entries.begin(), entries.end(), [](const ItemDefinitionInfo* lhs, const ItemDefinitionInfo* rhs)
            {
                if (!lhs || !rhs)
                    return lhs != nullptr;

                return DisplayNameLess(GetItemDisplayName(*lhs), GetItemDisplayName(*rhs));
            });

        if (entries.empty())
            return;

        if (g_FontContentBold)
            ImGui::PushFont(g_FontContentBold);

        ImGui::TextUnformatted(Tr("Текущий инвентарь", "Current Inventory"));

        if (g_FontContentBold)
            ImGui::PopFont();

        ImGui::Separator();

        RenderAssetGrid("##CurrentInventoryGrid", entries, [&](const ItemDefinitionInfo* item, float cardWidth)
            {
                RenderWeaponCard(item, selectedWeapon, cardWidth);
            });

        ImGui::Spacing();
        ImGui::Spacing();
    }

    void RenderGunBrowser(std::uint16_t& selectedWeapon)
    {
        static std::string search;

        RenderSearchBox("GunSearch", search, Tr("Поиск оружия...", "Search weapons..."));
        ImGui::Spacing();

        RenderCurrentInventory(selectedWeapon, search);

        const auto& items = Skins::g_ItemSchema.GetItems();

        for (WeaponCategory cat : kWeaponCategories)
        {
            std::vector<const ItemDefinitionInfo*> categoryItems;

            for (const auto& item : items)
            {
                if (!item.isWeapon || GetWeaponCategory(item) != cat)
                    continue;

                if (item.isKnife)
                    continue;

                if (!IsWeaponAllowedForTeam(item.definitionIndex, g_editTeam))
                    continue;

                const std::string displayName = GetItemDisplayName(item);

                if (!MatchesSearch(search, displayName) && !MatchesSearch(search, item.itemName))
                    continue;

                categoryItems.emplace_back(&item);
            }

            if (categoryItems.empty())
                continue;

            std::sort(categoryItems.begin(), categoryItems.end(), [](const ItemDefinitionInfo* lhs, const ItemDefinitionInfo* rhs)
                {
                    if (!lhs || !rhs)
                        return lhs != nullptr;

                    return DisplayNameLess(GetItemDisplayName(*lhs), GetItemDisplayName(*rhs));
                });

            const char* categoryName = GetCategoryName(cat);

            if (g_FontContentBold)
                ImGui::PushFont(g_FontContentBold);

            ImGui::TextUnformatted(categoryName);

            if (g_FontContentBold)
                ImGui::PopFont();

            ImGui::Separator();

            char gridId[64]{};
            snprintf(gridId, sizeof(gridId), "##CatGrid_%d", static_cast<int>(cat));

            RenderAssetGrid(gridId, categoryItems, [&](const ItemDefinitionInfo* item, float cardWidth)
                {
                    RenderWeaponCard(item, selectedWeapon, cardWidth);
                });

            ImGui::Spacing();
            ImGui::Spacing();
        }
    }

    struct CustomColorPage
    {
        bool open = false;
        std::uint16_t definition = 0;
        int team = -1;
        int slot = 2;
        char hex[8]{};
        bool hexFollowsSlot = true;
    };

    CustomColorPage g_customColorPage{};

    // #242829, #9EA3AC, #1881CC, and a fourth dark slot. Packed little-endian RGBA.
    constexpr std::uint32_t kDefaultSlotColors[4] = {
        0xFF292824u,
        0xFFACA39Eu,
        0xFFCC8118u,
        0xFF141210u
    };

    void CloseCustomColorPage()
    {
        g_customColorPage.open = false;
        g_customColorPage.hexFollowsSlot = true;
    }

    void TouchCustomColor(bool gloves)
    {
        if (gloves)
            GloveChanger::ForceUpdate();
        else
            SkinChanger::ForceUpdate();
    }

    std::uint32_t PackRgb(int red, int green, int blue)
    {
        red = std::clamp(red, 0, 255);
        green = std::clamp(green, 0, 255);
        blue = std::clamp(blue, 0, 255);
        return 0xFF000000u
            | (static_cast<std::uint32_t>(blue) << 16)
            | (static_cast<std::uint32_t>(green) << 8)
            | static_cast<std::uint32_t>(red);
    }

    void UnpackRgb(std::uint32_t packed, int& red, int& green, int& blue)
    {
        red = static_cast<int>(packed & 0xFFu);
        green = static_cast<int>((packed >> 8) & 0xFFu);
        blue = static_cast<int>((packed >> 16) & 0xFFu);
    }

    void FormatHex(std::uint32_t packed, char out[8])
    {
        snprintf(out, 8, "%02X%02X%02X",
            static_cast<unsigned>(packed & 0xFFu),
            static_cast<unsigned>((packed >> 8) & 0xFFu),
            static_cast<unsigned>((packed >> 16) & 0xFFu));
    }

    bool ParseHex(const char* text, std::uint32_t& out)
    {
        if (!text)
            return false;

        if (text[0] == '#')
            ++text;

        unsigned value = 0;
        int digits = 0;
        for (const char* cursor = text; *cursor; ++cursor)
        {
            if (digits >= 6)
                return false;

            const char c = *cursor;
            value <<= 4;
            if (c >= '0' && c <= '9')
                value |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f')
                value |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                value |= static_cast<unsigned>(c - 'A' + 10);
            else
                return false;

            ++digits;
        }

        if (digits != 6)
            return false;

        out = PackRgb(static_cast<int>((value >> 16) & 0xFFu), static_cast<int>((value >> 8) & 0xFFu), static_cast<int>(value & 0xFFu));
        return true;
    }

    bool IsPlaceholderPalette(const Config::item_skin_t& skin)
    {
        for (int i = 0; i < 4; ++i)
        {
            if (skin.colors[i] != kDefaultSlotColors[i])
                return false;
        }
        return true;
    }

    std::uint32_t SlotDisplayColor(const Config::item_skin_t& skin, int slot, bool seen, std::uint32_t observed)
    {
        if (slot < 0 || slot > 3)
            return 0xFFFFFFFFu;
        if (skin.colors[slot] != 0 && !IsPlaceholderPalette(skin))
            return skin.colors[slot];
        if (seen && observed != 0)
            return observed;
        return 0xFFFFFFFFu;
    }

    // The finish's own colours, captured when its material was built. The old
    // hardcoded quartet is thrown away the moment a real slot has been seen.
    void AdoptObservedColors(Config::item_skin_t& skin)
    {
        if (skin.paintKit <= 0)
            return;

        std::uint32_t observed[4]{};
        bool seen[4]{};
        bool any = false;
        for (int i = 0; i < 4; ++i)
        {
            seen[i] = CustomColor::ObservedColor(skin.paintKit, i, observed[i]);
            any = any || seen[i];
        }
        if (!any)
            return;

        const bool empty = (skin.colors[0] | skin.colors[1] | skin.colors[2] | skin.colors[3]) == 0;
        const bool placeholder = IsPlaceholderPalette(skin);
        if (!empty && !placeholder)
            return;

        for (int i = 0; i < 4; ++i)
            skin.colors[i] = seen[i] ? observed[i] : 0;
    }

    void EnsureDefaultColors(Config::item_skin_t& skin)
    {
        AdoptObservedColors(skin);
    }

    void SyncCustomColorPage(std::uint16_t definition)
    {
        if (g_customColorPage.definition == definition && g_customColorPage.team == g_editTeam)
            return;

        g_customColorPage.open = false;
        g_customColorPage.definition = definition;
        g_customColorPage.team = g_editTeam;
        g_customColorPage.slot = 2;
        g_customColorPage.hexFollowsSlot = true;
    }

    bool RenderCustomColorButton(std::uint16_t definition, Config::item_skin_t& skin, bool gloves)
    {
        SyncCustomColorPage(definition);

        if (skin.paintKit <= 0)
        {
            g_customColorPage.open = false;
            return false;
        }

        if (g_customColorPage.open)
        {
            if (ImGui::Button(Tr("< К скинам", "< Back to skins")))
                CloseCustomColorPage();
            return g_customColorPage.open;
        }

        if (ImGui::Button(Tr("Свои цвета", "Custom colors")))
        {
            AdoptObservedColors(skin);
            g_customColorPage.open = true;
            g_customColorPage.slot = 0;
            g_customColorPage.hexFollowsSlot = true;
            TouchCustomColor(gloves);
        }
        else if (skin.customColors)
        {
            ImGui::SameLine();
            ImGui::TextDisabled(Tr("вкл", "on"));
        }

        return g_customColorPage.open;
    }

    void RenderCustomColorEditor(std::uint16_t definition, Config::item_skin_t& skin, bool gloves)
    {
        if (!g_customColorPage.open || skin.paintKit <= 0 || g_customColorPage.definition != definition)
            return;

        const int slot = std::clamp(g_customColorPage.slot, 0, 3);
        g_customColorPage.slot = slot;

        AdoptObservedColors(skin);

        bool seen[4]{};
        std::uint32_t observed[4]{};
        bool anySeen = false;
        int shown = 0;
        int firstShown = -1;
        for (int i = 0; i < 4; ++i)
        {
            seen[i] = CustomColor::ObservedColor(skin.paintKit, i, observed[i]);
            anySeen = anySeen || seen[i];
        }

        shown = 4;
        firstShown = 0;

        const float height = std::max(UiScale(260.0f), ImGui::GetContentRegionAvail().y - UiScale(4.0f));
        if (MenuUI::BeginSizedCard("##CustomColors", Tr("Свои цвета", "Custom colors"), ImVec2(0.0f, height), ImGuiWindowFlags_NoNavFocus))
        {
            bool apply = skin.customColors && !IsPlaceholderPalette(skin);
            if (MenuUI::ToggleRow("ApplyCustomColors", Tr("Красить этот скин", "Tint this skin"), &apply))
            {
                skin.customColors = apply;
                if (apply)
                {
                    AdoptObservedColors(skin);
                    skin.enabled = true;
                }
                TouchCustomColor(gloves);
            }

            ImGui::Spacing();

            if (shown == 0)
            {
                RenderMutedWrappedText(Tr(
                    "В материале этого скина цветовые слоты ещё не попались. Возьми оружие в руки и открой страницу снова: подтянутся только те цвета, которые скин сам использует.",
                    "This finish has not reported colour slots yet. Hold the weapon and open this page again. Only colours the material actually uses will show up."));
            }
            else
            {
                const bool slotShown = anySeen ? seen[slot] : (skin.colors[slot] != 0 && !IsPlaceholderPalette(skin));
                if (!slotShown && firstShown >= 0)
                    g_customColorPage.slot = firstShown;

                for (int i = 0; i < 4; ++i)
                {
                    ImGui::PushID(i + 1);
                    int red = 0;
                    int green = 0;
                    int blue = 0;
                    const std::uint32_t displayed = SlotDisplayColor(skin, i, seen[i], observed[i]);
                    UnpackRgb(displayed, red, green, blue);
                    const ImVec4 preview(red / 255.0f, green / 255.0f, blue / 255.0f, 1.0f);

                    if (i != firstShown)
                        ImGui::SameLine();

                    if (i == g_customColorPage.slot)
                        ImGui::PushStyleColor(ImGuiCol_Border, ImGui::GetStyleColorVec4(ImGuiCol_Text));

                    if (ImGui::ColorButton("##Slot", preview, ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_NoTooltip, ImVec2(UiScale(36.0f), UiScale(36.0f))))
                    {
                        g_customColorPage.slot = i;
                        g_customColorPage.hexFollowsSlot = true;
                        if (skin.colors[i] == 0 || IsPlaceholderPalette(skin))
                            skin.colors[i] = displayed;
                    }

                    if (i == g_customColorPage.slot)
                        ImGui::PopStyleColor();

                    ImGui::PopID();
                }

                const int edit = g_customColorPage.slot;
                const std::uint32_t editColor = SlotDisplayColor(skin, edit, seen[edit], observed[edit]);
                char shownHex[8]{};
                FormatHex(editColor, shownHex);
                ImGui::Text("%s %d  #%s", Tr("Цвет", "Color"), edit + 1, shownHex);

                int red = 0;
                int green = 0;
                int blue = 0;
                UnpackRgb(editColor, red, green, blue);
                float wheel[3] = { red / 255.0f, green / 255.0f, blue / 255.0f };

                ImGui::SetNextItemWidth(UiScale(280.0f));
                if (ImGui::ColorPicker3("##Wheel", wheel,
                    ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_PickerHueWheel | ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_NoLabel))
                {
                    skin.colors[edit] = PackRgb(
                        static_cast<int>(wheel[0] * 255.0f + 0.5f),
                        static_cast<int>(wheel[1] * 255.0f + 0.5f),
                        static_cast<int>(wheel[2] * 255.0f + 0.5f));
                    skin.customColors = true;
                    skin.enabled = true;
                    g_customColorPage.hexFollowsSlot = true;
                }
                if (ImGui::IsItemDeactivatedAfterEdit())
                    TouchCustomColor(gloves);

                const char* channelNames[3] = { "R", "G", "B" };
                int channels[3] = { red, green, blue };
                UnpackRgb(editColor, channels[0], channels[1], channels[2]);
                for (int channel = 0; channel < 3; ++channel)
                {
                    ImGui::PushID(channel);
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(channelNames[channel]);
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(UiScale(220.0f));
                    const bool moved = ImGui::SliderInt("##Channel", &channels[channel], 0, 255);
                    const bool commit = ImGui::IsItemDeactivatedAfterEdit();
                    ImGui::PopID();

                    if (moved)
                    {
                        skin.colors[edit] = PackRgb(channels[0], channels[1], channels[2]);
                        skin.customColors = true;
                        skin.enabled = true;
                        g_customColorPage.hexFollowsSlot = true;
                    }
                    if (commit)
                        TouchCustomColor(gloves);
                }

                if (g_customColorPage.hexFollowsSlot)
                    FormatHex(skin.colors[edit], g_customColorPage.hex);

                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("HEX");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(UiScale(120.0f));
                if (ImGui::InputText("##Hex", g_customColorPage.hex, sizeof(g_customColorPage.hex),
                    ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_CharsUppercase))
                    g_customColorPage.hexFollowsSlot = false;

                if (ImGui::IsItemDeactivatedAfterEdit())
                {
                    std::uint32_t parsed = 0;
                    if (ParseHex(g_customColorPage.hex, parsed))
                    {
                        skin.colors[edit] = parsed;
                        skin.customColors = true;
                        skin.enabled = true;
                        TouchCustomColor(gloves);
                    }
                    g_customColorPage.hexFollowsSlot = true;
                }

                if (seen[edit] && ImGui::Button(Tr("Сбросить", "Reset")))
                {
                    skin.colors[edit] = observed[edit];
                    skin.customColors = true;
                    skin.enabled = true;
                    g_customColorPage.hexFollowsSlot = true;
                    TouchCustomColor(gloves);
                }
            }

            ImGui::Spacing();
            RenderMutedWrappedText(Tr(
                "Четыре слота — это цвета, которые шейдер скина смешивает. Крути их здесь. Если рисунок запечён в текстуру, как красный корпус «Кода красного», сама картинка не перекрасится.",
                "These four slots are the colours the finish shader mixes. Set them here. A picture baked into the texture, like the red body of Code Red, is not repainted."));
        }

        MenuUI::EndSizedCard();
    }

    void RenderGunDetails(std::uint16_t& selectedWeapon)
    {
        const ItemDefinitionInfo* selectedItem = Skins::g_ItemSchema.GetItem(selectedWeapon);

        if (!selectedItem)
        {
            selectedWeapon = 0;
            CloseStickerBrowser();
            return;
        }

        auto& skin = cfg.weapons[selectedWeapon];

        if (ImGui::Button(Tr("< Назад к оружию", "< Back to Weapons")))
        {
            selectedWeapon = 0;
            CloseStickerBrowser();
            CloseCustomColorPage();
            return;
        }

        ImGui::SameLine();

        if (g_FontContentBold)
            ImGui::PushFont(g_FontContentBold);

        ImGui::TextUnformatted(GetItemDisplayName(*selectedItem).c_str());

        if (g_FontContentBold)
            ImGui::PopFont();

        ImGui::SameLine();
        const bool customColors = RenderCustomColorButton(selectedWeapon, skin, false);

        ImGui::Spacing();

        if (customColors)
        {
            RenderCustomColorEditor(selectedWeapon, skin, false);
        }
        else
        {
            static std::string skinSearch;

            const float skinBrowserHeight = std::max(UiScale(220.0f), ImGui::GetContentRegionAvail().y - UiScale(4.0f));

            if (MenuUI::BeginSizedCard("##GunSkinBrowser", Tr("Скины", "Skins"), ImVec2(0.0f, skinBrowserHeight),
                ImGuiWindowFlags_NoNavFocus))
            {
                RenderSearchBox("GunSkinSearch", skinSearch, Tr("Поиск скинов...", "Search skins..."));
                ImGui::Spacing();

                const float gridHeight = (std::max)(1.0f, ImGui::GetContentRegionAvail().y);

                if (ImGui::BeginChild("##GunSkinGridScroll", ImVec2(0.0f, gridHeight), ImGuiChildFlags_None, ImGuiWindowFlags_NoNavFocus))
                    RenderSkinGrid(selectedWeapon, skin, skinSearch);

                ImGui::EndChild();
            }

            MenuUI::EndSizedCard();
        }

        ImGui::Spacing();

        // Weapon preview is not part of the skinchanger. Closing here drops a panel
        // that an older build may still have requested for this gun.
        ModelPreview::Close();
    }

    void RenderGuns()
    {
        static std::uint16_t selectedWeapon = 0;

        if (selectedWeapon != 0 && !IsWeaponAllowedForTeam(selectedWeapon, g_editTeam))
        {
            selectedWeapon = 0;
            CloseStickerBrowser();
            CloseCustomColorPage();
        }

        if (selectedWeapon == 0)
            RenderGunBrowser(selectedWeapon);
        else
            RenderGunDetails(selectedWeapon);
    }

    template <typename FilterFn>
    void RenderModelBrowser(
        const char* searchId,
        const char* searchHint,
        const char* gridId,
        std::string& search,
        std::uint16_t& selectedDefinition,
        FilterFn filterFn)
    {
        RenderSearchBox(searchId, search, searchHint);
        ImGui::Spacing();

        std::vector<const ItemDefinitionInfo*> entries;
        for (const auto& item : Skins::g_ItemSchema.GetItems())
        {
            if (!filterFn(item))
                continue;
            const std::string displayName = GetItemDisplayName(item);

            if (!MatchesSearch(search, displayName) && !MatchesSearch(search, item.itemName))
                continue;

            entries.emplace_back(&item);
        }

        std::sort(entries.begin(), entries.end(), [](const ItemDefinitionInfo* lhs, const ItemDefinitionInfo* rhs)
            {
                if (!lhs || !rhs)
                    return lhs != nullptr;

                return DisplayNameLess(GetItemDisplayName(*lhs), GetItemDisplayName(*rhs));
            });

        RenderAssetGrid(gridId, entries, [&](const ItemDefinitionInfo* item, float cardWidth)
            {
                const std::string displayName = GetItemDisplayName(*item);

                char id[64]{};
                snprintf(id, sizeof(id), "Model_%u", static_cast<unsigned int>(item->definitionIndex));

                const SkinImages::Image* image = SkinImages::GetModelPreview(*item);
                SkinRarity rarity = (item->isKnife || item->isGlove)
                    ? SkinRarity::Extraordinary
                    : SkinRarity::Default;

                int configuredKit = 0;
                if (item->isKnife)
                {
                    auto it = cfg.knives.find(item->definitionIndex);
                    if (it != cfg.knives.end() && it->second.enabled && it->second.paintKit > 0)
                        configuredKit = it->second.paintKit;
                }
                else if (item->isGlove)
                {
                    auto it = cfg.gloves.find(item->definitionIndex);
                    if (it != cfg.gloves.end() && it->second.enabled && it->second.paintKit > 0)
                        configuredKit = it->second.paintKit;
                }

                if (configuredKit > 0)
                {
                    if (const auto* pks = Skins::g_ItemSchema.GetPaintKitsForItem(item->definitionIndex))
                    {
                        for (const auto& pk : *pks)
                        {
                            if (pk.id == configuredKit)
                            {
                                if (const SkinImages::Image* skinImg = SkinImages::GetPaintKitImage(*item, pk))
                                    image = skinImg;
                                rarity = GetPaintKitRarity(pk, item);
                                break;
                            }
                        }
                    }
                }

                if (AssetCard(id, displayName, "", selectedDefinition == item->definitionIndex, cardWidth, image, 1.0f, RarityColorU32(rarity), rarity))
                    selectedDefinition = item->definitionIndex;
            });
    }

    void RenderKnifeDetails(std::uint16_t& selectedKnife)
    {
        const ItemDefinitionInfo* itemInfo = Skins::g_ItemSchema.GetItem(selectedKnife);

        if (!itemInfo)
        {
            selectedKnife = 0;
            return;
        }

        if (ImGui::Button(Tr("< Назад к ножам", "< Back to Knives")))
        {
            selectedKnife = 0;
            CloseCustomColorPage();
            return;
        }

        ImGui::SameLine();

        if (g_FontContentBold)
            ImGui::PushFont(g_FontContentBold);

        ImGui::TextUnformatted(GetItemDisplayName(*itemInfo).c_str());

        if (g_FontContentBold)
            ImGui::PopFont();

        if (cfg.knifeDefinition != selectedKnife)
        {
            cfg.knifeDefinition = selectedKnife;
            SkinChanger::ForceUpdate();
        }

        auto& skin = cfg.knives[selectedKnife];

        ImGui::SameLine();
        const bool customColors = RenderCustomColorButton(selectedKnife, skin, false);

        ImGui::Spacing();
        if (customColors)
        {
            RenderCustomColorEditor(selectedKnife, skin, false);
            return;
        }

        static std::string skinSearch;

        RenderSearchBox("KnifeSkinSearch", skinSearch, Tr("Поиск скинов ножей...", "Search knife skins..."));
        ImGui::Spacing();

        RenderSkinGrid(selectedKnife, skin, skinSearch);
    }

    void RenderKnives()
    {
        static std::uint16_t selectedKnife = 0;
        static std::string search;

        if (selectedKnife != 0)
        {
            RenderKnifeDetails(selectedKnife);
            return;
        }

        RenderModelBrowser(
            "KnifeSearch",
            Tr("Поиск ножей...", "Search knives..."),
            "##KnifeGrid",
            search,
            selectedKnife,
            [](const ItemDefinitionInfo& item)
            {
                return item.isKnife && item.definitionIndex >= 500;
            });
    }

    void RenderGloveDetails(std::uint16_t& selectedGlove)
    {
        const ItemDefinitionInfo* itemInfo = Skins::g_ItemSchema.GetItem(selectedGlove);

        if (!itemInfo)
        {
            selectedGlove = 0;
            return;
        }

        if (ImGui::Button(Tr("< Назад к перчаткам", "< Back to Gloves")))
        {
            selectedGlove = 0;
            CloseCustomColorPage();
            return;
        }

        ImGui::SameLine();

        if (g_FontContentBold)
            ImGui::PushFont(g_FontContentBold);

        ImGui::TextUnformatted(GetItemDisplayName(*itemInfo).c_str());

        if (g_FontContentBold)
            ImGui::PopFont();

        if (cfg.gloveDefinition != selectedGlove)
        {
            cfg.gloveDefinition = selectedGlove;
            GloveChanger::ForceUpdate();
        }

        auto& skin = cfg.gloves[selectedGlove];

        ImGui::SameLine();
        const bool customColors = RenderCustomColorButton(selectedGlove, skin, true);

        ImGui::Spacing();
        if (customColors)
        {
            RenderCustomColorEditor(selectedGlove, skin, true);
            return;
        }

        static std::string skinSearch;

        RenderSearchBox("GloveSkinSearch", skinSearch, Tr("Поиск расцветок перчаток...", "Search glove finishes..."));
        ImGui::Spacing();

        RenderSkinGrid(selectedGlove, skin, skinSearch, true);
    }

    void RenderGloves()
    {
        static std::uint16_t selectedGlove = 0;
        static std::string search;

        if (selectedGlove != 0)
        {
            RenderGloveDetails(selectedGlove);
            return;
        }

        RenderModelBrowser(
            "GloveSearch",
            Tr("Поиск перчаток...", "Search gloves..."),
            "##GloveGrid",
            search,
            selectedGlove,
            [](const ItemDefinitionInfo& item)
            {
                return item.isGlove && item.definitionIndex != 5028 && item.definitionIndex != 5029;
            });
    }

    void RenderAgents()
    {
        static std::string search;
        const bool terrorists = g_editTeam == Config::TEAM_T;

        std::uint16_t& selectedDefinition = cfg.agentDefinition;

        if (ImGui::Button(Tr("Сбросить агента", "Use Default Agent")) && selectedDefinition != 0)
        {
            selectedDefinition = 0;
            AgentVoice::Reset();
            SkinChanger::ForceAgentUpdate();
        }

        if (selectedDefinition != 0)
        {
            const ItemDefinitionInfo* selected = Skins::g_ItemSchema.GetItem(selectedDefinition);
            const bool wrongSide = selected && ((terrorists && !selected->isTerroristAgent) || (!terrorists && !selected->isCounterTerroristAgent));

            if (!selected || !selected->isAgent || !selected->hasUsableAgentModel || wrongSide || SkinChanger::IsAgentDefinitionRejected(selectedDefinition))
            {
                selectedDefinition = 0;
                AgentVoice::Reset();
                SkinChanger::ForceAgentUpdate();
            }
            else
            {
                ImGui::SameLine();
                ImGui::TextDisabled("%s: %s", Tr("Выбран", "Selected"), GetItemDisplayName(*selected).c_str());
            }
        }

        ImGui::Spacing();
        RenderSearchBox("AgentSearch", search, terrorists ? Tr("Поиск террористов...", "Search terrorists...") : Tr("Поиск спецназа...", "Search counter-terrorists..."));
        ImGui::Spacing();

        std::vector<const ItemDefinitionInfo*> entries;

        for (const auto& item : Skins::g_ItemSchema.GetItems())
        {
            if (!item.isAgent || !item.hasUsableAgentModel || SkinChanger::IsAgentDefinitionRejected(item.definitionIndex))
                continue;

            if (terrorists && !item.isTerroristAgent)
                continue;

            if (!terrorists && !item.isCounterTerroristAgent)
                continue;

            const std::string displayName = GetItemDisplayName(item);

            if (!MatchesSearch(search, displayName) && !MatchesSearch(search, item.itemName))
                continue;

            entries.emplace_back(&item);
        }

        std::sort(entries.begin(), entries.end(), [](const ItemDefinitionInfo* lhs, const ItemDefinitionInfo* rhs)
            {
                if (!lhs || !rhs)
                    return lhs != nullptr;

                return DisplayNameLess(GetItemDisplayName(*lhs), GetItemDisplayName(*rhs));
            });

        const float splitHeight = (std::max)(UiScale(280.0f), ImGui::GetContentRegionAvail().y);

        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(UiScale(5.0f), 0.0f));

        if (ImGui::BeginTable("##AgentPreviewSplit", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings))
        {
            ImGui::TableSetupColumn("##AgentCardsColumn", ImGuiTableColumnFlags_WidthStretch, 4.0f);
            ImGui::TableSetupColumn("##AgentPreviewColumn", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableNextRow();

            ImGui::TableSetColumnIndex(0);

            if (MenuUI::BeginSizedCard("##AgentBrowserPane", Tr("Агенты", "Agents"), ImVec2(0.0f, splitHeight), ImGuiWindowFlags_NoNavFocus))
            {
                RenderAssetGrid("##AgentGrid", entries, [&](const ItemDefinitionInfo* item, float cardWidth)
                    {
                        if (!item)
                            return;

                        const std::string displayName = GetItemDisplayName(*item);

                        char id[64]{};
                        snprintf(id, sizeof(id), "Agent_%u", static_cast<unsigned int>(item->definitionIndex));

                        const SkinImages::Image* image = SkinImages::GetModelPreview(*item);
                        const bool selected = selectedDefinition == item->definitionIndex;

                        if (AssetCard(id, displayName, selected ? Tr("Выбрано", "Selected") : "", selected, cardWidth, image))
                        {
                            selectedDefinition = item->definitionIndex;
                            AgentVoice::Reset();
                            SkinChanger::ForceAgentUpdate();
                        }
                    });
            }

            MenuUI::EndSizedCard();
            ImGui::TableSetColumnIndex(1);

            if (MenuUI::BeginSizedCard("##AgentPreviewPane", Tr("Превью", "Preview"), ImVec2(0.0f, splitHeight),
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNavFocus))
            {
                const ItemDefinitionInfo* previewAgent = selectedDefinition != 0 ? Skins::g_ItemSchema.GetItem(selectedDefinition) : nullptr;

                if (previewAgent && previewAgent->isAgent && previewAgent->hasUsableAgentModel && !SkinChanger::IsAgentDefinitionRejected(previewAgent->definitionIndex))
                {
                    const ModelPreview::Request request = ModelPreview::MakeAgentRequest(previewAgent->definitionIndex);
                    ModelPreviewWidget::UpdateRequest(request);
                    ModelPreviewWidget::Render(request, 0.0f, ImGui::GetContentRegionAvail().y);
                }
                else
                {
                    const char* message = Tr("Выберите агента для превью.", "Select an agent to preview.");
                    const ImVec2 textSize = ImGui::CalcTextSize(message);
                    const ImVec2 available = ImGui::GetContentRegionAvail();

                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (std::max)(0.0f, (available.x - textSize.x) * 0.5f));
                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (std::max)(0.0f, (available.y - textSize.y) * 0.5f));
                    ImGui::TextDisabled("%s", message);
                }
            }

            MenuUI::EndSizedCard();
            ImGui::EndTable();
        }

        ImGui::PopStyleVar();
    }

    void RenderMusicKits()
    {
        static std::string search;
        static std::string appliedSearch;
        static std::vector<const MusicKitInfo*> entries;
        static bool initialized = false;

        auto& selectedId = cfg.musicKitId;
        const auto& kits = Skins::g_ItemSchema.GetMusicKits();

        if (selectedId && !Skins::g_ItemSchema.GetMusicKit(selectedId))
        {
            selectedId = 0;
            MusicKitChanger::PublishSettings();
        }

        RenderSearchBox("MusicKitSearch", search, Tr("Поиск музыкальных наборов...", "Search music kits..."));
        ImGui::Spacing();

        if (kits.empty())
            ImGui::TextDisabled(Tr("Не удалось загрузить музыкальные наборы.", "Failed to load music kits."));

        if (!initialized || search != appliedSearch)
        {
            initialized = true;
            appliedSearch = search;

            std::string query = search;
            std::transform(query.begin(), query.end(), query.begin(), [](unsigned char c)
                {
                    return static_cast<char>(std::tolower(c));
                });

            entries.clear();
            entries.emplace_back(nullptr);

            for (const auto& kit : kits)
            {
                if (query.empty() || kit.searchText.find(query) != std::string::npos)
                    entries.emplace_back(&kit);
            }

            std::sort(entries.begin() + 1, entries.end(), [](const MusicKitInfo* a, const MusicKitInfo* b)
                {
                    return DisplayNameLess(a->displayName, b->displayName);
                });
        }

        if (MenuUI::BeginSizedCard("##MusicKitBrowser", Tr("Музыкальные наборы", "Music Kits"), ImVec2(0.0f, (std::max)(UiScale(280.0f), ImGui::GetContentRegionAvail().y)), ImGuiWindowFlags_NoNavFocus))
        {
            RenderAssetGrid("##MusicKitGrid", entries, [&](const MusicKitInfo* kit, float cardWidth)
                {
                    const int id = kit ? kit->id : 0;
                    char widgetId[48]{};
                    snprintf(widgetId, sizeof(widgetId), "MusicKit_%d", id);

                    const bool selected = selectedId == id;
                    const std::string title = kit ? kit->displayName : Tr("Стандартный", "Default");
                    const char* subtitle = kit ? "" : Tr("Использовать стандартный", "Use equipped music");

                    if (selected)
                        subtitle = Tr("Выбрано", "Selected");

                    if (AssetCard(widgetId, title, subtitle, selected, cardWidth, kit ? SkinImages::GetMusicKitImage(id) : nullptr))
                    {
                        selectedId = id;
                        MusicKitChanger::PublishSettings();
                    }
                });
        }

        MenuUI::EndSizedCard();
    }

}  // namespace

bool SyncLoadoutSide()
{
    if (!g_ctx || !g_ctx->local_pawn)
        return false;
    const Team team = g_ctx->local_pawn->getTeam();
    if (team == Team::T)
        g_editTeam = Config::TEAM_T;
    else if (team == Team::CT)
        g_editTeam = Config::TEAM_CT;
    else
        return false;
    g_cfg = &Config::loadouts[g_editTeam & 1];
    return true;
}

void ApplySharedLookToOtherTeam()
{
    const int src = g_editTeam & 1;
    const int dst = src ^ 1;
    Config::skin_changer_t& from = Config::loadouts[src];
    Config::skin_changer_t& to = Config::loadouts[dst];

    const auto sharedGun = [](std::uint16_t definition)
    {
        return tOnlyWeapons.find(definition) == tOnlyWeapons.end()
            && ctOnlyWeapons.find(definition) == ctOnlyWeapons.end();
    };

    for (auto it = to.weapons.begin(); it != to.weapons.end();)
    {
        if (sharedGun(it->first))
            it = to.weapons.erase(it);
        else
            ++it;
    }
    for (const auto& entry : from.weapons)
    {
        if (sharedGun(entry.first))
            to.weapons[entry.first] = entry.second;
    }

    to.knifeDefinition = from.knifeDefinition;
    to.knives = from.knives;
    to.gloveDefinition = from.gloveDefinition;
    to.gloves = from.gloves;
    to.musicKitId = from.musicKitId;
    to.enabled = from.enabled;

    SkinChanger::ForceUpdate();
    GloveChanger::ForceUpdate();
}

void RenderSkinChangerMenu()
{
    static int selectedTab = 0;

    g_cfg = &Config::loadouts[g_editTeam & 1];

    if (g_skinChangerTab == SKIN_TAB_ALL)
    {
        const char* tabs[] =
        {
            Tr("Оружие", "Guns"),
            Tr("Ножи", "Knives"),
            Tr("Перчатки", "Gloves"),
            Tr("Агенты", "Agents"),
            Tr("Музыка", "Music Kits")
        };

        RenderSubTabSelector("##SkinChangerModeSelector", tabs, selectedTab);
    }
    else
    {
        switch (g_skinChangerTab)
        {
        case SKIN_TAB_KNIVES:  selectedTab = 1; break;
        case SKIN_TAB_WEAPONS: selectedTab = 0; break;
        case SKIN_TAB_GLOVES:  selectedTab = 2; break;
        case SKIN_TAB_AGENTS:  selectedTab = 3; break;
        case SKIN_TAB_MUSIC:   selectedTab = 4; break;
        default:               selectedTab = 0; break;
        }
    }

    if (selectedTab != 0 && g_stickerBrowser.open)
        CloseStickerBrowser();

    MenuUI::BeginCompactContent();

    if (MenuUI::BeginCard("##SkinChangerGeneral", Tr("Скинченджер", "Skin Changer")))
    {
        ImGui::TextUnformatted(Tr("Лоадаут для:", "Edit loadout for:"));
        ImGui::SameLine();
        ImGui::RadioButton("CT", &g_editTeam, Config::TEAM_CT);
        ImGui::SameLine();
        ImGui::RadioButton("T", &g_editTeam, Config::TEAM_T);

        g_cfg = &Config::loadouts[g_editTeam & 1];

        bool enabled = cfg.enabled;
        if (MenuUI::Switch(Tr("Включить скинченджер", "Enable Skin Changer"), &enabled))
            cfg.enabled = enabled;

        if (ImGui::Button(Tr("На обе команды", "Both teams"), ImVec2(ImGui::GetContentRegionAvail().x, 0.0f)))
            ApplySharedLookToOtherTeam();
        ImGui::TextDisabled("%s", Tr(
            "Общие оружия, нож, перчатки и музыка копируются на вторую сторону. То, что есть только у КТ или только у Т, остаётся на своей.",
            "Shared guns, the knife, gloves and music copy to the other side. Guns that exist only for CT or only for T stay put."));
    }
    MenuUI::EndCard();

    ImGui::BeginDisabled(!cfg.enabled);

    switch (selectedTab)
    {
    case 0:
        RenderGuns();
        break;
    case 1:
        RenderKnives();
        break;
    case 2:
        RenderGloves();
        break;
    case 3:
        RenderAgents();
        break;
    case 4:
        RenderMusicKits();
        break;
    default:
        selectedTab = 0;
        break;
    }

    ImGui::EndDisabled();

    SkinChanger::SetInteractiveEditActive(ImGui::IsAnyItemActive());

    MenuUI::EndCompactContent();
}

void RenderKnivesTab()
{
    g_skinChangerTab = SKIN_TAB_KNIVES;
    RenderSkinChangerMenu();
}

void RenderWeaponsTab()
{
    g_skinChangerTab = SKIN_TAB_WEAPONS;
    RenderSkinChangerMenu();
}

void RenderGlovesTab()
{
    g_skinChangerTab = SKIN_TAB_GLOVES;
    RenderSkinChangerMenu();
}

void RenderAgentsTab()
{
    g_skinChangerTab = SKIN_TAB_AGENTS;
    RenderSkinChangerMenu();
}

void RenderMusicTab()
{
    g_skinChangerTab = SKIN_TAB_MUSIC;
    RenderSkinChangerMenu();
}