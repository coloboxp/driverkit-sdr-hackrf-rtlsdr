# RTL-SDR Bring-Up Roadmap

## Phase 1: Control and RX Foundation
- bring up USB interface match and endpoint `0x81` receive pipe
- implement demod register read/write path using vendor control requests
- implement sample-rate path (`0x9f`, `0xa1`, demod soft reset sequence)
- implement reset/start/stop RX flow and shared RX ring mapping

## Phase 2: Tuner Integration
- detect tuner variant over I2C (R820T/R828D/others)
- bind tuner-specific `set_freq`, `set_gain_mode`, `set_gain` callbacks
- align gain tables and constraints with upstream `librtlsdr`

## Phase 3: Compatibility Layer
- provide an API shim matching key `librtlsdr` calls
- keep async sample callback semantics close to upstream behavior
- expose counters for dropped RX blocks and overrun events

