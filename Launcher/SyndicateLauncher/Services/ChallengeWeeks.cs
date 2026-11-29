using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;

namespace SyndicateLauncher.Services;

/// <summary>
/// Settings &gt; Match &amp; bots &gt; Challenge weeks: writes Runtime\Server\challenge-weeks.json, which the backend reads
/// (Utils/syndicateChallengeWeeks.js): the weeks of weekly challenges that are locked, keyed by the backend's season
/// number (Chapter 2 Season 1 is 11). A locked week's challenges are not in the game and do not progress.
/// </summary>
public static class ChallengeWeeks
{
    /// <summary>Weeks of weekly challenges each season has (Season 2 to Chapter 2 Season 3 all ran ten).</summary>
    public const int Weeks = 10;
    /// <summary>The first and last backend season with weekly challenges.</summary>
    public const int FirstSeason = 2, LastSeason = 13;

    private static readonly object Gate = new();
    private static Dictionary<string, List<int>> _locked = new();
    private static readonly JsonSerializerOptions Json = new() { WriteIndented = true };

    public static void Load(Dictionary<string, List<int>>? locked)
    {
        lock (Gate)
            _locked = (locked ?? new()).Where(pair => pair.Value is { Count: > 0 })
                .ToDictionary(pair => pair.Key, pair => pair.Value.Where(w => w >= 1 && w <= Weeks).Distinct().OrderBy(w => w).ToList());
    }

    public static bool HasWeeks(int backendSeason) => backendSeason >= FirstSeason && backendSeason <= LastSeason;

    public static void WriteForBackend()
    {
        try
        {
            string? runtime = SyndicateBackend.RuntimeDirectory;
            if (string.IsNullOrEmpty(runtime)) return;
            Directory.CreateDirectory(runtime);
            string json;
            lock (Gate) json = JsonSerializer.Serialize(new { version = 1, locked = _locked }, Json);
            string file = Path.Combine(runtime, "challenge-weeks.json");
            string temp = file + ".tmp";
            File.WriteAllText(temp, json);
            File.Move(temp, file, true);
        }
        catch
        {
            // The backend unlocks every week when the file cannot be written.
        }
    }
}
