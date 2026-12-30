#!/bin/ksh
# wifi.sh -- started by the supervisor in the app's directory (app.conf): the network module into io-net, its address, then cicwlan.
# The module runs inside BMW's io-net: a fault there takes the cable network, telnet and ssh along.  So a start that did not
# reach one good minute is remembered (the file trying; cicwlan removes it after that minute), and after the second one in a row
# Wi-Fi switches itself Off, as if by the user in the Status app: nothing is loaded at the next boot.
# The module is loaded once per boot and never taken out again on the car.
export PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/mnt/EFS_RO/bin:/mnt/EFS_RO/opt/bin
export LD_LIBRARY_PATH=/lib:/usr/lib:/proc/boot:/mnt/EFS_RO/lib
D=$PWD
if [ ! -e /dev/cicnet ]; then
    n=0; [ ! -f trying ] || read n < trying
    case "$n" in 0|1) ;; *)
        echo "wifi: the last $n starts did not reach one good minute: switched Off; the Status app switches it on again"
        : > DISABLE; rm -f BOOT trying; sync; exit 0;;
    esac
    echo $((n + 1)) > trying && sync || { echo "wifi: cannot write $D/trying: not started"; exit 0; }
    mount -T io-net $D/devn-cicnet.so || echo "wifi: mount failed ($?)"
    i=0; while [ ! -e /dev/cicnet ] && [ $i -lt 10 ]; do sleep 1; i=$((i + 1)); done
    [ -e /dev/cicnet ] || { echo "wifi: the module did not load"; exit 1; }
fi
set -- $(cat /dev/cicnet)
ifconfig $1 192.168.50.1 netmask 255.255.255.0 up || { echo "wifi: no address for $1"; exit 1; }
exec ./cicwlan $D
