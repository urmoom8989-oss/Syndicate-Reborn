// Chapter 2 map discovery. Chapter 2 hides each named location and landmark ("???" on the map, a grey minimap) until
// the player has visited it, and it keeps what a player found as two athena profile quests:
// quest_s11_discover_namedlocations and quest_s11_discover_landmarks (one completion_visit_location_<place> /
// completion_visit_landmark_<place> per place; every Chapter 2 season uses the Season 11 ones). Syndicate's profiles
// never had them, so every place stayed undiscovered. LawinServer's full athena profile (Runtime\backend\profiles)
// has both, claimed, with every place visited; every Chapter 2 QueryProfile copies them in, so the whole map starts
// discovered.
import {createRequire} from 'node:module';
const require=createRequire(import.meta.url);

export const DISCOVERY_QUESTS=['Quest:quest_s11_discover_namedlocations','Quest:quest_s11_discover_landmarks'];
let template=null;
function discoveryTemplate(){
 if(template)return template;
 const {lawinProfile}=require('./syndicateStwLawin.cjs');
 const items=lawinProfile('athena').items||{};
 template={};
 for(const id of DISCOVERY_QUESTS){
  const entry=Object.entries(items).find(([key,item])=>key===id||String(item?.templateId||'')===id);
  if(entry)template[id]=entry[1];
 }
 return template;
}

// Copies the two discovery quests into the profile (or tops up the places an older copy lacks). Returns how many
// quests changed. `source` is for tests.
export function ensureMapDiscovered(profile,source){
 if(!profile||typeof profile!=='object')return 0;
 let quests;
 try{quests=source||discoveryTemplate();}catch{return 0;}
 profile.items??={};
 let changed=0;
 for(const id of DISCOVERY_QUESTS){
  const from=quests[id];if(!from)continue;
  const key=Object.keys(profile.items).find(k=>k===id||String(profile.items[k]?.templateId||'')===id);
  if(!key){profile.items[id]=JSON.parse(JSON.stringify(from));changed++;continue;}
  const attrs=(profile.items[key].attributes??={});let more=false;
  for(const [name,value] of Object.entries(from.attributes||{})){
   if(!name.startsWith('completion_'))continue;
   if(!(Number(attrs[name])>=Number(value))){attrs[name]=value;more=true;}
  }
  if(attrs.quest_state!=='Claimed'){attrs.quest_state='Claimed';more=true;}
  if(more)changed++;
 }
 return changed;
}
