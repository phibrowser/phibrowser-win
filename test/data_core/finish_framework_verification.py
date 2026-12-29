#!/usr/bin/env python3
"""Resume-safe local continuation for the long Chromium build and native test.
One fixed task invocation, with logs and create-new fixtures. No release writes.
Stops on a build/test failure and retains evidence for diagnosis.
"""
from pathlib import Path
import json,os,subprocess,sys,time
root=Path(__file__).resolve().parents[2];out=root/'out/data-core-migration'
state=out/'framework-verification-state.json'
if state.exists():
 previous=json.loads(state.read_text())
 if '--resume-waiting' not in sys.argv or previous.get('phase')!='waiting-for-framework-build':
  raise SystemExit('Existing continuation state retained; inspect before retrying')
 # This option is used only after independently confirming the former worker
 # exited. Never rerun staging or remote actions from a later phase.
def record(phase,**extra):
 doc={'phase':phase,'updated_unix':time.time(),'cutover_enabled':False,**extra}
 temp=state.with_suffix('.tmp');temp.write_text(json.dumps(doc,indent=2));temp.replace(state)
def run(name,args,cwd=root):
 record(name)
 with (out/(name+'.log')).open('x') as log:
  subprocess.run(args,cwd=cwd,stdout=log,stderr=subprocess.STDOUT,check=True)
record('waiting-for-framework-build')
try:
 deadline=time.monotonic()+6*60*60
 build_log=out/'native-framework-resumed-build.log'
 while True:
  text=build_log.read_text()
  if 'BUILD FAILED' in text:raise RuntimeError('framework build failed; see resumed log')
  if 'BUILD OK' in text:break
  if time.monotonic()>deadline:raise RuntimeError('framework build still incomplete after six hours')
  time.sleep(5)
 # Keep the first build evidence. A second incremental pass compiles edits
 # made while the interrupted/resumed graph was already in flight.
 source_log=Path('/tmp/fx-build-PhiFxWinShip.log')
 target_log=out/'native-framework-resumed-steps.log'
 with target_log.open('xb') as target:target.write(source_log.read_bytes())
 run('native-framework-final-pass',['/home/jx/Phi/phibrowser-win-build/build-fx.sh','chrome','phi_client'],Path('/home/jx/Phi/chromuim/src'))
 bundle=out/'native-framework-abi24-bundle'
 run('native-framework-stage',[sys.executable,'test/data_core/stage_browser_fixture.py',
      '--framework','/home/jx/Phi/chromuim/src/out/PhiFxWinShip',
      '--client',str(out/'native-framework-startup-client'),'--output',str(bundle)])
 # Only a connection failure BEFORE lock acquisition permits automatic box
 # fallback. All other failures retain the exact fixture for diagnosis.
 probe=subprocess.run(['ssh','-F','/dev/null','-o','BatchMode=yes','-o','ConnectTimeout=8',
     'jdxin@192.168.100.170','cmd /c exit 0'],capture_output=True)
 box='gmk' if probe.returncode==0 else 'nuc'
 run('native-framework-real-browser-'+box,[sys.executable,'test/data_core/run_framework_profiles.py',
     str(bundle.with_suffix('.zip')),r'C:\phi-cu-native-framework-20261225-final',box])
 record('native-profile-browser-verification-passed',box=box,
        remaining='Production account/store integration and complete older-browser online rollback remain gated')
except Exception as e:
 record('stopped',error=str(e));raise
