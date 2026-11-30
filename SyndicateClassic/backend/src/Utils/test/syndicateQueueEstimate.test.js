import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {createRequire} from 'node:module';
const playlists=createRequire(import.meta.url)('../../../Matchmaker/playlists.cjs');

const ticks=ms=>(ms+62135596800000)*10000;
function folder(){const dir=fs.mkdtempSync(path.join(os.tmpdir(),'queue-'));fs.mkdirSync(path.join(dir,'playlist-tickets'));return dir;}
function ticket(dir,now){const id='a'.repeat(32);playlists.write(path.join(dir,'playlist-tickets',id+'.json'),{id,mode:'solo',build:'5.10',accountId:'x',requestId:'r',expires:now+900000,reservedUntil:now+600000});return id;}

test('the queue shows how long the match server still needs, learned from earlier starts', () => {
  const dir=folder(),now=Date.now(),id=ticket(dir,now);
  // No server for the playlist yet and no earlier start seen: 45 s plus the old server stopping.
  assert.equal(playlists.estimateWait(id,dir,now),50);
  // A server for it started 20 s ago (this test process stands in for it): 45 - 20.
  playlists.write(path.join(dir,'server.json'),{Pid:process.pid,Mode:'solo',Build:'5.10',Started:ticks(now-20000)});
  assert.equal(playlists.estimateWait(id,dir,now),25);
  // It became joinable 30 s after its start: the next estimate uses 30 s.
  playlists.noteServerReady('5.10',dir,now+10000);
  assert.deepEqual(playlists.read(path.join(dir,'host-start-times.json')),{'5.10':[30]});
  assert.equal(playlists.estimateWait(id,dir,now),10);
  // Joinable now (occupancy fresh): 0.
  playlists.write(path.join(dir,'occupancy.json'),{Pid:process.pid,Connected:0,Accepting:true});
  assert.equal(playlists.estimateWait(id,dir,Date.now()),0);
});

test('Season X has no fast queue: 3 to 20 seconds in the queue even with the server up', () => {
  assert.equal(playlists.queueDelay('10.40', () => 0), 3000);
  assert.equal(playlists.queueDelay('10.40', () => 0.9999999), 20000);
  assert.equal(playlists.queueDelay('10.31', () => 0.5), 11500);
  assert.equal(playlists.queueDelay('8.50'), 0);
  assert.equal(playlists.queueDelay('4.5'), 0);
});
