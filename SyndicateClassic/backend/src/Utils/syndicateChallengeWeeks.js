// Launcher Settings > Challenges > Challenge weeks: which weeks of weekly challenges are locked, per season.
// The launcher (Services/ChallengeWeeks.cs) writes Runtime/Server/challenge-weeks.json:
//   {"version":1,"locked":{"9":[6,7,8,9,10],"4":[10]}}
// keyed by the backend's season number (Chapter 2 Season 1 is 11). A locked week's bundle is not granted, and leaves
// the profile if it was granted before, so the game does not show it; its challenges stay in the profile with their
// progress, and they do not progress while the week is locked. No file, or a season it does not list: every week is
// unlocked, as before. Used by syndicateSeasonChallenges.js (Seasons 2, 3 and 6 to 12), syndicateChallengeBundles.js
// (Season 4) and syndicateSeason5Bundles.js (Season 5).
import fs from 'node:fs';
import {fileURLToPath} from 'node:url';

const file = fileURLToPath(new URL('../../../Runtime/Server/challenge-weeks.json', import.meta.url));
let cache = {at: 0, mtime: -1, locked: {}};
function load() {
  const now = Date.now();
  if (now - cache.at < 2000) return cache;
  cache.at = now;
  try {
    const mtime = fs.statSync(file).mtimeMs;
    if (mtime !== cache.mtime) {
      const json = JSON.parse(fs.readFileSync(file, 'utf8'));
      cache.mtime = mtime;
      cache.locked = json && typeof json.locked === 'object' && json.locked ? json.locked : {};
    }
  } catch { cache.mtime = -1; cache.locked = {}; }
  return cache;
}

// The week a challenge bundle belongs to, or null for bundles that are not weekly (cumulative, starter,
// progressive outfits, events). Names seen in the builds' own data:
//   S3_Week1_QuestBundle, QuestBundle_S8_Week_001, MissionBundle_S12_Week_01, QuestBundle_BR_S10_Daily_Week10,
//   QuestBundle_Event_S12_CoinCollectXP_Week_01, QuestBundle_S12_Donut_W7 and Season X's weekly missions
//   MissionBundle_S10_01A / _01B ... _09.
export function bundleWeek(id) {
  const s = String(id || '').replace(/^tilted_bundle_/i, '');
  let m = /week_?0*(\d+)/i.exec(s); if (m) return Number(m[1]);
  m = /^MissionBundle_S10_0*(\d+)[A-Za-z]?$/i.exec(s); if (m) return Number(m[1]);
  m = /_W0*(\d+)(?:_|$)/i.exec(s); if (m) return Number(m[1]);
  return null;
}
export function lockedWeeks(season, {locked = load().locked} = {}) {
  const list = locked?.[String(season)];
  return new Set(Array.isArray(list) ? list.map(Number).filter(n => Number.isInteger(n) && n > 0) : []);
}
export function weekLocked(season, bundleId, options) {
  const week = bundleWeek(bundleId);
  return week !== null && lockedWeeks(season, options).has(week);
}
// Whether a quest item belongs to a locked week (quests keep their bundle in challenge_bundle_id).
export function questLocked(season, item, options) {
  const bundle = item?.attributes?.challenge_bundle_id;
  return typeof bundle === 'string' && weekLocked(season, bundle, options);
}
