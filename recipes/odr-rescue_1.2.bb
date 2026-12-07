SUMMARY = "Open Dream Rescue 1.2 - standalone offline recovery images"
LICENSE = "GPL-2.0-only & GPL-3.0-only & LGPL-2.1-only & MIT & BSD-3-Clause & Apache-2.0 & CLOSED"
# CLOSED is the explicitly preserved Dream kernel-driver blob set.
# No dependencies from an ordinary ATV image; this recipe is invoked manually.
EXCLUDE_FROM_WORLD = "1"

do_compile[dirs] = "${WORKDIR}"
do_compile[cleandirs] = "${B}"
do_compile[file-checksums] = "${ODR_SOURCE}/inputs.sha256:True ${ODR_SOURCE}/build.sh:True"
do_compile() {
    ODR_SOURCE="${ODR_SOURCE}" ODR_WORK="${B}" \
    ODR_ARCHIVES="${ODR_ARCHIVES}" OE_COMPONENTS="${OE_COMPONENTS}" \
    ODR_MUSL_CACHE="${ODR_MUSL_CACHE}" ODR_JOBS="${ODR_JOBS}" \
    ODR_TOOLS_CACHE="${ODR_TOOLS_CACHE}" ODR_TOOLS_ARCHIVES="${ODR_TOOLS_ARCHIVES}" \
    ODR_WIFI_CACHE="${ODR_WIFI_CACHE}" ODR_WIFI_ARCHIVES="${ODR_WIFI_ARCHIVES}" \
    sh "${ODR_SOURCE}/build.sh"
}

do_deploy[dirs] = "${DEPLOY_DIR_IMAGE}"
do_deploy() {
    cp -a "${B}/out/." "${DEPLOY_DIR_IMAGE}/"
}
do_build() {
    test -s "${DEPLOY_DIR_IMAGE}/odr-rescue-1.2-dreamone.bootimg"
    test -s "${DEPLOY_DIR_IMAGE}/odr-rescue-1.2-dreamtwo.bootimg"
    test -s "${DEPLOY_DIR_IMAGE}/odr-recovery-1.2-dreamone.sdimg"
    test -s "${DEPLOY_DIR_IMAGE}/odr-recovery-1.2-dreamtwo.sdimg"
}
addtask compile before do_deploy
addtask deploy after do_compile before do_build
