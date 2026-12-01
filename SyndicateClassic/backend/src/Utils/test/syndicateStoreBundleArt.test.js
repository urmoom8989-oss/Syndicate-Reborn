import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {displayAsset, displayAssetsFor, detailsText, packForBuild} from '../syndicateStoreBundles.js';

const pack = {id: 'dark-reflections', title: 'DARK REFLECTIONS PACK', rewards: [
  {templateId: 'AthenaCharacter:CID_513_Athena_Commando_M_CubePaintJonesy'},
  {templateId: 'AthenaPickaxe:Pickaxe_ID_263_JonesyCube'},
]};

test('no export yet: the first outfit item shop picture, as before', () => {
  assert.equal(displayAsset(pack), '/Game/Catalog/DisplayAssets/DA_Featured_CID_513_Athena_Commando_M_CubePaintJonesy.DA_Featured_CID_513_Athena_Commando_M_CubePaintJonesy');
});

test('the game own picture of the pack comes first', () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'da-'));
  fs.writeFileSync(path.join(dir, 'display-assets-season-10.txt'), [
    'DA_Featured_CID_513_Athena_Commando_M_CubePaintJonesy /Game/Catalog/DisplayAssets/DA_Featured_CID_513_Athena_Commando_M_CubePaintJonesy.DA_Featured_CID_513_Athena_Commando_M_CubePaintJonesy',
    'DA_Featured_DarkReflectionsBundle /Game/Catalog/DisplayAssets/DA_Featured_DarkReflectionsBundle.DA_Featured_DarkReflectionsBundle',
    'bad line',
  ].join('\r\n'));
  const assets = displayAssetsFor('10.40', dir);
  assert.equal(assets.size, 2);
  assert.equal(displayAsset(pack, assets), '/Game/Catalog/DisplayAssets/DA_Featured_DarkReflectionsBundle.DA_Featured_DarkReflectionsBundle');
});

test('an item the build has a picture for is used when the first outfit has none', () => {
  const assets = new Map([['DA_Featured_Pickaxe_ID_263_JonesyCube', '/Game/Catalog/DisplayAssets/DA_Featured_Pickaxe_ID_263_JonesyCube.DA_Featured_Pickaxe_ID_263_JonesyCube']]);
  assert.equal(displayAsset(pack, assets), '/Game/Catalog/DisplayAssets/DA_Featured_Pickaxe_ID_263_JonesyCube.DA_Featured_Pickaxe_ID_263_JonesyCube');
});

test('the item shop bundle named after the outfits is used (13.40 DA_Featured_CubePaintBundle)', () => {
  const three = {id: 'dark-reflections', title: 'DARK REFLECTIONS PACK', rewards: [
    {templateId: 'AthenaCharacter:CID_513_Athena_Commando_M_CubePaintJonesy'},
    {templateId: 'AthenaCharacter:CID_512_Athena_Commando_F_CubePaintRedKnight'},
    {templateId: 'AthenaCharacter:CID_511_Athena_Commando_M_CubePaintWildCard'},
  ]};
  const assets = new Map([
    ['DA_Featured_CID_513_Athena_Commando_M_CubePaintJonesy', '/Game/A.A'],
    ['DA_Featured_CubePaintBundle', '/Game/Catalog/DisplayAssets/DA_Featured_CubePaintBundle.DA_Featured_CubePaintBundle'],
    ['DA_MtxPack1000', '/Game/M.M'],
  ]);
  assert.equal(displayAsset(three, assets), '/Game/Catalog/DisplayAssets/DA_Featured_CubePaintBundle.DA_Featured_CubePaintBundle');
});

test('a later pack of the same name is not taken for the first one', () => {
  const frozen = {id: 'frozen-legends', title: 'FROZEN LEGENDS PACK', rewards: [{templateId: 'AthenaCharacter:CID_X_RedKnightWinter'}]};
  const assets = new Map([['DA_Featured_FrozenLegends2Bundle', '/Game/B.B'], ['DA_Featured_Athena_FrozenLegends', '/Game/C.C']]);
  assert.equal(displayAsset(frozen, assets), '/Game/C.C');
});

test('the pack text reads like the game: a line, then each item with its kind', () => {
  const iris = {id: 'iris', title: 'IRIS PACK', description: 'Includes every cosmetic in the pack. No V-Bucks are included.', rewards: [
    {templateId: 'AthenaCharacter:CID_674_Athena_Commando_F_HoodieBandit'},
    {templateId: 'Currency:MtxPurchased', quantity: 600},
  ]};
  const text = detailsText(iris).split('\r\n');
  assert.equal(text[0], 'Gear up with the Iris Pack.');
  assert.equal(text[1], 'Includes the following:');
  assert.match(text[2], /^\u2022 .+ Outfit$/);
  assert.equal(text[3], '\u2022 600 V-Bucks');
});

test('a season sells only the pack items it has, and no pack whose items it lacks', () => {
  const pack = {id: 'x', title: 'X', rewards: [{templateId: 'AthenaCharacter:CID_A'}, {templateId: 'AthenaBackpack:BID_A'}]};
  assert.equal(packForBuild(pack, null), pack); // no export yet: the whole pack
  assert.equal(packForBuild(pack, new Set(['athenabackpack:bid_b'])), null);
  assert.deepEqual(packForBuild(pack, new Set(['athenacharacter:cid_a'])).rewards, [{templateId: 'AthenaCharacter:CID_A'}]);
});

test('a season whose list has no picture for the pack never gets a path it lacks', () => {
  const assets = new Map([['DA_Featured_CID_090_Athena_Commando_M_Tactical', '/Game/T.T'], ['DA_MtxPack1000', '/Game/M.M']]);
  assert.equal(displayAsset(pack, assets), '/Game/T.T');
});
