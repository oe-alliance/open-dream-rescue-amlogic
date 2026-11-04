#!/bin/sh
set -eu
parser=$1
expect() {
  expected=$1 status=$2 input=$3
  actual_status=0
  actual=$(sh "$parser" "$input") || actual_status=$?
  test "$actual" = "$expected" && test "$actual_status" = "$status"
}
expect internal 0 'root=/dev/ram0 odr.sd_abi=1 odr.boot=internal'
expect 'sd-recovery one' 0 'odr.sd_abi=1 odr.boot=sd odr.model=one'
expect 'sd-recovery two' 0 'odr.model=two odr.boot=sd odr.sd_abi=1'
expect unknown 1 'root=/dev/ram0'
expect unknown 1 'odr.sd_abi=1 odr.boot=sd'
expect unknown 1 'odr.sd_abi=2 odr.boot=sd odr.model=one'
expect unknown 1 'odr.sd_abi=1 odr.boot=sd odr.model=one odr.boot=internal'
expect unknown 1 'odr.sd_abi=1 odr.boot=sd odr.model=one odr.model=two'
expect unknown 1 'odr.sd_abi=1 odr.boot=internal odr.model=one'
expect unknown 1 'odr.sd_abi=1 odr.boot=sd odr.model=../../../etc/passwd'
printf 'PASS boot profile: internal/One/Two, absent/duplicate/conflicting/unknown markers rejected\n'
