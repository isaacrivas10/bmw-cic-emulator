# boot.sh -- started once per boot by the platform shim's launcher (/bin/ksh, own process, fds closed, priority 9), never by the boot path.
# Kill switch first; then exec the supervisor.  Edit freely over ssh/FTP: it lives on the HDD (no flash write).
# Each log line is its own open-append-close: a file left open across a reset lost its appended lines in the emulator's
# flash file system (rehearsal fault suploop), so neither this shell nor cicsup keeps boot.log open.
B=/mnt/hbuser/cicapps; L=$B/log/boot.log
exec </dev/null >/dev/null 2>&1
echo "boot.sh pid $$ uptime_ms $($B/bin/cicprobe ms 2>/dev/null)" >>$L
[ -e $B/DISABLE ] && { echo "DISABLE present: nothing started" >>$L; exit 0; }
[ -x $B/bin/cicsup ] || { echo "no $B/bin/cicsup" >>$L; exit 0; }
# an app install that a loss of power broke: the old version back in its place (renames only; swap/ is gone after a finished one)
[ -d $B/swap ] && /bin/ksh $B/bin/app.sh recover
exec $B/bin/cicsup $B
