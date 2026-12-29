# Shared host codec

These four files are unchanged copies from `phibrowser/phibrowser-linux`,
inspected through the GitHub connector on 2026-12-25. Their Git blob IDs are:

| File | Blob |
| --- | --- |
| codec/wire.h | 1b40c32e5633c12825123f1b3c541c5c3ccce294 |
| codec/wire.cc | 99d7455fddb69c2f484e734f26e70e03e72aff0b |
| tools/gen_host_codec.py | a40854bb5beb81e2234e03296cec012cbc4a3051 |
| tools/gen_host_codec_test.py | 328d20c8639a97abcd36244467c69e724cb5c093 |

Linux intends this directory to move to phi-client-core when another client
adopts it. This task preserves that shared layout without modifying the existing
submodule checkout. The move remains integration work.

Windows generates against its own pinned ABI **1.70** schema, not Linux's 1.69
schema. `build-client.py` runs `tools/generate-data-core-codec.py`, checks the
schema and corpus digests in `data-core-windows-preview.lock.json`, and writes
generated files under the build directory. No core library is linked into the
shipping client yet. The generated codec and Windows runtime lifecycle compile
in the client while production cutover remains gated.

`python3 tools/test-data-core-codec.py` compiles and round-trips all 564 core
reference cases. The generator's own 18 tests run with
`PHI_HOST_PROTO=third_party/phi_data_core/phi_host.proto python3 datacore/tools/gen_host_codec_test.py`.
