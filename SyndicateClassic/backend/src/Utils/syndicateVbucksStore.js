// The V-Bucks packs in the game's own STORE tab, every season. They are real-money offers like Epic's
// (CurrencyStorefront, with prices from the catalog and price engine services below), paid with Syndicate Rewards,
// the money players earn in matches (syndicateRewardWallet.js), never real money: buying one makes the game open
// its checkout browser, which SyndicateClient.dll points at Syndicate's checkout page (Routes/syndicateCheckout.js).
// Nothing can be typed there; Place Order takes the pack's price from the rewards and adds the V-Bucks.
// The ids are Syndicate's own, never Epic's, so a checkout that was not redirected can never show (or charge) a
// real Epic product.
import crypto from 'node:crypto';
import {ensureSharedWallet,walletId} from './syndicateShopWallet.js';
import {withAccountLock} from './syndicateAccountLock.js';
import {rewardBalance,spendReward,formatDollars} from './syndicateRewardWallet.js';

const hexId=key=>crypto.createHash('md5').update('syndicate-vbucks-'+key).digest('hex').toUpperCase();
// The Chapter 1 packs and their US prices. Seasons 1 to 6 sold a 7,500 pack (6,000 + 1,500) where later seasons sell
// the 5,000 pack (4,000 + 1,000); their game files only have the 7,500 pack's picture (DA_MtxPack7500), so the third
// pack follows the season (packsForBuild). Any pack can be looked up (packFor), whichever season is asking.
const pack=p=>Object.freeze({...p,appStoreId:'app-SyndicateVbucks'+p.quantity,offerId:hexId(p.quantity)});
const SMALL=pack({quantity:1000,bonus:0,cents:999,devName:'Small Currency Pack',icon:'XSmall',sort:4});
const MEDIUM=pack({quantity:2800,bonus:300,cents:2499,devName:'Medium Currency Pack',icon:'Small',sort:3,banner:'12PercentExtra'});
const INTERMEDIATE=pack({quantity:5000,bonus:1000,cents:3999,devName:'Intermediate Currency Pack',icon:'Medium',sort:2,banner:'25PercentExtra'});
const LARGE=pack({quantity:7500,bonus:1500,cents:5999,devName:'Large Currency Pack',icon:'Large',sort:2,banner:'25PercentExtra'});
const JUMBO=pack({quantity:13500,bonus:3500,cents:9999,devName:'Jumbo Currency Pack',icon:'XLarge',sort:1,banner:'35PercentExtra'});
export const VBUCKS_PACKS=Object.freeze([SMALL,MEDIUM,INTERMEDIATE,JUMBO]);          // Season 7 and later
export const LEGACY_VBUCKS_PACKS=Object.freeze([SMALL,MEDIUM,LARGE,JUMBO]);          // Seasons 1 to 6
const ALL_PACKS=[SMALL,MEDIUM,INTERMEDIATE,LARGE,JUMBO];
// The packs a game build sells: build as clientBuild() gives it ('3.5.1', '10.40', ...).
export const packsForBuild=build=>{const season=parseInt(String(build||''),10);return season>0&&season<7?LEGACY_VBUCKS_PACKS:VBUCKS_PACKS;};
// The set a pack belongs to (for the checkout page's pack list).
export const packsWith=p=>p&&LEGACY_VBUCKS_PACKS.includes(p)&&!VBUCKS_PACKS.includes(p)?LEGACY_VBUCKS_PACKS:VBUCKS_PACKS;
const byAppStoreId=new Map(ALL_PACKS.map(p=>[p.appStoreId.toLowerCase(),p]));
export const packFor=id=>typeof id==='string'?byAppStoreId.get(id.toLowerCase())||ALL_PACKS.find(p=>p.offerId===id.toUpperCase())||null:null;
export const formatVbucks=n=>Number(n).toLocaleString('en-US');
export const formatPrice=cents=>'$'+(cents/100).toFixed(2);
export const packTitle=p=>p.bonus?`${formatVbucks(p.quantity-p.bonus)} (+${formatVbucks(p.bonus)} Bonus!)`:`${formatVbucks(p.quantity)} V-Bucks`;

// The STORE tab's V-Bucks storefront. appStoreId[1] is the Epic purchasing service's id (EAppStore order), the
// one the game prices through bulk/offers and the price engine. hidden: packs (V-Bucks amounts) the launcher took
// out of the STORE tab (syndicateStoreBundles.js hiddenVbucksPacks).
export function vbucksStorefront(build,hidden=[]){
 const off=new Set([].concat(hidden||[]).map(String));
 return {name:'CurrencyStorefront',catalogEntries:packsForBuild(build).filter(p=>!off.has(String(p.quantity))).map(p=>{
  const meta=[['MtxQuantity',String(p.quantity)],['MtxBonus',String(p.bonus)],['IconSize',p.icon],...(p.banner?[['BannerOverride',p.banner]]:[]),['CurrencyAnalyticsName','MtxPack'+p.quantity]];
  return {
   offerId:p.offerId,devName:p.devName,offerType:'StaticPrice',
   prices:[{currencyType:'RealMoney',currencySubType:'',regularPrice:0,dynamicRegularPrice:-1,finalPrice:0,saleExpiration:'9999-12-31T23:59:59.999Z',basePrice:0}],
   categories:[],dailyLimit:-1,weeklyLimit:-1,monthlyLimit:-1,refundable:false,
   appStoreId:['',p.appStoreId,'','','','','','','','','',''],
   requirements:[],metaInfo:meta.map(([key,value])=>({key,value})),meta:Object.fromEntries(meta),
   giftInfo:{bIsEnabled:false,forcedGiftBoxTemplateId:'',purchaseRequirements:[],giftRecordIds:[]},
   catalogGroup:'',catalogGroupPriority:0,sortPriority:p.sort,
   title:packTitle(p),shortDescription:'',
   description:`Buy ${formatVbucks(p.quantity)} Fortnite V-Bucks that can be spent in Battle Royale and Save the World.`,
   displayAssetPath:`/Game/Catalog/DisplayAssets/DA_MtxPack${p.quantity}.DA_MtxPack${p.quantity}`,
   itemGrants:[],fulfillmentIds:[]
  };
 })};
}

// GET /catalog/api/shared/bulk/offers?id=...: the store entries the game looks up by appStoreId.
export function vbucksBulkOffers(ids){
 const out={},date='2017-01-01T00:00:00.000Z';
 for(const id of [].concat(ids||[])){
  const p=packFor(String(id));if(!p)continue;
  out[p.appStoreId]={
   id:p.appStoreId,title:packTitle(p),description:`${formatVbucks(p.quantity)} V-Bucks`,longDescription:`${formatVbucks(p.quantity)} V-Bucks`,technicalDetails:'',
   keyImages:[],categories:[{path:'addons'},{path:'addons/durable'}],namespace:'fn',status:'ACTIVE',
   creationDate:date,lastModifiedDate:date,internalName:packTitle(p),items:[{id:p.appStoreId,namespace:'fn'}],
   customAttributes:{},developer:'Syndicate',developerId:'o-syndicate',eulaIds:[],endOfSupport:false,mainGameItem:null,
   releaseInfo:[{id:p.appStoreId,appId:p.appStoreId,platform:['Windows'],dateAdded:date}],
   currencyCode:'USD',currentPrice:p.cents,price:p.cents,basePrice:p.cents,basePriceCurrencyCode:'USD',
   recurrence:'ONCE',freeDays:0,maxBillingCycles:0,seller:{id:'o-syndicate',name:'Syndicate'},
   viewableDate:date,effectiveDate:date,expiryDate:'9999-12-31T23:59:59.999Z',productSlug:'vbucks-'+p.quantity,
   purchaseLimit:-1,offerType:'CONSUMABLE',tags:[],unsearchable:false,roleNamesToGrant:[]
  };
 }
 return out;
}

// The game reads a line offer's price as {currencyCode, unitPrice, originalUnitPrice, discount} (cents; read from Season
// X's price engine client). Without unitPrice it shows the pack as -0.01. The other fields are the newer service's names.
const money=(amount,quantity=1)=>({currencyCode:'USD',unitPrice:Math.round(amount/quantity),originalUnitPrice:Math.round(amount/quantity),discount:0,
 currencySymbolPlacement:'LEFT',originalPrice:amount,discountPrice:amount,
 basePayoutCurrencyCode:'USD',basePayoutPrice:amount,payoutCurrencyExchangeRate:1,vat:0,voucherDiscount:0});
// POST /priceengine/api/shared/offers/price: the price the STORE tab shows on each pack. Other offers are priced by
// other: a price in cents for all of them (the dev placeholder), or a function giving an offer's cents (the STORE
// tab's bundles, syndicateStoreBundles.js bundlePriceFor), 0 to leave it out. Null when nothing was priced.
export function vbucksPrices(body,other=0){
 const lines=Array.isArray(body?.lineOffers)?body.lineOffers:[];
 const otherCents=o=>{const c=typeof other==='function'?Number(other(String(o?.offerId||'')))||0:Number(other)||0;return c>0?c:0;};
 const priced=lines.map(o=>({o,p:packFor(String(o?.offerId||'')),c:otherCents(o)})).filter(x=>x.p||x.c>0);
 if(!priced.length)return null;
 let total=0;
 const lineOffers=priced.map(({o,p,c})=>{const quantity=Math.max(1,Number(o.quantity)||1),amount=(p?p.cents:c)*quantity;total+=amount;return {offerId:p?p.appStoreId:String(o?.offerId||''),quantity,price:money(amount,quantity),appliedRules:[]};});
 return {totalPrice:money(total),totalPaymentPrice:{paymentCurrencyCode:'USD',paymentCurrencySymbol:'$',paymentCurrencyAmount:total,paymentCurrencyExchangeRate:1,paymentCurrencySymbolPlacement:'LEFT'},lineOffers};
}

// Who is playing on this PC: the account that last made a game request from this address. The checkout page is
// opened by the game's own browser, which has no Fortnite sign-in, so this is how Confirm knows whose V-Bucks.
const seen=new Map();
export const isLoopback=ip=>['127.0.0.1','::1','::ffff:127.0.0.1'].includes(String(ip||''));
export function noteCheckoutAccount(ip,accountId){if(isLoopback(ip)&&typeof accountId==='string'&&accountId)seen.set('local',{accountId,at:Date.now()});}
export function localAccount(){const s=seen.get('local');return s&&Date.now()-s.at<6*3600e3?s.accountId:null;}

// Receipts of packs bought on the checkout page. The game redeems a purchase by asking for its receipts
// (/fortnite/api/receipts) and then VerifyRealMoneyPurchase; the V-Bucks were already added at Confirm, so those
// only report the purchase. Kept in memory: a receipt older than 30 minutes is no longer offered.
const receipts=new Map();
export function pendingReceipts(accountId){
 const now=Date.now();
 return (receipts.get(accountId)||[]).filter(r=>!r.redeemed&&now-r.at<30*60e3);
}
export function redeemReceipt(accountId,{receiptId,appStoreId}={}){
 const list=pendingReceipts(accountId);
 const hit=list.find(r=>receiptId&&r.receiptId===receiptId)||list.find(r=>appStoreId&&r.appStoreId.toLowerCase()===String(appStoreId).toLowerCase())||(!receiptId&&!appStoreId?list[0]:null);
 if(hit)hit.redeemed=true;
 return hit||null;
}
// A purchase made on the checkout page that the game redeems later (a STORE tab bundle: quantity 0, no V-Bucks).
export function addReceipt(accountId,{appStoreId,quantity=0}){
 const receipt={receiptId:crypto.randomUUID().replace(/-/g,''),receiptInfo:'syndicate-'+crypto.randomUUID(),appStoreId,quantity,at:Date.now(),redeemed:false};
 receipts.set(accountId,[...pendingReceipts(accountId),receipt]);
 return receipt;
}
const usedNonces=new Map();
// Pays the pack with Syndicate Rewards and adds its V-Bucks to the account's shared wallet. One Place Order per
// checkout page (nonce).
export async function grantVbucksPack(accountId,appStoreId,nonce){
 const p=packFor(appStoreId);
 if(!p)throw Error('Unknown V-Bucks pack.');
 if(!accountId)throw Error('Start Fortnite from the Syndicate launcher and sign in first.');
 if(typeof nonce!=='string'||nonce.length<8||nonce.length>80)throw Error('This checkout expired. Open it again from the STORE tab.');
 for(const [k,at] of usedNonces)if(Date.now()-at>24*3600e3)usedNonces.delete(k);
 if(usedNonces.has(nonce))throw Error('This purchase was already completed.');
 const {default:Profile}=await import('../User/Mongodb/Schema/profiles.js'); // loaded here so the price helpers above need no database
 return withAccountLock(accountId,async()=>{
  const doc=await Profile.collection.findOne({accountId});
  const core=doc?.profiles?.common_core;if(!core)throw Error('No Fortnite profile for this account yet.');
  ensureSharedWallet(core);
  const have=rewardBalance(core);
  if(!spendReward(core,p.cents))throw Error(`Not enough Syndicate Rewards: this pack costs ${formatPrice(p.cents)} and you have ${formatDollars(have)}. Earn $1 for every elimination and $2 for every Victory Royale.`);
  core.items[walletId].quantity+=p.quantity;
  core.rvn=(Number(core.rvn)||0)+1;core.commandRevision=(Number(core.commandRevision)||0)+1;core.updated=new Date().toISOString();
  const saved=await Profile.collection.updateOne({accountId},{$set:{'profiles.common_core':core}});
  if(!saved.modifiedCount)throw Error('Your profile is busy. Try again.');
  usedNonces.set(nonce,Date.now());
  const receipt={receiptId:crypto.randomUUID().replace(/-/g,''),receiptInfo:'syndicate-'+crypto.randomUUID(),appStoreId:p.appStoreId,quantity:p.quantity,at:Date.now(),redeemed:false};
  receipts.set(accountId,[...pendingReceipts(accountId),receipt]);
  if(global.giftReceived)global.giftReceived[accountId]=true;
  return {pack:p,balance:core.items[walletId].quantity,rewards:rewardBalance(core),receipt};
 });
}
