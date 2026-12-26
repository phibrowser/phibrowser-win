//! Read-only wire witness for the synthetic migration account, never real keys.
use phi_core::{keys::{SymmetricKey,open_symmetric},wire::{updates,PhiEntity,EntityKind,Message,Scalar}};
use std::{fs,path::PathBuf,collections::BTreeSet};
fn main(){
 let args:Vec<_>=std::env::args().collect();
 let expected_name=args.get(4).map(String::as_str).unwrap_or("Migrated account edit");
 let expected_profiles:usize=args.get(5).map(|v|v.parse().unwrap()).unwrap_or(2);
 let output=PathBuf::from(&args[2]);
 match args[1].as_str(){
  "request"=>fs::write(output,updates::request(&[],"").unwrap()).unwrap(),
  "verify"|"empty"=>{
   let bytes=fs::read(&args[3]).unwrap();
   let page=updates::decode_response(&bytes,&[]).unwrap();
   assert!(!page.more,"fixture must fit one page");
   fs::create_dir(&output).unwrap();
   let mut counts=[0usize;6];let mut edited=false;let mut ids=BTreeSet::new();let mut versions=String::new();
   let key=SymmetricKey::from_bytes(&[72;32]).unwrap();
   for e in &page.entries {
    assert!(e.version>0 && !e.deleted && ids.insert(e.id.clone()));
    let plain=open_symmetric(&e.ciphertext,&key).unwrap();
    let entity=PhiEntity::decode(plain.expose()).unwrap();
    let kind=match entity.kind.as_ref().unwrap(){
     EntityKind::Setting(_)=>0,
     EntityKind::Space(s)=>{edited|=s.name.as_ref().and_then(|v|v.value.as_ref())==Some(&Scalar::String(expected_name.into()));1},
     EntityKind::Profile(_)=>2,EntityKind::Bookmark(_)=>3,EntityKind::PinTab(_)=>4,EntityKind::UrlRule(_)=>5};
    counts[kind]+=1;
    assert!(e.id.bytes().all(|v|v.is_ascii_alphanumeric()||v==b'-'));
    fs::write(output.join(format!("{}.entity",e.id)),plain.expose()).unwrap();
    versions+=&format!("{} {}\n",e.id,e.version);
   }
   if args[1]=="verify" {assert_eq!(counts,[1,3,expected_profiles,0,0,0]);assert!(edited);} else {assert!(page.entries.is_empty());}
   fs::write(output.join("versions.txt"),versions).unwrap();
   fs::write(output.join("next.bin"),updates::request(&page.marker,&page.birthday).unwrap()).unwrap();
   println!("PASS authenticated payloads: settings={} spaces={} profiles={} bookmarks={} pins={} rules={}; edited={edited}",counts[0],counts[1],counts[2],counts[3],counts[4],counts[5]);
  },_=>panic!("request/verify/empty required")
 }
}
