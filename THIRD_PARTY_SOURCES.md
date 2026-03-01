# Third-Party Sources and Attribution

This project reuses and adapts code, APIs, constants, and behavior from upstream SDR projects.

## Main upstream sources

1. HackRF (Great Scott Gadgets)
- Repository: https://github.com/GreatScottGadgets/hackrf
- Local reference commit: `1972e37074a91749e7c55593ff63aa6afa333719`
- Used for:
  - HackRF API/header compatibility surface
  - USB request IDs, endpoint behavior, and transfer defaults
  - protocol/value mapping used by HackRF control and streaming paths
- Upstream license: BSD-style license in upstream files (see project headers and COPYING in upstream repo).

2. RTL-SDR (Osmocom)
- Repository: https://github.com/osmocom/rtl-sdr
- Local reference commit: `84195f169f5b4b7dc06a10efb1e210d02b49e51c`
- Used for:
  - RTL-SDR API/header compatibility surface
  - known USB VID/PID tables
  - tuner/control-path behavior and register programming references
- Upstream license: GNU GPL v2 or later (see upstream COPYING and file headers).

3. DriverKitUserClientSample (community sample)
- Repository: https://github.com/DanBurkhardt/DriverKitUserClientSample
- Local reference commit: `be4c63cba267d6722fe78ff977695ab92cc6c6fc`
- Used for:
  - DriverKit user-client packaging/reference patterns

## Important note

If you redistribute this project or derivative works, keep upstream attribution and license notices.
See `LICENSE`, `NOTICE`, and relevant file headers.
