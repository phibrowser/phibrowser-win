// Test-only keys. Use the core's established envelope implementation unchanged.
use phi_core::keys::{DevicePrivateKey,SymmetricKey,seal_device,profiles};
fn hex(b:&[u8])->String {b.iter().map(|v|format!("{v:02x}")).collect()}
fn main(){
 let private=DevicePrivateKey::from_bytes(&(1u8..=32).collect::<Vec<_>>()).unwrap();
 let public=private.public_key().unwrap();
 let ark=SymmetricKey::from_bytes(&[71;32]).unwrap();
 let domain=SymmetricKey::from_bytes(&[72;32]).unwrap();
 let profile=SymmetricKey::from_bytes(&[73;32]).unwrap();
 let device=seal_device(ark.expose(),&public).unwrap();
 assert_eq!(phi_core::keys::open_device(&device,&private).unwrap().expose(),ark.expose());
 println!("{{\"public\":\"{}\",\"device\":\"{}\",\"domain\":\"{}\",\"profile\":\"{}\"}}",hex(public.as_bytes()),hex(&device),hex(&profiles::seal(&domain,"phi",None,&ark).unwrap()),hex(&profiles::seal(&profile,"Synthetic",Some(true),&ark).unwrap()));
}
