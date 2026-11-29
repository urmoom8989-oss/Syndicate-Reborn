// Live event mode (launcher Settings > Match & bots > Live event, Services/LiveEvent.cs). The launcher writes
// Runtime/Server/live-event.json:
//   {"version":1,"enabled":true,"build":"10.40","at":1764460800,"mode":"solo"}
// at is the event's start in Unix seconds. From 30 minutes before it to an hour after it, that build's lobby offers
// only the one event mode (syndicateSeasonModes.js enabledModes, so the lobby tiles and the matchmaker follow), and
// the match server (Erbium, TILTED_LIVE_EVENT_AT from the launcher) keeps everyone from taking damage and starts the
// season's event at the set time.
import fs from 'node:fs';
import {fileURLToPath} from 'node:url';

const file=fileURLToPath(new URL('../../../Runtime/Server/live-event.json',import.meta.url));
export const BEFORE_SECONDS=30*60, AFTER_SECONDS=60*60;
let cache={at:0,mtime:-1,settings:null};
function load(){
 const now=Date.now();
 if(now-cache.at<2000)return cache.settings;
 cache.at=now;
 try{
  const mtime=fs.statSync(file).mtimeMs;
  if(mtime!==cache.mtime){cache.mtime=mtime;cache.settings=JSON.parse(fs.readFileSync(file,'utf8'));}
 }catch{cache.mtime=-1;cache.settings=null;}
 return cache.settings;
}
// The live event for this build when its window is open: {mode,at}, or null.
export function liveEventFor(build,{settings=load(),now=Date.now()}={}){
 if(!settings||settings.enabled!==true||String(settings.build||'')!==String(build||''))return null;
 const at=Number(settings.at);
 if(!Number.isFinite(at)||at<=0)return null;
 const seconds=now/1000;
 if(seconds<at-BEFORE_SECONDS||seconds>at+AFTER_SECONDS)return null;
 return {mode:String(settings.mode||'solo').toLowerCase(),at};
}
