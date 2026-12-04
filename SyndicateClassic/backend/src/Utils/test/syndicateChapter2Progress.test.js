import test from 'node:test';
import assert from 'node:assert/strict';
import {applyProgression,syncChapter2Tier,levelCap} from '../syndicateProgressionCore.js';
import {holdSeasonMax,unlockSeasonPass} from '../syndicateSeasonState.js';
import {applyLevelStyles} from '../syndicateVariantTokens.js';
import {grantVictoryUmbrellas,seasonUmbrellas} from '../syndicateVictoryRewards.js';

const profiles=(season,attrs={})=>({
  athena:{rvn:1,items:{},stats:{attributes:{tilted_active_season:season,level:1,xp:0,book_level:1,book_xp:0,...attrs}}},
  common_core:{rvn:1,items:{}},
});

test('Chapter 2 levels go past 100 and keep their XP',()=>{
  const p=profiles(13,{level:100,xp:0,book_level:100,tilted_season13_free_reward_tier:100,tilted_season13_paid_reward_tier:100});
  const result=applyProgression(p,60000);
  assert.equal(result.level,101);
  assert.equal(result.xp,10000);
  assert.equal(result.tier,100);
  applyProgression(p,20000);
  assert.equal(p.athena.stats.attributes.xp,30000);
  assert.equal(levelCap(13),999);
  assert.equal(levelCap(10),100);
});

test('Chapter 1 still stops at level 100',()=>{
  const p=profiles(10,{level:100,xp:0,book_level:100,tilted_season10_free_reward_tier:100,tilted_season10_paid_reward_tier:100});
  const result=applyProgression(p,5000);
  assert.equal(result.level,100);
  assert.equal(result.xp,0);
});

test('the Chapter 2 tier follows the level up to 100 only',()=>{
  const athena={items:{},stats:{attributes:{tilted_active_season:12,level:150,xp:1234,book_level:90,book_xp:5}}};
  assert.equal(syncChapter2Tier(athena),true);
  assert.equal(athena.stats.attributes.level,150);
  assert.equal(athena.stats.attributes.book_level,100);
});

test('a complete pass or Unlock all never pulls a Chapter 2 level back to 100',()=>{
  const p={stats:{attributes:{tilted_active_season:13,level:140,xp:900,book_level:100}},items:{}};
  unlockSeasonPass(p,13);
  assert.equal(p.stats.attributes.level,140);
  assert.equal(p.stats.attributes.xp,900);
  holdSeasonMax(p,13);
  assert.equal(p.stats.attributes.level,140);
  const low={stats:{attributes:{tilted_active_season:13,level:20,xp:5}},items:{}};
  unlockSeasonPass(low,13);
  assert.equal(low.stats.attributes.level,100);
});

test('Chapter 2 Season 2 gold styles unlock at their season level',()=>{
  const athena={stats:{attributes:{level:150}},items:{
    midas:{templateId:'AthenaCharacter:CID_694_Athena_Commando_M_CatBurglar',attributes:{variants:[]}},
    brutus:{templateId:'AthenaCharacter:CID_692_Athena_Commando_M_HenchmanTough',attributes:{variants:[]}},
    meowscles:{templateId:'AthenaCharacter:CID_693_Athena_Commando_M_BuffCat',attributes:{variants:[]}},
  }};
  const styles=new Map([['athenacharacter:cid_694_athena_commando_m_catburglar',[{channel:'Progressive',options:['Stage1','Stage2','Stage3','Stage4']}]]]);
  assert.equal(applyLevelStyles(athena,12,new Map(),styles),2);
  assert.deepEqual(athena.items.midas.attributes.variants[0].owned,['Stage1','Stage4']);
  assert.deepEqual(athena.items.brutus.attributes.variants[0].owned,['Stage4']);
  assert.equal(athena.items.meowscles.attributes.variants.length,0);
  assert.equal(applyLevelStyles(athena,12,new Map(),styles),0);
  assert.equal(applyLevelStyles(athena,13,new Map(),styles),0);
});

test('a Chapter 2 win gives that season its Victory Umbrella',()=>{
  for(const [season,id] of [[11,'Umbrella_Season_11'],[12,'Umbrella_Season_12'],[13,'Umbrella_BuildABrella']]){
    assert.equal(seasonUmbrellas[season],id);
    const athena={items:{},stats:{attributes:{lifetime_wins:1}}};
    const granted=grantVictoryUmbrellas(athena,{kind:'win',season});
    assert.ok(granted.includes('AthenaGlider:'+id),season+': '+granted.join(','));
  }
});
