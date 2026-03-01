# RX/TX Bring-Up Roadmap

## Phase 1: Control Path + RX Data Path
- implement USB interface open + pipe discovery (`0x81`, `0x02`)
- implement control requests for mode/frequency/sample-rate/gains
- implement RX async loop with 4 x 262144 byte transfers
- map RX ring to app and validate sustained low-rate capture first

## Phase 2: TX Placeholder to TX Data Path
- keep `StartTX`/`StopTX` selectors and TX ring mapping stable
- implement TX mode enable and async write loop from TX ring
- add underrun counters and telemetry to `GetStats`
- keep RX/TX mutual mode transitions explicit (OFF/RECEIVE/TRANSMIT)

## Phase 3: Interface Compatibility Layer
- expose minimal `libhackrf`-compatible facade over user-client IPC
- keep API names close to upstream (`set_freq`, `set_sample_rate_manual`, etc.)
- add regression tests for payload encoding and gain rounding rules

