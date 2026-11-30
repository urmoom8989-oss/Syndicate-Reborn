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
// The picture the STORE tab shows: the featured art of the bundle's first outfit (or other first item).
function displayAsset(p){
 const id=firstOf(p,'AthenaCharacter')||firstOf(p,'AthenaPickaxe')||firstOf(p,'AthenaGlider')||p.rewards[0].templateId.split(':')[1];
 return `/Game/Catalog/DisplayAssets/DA_Featured_${id}.DA_Featured_${id}`;
}
// The pack's items by name ("Wavebreaker, Dry Bag, Swell Striker"), for the STORE tab's details text.
const itemNames=p=>p.rewards.map(r=>{const id=(r.templateId.split(':')[1]||r.templateId);return names[id.toLowerCase()]||id.replace(/_/g,' ');});
const detailsText=p=>{const list=itemNames(p);return (p.description?p.description+' ':'')+'Includes: '+list.join(', ')+'.';};
export const bundleTitle=p=>String(p.title||p.id).replace(/\s*•\s*/g,' - ').split(' ').map(w=>w.length>1?w[0]+w.slice(1).toLowerCase():w).join(' ');

// The STORE tab's bundle storefront (real-money offers, like CurrencyStorefront). Null when no bundle is picked.
export function bundleStorefront(settings){
 const list=storeBundles(settings);
 if(!list.length)return null;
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
   title:bundleTitle(p),shortDescription:itemNames(p).join(', '),description:detailsText(p),
   displayAssetPath:displayAsset(p),
   itemGrants:p.rewards.map(r=>({templateId:r.templateId,quantity:r.quantity||1})),fulfillmentIds:[]
  };
 })};
}

// GET /catalog/api/shared/bulk/offers: the store entry of each bundle the game asks for.
export function bundleBulkOffers(ids){
 const out={},date='2017-01-01T00:00:00.000Z';
 for(const id of [].concat(ids||[])){
  const p=bundleFor(String(id));if(!p)continue;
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
