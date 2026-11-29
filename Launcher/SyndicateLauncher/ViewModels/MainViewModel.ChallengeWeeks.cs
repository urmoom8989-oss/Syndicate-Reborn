using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.Linq;
using System.Windows.Input;
using SyndicateLauncher.Models;
using SyndicateLauncher.Services;

namespace SyndicateLauncher.ViewModels;

/// <summary>One week of weekly challenges in Settings &gt; Match &amp; bots &gt; Challenge weeks.</summary>
public sealed class ChallengeWeekToggle : ViewModelBase
{
    private readonly Action _changed;
    private bool _unlocked;

    public ChallengeWeekToggle(int week, bool unlocked, Action changed)
    {
        Week = week;
        _unlocked = unlocked;
        _changed = changed;
    }

    public int Week { get; }
    public string Label => "Week " + Week;

    public bool IsUnlocked
    {
        get => _unlocked;
        set { if (Set(ref _unlocked, value)) _changed(); }
    }

    internal void Reset(bool unlocked)
    {
        _unlocked = unlocked;
        OnPropertyChanged(nameof(IsUnlocked));
    }
}

public sealed partial class MainViewModel
{
    private GameModeSeasonChoice? _challengeWeekSeason;
    private bool _loadingChallengeWeeks;

    /// <summary>Seasons with weekly challenges (Season 2 to Chapter 2 Season 3).</summary>
    public ObservableCollection<GameModeSeasonChoice> ChallengeWeekSeasons { get; } = new();
    public ObservableCollection<ChallengeWeekToggle> ChallengeWeekToggles { get; } = new();
    public ICommand UnlockAllChallengeWeeksCommand => new RelayCommand(() => SetAllChallengeWeeks(true));
    public ICommand LockAllChallengeWeeksCommand => new RelayCommand(() => SetAllChallengeWeeks(false));

    public GameModeSeasonChoice? SelectedChallengeWeekSeason
    {
        get => _challengeWeekSeason;
        set
        {
            if (!Set(ref _challengeWeekSeason, value)) return;
            LoadChallengeWeekToggles();
        }
    }

    public string ChallengeWeeksNote
    {
        get
        {
            var season = _challengeWeekSeason?.Season;
            if (season is null) return "";
            int locked = ChallengeWeekToggles.Count(t => !t.IsUnlocked);
            return locked == 0
                ? "Every week is unlocked: " + season.Name + " shows all its weekly challenges."
                : locked + (locked == 1 ? " week is" : " weeks are") + " locked: their challenges are not in the game and do not progress until you unlock them. Progress already made is kept.";
        }
    }

    /// <summary>Called once from the constructor, after the settings are loaded.</summary>
    private void InitializeChallengeWeeks()
    {
        _settings.LockedChallengeWeeks ??= new();
        ChallengeWeeks.Load(_settings.LockedChallengeWeeks);
        foreach (var season in SeasonCatalog.GetSeasons(1).Concat(SeasonCatalog.GetSeasons(2)))
            if (season.IsReleased && ChallengeWeeks.HasWeeks(season.BackendSeason))
                ChallengeWeekSeasons.Add(new GameModeSeasonChoice(season));
        _challengeWeekSeason = ChallengeWeekSeasons.FirstOrDefault(c => c.Season.Key == _settings.LastBuildSeasonKey)
                               ?? ChallengeWeekSeasons.LastOrDefault(c => c.Season.ChapterNumber == 1);
        LoadChallengeWeekToggles();
    }

    private void LoadChallengeWeekToggles()
    {
        _loadingChallengeWeeks = true;
        ChallengeWeekToggles.Clear();
        var season = _challengeWeekSeason?.Season;
        if (season is not null)
        {
            _settings.LockedChallengeWeeks.TryGetValue(season.BackendSeason.ToString(), out var locked);
            for (int week = 1; week <= ChallengeWeeks.Weeks; week++)
                ChallengeWeekToggles.Add(new ChallengeWeekToggle(week, locked?.Contains(week) != true, OnChallengeWeekChanged));
        }
        _loadingChallengeWeeks = false;
        OnPropertyChanged(nameof(ChallengeWeeksNote));
    }

    private void SetAllChallengeWeeks(bool unlocked)
    {
        _loadingChallengeWeeks = true;
        foreach (var toggle in ChallengeWeekToggles) toggle.Reset(unlocked);
        _loadingChallengeWeeks = false;
        OnChallengeWeekChanged();
    }

    private void OnChallengeWeekChanged()
    {
        if (_loadingChallengeWeeks) return;
        var season = _challengeWeekSeason?.Season;
        if (season is null) return;
        string key = season.BackendSeason.ToString();
        var locked = ChallengeWeekToggles.Where(t => !t.IsUnlocked).Select(t => t.Week).ToList();
        if (locked.Count == 0) _settings.LockedChallengeWeeks.Remove(key);
        else _settings.LockedChallengeWeeks[key] = locked;
        ChallengeWeeks.Load(_settings.LockedChallengeWeeks);
        ChallengeWeeks.WriteForBackend();
        Save();
        OnPropertyChanged(nameof(ChallengeWeeksNote));
    }
}
