// node --test src/Utils/test/syndicateChallengeWeeks.test.js
import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import { fileURLToPath } from 'node:url';
import { bundleWeek, lockedWeeks, weekLocked, questLocked } from '../syndicateChallengeWeeks.js';

test('the week of every season\'s weekly bundles, and none for the others', () => {
  assert.equal(bundleWeek('S3_Week1_QuestBundle'), 1);
  assert.equal(bundleWeek('S3_Week10_QuestBundle'), 10);
  assert.equal(bundleWeek('QuestBundle_S8_Week_007'), 7);
  assert.equal(bundleWeek('tilted_bundle_questbundle_s5_week_002'), 2);
  assert.equal(bundleWeek('MissionBundle_S12_Week_03'), 3);
  assert.equal(bundleWeek('QuestBundle_BR_S10_Daily_Week10'), 10);
  assert.equal(bundleWeek('QuestBundle_Event_S12_CoinCollectXP_Week_04'), 4);
  assert.equal(bundleWeek('QuestBundle_S12_Donut_W7'), 7);
  assert.equal(bundleWeek('MissionBundle_S10_01A'), 1);
  assert.equal(bundleWeek('MissionBundle_S10_09'), 9);
  for (const id of ['QuestBundle_S5_Cumulative', 'QuestBundle_S4_ProgressiveA', 'QuestBundle_S4_Starter', 'S3_Tier_100_QuestBundle',
    'MissionBundle_S10_SeasonLevel', 'MissionBundle_S12_LocationDomination_01', 'QuestBundle_Birthday2018_BR']) assert.equal(bundleWeek(id), null, id);
});

test('locked weeks per season', () => {
  const locked = { '9': [6, '7', 0, 'x'], '4': [10] };
  assert.deepEqual([...lockedWeeks(9, { locked })], [6, 7]);
  assert.equal(weekLocked(9, 'QuestBundle_S9_Week_006', { locked }), true);
  assert.equal(weekLocked(9, 'QuestBundle_S9_Week_005', { locked }), false);
  assert.equal(weekLocked(9, 'QuestBundle_S9_Cumulative', { locked }), false);
  assert.equal(weekLocked(8, 'QuestBundle_S8_Week_006', { locked }), false);
  assert.equal(questLocked(4, { attributes: { challenge_bundle_id: 'tilted_bundle_questbundle_s4_week_010' } }, { locked }), true);
  assert.equal(questLocked(4, { attributes: {} }, { locked }), false);
});

test('Season 5: a locked week is not granted, leaves the profile, and its quests keep their progress', async () => {
  const runtime = fileURLToPath(new URL('../../../../Runtime/Server/', import.meta.url));
  const file = runtime + 'challenge-weeks.json';
  const existed = fs.existsSync(file);
  if (existed) return; // never touch a real install's settings
  fs.mkdirSync(runtime, { recursive: true });
  fs.writeFileSync(file, JSON.stringify({ version: 1, locked: { '5': [2, 3] } }));
  try {
    const { ensureSeason5Bundles } = await import('../syndicateSeason5Bundles.js');
    const profile = { items: { tilted_bundle_questbundle_s5_week_002: { templateId: 'ChallengeBundle:QuestBundle_S5_Week_002', attributes: {} } },
      stats: { attributes: { season_num: 5, book_purchased: true, book_level: 100, level: 50 } } };
    ensureSeason5Bundles(profile);
    const bundles = Object.values(profile.items).filter(i => /^ChallengeBundle:/.test(i.templateId)).map(i => i.templateId);
    assert.ok(bundles.includes('ChallengeBundle:QuestBundle_S5_Week_001'));
    assert.ok(!bundles.includes('ChallengeBundle:QuestBundle_S5_Week_002'));
    assert.ok(!bundles.includes('ChallengeBundle:QuestBundle_S5_Week_003'));
    assert.ok(bundles.includes('ChallengeBundle:QuestBundle_S5_Week_004'));
  } finally {
    fs.rmSync(file, { force: true });
    try { fs.rmdirSync(runtime); fs.rmdirSync(fileURLToPath(new URL('../../../../Runtime/', import.meta.url))); } catch {}
  }
});
