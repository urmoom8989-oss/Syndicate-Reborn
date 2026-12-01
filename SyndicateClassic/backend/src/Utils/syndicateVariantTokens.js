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

// Adds the style of every held token to its cosmetic. Returns how many styles were added.
export function applyVariantTokens(athena, season, tokens = tokensFor(season), styles = stylesFor(season)) {
  const items = athena?.items; if (!items || !tokens.size) return 0;
  const byTemplate = new Map();
  for (const item of Object.values(items)) if (item?.templateId) byTemplate.set(String(item.templateId).toLowerCase(), item);
  let added = 0;
  for (const item of Object.values(items)) {
    const id = String(item?.templateId || ''); if (!/^CosmeticVariantToken:/i.test(id)) continue;
    const token = tokens.get(id.slice(id.indexOf(':') + 1).toLowerCase()); if (!token) continue;
    const cosmetic = byTemplate.get(token.item.toLowerCase()); if (!cosmetic) continue;
    const attrs = cosmetic.attributes ??= {}; const variants = Array.isArray(attrs.variants) ? attrs.variants : (attrs.variants = []);
    let entry = variants.find(v => String(v?.channel || '').toLowerCase() === token.channel.toLowerCase());
    if (!entry) {
      // The channel's first option is the cosmetic's own default look.
      const channel = (styles.get(token.item.toLowerCase()) || []).find(c => c.channel.toLowerCase() === token.channel.toLowerCase());
      const first = channel?.options?.[0];
      variants.push(entry = {channel: token.channel, active: first || token.tag, owned: first && first !== token.tag ? [first] : []});
    }
    if (!Array.isArray(entry.owned)) entry.owned = [];
    if (!entry.owned.some(o => String(o).toLowerCase() === token.tag.toLowerCase())) { entry.owned.push(token.tag); added++; }
  }
  return added;
}
