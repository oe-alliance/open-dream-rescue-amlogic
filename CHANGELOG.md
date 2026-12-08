# Open Dream Rescue changelog

## 1.2 — 2026-12-08

### System console
- A live **System health** card and page for uptime, load, memory, rescue RAM, temperature and boot-menu state.
- A downloadable **support bundle** with versions, kernel messages, mounts, partitions, network state, the bootconfig snapshot and recent ODR logs.
- **Gateway** and **DNS/Internet** tests from the receiver, with the result kept in the normal operation log.
- **Boot-menu editor** for the internal GPT rescue: default, move up/down, rename, delete, raw configuration, validation and a copy of the previous file.
- **TV tools**: a read-only framebuffer snapshot (BMP) and a virtual remote that uses the same focus and confirmation rules as the physical remote.
- **Shut down** action when running from the Recovery SD.

### Libraries and persistence
- Persistent **image library** on `dreambox-data`: save checked images, verify every component, install later without another download and delete entries.
- **Backup library**: completed image and settings backups are stored on `dreambox-data`, downloadable, deletable and restorable into a confirmed GPT slot.
- Full-image restore reformats the target and verifies its kernel; settings restore keeps the image and verifies the existing kernel.
- Persistent **operation history** with the last 100 summaries (UTC time, action, state and target); full job logs remain in RAM.
- Wi-Fi setup keeps the scan on the TV wizard and keeps that wizard visible if the first scan is slow or empty. The hotspot web form remains a manual fallback.

### Web interface
- A **THAMER 7-inspired** graphite/orange theme across the browser console and TV UI, with rounded glass cards, orange focus/actions and Open Sans typography.
- **PWA** manifest, icons and a service-worker shell for secure contexts (HTTPS or localhost).
- **QR codes** for the ODR hotspot Wi-Fi details and for the rescue address on a home network.
- **Copy buttons** for the hotspot SSID/password/address and the home-network URL.
- New System navigation section with health, boot menu, TV tools, library, history and support pages.

### Platform
- Version bump to 1.2 across the UI, web API, build outputs and image verifier.
- Static `odr-menu-edit`, `odr-screenshot`, `odr-library`, `odr-restore` and `odr-history` helpers.
- The TV platform accepts one-button remote requests through `/run/odr/remote-request`; OK never repeats.
- Lighttpd serves `.js` and `.webmanifest` with the correct content types.

### Safety
- The boot-menu write path is root-only, checks the internal eMMC identity, refuses a mounted or ambiguous data partition, keeps a hashed copy of the previous menu and verifies the written file.
- Image and backup libraries avoid mounting `dreambox-data` into the web server; each operation opens a short read-only or clean read-write window.
- Library components and restored archives are verified before use. Full-image restore requires explicit confirmation and a verified GPT slot.
- Support bundles stay in rescue RAM and are replaced by the next bundle.
- Virtual remote presses are explicit and separately logged; they cannot perform a bulk action.
- The screenshot helper is read-only and refuses unsupported framebuffer formats.

## 1.1
- Home-Wi-Fi client mode and the TV Wi-Fi setup wizard, including the 5 GHz association fix.
- Eight-bit Roboto TV fonts, the night-console web dashboard and the safe-area TV control bar.
