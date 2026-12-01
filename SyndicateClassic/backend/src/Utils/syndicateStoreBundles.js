// The game's STORE tab, chosen in the launcher (Settings > Item shop > STORE tab, Services/StoreSettings.cs), which
// writes Runtime/Server/store-settings.json:
//   {"version":1,"hiddenPacks":["13500"],"bundles":["frozen-legends","x-galaxy"]}
// hiddenPacks: V-Bucks packs (by V-Bucks amount) taken out of the STORE tab. bundles: packs from the pass shop
// (syndicatePassShop.js, kind 'pack') sold in the STORE tab, in this order. No file: every V-Bucks pack and no
// bundles, as before.
// A bundle is a real-money offer like the V-Bucks packs (storefront BRStarterKits, priced by bulk/offers and the
// price engine), paid with Syndicate Rewards on Syndicate's checkout page (Routes/syndicateCheckout.js); Place Order
// adds its items. Ids are Syndicate's own (app-SyndicateBundle-<id>), never Epic's.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import {fileURLToPath} from 'node:url';
import {catalog} from './syndicatePassShop.js';
const names=JSON.parse(fs.readFileSync(new URL('../local/syndicate-cosmetic-names.json',import.meta.url),'utf8'));

const file=fileURLToPath(new URL('../../../Runtime/Server/store-settings.json',import.meta.url));
let cache={at:0,mtime:-1,hiddenPacks:[],bundles:[]};
function load(){
 const now=Date.now();
 if(now-cache.at<2000)return cache;
 cache.at=now;
 try{
  const mtime=fs.statSync(file).mtimeMs;
  if(mtime!==cache.mtime){
   const json=JSON.parse(fs.readFileSync(file,'utf8'));
   cache.mtime=mtime;
   cache.hiddenPacks=Array.isArray(json?.hiddenPacks)?json.hiddenPacks.map(String):[];
   cache.bundles=Array.isArray(json?.bundles)?json.bundles.map(String):[];
  }
 }catch{cache.mtime=-1;cache.hiddenPacks=[];cache.bundles=[];}
 return cache;
}
export const hiddenVbucksPacks=()=>load().hiddenPacks;

// Every pack the STORE tab can sell, and the ones the launcher picked (settings for tests).
export const allBundles=()=>catalog.filter(p=>p.kind==='pack'&&Array.isArray(p.rewards)&&p.rewards.length);
export function storeBundles(settings=load()){
 const byId=new Map(allBundles().map(p=>[p.id,p]));
 return [...new Set(settings.bundles||[])].map(id=>byId.get(id)).filter(Boolean);
}
// Price in cents: the pack's V-Bucks price as dollars, like the V-Bucks packs (1,000 V-Bucks is $9.99).
export const bundleCents=p=>Math.max(99,(Number(p?.price)||0)-1);
export const bundleAppStoreId=p=>'app-SyndicateBundle-'+p.id;
const offerIdFor=p=>crypto.createHash('md5').update('syndicate-bundle-'+p.id).digest('hex').toUpperCase();
// A bundle by its appStoreId or offer id (any pack, so a checkout opened before the launcher changed still works).
export function bundleFor(id){
 if(typeof id!=='string'||!id)return null;
 const m=/app-SyndicateBundle-([a-z0-9-]+)/i.exec(id);
 if(m)return allBundles().find(p=>p.id===m[1].toLowerCase())||null;
 return allBundles().find(p=>offerIdFor(p)===id.toUpperCase())||null;
}
const firstOf=(p,type)=>p.rewards.map(r=>r.templateId).find(t=>t.startsWith(type+':'))?.split(':')[1];
// The store display assets a build has (DA_ name -> path), exported by its match server
// (Runtime/Server/cosmetics/display-assets-season-N.txt, "name path" lines). Empty until a match has run on the build.
const SEASON_OF_BUILD={'1.11':2,'2.5':2,'3.5.1':3,'4.5':4,'5.10':5,'6.20':6,'7.40':7,'8.50':8,'9.40':9,'10.31':10,'10.40':10,'11.00':11,'12.50':12,'13.40':13};
const assetCache=new Map();
export function displayAssetsFor(build,dir=fileURLToPath(new URL('../../../Runtime/Server/cosmetics/',import.meta.url))){
 const season=SEASON_OF_BUILD[String(build||'')];if(!season)return new Map();
 const file=path.join(dir,'display-assets-season-'+season+'.txt');
 let stamp=0;try{stamp=fs.statSync(file).mtimeMs;}catch{return new Map();}
 const hit=assetCache.get(file);if(hit?.stamp===stamp)return hit.map;
 const map=new Map();
 try{for(const line of fs.readFileSync(file,'utf8').split(/\r?\n/)){const [name,asset]=line.trim().split(/\s+/);if(/^DA_\w+$/.test(name||'')&&/^\/Game\/[\w/.-]+$/.test(asset||''))map.set(name,asset);}}catch{}
 assetCache.set(file,{stamp,map});
 return map;
}
// The cosmetics a build has (Runtime/Server/cosmetics/season-N.json from its match server, lower case), or null
// before its first match.
const itemCache=new Map();
export function buildItemsFor(build,dir=fileURLToPath(new URL('../../../Runtime/Server/cosmetics/',import.meta.url))){
 const season=SEASON_OF_BUILD[String(build||'')];if(!season)return null;
 const file=path.join(dir,'season-'+season+'.json');
 let stamp=0;try{stamp=fs.statSync(file).mtimeMs;}catch{return null;}
 const hit=itemCache.get(file);if(hit?.stamp===stamp)return hit.items;
 let items=null;
 try{const d=JSON.parse(fs.readFileSync(file,'utf8'));items=new Set((d.items||[]).filter(i=>typeof i==='string').map(i=>i.toLowerCase()));}catch{}
 itemCache.set(file,{stamp,items});
 return items;
}
// The pack as a build sells it: only the items the build has (none of them: not sold there). Without an export
// yet, the whole pack.
export function packForBuild(p,items){
 if(!items)return p;
 const rewards=p.rewards.filter(r=>/^Currency:/i.test(r.templateId)||items.has(String(r.templateId).toLowerCase()));
 if(!rewards.some(r=>!/^Currency:/i.test(r.templateId)))return null;
 return rewards.length===p.rewards.length?p:{...p,rewards};
}
const squash=t=>String(t||'').toLowerCase().replace(/[^a-z0-9]/g,'');
// An item's code name ("CID_513_Athena_Commando_M_CubePaintJonesy" -> "CubePaintJonesy").
const codeName=id=>String(id||'').replace(/^(CID|BID|Pickaxe_ID|Glider_ID|EID|Umbrella|Wrap|Trails_ID|LSID)_\d+_/i,'').replace(/^Athena_Commando_[MF]_/i,'');
// The code names a pack's own item shop bundle may be named after: what its outfits' names share at the start or the
// end (4 letters or more: "CubePaint", "Eclipse"), then each outfit's name.
const sharedStart=list=>{let shared=list[0]||'';for(const o of list.slice(1)){let i=0;while(i<shared.length&&i<o.length&&shared[i].toLowerCase()===o[i].toLowerCase())i++;shared=shared.slice(0,i);}return shared;};
const reversed=t=>[...t].reverse().join('');
export function bundleCodeNames(p){
 const outfits=(p?.rewards||[]).map(r=>String(r.templateId||'')).filter(t=>/^AthenaCharacter:/i.test(t)).map(t=>codeName(t.split(':')[1]));
 const out=[];
 if(outfits.length>1){
  const start=sharedStart(outfits),end=reversed(sharedStart(outfits.map(reversed)));
  for(const shared of [start,end])if(shared.replace(/_/g,'').length>=4&&!out.includes(shared))out.push(shared);
 }
 for(const o of outfits)if(o.length>=4&&!out.includes(o))out.push(o);
 return out;
}
// The picture the STORE tab shows. An item shop picture of an outfit (DA_Featured_<outfit>) is drawn small at the
// bottom of a STORE tab card, so the game's own picture of the pack comes first when the build has one (a display
// asset named after the pack, "Dark Reflections" -> DA_..._DarkReflections...); then the item shop picture of its
// first outfit (or other item) the build has; with no export yet, the first outfit's as before.
export function displayAsset(p,assets=new Map()){
 const key=squash(String(p.title||p.id).replace(/\b(pack|bundle|set)\b/gi,''));
 const names=[...assets.keys()];
 if(key.length>=4){
  // Not a later pack of the same name ("FrozenLegends2Bundle" for Frozen Legends).
  const named=names.filter(n=>{const at=squash(n).indexOf(key);return at>=0&&!/[0-9]/.test(squash(n)[at+key.length]||'');});
  const best=named.find(n=>/bundle|pack|starter/i.test(n))||named[0];
  if(best)return assets.get(best);
 }
 // The game's item shop bundle of the same items: Dark Reflections is CubePaintJonesy, CubePaintRedKnight and
 // CubePaintWildcard, and 13.40 has DA_Featured_CubePaintBundle. Tried with the outfits' shared code name, then each
 // outfit's own; the single-item picture below shows the art small at the bottom of a STORE tab card.
 const bundleNames=names.filter(n=>/bundle|pack/i.test(n)&&!/^DA_MtxPack/i.test(n));
 for(const code of bundleCodeNames(p)){
  const found=bundleNames.find(n=>squash(n).includes(squash(code)));
  if(found)return assets.get(found);
 }
 const ids=[firstOf(p,'AthenaCharacter'),firstOf(p,'AthenaPickaxe'),firstOf(p,'AthenaGlider'),...p.rewards.map(r=>r.templateId.split(':')[1])].filter(Boolean);
 for(const id of ids){const name='DA_Featured_'+id;const found=names.find(n=>n.toLowerCase()===name.toLowerCase());if(found)return assets.get(found);}
 // The build's list has no picture for this pack: a path it does not have left a black box on the card and the
 // purchase screen (9.40 has no DA_Featured_CID_513). Then the picture of any outfit the build has a picture for.
 if(assets.size){const any=names.find(n=>/^DA_Featured_CID_\d+_Athena_Commando_/i.test(n));if(any)return assets.get(any);}
 return `/Game/Catalog/DisplayAssets/DA_Featured_${ids[0]}.DA_Featured_${ids[0]}`;
}
// The pack's items by name ("Wavebreaker, Dry Bag, Swell Striker"), for the STORE tab's details text.
// The game's own pack text: a line about the pack, then "Includes the following:" and one line per item with its kind
// ("Iris Outfit", "Roundabout Back Bling", "Pop Axe Pickaxe", "600 V-Bucks").
const KINDS=[[/^AthenaCharacter:/i,'Outfit'],[/^AthenaBackpack:/i,'Back Bling'],[/^AthenaPickaxe:/i,'Pickaxe'],[/^AthenaGlider:/i,'Glider'],
 [/^AthenaDance:/i,'Emote'],[/^AthenaItemWrap:/i,'Wrap'],[/^AthenaSkyDiveContrail:/i,'Contrail'],[/^AthenaLoadingScreen:/i,'Loading Screen'],
 [/^AthenaMusicPack:/i,'Music'],[/^AthenaSpray:/i,'Spray'],[/^AthenaEmoji:/i,'Emoticon'],[/^AthenaToy:/i,'Toy'],[/^AthenaPet(Carrier)?:/i,'Pet'],[/^HomebaseBannerIcon:/i,'Banner']];
const kindOf=t=>(KINDS.find(([re])=>re.test(t))||[null,''])[1];
export function itemLines(p){
 return p.rewards.map(r=>{
  if(/^Currency:/i.test(r.templateId))return (Number(r.quantity)||0).toLocaleString('en-US')+' V-Bucks';
  const id=r.templateId.split(':')[1]||r.templateId,name=String(names[id.toLowerCase()]||id.replace(/_/g,' ')).replace(/\s+/g,' ').trim(),kind=kindOf(r.templateId);
  return kind&&!name.toLowerCase().endsWith(kind.toLowerCase())?name+' '+kind:name;
 });
}
// The pack's own first sentence, else a line like the game's ("Gear up with the Iris Pack."). Launcher-only notes
// (other seasons, what is or is not included) are left out: the list below says what is in it.
const packLine=p=>{const first=String(p.description||'').split(/(?<=\.)\s/)[0].trim();
 return first&&!/season|game files|^includes every|^exclusive outfit with/i.test(first)?first:'Gear up with the '+bundleTitle(p)+'.';};
export const detailsText=p=>packLine(p)+'\r\nIncludes the following:\r\n'+itemLines(p).map(l=>'\u2022 '+l).join('\r\n');
export const bundleTitle=p=>String(p.title||p.id).replace(/\s*•\s*/g,' - ').split(' ').map(w=>w.length>1?w[0]+w.slice(1).toLowerCase():w).join(' ');

// The STORE tab's bundle storefront (real-money offers, like CurrencyStorefront). Null when no bundle is picked.
export function bundleStorefront(settings,build=''){
 const items=buildItemsFor(build);
 const list=storeBundles(settings).map(p=>packForBuild(p,items)).filter(Boolean);
 if(!list.length)return null;
 const assets=displayAssetsFor(build);
 return {name:'BRStarterKits',catalogEntries:list.map((p,i)=>{
  const meta=[['SectionId','Featured'],['TileSize','Normal'],['BannerOverride','Bundle']];
  const outfit=p.rewards.find(r=>/^AthenaCharacter:/i.test(r.templateId));
  return {
   offerId:offerIdFor(p),devName:'[Syndicate] '+bundleTitle(p),offerType:'StaticPrice',
   prices:[{currencyType:'RealMoney',currencySubType:'',regularPrice:0,dynamicRegularPrice:-1,finalPrice:0,saleExpiration:'9999-12-31T23:59:59.999Z',basePrice:0}],
   categories:[],dailyLimit:-1,weeklyLimit:-1,monthlyLimit:-1,refundable:false,
   appStoreId:['',bundleAppStoreId(p),'','','','','','','','','',''],
   requirements:outfit?[{requirementType:'DenyOnItemOwnership',requiredId:outfit.templateId,minQuantity:1}]:[],
   metaInfo:meta.map(([key,value])=>({key,value})),meta:Object.fromEntries(meta),
   giftInfo:{bIsEnabled:false,forcedGiftBoxTemplateId:'',purchaseRequirements:[],giftRecordIds:[]},
   catalogGroup:'',catalogGroupPriority:0,sortPriority:100+list.length-i, // ahead of the V-Bucks packs (sort 1 to 4)
   
   // The details text lists the items (the game shows no item list of its own for a real-money pack).
   title:bundleTitle(p),shortDescription:packLine(p),description:detailsText(p),
   displayAssetPath:displayAsset(p,assets),
   itemGrants:p.rewards.map(r=>({templateId:r.templateId,quantity:r.quantity||1})),fulfillmentIds:[]
  };
 })};
}

// GET /catalog/api/shared/bulk/offers: the store entry of each bundle the game asks for.
export function bundleBulkOffers(ids,build=''){
 const out={},date='2017-01-01T00:00:00.000Z',items=buildItemsFor(build);
 for(const id of [].concat(ids||[])){
  const whole=bundleFor(String(id));if(!whole)continue;
  const p=packForBuild(whole,items)||whole;
  const appId=bundleAppStoreId(p),cents=bundleCents(p),title=bundleTitle(p);
  out[appId]={
   id:appId,title,description:detailsText(p),longDescription:detailsText(p),technicalDetails:'',
   keyImages:[],categories:[{path:'addons'},{path:'addons/durable'}],namespace:'fn',status:'ACTIVE',
   creationDate:date,lastModifiedDate:date,internalName:title,items:[{id:appId,namespace:'fn'}],
   customAttributes:{},developer:'Syndicate',developerId:'o-syndicate',eulaIds:[],endOfSupport:false,mainGameItem:null,
   releaseInfo:[{id:appId,appId,platform:['Windows'],dateAdded:date}],
   currencyCode:'USD',currentPrice:cents,price:cents,basePrice:cents,basePriceCurrencyCode:'USD',
   recurrence:'ONCE',freeDays:0,maxBillingCycles:0,seller:{id:'o-syndicate',name:'Syndicate'},
   viewableDate:date,effectiveDate:date,expiryDate:'9999-12-31T23:59:59.999Z',productSlug:'bundle-'+p.id,
   purchaseLimit:1,offerType:'DURABLE',tags:[],unsearchable:false,roleNamesToGrant:[]
  };
 }
 return out;
}
// The price engine's price for a line offer that is a bundle (cents), or 0.
export const bundlePriceFor=offerId=>{const p=bundleFor(String(offerId||''));return p?bundleCents(p):0;};

// What the checkout page and the launcher show of a bundle.
export function bundleView(p,names={}){
 return {id:p.id,appStoreId:bundleAppStoreId(p),title:bundleTitle(p),cents:bundleCents(p),vbucks:p.price,exclusive:!!p.exclusive,
  description:p.description||'',items:p.rewards.map(r=>{const id=r.templateId.split(':')[1]||r.templateId;return names[id.toLowerCase()]||id.replace(/_/g,' ');})};
}

// One Place Order per checkout page (nonce).
const usedNonces=new Map();
export function takeNonce(nonce){
 if(typeof nonce!=='string'||nonce.length<8||nonce.length>80)throw Error('This checkout expired. Open it again from the STORE tab.');
 for(const [k,at] of usedNonces)if(Date.now()-at>24*3600e3)usedNonces.delete(k);
 if(usedNonces.has(nonce))throw Error('This purchase was already completed.');
 usedNonces.set(nonce,Date.now());
}
export const releaseNonce=nonce=>usedNonces.delete(nonce);
