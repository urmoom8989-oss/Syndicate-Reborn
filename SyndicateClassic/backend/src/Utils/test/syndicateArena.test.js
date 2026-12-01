import test from 'node:test';
import assert from 'node:assert/strict';
import {applyArenaHype} from '../syndicateArena.js';
import {activateSeason} from '../syndicateSeasonState.js';

test('from Division 4 the bus fare is taken once, at the match first event', () => {
  const attr = {arena_hype: 1000}; // Division 4: 2 Hype a match
  assert.deepEqual(applyArenaHype(attr, {arena: true, kind: 'stats', match: 'm1'}), {hype: 1000, delta: 0, busFare: 2});
  // Hype never drops below the division the match started in.
  attr.arena_hype = 1100;attr.arena_fare_match = '';
  assert.deepEqual(applyArenaHype(attr, {arena: true, kind: 'stats', match: 'm2'}), {hype: 1098, delta: -2, busFare: 2});
  assert.equal(applyArenaHype(attr, {arena: true, kind: 'stats', match: 'm2'}), null);
  assert.deepEqual(applyArenaHype(attr, {arena: true, kind: 'kill', match: 'm2'}), {hype: 1118, delta: 20});
  // The placement pays without the fare a second time.
  assert.deepEqual(applyArenaHype(attr, {arena: true, kind: 'match', place: 10, match: 'm2'}), {hype: 1158, delta: 40});
});

test('Divisions 1 to 3 pay no bus fare, and an older match server pays it at the end', () => {
  const low = {arena_hype: 0};
  assert.deepEqual(applyArenaHype(low, {arena: true, kind: 'kill', match: 'x'}), {hype: 20, delta: 20});
  const old = {arena_hype: 6000}; // Division 8: 10 a match
  assert.deepEqual(applyArenaHype(old, {arena: true, kind: 'win'}), {hype: 6120, delta: 120});
  assert.equal(applyArenaHype(old, {arena: false, kind: 'kill', match: 'y'}), null);
});

test('every season keeps its own Arena Hype', () => {
  const p = {stats: {attributes: {arena_hype: 4718, level: 5}}, items: {}};
  activateSeason(p, 13);
  assert.equal(p.stats.attributes.arena_hype, undefined); // a season with no Arena games starts at Division 1
  p.stats.attributes.arena_hype = 300;
  activateSeason(p, 9);
  assert.equal(p.stats.attributes.arena_hype, undefined);
  activateSeason(p, 13);
  assert.equal(p.stats.attributes.arena_hype, 300);
  activateSeason(p, 4);
  assert.equal(p.stats.attributes.arena_hype, 4718);
});
