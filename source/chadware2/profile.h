#pragma once

#include <Windows.h>

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <string>
#include <vector>

// Local subscription card. The loader writes %USERPROFILE%\.larphop\profile.txt
// after sign-in. An optional license.txt in the same folder sets the term:
//   until=<unix seconds>
//   days=<n>     (kept from the first sign-in, so a relaunch does not extend it)
// There is no server behind this file. It is the issuance record the two windows share.

namespace LarphopProfile
{
    inline std::string Home()
    {
        char* user = nullptr;
        std::size_t len = 0;
        std::string home;
        if (_dupenv_s(&user, &len, "USERPROFILE") == 0 && user)
        {
            home = user;
            free(user);
        }
        return home;
    }

    inline std::string Dir()
    {
        const std::string home = Home();
        return home.empty() ? std::string(".larphop") : home + "\\.larphop";
    }

    struct Session
    {
        std::string name;
        long long until = 0;
        bool loaded = false;
    };

    inline Session Read()
    {
        Session session;
        std::ifstream in(Dir() + "\\profile.txt");
        if (!in)
            return session;

        std::string line;
        while (std::getline(in, line))
        {
            if (line.rfind("name=", 0) == 0)
                session.name = line.substr(5);
            else if (line.rfind("until=", 0) == 0)
                session.until = std::atoll(line.c_str() + 6);
        }

        session.loaded = !session.name.empty() || session.until != 0;
        return session;
    }

    inline bool Write(const std::string& name, long long until)
    {
        CreateDirectoryA(Dir().c_str(), nullptr);
        std::ofstream out(Dir() + "\\profile.txt", std::ios::trunc);
        if (!out)
            return false;
        out << "name=" << name << "\n";
        out << "until=" << until << "\n";
        return static_cast<bool>(out);
    }

    inline long long LicenseUntil(long long existingUntil)
    {
        std::ifstream in(Dir() + "\\license.txt");
        if (!in)
            return existingUntil;

        long long until = 0;
        int days = 0;
        std::string line;
        while (std::getline(in, line))
        {
            if (line.rfind("until=", 0) == 0)
                until = std::atoll(line.c_str() + 6);
            else if (line.rfind("days=", 0) == 0)
                days = std::atoi(line.c_str() + 5);
        }

        if (until > 0)
            return until;
        if (days > 0)
        {
            if (existingUntil > 0)
                return existingUntil;
            return static_cast<long long>(std::time(nullptr)) + static_cast<long long>(days) * 86400LL;
        }
        return existingUntil;
    }

    inline long long Now()
    {
        return static_cast<long long>(std::time(nullptr));
    }

    inline bool Expired(const Session& session, long long now)
    {
        return session.until > 0 && now >= session.until;
    }

    inline int DaysLeft(const Session& session, long long now)
    {
        if (session.until <= 0)
            return -1;
        if (now >= session.until)
            return 0;
        const long long left = session.until - now;
        return static_cast<int>((left + 86399LL) / 86400LL);
    }

    inline std::string Date(long long until)
    {
        if (until <= 0)
            return {};
        const std::time_t stamp = static_cast<std::time_t>(until);
        std::tm local{};
        localtime_s(&local, &stamp);
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%02d.%02d.%04d", local.tm_mday, local.tm_mon + 1, local.tm_year + 1900);
        return buf;
    }

    struct HallLine
    {
        std::string stamp;
        std::string name;
        std::string text;
    };

    inline std::string HallPath()
    {
        return Dir() + "\\hall.txt";
    }

    inline std::string OnlinePath()
    {
        return Dir() + "\\online.txt";
    }

    inline void ScrubLine(std::string& text)
    {
        for (char& ch : text)
        {
            if (ch == '\t' || ch == '\n' || ch == '\r')
                ch = ' ';
        }
    }

    inline std::vector<HallLine> LoadHall()
    {
        std::vector<std::string> rows;
        std::ifstream in(HallPath());
        std::string line;
        while (std::getline(in, line))
        {
            if (!line.empty())
                rows.push_back(line);
        }
        if (rows.size() > 200)
            rows.erase(rows.begin(), rows.end() - 200);

        std::vector<HallLine> hall;
        hall.reserve(rows.size());
        for (const std::string& row : rows)
        {
            const std::size_t first = row.find('\t');
            const std::size_t second = first == std::string::npos ? std::string::npos : row.find('\t', first + 1);
            if (first == std::string::npos || second == std::string::npos)
                continue;
            HallLine message;
            message.stamp = row.substr(0, first);
            message.name = row.substr(first + 1, second - first - 1);
            message.text = row.substr(second + 1);
            hall.push_back(std::move(message));
        }
        return hall;
    }

    inline bool AppendHall(const std::string& name, const std::string& text)
    {
        std::string cleanName = name;
        std::string cleanText = text;
        ScrubLine(cleanName);
        ScrubLine(cleanText);
        if (cleanText.empty())
            return false;
        if (cleanName.empty())
            cleanName = "larphop";

        CreateDirectoryA(Dir().c_str(), nullptr);
        const std::time_t now = std::time(nullptr);
        std::tm local{};
        localtime_s(&local, &now);
        char stamp[8];
        std::snprintf(stamp, sizeof(stamp), "%02d:%02d", local.tm_hour, local.tm_min);

        std::ofstream out(HallPath(), std::ios::app);
        if (!out)
            return false;
        out << stamp << '\t' << cleanName << '\t' << cleanText << '\n';
        return static_cast<bool>(out);
    }

    struct Presence
    {
        int here = 0;
        int share = 0;
        int code = 0;
        long long when = 0;
        bool live = false;
    };

    inline void WritePresence(int code, int here, int share)
    {
        CreateDirectoryA(Dir().c_str(), nullptr);
        std::ofstream out(OnlinePath(), std::ios::trunc);
        if (!out)
            return;
        out << "code=" << code << "\n";
        out << "here=" << here << "\n";
        out << "share=" << share << "\n";
        out << "when=" << Now() << "\n";
    }

    inline Presence ReadPresence()
    {
        Presence presence;
        std::ifstream in(OnlinePath());
        std::string line;
        while (std::getline(in, line))
        {
            if (line.rfind("code=", 0) == 0)
                presence.code = std::atoi(line.c_str() + 5);
            else if (line.rfind("here=", 0) == 0)
                presence.here = std::atoi(line.c_str() + 5);
            else if (line.rfind("share=", 0) == 0)
                presence.share = std::atoi(line.c_str() + 6);
            else if (line.rfind("when=", 0) == 0)
                presence.when = std::atoll(line.c_str() + 5);
        }
        presence.live = presence.when > 0 && Now() - presence.when <= 8;
        return presence;
    }
}
