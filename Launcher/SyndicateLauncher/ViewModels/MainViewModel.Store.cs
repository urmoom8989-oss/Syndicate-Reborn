using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.Globalization;
using System.Linq;
using System.Text.Json;
using System.Threading.Tasks;
using System.Windows.Input;
using SyndicateLauncher.Models;
using SyndicateLauncher.Services;

namespace SyndicateLauncher.ViewModels;

/// <summary>A V-Bucks pack the game's STORE tab can sell.</summary>
public sealed class StorePackChoice : ViewModelBase
{
    private readonly Action _changed;
    private bool _shown;

    public StorePackChoice(string id, string title, string detail, bool shown, Action changed)
    {
        Id = id;
        Title = title;
        Detail = detail;
        _shown = shown;
        _changed = changed;
    }

    public string Id { get; }
    public string Title { get; }
    public string Detail { get; }

    public bool IsShown
    {
        get => _shown;
        set { if (Set(ref _shown, value)) _changed(); }
    }
}

/// <summary>A bundle the game's STORE tab can sell (backend /launcher/store/bundles).</summary>
public sealed class StoreBundleChoice : ViewModelBase
{
    private readonly Action _changed;
    private bool _picked;

    public StoreBundleChoice(string id, string title, int cents, IReadOnlyList<string> items, bool owned, bool exclusive, bool picked, Action changed)
    {
        Id = id;
        Title = title;
        Cents = cents;
        Items = items;
        Owned = owned;
        Exclusive = exclusive;
        _picked = picked;
        _changed = changed;
    }

    public string Id { get; }
    public string Title { get; }
    public int Cents { get; }
    public IReadOnlyList<string> Items { get; }
    public bool Owned { get; }
    public bool Exclusive { get; }
    public string Details =>
        "$" + (Cents / 100.0).ToString("0.00", CultureInfo.InvariantCulture) + "  ·  " + Items.Count + (Items.Count == 1 ? " item" : " items")
        + (Exclusive ? "  ·  exclusive" : "") + (Owned ? "  ·  you own it" : "");
    public string ItemList => string.Join(", ", Items);

    public bool IsPicked
    {
        get => _picked;
        set { if (Set(ref _picked, value)) _changed(); }
    }

    internal void Reset(bool picked)
    {
        _picked = picked;
        OnPropertyChanged(nameof(IsPicked));
    }
}

/// <summary>
/// Settings &gt; Item shop &gt; STORE tab: which V-Bucks packs and which bundles the game's STORE tab sells. Saved to
/// settings.json and to the backend's store-settings.json (Services/StoreSettings.cs, backend Utils/syndicateStoreBundles.js).
/// </summary>
public sealed partial class MainViewModel
{
    // Every V-Bucks pack the backend has (Utils/syndicateVbucksStore.js): Seasons 1 to 6 sell the 7,500 pack where
    // later seasons sell the 5,000 one.
    private static readonly (string Id, string Title, string Detail)[] VbucksPacks =
    {
        ("1000", "1,000 V-Bucks", "$9.99  ·  every season"),
        ("2800", "2,800 V-Bucks", "$24.99  ·  every season"),
        ("5000", "5,000 V-Bucks", "$39.99  ·  Season 7 and later"),
        ("7500", "7,500 V-Bucks", "$59.99  ·  Seasons 1 to 6"),
        ("13500", "13,500 V-Bucks", "$99.99  ·  every season"),
    };

    private bool _storeBusy, _loadingStore;
    private string _storeNote = "";
    private ICommand? _loadStoreBundlesCommand;

    public ObservableCollection<StorePackChoice> StorePacks { get; } = new();
    public ObservableCollection<StoreBundleChoice> StoreBundles { get; } = new();
    public ICommand LoadStoreBundlesCommand => _loadStoreBundlesCommand ??= new RelayCommand(() => _ = LoadStoreBundlesAsync(), () => !StoreBusy);
    public ICommand PickAllStoreBundlesCommand => new RelayCommand(() => SetAllStoreBundles(true));
    public ICommand ClearStoreBundlesCommand => new RelayCommand(() => SetAllStoreBundles(false));

    public bool StoreBusy
    {
        get => _storeBusy;
        private set => Set(ref _storeBusy, value);
    }

    public bool HasStoreBundles => StoreBundles.Count > 0;

    public string StoreNote
    {
        get => _storeNote;
        private set => Set(ref _storeNote, value);
    }

    public string StoreSummary
    {
        get
        {
            int packs = StorePacks.Count(p => p.IsShown), bundles = _settings.Store.Bundles.Count;
            return packs + (packs == 1 ? " V-Bucks pack" : " V-Bucks packs") + " and " + (bundles == 0 ? "no bundles" : bundles + (bundles == 1 ? " bundle" : " bundles"))
                   + " in the STORE tab. Both are paid with Syndicate Rewards.";
        }
    }

    /// <summary>Called once from the constructor, after the settings are loaded.</summary>
    private void InitializeStore()
    {
        _settings.Store ??= new();
        _settings.Store.HiddenPacks ??= new();
        _settings.Store.Bundles ??= new();
        StoreSettings.Load(_settings.Store);
        foreach (var (id, title, detail) in VbucksPacks)
            StorePacks.Add(new StorePackChoice(id, title, detail, !_settings.Store.HiddenPacks.Contains(id), OnStoreChanged));
        StoreNote = _settings.Store.Bundles.Count == 0
            ? "No bundles in the STORE tab yet. Press Load bundles to choose some."
            : "Press Load bundles to see or change the " + _settings.Store.Bundles.Count + " bundles you picked.";
    }

    private async Task LoadStoreBundlesAsync()
    {
        var profile = SelectedProfile;
        if (StoreBusy) return;
        if (profile is null)
        {
            StoreNote = "Choose a player first.";
            return;
        }
        StoreBusy = true;
        StoreNote = "Loading bundles...";
        try
        {
            await EnsureBackendForPlayersAsync();
            string json = await SyndicateBackend.PostAsPlayerAsync(profile.Name, "launcher/store/bundles", new { });
            using var doc = JsonDocument.Parse(json);
            var picked = _settings.Store.Bundles.ToHashSet(StringComparer.OrdinalIgnoreCase);
            var list = new List<StoreBundleChoice>();
            foreach (var b in doc.RootElement.GetProperty("bundles").EnumerateArray())
            {
                string id = b.GetProperty("id").GetString() ?? "";
                if (id.Length == 0) continue;
                var items = b.TryGetProperty("items", out var i) && i.ValueKind == JsonValueKind.Array
                    ? i.EnumerateArray().Select(x => x.GetString() ?? "").Where(x => x.Length > 0).ToList() : new List<string>();
                list.Add(new StoreBundleChoice(id, b.GetProperty("title").GetString() ?? id,
                    b.TryGetProperty("cents", out var c) && c.ValueKind == JsonValueKind.Number ? c.GetInt32() : 0, items,
                    b.TryGetProperty("owned", out var o) && o.ValueKind == JsonValueKind.True,
                    b.TryGetProperty("exclusive", out var e) && e.ValueKind == JsonValueKind.True,
                    picked.Contains(id), OnStoreChanged));
            }
            _loadingStore = true;
            StoreBundles.Clear();
            foreach (var bundle in list.OrderByDescending(b => b.IsPicked).ThenBy(b => b.Exclusive).ThenBy(b => b.Title)) StoreBundles.Add(bundle);
            _loadingStore = false;
            OnPropertyChanged(nameof(HasStoreBundles));
            StoreNote = StoreBundles.Count + " bundles. Tick the ones the STORE tab should sell; Fortnite shows the change the next time it loads the store.";
        }
        catch (Exception error)
        {
            _loadingStore = false;
            StoreNote = "Couldn't load the bundles: " + error.Message;
        }
        finally
        {
            StoreBusy = false;
        }
    }

    private void SetAllStoreBundles(bool picked)
    {
        if (StoreBundles.Count == 0)
        {
            if (!picked)
            {
                _settings.Store.Bundles.Clear();
                SaveStore("No bundles in the STORE tab.");
            }
            else StoreNote = "Press Load bundles first.";
            return;
        }
        _loadingStore = true;
        foreach (var bundle in StoreBundles) bundle.Reset(picked);
        _loadingStore = false;
        OnStoreChanged();
    }

    private void OnStoreChanged()
    {
        if (_loadingStore) return;
        _settings.Store.HiddenPacks = StorePacks.Where(p => !p.IsShown).Select(p => p.Id).ToList();
        if (StoreBundles.Count > 0)
        {
            // Keep the order picks were made in: bundles already picked first, then new ones.
            var now = StoreBundles.Where(b => b.IsPicked).Select(b => b.Id).ToList();
            _settings.Store.Bundles = _settings.Store.Bundles.Where(now.Contains).Concat(now.Where(id => !_settings.Store.Bundles.Contains(id))).ToList();
        }
        SaveStore(StorePacks.All(p => !p.IsShown) && _settings.Store.Bundles.Count == 0
            ? "The STORE tab has nothing to sell now: tick a V-Bucks pack or a bundle."
            : "Saved. Fortnite shows the change the next time it loads the store.");
    }

    private void SaveStore(string note)
    {
        Save();
        StoreSettings.Load(_settings.Store);
        StoreSettings.WriteForBackend();
        StoreNote = note;
        OnPropertyChanged(nameof(StoreSummary));
    }
}
