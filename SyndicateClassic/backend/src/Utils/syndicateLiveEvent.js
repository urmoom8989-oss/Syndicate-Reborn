// Live event mode (launcher Settings > Match & bots > Live event, Services/LiveEvent.cs). The launcher writes
// Runtime/Server/live-event.json:
//   {"version":1,"enabled":true,"build":"10.40","at":1764460800,"mode":"solo","name":"The End","image":"C:\\...\\ModeImages\\x.png"}
// at is the event's start in Unix seconds. From 30 minutes before it to an hour after it, that build's lobby offers
// only the one event mode (syndicateSeasonModes.js enabledModes, so the lobby tiles and the matchmaker follow), its
// tile carries the event's name (SyndicateClient.dll renames it from lobby-names.txt, writeLobbyNames) and picture
// (modeImage), the Compete tab has no events, and the match server (Erbium, TILTED_LIVE_EVENT_AT from the launcher)
// keeps everyone from taking damage and starts the season's event at the set time. From 5 days before, Season 4's
// calendar runs the rocket's countdown (Routes/timeline.js, liveEventCalendar).
import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';

const file=fileURLToPath(new URL('../../../Runtime/Server/live-event.json',import.meta.url));
export const BEFORE_SECONDS=30*60, AFTER_SECONDS=60*60, COUNTDOWN_SECONDS=5*24*3600;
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
const IMAGE_DIR=process.env.APPDATA?path.join(process.env.APPDATA,'SyndicateLauncher','ModeImages'):'';
// The event's tile picture: only a file in the launcher's own picture folder.
function eventImage(value,dir=IMAGE_DIR){
 if(!dir||typeof value!=='string'||!value)return null;
 const full=path.resolve(value);
 if(!full.toLowerCase().startsWith(dir.toLowerCase()+path.sep))return null;
 try{return fs.statSync(full).isFile()?full:null;}catch{return null;}
}
// The event set for this build, whatever the time: {mode,at,name,image}, or null.
export function liveEventSettingsFor(build,{settings=load(),imageDir=IMAGE_DIR}={}){
 if(!settings||settings.enabled!==true||String(settings.build||'')!==String(build||''))return null;
 const at=Number(settings.at);
 if(!Number.isFinite(at)||at<=0)return null;
 const name=typeof settings.name==='string'?settings.name.replace(/[\r\n|=]/g,' ').trim().slice(0,40):'';
 return {mode:String(settings.mode||'solo').toLowerCase(),at,name,image:eventImage(settings.image,imageDir)};
}
// The live event for this build when its lobby window is open, or null.
export function liveEventFor(build,{settings=load(),now=Date.now(),imageDir=IMAGE_DIR}={}){
 const live=liveEventSettingsFor(build,{settings,imageDir});
 if(!live)return null;
 const seconds=now/1000;
 return seconds>=live.at-BEFORE_SECONDS&&seconds<=live.at+AFTER_SECONDS?live:null;
}
// Season 4's rocket countdown (the flags LawinServer used): from 5 days before, EventFlag.BR_S4_Geode_Countdown runs
// until the event time; three minutes after it, EventFlag.BR_S4_Geode_Over. The match server starts the launch itself.
// Returns calendar states to add after the base state, as {validFrom, add:[events]} plus the events for the base state.
export function liveEventCalendar(build,{settings=load(),now=Date.now()}={}){
 const live=liveEventSettingsFor(build,{settings,imageDir:''});
 if(!live||build!=='4.5')return null;
 const seconds=now/1000;
 if(seconds<live.at-COUNTDOWN_SECONDS||seconds>live.at+AFTER_SECONDS)return null;
 const iso=s=>new Date(s*1000).toISOString();
 return {
  base:[{eventType:'EventFlag.BR_S4_Geode_Countdown',activeUntil:iso(live.at),activeSince:iso(live.at-COUNTDOWN_SECONDS)}],
  later:[{validFrom:iso(live.at+180),add:[{eventType:'EventFlag.BR_S4_Geode_Over',activeUntil:'9999-01-01T00:00:00.000Z',activeSince:iso(live.at+180)}]}],
 };
}
// The tile names SyndicateClient.dll puts on the lobby's playlists (%LOCALAPPDATA%\ProjectTilted\lobby-names.txt,
// "Playlist_X=Name|Description" per line): the live event's tile while its window is open, nothing otherwise (the
// client then puts the playlists' own names back). Written when the local game loads its lobby profile.
let lastNames=null;
export function writeLobbyNames(build,playlistOf,{base=process.env.LOCALAPPDATA,now=Date.now()}={}){
 if(!base)return false;
 const live=liveEventFor(build,{now});
 const playlist=live&&live.name?playlistOf(build,live.mode):null;
 const text=playlist?`${playlist}=${live.name}|Live event. Everyone is safe until it starts.\n`:'';
 if(text===lastNames)return false;
 try{const dir=path.join(base,'ProjectTilted');fs.mkdirSync(dir,{recursive:true});fs.writeFileSync(path.join(dir,'lobby-names.txt'),text);lastNames=text;return true;}
 catch{return false;}
}
