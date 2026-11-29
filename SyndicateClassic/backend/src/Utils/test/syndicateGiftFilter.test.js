import test from 'node:test';
import assert from 'node:assert/strict';
import {giftFitsSeason,dropUnshowableGifts} from '../syndicateGiftFilter.js';
import {addRewardGift,TILTED_SENDER_ID} from '../syndicatePurchaseGift.js';

// Exports as the match servers write them (Runtime/Server/cosmetics/season-N.json), cut down.
const seasons = new Map([
  [4, new Set(['athenacharacter:cid_001_athena_commando_f_default', 'athenadance:eid_floss'])],
  [5, new Set(['athenacharacter:cid_001_athena_commando_f_default', 'athenadance:eid_floss', 'athenaglider:glider_id_100'])],
  [12, new Set(['athenacharacter:cid_001_athena_commando_f_default', 'athenadance:eid_floss', 'athenaglider:glider_id_100', 'athenacharacter:cid_701_athena_commando_m_bananaagent'])],
]);
const loot = ids => ids.map(itemType => ({itemType, itemGuid: itemType, itemProfile: 'athena', quantity: 1}));

test('a Season 12 Battle Bundle pop-up is left out on Seasons 4, 5 and 8, kept on 12', () => {
  const common = {items: {}};
  addRewardGift(common, loot(['AthenaCharacter:CID_701_Athena_Commando_M_BananaAgent', 'HomebaseBannerIcon:BRS12_Skull']), 'BATTLE PASS', 'Battle Bundle purchased.');
  const [gift] = Object.values(common.items);
  assert.equal(gift.attributes.fromAccountId, TILTED_SENDER_ID);
  assert.equal(giftFitsSeason(gift, 4, seasons), false);
  assert.equal(giftFitsSeason(gift, 5, seasons), false);
  assert.equal(giftFitsSeason(gift, 8, seasons), false); // no Season 8 export: first listed in Season 12
  assert.equal(giftFitsSeason(gift, 12, seasons), true);
  const forFive = structuredClone(common);
  assert.equal(dropUnshowableGifts(forFive, 5, seasons), 1);
  assert.equal(Object.keys(forFive.items).length, 0);
  const forTwelve = structuredClone(common);
  assert.equal(dropUnshowableGifts(forTwelve, 12, seasons), 0);
  assert.equal(Object.keys(forTwelve.items).length, 1);
});

test('pop-ups with items the season has, unknown items, or from other senders are kept', () => {
  const common = {items: {
    vbucks: {templateId: 'Currency:MtxPurchased', quantity: 100},
    epic: {templateId: 'GiftBox:GB_MakeGood', attributes: {fromAccountId: 'someone', lootList: loot(['AthenaCharacter:CID_701_Athena_Commando_M_BananaAgent'])}},
  }};
  addRewardGift(common, loot(['AthenaDance:EID_Floss']), 'ITEM SHOP', 'Floss is in your locker.');
  addRewardGift(common, loot(['AthenaCharacter:CID_999_Not_In_Any_Export']), 'ITEM SHOP', 'Unknown item.');
  assert.equal(dropUnshowableGifts(common, 7, seasons), 0); // no export for 7; nothing known to be newer
  assert.equal(dropUnshowableGifts(common, 4, seasons), 1); // Season 4's export lacks the unknown outfit
  assert.equal(Object.keys(common.items).length, 3);
});
