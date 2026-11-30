using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text.Json;
using SyndicateLauncher.Models;

namespace SyndicateLauncher.Services;

/// <summary>
/// Settings &gt; Match &amp; bots &gt; Live event. One season's live event at a time the player sets. From 30 minutes
/// before it until an hour after it, that season's lobby offers one mode only (backend Utils/syndicateLiveEvent.js,
/// from Runtime\Server\live-event.json), and the match server (Erbium, TILTED_LIVE_EVENT_AT) loads the event, turns
/// the storm off, keeps every player and bot from taking damage, and starts the event at the set time.
/// </summary>
public static class LiveEvent
{
    public const int MinutesBefore = 30, MinutesAfter = 60;
    /// <summary>Seasons 8 and later count down to the event this many days before (backend liveEventCalendar).</summary>
    public const int CountdownDays = 5;

    /// <summary>Whether the event has a countdown where it happens (Seasons 8 and later, not Season 4 or 6).</summary>
    public static bool HasCountdown(string build) =>
        double.TryParse(build, NumberStyles.Float, CultureInfo.InvariantCulture, out var version) && version >= 8.0;

    /// <summary>The seasons whose live event the match server can play (Erbium Events.h), by build.</summary>
    public static readonly IReadOnlyList<(string Build, string Season, string Event, string Note)> Events = new[]
    {
        ("4.5", "Season 4", "Rocket Launch", ""),
        ("6.20", "Season 6", "The Butterfly", "From the 6.21 patch: it plays only if your 6.20 files have it."),
        ("8.50", "Season 8", "The Unvaulting", "From the 8.51 patch: it plays only if your 8.50 files have it."),
        ("9.40", "Season 9", "The Final Showdown", ""),
        ("10.40", "Season X", "The End", ""),
        ("12.50", "Chapter 2 Season 2", "Astronomical", "From the 12.41 patch: it plays only if your 12.50 files have it."),
    };

    private static readonly object Gate = new();
    private static LiveEventSettings _settings = new();
    private static readonly JsonSerializerOptions Json = new() { WriteIndented = true };

    public static void Load(LiveEventSettings? settings)
    {
        lock (Gate)
            _settings = new LiveEventSettings
            {
                Enabled = settings?.Enabled == true,
                Build = settings?.Build ?? "10.40",
                At = settings?.At ?? "",
                Mode = string.IsNullOrWhiteSpace(settings?.Mode) ? "solo" : settings!.Mode,
                Name = settings?.Name ?? "",
                Image = settings?.Image ?? "",
            };
    }

    /// <summary>The name on the event's mode tile: the player's, or the event's own.</summary>
    public static string TileName(LiveEventSettings settings)
    {
        if (!string.IsNullOrWhiteSpace(settings.Name)) return settings.Name.Trim();
        foreach (var e in Events) if (e.Build == settings.Build) return e.Event;
        return "Live Event";
    }

    /// <summary>The folder the event tile's picture is copied to (the backend serves only pictures from here).</summary>
    public static string ImageFolder =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "SyndicateLauncher", "ModeImages");

    /// <summary>The event's local start time from "yyyy-MM-dd HH:mm", or null.</summary>
    public static DateTime? ParseAt(string? text)
    {
        return DateTime.TryParseExact((text ?? "").Trim(), new[] { "yyyy-MM-dd HH:mm", "yyyy-MM-dd H:mm" }, CultureInfo.InvariantCulture,
            DateTimeStyles.AssumeLocal, out var at) ? at : null;
    }

    /// <summary>The event's start in Unix seconds when live event mode is on, else 0.</summary>
    private static long StartSeconds(LiveEventSettings settings)
    {
        if (!settings.Enabled) return 0;
        var at = ParseAt(settings.At);
        return at is null ? 0 : new DateTimeOffset(at.Value).ToUnixTimeSeconds();
    }

    /// <summary>Whether the event's window (30 minutes before to an hour after) is open for this build now.</summary>
    public static bool WindowOpen(string build)
    {
        LiveEventSettings settings;
        lock (Gate) settings = _settings;
        long start = StartSeconds(settings);
        if (start == 0 || !string.Equals(settings.Build, build, StringComparison.OrdinalIgnoreCase)) return false;
        long now = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
        return now >= start - MinutesBefore * 60 && now <= start + MinutesAfter * 60;
    }

    public static void WriteForBackend()
    {
        try
        {
            string? runtime = SyndicateBackend.RuntimeDirectory;
            if (string.IsNullOrEmpty(runtime)) return;
            Directory.CreateDirectory(runtime);
            string json;
            lock (Gate)
                json = JsonSerializer.Serialize(new
                {
                    version = 1,
                    enabled = StartSeconds(_settings) > 0,
                    build = _settings.Build,
                    at = StartSeconds(_settings),
                    mode = MatchOptions.NormalizePlaylist(_settings.Mode),
                    name = TileName(_settings),
                    image = File.Exists(_settings.Image) ? _settings.Image : "",
                }, Json);
            string file = Path.Combine(runtime, "live-event.json");
            string temp = file + ".tmp";
            File.WriteAllText(temp, json);
            File.Move(temp, file, true);
        }
        catch
        {
            // Without the file the lobby keeps its normal modes.
        }
    }

    /// <summary>
    /// The match server's part: TILTED_LIVE_EVENT_AT for the event's season (Erbium decides from it when a match is
    /// an event match), and while the window is open the event's mode as its playlist.
    /// </summary>
    public static void Apply(ProcessStartInfo hostInfo, string build)
    {
        LiveEventSettings settings;
        lock (Gate) settings = _settings;
        long start = StartSeconds(settings);
        if (start == 0 || !string.Equals(settings.Build, build, StringComparison.OrdinalIgnoreCase))
        {
            hostInfo.Environment.Remove("TILTED_LIVE_EVENT_AT");
            return;
        }
        hostInfo.Environment["TILTED_LIVE_EVENT_AT"] = start.ToString(CultureInfo.InvariantCulture);
        if (WindowOpen(build))
            hostInfo.Environment["TILTED_PLAYLIST"] = MatchOptions.ServerPlaylist(settings.Mode);
    }
}
