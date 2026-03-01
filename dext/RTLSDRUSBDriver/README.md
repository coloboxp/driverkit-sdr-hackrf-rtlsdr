# RTLSDRUSBDriver Dext Skeleton

This folder is a standalone RTL-SDR DriverKit source set and intentionally separate from the HackRF dext.

Included:
- `RTLSDRUSBDriver.iig`: RTL-specific user-client API surface
- `RTLSDRUSBDriver.skeleton.cpp`: lifecycle + external method dispatch scaffold
- `Info.plist`: USB personalities for the full upstream `librtlsdr` known VID/PID list

Current status:
- RX control methods are wired end-to-end (`Open`, tuning/sample-rate setters, reset/start/stop RX)
- shared RX ring mapping contract is defined
- DriverKit transport wiring is implemented in this source:
  - `IOUSBHostInterface::Open/Close`
  - `CopyPipe(0x81)` for bulk RX
  - RTL block/register and I2C paths via `DeviceRequest(...)`
  - async RX ring pumping via `IOUSBHostPipe::AsyncIO(...)`
  - tuner path integration for R820T/R828D (detect/init/tune/gain/standby)
- Important: USB ID coverage is broad, but tuner support in this dext is currently R820T/R828D-focused.

Deployment still requires Xcode target signing/provisioning with the correct DriverKit entitlements and runtime approval/loading.
