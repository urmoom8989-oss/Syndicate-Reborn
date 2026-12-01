import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {applyVariantTokens,tokensFor} from '../syndicateVariantTokens.js';

const tokens=new Map([['vtid_655_razerzero_styleb',{item:'AthenaCharacter:CID_769_Athena_Commando_M_RacerZero',channel:'Progressive',tag:'Stage2'}]]);
const styles=new Map([['athenacharacter:cid_769_athena_commando_m_racerzero',[{channel:'Progressive',options:['Stage1','Stage2','Stage3']}]]]);

test('a Battle Pass style token unlocks its style on the owned outfit', () => {
  const athena={items:{
    a:{templateId:'AthenaCharacter:CID_769_Athena_Commando_M_RacerZero',attributes:{variants:[]}},
    b:{templateId:'CosmeticVariantToken:VTID_655_RazerZero_StyleB',attributes:{}},
  }};
  assert.equal(applyVariantTokens(athena,13,tokens,styles),1);
  assert.deepEqual(athena.items.a.attributes.variants,[{channel:'Progressive',active:'Stage1',owned:['Stage1','Stage2']}]);
  assert.equal(applyVariantTokens(athena,13,tokens,styles),0);
});

test('a token for an outfit the player does not own changes nothing', () => {
  const athena={items:{b:{templateId:'CosmeticVariantToken:VTID_655_RazerZero_StyleB',attributes:{}}}};
  assert.equal(applyVariantTokens(athena,13,tokens,styles),0);
  assert.equal(Object.keys(athena.items).length,1);
});

test('the token list keeps the style part after the tag prefix', () => {
  const dir=fs.mkdtempSync(path.join(os.tmpdir(),'vtid-'));
  fs.writeFileSync(path.join(dir,'variant-tokens-season-13.json'),JSON.stringify({version:'13.40',season:13,tokens:{
    vtid_655_razerzero_styleb:{item:'AthenaCharacter:CID_769_Athena_Commando_M_RacerZero',channel:'Cosmetics.Variant.Channel.Progressive',tag:'Cosmetics.Variant.Property.Stage2'},
    'bad name!':{item:'x',channel:'y',tag:'z'}}}));
  const map=tokensFor(13,dir);
  assert.equal(map.size,1);
  assert.deepEqual(map.get('vtid_655_razerzero_styleb'),{item:'AthenaCharacter:CID_769_Athena_Commando_M_RacerZero',channel:'Progressive',tag:'Stage2'});
});
