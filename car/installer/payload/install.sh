#!/bin/ksh
# install.sh -- ONE-TIME installer of the app platform (car/platform): its shim plugin (G2) + the HDD supervisor + sshd at boot.
#   car/installer/README.md.  Apps are added afterwards over ssh (`cic car install NAME`: HDD only, no flash write).
#   ksh /mnt/hbuser/cicapps-stage/install.sh [--dry-run] [-y] [--no-flash] [--no-sshd] [--replace-authorized-keys]
# Run by the USER with `cic car install`, which uploads the stage directory over FTP, starts this in a telnet session and passes the
# user's answers on.  By hand it runs in any root shell on the unit.
# --dry-run prints every action (the read-only preflight still runs: it changes nothing).  -y pre-answers the two confirmations
# (stick.sh; the rehearsal).
#
# WHAT THIS DOES TO THE UNIT, classified per CLAUDE.md section 2 (every line below is in the code, nothing else is done):
#   READ-ONLY   ls/cmp/cat of files; pidin; netstat; statvfs (cicprobe); the Plugins tree hashed (cicprobe fnv) against its
#               backup (your computer's, or the stick's: plugins-backup.txt); cp FROM /dev/eeprom/Coding/Cod_Master/HMI into /tmp
#               (a device read, CLAUDE.md 2 "cp from a device to a file"); P1: read of three 1 MiB windows of the running
#               HmiMain's text through /proc/PID/as opened O_RDONLY (cicprobe asfnv, the method of docs/research/CICROOT-LIVE.md), hashed and compared.
#   EPHEMERAL   /tmp/cicinst-cod-HMI.<pid> (the coding copy in /dev/shmem, deleted right after decoding).
#   PERSISTENT  /mnt/hbuser/cicapps (supervisor, boot.sh, app.sh, config, etc/version, logs, entropy pools, apps/ with the staged apps:
#               by default the status app only), /mnt/hbuser/openssh (only files that are missing: binaries, sshd_config, host key,
#               authorized_keys; existing ones are kept), the install log in /mnt/hbuser/cicapps-stage.
#   PERSISTENT+ (G2, CLAUDE.md 1a) ONE new directory /mnt/EFS_RO/Hmi/data/ro/Plugins/APP with 3 new files (CicApps.manifest,
#               CicApps.xml, CicApps.so), written inside  sync; mount -uw /mnt/EFS_RO; mkdir; cp x3; sync; mount -ur /mnt/EFS_RO.
#               No existing EFS_RO file is modified, replaced or deleted (the script refuses if APP exists and differs).
#               Boot effect: HmiMain loads the shim at every boot; the shim then starts /bin/ksh -> boot.sh -> cicsup
#               (supervisor) -> entropy-pool + sshd, and the apps of apps/ when the user Opens them.  This is the boot persistence gate G2b covers (CLAUDE.md 1a).
#   NOT TOUCHED /dev/fs0* (any), /mnt/HBpersistence, /mnt/equalizing, starter.cfg, inetd.conf, any START_* flag, NO_HMI_WATCHDOG,
#               HmiMain/CicHighEceUsaRoot/procnto (no slay, no kill of a system process), no reboot.
# The user reboots afterwards (CLAUDE.md H8: never part of a script).
. /mnt/hbuser/cicapps-stage/lib.sh || { echo "lib.sh missing: run  cic car install  on your computer"; exit 1; }
NO_G2=0; NO_SSHD=0; REPL_AK=0
for a in "$@"; do case "$a" in
    --dry-run) DRY=1;; -y) YES=1;; --no-flash) NO_G2=1;; --no-sshd) NO_SSHD=1;; --replace-authorized-keys) REPL_AK=1;;
    *) echo "unknown option $a"; exit 2;; esac; done
STAMP=$($PROBE stamp 2>/dev/null); [ -n "$STAMP" ] || STAMP=0
# unique per run (the unit's clock can repeat across boots: the emulator's always starts at the same time)
while [ -e $STAGE/install-$STAMP.log ]; do STAMP=$((STAMP + 1)); done
if [ $DRY = 1 ]; then LOG=/tmp/cicinst-dryrun-$STAMP.log; else LOG=$STAGE/install-$STAMP.log; fi
: > $LOG
T0=$(ms)
say "== cicapps installer  stamp $STAMP  uptime ${T0} ms  dry-run=$DRY  log $LOG"

# ================= 1. PREFLIGHT (read-only; any mismatch aborts before anything is changed) =================
say "== 1. preflight (read-only)"
[ -x $PROBE ] || die "cicprobe missing in the stage"
for t in $CAT $CP $MV $MKDIR $MOUNT $SYNC $RM $LS $SLEEP $CHMOD $CMP $GREP $PIDIN; do [ -x $t ] || die "tool $t not found"; done
# 1a. stage complete: MANIFEST lines "SIZE RELPATH"
[ -f $STAGE/MANIFEST ] || die "no $STAGE/MANIFEST"
n=0
while read sz rel; do
    case "$sz" in ''|\#*) continue;; esac
    # the staged private host key is deleted by a previous run once it is installed: not a stage error then
    [ "$rel" = keys/ssh_host_ed25519_key ] && [ ! -f $STAGE/$rel ] && [ -f $SSHD_DIR/etc/ssh_host_ed25519_key ] && continue
    got=$(fsize $STAGE/$rel); [ "$got" = "$sz" ] || die "stage file $rel: size $got, expected $sz (run  cic car install  again)"
    n=$((n + 1))
done < $STAGE/MANIFEST
say "stage: $n files, sizes match MANIFEST"
# 1b. P1 (identity of the running HMI, CLAUDE.md 1a): three 1 MiB windows of the RUNNING HmiMain's text segment, read through
#     /proc/PID/as opened read-only (cicprobe asfnv; the method of docs/research/CICROOT-LIVE.md), must hash like the same windows
#     of one of the versions the shim knows (car/platform/hmi_versions.json; the stage's p1/HmiMain.text = "VADDR LEN FNV VERSION").
#     /usr/Hmi/bin/HmiMain itself is not readable at runtime (car: CICDUMP _LOG, `cp -R /usr/Hmi` got only data/ and otf/).
REF=$STAGE/p1/HmiMain.text
[ -f $REF ] || die "no $REF"
hpid=$($PIDIN -F "%a %N" 2>/dev/null | $GREP 'Hmi/bin/HmiMain' | { read p rest; echo $p; })
[ -n "$hpid" ] || die "HmiMain is not running"
HMI=; ver=; at=; n=0
while read va len sum v; do
    [ "$v" = "$ver" ] || { ver=$v; n=0; }
    [ $n -ge 0 ] || continue                        # this version is ruled out
    [ "$va $len" = "$at" ] || { at="$va $len"; got=$($PROBE asfnv $hpid $va $len); }
    if [ "$got" = "$sum" ]; then n=$((n + 1)); else n=-1; fi
    if [ $n = 3 ]; then HMI=$ver; break; fi
done < $REF
[ -n "$HMI" ] || die "the running HMI (HmiMain, pid $hpid) is none of the versions this installer knows ($REF)"
say "HMI version: the running HmiMain (pid $hpid) is $HMI (3 blocks of 1 MiB compared, read-only)"
# 1c. REMOTE_HMI coding (plugin gate): copy the coding block to RAM with the car's cp (device read), decode offline
#     (also in --dry-run: a device READ into RAM is READ-ONLY/EPHEMERAL; our cicprobe only ever opens the /tmp copy)
#     /tmp is /dev/shmem on the car (IFS symlink): no directories there (mkdir = ENOSYS), so a flat file name
COD=/tmp/cicinst-cod-HMI.$$
$CP /dev/eeprom/Coding/Cod_Master/HMI $COD 2>/dev/null || die "cannot copy the HMI coding block to /tmp"
set -- $($PROBE remote_hmi $COD 2>/dev/null)
$RM $COD 2>/dev/null
case "$1" in
    1|2|3|4|5|6|7) say "REMOTE_HMI = $1 ($2): HmiMain will load a plugin";;
    0) die "REMOTE_HMI = nicht_aktiv: HmiMain would refuse the plugin ('Plugin is not allowed'). A coding change is outside this installer.";;
    *) die "coding not readable ($*)";;
esac
# 1d. flash state
efs_ro || die "$EFS is not mounted read-only right now: something else left it writable; stop and investigate"
say "EFS_RO is read-only (expected)"
G2_NEEDED=1
if [ $NO_G2 = 1 ]; then G2_NEEDED=0; say "--no-flash: the flash part is skipped"
elif [ -e $TARGET ]; then
    for f in $PLUGIN_FILES; do same $TARGET/$f $STAGE/plugin/$f || die "$TARGET exists and $f differs from the stage: refusing to modify an existing EFS_RO file (run uninstall.sh first)"; done
    G2_NEEDED=0; say "$TARGET already holds this exact plugin: no flash write needed (idempotent)"
fi
for f in $PLUGIN_FILES; do [ -f $STAGE/plugin/$f ] || die "stage plugin/$f missing"; done
need=0; for f in $PLUGIN_FILES; do need=$((need + $(fsize $STAGE/plugin/$f))); done
efree=$($PROBE free $EFS); hfree=$($PROBE free /mnt/hbuser)
say "free: EFS_RO $efree B (plugin needs $need B + 64 KiB margin), HDD $hfree B"
[ $G2_NEEDED = 0 ] || [ "$efree" -gt $((need + 65536)) ] || die "not enough free space on $EFS"
# ksh integers are 32-bit on the unit: a free count of 10+ digits overflows -gt, so compare digit counts first
[ ${#hfree} -gt 9 ] || [ "$hfree" -gt 4194304 ] || die "less than 4 MiB free on /mnt/hbuser"
# 1e. sshd material
if [ $NO_SSHD = 0 ]; then
    for f in sbin/sshd libexec/sshd-session libexec/sshd-auth bin/entropy-pool; do
        [ -f $SSHD_DIR/$f ] || [ -f $STAGE/openssh/$f ] || die "sshd: $f neither on the unit nor in the stage"; done
    [ -f $SSHD_DIR/etc/ssh_host_ed25519_key ] || [ -f $STAGE/keys/ssh_host_ed25519_key ] || die "sshd: no host key on the unit and none staged"
    [ -f $SSHD_DIR/etc/authorized_keys ] || [ -f $STAGE/keys/authorized_keys ] || die "sshd: no authorized_keys on the unit and none staged"
    set -- $STAGE/entropy/pool.*; [ -f "$1" ] || [ -n "$($LS $APPS/entropy 2>/dev/null)" ] || die "no entropy pool files staged"
fi
# 1f. the whole Plugins tree is backed up to your computer or to the stick (CLAUDE.md G2 "Before"; checked again right before the window)
if [ $G2_NEEDED = 1 ]; then backup_check || die "no verified backup of $PLUGINS: nothing was changed (cic car install, or the stick, takes a new one)"; fi
[ -f $STAGE/VERSION ] || die "no $STAGE/VERSION"
say "installer:" $($GREP -E '^(installer|installer_id|apps)=' $STAGE/VERSION)       # unquoted: one line (the unit has no printf)
# 1g. the user's go-ahead
if [ $G2_NEEDED = 1 ]; then confirm "This installs the platform.  It writes 3 small files to the flash, in one new directory ($TARGET); no existing file on the flash is changed.  You are at the car, this installer version passed its emulator test, and you want this install now." "INSTALL"
else confirm "This installs the platform's files on the hard disk; the flash is not written.  You are at the car and want this now." "INSTALL"; fi
[ $G2_NEEDED = 0 ] || confirm "Stable power: engine running or a charger on the battery, for the whole flash step" "POWER"
say "preflight OK ($(( $(ms) - T0 )) ms)"

# ================= 2. HDD part (PERSISTENT; no boot effect until the plugin exists) =================
say "== 2. HDD: $APPS and $SSHD_DIR"
mkd() { [ -d "$1" ] || act "mkdir (HDD)" $MKDIR "$1" || die "mkdir $1"; }
inst() {   # inst SRC DST MODE : copy only if different, verify by cmp.  Copied beside it, then renamed: a running program cannot be written to
    if [ -f "$2" ] && same "$1" "$2"; then say "same     $2"; return 0; fi
    act "copy (HDD)" $CP "$1" "$2.new" || die "copy $2"
    act "mode $3" $CHMOD $3 "$2.new" || die "chmod $2"
    act "put in place" $MV "$2.new" "$2" || die "rename $2"
    [ $DRY = 1 ] || same "$1" "$2" || die "verify $2"
}
for d in $APPS $APPS/bin $APPS/etc $APPS/log $APPS/entropy $APPS/apps; do mkd $d; done
inst $STAGE/cicapps/bin/cicsup $APPS/bin/cicsup 755
inst $STAGE/cicapps/bin/app.sh $APPS/bin/app.sh 644
inst $STAGE/bin/cicprobe $APPS/bin/cicprobe 755
inst $STAGE/cicapps/boot.sh $APPS/boot.sh 644
if [ -f $APPS/etc/cicsup.conf ]; then say "kept     $APPS/etc/cicsup.conf (exists; the staged one is $STAGE/cicapps/etc/cicsup.conf)"
else inst $STAGE/cicapps/etc/cicsup.conf $APPS/etc/cicsup.conf 644; fi
inst $STAGE/VERSION $APPS/etc/version 644
# the staged apps (a first install: the status app only), by app.sh as every app; one that is there already with the same files stays as it is
for d in $STAGE/apps/*; do
    [ -f "$d/app.conf" ] || continue
    n=${d##*/}; T=$APPS/apps/$n
    diff=0; for f in $d/*; do [ -f "$f" ] && ! same $f $T/${f##*/} && diff=1; done
    if [ $diff = 0 ]; then say "same     app $n"
    else act "install app $n (app.sh)" $KSH $APPS/bin/app.sh install $n $d || die "app.sh install $n"; fi
done
np=0
for f in $STAGE/entropy/pool.*; do
    [ -f "$f" ] || continue
    act "entropy pool (one-use, moved, never copied)" $MV $f $APPS/entropy/${f##*/} || die "move pool"
    act "mode 600" $CHMOD 600 $APPS/entropy/${f##*/}; np=$((np + 1))
done
say "entropy: $np new one-use pool file(s) moved to $APPS/entropy (each is used by exactly one helper start)"
if [ $NO_SSHD = 0 ]; then
    for d in $SSHD_DIR $SSHD_DIR/sbin $SSHD_DIR/libexec $SSHD_DIR/bin $SSHD_DIR/etc $SSHD_DIR/empty; do mkd $d; done
    act "privsep dir 755 root (sshd checks it)" $CHMOD 755 $SSHD_DIR/empty
    for f in sbin/sshd libexec/sshd-session libexec/sshd-auth bin/entropy-pool; do
        if [ -f $SSHD_DIR/$f ]; then
            [ -f $STAGE/openssh/$f ] && ! same $STAGE/openssh/$f $SSHD_DIR/$f && say "NOTE     $SSHD_DIR/$f exists and differs from the stage: kept"
            say "kept     $SSHD_DIR/$f"
        else inst $STAGE/openssh/$f $SSHD_DIR/$f 755; fi
    done
    [ -f $SSHD_DIR/etc/sshd_config ] && say "kept     $SSHD_DIR/etc/sshd_config" || inst $STAGE/openssh/etc/sshd_config $SSHD_DIR/etc/sshd_config 600
    if [ -f $SSHD_DIR/etc/ssh_host_ed25519_key ]; then say "kept     host key (exists; contents not read)"
    else inst $STAGE/keys/ssh_host_ed25519_key $SSHD_DIR/etc/ssh_host_ed25519_key 600; inst $STAGE/keys/ssh_host_ed25519_key.pub $SSHD_DIR/etc/ssh_host_ed25519_key.pub 644; fi
    if [ -f $SSHD_DIR/etc/authorized_keys ] && [ $REPL_AK = 0 ]; then say "kept     authorized_keys (exists; --replace-authorized-keys to replace)"
    else inst $STAGE/keys/authorized_keys $SSHD_DIR/etc/authorized_keys 600; fi
    # the stage copies of the private host key are removed once installed (no second copy on the HDD)
    [ -f $STAGE/keys/ssh_host_ed25519_key ] && act "remove staged host key copy" $RM $STAGE/keys/ssh_host_ed25519_key
fi
act "sync (the HDD part is on the disk before the user's reboot)" $SYNC
say "HDD part done ($(( $(ms) - T0 )) ms)"

# ================= 3. G2: the plugin directory (PERSISTENT+, CLAUDE.md 1a) =================
if [ $G2_NEEDED = 1 ]; then
    say "== 3. flash: one new directory $TARGET"
    backup_check || die "the Plugins tree changed since the preflight or its backup no longer matches: nothing on the flash was changed"
    G2OK=1; G2_MADE=0
    g2_undo() { [ $G2_MADE = 1 ] || return 0; for f in $PLUGIN_FILES; do [ -f $TARGET/$f ] && $RM $TARGET/$f; done; [ -d $TARGET ] && $RM -r $TARGET; }
    G2_UNDO=g2_undo                     # run by the trap if the script is stopped inside the window (lib.sh g2_abort)
    g2_open || die "mount -uw $EFS failed: nothing on the flash was changed"
    act "flash: new plugin directory" $MKDIR $TARGET && G2_MADE=1 || G2OK=0
    if [ $G2OK = 1 ]; then for f in $PLUGIN_FILES; do act "flash: new file" $CP $STAGE/plugin/$f $TARGET/$f || { G2OK=0; break; }; done; fi
    g2_hold
    if [ $G2OK = 0 ]; then   # undo only what this run created, inside the same window
        for f in $PLUGIN_FILES; do [ -f $TARGET/$f ] && act "flash: undo" $RM $TARGET/$f; done
        [ -d $TARGET ] && act "flash: undo" $RM -r $TARGET
    fi
    g2_close
    [ $G2OK = 1 ] || die "the copy to the flash failed; this run's files were removed again; EFS_RO is back to read-only"
    if [ $DRY = 0 ]; then for f in $PLUGIN_FILES; do same $STAGE/plugin/$f $TARGET/$f || die "VERIFY FAILED $TARGET/$f: run uninstall.sh (do not reboot first)"; done; say "flash verified: 3 files byte-identical to the stage"; fi
else
    say "== 3. flash: nothing to do"
fi

# ================= 4. verify + change-log entry =================
say "== 4. verify"
[ $DRY = 1 ] || $KSH $STAGE/verify.sh --static | while read l; do say "   $l"; done
T1=$(ms)
say "== done in $((T1 - T0)) ms.  Nothing runs until the next start; restart the CIC yourself when you are ready."
say "   after the reboot: when the HMI has loaded the plugin, cicsup starts entropy-pool and sshd; check with verify.sh"
say "   kill switch (supervisor does nothing at the next boot, or stops now if running):  $TOUCH $APPS/DISABLE"
if [ $G2_NEEDED = 1 ] && [ $DRY = 0 ]; then
cat <<EOF | while read l; do say "$l"; done
---- append to CIC-CHANGES.md ----
## <YYYY-MM-DD HH:MM> - cicapps platform installer: plugin dir $PDIR on the flash + supervisor/sshd on the hard disk
- Target:      $TARGET (fs0p3, new dir + CicApps.manifest/.xml/.so); $APPS, $SSHD_DIR (HDD)
- Class:       PERSISTENT+ (flash) / PERSISTENT (hard disk)
- Action:      cic car install: ksh $STAGE/install.sh  (log: $LOG)
- Backup:      $($GREP '^# mac ' $RECEIPT | { read h m p rest; echo $p; }) (the whole Plugins tree; every live file's size + FNV-1a 64 equal to it right before the window)
- Rollback:    cic car uninstall  (flash window: mount -uw; rm the 3 files + the dir; sync; mount -ur); if the HMI does not come up: cic car rescue
- Verified:    ksh $STAGE/verify.sh (static now; --runtime after the reboot: HMI up, cicsup up, sshd listening)
EOF
fi
exit 0
