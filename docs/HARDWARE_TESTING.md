# Hardware Testing Guide

This guide is for people who want to test real devices with this repo.
The local unit tests are not enough for hardware. You also need Apple signing and entitlements.

## What you need first

- A Mac with current Xcode
- Apple Developer Program membership (or approved fee waiver)
- DriverKit capability approval for your Team
- USB DriverKit entitlements approved for your target IDs
- Hardware:
  - HackRF family device, or
  - RTL2832U device (best tested with R820T/R828D tuner)

## Step 1: Build and run local tests

From repo root:

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

Expected: all tests pass.

## Step 2: Create Xcode targets

1. Create an app project.
2. Add one USB Driver Extension target for HackRF.
3. Add another USB Driver Extension target for RTL-SDR.
4. Import files from:
   - `dext/HackRFUSBDriver`
   - `dext/RTLSDRUSBDriver`
5. Generate interfaces from each `.iig`.

## Step 3: Set entitlements

For dext targets:

- `com.apple.developer.driverkit` = true
- `com.apple.developer.driverkit.transport.usb` = list of allowed `idVendor`/`idProduct`

For iPad app target:

- `com.apple.developer.driverkit.communicates-with-drivers` = true

If you want third-party apps (other teams) to connect:

- dext: `com.apple.developer.driverkit.allow-third-party-userclients` = true

For macOS client apps:

- `com.apple.developer.driverkit.userclient-access` = array of dext bundle IDs

## Step 4: Confirm ID matching

Matching tables are in:

- `dext/HackRFUSBDriver/Info.plist`
- `dext/RTLSDRUSBDriver/Info.plist`

HackRF includes family IDs (`0x604B`, `0x6089`, `0xCC15`).
RTL-SDR includes the full upstream known VID/PID set.

## Step 5: Sign and deploy

1. Use DriverKit development provisioning profile.
2. Build and install app + dext.
3. Enable the driver.
4. Plug the USB device.

## Step 6: Verify signed entitlements

Use:

```bash
codesign -d --entitlements :- /path/to/YourDriver.dext
codesign -d --entitlements :- /path/to/YourApp.app
```

Check that required keys are present in output.

## Known RTL limit

RTL USB matching is broad, but tuner control in this implementation is focused on R820T/R828D paths.
Some matched RTL dongles with other tuners can attach but fail tuner operations.
