#pragma once
// Live event mode (launcher Settings > Match & bots > Live event, Services/LiveEvent.cs). The launcher passes
// TILTED_LIVE_EVENT_AT, the event's start in Unix seconds. A match that starts from 30 minutes before that time to
// an hour after it is a live event match (FortGameMode.cpp): the season's event level is loaded, there is no storm,
// no player and no bot takes damage, and at the set time the season's live event starts (Events::StartEvent). The
// backend offers only the launcher's one event mode in the lobby during that time (Utils/syndicateLiveEvent.js).
#include <ctime>
#include <cstdlib>

namespace SyndicateLiveEvent
{
    inline long long At()
    {
        static const long long Value = []
        {
            char Buffer[32]{};
            size_t Length = 0;
            if (getenv_s(&Length, Buffer, sizeof(Buffer), "TILTED_LIVE_EVENT_AT") != 0 || Length <= 1)
                return 0LL;
            return _atoi64(Buffer);
        }();
        return Value;
    }

    inline long long Now() { return (long long)std::time(nullptr); }

    // From 30 minutes before the event to an hour after it.
    inline bool InWindow()
    {
        const long long Start = At();
        if (Start <= 0)
            return false;
        const long long Time = Now();
        return Time >= Start - 30 * 60 && Time <= Start + 60 * 60;
    }

    inline bool Active = false;   // this match is a live event match
    inline bool Started = false;  // the event has been started
    inline ULONGLONG StartedMs = 0; // GetTickCount64 when it was started
    inline unsigned long long ReadyMs = 0;
}
