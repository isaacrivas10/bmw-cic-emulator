# combox.sh -- the Combox image's boot script (emulator/combox.py types ". /etc/combox.sh").  EMULATOR ONLY: it formats /dev/fs0p0, the RAM
# flash devf-ram makes here.  Logs: /dev/shmem/mlb.txt (what the MOST driver was asked), main.txt (BMW_MAIN), broker.txt, flash.txt, coding.txt,
# pss.txt and /dev/shmem/pss.log (the phone subsystem), sss.txt and /dev/shmem/sss.log (the speech subsystem), sloginfo
if [ -e /dev/fs0p0 ]; then echo "COMBOX-ABORT: /dev/fs0p0 is there before devf-ram"; else
cd /dev/shmem
qidle > qidle.txt &
pipe &
slogger -s 256k &
devf-ram -i0 -s0,20m &
waitfor /dev/fs0p0 5
flashctl -p /dev/fs0p0 -e -f -n /ram -m
mkdir /ram/HBPersistence /ram/HBHK /ram/HBLog /ram/HBProvisioningDyn /ram/HBSWup
for d in mme mme/bks1 Phone BT phonebooks PIM phoneinfo hk hk/phone INIC EarlyPersistencyFiles NormalPersistencyFiles Dialog Dialog/PersData; do mkdir /ram/HBPersistence/$d; done
cd /ram; tar xf /etc/media.tar; cd /dev/shmem
# its settings for BMW's default coding, as APPL_Startup.cfg links them
ln -sP /HBMedia/qnx/bin/io-media.cfg.NOT_ASN /HBMedia/qnx/bin/io-media.cfg
ln -sP /HBMedia/qnx/bin/mme.conf.NOT_ASN /HBMedia/qnx/bin/mme.conf
# the names the programs use for them, from APPL_Startup.cfg
ln -sP /HBPersistence /HBDataBase
ln -sP /HBPersistence/BT /Bluetooth
ln -sP /HBPersistence/phonebooks /PhoneBooks
ln -sP /HBPersistence/phoneinfo /PhoneInfo
ln -sP /HBPersistence/PIM /PIM
ln -sP /HBPersistence/Phone /Phone
ln -sP /HBPersistence/Dialog/PersData /PersData
# the partition with the unit's own data: coding, installed software and its state.  DEP.DAT 1: the installed parts fit together; without it
# FlashAgent says "stay in bootloader" and BMW_MAIN starts nothing
for d in coding SWE SVK prodData; do mkdir /ram/HBHK/$d; done
echo "\\0001\\c" > /ram/HBHK/SVK/DEP.DAT
cp /etc/CodingValues.cod /ram/HBHK/coding
# the unit's Bluetooth address, written in the factory: a made-up one, 02:00:00:C0:4B:01
echo "\\0002\\0000\\0000\\0300\\0113\\0001\\c" > /ram/HBPersistence/hk/phone/btda.dat
touch /ram/HBSWup/Generation.log
# the Bluetooth chip's serial line is QEMU's first one (emulator/combox.py)
ln -sP /dev/ser2 /dev/serfpga1
# TCP/IP inside the unit: the phone subsystem's text interfaces are on ports 2020 and 2021
io-pkt-v4 -ptcpip stacksize=8096 &
fake-mlb /etc/inic.txt > mlb.txt &
fake-dspipc -p > pci.txt &
waitfor /dev/mlb/common 5
# TRACE=1: what BMW_MAIN and BMW_APPL do, by their own trace server, in /hbsystem/multicore/navi/multi
if [ -n "$TRACE" ]; then
    mkdir /ram/hbsystem /ram/hbsystem/multicore /ram/hbsystem/multicore/navi /ram/hbsystem/multicore/trace
    ln -sP /ram/hbsystem /hbsystem
    touch multi trace0                                           # in memory: the flash is too slow for it
    ln -sP /dev/shmem/multi /ram/hbsystem/multicore/navi/multi
    ln -sP /dev/shmem/trace0 /ram/hbsystem/multicore/trace/0
    cp /etc/persistTraceBMW_MAIN.bin /etc/persistTraceBMW_APPL.bin /HBLog
    dev-mv2trace -b 20000 -m multicored -f > trace.txt 2>&1 &
    waitfor /dev/mv2trace/register 5
fi
FlashAgent -d /cfg -r 60000,1000 > flash.txt 2>&1 &
waitfor /dev/FlashAgent 5
CodingAgent -d /HBTools/coding/CodingValues.def -u /HBHK/coding/CodingValues.cod > coding.txt 2>&1 &
waitfor /dev/CodingAgent 5
cd /HBRemBoard/MoCCA
# how BMW_APPL and the phone subsystem find each other's services
servicebroker > /dev/shmem/broker.txt 2>&1 &
waitfor /srv/servicebroker 5
# from its own folder, as in APPL_Startup.cfg: it starts BMW_APPL from there
BMW_MAIN --disable-watchdog > /dev/shmem/main.txt 2>&1 &
cd /dev/shmem
# the speech subsystem's files, as APPL_Startup.cfg links them for BMW's default coding: two microphones, first ringtone (German: combox.py)
ln -sP /HBSpeech/Dialog/all/prompt/pp_ring1.wav /Dialog/prompt/ringtone.wav
ln -sP /HBPhone/exe/combox_sse_vr.bsd /cfg/sss/combox_sse_vr.bsd
ln -sP /HBPhone/exe/combox_sse_hf.bsd /cfg/sss/combox_sse_hf_base.bsd
ln -sP /HBPhone/exe/combox_sse_hf_vehicle_f01_2ch.bsd /cfg/sss/combox_sse_hf_addon.bsd
waitfor /dev/socket 5
# both as in its APPL_Startup.cfg; there their logs go to the trace server.  BMW_APPL announces the telephone only when the speech
# subsystem is there
scp -f /HBPhone/exe/sss.cfg -s sss_config -c HostAgent AliveService MonitorService SpellmatcherService SCFService AudioMatrixService RecognitionService PrompterService SAIPService SAOPService RmssService GDM -k VerboseLevel=2 MonitorService.LogFileName=/dev/shmem/sss.log > sss.txt 2>&1 &
scp -f /HBPersistence/Phone/pssbss.cfg -s pss_config -k HostAgent.Port=2020 MonitorService.Port=2021 VerboseLevel=2 MonitorService.LogFileName=/dev/shmem/pss.log > pss.txt 2>&1 &
# the sound driver and the media player, with the command lines of APPL_Startup.cfg.  A song: scp has it from the Bluetooth chip as sound,
# io-fs-media makes a file of it, the media player plays that on the driver's Aux2Out
/HBRemBoard/bin/io-audio -d /HBRemBoard/lib/deva-ctrl-hb_fpga.so fpga_pci_device_id=0xb019,playback_devices=4,capture_devices=1,dindex=0,play_fpga_offset=0x160000,play_dma_channel=2,play_interrupt_vector=7,play_name=SDS,dindex=1,play_fpga_offset=0x200000,play_dma_channel=3,play_interrupt_vector=7,play_name=AuxOut,dindex=2,play_fpga_offset=0x140000,play_dma_channel=4,play_interrupt_vector=7,play_name=MicOut,dindex=3,play_fpga_offset=0x220000,play_dma_channel=6,play_interrupt_vector=7,play_name=Aux2Out,dindex=0,cap_fpga_offset=0x0e0000,cap_dma_channel=5,cap_interrupt_vector=6,cap_name=MicIN > audio.txt 2>&1 &
# the media player only when the phone subsystem is there: BMW_MAIN must answer the network chip in time while it starts, else it begins again
( waitfor /dev/scp_pss 60
export MM_INIT=/HBMedia/qnx/lib/dll/mmedia
/HBMedia/qnx/bin/io-fs-media -cpages=16,bundles=1,wad=0 -d tmp,maxsize=15m > iofs.txt 2>&1 &
waitfor /fs/tmpfs 5
mkdir /fs/tmpfs/db
/HBMedia/qnx/bin/io-media-generic -D -c /HBMedia/qnx/bin/io-media.cfg > media.txt 2>&1 &
/HBMedia/qnx/bin/mcd -vv /HBMedia/qnx/bin/mcd.cfg > mcd.txt 2>&1 &
/HBMedia/qnx/bin/srv-mmelauncher -c /HBMedia/qnx/etc/mmelauncher.cfg -v > mme.txt 2>&1 &
exec /HBMedia/qnx/bin/io-fs-media -d iofsmediabt,verbose=5,events > iofsbt.txt 2>&1 ) &
echo COMBOX-STARTED
fi
