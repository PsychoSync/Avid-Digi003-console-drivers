# Private Digi003 recovery snapshot

This snapshot preserves the local Digi003 development state on 2026-11-03,
including the experimental build-52 device-clock-following transmitter.
It is a private working backup, not a qualified public release.

## What to retrieve

Clone the private repository, then download **all assets** from its
`backup-20261103-build52` release:

```sh
git clone https://github.com/PsychoSync/Avid-Digi003-console-drivers.git
cd Avid-Digi003-console-drivers
gh release download backup-20261103-build52 --repo PsychoSync/Avid-Digi003-console-drivers --dir recovery-assets
cd recovery-assets
shasum -a 256 -c SHA256SUMS
```

GitHub CLI authentication is required for private release downloads.
Do not publish this repository or its captures without a separate content review.

The source commit contains the driver, control app/Surface Lab, native-to-Mackie
adapter, tools, tests, build configuration, documentation and license notices.
Release archives supplement Git with signed candidate/rollback apps, deployment
records, investigation captures, helper programs and checkpoint summaries.
The inventory manifest identifies every included file by its original relative
location, byte size and SHA-256, with exclusions listed separately.

## Restore files

After verifying downloads, extract each `.tar.gz` into a separate recovery
directory, not over an active installation:

```sh
mkdir -p restored
tar -xzf recovery-builds.tar.gz -C restored
tar -xzf investigation-evidence.tar.gz -C restored
```

The archive roots are `project/`, `session-files/` and `checkpoints/`.
Copy the contents of `restored/project/build/` into this clone's `build/` if you
want the original relative layout used by deployment records. The generated
version header is also saved under `restored/project/ASFWDriver/Version/`.
Absolute paths inside historical logs/manifests refer to the original Mac;
adjust paths in helper sources before rebuilding them elsewhere.

`source-history.bundle` preserves the local Git refs and committed history:

```sh
git bundle verify recovery-assets/source-history.bundle
git clone recovery-assets/source-history.bundle recovered-history
```

The repository's `main` branch holds the final backup source snapshot.
The bundle additionally preserves other local refs as they existed at backup.

## Installed state at snapshot

- Installed app: `/Applications/ASFW.app`.
- Active driver: build **52**, version 0.6.0; universal **x86_64 + arm64e**.
- Signed driver SHA-256:
  `9e16c4f06424127934c87f41d7aa2de73fe8acad7e06381741a24eda96154983`.
- Digi003: default input/output/system output, 48 kHz, 18 channels each direction.
- Initial replay counters: over 319,000 packets, zero nominal fallback and zero
  host waits; committed lead about 1,000 packets. Long-run/audible qualification
  remains pending.
- Candidate: `build/digi003-candidate52/ASFW.app`.
- Immediate rollback:
  `build/digi003-deployment52/Installed-before-build52.app` (build 51).
- Build-51 driver SHA-256:
  `e7b74538ee8f5b3341d01ef2bc77c2fceb383bc8ecad3267cbb13bf19d1d20d1`.
- Older candidate/deployment apps are included for additional rollback options.

Keep apps intact while extracting; verify with
`codesign --verify --strict --deep path/to/ASFW.app`. These are **ad-hoc-signed,
local experimental** apps, not notarized installers. A replacement Mac's
security policy may reject them. No signing identities, private keys, passwords,
GitHub authorization tokens or provisioning profiles are backed up. Do not
assume another machine can activate these binaries unchanged.

Install through the ASFW app's normal system-extension workflow. Do not manually
copy anything into `/Library/SystemExtensions`. Install/activation may require
administrator approval and System Settings > General > Login Items & Extensions
> Driver Extensions. On the original Mac, upgrading left the old process
terminating; normal app Delete (Command-U), then Install (Command-I), followed
by approval, activated the new driver without reboot. Follow the app's recovery
guidance if detach fails.

## Rebuild and validate

Read [AGENTS.md](AGENTS.md), [project.yml](project.yml), and the
[Digi003 investigation notes](ASFWDriver/Audio/Protocols/Digi003/README.md).
Xcode with the DriverKit SDK, XcodeGen, CMake and a suitable signing setup are
required; use the repository's existing build/test instructions.
Build 52 used Debug configuration, DriverKit 25.5 SDK, deployment target 25.0,
`CURRENT_PROJECT_VERSION=52`, `ASFW_ENABLE_DIGI003_EXPERIMENTAL=1`,
`ASFW_DIGI003_AVID_LIFECYCLE=1`, and `ARCHS="x86_64 arm64e"`.
`ASFW_DIGI003_TX_RX_CADENCE` defaults to 1 only within experimental wiring.
Project settings remain sourced from `project.yml`; local experimental overrides
were passed to xcodebuild.

The control app was preserved from build 51, then bundled with the freshly built
52 dext and re-signed using the preserved working app/dext entitlements.
The candidate directories include those entitlement files and verification
records. A normal app rebuild is not guaranteed byte-identical.

Build 52 passed a two-hour simulated -67 ppm cadence test and focused packet,
driver-path and disabled-policy regressions. One existing FIFO stress timeout
also reproduces in the untouched pre-change binary. See the saved test logs and
verification record rather than treating this backup as hardware qualification.
Output safety latency remains approximately 211 ms at 48 kHz.

## Deliberate exclusions

- Proprietary Avid installers, binaries, extracted code/disassembly and reference
  research directories; these must be reacquired legally if needed.
- Credentials, signing secrets, Keychain material, and GitHub CLI authorization.
- Compiler objects, dependency caches, CMake build trees and other regenerable
  output. Signed recovery apps and selected diagnostic/build logs are retained.
- Raw chat/event databases, editor state, personal unrelated files and `.DS_Store`.

This backup cannot reproduce firmware/hardware state, macOS permissions, device
pairing, installed OS extensions, toolchains, DAW configuration or licensed Avid
software automatically. Keep an independent machine backup too.
