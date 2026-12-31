#!/bin/ksh
# The removal stick's script (car/usb/README.md; `cic usb uninstall` encodes it as copie_scr.sh), also the rescue when the HMI does not come up.
# First the plugin, as fast as it goes, with the commands of car/installer/rescue.py (put in for @REMOVE@); then what is on the hard disk.
# $1: the folder where the car mounted the stick.
U=$1; [ -d "$U/CICAPPS" ] || U=/fs/usb0
@REMOVE@
[ -d $U/CICAPPS ] || exit 0
A=$(rescue 2>&1)
exec </dev/null >$U/CICAPPS/LOG.TXT 2>&1
echo "plugin: $A"
case "$A" in
*R_REMOVED*|*R_NONE*) ;;
*) echo "NOT REMOVED ($A)" >$U/RESULT.TXT; /bin/sync; exit 1;;
esac
echo "the plugin is removed; the hard disk is next: leave the stick in" >$U/RESULT.TXT; /bin/sync
S=/mnt/hbuser/cicapps-stage
[ -d $S ] || /bin/mkdir $S
cd $S && /mnt/EFS_RO/opt/bin/tar -xf $U/CICAPPS/stage.tar && exec /bin/ksh $S/stick.sh uninstall $U
echo "The plugin is removed.  The files on the hard disk are still there: the stick's files are damaged" >$U/RESULT.TXT; /bin/sync
