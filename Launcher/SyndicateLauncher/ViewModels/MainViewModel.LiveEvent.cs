using System;
using System.Collections.ObjectModel;
using System.Globalization;
using System.Linq;
using System.IO;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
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
    private ImageSource? _liveEventPicture;
    private ICommand? _chooseLiveEventImage, _clearLiveEventImage, _liveEventSoon;
    /// <summary>
    /// Sets the event to start 15 minutes from now, so its lobby (and its mode card) opens at once: the card only shows
    /// from 30 minutes before the set time to an hour after it, and a time already past shows nothing.
    /// </summary>
    public ICommand LiveEventSoonCommand => _liveEventSoon ??= new RelayCommand(() =>
    {
        var at = DateTime.Now.AddMinutes(15);
        _liveEventDate = at.ToString("yyyy-MM-dd", CultureInfo.InvariantCulture);
        _liveEventTime = at.ToString("HH:mm", CultureInfo.InvariantCulture);
        OnPropertyChanged(nameof(LiveEventDate));
        OnPropertyChanged(nameof(LiveEventTime));
        _settings.LiveEvent.At = at.ToString("yyyy-MM-dd HH:mm", CultureInfo.InvariantCulture);
        if (!_settings.LiveEvent.Enabled)
        {
            _settings.LiveEvent.Enabled = true;
            OnPropertyChanged(nameof(LiveEventEnabled));
        }
        SaveLiveEvent();
    });

    public ICommand ChooseLiveEventImageCommand => _chooseLiveEventImage ??= new RelayCommand(ChooseLiveEventImage);
    public ICommand ClearLiveEventImageCommand => _clearLiveEventImage ??= new RelayCommand(() =>
    {
        _settings.LiveEvent.Image = "";
        LiveEventPicture = null;
        SaveLiveEvent();
    });

    /// <summary>The name on the event's mode tile (empty: the event's own name).</summary>
    public string LiveEventName
    {
        get => _settings.LiveEvent.Name;
        set
        {
            value = (value ?? "").Replace("|", " ").Replace("=", " ");
            if (_settings.LiveEvent.Name == value) return;
            _settings.LiveEvent.Name = value;
            SaveLiveEvent();
            OnPropertyChanged();
        }
    }
    public string LiveEventNameHint => "Empty: \"" + LiveEvent.TileName(new LiveEventSettings { Build = _settings.LiveEvent.Build }) + "\"";

    public ImageSource? LiveEventPicture
    {
        get => _liveEventPicture;
        private set { if (Set(ref _liveEventPicture, value)) OnPropertyChanged(nameof(HasLiveEventPicture)); }
    }
    public bool HasLiveEventPicture => _liveEventPicture is not null;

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
            OnPropertyChanged(nameof(LiveEventNameHint));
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
            string mode = "\"" + LiveEvent.TileName(_settings.LiveEvent) + "\" (" + (_liveEventMode?.Name ?? "Solo") + ")";
            if (left.TotalMinutes > LiveEvent.MinutesBefore)
            {
                string countdown = !LiveEvent.HasCountdown(_settings.LiveEvent.Build) ? ""
                    : " The countdown where the event happens is not working yet: matches of this season write event-countdown-scan-" + _settings.LiveEvent.Build + ".txt (ProjectTilted folder) to find it.";
                return "The event starts in " + Span(left) + ". From " + LiveEvent.MinutesBefore + " minutes before, " + (choice?.Season ?? "the season") +
                       " offers only " + mode + ": bots are still there, but no one takes damage and there is no storm." + countdown + note;
            }
            if (left.TotalSeconds > 0)
                return "Event lobby open: only " + mode + ", no damage, no storm. " + (choice?.Event ?? "The event") + " starts in " + Span(left) + "." + note;
            if (-left.TotalMinutes <= LiveEvent.MinutesAfter)
                return (choice?.Event ?? "The event") + " has started. The event lobby stays open until " + at.Value.AddMinutes(LiveEvent.MinutesAfter).ToString("h:mm tt", CultureInfo.CurrentCulture) + "." + note;
            return "This event's time has passed, so its mode card does not show. Set a new time, or press Start in 15 min to hold it again now." + note;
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
        _liveEventPicture = LoadLiveEventPicture(_settings.LiveEvent.Image);

        FloodChoices.Add(new FloodChoice(-1, "The game's own level (13.40: the lowest)"));
        for (int stage = FloodLevel.Highest; stage <= FloodLevel.Lowest; stage++) FloodChoices.Add(new FloodChoice(stage, FloodLevel.StageNames[stage]));
        _floodChoice = FloodChoices.FirstOrDefault(c => c.Stage == _settings.FloodLevel) ?? FloodChoices[0];
        FloodLevel.Load(_settings.FloodLevel);

        // The countdown text follows the clock.
        _liveEventTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
        _liveEventTimer.Tick += (_, _) => { if (_settings.LiveEvent.Enabled) OnPropertyChanged(nameof(LiveEventStatus)); };
        _liveEventTimer.Start();
    }

    private static ImageSource? LoadLiveEventPicture(string file)
    {
        if (string.IsNullOrEmpty(file) || !File.Exists(file)) return null;
        try
        {
            var image = new BitmapImage();
            image.BeginInit();
            image.CacheOption = BitmapCacheOption.OnLoad;
            image.DecodePixelWidth = 480;
            image.UriSource = new Uri(file);
            image.EndInit();
            image.Freeze();
            return image;
        }
        catch { return null; }
    }

    private void ChooseLiveEventImage()
    {
        var dialog = new Microsoft.Win32.OpenFileDialog
        {
            Title = "Picture for the live event's mode card",
            Filter = "Pictures|*.png;*.jpg;*.jpeg;*.bmp;*.gif",
        };
        if (dialog.ShowDialog() != true) return;
        try
        {
            Directory.CreateDirectory(LiveEvent.ImageFolder);
            string target = Path.Combine(LiveEvent.ImageFolder, "liveevent_" + DateTime.Now.Ticks + Path.GetExtension(dialog.FileName).ToLowerInvariant());
            File.Copy(dialog.FileName, target, true);
            var picture = LoadLiveEventPicture(target);
            if (picture is null)
            {
                File.Delete(target);
                return;
            }
            _settings.LiveEvent.Image = target;
            LiveEventPicture = picture;
            SaveLiveEvent();
        }
        catch
        {
            // The old picture stays.
        }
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
