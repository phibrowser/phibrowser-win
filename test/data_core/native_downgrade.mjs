import {openControl} from './rollback-control-20261225.mjs';
const pause=ms=>new Promise(r=>setTimeout(r,ms));
let ctl;
for(let i=0;i<120;i++){try{ctl=await openControl();await ctl.send('agentSpace.list');break;}catch(e){if(i===119)throw e;await pause(500);}}
const check=(ok,message)=>{if(!ok)throw Error(message);};
try{
 const spaces=await ctl.send('agentSpace.spaces.list');
 check(spaces.spaces?.length===19,'19 reversed Spaces missing');
 check(spaces.spaces.some(s=>s.id==='work'&&s.name==='Production core integration edit'),'active Space edit missing');
 const profiles=await ctl.send('agentSpace.profiles.list');
 check(profiles.profiles?.length===12,'12 native profiles missing');
 check(profiles.profiles.some(p=>p.name==='Production core renamed profile'),'active native profile rename missing');
 const bookmarks=await ctl.send('agentSpace.bookmarks.list',{spaceId:'work'});
 check(JSON.stringify(bookmarks).includes('Production core moved bookmark'),'active bookmark edit missing');
 console.log('PASS older browser reads 19 Spaces, 12 actual native profiles, active profile rename and bookmark edits from the complete Chromium 160 user-tree copy');
}catch(e){console.log('downgrade failed: '+String(e));throw e;}finally{ctl.close();}
