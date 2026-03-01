# Publishing This Repo

Use this if you want to publish this project on GitHub.

## 1) Create the GitHub repo

Create an empty public repository in your GitHub account.

## 2) Push local code

From this folder:

```bash
git add .
git commit -m "Initial public release"
git branch -M main
git remote add origin git@github.com:YOUR_USER/YOUR_REPO.git
git push -u origin main
```

## 3) Keep attribution files

Do not remove:

- `LICENSE`
- `NOTICE`
- `THIRD_PARTY_SOURCES.md`

These files carry the project license and attribution requirements.

## 4) Suggested repo description

`USBDriverKit SDR drivers for HackRF and RTL-SDR (separate dext stacks), with host-side core libs and test suite.`

## 5) Suggested tags

- `driverkit`
- `usbdriverkit`
- `sdr`
- `hackrf`
- `rtlsdr`
- `ipadOS`
- `macOS`
