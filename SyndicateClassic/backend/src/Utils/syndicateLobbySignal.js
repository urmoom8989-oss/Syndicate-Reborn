// Tells SyndicateClient.dll that the player on this PC is past sign-in and in the lobby. The game asks for its athena
// profile (QueryProfile / ClientQuestLogin) only after sign-in; until then the lobby map is already loaded and its top
// bar already exists, so the client cannot tell sign-in from the lobby on its own. Creating the console (or renaming
// playlists) during sign-in left Seasons 4 to X on an empty "Text Block" screen with no game mode screen.
// The client compares this file's time with its own start (SyndicateClient.cpp SignedInLobby).
import fs from 'node:fs';
import path from 'node:path';
import {isLoopback} from './syndicateVbucksStore.js';

let last=0;
export function noteLobbySignedIn(ip,{now=Date.now(),base=process.env.LOCALAPPDATA}={}){
 if(!isLoopback(ip)||!base||now-last<2000)return false;
 last=now;
 try{const dir=path.join(base,'ProjectTilted');fs.mkdirSync(dir,{recursive:true});fs.writeFileSync(path.join(dir,'lobby-signed-in.txt'),new Date(now).toISOString()+'\n');return true;}
 catch{return false;}
}
