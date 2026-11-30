const fs=require('fs'),path=require('path'),crypto=require('crypto');
const runtime=path.resolve(__dirname,'../../Runtime/Server');
// Fortnite 4.00 sends PlaylistId numbers; newer clients send asset names.
const modes={'2':'solo','9':'squad','10':'duo',playlist_defaultsolo:'solo',
 // Chapter 2 entrance (11.00 Apollo intro): the game's own intro playlists start the intro match (mode 'intro').
 playlist_intro_apollo_newplayer:'intro',playlist_intro_apollo_pastplayer:'intro',playlist_intro_apollo_currentplayer:'intro',playlist_intro_apollo_05h95b:'intro',playlist_intro_apollo_20h80b:'intro',playlist_intro_apollo_30h70b:'intro',playlist_intro_apollo_40h60b:'intro',
 playlist_defaultduo:'duo',playlist_defaultsquad:'squad',playlist_50v50:'50v50',playlist_playground:'playground',playlist_showdownalt_solo:'arenasolo',playlist_playgroundv2:'creative',
 // Limited-time modes (Settings > Game modes); the match server runs them by playlist name.
 playlist_ashton_sm:'gauntlet',playlist_solidgold_solo:'solidgold',playlist_blitz_solo:'blitz',playlist_snipers_solo:'snipers',playlist_close_solo:'close',playlist_highexplosives_squads:'highexplosives',playlist_disco_32:'disco',playlist_respawn_24:'teamrumble',playlist_barrier_16:'foodfight',playlist_fill_solo:'floorislava',playlist_showdownalt_duos:'arenaduos',
 playlist_flyexplosives_squads:'flyexplosives',playlist_final_20:'finalfight',playlist_ground_solo:'groundgame',playlist_score_solo:'scoreroyale',
 // Remade modes on Seasons 4 and 5: the playlists their lobby tiles borrow (STAND_IN in src/Utils/syndicateSeasonModes.js).
 playlist_highexplosives_solo:'snipers',playlist_fortnite_b_solo:'snipers',playlist_taxes_solo:'solidgold',playlist_comp_solo:'solidgold',
 playlist_flyexplosives_solo:'blitz',playlist_flyexplosives_duos:'close'};
// The same table by build: the playlist a remade mode's session names on Seasons 4 and 5, so the client gets back
// the playlist it queued with (one its files have).
const standIn={'4.5':{snipers:'Playlist_HighExplosives_Solo',solidgold:'Playlist_Taxes_Solo',blitz:'Playlist_FlyExplosives_Solo',close:'Playlist_FlyExplosives_Duos'},
 '5.10':{snipers:'Playlist_Fortnite_B_Solo',solidgold:'Playlist_Comp_Solo',blitz:'Playlist_FlyExplosives_Solo',close:'Playlist_FlyExplosives_Duos'}};
const playlistNames={intro:'Playlist_Intro_Apollo_NewPlayer',solo:'Playlist_DefaultSolo',duo:'Playlist_DefaultDuo',squad:'Playlist_DefaultSquad','50v50':'Playlist_50v50',playground:'Playlist_Playground',arenasolo:'Playlist_ShowdownAlt_Solo',creative:'Playlist_PlaygroundV2',gauntlet:'Playlist_Ashton_Sm',solidgold:'Playlist_SolidGold_Solo',blitz:'Playlist_Blitz_Solo',snipers:'Playlist_Snipers_Solo',close:'Playlist_Close_Solo',highexplosives:'Playlist_HighExplosives_Squads',disco:'Playlist_Disco_32',teamrumble:'Playlist_Respawn_24',foodfight:'Playlist_Barrier_16',floorislava:'Playlist_Fill_Solo',arenaduos:'Playlist_ShowdownAlt_Duos',flyexplosives:'Playlist_FlyExplosives_Squads',finalfight:'Playlist_Final_20',groundgame:'Playlist_Ground_Solo',scoreroyale:'Playlist_Score_Solo'};
const read=(file)=>{try{return JSON.parse(fs.readFileSync(file,'utf8'));}catch{return null;}};
function write(file,value){fs.mkdirSync(path.dirname(file),{recursive:true});const temp=file+'.'+crypto.randomUUID()+'.tmp';fs.writeFileSync(temp,JSON.stringify(value));fs.renameSync(temp,file);}
// Creative is experimental and off unless it is turned on for the build in the launcher (Settings > Game modes writes
// season-modes.json; src/Utils/syndicateSeasonModes.js). Without a saved choice the Dev Kit keeps it on 11.00 as before.
function creativeOn(build,dir=runtime){const saved=read(path.join(dir,'season-modes.json'))?.builds?.[build];if(Array.isArray(saved))return saved.map(m=>String(m).toLowerCase()).includes('creative');return process.env.TILTED_DEVKIT==='1'&&build==='11.00';}
function playlistMode(bucket){const parts=typeof bucket==='string'?bucket.split(':'):[];if(parts.length!==4||!modes[parts[3].toLowerCase()])throw Error('Choose Solo, Duos, Squads, Arena or Creative in Fortnite. This playlist is not supported.');return modes[parts[3].toLowerCase()];}
function selectedBuild(dir=runtime){return read(path.join(dir,'active-build.json'))?.Build || '4.5';}
function requireBuild(build,dir=runtime){const allowed=['1.7.2','1.8.2','1.8','1.11','2.5','3.5.1','4.5','5.10','6.20','7.40','8.50','9.40','10.31','10.40','11.00','12.50','13.40'];if(process.env.TILTED_DEVKIT==='1')allowed.push('19.00');if(!allowed.includes(build)||build!==selectedBuild(dir))throw Error('Host and player must select the same Fortnite version.');return build;}
function hostStatus(dir=runtime,now=Date.now()){
 try {
 const state=read(path.join(dir,'server.json')),live=read(path.join(dir,'occupancy.json'));
 if(!state||!live||state.Pid!==live.Pid)return null;
 const modified=fs.statSync(path.join(dir,'occupancy.json')).mtimeMs;
 const started=Number(state.Started)/10000-62135596800000;
 if(modified+1<started||now-modified>4000||!Number.isInteger(live.Connected)||live.Connected<0)return null;
 try{process.kill(state.Pid,0);}catch{return null;}
 return {...live,Mode:state.Mode,Build:state.Build||'4.5'};
 }catch{return null;}
}
// Fast queue: the launcher can run the live match server on 7778 while the next one loads on 7777 (or the other
// way round). server.json says which port the live server has; anything else means the usual 7777.
function hostPort(dir=runtime){const p=Number(read(path.join(dir,'server.json'))?.Port);return Number.isInteger(p)&&p>=7777&&p<=7799?p:null;}
function ticketPath(id,dir=runtime){if(!/^[a-f0-9]{32}$/.test(id||''))throw Error('Invalid matchmaking ticket');return path.join(dir,'playlist-tickets',id+'.json');}
function readTicket(id,dir=runtime){try{const t=read(ticketPath(id,dir));return t&&t.expires>Date.now()?t:null;}catch{return null;}}
function reserve(mode,accountId,dir=runtime,now=Date.now(),build=selectedBuild(dir)){
 requireBuild(build,dir);
 if(!playlistNames[mode])throw Error('Unsupported playlist');
 // 50v50, Playground and the limited-time modes: the seasons that have them are in src/Utils/syndicateSeasonModes.js,
 // which the matchmaking route checks (modeEnabled) before it gets here.
 if(mode==='intro' && build!=='11.00')throw Error('The Chapter 2 entrance needs Fortnite 11.00.');
 if(mode.startsWith('arena') && !['8.50','9.40','10.31','10.40','11.00','12.50','13.40'].includes(build))throw Error('Arena is available in Season 8 and later.');
 // Creative is off by default: the island never loads on UE4 (LoadPlayset faults; see project doc
 // creative-7.40-2026-10-27). It can be turned on per season in the launcher to experiment - expect empty sea /
 // no island until the playset-streaming blocker is solved.
 if(mode==='creative' && !creativeOn(build,dir))throw Error('Creative is turned off for this season. Turn it on in the Syndicate launcher: Settings > Game modes.');
 const live=hostStatus(dir,now),requestFile=path.join(dir,'playlist-request.json');
 let request=read(requestFile);const ticketsDir=path.join(dir,'playlist-tickets');fs.mkdirSync(ticketsDir,{recursive:true});
 let pending=false;
 // Fortnite sends two ticket requests at once when matchmaking starts (one it then cancels).
 // Both must get the same ticket: otherwise the later request cancels the ticket the game
 // actually waits on and the player stays "Queued" forever.
 for(const file of fs.readdirSync(ticketsDir).filter(f=>/^[a-f0-9]{32}\.json$/.test(f))){const t=read(path.join(ticketsDir,file));
  if(t&&t.accountId===accountId&&!t.assignedPid&&!t.host&&t.mode===mode&&(t.build||'4.5')===build&&t.reservedUntil>now&&t.expires>now&&now-(t.expires-900000)<15000&&t.requestId===request?.Id)return {...t,reused:true};}
 for(const file of fs.readdirSync(ticketsDir).filter(f=>/^[a-f0-9]{32}\.json$/.test(f))){const t=read(path.join(ticketsDir,file));if(!t||t.expires<=now){fs.unlinkSync(path.join(ticketsDir,file));continue;}if(t.accountId===accountId && !t.assignedPid && t.reservedUntil>now){t.reservedUntil=0;write(path.join(ticketsDir,file),t);continue;}// Only someone else still waiting to join counts as "being prepared": a ticket that already joined its match
  // (assignedPid; kept reserved 90 s so party members can follow) or the asking player's own ticket must not
  // block a new playlist. Before, dying within 90 s of joining Solo made Duos/Squads fail with this error.
  if(t.requestId===request?.Id&&t.reservedUntil>now&&(t.build||'4.5')===build&&!t.assignedPid&&t.accountId!==accountId)pending=true;}
 if(live&&live.Connected>0&&(live.Mode!==mode||live.Build!==build||!live.Accepting))throw Error('This host already has a match with players. Wait for it to finish before starting another playlist.');
 if(live&&live.Mode===mode&&!live.Accepting&&live.Connected>0)throw Error('This match has already started.');
 if(request&&(request.Mode!==mode||(request.Build||'4.5')!==build)&&pending)throw Error('Another playlist is being prepared for players. Cancel that search or wait for their match.');
 if(!request||request.Mode!==mode||(request.Build||'4.5')!==build||request.Expires<=now||!pending||read(path.join(dir,'playlist-error.json'))?.Id===request.Id){request={Id:crypto.randomUUID(),Mode:mode,Build:build,Expires:now+600000};}
 else request.Expires=now+600000;
 write(requestFile,request);
 const id=crypto.randomBytes(16).toString('hex');const t={id,mode,build,accountId,requestId:request.Id,expires:now+900000,reservedUntil:now+600000};write(ticketPath(id,dir),t);return t;
}
// Lobby pre-switch. A match server runs one playlist, so picking Duos or Squads used to restart it only when the
// player pressed Ready, and they waited the whole server start in the queue. The lobby tells the backend the
// captain's playlist as soon as it is picked (party meta, Routes/party.js); this asks the launcher for that
// playlist right then, so the server is ready (or nearly) by the time Ready is pressed. It never touches a
// server with players in it or a playlist someone else is waiting for, and reserve() works exactly as before.
function prewarm(mode,dir=runtime,now=Date.now()){return prewarmWhy(mode,dir,now)===null;}
// Like prewarm; returns null when the launcher was asked for the playlist, else why not (for the backend log).
function prewarmWhy(mode,dir=runtime,now=Date.now()){
 if(!playlistNames[mode]||mode==='intro')return 'not a playlist the launcher starts';
 const build=selectedBuild(dir);
 // Creative (when turned on for this season): Season X joins its local server straight from the lobby, so the
 // server has to be switched here or Ready lands in the Solo match that was already running.
 if(mode==='creative'&&!creativeOn(build,dir))return 'Creative is off for '+build;
 if(mode.startsWith('arena')&&!['8.50','9.40','10.31','10.40','11.00','12.50','13.40'].includes(build))return 'no Arena on '+build;
 const live=hostStatus(dir,now);
 if(live&&live.Connected>0)return 'the server has players';
 if(live&&live.Mode===mode&&live.Build===build)return 'already running';
 // A server for this playlist is already starting (no occupancy yet).
 const state=read(path.join(dir,'server.json'));
 if(!live&&state&&state.Mode===mode&&(state.Build||'4.5')===build){try{process.kill(state.Pid,0);return 'already starting';}catch{}}
 const requestFile=path.join(dir,'playlist-request.json'),request=read(requestFile);
 if(request&&request.Mode===mode&&(request.Build||'4.5')===build&&request.Expires>now)return 'already asked for';
 const ticketsDir=path.join(dir,'playlist-tickets');
 try{for(const file of fs.readdirSync(ticketsDir).filter(f=>/^[a-f0-9]{32}\.json$/.test(f))){const t=read(path.join(ticketsDir,file));
  if(t&&t.expires>now&&t.reservedUntil>now&&!t.assignedPid&&!t.host)return 'a player is waiting for another match';}}catch{}
 write(requestFile,{Id:crypto.randomUUID(),Mode:mode,Build:build,Expires:now+600000,Prewarm:true});
 return null;
}
function modeFromName(name){const m=typeof name==='string'?name.match(/Playlist_[A-Za-z0-9_]+/):null;return m?modes[m[0].toLowerCase()]||null:null;}
function ready(id,dir=runtime){const t=readTicket(id,dir),r=read(path.join(dir,'playlist-request.json'));if(!t||t.reservedUntil<=Date.now()||t.requestId!==r?.Id)return false;const live=hostStatus(dir);return !!live&&live.Mode===t.mode&&live.Build===(t.build||'4.5')&&selectedBuild(dir)===(t.build||'4.5')&&(!t.assignedPid||t.assignedPid===live.Pid)&&live.Accepting&&require('./readiness.cjs').isReady(dir);}
function reserveRemote(mode,accountId,host,remoteTicket,dir=runtime,build=selectedBuild(dir)){
 if(!playlistNames[mode]||!/^(?:\d{1,3}\.){3}\d{1,3}$/.test(host)||!/^[a-f0-9]{32}$/.test(remoteTicket))throw Error('Invalid remote playlist response');
 const id=remoteTicket,t={id,mode,build,accountId,host,remoteTicket,expires:Date.now()+600000,reservedUntil:Date.now()+300000};write(ticketPath(id,dir),t);return t;
}
async function ticketReady(id,dir=runtime){const t=readTicket(id,dir);if(!t)return false;if(!t.host)return ready(id,dir);try{const r=await fetch('http://'+t.host+':3552/playlist/status/'+t.remoteTicket,{signal:AbortSignal.timeout(3000)});const s=await r.json();return r.ok&&s.ready&&s.mode===t.mode&&(s.build||'4.5')===(t.build||'4.5');}catch{return false;}}
async function releaseTicket(id,played,dir=runtime){const t=readTicket(id,dir);if(t?.host)try{await fetch('http://'+t.host+':3552/playlist/release/'+t.remoteTicket,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({played}),signal:AbortSignal.timeout(3000)});}catch{}release(id,played,dir);}
function release(id,played,dir=runtime){const t=readTicket(id,dir);if(!t)return;t.reservedUntil=played?Date.now()+90000:0;if(played)t.assignedPid=hostStatus(dir)?.Pid;write(ticketPath(id,dir),t);}
// The wait shown in the game's queue (estimatedWaitSec): how long the match server for this ticket still needs to
// load. Learned per build from how long servers took to become joinable after they started (host-start-times.json,
// the last 5 starts); before any start was seen, 45 seconds. 0 once the server for the ticket is up.
const START_TIMES='host-start-times.json';
function startTimes(dir){const v=read(path.join(dir,START_TIMES));return v&&typeof v==='object'&&!Array.isArray(v)?v:{};}
function typicalStart(build,dir=runtime){const list=startTimes(dir)[build];return Array.isArray(list)&&list.length?list.reduce((a,b)=>a+b,0)/list.length:45;}
function serverStarted(state){const ms=Number(state?.Started)/10000-62135596800000;return Number.isFinite(ms)?ms:null;}
// Called when a waiting ticket's server became joinable: remembers how long that server took from its start.
function noteServerReady(build,dir=runtime,now=Date.now()){
 const state=read(path.join(dir,'server.json'));if(!state||(state.Build||'4.5')!==build)return;
 const started=serverStarted(state);if(started===null)return;const secs=(now-started)/1000;if(!(secs>3&&secs<900))return;
 const all=startTimes(dir);all[build]=(Array.isArray(all[build])?all[build]:[]).concat(Math.round(secs)).slice(-5);
 try{write(path.join(dir,START_TIMES),all);}catch{}
}
function estimateWait(id,dir=runtime,now=Date.now()){
 const t=readTicket(id,dir);if(!t)return 0;const build=t.build||'4.5',typical=typicalStart(build,dir);
 if(!t.host){
  const live=hostStatus(dir,now);if(live&&live.Mode===t.mode&&live.Build===build)return 0;
  const state=read(path.join(dir,'server.json'));
  if(state&&state.Mode===t.mode&&(state.Build||'4.5')===build){
   let alive=false;try{process.kill(state.Pid,0);alive=true;}catch{}
   const started=serverStarted(state);if(alive&&started!==null)return Math.max(3,Math.round(typical-(now-started)/1000));
  }
 }
 // The server for this playlist has not started yet (a running one for another playlist stops first).
 return Math.round(typical+5);
}
// Season X has no fast queue: Ready keeps you in the queue for 3 to 20 seconds (at random) even when the match server
// is already up, as the real queue did, and the queue's wait shows one number that does not jump around. Other builds
// join the moment their server is ready.
const NORMAL_QUEUE=new Set(['10.40','10.31']);
function queueDelay(build,random=Math.random){return NORMAL_QUEUE.has(String(build||''))?3000+Math.floor(random()*17001):0;}
function ticketError(id,dir=runtime){const t=readTicket(id,dir),e=read(path.join(dir,'playlist-error.json'));return t && e?.Id===t.requestId?e.Message:null;}
function sessionPlaylistName(mode,build){return standIn[build]?.[mode]||playlistNames[mode];}
module.exports={sessionPlaylistName,prewarmWhy,queueDelay,estimateWait,noteServerReady,typicalStart,hostPort,prewarm,modeFromName,selectedBuild,requireBuild,ticketError,reserveRemote,ticketReady,releaseTicket,runtime,read,write,playlistMode,playlistNames,hostStatus,reserve,readTicket,ticketPath,ready,release};
