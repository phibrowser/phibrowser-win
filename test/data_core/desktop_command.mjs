// Synthetic-only desktop probe. Every input HWND is checked by the private
// input server against the test app's process, including foreground typing.
import fs from 'node:fs';
import {openControl} from './rollback-control-20261225.mjs';
const root=process.env.PHI_DESKTOP_DIR;
if(!/^C:\\phi-cu-core-integration-[A-Za-z0-9-]+\\desktop[A-Za-z0-9]+$/.test(root||''))throw Error('private desktop root required');
const request=JSON.parse(fs.readFileSync(root+'\\command.json','utf8'));
const sleep=ms=>new Promise(r=>setTimeout(r,ms));
const check=(v,m)=>{if(!v)throw Error(m);};
let ctl;
async function input(lines){
 const cmd=root+'\\input-cmd.txt',done=root+'\\input-done.txt';
 fs.rmSync(done,{force:true});fs.writeFileSync(cmd+'.tmp',lines.join('\r\n')+'\r\n');fs.renameSync(cmd+'.tmp',cmd);
 const until=Date.now()+60000;while(!fs.existsSync(done)&&Date.now()<until)await sleep(50);
 check(fs.existsSync(done),'desktop input timeout');
 const result=fs.readFileSync(done,'utf8').trim().split(/\r?\n/);
 if(result.some(x=>/^(ERR |unknown |NOT FOUND )/.test(x)))throw Error(JSON.stringify(result));return result;
}
async function send(verb,args){const result=await ctl.send(verb,args);check(result.ok!==false,verb+' '+JSON.stringify(result));return result;}
async function until(fn,label,timeout=30000){const end=Date.now()+timeout;while(Date.now()<end){const value=await fn();if(value)return value;await sleep(250);}throw Error(label);}
async function capture(hwnd,width,height){
 const result=await input([`ownrect|${hwnd}|0,0,${width},${height}`]);
 const line=result.find(x=>/^dpi \d+ /.test(x));check(line,'capture missing');
 const pixels=Buffer.from(line.replace(/^dpi \d+ /,''),'hex');check(pixels.length===width*height*3,'capture length');
 fs.writeFileSync(root+'\\capture.ppm',Buffer.concat([Buffer.from(`P6\n${width} ${height}\n255\n`),pixels]));
}
async function libraryClone(){
 const before=await until(async()=>{const c=(await send('agentSpace.sync.status')).dataCore;return c?.active&&c.lastSuccessMs&&!c.running&&!c.failedRounds&&!c.setupRequired&&c;},'core not settled',120000);
 const windows=(await send('agentSpace.list')).windows;check(windows.length,'no native windows');
 let windowId,hwnd;
 for(const id of windows){const h=(await send('agentSpace.window.handle',{windowId:id})).hwnd;
  const family=JSON.parse((await input([`family|${h}`]))[0]);
  if(family.some(x=>x.hwnd===h&&x.visible)){windowId=id;hwnd=h;break;}}
 check(hwnd,'automatic startup did not show any owned user window');
 const witnessPath=process.env.PHI_USER_DATA_DIR+'\\desktop-clone-witness.json';
 check(!fs.existsSync(witnessPath),'preserve existing clone witness');
 await send('agentSpace.spaces.switch',{windowId,spaceId:'work'});
 await until(async()=>{const layout=await send('agentSpace.window.layout',{windowId});return !layout.spaceSwitching&&layout.spacesStrip?.pips?.some(x=>x.id==='work'&&x.active);},'work Space did not bind');
 const list=async()=>(await send('agentSpace.bookmarks.list',{spaceId:'work',profileId:'Default'})).bookmarks;
 let tree=await list();const folder=tree.find(x=>x.title==='Desktop rollback folder v23');check(folder,'Library-created folder missing after restart');
 check(tree.some(x=>x.url==='https://library.migration.invalid/desktop-v23'),'Library-created bookmark missing after restart');
 const pins=(await send('agentSpace.pinnedTabs.list',{profileId:'Default'})).pinnedTabs;
 check(pins.some(x=>x.url==='https://library-pin.migration.invalid/desktop-v23'),'Library-created Pin missing after restart');
 const child=await send('agentSpace.bookmarks.add',{spaceId:'work',parentGuid:folder.guid,title:'Clone child desktop',url:'https://clone-child.migration.invalid/desktop'});
 check(child.guid,'child creation not durable');
 await until(async()=>{const c=(await send('agentSpace.sync.status')).dataCore;return c.lastSuccessMs>before.lastSuccessMs&&!c.running&&!c.failedRounds;},'seed sync not settled',120000);
 await input([`raise|${hwnd}`,'chord|17,16,76','sleep|400']);
 const children=JSON.parse((await input([`children|${hwnd}`]))[0]);const library=children.find(x=>x.class==='PhiLibraryView'&&x.visible);check(library,'Library did not open');
 const w=library.rect[2]-library.rect[0],h=library.rect[3]-library.rect[1];check(w>=700&&h>=350,'unexpected Library layout');
 await input([`click|${library.hwnd}|68|65`,'sleep|300']);
 // Existing synthetic fixture: work is the second card, bookmark then folder.
 const spaces=(await send('agentSpace.spaces.list')).spaces;check(spaces[1].id==='work','card order changed');
 tree=await list();check(tree[1].guid===folder.guid,'folder order changed');
 await input([`rclick|${library.hwnd}|490|184`,'sleep|300','key|40','key|40','key|13']);
 const cloned=await until(async()=>{const t=await list();return t.find(x=>x.title===folder.title&&x.guid!==folder.guid);},'UI duplicate did not create a folder');
 check(cloned.children?.length===1&&cloned.children[0].url==='https://clone-child.migration.invalid/desktop'&&cloned.children[0].guid!==child.guid,'cloned subtree mismatch');
 const copiedId=cloned.guid;
 await input([`raise|${hwnd}`,'chord|17,90']);
 await until(async()=>!(await list()).some(x=>x.guid===copiedId),'UI Undo did not remove copied subtree');
 tree=await list();check(tree.find(x=>x.guid===folder.guid)?.children?.some(x=>x.guid===child.guid),'Undo changed source subtree');
 await input(['chord|17,16,90']);
 const redone=await until(async()=>{const t=await list();return t.find(x=>x.title===folder.title&&x.guid!==folder.guid);},'UI Redo did not restore copied subtree');
 check(redone.guid!==copiedId&&redone.children?.length===1&&redone.children[0].url===cloned.children[0].url,'Redo subtree mismatch');
 const result={windowId,hwnd,startup_visible:true,source:folder.guid,sourceChild:child.guid,undone:copiedId,copy:redone.guid,child:redone.children[0].guid,libraryBookmark:'https://library.migration.invalid/desktop-v23',libraryPin:'https://library-pin.migration.invalid/desktop-v23'};
 fs.writeFileSync(witnessPath,JSON.stringify(result),{flag:'wx'});
 await capture(library.hwnd,w,h);
 const settled=await until(async()=>{const c=(await send('agentSpace.sync.status')).dataCore;return c.lastSuccessMs>before.lastSuccessMs&&!c.running&&!c.failedRounds&&c;},'clone sync did not settle',120000);
 return {...result,sync:settled};
}
async function publishedCloneDeletion(){
 const witnessPath=process.env.PHI_USER_DATA_DIR+'\\desktop-published-deletion-witness.json';
 check(!fs.existsSync(witnessPath),'preserve previous published-deletion witness');
 // Do not create more test data when the service has already rejected the
 // credential or has not completed an authenticated round.
 await until(async()=>{const c=(await send('agentSpace.sync.status')).dataCore;
  check(c?.status!==6,'synthetic account token rejected');
  return c?.active&&c.lastSuccessMs&&!c.running&&!c.failedRounds&&!c.setupRequired&&c;
 },'core not settled before clone',300000);
 const windows=(await send('agentSpace.list')).windows;
 let windowId,hwnd;
 for(const id of windows){
  const h=(await send('agentSpace.window.handle',{windowId:id})).hwnd;
  const family=JSON.parse((await input([`family|${h}`]))[0]);
  if(family.some(x=>x.hwnd===h&&x.visible)){windowId=id;hwnd=h;break;}
 }
 check(hwnd,'automatic startup window missing');
 await send('agentSpace.spaces.switch',{windowId,spaceId:'work'});
 await until(async()=>(await send('agentSpace.window.layout',{windowId})).spacesStrip?.pips?.some(x=>x.id==='work'&&x.active),'work binding');
 const list=async()=>(await send('agentSpace.bookmarks.list',{spaceId:'work',profileId:'Default'})).bookmarks;
 const before=await list(),folder=before[1],priorIds=new Set(before.map(x=>x.guid));
 check(folder.title==='Desktop rollback folder v23'&&folder.children?.length===1,'source folder changed');
 check((await send('agentSpace.spaces.list')).spaces[1].id==='work','work card order changed');
 let library=JSON.parse((await input([`children|${hwnd}`]))[0]).find(x=>x.class==='PhiLibraryView'&&x.visible);
 if(!library){
  await input([`raise|${hwnd}`,'chord|17,16,76','sleep|400']);
  library=JSON.parse((await input([`children|${hwnd}`]))[0]).find(x=>x.class==='PhiLibraryView'&&x.visible);
 }
 check(library,'Library did not open');
 // Another synthetic window can overlap this one after Library opens. Raise
 // the owning shell immediately before the pointer actions, not only before
 // opening Library, so they cannot land in a different window.
 await input([`raise|${hwnd}`,'sleep|300',`click|${library.hwnd}|68|65`,'sleep|300',`rclick|${library.hwnd}|490|184`,'sleep|300','key|40','key|40','key|13']);
 const copy=await until(async()=>(await list()).find(x=>!priorIds.has(x.guid)),'published clone missing');
 check(copy.title===folder.title&&copy.children?.length===1&&copy.children[0].url===folder.children[0].url,'published subtree content');
 // Two complete post-command rounds: the later archive must still supply
 // typed publication/deletion evidence before rollback accepts this history.
 async function settledTwice(){
  let floor=Date.now(),status;
  for(let i=0;i<2;i++){
   // A profile review can itself occupy two minutes before the next round.
   status=await until(async()=>{const c=(await send('agentSpace.sync.status')).dataCore;check(c?.status!==6,'synthetic account token rejected');return c?.active&&!c.running&&!c.failedRounds&&!c.setupRequired&&c.lastSuccessMs>floor&&c;},'two settled sync rounds',300000);
   floor=status.lastSuccessMs;
  }
  return status;
 }
 const published=await settledTwice();
 // Explicit deletion after publication exercises terminal tombstones. The
 // earlier workflow separately tests real keyboard Undo and Redo.
 const removed=await send('agentSpace.bookmarks.remove',{guid:copy.guid});check(removed.ok,'delete refused');
 await until(async()=>!(await list()).some(x=>x.guid===copy.guid),'published subtree not deleted');
 const settled=await settledTwice();
 check(JSON.stringify(await list())===JSON.stringify(before),'deletion changed existing user work');
 const result={windowId,hwnd,source:folder.guid,deleted:copy.guid,deletedChild:copy.children[0].guid,published,settled};
 fs.writeFileSync(witnessPath,JSON.stringify(result),{flag:'wx'});
 await capture(library.hwnd,library.rect[2]-library.rect[0],library.rect[3]-library.rect[1]);
 return result;
}
try{
 let result;
 if(request.workflow==='library-clone'){
  ctl=await openControl();result=await libraryClone();
 }else if(request.workflow==='published-clone-deletion'){
  ctl=await openControl();result=await publishedCloneDeletion();
 }else if(request.input){
  result=await input(request.input);
  if(request.capture){
   const line=result.find(x=>/^dpi \d+ /.test(x));check(line,'capture missing');
   const pixels=Buffer.from(line.replace(/^dpi \d+ /,''),'hex');check(pixels.length===request.width*request.height*3,'capture length');
   fs.writeFileSync(root+'\\capture.ppm',Buffer.concat([Buffer.from(`P6\n${request.width} ${request.height}\n255\n`),pixels]));result=['capture.ppm'];
  }
 }else{ctl=await openControl();result=await send(request.verb,request.args);}
 fs.writeFileSync(root+'\\reply.json',JSON.stringify({ok:true,result}));
}catch(e){fs.writeFileSync(root+'\\reply.json',JSON.stringify({ok:false,error:String(e)}));process.exitCode=1;}
finally{ctl?.close();}
