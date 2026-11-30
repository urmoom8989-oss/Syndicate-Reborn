using System;
using System.Diagnostics;
using System.Globalization;

namespace SyndicateLauncher.Services;

/// <summary>
/// Settings &gt; Match &amp; bots &gt; Chapter 2 Season 3 water. The match server (Erbium SyndicateWaterLevelTick) sets
/// the flood's water level on 13.40 from TILTED_WATER_LEVEL: the stage from the flood's start, 0 (the water at its
/// highest, as on 13.00) to 7 (the lowest, the 13.40 files' own). The game's own water levels count the other way,
/// WL7 (highest) to WL0 (the last drop), so stage s is the game's water level 7 - s. -1 leaves the game's own level.
/// </summary>
public static class FloodLevel
{
    public const int Highest = 0, Lowest = 7;
    public static readonly string[] StageNames =
    {
        "Water level 7 - highest, the flood's start (13.00)",
        "Water level 6 - the first drop",
        "Water level 5",
        "Water level 4 (13.20)",
        "Water level 3 (13.30)",
        "Water level 2",
        "Water level 1",
        "Water level 0 - lowest, the last drop (13.40)",
    };

    private static int _stage = -1;

    public static void Load(int stage) => _stage = stage >= Highest && stage <= Lowest ? stage : -1;

    public static void Apply(ProcessStartInfo hostInfo, string build)
    {
        if (_stage >= 0 && build.StartsWith("13.", StringComparison.Ordinal))
            hostInfo.Environment["TILTED_WATER_LEVEL"] = _stage.ToString(CultureInfo.InvariantCulture);
        else
            hostInfo.Environment.Remove("TILTED_WATER_LEVEL");
    }
}
