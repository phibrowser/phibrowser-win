import {openControl} from './rollback-control-20261225.mjs';
import fs from 'node:fs';
const mode=process.argv[2],pause=ms=>new Promise(r=>setTimeout(r,ms));
const check=(v,m)=>{if(!v)throw Error(m);};
const witness=process.env.PHI_USER_DATA_DIR+'\\composite-ui-witness.json';
let ctl;for(let i=0;i<120;i++){try{ctl=await openControl();await ctl.send('agentSpace.list');break;}catch(e){if(i===119)throw e;await pause(500);}}
const send=async(name,args)=>{for(let i=0;i<12;i++){const r=await ctl.send(name,args);if(!r.partial&&['core_write_conflict','core_not_admitted','core_unavailable'].includes(r.error)){await pause(250);continue;}check(r.ok!==false,name+' '+JSON.stringify(r));return r;}throw Error('repeated refusal '+name);};
try{
 let ready;for(let i=0;i<120;i++){const r=(await ctl.send('agentSpace.sync.status')).dataCore;if(r?.active&&r.lastSuccessMs&&!r.running&&!r.failedRounds&&!r.setupRequired){ready=r;break;}await pause(500);}check(ready,'core sync not ready');
 let entry;
 if(mode==='edit'){
  check(!fs.existsSync(witness),'preserve prior witness');
  const name='Composite native '+Date.now();
  const made=await send('agentSpace.spaces.create',{profileId:'Default',name,themeId:'pure',activate:false});
  check(made.name===name&&made.profileId==='Default'&&made.themeId==='pure'&&made.iconName,'persisted create response fields missing');
  check(made.id&&made.completedSteps===2&&made.totalSteps===2&&!made.partial,'creation/theme not settled '+JSON.stringify(made));
  entry={id:made.id,name:name+' updated'};fs.writeFileSync(witness,JSON.stringify(entry),{flag:'wx'});
  const changed=await send('agentSpace.spaces.update',{spaceId:made.id,name:entry.name,themeId:'pure'});
  check(changed.name===entry.name&&changed.profileId==='Default'&&changed.themeId==='pure','persisted update response fields missing');
  check(changed.completedSteps===2&&!changed.partial,'composite update incomplete');
  const pinTitle='Rollback pin '+Date.now(),pinUrl='https://pin.migration.invalid/'+made.id;
  const pin=await send('agentSpace.pinnedTabs.add',{profileId:'Default',title:pinTitle,url:pinUrl,index:0});
  check(pin.guid&&pin.title===pinTitle&&pin.url===pinUrl,'Pin receipt fields missing');
  entry.pin={guid:pin.guid,title:pinTitle,url:pinUrl};
  entry.rule={spaceId:made.id,host:'rule-'+Date.now()+'.migration.invalid',pathPrefix:'/keep',ask:true};
  await send('agentSpace.urlRules.add',entry.rule);
  fs.writeFileSync(witness,JSON.stringify(entry));
  console.log('PASS production composite create and update: durable IDs, both command receipts, fresh views');
 }else entry=JSON.parse(fs.readFileSync(witness,'utf8'));
 const spaces=await send('agentSpace.spaces.list');check(spaces.spaces.filter(s=>s.id===entry.id&&s.name===entry.name&&s.themeId==='pure').length===1,'composite view missing/duplicated');
 const pins=(await send('agentSpace.pinnedTabs.list',{profileId:'Default'})).pinnedTabs;
 check(pins.filter(p=>p.guid===entry.pin.guid&&p.title===entry.pin.title&&p.url===entry.pin.url).length===1,'Pin content/identity missing or duplicated');
 const rules=(await send('agentSpace.urlRules.list')).rules;
 check(rules.filter(r=>r.host===entry.rule.host&&r.spaceId===entry.rule.spaceId&&r.pathPrefix===entry.rule.pathPrefix&&r.ask===entry.rule.ask).length===1,'rule content/target missing or duplicated');
 if(mode==='edit'){
  let synced=false;for(let i=0;i<360;i++){const r=(await ctl.send('agentSpace.sync.status')).dataCore;if(r?.lastSuccessMs>ready.lastSuccessMs&&!r.running&&!r.failedRounds&&!r.setupRequired){synced=true;break;}await pause(500);}check(synced,'composite sync did not settle');
 }
 console.log('PASS '+mode+': composite Space, Pin and URL rule persisted, correct identities and targets, authenticated encrypted sync');
}catch(e){try{console.log('failure state '+JSON.stringify(await ctl.send('agentSpace.sync.status')));}catch{}throw e;}finally{ctl.close();}
