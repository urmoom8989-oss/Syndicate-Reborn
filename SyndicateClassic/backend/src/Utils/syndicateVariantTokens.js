// Style tokens (CosmeticVariantToken:VTID_...). A token unlocks one style of one cosmetic, and Epic's profile service
// added that style to the cosmetic when the token was granted. Syndicate's Battle Pass hands some styles out as bare
// tokens (Chapter 2 Season 3 tiers 50 and 100: VTID_655 and VTID_656), which were kept as items only, so the style
// still showed as locked at the level that unlocks it. The match server lists every token of a build (Erbium
// TokenExport, Runtime\Server\cosmetics\variant-tokens-season-N.json); every QueryProfile adds the style of each token
// the player holds to the cosmetic, when they own it.
import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {styleTail} from './syndicateStyleTags.js';
import {stylesFor} from './syndicateUnlockAll.js';

const folder = fileURLToPath(new URL('../../../Runtime/Server/cosmetics/', import.meta.url));
const cache = new Map();
const TAG = /^[A-Za-z0-9_]+(?:\.[A-Za-z0-9_]+)*$/;

// token name (lower case) -> {item, channel, tag} for the build of this season.
export function tokensFor(season, dir = folder) {
  const file = path.join(dir, 'variant-tokens-season-' + season + '.json');
  let stamp = 0; try { stamp = fs.statSync(file).mtimeMs; } catch { return new Map(); }
  const cached = cache.get(file); if (cached?.stamp === stamp) return cached.map;
  const map = new Map();
  try {
    const data = JSON.parse(fs.readFileSync(file, 'utf8'));
    for (const [name, token] of Object.entries(data.tokens || {})) {
      if (!/^[a-z0-9_]{1,96}$/i.test(name) || !token || typeof token !== 'object') continue;
      const item = String(token.item || ''), channel = styleTail(token.channel), tag = styleTail(token.tag);
      if (!/^Athena[A-Za-z]+:[A-Za-z0-9_]{1,96}$/.test(item) || !TAG.test(channel) || !TAG.test(tag)) continue;
      map.set(name.toLowerCase(), {item, channel, tag});
    }
  } catch {}
  cache.set(file, {stamp, map});
  return map;
}

// Adds one style ({item, channel, tag}) to the cosmetic when the player owns it. True when it was added.
function addOwnedStyle(byTemplate, token, styles) {
  const cosmetic = byTemplate.get(token.item.toLowerCase()); if (!cosmetic) return false;
  const attrs = cosmetic.attributes ??= {}; const variants = Array.isArray(attrs.variants) ? attrs.variants : (attrs.variants = []);
  let entry = variants.find(v => String(v?.channel || '').toLowerCase() === token.channel.toLowerCase());
  if (!entry) {
    // The channel's first option is the cosmetic's own default look.
    const channel = (styles.get(token.item.toLowerCase()) || []).find(c => c.channel.toLowerCase() === token.channel.toLowerCase());
    const first = channel?.options?.[0];
    variants.push(entry = {channel: token.channel, active: first || token.tag, owned: first && first !== token.tag ? [first] : []});
  }
  if (!Array.isArray(entry.owned)) entry.owned = [];
  if (entry.owned.some(o => String(o).toLowerCase() === token.tag.toLowerCase())) return false;
  entry.owned.push(token.tag); return true;
}
const templates = items => { const map = new Map(); for (const item of Object.values(items)) if (item?.templateId) map.set(String(item.templateId).toLowerCase(), item); return map; };

// Adds the style of every held token to its cosmetic. Returns how many styles were added.
export function applyVariantTokens(athena, season, tokens = tokensFor(season), styles = stylesFor(season)) {
  const items = athena?.items; if (!items || !tokens.size) return 0;
  const byTemplate = templates(items);
  let added = 0;
  for (const item of Object.values(items)) {
    const id = String(item?.templateId || ''); if (!/^CosmeticVariantToken:/i.test(id)) continue;
    const token = tokens.get(id.slice(id.indexOf(':') + 1).toLowerCase()); if (!token) continue;
    if (addOwnedStyle(byTemplate, token, styles)) added++;
  }
  return added;
}

// Styles a season gives for a season level rather than a Battle Pass tier. Chapter 2 Season 2's agents turn gold:
// Midas from level 100, Brutus 140, Meowscles 180, TNTina 220, Skye 260 and Agent Peely 300 (each "style D" token;
// TNTina's is Stage7). Nothing handed them out, so the gold styles stayed locked at those levels. The tag comes from
// the build's token export when it has the token, else from this list.
export const LEVEL_STYLES = Object.freeze({
  12: [
    {token: 'vtid_565_catburglar_styled', item: 'AthenaCharacter:CID_694_Athena_Commando_M_CatBurglar', channel: 'Progressive', tag: 'Stage4', level: 100},
    {token: 'vtid_562_henchmantough_styled', item: 'AthenaCharacter:CID_692_Athena_Commando_M_HenchmanTough', channel: 'Progressive', tag: 'Stage4', level: 140},
    {token: 'vtid_563_buffcat_styled', item: 'AthenaCharacter:CID_693_Athena_Commando_M_BuffCat', channel: 'Progressive', tag: 'Stage4', level: 180},
    {token: 'vtid_573_tntina_styled', item: 'AthenaCharacter:CID_691_Athena_Commando_F_TNTina', channel: 'Progressive', tag: 'Stage7', level: 220},
    {token: 'vtid_564_photographer_styled', item: 'AthenaCharacter:CID_690_Athena_Commando_F_Photographer', channel: 'Progressive', tag: 'Stage4', level: 260},
    {token: 'vtid_566_bananaagent_styled', item: 'AthenaCharacter:CID_701_Athena_Commando_M_BananaAgent', channel: 'Progressive', tag: 'Stage4', level: 300},
  ],
});
// Adds every level style the player's season level has reached. Returns how many styles were added.
export function applyLevelStyles(athena, season, tokens = tokensFor(season), styles = stylesFor(season)) {
  const list = LEVEL_STYLES[season]; const items = athena?.items; if (!list || !items) return 0;
  const level = Number(athena?.stats?.attributes?.level) || 0; const byTemplate = templates(items);
  let added = 0;
  for (const entry of list) {
    if (level < entry.level) continue;
    const token = tokens.get(entry.token) || entry;
    if (addOwnedStyle(byTemplate, {item: entry.item, channel: token.channel, tag: token.tag}, styles)) added++;
  }
  return added;
}
