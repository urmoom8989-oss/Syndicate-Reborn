// Syndicate's reward pop-ups are gift boxes in common_core ("Item 1 of N / Collect All", syndicatePurchaseGift.js)
// that list the items a purchase gave. They wait in the account until a game shows them. A game that does not have
// one of those items cannot show the gift: its login stopped after "Completing Sign-in" on an empty screen titled
// "Text Block" (Seasons 4 and 5, after the Season 12 Battle Bundle was bought on 12.50 and the game was closed before
// the pop-up was collected). Such a gift is left out of the common_core sent to that game. It stays in the account,
// so the season that has the items still shows it, and the items themselves are already in the locker.
import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {TILTED_SENDER_ID} from './syndicatePurchaseGift.js';

const folder = fileURLToPath(new URL('../../../Runtime/Server/cosmetics/', import.meta.url));
// The item types the cosmetics exports list (syndicateUnlockAll.js); other loot (banners, currency) is not judged.
const listedType = id => /^Athena(Character|Backpack|Pickaxe|Glider|Dance|ItemWrap|SkyDiveContrail|LoadingScreen|MusicPack):/i.test(id);

// Every season's cosmetics export (Runtime/Server/cosmetics/season-N.json, written by that build's match server),
// lower case, re-read when the files change.
let cache = {stamp: null, seasons: new Map()};
function exports(dir = folder) {
  let names = [];
  try { names = fs.readdirSync(dir).filter(n => /^season-\d+\.json$/.test(n)); } catch { names = []; }
  const stamp = dir + '|' + names.map(n => { try { return n + fs.statSync(path.join(dir, n)).mtimeMs; } catch { return n; } }).sort().join('|');
  if (stamp === cache.stamp) return cache.seasons;
  const seasons = new Map();
  for (const name of names) {
    try {
      const data = JSON.parse(fs.readFileSync(path.join(dir, name), 'utf8'));
      const items = (Array.isArray(data.items) ? data.items : []).filter(i => typeof i === 'string').map(i => i.toLowerCase());
      if (items.length) seasons.set(Number(name.match(/\d+/)[0]), new Set(items));
    } catch {}
  }
  cache = {stamp, seasons};
  return seasons;
}

// False when the game of this season is known not to have one of the items: the season's own export lacks it, or
// (no export for this season) every export that lists the item is from a later season.
export function giftFitsSeason(gift, season, seasons = exports()) {
  const own = seasons.get(season);
  for (const loot of gift?.attributes?.lootList || []) {
    const id = String(loot?.itemType || '');
    if (!listedType(id)) continue;
    const key = id.toLowerCase();
    if (own) { if (!own.has(key)) return false; continue; }
    let first = Infinity;
    for (const [n, items] of seasons) if (items.has(key) && n < first) first = n;
    if (first !== Infinity && first > season) return false;
  }
  return true;
}

export function isSyndicateGift(item) {
  return /^GiftBox:/i.test(String(item?.templateId || '')) && item?.attributes?.fromAccountId === TILTED_SENDER_ID;
}

// Removes from a common_core profile (a copy sent to the game) the Syndicate gifts this season cannot show.
// Returns how many were left out.
export function dropUnshowableGifts(profile, season, seasons) {
  if (!profile?.items || !Number.isInteger(season) || season <= 0) return 0;
  let dropped = 0;
  for (const [id, item] of Object.entries(profile.items)) {
    if (!isSyndicateGift(item)) continue;
    if (giftFitsSeason(item, season, seasons ?? exports())) continue;
    delete profile.items[id];
    dropped++;
  }
  return dropped;
}

// For tests: the exports read from another folder.
export function readExports(dir) { return exports(dir); }
