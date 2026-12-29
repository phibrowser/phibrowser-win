import {openControl} from './rollback-control-20261225.mjs';
import fs from 'node:fs';
const required=Number(process.argv[2]);if(!Number.isSafeInteger(required)||required<2||required>200)throw Error('synthetic profile bound');
const pause=ms=>new Promise(r=>setTimeout(r,ms));let ctl;
for(let i=0;i<120;i++){try{ctl=await openControl();await ctl.send('agentSpace.list');break;}catch(e){if(i===119)throw e;await pause(500);}}
try{
 const witnessPath=process.env.PHI_USER_DATA_DIR+'\\composite-ui-witness.json';
 const witness=fs.existsSync(witnessPath)?JSON.parse(fs.readFileSync(witnessPath,'utf8')):null;
 if(witness?.pin)console.log('initial synthetic Pin list '+JSON.stringify(await ctl.send('agentSpace.pinnedTabs.list',{profileId:'Default'})));
 let reached=null,last=-1;
 for(let i=0;i<600;i++){
  const c=(await ctl.send('agentSpace.sync.status')).dataCore;
  const profiles=(await ctl.send('agentSpace.profiles.list')).profiles;
  if(profiles.length!==last){last=profiles.length;console.log('native profile convergence '+last+'/'+required);}
  if(last>=required&&reached===null)reached=c?.lastSuccessMs||0;
  if(reached!==null&&c?.lastSuccessMs>reached&&!c.running&&!c.failedRounds&&!c.setupRequired){
   if(witness?.pin){
    const pins=(await ctl.send('agentSpace.pinnedTabs.list',{profileId:'Default'})).pinnedTabs;
    if(pins.filter(p=>p.guid===witness.pin.guid&&p.title===witness.pin.title&&p.url===witness.pin.url).length!==1)throw Error('settled synthetic Pin list '+JSON.stringify(pins));
   }
   console.log('PASS automatic account profile convergence and a subsequent successful sync round');process.exitCode=0;break;
  }
  if(i && i%60===0)console.log('convergence checkpoint '+JSON.stringify(c)+' profiles='+last);
  if(i===599)throw Error('account settlement deadline '+JSON.stringify(c)+' profiles='+last);
  await pause(1000);
 }
}catch(e){console.log('failure state '+JSON.stringify((await ctl.send('agentSpace.sync.status')).dataCore));throw e;}finally{ctl.close();}
