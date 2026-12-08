# Open Dream Rescue changelog

## Unreleased
- Persistent image library on `dreambox-data`: save checked images, verify components, install later, delete.
- Backup library: completed backups are stored on `dreambox-data`, downloadable, deletable and restorable (full image or settings) into a confirmed GPT slot.
- Boot-menu row actions: default, move up/down, rename and delete, with the raw editor kept for advanced changes.
- Recovery-SD **Shut down** action.
- Persistent operation history (last 100 summaries) on `dreambox-data`.
- Keep the Wi-Fi scan on the TV wizard and keep the wizard visible if the first scan is slow or empty.
- Give the first scan more time, retry-friendly status text and log the failure reason.
- The hotspot web form no longer duplicates the TV scan list; it remains a manual fallback.

## 1.2 — 2026-12-08

### System console
- A live **System health** card and page for uptime, load, memory, rescue RAM, temperature and boot-menu state.
- A downloadable **support bundle** with versions, kernel messages, mounts, partitions, network state, the bootconfig snapshot and recent ODR logs.
- **Gateway** and **DNS/Internet** tests from the receiver, with the result kept in the normal operation log.
- **Boot-menu editor** for the internal GPT rescue: review the U-Boot entries, edit titles/order/default/timeout, validate the configuration and keep the previous file.
- **TV tools**: a read-only framebuffer snapshot (BMP) and a virtual remote that uses the same focus and confirmation rules as the physical remote.

### Web interface
- **PWA** manifest, icons and a service-worker shell for secure contexts (HTTPS or localhost).
- **QR codes** for the ODR hotspot Wi-Fi details and for the rescue address on a home network.
- **Copy buttons** for the hotspot SSID/password/address and the home-network URL.
- Wi-Fi setup mode shows the cached scan list with signal and security.
- New System navigation section with health, boot menu, TV tools and support pages.

### Platform
- Version bump to 1.2 across the UI, web API, build outputs and image verifier.
- Static `odr-menu-edit` and `odr-screenshot` helpers; the latter reads `/dev/fb0` without changing the display mode.
- The TV platform accepts one-button remote requests through `/run/odr/remote-request`; OK never repeats.
- Lighttpd serves `.js` and `.webmanifest` with the correct content types.

### Safety
- The boot-menu write path is root-only, checks the internal eMMC identity, refuses a mounted or ambiguous data partition, keeps a hashed copy of the previous menu and verifies the written file.
- Support bundles stay in rescue RAM and are replaced by the next bundle.
- Virtual remote presses are explicit and separately logged; they cannot perform a bulk action.
- The screenshot helper is read-only and refuses unsupported framebuffer formats.

## 1.1
- Home-Wi-Fi client mode and the TV Wi-Fi setup wizard, including the 5 GHz association fix.
- Eight-bit Roboto TV fonts, the night-console web dashboard and the safe-area TV control bar.
