#!/bin/ksh
# verify.sh -- READ-ONLY health check of the cicapps install.   ksh /mnt/hbuser/cicapps-stage/verify.sh [--static|--runtime] [--dry-run]
#   --static   files: plugin dir vs the stage, EFS_RO read-only, HDD layout, modes, pools left (no process needed)
#   --runtime  (default: both) HmiMain up, the shim's boot hook ran, cicsup alive + heartbeat moving, entropy-pool, sshd listening,
#              the platform's app slots (cicprobe apps), the last supervisor log lines.
# Classification (CLAUDE.md 2): READ-ONLY only (ls, cmp, cat, pidin, netstat, statvfs; reads /dev/shmem/cicsup.pid).
# --dry-run is accepted for symmetry; this script never changes anything.
. /mnt/hbuser/cicapps-stage/lib.sh 2>/dev/null || { echo "lib.sh missing (/mnt/hbuser/cicapps-stage): run  cic car install  on your computer"; exit 1; }
MODE=all
for a in "$@"; do case "$a" in --static) MODE=static;; --runtime) MODE=runtime;; --dry-run) ;; *) echo "unknown option $a"; exit 2;; esac; done
BAD=0
ok()  { echo "OK    $*"; }
bad() { echo "FAIL  $*"; BAD=$((BAD + 1)); }
if [ $MODE != runtime ]; then
    if [ -d $TARGET ]; then
        for f in $PLUGIN_FILES; do
            if [ -f $STAGE/plugin/$f ]; then same $TARGET/$f $STAGE/plugin/$f && ok "plugin $f identical to the stage" || bad "plugin $f differs from the stage"
            else [ -f $TARGET/$f ] && ok "plugin $f present ($(fsize $TARGET/$f) B)" || bad "plugin $f missing"; fi
        done
    else bad "no plugin directory $TARGET"; fi
    efs_ro && ok "EFS_RO mounted read-only" || bad "EFS_RO is writable (run: $MOUNT -ur $EFS)"
    for f in $APPS/boot.sh $APPS/bin/cicsup $APPS/bin/cicprobe $APPS/bin/app.sh $APPS/etc/cicsup.conf $APPS/etc/version; do [ -f $f ] && ok "$f" || bad "missing $f"; done
    [ -f $APPS/etc/version ] && echo "INFO  installed:" $($GREP -E '^(platform|installer|installer_id)=' $APPS/etc/version)
    for d in $APPS/apps/*; do [ -f $d/app.conf ] && echo "INFO  app ${d##*/}$([ -e $d/DISABLE ] && echo ' (its kill switch DISABLE is present)')"; done
    [ -f $APPS/apps/status/app.conf ] || echo "NOTE  no status app (apps/status): the HMI shows no platform state (on your computer: cic car install status)"
    [ -e $APPS/DISABLE ] && echo "NOTE  kill switch $APPS/DISABLE is present: the supervisor does nothing"
    for f in sbin/sshd libexec/sshd-session libexec/sshd-auth bin/entropy-pool etc/sshd_config etc/ssh_host_ed25519_key etc/authorized_keys; do
        [ -f $SSHD_DIR/$f ] && ok "$SSHD_DIR/$f ($(fsize $SSHD_DIR/$f) B)" || bad "missing $SSHD_DIR/$f"; done
    [ -d $SSHD_DIR/empty ] && ok "privsep dir" || bad "missing $SSHD_DIR/empty"
    n=0; for f in $APPS/entropy/pool.*; do [ -f "$f" ] && n=$((n + 1)); done
    [ $n -gt 0 ] && ok "entropy: $n one-use pool file(s) left" || bad "entropy: no pool file left (sshd cannot serve after the next boot; refill from your computer)"
    [ $n -gt 0 ] && [ $n -lt 5 ] && echo "NOTE  entropy pool stock is low ($n)"
fi
if [ $MODE != static ]; then
    P=$($PIDIN 2>/dev/null)
    echo "$P" | $GREP HmiMain >/dev/null && ok "HmiMain running" || bad "HmiMain not running"
    SP=$($CAT /dev/shmem/cicsup.pid 2>/dev/null)
    if [ -n "$SP" ] && kill -0 $SP 2>/dev/null; then ok "cicsup running (pid $SP)"; else bad "cicsup not running"; fi
    echo "$P" | $GREP entropy-pool >/dev/null && ok "entropy-pool running" || bad "entropy-pool not running"
    echo "$P" | $GREP sshd >/dev/null && ok "sshd process present" || bad "sshd not running ($($GREP '^sshd=' /dev/shmem/cicsup.state 2>/dev/null))"
    $NETSTAT -an 2>/dev/null | $GREP '\.22 ' | $GREP LISTEN >/dev/null && ok "port 22 LISTEN" || bad "nothing listens on port 22"
    [ -x $APPS/bin/cicprobe ] && { echo "----- platform (shared memory, read-only)"; $APPS/bin/cicprobe apps | while read l; do echo "  $l"; done; }
    [ -f $APPS/log/cicsup.log ] && echo "----- last lines of $APPS/log/cicsup.log"
    [ -f $APPS/log/cicsup.log ] && { set -A L; i=0; while read l; do L[$((i % 12))]="$l"; i=$((i + 1)); done < $APPS/log/cicsup.log
        j=$((i > 12 ? i - 12 : 0)); while [ $j -lt $i ]; do echo "  ${L[$((j % 12))]}"; j=$((j + 1)); done; }
fi
[ $BAD = 0 ] && echo "VERIFY PASS" || echo "VERIFY: $BAD problem(s)"
exit $BAD
