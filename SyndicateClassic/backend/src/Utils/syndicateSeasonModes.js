// Syndicate: which game modes each season offers, picked in the launcher (Settings > Game modes). The launcher writes
// Runtime/Server/season-modes.json:
//   {"version":1,"builds":{"7.40":["solo","duo","squad","creative"],"10.40":["solo","arenasolo"], ...}}
// A build that is not listed (or a missing/broken file) keeps the built-in defaults below, which are exactly the
// lobby lists Syndicate showed before this existed. The lobby playlist list (syndicateLegacy111Lobby.js), the
// matchmaker (Routes/matchmaking.js) and Save the World access (syndicateStwDev.js) all read it from here.
//
// Creative (Seasons 7 and up) and Save the World are experimental: turning them on opens the lobby button and sends
// the player to the match server, but the match servers do not run them properly yet (see the launcher's notes).
import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {clientBuild} from './syndicateBuild.js';
import {liveEventFor} from './syndicateLiveEvent.js';

const file = fileURLToPath(new URL('../../../Runtime/Server/season-modes.json', import.meta.url));
// Lobby order. playlist is the FrontEndPlaylistData / PlaylistOverrides name; Save the World has no BR playlist.
export const MODES = Object.freeze({
 solo:{playlist:'Playlist_DefaultSolo'}, duo:{playlist:'Playlist_DefaultDuo'}, squad:{playlist:'Playlist_DefaultSquad'},
 arenasolo:{playlist:'Playlist_ShowdownAlt_Solo'},
 '50v50':{playlist:'Playlist_50v50'},
 gauntlet:{playlist:'Playlist_Ashton_Sm'},
 solidgold:{playlist:'Playlist_SolidGold_Solo'},
 blitz:{playlist:'Playlist_Blitz_Solo'},
 snipers:{playlist:'Playlist_Snipers_Solo'},
 close:{playlist:'Playlist_Close_Solo'},
 highexplosives:{playlist:'Playlist_HighExplosives_Squads'},
 disco:{playlist:'Playlist_Disco_32'},
 teamrumble:{playlist:'Playlist_Respawn_24'},
 foodfight:{playlist:'Playlist_Barrier_16'},
 floorislava:{playlist:'Playlist_Fill_Solo'}, // Season 8's Floor Is Lava in Solo (not the Team Rumble Lava playlist)
 arenaduos:{playlist:'Playlist_ShowdownAlt_Duos'},
 // Season 4's own limited-time modes (the 4.5 game files list them; 8.50, 9.40 and 10.40 have them too).
 flyexplosives:{playlist:'Playlist_FlyExplosives_Squads'}, // 5.10's Fly Explosives: squads, explosives and jetpacks
 finalfight:{playlist:'Playlist_Final_20'}, // 4.4's Final Fight: Teams of 20
 groundgame:{playlist:'Playlist_Ground_Solo'},
 scoreroyale:{playlist:'Playlist_Score_Solo'},
 playground:{playlist:'Playlist_Playground'}, creative:{playlist:'Playlist_PlaygroundV2'}, stw:{playlist:null},
});
// Limited-time modes and the builds whose game files have their playlist (launcher Services/SeasonModes.cs keeps the
// same list). A mode stays in every later season: Epic kept the old playlists in the game, and the playlist lists of
// 8.50, 9.40 and 10.40 have every one of them (the game logs them at startup: "Adding Playlist:"). It cannot go back to
// seasons from before it came out, because those builds do not have its playlist. 11.00 and 12.50 (Chapter 2) keep only
// what they had. 13.40 (Chapter 2 Season 3) still lists every one of these playlists but Infinity Gauntlet
// (Playlist_Ashton_Sm) and Score Royale (Playlist_Score_Solo) at startup (its game and match server logs, November
// 2026), so it offers them all (CH2S3).
const SEASONS = ['1.7.2','1.8.2','1.11','2.5','3.5.1','4.5','5.10','6.20','7.40','8.50','9.40','10.31','10.40'];
const since = first => SEASONS.slice(SEASONS.indexOf(first)); // the first season with the playlist, then every later one
const CH2S3 = '13.40';
const LTM = {
 '50v50':[...since('1.11'),CH2S3],
 gauntlet:since('4.5'),
 solidgold:[...since('3.5.1'),CH2S3],
 blitz:[...since('3.5.1'),CH2S3],
 snipers:[...since('3.5.1'),CH2S3],
 close:[...since('4.5'),CH2S3],
 highexplosives:[...since('4.5'),CH2S3], // 4.5 lists Playlist_HighExplosives_Squads
 disco:[...since('6.20'),CH2S3],
 teamrumble:[...since('7.40'),'11.00','12.50',CH2S3],
 foodfight:[...since('7.40'),CH2S3],
 floorislava:[...since('8.50'),CH2S3], // Playlist_Fill_Solo: 8.50, 9.40, 10.40 and 13.40 all list it
 arenaduos:[...since('8.50'),'12.50',CH2S3],
 flyexplosives:[...since('4.5'),CH2S3],
 finalfight:[...since('4.5'),CH2S3],
 groundgame:[...since('4.5'),CH2S3],
 scoreroyale:since('4.5'),
};
// Seasons 4 and 5 do not have every older playlist: Epic took some out and put them back later. The game lists its
// playlists at startup ("Adding Playlist:" in the game log), and these are missing from those lists (4.5 and 5.10 logs,
// November 2026). Launcher Services/SeasonModes.cs keeps the same list.
// Sniper Shootout, Solid Gold, Blitz and Close Encounters are missing too, but they are remade there (STAND_IN below).
const NOT_IN_FILES = {
 '4.5':['gauntlet'],
 '5.10':['gauntlet','highexplosives','finalfight','groundgame','scoreroyale'],
};
// Remade modes on Seasons 4 and 5: the lobby tile borrows a playlist the season has but Syndicate does not otherwise
// use (SyndicateClient.dll renames it to the mode), the matchmaker maps that playlist back to the mode
// (Matchmaker/playlists.cjs keeps the same table), and the match server, started with the mode's own playlist name,
// finds it is not in the build and runs Solo with the mode's rule (Erbium FortLootPackage.cpp, SyndicateRemade).
export const STAND_IN = Object.freeze({
 '4.5':{snipers:'Playlist_HighExplosives_Solo',solidgold:'Playlist_Taxes_Solo',blitz:'Playlist_FlyExplosives_Solo',close:'Playlist_FlyExplosives_Duos'},
 '5.10':{snipers:'Playlist_Fortnite_B_Solo',solidgold:'Playlist_Comp_Solo',blitz:'Playlist_FlyExplosives_Solo',close:'Playlist_FlyExplosives_Duos'},
});
// The playlist a mode's lobby tile uses on this build: its own, or the borrowed one on Seasons 4 and 5.
export const tilePlaylist = (build,mode) => STAND_IN[build]?.[mode] || MODES[mode]?.playlist || null;
// Builds whose game files have no Save the World zone maps (13.40's server: "The map
// '/Game/Maps/Zones/Zone_Onboarding_Forest_a' does not exist", then [HOST-ISLAND-02]). Launcher SeasonModes.cs keeps
// the same list.
const NO_STW = new Set(['13.40']);
// Season 4's Playground: 5.10, 8.50, 9.40, 10.40 and 13.40 have Playlist_Playground too.
const PLAYGROUND = new Set([...since('4.5'),CH2S3]);
const ORDER = Object.keys(MODES);
const BR = ['solo','duo','squad'];
const ARENA = new Set(['8.50','9.40','10.31','10.40','11.00','12.50','13.40']);
const CREATIVE = new Set(['7.40','8.50','9.40','10.31','10.40','11.00','12.50','13.40']); // Creative arrived in Season 7
const KNOWN = new Set(['1.7.2','1.8.2','1.11','2.5','3.5.1','4.5','5.10','6.20',...CREATIVE]);

// The modes a build can offer at all.
export function availableModes(build){
 if(!KNOWN.has(build))return [];
 const list=[...BR];
 if(ARENA.has(build))list.push('arenasolo');
 for(const [mode,builds] of Object.entries(LTM))if(builds.includes(build)&&!NOT_IN_FILES[build]?.includes(mode))list.push(mode);
 if(PLAYGROUND.has(build))list.push('playground');
 if(CREATIVE.has(build))list.push('creative');
 if(!NO_STW.has(build))list.push('stw');
 return list;
}
// What the lobby showed before the launcher could choose (the Dev Kit also had Creative on 11.00).
export function defaultModes(build,env=process.env){
 if(!KNOWN.has(build))return [];
 const list=[...BR];
 if(ARENA.has(build))list.push('arenasolo');
 if(build==='4.5')list.push('50v50','playground');
 if(env.TILTED_DEVKIT==='1'&&build==='11.00')list.push('creative');
 return list;
}

let cache={at:0,mtime:-1,builds:{},layout:{}};
function load(){
 const now=Date.now();
 if(now-cache.at<2000)return cache;
 cache.at=now;
 try{
  const mtime=fs.statSync(file).mtimeMs;
  if(mtime!==cache.mtime){
   const json=JSON.parse(fs.readFileSync(file,'utf8'));cache.mtime=mtime;
   cache.builds=json&&typeof json.builds==='object'&&json.builds?json.builds:{};
   cache.layout=json&&typeof json.layout==='object'&&json.layout?json.layout:{};
  }
 }catch{cache.mtime=-1;cache.builds={};cache.layout={};}
 return cache;
}
const saved=()=>load().builds;
const savedLayouts=()=>load().layout;
// Pictures the player put on lobby tiles (launcher lobby editor). Only files in the launcher's own picture folder
// (%APPDATA%\SyndicateLauncher\ModeImages) are served, whatever season-modes.json says.
const IMAGE_DIR=process.env.APPDATA?path.join(process.env.APPDATA,'SyndicateLauncher','ModeImages'):'';
export function modeImage(build,mode,{layouts=savedLayouts(),live=liveEventFor(build)}={}){
 // Live event: the event's own picture on its tile (syndicateLiveEvent.js).
 if(live?.image&&String(mode).toLowerCase()===liveTileMode(build,live))return live.image;
 const images=layouts?.[build]?.images;
 if(!IMAGE_DIR||!images||typeof images!=='object')return null;
 const key=Object.keys(images).find(k=>k.toLowerCase()===String(mode).toLowerCase());
 const file=key&&typeof images[key]==='string'?path.resolve(images[key]):'';
 if(!file||!file.toLowerCase().startsWith(IMAGE_DIR.toLowerCase()+path.sep))return null;
 try{return fs.statSync(file).isFile()?file:null;}catch{return null;}
}
export function modeImages(build,opts){
 return Object.keys(MODES).filter(m=>MODES[m].playlist).map(m=>({mode:m,playlist:tilePlaylist(build,m),file:modeImage(build,m,opts)})).filter(x=>x.file);
}
// The one mode a live event's lobby offers (the launcher's pick when this build has it, Solo otherwise).
export function liveTileMode(build,live){
 const available=availableModes(build);
 return available.includes(live.mode)&&MODES[live.mode]?.playlist&&live.mode!=='creative'?live.mode:'solo';
}
// The modes turned on for a build, in lobby order. At least one Battle Royale mode always stays on. While the
// launcher's live event is near (syndicateLiveEvent.js), that build offers only the event's mode.
export function enabledModes(build,{builds=saved(),env=process.env,live=liveEventFor(build)}={}){
 const available=availableModes(build);if(!available.length)return [];
 if(live)return [liveTileMode(build,live)];
 const picked=Array.isArray(builds?.[build])?new Set(builds[build].map(m=>String(m).toLowerCase())):null;
 if(!picked)return defaultModes(build,env);
 const list=ORDER.filter(m=>available.includes(m)&&picked.has(m));
 if(!list.some(m=>MODES[m].playlist&&m!=='creative'))list.unshift('solo');
 return list;
}
// Matchmaker check. The 11.00 intro playlist is Fortnite's own entrance and always allowed; unknown builds keep working.
export function modeEnabled(build,mode,options){
 if(mode==='intro'||!availableModes(build).length)return true;
 return enabledModes(build,options).includes(mode);
}
// Save the World access for this client: the Dev Kit (as before) or the launcher's Save the World switch for its season.
export function stwEnabledFor(userAgent,options={}){
 const env=options.env||process.env;
 if(env.TILTED_DEVKIT==='1')return true;
 const build=clientBuild(userAgent||'');
 return !!build&&enabledModes(build,options).includes('stw');
}
// Rows in Fortnite's mode selector (FrontEndPlaylistData CategoryIndex). Season X's screen
// (AthenaMatchmakingOptionsDisplay_v2) has three: StandardGameModeBox (0), LTMGameModeBox (1) and LTMGameModeBox2 (2).
// Seasons 6 to X get three rows, other seasons the first two. Season 4 lists PlaylistOverrides, which have no rows:
// its second row is the playlists' own limited-time flag, which SyndicateClient.dll sets in the lobby from
// lobby-rows-4.5.txt (syndicateLegacy111Lobby.js writes it).
// Season 5's screen (FortAthenaMatchmakingOptions) has two, StandardGameModeBox and LTMGameModeBox, and its
// PlaylistAccess has no CategoryIndex: the second row is bDisplayAsLimitedTime (syndicateLegacy111Lobby.js). Seen in
// the game itself (SyndicateClient's lobby-modes-5.10 dump). Keep this in step with the launcher (Services/SeasonModes.cs RowCount).
const THREE_ROWS = new Set(['6.20','7.40','8.50','9.40','10.31','10.40']);
export function lobbyRowCount(build){
 if(!KNOWN.has(build))return 0;
 return THREE_ROWS.has(build)?3:2;
}
// Launcher Settings > Game modes > lobby layout: the tiles Fortnite's mode selector shows, in order. Modes that are on,
// plus modes the player chose to show locked (greyed out, can't be picked). One tile is the default; a tile can carry
// a NEW or LIMITED TIME badge. Save the World is a lobby button, not a tile. With no saved layout this is exactly
// the old list: the modes that are on, in lobby order, the first one default, no badges.
// Each tile sits in a row (rows:{mode:0|1|2}, top row when missing); the lobby lists the rows top to bottom.
// layout[build] = {order:[modes], default:mode, badges:{mode:'new'|'limited'}, locked:[modes], rows:{mode:row}}.
export function lobbyTiles(build,{builds=saved(),layouts=savedLayouts(),env=process.env,live=liveEventFor(build)}={}){
 const lower=v=>String(v||'').toLowerCase();
 const available=availableModes(build).filter(m=>MODES[m].playlist);
 const enabled=enabledModes(build,{builds,env,live}).filter(m=>MODES[m].playlist);
 // Live event: the event's one tile, no locked tiles.
 if(live)return enabled.map(m=>({mode:m,playlist:tilePlaylist(build,m),enabled:true,isDefault:true,row:0,badge:'limited'}));
 const layout=layouts&&typeof layouts[build]==='object'&&layouts[build]?layouts[build]:{};
 const locked=new Set((Array.isArray(layout.locked)?layout.locked:[]).map(lower).filter(m=>available.includes(m)&&!enabled.includes(m)));
 const order=Array.isArray(layout.order)?layout.order.map(lower):[];
 const rank=m=>{const i=order.indexOf(m);return i<0?order.length+ORDER.indexOf(m):i;};
 const maxRow=Math.max(1,lobbyRowCount(build))-1;
 const rows={};
 if(layout.rows&&typeof layout.rows==='object')for(const [m,r] of Object.entries(layout.rows))rows[lower(m)]=r;
 const rowOf=m=>{const r=Number(rows[m]);return Number.isInteger(r)&&r>0?Math.min(r,maxRow):0;};
 const shown=available.filter(m=>enabled.includes(m)||locked.has(m)).sort((a,b)=>rowOf(a)-rowOf(b)||rank(a)-rank(b));
 const wanted=lower(layout.default);
 const fallback=shown.find(m=>enabled.includes(m));
 const def=enabled.includes(wanted)?wanted:fallback;
 const badges=layout.badges&&typeof layout.badges==='object'?layout.badges:{};
 return shown.map(m=>({mode:m,playlist:tilePlaylist(build,m),enabled:enabled.includes(m),isDefault:m===def,row:rowOf(m),
  badge:['new','limited'].includes(lower(badges[m]))?lower(badges[m]):''}));
}
export const modeName = mode => ({solo:'Solo',duo:'Duos',squad:'Squads',arenasolo:'Arena',['50v50']:'50v50',playground:'Playground',creative:'Creative',stw:'Save the World',
 flyexplosives:'Fly Explosives',finalfight:'Final Fight',groundgame:'Ground Game',scoreroyale:'Score Royale'})[mode]||mode;
