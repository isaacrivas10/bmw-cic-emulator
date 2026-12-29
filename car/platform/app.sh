#!/bin/ksh
# app.sh -- add, update or remove ONE platform app on the HDD.  Installed by the base installer as /mnt/hbuser/cicapps/bin/app.sh;
# `cic car install NAME` / `cic car uninstall NAME` run it over ssh (car/platform/README.md), install.sh for the apps it brings.
#   ksh app.sh install NAME SRCDIR [--dry-run]   SRCDIR = the app's files as uploaded; copied (the caller removes SRCDIR)
#   ksh app.sh uninstall NAME [--dry-run]        stop the app, remove apps/NAME
#   ksh app.sh recover                           after a break inside an install: the old version back in its place (boot.sh does it, and every install first)
#   ksh app.sh list                              the supervisor's view (cicprobe apps) and what is on the disk
# An install, the same steps for every app:
#   1. the new version is made beside the installed one, in swap/NAME.new (the supervisor only looks into apps/): copied, every file compared
#   2. the app's entry point install.sh, when it ships one, runs in there (contract: car/platform/README.md "install.sh"), 5 minutes at most
#   3. the installed version is stopped; its settings (keep= of the new app.conf) and the user's switches go into the new one
#   4. swap by two renames: apps/NAME -> swap/NAME.old, swap/NAME.new -> apps/NAME; then the old one is deleted
#   Whatever fails before 4 leaves the installed version as it was, until 3 also running.
# WHAT THIS DOES TO THE UNIT (CLAUDE.md section 2):
#   PERSISTENT  only /mnt/hbuser/cicapps/apps/NAME, /mnt/hbuser/cicapps/swap (gone at the end) and its own log line in
#               /mnt/hbuser/cicapps/log/app.log.  An upload never brings the user's switches Off (DISABLE) and start at boot (BOOT): a new
#               app is On and does not start at boot.  The running app is stopped through its own kill switch apps/NAME/DISABLE (the
#               supervisor stops it and runs its restore hooks), never by signalling it from here.  The one process signalled is the
#               app's own install.sh, when its time is up.
#   NOT TOUCHED /mnt/EFS_RO (no mount, no flash write: the shim already shows every app the supervisor declares), /dev/fs0*,
#               /mnt/HBpersistence, starter/inetd configuration, the supervisor and every other app; no reboot.
B=/mnt/hbuser/cicapps; A=$B/apps; W=$B/swap; L=$B/log/app.log
LIMIT=300                               # seconds an install.sh may take
KSH=/bin/ksh; CP=/bin/cp; MV=/bin/mv; MKDIR=/bin/mkdir; CAT=/bin/cat; RM=/usr/bin/rm; TOUCH=/usr/bin/touch; SYNC=/bin/sync
LS=/mnt/EFS_RO/bin/ls; SLEEP=/mnt/EFS_RO/bin/sleep; CHMOD=/mnt/EFS_RO/opt/bin/chmod; CMP=/mnt/EFS_RO/opt/bin/cmp; GREP=/mnt/EFS_RO/opt/bin/grep
PROBE=$B/bin/cicprobe
DRY=0
say() { echo "$*"; [ $DRY = 1 ] || echo "$*" >> $L 2>/dev/null; }
DOING=
die() { trap '' HUP INT TERM PIPE; say "ABORT: $*"; [ -z "$DOING" ] || undo; exit 1; }
act() { typeset d="$1"; shift; if [ $DRY = 1 ]; then say "DRY-RUN  [$d]  $*"; return 0; fi; say "RUN      [$d]  $*"; "$@"; }
# the result counts, not rm's status (the emulator's RAM stand-in drops an emptied directory under rm, which then reports a read error)
gone() { [ $DRY = 1 ] || [ ! -e "$1" ]; }
valid() { case "$1" in ''|.*|*[!a-z0-9_-]*) return 1;; esac; [ ${#1} -lt 16 ]; }
# the app's slot line in the supervisor's shared memory ("" when not declared)
slotline() { $PROBE apps 2>/dev/null | $GREP " name=\"$1\" "; }
running() { slotline "$1" | $GREP ' state=1 ' >/dev/null; }
supervised() { $PROBE apps 2>/dev/null | $GREP ' sup=[1-9]' >/dev/null; }
# remove DIR (</dev/null: rm never asks)
drop() { [ ! -e "$1" ] || { act "$2" $RM -r "$1" </dev/null; gone "$1"; }; }
# stop NAME: its kill switch, then wait (<= 15 s) until the supervisor reports it not running
stop_app() {
    [ -e $A/$1/app.conf ] || return 0
    act "the app's kill switch (the supervisor stops it, runs its restore hooks, starts it no more)" $TOUCH $A/$1/DISABLE || die "touch $A/$1/DISABLE"
    [ $DRY = 1 ] && return 0
    i=0; while running "$1" && [ $i -lt 15 ]; do $SLEEP 1; i=$((i + 1)); done
    running "$1" && die "$1 still running after 15 s (the supervisor did not stop it): nothing removed"
    say "stopped  $1"
    return 0
}
copy_tree() {   # copy_tree SRC DST : every file of SRC (depth <= 3), each compared
    typeset s
    act "mkdir" $MKDIR "$2" || return 1
    for s in $1/*; do
        [ -e "$s" ] || continue
        if [ -d "$s" ]; then copy_tree $s $2/${s##*/} || return 1
        else act "copy" $CP "$s" "$2/${s##*/}" || return 1
             act "owner-writable (update/uninstall remove it)" $CHMOD u+w "$2/${s##*/}" || return 1
             [ $DRY = 1 ] || $CMP "$s" "$2/${s##*/}" >/dev/null 2>&1 || { say "verify failed: $2/${s##*/}"; return 1; }; fi
    done
    return 0
}
# a break between the renames: the old version back in its place.  A break after "stop": the kill switch was ours (NAME.stop), not the
# user's.  Renames and one file only, so that boot.sh can call it.
recover() {
    typeset o n
    for o in $W/*.old; do
        [ -d "$o" ] || continue
        n=${o##*/}; n=${n%.old}
        [ -e $A/$n ] || { say "recover  $n: the installed version back in its place"; $MV $o $A/$n; }
    done
    for o in $W/*.stop; do
        [ -f "$o" ] || continue
        n=${o##*/}; n=${n%.stop}
        [ ! -e $A/$n/DISABLE ] || $RM $A/$n/DISABLE </dev/null
        $RM $o </dev/null
    done
}
undo() {        # nothing of a failed install stays
    [ $DRY = 1 ] && return
    recover; drop $W "remove what was prepared"; $SYNC
    [ -e $A/$name/app.conf ] && say "$name: the installed version stays, with its settings and switches" || say "$name is not installed"
}
# the app's own entry point in its new directory, as a process group of its own (set -m), so that all of it can be ended
entry() {
    typeset pid rc i=0 l
    [ -f "$src/install.sh" ] || return 0
    act "the app's own install.sh (at most $LIMIT s), in its new directory" cd $N || return 1
    [ $DRY = 1 ] && return 0
    set -m 2>/dev/null; $KSH ./install.sh </dev/null >$W/$name.out 2>&1 & pid=$!; set +m
    while kill -0 $pid 2>/dev/null && [ $i -lt $LIMIT ]; do $SLEEP 1; i=$((i + 1)); done
    if kill -0 $pid 2>/dev/null; then kill -9 -$pid 2>/dev/null || kill -9 $pid; wait $pid 2>/dev/null; rc="no end after $LIMIT s"; else wait $pid; rc=$?; fi
    cd /
    while read l; do say "   $l"; done < $W/$name.out
    [ "$rc" = 0 ] || { say "install.sh of $name failed ($rc)"; return 1; }
    for l in BOOT DISABLE; do [ ! -e $N/$l ] || { say "install.sh of $name made $l: only the user sets it"; return 1; }; done
    for l in app.conf VERSION; do [ ! -f "$src/$l" ] || $CMP $src/$l $N/$l >/dev/null 2>&1 || { say "install.sh of $name changed $l"; return 1; }; done
}

cmd=$1; name=$2; src=$3
for a in "$@"; do [ "$a" = --dry-run ] && DRY=1; done
[ "$src" = --dry-run ] && src=
[ -d $A ] || [ "$cmd" = list ] || die "$A missing: the platform is not installed (car/installer: install.sh)"
[ -x $PROBE ] || die "$PROBE missing: the platform is not installed"
case "$cmd" in
install)
    valid "$name" || die "app name '$name': 1-15 characters a-z 0-9 _ -"
    [ -n "$src" ] && [ -f "$src/app.conf" ] || die "no $src/app.conf: upload the app's files first"
    for f in BOOT DISABLE; do [ ! -e "$src/$f" ] || die "the upload holds $f: only the user sets it, on the CIC"; done
    # the upload is complete: VERSION lists every file with its size on your computer ("file SIZE SHA256 NAME", "keep SIZE - NAME"; the unit has
    # no sha256 tool: the checksums are for your computer)
    [ ! -f "$src/VERSION" ] || while read k size sum f; do
        case "$k" in file|keep) ;; *) continue;; esac
        [ "$($PROBE size "$src/$f")" = "$size" ] || die "the upload is not complete: $f"
    done < "$src/VERSION"
    say "== app.sh install $name from $src  dry-run=$DRY"
    N=$W/$name.new; O=$W/$name.old
    DOING=1; trap 'die "stopped"' HUP INT TERM PIPE
    [ $DRY = 1 ] || { recover; drop $W "remove what an interrupted install left"; } || die "rm $W"
    act "mkdir" $MKDIR $W || die "mkdir $W"
    copy_tree "$src" "$N" || die "copy failed"
    entry || die "$name was not installed"
    act "a new date: the supervisor tells a changed app.conf by date and size" $TOUCH $N/app.conf || die "touch $N/app.conf"
    if [ -e $A/$name ]; then
        for f in BOOT DISABLE; do [ ! -e "$A/$name/$f" ] || act "keep the user's choice" $TOUCH $N/$f || die "touch $N/$f"; done
        [ -e "$A/$name/DISABLE" ] || act "note: the kill switch is ours" $TOUCH $W/$name.stop || die "touch $W/$name.stop"
        stop_app $name
        # settings the app keeps across an update: keep=FILE lines of the NEW app.conf, from the installed app, now that it has ended
        while IFS== read k f; do
            [ "$k" = keep ] || continue
            case "$f" in ''|.*|*/*) say "ignored keep=$f (a plain file name of the app directory only)"; continue;; esac
            [ -f "$A/$name/$f" ] || continue
            act "keep $f (the installed app's)" $CP "$A/$name/$f" "$N/$f" && { [ $DRY = 1 ] || $CMP "$A/$name/$f" "$N/$f" >/dev/null 2>&1; } || die "keep $f"
        done < "$src/app.conf"
        act "sync (the new version is on the disk)" $SYNC
        act "the installed version aside" $MV $A/$name $O || die "mv $A/$name"
    else act "sync (the new version is on the disk)" $SYNC; fi
    act "the new version in its place (the supervisor declares it now)" $MV $N $A/$name || die "mv $N"
    DOING=; trap '' HUP INT TERM PIPE
    act "sync (on the disk now)" $SYNC
    drop $W "clear up" || say "NOTE $W is left over: the next install removes it"
    [ $DRY = 1 ] || ! supervised || { i=0; while [ -z "$(slotline $name)" ] && [ $i -lt 10 ]; do $SLEEP 1; i=$((i + 1)); done; }
    [ $DRY = 1 ] || { [ -n "$(slotline $name)" ] && say "declared $name: $(slotline $name | { read a b rest; echo slot $b; })" || say "NOTE $name is installed; the supervisor declares it when it runs"; }
    say "== done: $name is on the HDD (no flash write).  HMI: CD/Multimedia -> the platform's entry -> Open";;
uninstall)
    valid "$name" || die "app name '$name'"
    [ -e $A/$name ] || { say "no $A/$name: nothing to do"; exit 0; }
    say "== app.sh uninstall $name  dry-run=$DRY"
    stop_app $name
    act "remove the app (its files and settings)" $RM -r $A/$name </dev/null; gone $A/$name || die "rm $A/$name"
    act "sync (on the disk now)" $SYNC
    [ $DRY = 1 ] || { i=0; while [ -n "$(slotline $name)" ] && [ $i -lt 10 ]; do $SLEEP 1; i=$((i + 1)); done
        [ -z "$(slotline $name)" ] && say "slot of $name freed" || say "NOTE the supervisor still lists $name (is it running? verify.sh)"; }
    say "== done: $name removed (no flash write)";;
recover) recover;;
list)
    $PROBE apps
    for d in $A/*; do [ -f $d/app.conf ] && echo "disk  ${d##*/}$([ -e $d/DISABLE ] && echo '  (DISABLE)')$([ -e $d/BOOT ] && echo '  (BOOT)')"; done;;
*)  echo "usage: ksh $0 install NAME SRCDIR | uninstall NAME | recover | list  [--dry-run]"; exit 2;;
esac
exit 0
