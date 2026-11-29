using System;
using System.Collections.ObjectModel;
using System.Globalization;
using System.Linq;
using System.Windows.Threading;
using SyndicateLauncher.Models;
using SyndicateLauncher.Services;

namespace SyndicateLauncher.ViewModels;

/// <summary>A season whose live event the match server can play (Settings &gt; Match &amp; bots &gt; Live event).</summary>
public sealed record LiveEventChoice(string Build, string Season, string Event, string Note)
{
    public string Label => Season + " - " + Event;
}

/// <summary>A mode the lobby can offer during a live event.</summary>
public sealed record LiveEventModeChoice(string Id, string Name);

/// <summary>A Chapter 2 Season 3 water level (Settings &gt; Match &amp; bots).</summary>
public sealed record FloodChoice(int Stage, string Name);

/// <summary>
/// Settings &gt; Match &amp; bots &gt; Live event (Services/LiveEvent.cs) and Chapter 2 Season 3 water (Services/FloodLevel.cs).
/// </summary>
public sealed partial class MainViewModel
{
    private DispatcherTimer? _liveEventTimer;
    private LiveEventChoice? _liveEventChoice;
    private LiveEventModeChoice? _liveEventMode;
    private string _liveEventDate = "";
    private string _liveEventTime = "";
    private FloodChoice? _floodChoice;

    public ObservableCollection<LiveEventChoice> LiveEventChoices { get; } = new();
    public ObservableCollection<LiveEventModeChoice> LiveEventModes { get; } = new()
    {
        new("solo", "Solo"), new("duo", "Duos"), new("squad", "Squads"), new("playground", "Playground"),
    };
    public ObservableCollection<FloodChoice> FloodChoices { get; } = new();

    public bool LiveEventEnabled
    {
        get => _settings.LiveEvent.Enabled;
        set
        {
            if (_settings.LiveEvent.Enabled == value) return;
            if (value && LiveEvent.ParseAt(_settings.LiveEvent.At) is null)
            {
                // Without a time there is nothing to count down to: start with an hour from now.
                var at = DateTime.Now.AddHours(1);
                _settings.LiveEvent.At = at.ToString("yyyy-MM-dd HH:mm", CultureInfo.InvariantCulture);
                _liveEventDate = at.ToString("yyyy-MM-dd", CultureInfo.InvariantCulture);
                _liveEventTime = at.ToString("HH:mm", CultureInfo.InvariantCulture);
                OnPropertyChanged(nameof(LiveEventDate));
                OnPropertyChanged(nameof(LiveEventTime));
            }
            _settings.LiveEvent.Enabled = value;
            SaveLiveEvent();
            OnPropertyChanged();
        }
    }

    public LiveEventChoice? SelectedLiveEvent
    {
        get => _liveEventChoice;
        set
        {
            if (value is null || !Set(ref _liveEventChoice, value)) return;
            _settings.LiveEvent.Build = value.Build;
            SaveLiveEvent();
        }
    }

    public LiveEventModeChoice? SelectedLiveEventMode
    {
        get => _liveEventMode;
        set
        {
            if (value is null || !Set(ref _liveEventMode, value)) return;
            _settings.LiveEvent.Mode = value.Id;
            SaveLiveEvent();
        }
    }

    /// <summary>The event's date, "yyyy-MM-dd".</summary>
    public string LiveEventDate
    {
        get => _liveEventDate;
        set
        {
            if (!Set(ref _liveEventDate, value ?? "")) return;
            StoreLiveEventTime();
        }
    }

    /// <summary>The event's local time of day, "HH:mm" (24-hour).</summary>
    public string LiveEventTime
    {
        get => _liveEventTime;
        set
        {
            if (!Set(ref _liveEventTime, value ?? "")) return;
            StoreLiveEventTime();
        }
    }

    public FloodChoice? SelectedFlood
    {
        get => _floodChoice;
        set
        {
            if (value is null || !Set(ref _floodChoice, value)) return;
            _settings.FloodLevel = value.Stage;
            FloodLevel.Load(value.Stage);
            Save();
        }
    }

    public string LiveEventStatus
    {
        get
        {
            var choice = _liveEventChoice;
            var at = LiveEvent.ParseAt(_settings.LiveEvent.At);
            string note = choice is { Note.Length: > 0 } ? " " + choice.Note : "";
            if (at is null) return "Enter the date as 2026-12-31 and the time as 20:00 (24-hour)." + note;
            if (!_settings.LiveEvent.Enabled) return "Off. Turn it on to hold " + (choice?.Event ?? "the event") + " at " + at.Value.ToString("ddd MMM d, h:mm tt", CultureInfo.CurrentCulture) + "." + note;
            var left = at.Value - DateTime.Now;
            string mode = _liveEventMode?.Name ?? "Solo";
            if (left.TotalMinutes > LiveEvent.MinutesBefore)
                return "The event starts in " + Span(left) + ". From " + LiveEvent.MinutesBefore + " minutes before, " + (choice?.Season ?? "the season") +
                       " offers only " + mode + ": bots are still there, but no one takes damage and there is no storm." + note;
            if (left.TotalSeconds > 0)
                return "Event lobby open: only " + mode + ", no damage, no storm. " + (choice?.Event ?? "The event") + " starts in " + Span(left) + "." + note;
            if (-left.TotalMinutes <= LiveEvent.MinutesAfter)
                return (choice?.Event ?? "The event") + " has started. The event lobby stays open until " + at.Value.AddMinutes(LiveEvent.MinutesAfter).ToString("h:mm tt", CultureInfo.CurrentCulture) + "." + note;
            return "This event's time has passed. Set a new time to hold it again." + note;
        }
    }

    private static string Span(TimeSpan span)
    {
        if (span.TotalDays >= 1) return (int)span.TotalDays + " d " + span.Hours + " h";
        if (span.TotalHours >= 1) return (int)span.TotalHours + " h " + span.Minutes + " min";
        if (span.TotalMinutes >= 1) return (int)span.TotalMinutes + " min " + span.Seconds + " s";
        return Math.Max(0, span.Seconds) + " s";
    }

    /// <summary>Called once from the constructor, after the settings are loaded.</summary>
    private void InitializeLiveEvent()
    {
        _settings.LiveEvent ??= new();
        foreach (var e in LiveEvent.Events) LiveEventChoices.Add(new LiveEventChoice(e.Build, e.Season, e.Event, e.Note));
        _liveEventChoice = LiveEventChoices.FirstOrDefault(c => c.Build == _settings.LiveEvent.Build) ?? LiveEventChoices.First(c => c.Build == "10.40");
        _liveEventMode = LiveEventModes.FirstOrDefault(m => m.Id == MatchOptions.NormalizePlaylist(_settings.LiveEvent.Mode)) ?? LiveEventModes[0];
        var at = LiveEvent.ParseAt(_settings.LiveEvent.At);
        _liveEventDate = at?.ToString("yyyy-MM-dd", CultureInfo.InvariantCulture) ?? DateTime.Today.ToString("yyyy-MM-dd", CultureInfo.InvariantCulture);
        _liveEventTime = at?.ToString("HH:mm", CultureInfo.InvariantCulture) ?? "";
        LiveEvent.Load(_settings.LiveEvent);

        FloodChoices.Add(new FloodChoice(-1, "The game's own level (13.40: the lowest)"));
        for (int stage = FloodLevel.Highest; stage <= FloodLevel.Lowest; stage++) FloodChoices.Add(new FloodChoice(stage, FloodLevel.StageNames[stage]));
        _floodChoice = FloodChoices.FirstOrDefault(c => c.Stage == _settings.FloodLevel) ?? FloodChoices[0];
        FloodLevel.Load(_settings.FloodLevel);

        // The countdown text follows the clock.
        _liveEventTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
        _liveEventTimer.Tick += (_, _) => { if (_settings.LiveEvent.Enabled) OnPropertyChanged(nameof(LiveEventStatus)); };
        _liveEventTimer.Start();
    }

    private void StoreLiveEventTime()
    {
        var at = LiveEvent.ParseAt((_liveEventDate ?? "").Trim() + " " + (_liveEventTime ?? "").Trim());
        if (at is null)
        {
            OnPropertyChanged(nameof(LiveEventStatus));
            return;
        }
        _settings.LiveEvent.At = at.Value.ToString("yyyy-MM-dd HH:mm", CultureInfo.InvariantCulture);
        SaveLiveEvent();
    }

    private void SaveLiveEvent()
    {
        LiveEvent.Load(_settings.LiveEvent);
        LiveEvent.WriteForBackend();
        Save();
        OnPropertyChanged(nameof(LiveEventStatus));
    }
}
