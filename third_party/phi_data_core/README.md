This directory vendors the C ABI declaration, host schema and reference corpus from phi-data-core public
revision aa256d5fc0035c90c9a58905b87323b8d4d1c708 (Apache-2.0).
The header matches the experimental ABI 1.70 package pinned by
../../data-core-windows-preview.lock.json. The header's introductory version
comment is not an ABI negotiation result: the eventual browser binding must
check CoreInfo and the generated codec corpus before enabling any dispatch.
The Windows lifecycle helper now performs that CoreInfo check. The schema and
all 564 reference cases have pinned SHA-256 digests; build-client.py generates
and compiles the matching codec. The core source patch does not change them.
No library is linked into the production client by adding these files.
