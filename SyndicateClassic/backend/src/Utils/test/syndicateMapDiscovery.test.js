import test from 'node:test';
import assert from 'node:assert/strict';
import {ensureMapDiscovered,DISCOVERY_QUESTS} from '../syndicateMapDiscovery.js';

const source={
 'Quest:quest_s11_discover_namedlocations':{templateId:'Quest:quest_s11_discover_namedlocations',attributes:{quest_state:'Claimed',completion_visit_location_sweatysands:1,completion_visit_location_lazylake:2}},
 'Quest:quest_s11_discover_landmarks':{templateId:'Quest:quest_s11_discover_landmarks',attributes:{quest_state:'Claimed',completion_visit_landmark_lighthouse:2}},
};

test('a Chapter 2 profile gets both discovery quests, every place visited', () => {
  const profile={items:{}};
  assert.equal(ensureMapDiscovered(profile,source),2);
  for(const id of DISCOVERY_QUESTS)assert.equal(profile.items[id].attributes.quest_state,'Claimed');
  assert.equal(profile.items['Quest:quest_s11_discover_namedlocations'].attributes.completion_visit_location_lazylake,2);
  // A copy: changing the profile leaves the template alone.
  profile.items['Quest:quest_s11_discover_landmarks'].attributes.completion_visit_landmark_lighthouse=0;
  assert.equal(source['Quest:quest_s11_discover_landmarks'].attributes.completion_visit_landmark_lighthouse,2);
});

test('an older copy is topped up and a complete one is left alone', () => {
  const profile={items:{
    'abc':{templateId:'Quest:quest_s11_discover_namedlocations',attributes:{quest_state:'Active',completion_visit_location_sweatysands:1}},
    'Quest:quest_s11_discover_landmarks':JSON.parse(JSON.stringify(source['Quest:quest_s11_discover_landmarks'])),
  }};
  assert.equal(ensureMapDiscovered(profile,source),1);
  assert.equal(profile.items.abc.attributes.completion_visit_location_lazylake,2);
  assert.equal(profile.items.abc.attributes.quest_state,'Claimed');
  assert.equal(Object.keys(profile.items).length,2);
  assert.equal(ensureMapDiscovered(profile,source),0);
});
