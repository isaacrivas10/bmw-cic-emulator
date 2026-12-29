# lib.sh -- shared by install.sh / uninstall.sh / verify.sh.  POSIX ksh (QNX 6.3.2 ksh), run as root from a telnet or ssh shell.
# Absolute tool paths only: the unit's PATH is effectively empty (car/tools/SSH-HANDOFF.md section 0).  Car paths, all proven present
# on this unit (docs/research/SSH-ON-CIC.md C6, archive/analysis/boot/ifs-directory-listing.txt, the EFS_RO dump).
CAT=/bin/cat; CP=/bin/cp; MV=/bin/mv; MKDIR=/bin/mkdir; MOUNT=/bin/mount; SYNC=/bin/sync; KSH=/bin/ksh
RM=/usr/bin/rm; TOUCH=/usr/bin/touch; PIDIN=/usr/bin/pidin
LS=/mnt/EFS_RO/bin/ls; SLEEP=/mnt/EFS_RO/bin/sleep
CHMOD=/mnt/EFS_RO/opt/bin/chmod; CMP=/mnt/EFS_RO/opt/bin/cmp; GREP=/mnt/EFS_RO/opt/bin/grep
NETSTAT=/usr/bin/netstat; [ -x $NETSTAT ] || NETSTAT=/mnt/EFS_RO/opt/bin/netstat

# ---- fixed locations (never derived from input) ----
STAGE=/mnt/hbuser/cicapps-stage          # what `cic car` uploaded over FTP (HDD)
APPS=/mnt/hbuser/cicapps                 # the platform on the HDD: supervisor, boot.sh, app.sh, config, logs, entropy pools, apps/
SSHD_DIR=/mnt/hbuser/openssh             # the car-proven sshd layout (compiled-in prefix; car/tools/SSH-HANDOFF.md)
EFS=/mnt/EFS_RO
PLUGINS=/mnt/EFS_RO/Hmi/data/ro/Plugins
PDIR=APP                                 # 3 characters: only 3-character plugin directories were seen to load (native-app-architecture.md 1.1)
TARGET=/mnt/EFS_RO/Hmi/data/ro/Plugins/APP   # the platform shim (car/platform): the only plugin, for every app
PLUGIN_FILES="CicApps.manifest CicApps.xml CicApps.so"
PROBE=$STAGE/bin/cicprobe; [ -x $PROBE ] || PROBE=$APPS/bin/cicprobe

DRY=0; YES=0; LOG=/dev/null
say()  { echo "$*"; echo "$*" >> $LOG; }
die()  { say "ABORT: $*"; say "Nothing further was changed by this step."; exit 1; }
# act DESCRIPTION CMD ARGS... : every change goes through here, so --dry-run prints exactly what would run
act() {
    typeset d="$1"; shift
    if [ $DRY = 1 ]; then say "DRY-RUN  [$d]  $*"; return 0; fi
    say "RUN      [$d]  $*"
    "$@"
}
ms() { $PROBE ms 2>/dev/null || echo 0; }
fsize() { $PROBE size "$1" 2>/dev/null || echo -1; }
same() { $CMP "$1" "$2" >/dev/null 2>&1; }       # byte compare (no hash tool on the unit)
confirm() {   # confirm "question" "EXPECTED-ANSWER"
    if [ $YES = 1 ]; then say "CONFIRM  $1 -> pre-answered by -y"; return 0; fi
    echo "$1"; echo "Type $2 to continue, anything else aborts:"
    read ans
    [ "$ans" = "$2" ] || die "not confirmed"
    echo "CONFIRM  $1 -> $ans" >> $LOG
}
efs_ro() { [ "$($PROBE ro $EFS 2>/dev/null)" = 1 ]; }
# Your computer holds a copy of exactly the live Plugins tree (CLAUDE.md G2 "Before"): `cic car` fetched every file over FTP, read it
# back from your computer's disk and wrote RECEIPT ("FNV SIZE RELPATH" per file).  READ-ONLY here: every live file has the size and the FNV-1a 64
# of your computer's copy (cicprobe fnv), and the live tree holds no other file.  Run before every EFS_RO window; 1 = refuse the window.
RECEIPT=$STAGE/plugins-backup.txt
nfiles() {   # nfiles DIR : regular files below DIR (depth <= 4)
    typeset s c=0
    for s in $1/* $1/.*; do
        case "${s##*/}" in .|..|'*'|'.*') continue;; esac
        if [ -d "$s" ]; then c=$((c + $(nfiles $s))); elif [ -e "$s" ]; then c=$((c + 1)); fi
    done
    echo $c
}
backup_check() {
    typeset fnv sz rel n=0 live mac
    [ -f $RECEIPT ] || { say "no $RECEIPT: the Plugins tree is not backed up to your computer (on your computer: cic car install / uninstall takes it)"; return 1; }
    while read fnv sz rel; do
        case "$fnv" in ''|\#*) continue;; esac
        case "/$rel/" in */../*|//*) say "backup check: bad path $rel in $RECEIPT"; return 1;; esac
        [ -f "$PLUGINS/$rel" ] || { say "backup check: $rel is in your computer's copy but not on the unit"; return 1; }
        [ "$(fsize $PLUGINS/$rel)" = "$sz" ] || { say "backup check: $rel is $(fsize $PLUGINS/$rel) B on the unit, $sz B in your computer's copy"; return 1; }
        [ "$($PROBE fnv $PLUGINS/$rel $sz)" = "$fnv" ] || { say "backup check: $rel differs from your computer's copy (FNV-1a 64)"; return 1; }
        n=$((n + 1))
    done < $RECEIPT
    live=$(nfiles $PLUGINS)
    [ $n -gt 0 ] && [ "$live" = $n ] || { say "backup check: $live files in $PLUGINS, $n in your computer's copy"; return 1; }
    mac=$($GREP '^# mac ' $RECEIPT | { read h m p rest; echo $p; })
    say "Plugins backup on your computer matches the live tree: $n files, each size + FNV-1a 64 equal (copy: $mac)"
    return 0
}
# G2 window: mount -uw ... always followed by sync + mount -ur, also when a step inside failed, and also when the script is stopped
# inside the window: a dropped telnet/ssh session (HUP, PIPE), Ctrl-C (INT), TERM, or any exit (die) runs g2_abort through the trap
# that g2_open sets and g2_close clears.  g2_abort runs the caller's G2_UNDO (install.sh: remove what this run created, so no
# half-written plugin directory is left for the next boot), then sync + mount -ur, and writes to the log only (the terminal may be gone).
G2_WIN=0; G2_UNDO=:
g2_abort() {
    trap '' HUP INT TERM PIPE; trap - EXIT
    [ $G2_WIN = 1 ] || exit 1
    exec >>$LOG 2>&1
    echo "FLASH TRAP: stopped inside the window: undo this run's files, sync, EFS_RO read-only"
    [ $DRY = 1 ] || { $G2_UNDO; $SYNC; $MOUNT -ur $EFS; }
    G2_WIN=0
    [ $DRY = 1 ] || { efs_ro && echo "FLASH TRAP: EFS_RO is read-only again" || echo "FLASH TRAP: WARNING: EFS_RO is NOT read-only: run  $MOUNT -ur $EFS  now"; }
    exit 1
}
g2_open()  { act "flash: sync before it is opened" $SYNC; trap g2_abort EXIT HUP INT TERM PIPE
             act "flash: EFS_RO read-write (window opens)" $MOUNT -uw $EFS || { trap - EXIT HUP INT TERM PIPE; return 1; }
             G2_WIN=1; G2T0=$(ms); return 0; }
# rehearsal only (emulator): with -y and $STAGE/HOLD_G2 present the window is held open until that file is removed, so a test can
# drop the session inside it.  A user run (no -y) never holds.
g2_hold()  { [ $YES = 1 ] && [ $DRY = 0 ] && [ -f $STAGE/HOLD_G2 ] || return 0
             say "FLASH HOLD: window held open (rehearsal: $STAGE/HOLD_G2)"; while [ -f $STAGE/HOLD_G2 ]; do $SLEEP 1; done; }
g2_close() { act "flash: sync" $SYNC; act "flash: EFS_RO read-only (window closes)" $MOUNT -ur $EFS; G2_WIN=0; trap - EXIT HUP INT TERM PIPE; G2T1=$(ms)
             [ $DRY = 1 ] || { efs_ro && say "flash: EFS_RO is read-only again (window $((G2T1 - G2T0)) ms)" || say "WARNING: EFS_RO is NOT read-only: run  $MOUNT -ur $EFS  now"; }; }
