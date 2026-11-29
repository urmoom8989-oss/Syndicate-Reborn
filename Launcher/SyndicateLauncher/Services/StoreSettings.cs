using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;
using SyndicateLauncher.Models;

namespace SyndicateLauncher.Services;

/// <summary>
/// Settings &gt; Item shop &gt; STORE tab: writes Runtime\Server\store-settings.json, which the backend reads
/// (Utils/syndicateStoreBundles.js): the V-Bucks packs taken out of the game's STORE tab and the bundles it sells.
/// Both are paid with Syndicate Rewards on Syndicate's checkout page.
/// </summary>
public static class StoreSettings
{
    private static readonly object Gate = new();
    private static List<string> _hiddenPacks = new();
    private static List<string> _bundles = new();
    private static readonly JsonSerializerOptions Json = new() { WriteIndented = true };

    public static void Load(StoreChoice? choice)
    {
        lock (Gate)
        {
            _hiddenPacks = (choice?.HiddenPacks ?? new()).Where(id => !string.IsNullOrWhiteSpace(id)).Distinct().ToList();
            _bundles = (choice?.Bundles ?? new()).Where(id => !string.IsNullOrWhiteSpace(id)).Distinct().ToList();
        }
    }

    public static void WriteForBackend()
    {
        try
        {
            string? runtime = SyndicateBackend.RuntimeDirectory;
            if (string.IsNullOrEmpty(runtime)) return;
            Directory.CreateDirectory(runtime);
            string json;
            lock (Gate) json = JsonSerializer.Serialize(new { version = 1, hiddenPacks = _hiddenPacks, bundles = _bundles }, Json);
            string file = Path.Combine(runtime, "store-settings.json");
            string temp = file + ".tmp";
            File.WriteAllText(temp, json);
            File.Move(temp, file, true);
        }
        catch
        {
            // The backend keeps every V-Bucks pack and no bundles when the file cannot be written.
        }
    }
}
