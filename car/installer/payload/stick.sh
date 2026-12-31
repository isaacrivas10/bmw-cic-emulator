#!/bin/ksh
# stick.sh -- the installer without a cable (E-series: no Ethernet at the OBD port).  Started by the stick's own script (car/usb/install.sh,
# uninstall.sh) after it unpacked the stage; never by the boot path.
#   ksh stick.sh install STICK      first run: the Plugins tree is copied to the stick and compared, then install.sh, as `cic car install` runs it.
#                                   After the user's restart the same stick again: the apps it brings (app.sh; hard disk only), and only when
#                                   the platform came up (CLAUDE.md G2: other apps after the first install has survived a start)
#   ksh stick.sh uninstall STICK    uninstall.sh for the hard disk (the plugin is gone already), then this stage itself
# There is no keyboard: the go-ahead is that the user made the stick, read its README.txt and plugs it in; hence -y.  No restart from here.
# For the user: STICK/RESULT.TXT, one line.  STICK/CICAPPS: LOG.TXT, and BACKUP-<n>: Plugins, the tree as it was before
# the flash write, and files.txt, its list with the exact names (FAT may lose upper and lower case).
U=$2; C=$U/CICAPPS
. /mnt/hbuser/cicapps-stage/lib.sh || exit 1
result() { echo "$*"; echo "$*" >$U/RESULT.TXT; $SYNC; }
tree() {        # tree SRC DST REL : every file copied, compared, and listed in the receipt with the sum of the copy
    typeset s n z
    for s in $1/* $1/.*; do
        n=${s##*/}; case "$n" in .|..|'*'|'.*') continue;; esac
        if [ -d "$s" ]; then $MKDIR "$2/$n" && tree "$s" "$2/$n" "$3$n/" || return 1
        elif [ -f "$s" ]; then
            $CP "$s" "$2/$n" && same "$s" "$2/$n" || { echo "backup: $s"; return 1; }
            z=$(fsize "$2/$n"); echo "$($PROBE fnv "$2/$n" $z) $z $3$n" >>$RECEIPT
        else echo "backup: $s is neither a file nor a directory"; return 1; fi
    done
}
supervised() { typeset p; p=$($CAT /dev/shmem/cicsup.pid 2>/dev/null); [ -n "$p" ] && kill -0 $p 2>/dev/null; }

if [ "$1" = uninstall ]; then
    $KSH $STAGE/uninstall.sh -y || { result "The plugin is removed.  The files on the hard disk are not all removed: see CICAPPS/LOG.TXT"; exit 1; }
    cd /; $RM -r $STAGE
    result "REMOVED: the plugin and the files on the hard disk.  Restart the CIC"
    exit 0
fi
up=0; supervised && [ -d $TARGET ] && up=1
if [ ! -d $TARGET ]; then
    n=1; while [ -e $C/BACKUP-$n ]; do n=$((n + 1)); done
    B=$C/BACKUP-$n
    echo "# mac $B on the stick" >$RECEIPT
    $MKDIR $B && $MKDIR $B/Plugins && tree $PLUGINS $B/Plugins "" && $CP $RECEIPT $B/files.txt && $SYNC || { result "NOT INSTALLED, nothing was changed on the car's flash: the backup to the stick failed (full?)"; exit 1; }
fi
$KSH $STAGE/install.sh -y --no-sshd >/tmp/cicstick.out 2>&1; rc=$?
$CAT /tmp/cicstick.out
if [ $rc != 0 ]; then
    why=$($GREP '^ABORT' /tmp/cicstick.out)
    if [ $up = 0 ] && [ -d $TARGET ]; then result "FAILED, and the plugin is on the flash: use the removal stick before you restart the CIC.  $why"
    else result "NOT INSTALLED: $why"; fi
    exit 1
fi
if [ -e $APPS/DISABLE ]; then result "Installed, but switched off: $APPS/DISABLE is there"; exit 1; fi
if [ $up = 0 ]; then result "STEP 1 OF 2 DONE.  Take the stick out, restart the CIC, wait two minutes, put the stick in again"; exit 0; fi
names=; bad=
for d in $STAGE/more/*; do
    [ -f $d/app.conf ] || continue
    if $KSH $APPS/bin/app.sh install ${d##*/} $d; then names="$names ${d##*/}"; else bad="$bad ${d##*/}"; fi
done
[ ! -d $STAGE/more ] || $RM -r $STAGE/more
[ -z "$bad" ] || { result "The platform runs.  Installed:${names:- nothing}.  FAILED:$bad (CICAPPS/LOG.TXT)"; exit 1; }
result "DONE.  Installed: the platform$names.  CD/Multimedia, Apps"
exit 0
