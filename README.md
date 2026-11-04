# Open Dream Rescue 1.0 für Dreambox One und Two

ODR ist das eigenständige Recovery-System für die beiden Amlogic-Dreamboxen. Ein Offline-Build erzeugt für **jedes** Modell ein Android-Bootimage für das interne Rescue und ein eigenes bootfähiges Recovery-SD-Image. Der Build läuft auf einem x86-64-Linux-Host und benötigt keine angeschlossene Box.

## Ideensammlung für ODR 1.1

- **WLAN im Rescue:** One und Two sollen einen eigenen Access Point bereitstellen, damit Handy oder PC auch ohne LAN-Kabel auf das Webinterface zugreifen können. SSID, Passwort und Webadresse sollen am HDMI angezeigt werden. Die Box vergibt die IP-Adresse per DHCP. Ein Name über mDNS ist optional. Beim Test auf beiden Modellen auch die 32-MiB-Grenze des internen Rescue prüfen.
- **Recovery-SD herunterfahren:** Wer ODR von der Recovery-SD gestartet hat, soll die Box über einen Button **Shut down** ausschalten können, um danach die Karte zu entnehmen.

## Firmware vor der GPT-Umstellung (ODR 1.0, Build v41)

Die Recovery-SD gibt die GPT-Umstellung nur frei, wenn der modellgerechte Original-U-Boot aktuell ist und der Frontprozessor auf der One **1.15**, auf der Two **1.14** meldet. Andernfalls führt der Hinweis zu **Maintenance → Device firmware**. Firmware dort im internen ODR oder auf der Recovery-SD herunterladen, separat bestätigen und die Rückleseprüfung abwarten. Anschließend GPT erneut öffnen. Das Bestätigen der GPT-Umstellung löst kein Firmware-Update aus.

Im Legacy-Layout prüft ODR sowohl die ersten 4 MiB der geprüften internen Dream-MPT als auch die separate eMMC-Hardwarepartition `boot0`. Für das manuell bestätigte Firmware-Update muss die alte Version nicht in Dreams Hashliste stehen. Ein unbekannter Hash wird als aktualisierbar angezeigt. Auf Legacy-Geräten bereitet ODR ein leeres oder unbekanntes `boot0` zuerst aus dem werksseitigen Bootbereich und dem geprüften neuen U-Boot vor. Das Update verlangt eine eindeutig identifizierte Box, den passenden signierten Original-Download und einen lesbaren internen Zielbereich. Widersprüchliche Modelle und Lesefehler sperren den Schreibvorgang. Der Firmware-Updater sichert geänderte Bootbereiche im RAM unter `/run/odr/bootloader-backup-*/` und prüft sie nach dem Schreiben. Im GPT-Layout prüft er U-Boot ausschließlich in `boot0`.

## Aufbau

| Pfad | Aufgabe |
|---|---|
| `sources/ui/` | HDMI-/Display-Oberfläche, Fernbedienung, Schriften und UI-Tests |
| `sources/web/`, `files/` | Weboberfläche, CGI, init und Laufzeitkonfiguration |
| `backend/` | C-Programme für Upload und OTA, Slotinstallation, Bootkonfiguration, Firmware, Recovery-SD und System-SD |
| `sources/dream/` | Quellcode für `to-the-rescue` |
| `recipes/`, `conf/`, `classes/` | Unabhängige BitBake-Konfiguration und das Rezept `odr-rescue_1.0.bb` |
| `tools/` | AOSP-Bootimage-Werkzeuge und Erzeugung der Recovery-SD |
| `installer/` | Shell-Vorlage und C-Quellen des getrennt verteilten Installers |
| `vendor/manifest.sha256` | Festgelegte Prüfsummen der externen Dream-Eingaben |

## 1. Buildhost vorbereiten

Benötigt wird ein **Linux-Dateisystem** mit genügend Platz für einen eigenen Buildbaum, einem normalen Buildbenutzer und einer vorbereiteten OpenATV-8.1-Umgebung für `dms922x`. Der Build verwendet deren AArch64-Cross-GCC, Binutils, libgcc, Linux-UAPI-Header, `qemu-aarch64` und BitBake. Die Linux-Hosttests verwenden gcc, make, GNU tar, gzip, xz, bzip2, cpio, fakeroot, pkg-config, autoconf, automake, libtool und die Hostbibliothek libarchive mit SONAME `libarchive.so.13`. Außerdem müssen Git, Node.js und Python 3 vorhanden sein. Verwende die zur OE-Umgebung passende Python-/BitBake-Version.

Auf dem Projektbuilder sind die beiden entscheidenden OE-Verzeichnisse:

```sh
export ATV=/home/oe1/atv8.1/build-enviroment
export BITBAKE_ROOT="$ATV/bitbake"
export OE_COMPONENTS="$ATV/builds/openatv/release/dms922x/tmp/sysroots-components"
test -x "$BITBAKE_ROOT/bin/bitbake"
test -x "$OE_COMPONENTS/x86_64/gcc-cross-aarch64/usr/bin/aarch64-oe-linux/aarch64-oe-linux-gcc"
test -x "$OE_COMPONENTS/x86_64/qemu-native/usr/bin/qemu-aarch64"
```

Ist `sysroots-components` noch leer, zuerst im regulären OpenATV-Build die Toolchain für `dms922x` und die Rezepte für `libgcc`, `linux-libc-headers` sowie `qemu-native` bauen. ODR selbst ist ein separat aufgerufenes Offline-Rezept.

## 2. Dream-Dateien und Quellarchive bereitstellen

Der Userspace wird aus Quellen gebaut. Kernel und Module müssen dagegen zum erhaltenen Original-Loader #124 passen. Die vorbereitete lokale Arbeitskopie enthält die folgenden Eingaben. Nach einem Git-Klon sind sie aus dem eigenen Projekt-/Firmwarearchiv beizustellen:

| Dateien im Vendor-Verzeichnis | Herkunft |
|---|---|
| `kernel.gz`, `kernel.config` | Kernel und Konfiguration des Loader #124 |
| `dreamone.dtb`, `dreamtwo.dtb` | `boot/` im ausgepackten Original-Rootfs |
| `lib/modules/4.9/extra/…` | Originalmodule für stb-core, boxsec, fp-dev, ble, dreambox_rc2 und lcd, mit Unterverzeichnissen wie im Manifest |
| `dreamone/{fip.bin,u-boot.bin}`, `dreamtwo/{fip.bin,u-boot.bin}` | je Modell die erhaltenen signierten Bootdateien |

Standardpfad ist `vendor/` im Checkout. Alternativ `ODR_VENDOR=/absoluter/pfad` setzen. Zur Kontrolle:

```sh
repo=$(pwd -P)
export ODR_VENDOR="${ODR_VENDOR:-$repo/vendor}"
(cd "$ODR_VENDOR" && sha256sum -c "$repo/vendor/manifest.sha256")
```

Für einen Dateitest wird zusätzlich der bekannte ältere Two-Bootloader benötigt. Standard ist `backend/fixtures/uboot-dreamtwo-known-old.bin`. Mit `ODR_OLD_UBOOT` kann auf die erhaltene Datei `pack-libreelec-for-dreambox/extboot/uboot_dreamtwo.bin` verwiesen werden. SHA-256: `aa50e1ca29a346d1d6d31ffe65b652bcb6c3f26c264cdcc8eeb88792c702dc2b`. Diese Testdatei wird nicht ins Rescue installiert. Einzelheiten stehen in [VENDOR-NOTICE.txt](VENDOR-NOTICE.txt).

Lege die Offline-Quellen in einem lokalen Archiv ab. `ODR_ARCHIVES` muss `busybox-1.37.0.tar.bz2`, `lighttpd-1.4.85.tar.xz` und `musl-1.2.5.tar.gz` enthalten. `ODR_TOOLS_ARCHIVES` enthält die zehn exakt benannten Pakete aus [recovery-tools.sha256](recovery-tools.sha256), u. a. libarchive, OpenSSL, curl, dosfstools, util-linux und e2fsprogs. Beide Variablen dürfen dasselbe Verzeichnis bezeichnen. OE-Downloadcache oder unveränderte Upstream-Archive verwenden. Die Prüfsummen kontrolliert der Build vor dem Auspacken.

```sh
export ODR_ARCHIVES=/pfad/zu/offline-archives
export ODR_TOOLS_ARCHIVES=/pfad/zu/recovery-tool-archives
(cd "$ODR_TOOLS_ARCHIVES" && sha256sum -c "$repo/recovery-tools.sha256")
```

Auf dem Projektbuilder `.112` lagen die geprüften Archive bei diesem Build unter `/home/oe1/odr-rescue-1.0-20261101/offline-archives` und `/home/oe1/odr-rescue-1.0-20261101/recovery-tool-archives`. Diese beiden Verzeichnisse können direkt als `ODR_ARCHIVES` und `ODR_TOOLS_ARCHIVES` verwendet werden.

## 3. Eigenständigen Build starten

Im Repository-Stamm ausführen, nachdem die Variablen aus den vorigen Abschnitten gesetzt sind:

```sh
set -e
repo=$(pwd -P)
work=$(mktemp -d "$HOME/odr-amlogic.XXXXXXXX")
node prepare-bundle.cjs "$work/input"
(cd "$work/input" && sha256sum -c inputs.sha256 >/dev/null)
export ODR_BUILD="$work/build"
export ODR_JOBS=4
sh "$work/input/run-bitbake.sh"
```

Der erste Schritt kopiert die zum Build gehörenden Git-Dateien aus dem Arbeitsbaum und verifiziert die externen Dream-Dateien gegen die festgelegten Hashes. Neue Quelldateien vorher mit `git add` erfassen. Das erzeugte Bundle enthält `inputs.sha256` und kann auch separat auf einen Linux-Builder übertragen werden. `run-bitbake.sh` legt die Konfiguration im neuen `ODR_BUILD` an, setzt `BB_NO_NETWORK=1` und ruft nur `bitbake odr-rescue` auf. Für jeden Neubau ein frisches Arbeitsverzeichnis verwenden.

Ohne Cache baut das Rezept musl und die statischen Recovery-Werkzeuge aus den Quellarchiven. Für wiederholte Builds kann `ODR_MUSL_CACHE` auf einen bereits erfolgreich erzeugten AArch64-musl-Präfix zeigen. `ODR_TOOLS_CACHE` erwartet den zum selben Toolchainstand gehörenden Recovery-Tools-Baum mit `rootfs/` und `deps/`. Das sind optionale Beschleunigungen. Bei Toolchain- oder Versionswechsel ohne diese Caches beginnen.

## 4. Ergebnisse prüfen

```sh
deploy="$ODR_BUILD/deploy"
(cd "$deploy" && sha256sum -c SHA256SUMS && cat sizes.txt)
for model in one two; do
    node "$work/input/verify-image.cjs" "$deploy/odr-rescue-1.0-dream$model.bootimg" "dream$model" internal
    node "$work/input/verify-image.cjs" "$deploy/odr-recovery-1.0-dream$model.bootimg" "dream$model" sd-recovery
    node "$work/input/verify-sd.cjs" "$deploy/odr-recovery-1.0-dream$model.sdimg" "$model" recovery "$deploy/odr-recovery-1.0-dream$model.bootimg"
done
```

* `odr-rescue-1.0-dream{one,two}.bootimg` sind die vollständigen modellgebundenen Images für das interne Rescue. Die Größenprüfung setzt eine Grenze von 33.554.432 Byte.
* `odr-recovery-1.0-dream{one,two}.sdimg` sind eigenständige Recovery-SD-Abbilder mit FIP und SD-Bootprofil. Das zugehörige `odr-recovery-…bootimg` liegt ebenfalls in `deploy/`.
* `odr-rescue-1.0.cpio.gz` ist nur das gemeinsame initramfs. Das Android-Bootimage enthält zusätzlich den Kernel und den DTB der jeweiligen Box.

Host- und QEMU-Tests laufen während der Kompilierung. Unter `$ODR_BUILD/tmp/work/odr-rescue-1.0/build/out/` liegen u. a. Compiler-, UI-, Backend- und ELF-Prüfprotokolle. Fehler in BitBake erscheinen auch im jeweiligen `temp/log.do_compile`. Ein erfolgreicher Dateitest ersetzt keinen Kaltstart auf One oder Two.

Die Webtests laufen ohne Cross-Compiler direkt aus dem Checkout. Die CGI-Tests verwenden eine simulierte Gerätebelegung und eine lokale POSIX-Shell. Die Testdateien werden nicht ins Rescue gepackt:

```sh
node --test sources/web/tests/*.test.mjs
```

## Installer separat erzeugen

Der gemeinsame Shell-Installer für ein laufendes DreamOS-/Community-Image wird separat vom Rescue gebaut. `installer/build.sh` benötigt einen statisch linkenden AArch64-musl-Compiler und das passende Strip. Nach einem vollständigen Build ohne musl-Cache z. B.:

```sh
CC="$ODR_BUILD/tmp/work/odr-rescue-1.0/build/musl/bin/musl-gcc" \
STRIP="$OE_COMPONENTS/x86_64/binutils-cross-aarch64/usr/bin/aarch64-oe-linux/aarch64-oe-linux-strip" \
sh "$repo/installer/build.sh" "$work/installer"
```

Das Ergebnis ist `$work/installer/install-odr.sh`. Bei einem musl-Cache dessen Compiler verwenden. Registry und Release-Binärdateien liegen im separaten Distributionsrepository `oe-alliance/bootmenu`. Die Nutzeranleitungen liegen unter [docs/phpbb](docs/phpbb/).

## Fehler eingrenzen

* **Wrong SHA-256 / fehlende Vendor-Datei**: Dateipfad aus der Fehlermeldung mit dem Manifest vergleichen. FIP, U-Boot und DTB sind modellgebunden.
* **Compiler oder QEMU fehlt**: Die geprüften Werkzeuge müssen aus denselben OE-8.1-Komponenten kommen. Ein nativer x86-GCC allein kann das Ziel nicht bauen.
* **Fehlende statische Bibliothek**: `ODR_TOOLS_ARCHIVES` und dessen Hashliste kontrollieren. Bei wiederverwendeten Präfixen prüfen, ob `deps/` und `rootfs/` aus demselben Build stammen.
* **Image überschreitet 32 MiB**: Im Build die Größen des initramfs und der statischen Programme untersuchen. Die Deploy-Prüfung akzeptiert nur passende interne Bootimages.
