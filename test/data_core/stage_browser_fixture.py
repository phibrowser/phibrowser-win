#!/usr/bin/env python3
"""Stage an isolated, unsigned browser witness. Never installs or launches it.
Requires a NEW output, records copied hashes, and refuses changing inputs.
--retained-framework selects the preserved pre-rebuild executable/chrome.dll;
remaining resources come from --framework and are recorded separately.
"""
import argparse,hashlib,json,shutil,zipfile,runpy,sys
from pathlib import Path
from pe_manifest import verify_framework
p=argparse.ArgumentParser();p.add_argument('--framework',type=Path,required=True)
p.add_argument('--client',type=Path,required=True);p.add_argument('--retained-framework',type=Path)
p.add_argument('--output',type=Path,required=True)
p.add_argument('--src-root',type=Path,default=Path(__file__).resolve().parents[3]/'chromuim/src');a=p.parse_args()
assert not a.output.exists() and not a.output.with_suffix('.zip').exists()
retained=a.retained_framework or a.framework
runtime=a.framework/'framework' if (a.framework/'framework').is_dir() else a.framework
retained_runtime=retained/'framework' if (retained/'framework').is_dir() else retained
# A flat GN output needs the separately built Phi scaffold; generic chrome.exe
# never loads the client, and Phi.exe may be an obsolete packaging copy.
host=retained/'Phi.exe' if a.retained_framework or (retained/'framework').is_dir() else retained/'phi_client_scaffold.exe'
assembly_version=verify_framework(host,runtime/'framework.manifest')
sys.path.insert(0,str(a.src_root/'third_party/pefile_py3'))
import pefile
pe=pefile.PE(str(host),fast_load=True)
pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_EXPORT']])
exports={symbol.name for symbol in pe.DIRECTORY_ENTRY_EXPORT.symbols};pe.close()
assert {b'PhiClientCreateDelegate',b'PhiClientStartupProfile',b'PhiClientSyncServerUrl'}<=exports,'not a Phi DLL host'

a.output.mkdir(parents=True);(a.output/'framework').mkdir()
records={}
def digest(p):
 h=hashlib.sha256()
 with p.open('rb') as f:
  for chunk in iter(lambda:f.read(1024*1024),b''):h.update(chunk)
 return h.hexdigest()
def copy(source,relative):
 assert source.is_file() and not source.is_symlink(),source
 before=digest(source);dest=a.output/relative;dest.parent.mkdir(parents=True,exist_ok=True)
 shutil.copy2(source,dest)
 assert before==digest(source)==digest(dest),f'changing source: {source}'
 records[relative]={'source':str(source.resolve()),'sha256':before}
copy(host,'Phi.exe')
# Use the production packaging step: ELF's crash/blocklist hooks initialize first.
source_hash=records['Phi.exe']['sha256']
build_tools=runpy.run_path(str(Path(__file__).resolve().parents[2]/'build-client.py'),run_name='host_build_tools')
transform=build_tools['reorder_imports'](str(a.output/'Phi.exe'),str(a.src_root))
assert digest(host)==source_hash
records['Phi.exe'].update(source_sha256=source_hash,sha256=digest(a.output/'Phi.exe'),transform=transform)
copy(retained_runtime/'chrome.dll','framework/chrome.dll')
copy(a.client/'phi_client.dll','phi_client.dll')
for name in ['WinSparkle.dll']:
 if (a.client/name).exists():copy(a.client/name,name)
for source in runtime.iterdir():
 if source.suffix.lower() not in ['.dll','.pak','.dat','.bin'] and source.name not in ['chrome_proxy.exe','chrome_pwa_launcher.exe','elevation_service.exe','elevated_tracing_service.exe','notification_helper.exe']:continue
 if source.name in ['chrome.dll','phi_client.dll','WinSparkle.dll','msdia140.dll']:continue
 copy(source,'framework/'+source.name)
copy(runtime/'framework.manifest','framework/framework.manifest')
client_names=[]
listing=a.client/'resources/phi-client-resources.txt'
if listing.exists():client_names=listing.read_text().splitlines()
for name in ['locales','resources','MEIPreload','Dictionaries']:
 for source in (runtime/name).rglob('*'):
  if source.is_file():
   relative=source.relative_to(runtime).as_posix()
   if name=='resources' and (source.relative_to(runtime/name).parts[0] in client_names or source.name=='phi-client-resources.txt'):continue
   copy(source,'framework/'+relative)
for source in (a.client/'resources').rglob('*'):
 if source.is_file():copy(source,source.relative_to(a.client).as_posix())
assert 'framework/chrome_elf.dll' in records
(a.output/'fixture-manifest.json').write_text(json.dumps({'synthetic_only':True,'assembly_version':assembly_version,'files':records},indent=2))
with zipfile.ZipFile(a.output.with_suffix('.zip'),'x',zipfile.ZIP_DEFLATED,compresslevel=1) as archive:
 for source in a.output.rglob('*'):
  if source.is_file():archive.write(source,source.relative_to(a.output))
print('Staged',len(records),'verified files at',a.output)
