#!/bin/bash
# User-service entry point: survive the interactive tool/session lifecycle.
set -euo pipefail
cd /home/jx/Phi/phibrowser-win
exec 9>out/data-core-migration/native-verification-service.lock
flock -n 9 || exit 73
/home/jx/Phi/phibrowser-win-build/build-fx.sh chrome phi_client >out/data-core-migration/native-framework-resumed-build.log 2>&1
exec python3 -u test/data_core/finish_framework_verification.py --resume-waiting
