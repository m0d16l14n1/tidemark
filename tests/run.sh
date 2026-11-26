#!/bin/sh
# tidemark Linux logic on a fake sysfs and a fake ESP (no root, nothing on the machine is touched).
#   sh tests/run.sh
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
TM="$HERE/linux/tidemark"; pass=0; fail=0
export TIDEMARK_SYSFS=$T/sys TIDEMARK_ESP=$T/esp TIDEMARK_STATE=$T/state TIDEMARK_RUN=$T/run TIDEMARK_CONF=$T/none TIDEMARK_DT=$T/dt
B=$T/sys/class/power_supply/macsmc-battery; REC=$T/esp/aurora/charge-limit.txt

reset() {  # $1 = limit in the "firmware"
  rm -rf "$T/sys" "$T/esp" "$T/state" "$T/run"; mkdir -p "$B" "$T/sys/class/power_supply/macsmc-ac" "$T/esp"
  echo Battery > "$B/type"; echo "$1" > "$B/charge_control_end_threshold"; echo 75 > "$B/charge_control_start_threshold"
  echo 64 > "$B/capacity"; echo Charging > "$B/status"; echo '[auto] inhibit-charge' > "$B/charge_behaviour"
  echo Mains > "$T/sys/class/power_supply/macsmc-ac/type"; echo 1 > "$T/sys/class/power_supply/macsmc-ac/online"
}
rec() { mkdir -p "$(dirname "$REC")"; printf '%s\n' "$@" > "$REC"; }
state() { mkdir -p "$T/state"; printf 'limit=%s\nat=1\n' "$1" > "$T/state/limit"; }
kv() { sed -n "s/^$1=//p" "$2" 2>/dev/null | head -1; }
check() {  # name, condition...
  n=$1; shift
  if "$@"; then pass=$((pass + 1)); echo "ok   $n"; else fail=$((fail + 1)); echo "FAIL $n"; fi
}
sysv() { cat "$B/charge_control_end_threshold"; }

# 1. First boot, nothing anywhere, Linux at its default: nothing is shared (would switch off macOS's limit)
reset 100; sh "$TM" boot >/dev/null
check "first boot keeps 100, saves it" [ "$(sysv)" = 100 ] && [ "$(kv limit "$T/state/limit")" = 100 ]
check "first boot does not create a 'no limit' record" [ ! -e "$REC" ]

# 2. tidemark set 80: firmware, saved value and record
sh "$TM" set 80 >/dev/null
check "set 80 -> sysfs 80" [ "$(sysv)" = 80 ]
check "set 80 -> saved 80" [ "$(kv limit "$T/state/limit")" = 80 ]
check "set 80 -> record by=linux 80" [ "$(kv limit "$REC")" = 80 ] && [ "$(kv by "$REC")" = linux ]

# 3. macOS changed it last (by=macos 90): the next Linux boot takes 90 and leaves the record alone
reset 100; state 80; rec limit=90 by=macos at=2000000000
sh "$TM" boot >/dev/null
check "by=macos 90 wins at boot" [ "$(sysv)" = 90 ] && [ "$(kv limit "$T/state/limit")" = 90 ]
check "record stays macOS's" [ "$(kv by "$REC")" = macos ] && [ "$(kv at "$REC")" = 2000000000 ]

# 4. A change made in Linux by something else (KDE's Charge Limit writes sysfs): save shares it
echo 70 > "$B/charge_control_end_threshold"; sh "$TM" save >/dev/null
check "save: sysfs 70 -> saved + record by=linux 70" [ "$(kv limit "$T/state/limit")" = 70 ] && [ "$(kv by "$REC")" = linux ] && [ "$(kv limit "$REC")" = 70 ]

# 5. Linux's record that macOS applied as 80 (applied_macos): Linux keeps its own 70; the record is not rewritten
reset 100; state 70; rec limit=70 by=linux at=5 applied_macos=80
sh "$TM" boot >/dev/null
check "by=linux + applied_macos: Linux's 70 applied" [ "$(sysv)" = 70 ]
check "record untouched (applied_macos kept)" [ "$(kv applied_macos "$REC")" = 80 ] && [ "$(kv at "$REC")" = 5 ]

# 6. tidemark off is shared even without a record (the user asked for it)
reset 80; state 80; sh "$TM" off >/dev/null
check "off -> 100 everywhere" [ "$(sysv)" = 100 ] && [ "$(kv limit "$REC")" = 100 ] && [ "$(kv by "$REC")" = linux ]

# 7. Nothing is saved or shared while tidemark test runs
reset 80; state 80; rec limit=80 by=linux at=5; mkdir -p "$T/run"; : > "$T/run/test.active"
echo 85 > "$B/charge_control_end_threshold"; sh "$TM" save >/dev/null
check "save is a no-op during a test" [ "$(kv limit "$T/state/limit")" = 80 ] && [ "$(kv limit "$REC")" = 80 ]
rm -f "$T/run/test.active"

# 8. A broken macOS record is ignored
reset 100; state 75; rec limit=5 by=macos at=9
sh "$TM" boot >/dev/null
check "invalid by=macos record ignored, saved 75 used" [ "$(sysv)" = 75 ]

# 9. No ESP at all: Linux still applies and saves its own value
reset 100; state 85; rm -rf "$T/esp"; out=$(TIDEMARK_ESP=$T/missing sh "$TM" boot 2>&1)
check "no ESP: saved 85 applied" [ "$(sysv)" = 85 ]
check "no ESP: says so" sh -c 'printf "%s" "$1" | grep -q "not a directory\|no ESP"' _ "$out"

# 10. Input checks and status
reset 80; state 80
check "set 5 refused" sh -c "! sh '$TM' set 5 >/dev/null 2>&1"
check "set abc refused" sh -c "! sh '$TM' set abc >/dev/null 2>&1"
check "bare number = set" sh -c "sh '$TM' 85 >/dev/null && [ \"\$(cat '$B/charge_control_end_threshold')\" = 85 ]"
check "status runs" sh -c "sh '$TM' status | grep -q '^Limit      stop at 85 %'"

# 11. The second boot after macOS wins does not flip back (record still by=macos, same value)
reset 100; state 90; rec limit=90 by=macos at=7; sh "$TM" boot >/dev/null; sh "$TM" save >/dev/null
check "stable after adopting macOS's value" [ "$(sysv)" = 90 ] && [ "$(kv by "$REC")" = macos ]

# 12. Installer into a staging root
D=$T/destdir; DESTDIR=$D sh "$HERE/install.sh" install >/dev/null 2>&1
check "install.sh DESTDIR: files" [ -x "$D/usr/local/bin/tidemark" ] && [ -f "$D/etc/systemd/system/tidemark.service" ] && [ -f "$D/etc/tidemark.conf" ]
check "install.sh DESTDIR: placeholders filled" sh -c "! grep -q @ '$D'/etc/systemd/system/tidemark*"
DESTDIR=$D sh "$HERE/install.sh" uninstall --purge >/dev/null 2>&1
check "uninstall --purge removes them" [ ! -e "$D/usr/local/bin/tidemark" ] && [ ! -e "$D/etc/systemd/system/tidemark.service" ] && [ ! -e "$D/etc/tidemark.conf" ]

echo "== $pass passed, $fail failed"
[ $fail = 0 ]
