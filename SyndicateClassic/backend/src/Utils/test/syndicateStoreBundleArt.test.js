import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {displayAsset, displayAssetsFor} from '../syndicateStoreBundles.js';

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
