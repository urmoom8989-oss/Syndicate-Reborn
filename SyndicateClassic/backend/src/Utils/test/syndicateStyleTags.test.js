import test from 'node:test';
import assert from 'node:assert/strict';
import {ensureStyleTags, keepStyleExtras, styleTail} from '../syndicateStyleTags.js';
import {applyOwnedVariant} from '../syndicateSeason4Styles.js';
import {selectedLocker} from '../syndicateLocker.js';

const maya = 'athenacharacter:cid_695_athena_commando_f_desertopscamo';
const brella = 'athenaglider:umbrella_buildabrella';
const styles = new Map([
  [maya, [
    {channel: 'ClothingColor', options: ['Color.003', 'Color.004', 'Color.005']},
    {channel: 'Material', options: ['Mat1', 'Mat2']},
    {channel: 'RichColor', options: ['RichColor']},
  ]],
  [brella, [
    {channel: 'Mesh', options: ['Stage1', 'Stage2']},
    {channel: 'RichColor3', options: ['RichColor']},
  ]],
  ['athenacharacter:cid_999_other', [{channel: 'Hair', options: ['Color.014', 'Color.015']}]],
]);

test('style tags keep the part after the prefix', () => {
  assert.equal(styleTail('Cosmetics.Variant.Property.Color.003'), 'Color.003');
  assert.equal(styleTail('Cosmetics.Variant.Channel.Progressive'), 'Progressive');
  assert.equal(styleTail('Mat1'), 'Mat1');
});

test('old last-part styles get the game names, and Maya and the Build-A-Brella own every option', () => {
  const profile = {items: {
    m: {templateId: 'AthenaCharacter:CID_695_Athena_Commando_F_DesertOpsCamo', attributes: {variants: [
      {channel: 'ClothingColor', active: '004', owned: ['003', '004', '005']},
      {channel: 'Material', active: 'Mat1', owned: ['Mat1']},
    ]}},
    b: {templateId: 'AthenaGlider:Umbrella_BuildABrella', attributes: {variants: []}},
    o: {templateId: 'AthenaCharacter:CID_999_Other', attributes: {variants: [{channel: 'Hair', active: '015', owned: ['014', '015']}]}},
  }};
  assert.equal(ensureStyleTags(profile, 13, styles), 3);
  const m = profile.items.m.attributes.variants;
  assert.deepEqual(m.find(v => v.channel === 'ClothingColor'), {channel: 'ClothingColor', active: 'Color.004', owned: ['Color.003', 'Color.004', 'Color.005']});
  assert.deepEqual(m.find(v => v.channel === 'Material').owned, ['Mat1', 'Mat2']);
  assert.deepEqual(m.find(v => v.channel === 'RichColor'), {channel: 'RichColor', active: 'RichColor', owned: ['RichColor']});
  assert.deepEqual(profile.items.b.attributes.variants.map(v => v.channel), ['Mesh', 'RichColor3']);
  // Other outfits only get their names fixed, no new options.
  assert.deepEqual(profile.items.o.attributes.variants[0], {channel: 'Hair', active: 'Color.015', owned: ['Color.014', 'Color.015']});
  assert.equal(ensureStyleTags(profile, 13, styles), 0, 'second run changes nothing');
});

test('a locker save in the game spelling is accepted even before the names were fixed', () => {
  const item = {attributes: {variants: [{channel: 'ClothingColor', active: '003', owned: ['003', '004']}]}};
  assert.equal(applyOwnedVariant(item, {channel: 'ClothingColor', active: 'Color.004', owned: []}), true);
  assert.deepEqual(item.attributes.variants[0], {channel: 'ClothingColor', active: 'Color.004', owned: ['003', 'Color.004']});
  assert.equal(applyOwnedVariant(item, {channel: 'ClothingColor', active: 'Color.009'}), false);
});

test('extra style fields from the game are kept, plain values only', () => {
  const v = {channel: 'RichColor', active: 'RichColor', owned: ['RichColor']};
  assert.equal(keepStyleExtras(v, {channel: 'RichColor', active: 'RichColor', customData: '12', bad: {x: 1}, 'no-way': 'x'}), true);
  assert.equal(v.customData, '12');
  assert.equal(v.bad, undefined);
});

test('the match loadout carries outfit and glider styles', () => {
  const profile = {stats: {attributes: {favorite_character: 'm', favorite_glider: 'b'}}, items: {
    m: {templateId: 'AthenaCharacter:CID_695_Athena_Commando_F_DesertOpsCamo', attributes: {variants: [{channel: 'ClothingColor', active: 'Color.004', owned: ['Color.004']}]}},
    b: {templateId: 'AthenaGlider:Umbrella_BuildABrella', attributes: {variants: [{channel: 'Mesh', active: 'Stage2', owned: ['Stage1', 'Stage2']}, {channel: 'Parts', active: 'Mat9', owned: ['Mat1']}]}},
  }};
  const out = selectedLocker(profile);
  assert.equal(out.variant_ClothingColor, 'Color.004');
  assert.equal(out.style_glider_Mesh, 'Stage2');
  assert.equal(out.style_glider_Parts, undefined, 'a style the player does not own is not sent');
});
