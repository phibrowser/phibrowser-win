import {openControl} from './rollback-control-20261225.mjs';
const mode=process.argv[2];const pause=ms=>new Promise(r=>setTimeout(r,ms));
let ctl;
for(let i=0;i<120;i++){try{ctl=await openControl();await ctl.send('agentSpace.list');break;}catch(e){if(i===119)throw e;await pause(500);}}
const check=(value,message)=>{if(!value)throw Error(message);};
const send=async(name,args)=>{
 for(let attempt=0;attempt<12;++attempt){
  const r=await ctl.send(name,args);
  // These are explicit no-write outcomes. Unknown/unfinished receipts are
  // never retried with a new operation ID.
  if(!r.partial && ['core_write_conflict','core_not_admitted','core_unavailable'].includes(r.error)){
   console.log('REFUSED before write; refresh and retry '+name+' '+r.error);await pause(250);continue;
  }
  check(r.ok!==false,name+' '+JSON.stringify(r));return r;
 }
 throw Error('command repeatedly refused '+name);
};
try{
 let ready;
 for(let i=0;i<120;i++){
  const status=await ctl.send('agentSpace.sync.status');const c=status.dataCore;
  if(c?.active && c.lastSuccessMs && !c.running && !c.failedRounds && !c.setupRequired){ready=status;break;}
  if(i===119)throw Error('core did not finish authenticated sync: '+JSON.stringify(status));await pause(500);
 }
 console.log('PASS production account runtime mounted and authenticated sync succeeded '+JSON.stringify(ready.dataCore));
 const spaces=await send('agentSpace.spaces.list');check(spaces.spaces?.some(s=>s.id==='work'),'migrated Space absent');
 if(mode==='edit'){
  await send('agentSpace.spaces.rename',{spaceId:'work',name:'Production core integration edit'});
  const folder=await send('agentSpace.bookmarks.addFolder',{spaceId:'work',title:'Production core folder'});check(folder.guid,'folder receipt absent');
  const bookmark=await send('agentSpace.bookmarks.add',{spaceId:'work',parentGuid:folder.guid,title:'Production core bookmark',url:'https://example.test/migration'});check(bookmark.guid,'bookmark receipt absent');
  await send('agentSpace.bookmarks.move',{guid:bookmark.guid,parentGuid:'',index:0});
  await send('agentSpace.bookmarks.update',{guid:bookmark.guid,title:'Production core moved bookmark'});
  const profile=await send('agentSpace.profiles.create',{name:'Production core native profile'});check(profile.profileId,'profile receipt absent');
  await send('agentSpace.profiles.rename',{id:profile.profileId,name:'Production core renamed profile'});
  console.log('PASS production control routes: Space edit, folder/bookmark creation, atomic move, bookmark edit, durable native profile create and rename');
 }
 const result=await send('agentSpace.spaces.list');check(result.spaces.some(s=>s.id==='work'&&s.name==='Production core integration edit'),'Space edit not published');
 const tree=await send('agentSpace.bookmarks.list',{spaceId:'work'});check(JSON.stringify(tree).includes('Production core moved bookmark'),'bookmark edit not published');
 const profiles=await send('agentSpace.profiles.list');check(JSON.stringify(profiles).includes('Production core renamed profile'),'native profile name not published');
 if(mode==='edit'){
  let settled=false;for(let i=0;i<120;i++){const r=(await ctl.send('agentSpace.sync.status')).dataCore;if(r?.lastSuccessMs>ready.dataCore.lastSuccessMs&&!r.running&&!r.failedRounds&&!r.setupRequired){settled=true;break;}await pause(500);}check(settled,'edited data did not settle sync');
 }
 console.log('PASS '+mode+': production UI/store views agree and encrypted sync settled');
}catch(e){try{console.log('failure state '+JSON.stringify(await ctl.send('agentSpace.sync.status')));}catch{}throw e;}finally{ctl.close();}
