#!/bin/sh
# tidemark's Linux and macOS logic on a fake sysfs, a fake ESP and a fake macOS setting, and the Windows side's record
# and decisions (no root, nothing on the machine is touched).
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

# 13. Windows changed it last: the same as with macOS
reset 100; state 80; rec limit=65 by=windows at=2000000000
out=$(sh "$TM" boot)
check "by=windows 65 wins at boot" [ "$(sysv)" = 65 ] && [ "$(kv limit "$T/state/limit")" = 65 ]
check "says that it was Windows" sh -c 'printf "%s" "$1" | grep -q "Windows changed it last"' _ "$out"
check "record stays Windows'" [ "$(kv by "$REC")" = windows ] && [ "$(kv at "$REC")" = 2000000000 ]
sh "$TM" set 75 >/dev/null
check "Linux' next record is newer than Windows', whose clock was ahead" [ "$(kv by "$REC")" = linux ] && [ "$(kv at "$REC")" = 2000000001 ]
reset 100; state 80; rec limit=65 by=beos at=5; sh "$TM" boot >/dev/null
check "a system nobody knows is not followed" [ "$(sysv)" = 80 ]
printf 'limit=65\r\nby=windows\r\nat=7\r\n' > "$REC"; echo 100 > "$B/charge_control_end_threshold"; sh "$TM" boot >/dev/null
check "a record with Windows line ends (an editor) is not misread" [ "$(sysv)" = 80 ]

# 14. macOS' agent, with a fake macOS setting
MAC=$T/mac; mkdir -p "$MAC/mirror"
cat > "$MAC/mcl" <<'X'
#!/bin/sh
F=$(dirname "$0")/limit
[ "$1" = set ] && { echo "$2" > "$F"; echo "set $2" >> "$F.log"; }
echo "limit=$(cat "$F") enabled=1"
X
chmod +x "$MAC/mcl"
agent() {  # $1 = mode; runs it and then does the root helper's part (outbox -> ESP -> mirror)
  HOME=$MAC TIDEMARK_MCL=$MAC/mcl TIDEMARK_MIRROR_DIR=$MAC/mirror TIDEMARK_OUTBOX=$MAC/outbox TIDEMARK_BOOTTIME=1000 \
    sh "$HERE/macos/tidemark-agent" "$1" >/dev/null 2>&1
  [ -f "$MAC/outbox" ] && mv "$MAC/outbox" "$MREC"; return 0
}
MREC=$MAC/mirror/charge-limit.txt; ST="$MAC/Library/Application Support/tidemark/state"
macos() {  # $1 = macOS' limit, $2/$3 = last synced limit and time, rest = the record
  echo "$1" > "$MAC/limit"; echo 2000 > "$MAC/mirror/pulled-at"; mkdir -p "$(dirname "$ST")"
  printf 'limit=%s\nat=%s\n' "$2" "$3" > "$ST"; shift 3; printf '%s\n' "$@" > "$MREC"
}
mlim() { cat "$MAC/limit"; }
macos 90 90 100 limit=80 by=windows at=101; agent login
check "macOS follows Windows" [ "$(mlim)" = 80 ] && [ "$(kv by "$MREC")" = windows ] && [ "$(kv applied_macos "$MREC")" = 80 ]
macos 90 90 100 limit=85 by=linux at=101; agent login
check "macOS follows Linux" [ "$(mlim)" = 85 ] && [ "$(kv by "$MREC")" = linux ]
macos 90 90 100 limit=62 by=windows at=101; agent login
check "macOS runs Windows' 62 as 80, the record keeps 62" [ "$(mlim)" = 80 ] && [ "$(kv limit "$MREC")" = 62 ] && [ "$(kv applied_macos "$MREC")" = 80 ]
agent login
check "macOS' second start does not turn 62 into 80" [ "$(kv limit "$MREC")" = 62 ] && [ "$(kv by "$MREC")" = windows ]
macos 90 90 100 limit=80 by=windows at=100; agent login
check "a record macOS has seen already is not taken again" [ "$(mlim)" = 90 ] && [ "$(kv by "$MREC")" = macos ] && [ "$(kv limit "$MREC")" = 90 ]
macos 90 90 100 limit=90 by=macos at=500; agent login
check "macOS remembers the record's time, not its own" [ "$(kv at "$ST")" = 500 ]
macos 95 90 100 limit=90 by=windows at=3000000000; agent tick
check "a change in macOS is newer than a record from a clock that was ahead" [ "$(kv by "$MREC")" = macos ] && [ "$(kv limit "$MREC")" = 95 ] &&
  [ "$(kv at "$MREC")" = 3000000001 ] && [ "$(kv at "$ST")" = 3000000001 ]
macos 90 90 100 limit=80 by=beos at=101; agent login
check "macOS does not follow a system nobody knows" [ "$(mlim)" = 90 ]

# 15. The root helper on macOS takes the records of all three systems and nothing else
sed -n '/^valid() {/,/^}/p' "$HERE/macos/tidemark-esp" > "$T/valid.sh"; . "$T/valid.sh"
ok_rec() { printf '%s\n' "$@" > "$T/v"; valid "$T/v"; }
check "helper: linux, macos, windows" eval 'ok_rec limit=80 by=linux at=1 && ok_rec limit=80 by=macos at=1 && ok_rec limit=80 by=windows at=1 applied_macos=80'
check "helper: refuses the rest" eval '! ok_rec limit=80 by=windows95 at=1 && ! ok_rec limit=8 by=windows at=1 && ! ok_rec limit=80 by=windows at=1 x=1'

# 16. Windows: record and decisions, and one version for all
if command -v "${CC:-cc}" >/dev/null 2>&1; then
  "${CC:-cc}" -std=c11 -Wall -Wextra -Werror -o "$T/test_record" "$HERE/tests/test_record.c" && "$T/test_record" > "$T/record.txt"; rc=$?
  check "Windows: record and decisions ($(tail -n 1 "$T/record.txt" 2>/dev/null))" [ $rc = 0 ]; grep FAIL "$T/record.txt"
else echo "--   Windows: record and decisions not checked (no C compiler)"; fi
ver=$(sed -n 's/^VERSION=//p' "$TM")
check "one version everywhere ($ver)" grep -q "TIDEMARK_VERSION \"$ver\"" "$HERE/windows/version.h"
check "one version everywhere (nix)" grep -q "version = \"$ver\"" "$HERE/nix/package.nix"

echo "== $pass passed, $fail failed"
[ $fail = 0 ]
