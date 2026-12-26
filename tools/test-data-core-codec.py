#!/usr/bin/env python3
"""Compile and run every pinned core corpus case through the C++ codec."""
import importlib.util
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
output = ROOT / 'out/data-core-migration/data_core_generated'
subprocess.run([sys.executable, str(ROOT / 'tools/generate-data-core-codec.py'), str(output)], check=True)
spec = importlib.util.spec_from_file_location('generator', ROOT / 'datacore/tools/gen_host_codec.py')
generator = importlib.util.module_from_spec(spec)
spec.loader.exec_module(generator)
types = set()
for file in (ROOT / 'third_party/phi_data_core/host_corpus').glob('*.txt'):
    types.add(generator.CASE_HEADER.match(file.read_text().splitlines(keepends=True)[0]).group(1))
source = '''#include "datacore/codec/host_v1.h"
#include "datacore/codec/host_v1_corpus.h"
#include <cstdio>
using namespace phi_datacore::host_v1;
template<class T> bool Check(std::string_view bytes) {
  auto decoded = Decode<T>(bytes);
  return decoded && Encode(*decoded) == bytes;
}
int main() {
  for(size_t i=0; i<corpus::kCaseCount; ++i) {
    const auto& c = corpus::kCases[i]; bool good = false;
'''
for name in sorted(types):
    source += f'    if(c.type == "{name}") good = Check<{name}>(c.bytes);\n'
source += '''    if(!good) { std::fprintf(stderr,"FAIL %.*s\\n",int(c.name.size()),c.name.data()); return 1; }
  }
  std::printf("PASS %zu corpus cases: strict decode + byte-exact encode\\n",corpus::kCaseCount);
}
'''
test = output / 'corpus_test.cc'
test.write_text(source)
exe = output / 'corpus-test'
subprocess.run(['c++', '-std=c++20', '-O0', '-I'+str(ROOT), '-I'+str(output),
                str(test), str(ROOT / 'datacore/codec/wire.cc'),
                str(output / 'datacore/codec/host_v1.cc'),
                str(output / 'datacore/codec/host_v1_corpus.cc'), '-o', str(exe)], check=True)
subprocess.run([str(exe)], check=True)
