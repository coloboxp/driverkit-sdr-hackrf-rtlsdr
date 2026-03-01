# HackRFUSBDriver Dext Skeleton

This folder is a standalone DriverKit source set intended to be imported into an Xcode USB Driver Extension target.

What is included:
- `HackRFUSBDriver.iig`: class/method surface including RX and TX API points
- `HackRFUSBDriver.skeleton.cpp`: lifecycle, user-client dispatch, and control-path state logic
- `Info.plist`: VID/PID matching for HackRF family devices (`0x604B`, `0x6089`, `0xCC15`) and user-client wiring

Current in-repo behavior:
- User-client selectors are wired for open/close, tuning, gain, RX start/stop, and TX start/stop.
- RX/TX mode transitions are validated and serialized (`RX` and `TX` are mutually exclusive).
- Gain and configuration setters are normalized and mapped to vendor-request shapes defined by `driver_contract.h`.
- Both RX and TX shared-memory types are exposed through `CopyClientMemoryForType`.
- USB transport is wired directly in this source:
  - `IOUSBHostInterface::Open/Close`
  - `CopyPipe(0x81)` for RX and `CopyPipe(0x02)` for TX
  - HackRF vendor requests via `DeviceRequest(...)`
  - RX/TX async ring pumping via `IOUSBHostPipe::AsyncIO(...)`

Next integration step in Xcode:
1. Add a Driver Extension target with USBDriverKit.
2. Move these files into the target and regenerate headers from `.iig`.
3. Sign/provision with the required DriverKit USB entitlements and deploy/load the dext.
