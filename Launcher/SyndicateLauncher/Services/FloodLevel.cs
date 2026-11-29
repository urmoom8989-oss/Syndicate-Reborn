using System;
using System.Diagnostics;
using System.Globalization;

namespace SyndicateLauncher.Services;

/// <summary>
/// Settings &gt; Match &amp; bots &gt; Chapter 2 Season 3 water. The match server (Erbium SyndicateWaterLevelTick) sets
/// the flood's water level on 13.40 from TILTED_WATER_LEVEL: the stage from the flood's start, 0 (the water at its
/// highest, as on 13.00) to 4 (the lowest, the 13.40 files' own). -1 leaves the game's own level.
/// </summary>
public static class FloodLevel
{
    public const int Highest = 0, Lowest = 4;
    public static readonly string[] StageNames =
    {
        "Highest - the flood's start (13.00)",
        "Lower - the first drop (13.10)",
        "Lower - the second drop (13.20)",
        "Lower - the third drop (13.30)",
        "Lowest - the last drop (13.40)",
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
