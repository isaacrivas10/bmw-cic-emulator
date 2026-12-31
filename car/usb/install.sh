#!/bin/ksh
# The install stick's script (car/usb/README.md; `cic usb install` encodes it as copie_scr.sh).  The car keeps a copy of it on its flash,
# so it is short: it checks the package on the stick, unpacks it to the hard disk and goes on there (car/installer/payload/stick.sh).
# It writes to the stick and to /mnt/hbuser/cicapps-stage.  $1: the folder where the car mounted the stick.
U=$1; [ -d "$U/CICAPPS" ] || U=/fs/usb0
C=$U/CICAPPS; S=/mnt/hbuser/cicapps-stage; P=/tmp/cicstick-probe
[ -d $C ] || exit 0
echo "started: leave the stick in" >$U/RESULT.TXT || exit 1
exec </dev/null >$C/LOG.TXT 2>&1
refuse() { echo "ABORT: $*"; echo "NOT INSTALLED, nothing was changed on the car's flash: $*" >$U/RESULT.TXT; /bin/sync; exit 1; }
/bin/cp $C/cicprobe $P && /mnt/EFS_RO/opt/bin/chmod 755 $P || refuse "a tool is missing"
read sum size <$C/stage.sum
[ -n "$sum" ] && [ "$($P size $C/stage.tar)" = "$size" ] && [ "$($P fnv $C/stage.tar $size)" = "$sum" ] || refuse "the files on the stick are damaged: copy them to it again"
[ -d $S ] || /bin/mkdir $S || refuse "no hard disk"
for d in apps more; do [ ! -d $S/$d ] || /usr/bin/rm -r $S/$d; done
cd $S && /mnt/EFS_RO/opt/bin/tar -xf $C/stage.tar || refuse "unpacking to the hard disk failed"
exec /bin/ksh $S/stick.sh install $U
