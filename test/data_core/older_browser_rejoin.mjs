import {openControl} from './rollback-control-20261225.mjs';
const root=process.env.PHI_USER_DATA_DIR,mode=process.argv[2];
if(!/^C:\\phi-cu-older-rejoin-[a-zA-Z0-9-]+\\user$/.test(root)||!['offline','online','restart','interrupt','recover'].includes(mode))throw Error('synthetic fixture only');
const pause=ms=>new Promise(r=>setTimeout(r,ms));
let ctl;
for(let i=0;i<120;i++){try{ctl=await openControl();await ctl.send('agentSpace.list');break;}catch(e){if(i===119)throw e;await pause(500);}}
try{
 console.log('initial sync diagnostic '+JSON.stringify(await ctl.send('agentSpace.sync.status')));
 const read=async()=>await ctl.send('agentSpace.spaces.list');
 const expected=mode==='offline'?'Interrupted account edit':mode==='online'?'Legacy interrupted rejoin edit':mode==='recover'?'Older browser interrupted edit':'Older browser rejoin edit';
 let found=false;
 for(let i=0;i<120;i++){
  const s=await read();
  if(s.spaces?.length===3&&s.spaces.some(x=>x.id==='work'&&x.name===expected)){found=true;break;}
  await pause(500);
 }
 if(!found){console.log('failed sync diagnostic '+JSON.stringify(await ctl.send('agentSpace.sync.status')));throw Error('expected Space edit missing: '+JSON.stringify(await read()));}
 console.log('PASS older browser '+mode+': 3 Spaces, expected active edit visible');
 if(mode!=='offline'){
  let ready=false;
  for(let i=0;i<120;i++){
   const state=await ctl.send('agentSpace.sync.status');
   const n=state.nativeSync;
   if(n?.lastSuccessMs&&!n.needsReconfiguration&&n.outcome==='ok'){ready=true;break;}
   if(i===119)console.log('sync diagnostic '+JSON.stringify(state));
   await pause(500);
  }
  if(!ready)throw Error('older browser did not confirm a successful native sync round');
 }
 if(mode==='online'||mode==='interrupt'){
  const result=await ctl.send('agentSpace.spaces.rename',{spaceId:'work',name:mode==='interrupt'?'Older browser interrupted edit':'Older browser rejoin edit'});
  if(result.ok!==true)throw Error('older UI rename failed '+JSON.stringify(result));
  for(let i=0;i<120;i++){
   const state=await ctl.send('agentSpace.sync.status');
   if(state.nativeSync?.spaces?.pushed>0&&state.nativeSync?.outcome==='ok'){console.log('PASS older UI edit acknowledged by native sync');break;}
   if(i===119)throw Error('older edit not acknowledged '+JSON.stringify(state));
   await pause(500);
  }
 }
 for(let i=0;i<100;i++){
  if((await ctl.send('agentSpace.ping')).pendingSaves===0)break;
  if(i===99)throw Error('pending saves did not drain');await pause(100);
 }
}finally{ctl.close();}
