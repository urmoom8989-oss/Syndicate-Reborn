// Arena hype (points), in profiles.athena.stats.attributes.arena_hype. It is a season stat (syndicateSeasonState.js
// fields): every season keeps its own Hype and division, and a season the player has not played Arena in starts at
// Division 1, like the game did when a new season began.
export const arenaThresholds=Object.freeze([250,500,1000,1500,2500,4000,6000,12000,16000]);
const busFare=[0,0,0,2,3,4,5,10,10,10];
export function arenaDivision(hype){let d=1;for(const t of arenaThresholds)if((hype||0)>=t)d++;return d;}
export function arenaBusFare(division){return busFare[Math.min(Math.max(division,1),10)-1];}
export function arenaLeague(division){return division>=8?'Champion League':division>=5?'Contender League':'Open League';}
export function placementHype(place){
  if(!(place>0))return 0;
  let h=0;if(place<=25)h+=20;if(place<=15)h+=20;if(place<=5)h+=30;if(place===1)h+=60;return h;
}
// One match event's Hype. Kills give 20, the placement at the end gives placementHype. From Division 4 on, every
// match costs its bus fare (2 to 10 Hype), taken when the match's first event arrives (the game took it when the bus
// left), so leaving a match early still pays it; events from an older match server without a match id pay it at the
// end as before. Hype never drops below the division the match started in.
export function applyArenaHype(attr,event){
  if(!event||event.arena!==true)return null;
  const before=Math.max(0,Number(attr.arena_hype)||0);
  const division=arenaDivision(before);
  const floor=division>1?arenaThresholds[division-2]:0;
  const match=typeof event.match==='string'&&event.match?event.match:'';
  let delta=0,fare=0;
  if(match&&attr.arena_fare_match!==match){attr.arena_fare_match=match;fare=busFare[division-1];delta-=fare;}
  const endFare=match?0:busFare[division-1];
  if(event.kind==='kill')delta+=20;
  else if(event.kind==='win')delta+=placementHype(1)-endFare;
  else if(event.kind==='match'){
    if(Number(event.place)!==1)delta+=placementHype(Number(event.place))-endFare;
  }else if(!fare)return null;
  const after=Math.max(floor,before+delta);
  attr.arena_hype=after;
  return fare?{hype:after,delta:after-before,busFare:fare}:{hype:after,delta:after-before};
}
