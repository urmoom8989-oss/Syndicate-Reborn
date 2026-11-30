// Style tags as the game names them, and the build-your-own cosmetics (Maya, Build-A-Brella).
//
// The game turns a profile style into a gameplay tag by putting "Cosmetics.Variant.Property." in front of it (the
// 10.40 game image has the format string "Cosmetics.Variant.Property.%s"). A style whose tag has more than one part
// after that prefix, such as Maya's colours (Cosmetics.Variant.Property.Color.003), must be saved as "Color.003".
// The bundled profile templates saved only the last part ("003"), so the game found no such style: those options
// showed as locked, picking one was refused, and the match server could not match it either. normalizeStyleTags
// rewrites such values to the game's own names, using the build's exported styles (styles-season-N.json).
import {stylesFor} from './syndicateUnlockAll.js';

// Build-your-own cosmetics. The game hands their options out through season levels and challenges the backend does
// not track (Maya's options in Chapter 2 Season 2, the Build-A-Brella's in Chapter 2 Season 3), so an owner gets every
// option the build has. Only items the player owns are touched; nothing is added to the locker.
export const CUSTOMIZABLE = new Set([
  'athenacharacter:cid_695_athena_commando_f_desertopscamo', // Maya
  'athenabackpack:bid_472_desertopscamo', // Maya's back bling
  'athenapickaxe:pickaxe_id_360_desertopscamofemale', // Maya's pickaxe
  'athenaglider:glider_id_205_desertopscamo', // Maya's glider
  'athenaglider:umbrella_buildabrella', // Build-A-Brella
]);

// A style tag (or part of one) as the profile keeps it: "Cosmetics.Variant.Property.Color.003" -> "Color.003".
export function styleTail(tag) {
  let text = String(tag || '');
  for (const prefix of ['Cosmetics.Variant.Property.', 'Cosmetics.Variant.Channel.'])
    if (text.toLowerCase().startsWith(prefix.toLowerCase())) { text = text.slice(prefix.length); break; }
  return text;
}

// Last part -> the game's full name, for the dotted options of one channel ("003" -> "Color.003"). A last part two
// options share is left alone.
function tailMap(options) {
  const map = new Map(), seen = new Map();
  for (const option of options) {
    if (!option.includes('.')) continue;
    const tail = option.split('.').pop().toLowerCase();
    seen.set(tail, (seen.get(tail) || 0) + 1); map.set(tail, option);
  }
  for (const [tail, count] of seen) if (count > 1) map.delete(tail);
  return map;
}

// Rewrites one item's saved styles to the game's names. Returns true when something changed.
function normalizeVariants(variants, channels) {
  if (!Array.isArray(variants)) return false;
  let changed = false;
  for (const v of variants) {
    if (!v || typeof v.channel !== 'string') continue;
    const channel = channels.find(c => c.channel.toLowerCase() === v.channel.toLowerCase()); if (!channel) continue;
    const map = tailMap(channel.options); if (!map.size) continue;
    const fix = value => (typeof value === 'string' && !channel.options.includes(value) && map.get(value.toLowerCase())) || value;
    if (Array.isArray(v.owned)) {
      const owned = [...new Set(v.owned.map(fix))];
      if (owned.length !== v.owned.length || owned.some((o, i) => o !== v.owned[i])) { v.owned = owned; changed = true; }
    }
    const active = fix(v.active); if (active !== v.active) { v.active = active; changed = true; }
  }
  return changed;
}

// Every option of a build-your-own cosmetic, for an owner. Keeps the chosen style when it is still one of them.
function grantCustomizable(item, channels) {
  const a = item.attributes ??= {};
  a.variants = Array.isArray(a.variants) ? a.variants : [];
  let changed = false;
  for (const {channel, options} of channels) {
    let v = a.variants.find(x => x?.channel === channel);
    if (!v) { v = {channel, active: options[0], owned: []}; a.variants.push(v); changed = true; }
    if (!Array.isArray(v.owned)) { v.owned = []; changed = true; }
    for (const o of options) if (!v.owned.includes(o)) { v.owned.push(o); changed = true; }
    if (!v.owned.includes(v.active)) { v.active = options[0]; changed = true; }
  }
  return changed;
}

// Runs on every QueryProfile of a season whose build exported its styles. Returns how many items changed.
export function ensureStyleTags(profile, season, styles = stylesFor(season)) {
  if (!profile?.items || !styles?.size) return 0;
  let count = 0;
  for (const item of Object.values(profile.items)) {
    const id = String(item?.templateId || '').toLowerCase();
    const channels = styles.get(id); if (!channels) continue;
    let changed = normalizeVariants(item.attributes?.variants, channels);
    // Unlock all keeps the styles from before it was turned on, to put them back: those get the same names.
    if (normalizeVariants(item.attributes?.tilted_variants_before, channels)) changed = true;
    if (CUSTOMIZABLE.has(id) && (item.quantity ?? 1) > 0 && grantCustomizable(item, channels)) changed = true;
    if (changed) count++;
  }
  return count;
}

// Fields besides channel/active/owned that the game sends with a style (the colour of a colour picker style, for
// example) are kept as they came, so the game gets them back. Only short plain values, at most four.
export function keepStyleExtras(variant, update) {
  if (!variant || !update || typeof update !== 'object') return false;
  let kept = 0, changed = false;
  for (const [key, value] of Object.entries(update)) {
    if (['channel', 'active', 'owned'].includes(key) || !/^[a-z][A-Za-z0-9]{0,31}$/.test(key)) continue;
    const plain = (typeof value === 'string' && value.length <= 512) || (typeof value === 'number' && Number.isFinite(value)) || typeof value === 'boolean';
    if (!plain || ++kept > 4) continue;
    if (variant[key] !== value) { variant[key] = value; changed = true; }
  }
  return changed;
}
