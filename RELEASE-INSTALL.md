# ASFW alpha build 52: installation

Work-in-progress, experimental release of the Digi 003 native FireWire driver for
macOS Tahoe (26). It is not notarized, not Developer ID signed, and not a stable
release. Read the known issues below before use.

## Contents of the release

- `ASFW-alpha-build52-installer.zip`: the complete installer bundle.
- `SHA256SUMS`: checksum of the zip.

The extracted folder contains:

- `ASFW.app`: control app with the build-52 driver embedded
  (`net.asfw.driver`, version 0.6.0, build 52).
- `install.sh`: local installer. It re-signs the app on your Mac and copies it to
  `/Applications`.
- `Entitlements/`: entitlement files used by `install.sh`.
- `RELEASE-INSTALL.md`: this file.

## Requirements

- macOS Tahoe (26) with Xcode Command Line Tools (`xcode-select --install`).
- A Digi 003 connected over FireWire.
- **System Integrity Protection (SIP) disabled.** The experimental DriverKit
  build is not signed with an Apple-approved identity and needs SIP off.
  Disabling SIP lowers system protection. Re-enable it when you are done (see
  Uninstall).
- Administrator access.

## 1. Verify the download

```sh
shasum -a 256 -c SHA256SUMS
```

Expected: `ASFW-alpha-build52-installer.zip: OK`. Do not install if the check fails.

## 2. Extract

Extract the zip with Finder or `unzip`. Keep the folder structure. Do not run the
installer from inside the zip viewer or from a read-only location.

## 3. Disable SIP (only if it is not already disabled)

Check first:

```sh
csrutil status
```

If it says `enabled`, restart into Recovery (Apple silicon: hold the power button
until "Loading startup options"; Intel: hold Command-R), open Terminal from the
Utilities menu, run `csrutil disable`, and restart normally.

## 4. Run the installer

In Terminal:

```sh
cd /path/to/ASFW-alpha-build52-installer
./install.sh
```

Add `--yes` to replace an existing `/Applications/ASFW.app` without a prompt.
`./install.sh --help` lists the options.

The installer:

1. Checks that SIP is disabled.
2. Enables system-extension developer mode (`systemextensionsctl developer on`).
3. Removes the download quarantine flag.
4. Ad-hoc signs the driver first, then the app, with the entitlements from
   `Entitlements/`.
5. Verifies the signatures and entitlements.
6. Copies the app to `/Applications/ASFW.app` (asks for your password if needed).
7. Opens the app.

## 5. Activate the driver

1. In ASFW, press **Install**.
2. If macOS asks, open **System Settings > General > Login Items & Extensions >
   Driver Extensions** and allow the ASFireWire driver.
3. If it does not activate, restart the Mac and press Install again.

Confirm activation in Terminal:

```sh
systemextensionsctl list | grep net.asfw.driver
```

Expected: a line ending in `[activated enabled]`, for example
`net.asfw.driver (0.6.0/52)`.

Then select the Digi 003 in Audio MIDI Setup or your DAW. The defaults for this
build are 48 kHz with 18 channels in each direction. Other rates are not
qualified.

## Known issues

- Digital S/PDIF loopback shows single-sample, full-scale impulses on the left
  channel (input 9). They occur with the cable unplugged and SEND muted. The cause
  is not yet determined. Details are in
  `ASFWDriver/Audio/Protocols/Digi003/README.md`.
- Reported latency is high, about 211 ms of safety latency. Do not use for
  latency-sensitive monitoring.
- 44.1, 88.2 and 96 kHz, and capture/duplex, are not qualified.
- The app's `CFBundleVersion` still reads 51 because the app was not rebuilt. The
  driver is build 52, as the activation check shows.

Do not install this build over a stable production setup without a rollback plan.

## Uninstall and rollback

1. In ASFW, use **Delete** (Command-U), then restart if the driver does not detach.
2. Remove the app: `sudo rm -rf /Applications/ASFW.app`.
3. Optional: re-enable SIP. Restart into Recovery, run `csrutil enable`, and
   restart normally.

For the previous build 51 driver, see the `backup-20261103-build52` release
(`recovery-builds.tar.gz`). Follow [RESTORE-DIGI003.md](RESTORE-DIGI003.md) for
the restore steps.
