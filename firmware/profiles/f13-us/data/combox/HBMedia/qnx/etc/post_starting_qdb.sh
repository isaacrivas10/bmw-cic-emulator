#!/bin/sh

EXIT_OK=0
EXIT_ERROR=1

echo "run post starting QDB script" > /dev/console

if [ ! -f /HBPersistence/mme/LIBRARY_INDEX_MSID_CREATED ] ; then
   echo "create db index library on msid if not existing" > /dev/console
   qdbc -dmme "CREATE INDEX IF NOT EXISTS library_index_msid ON library(msid)" > /dev/null
   touch /HBPersistence/mme/LIBRARY_INDEX_MSID_CREATED
fi

if [ ! -f /HBPersistence/mme/BACKUP_AUTO_VACUUM_ON ] ; then
   echo "DB backup: set auto vacuum on" > /dev/console
   qdbc -d mme "PRAGMA auto_vacuum ; PRAGMA auto_vacuum=1 ; VACUUM ; PRAGMA auto_vacuum;"
   touch /HBPersistence/mme/BACKUP_AUTO_VACUUM_ON
fi

if [ ! -f /HBPersistence/mme/PLAYLISTDATA_FID_INDEX_CREATED ] ; then
   echo "DB Update: CREATE INDEX IF NOT EXISTS playlistdata_fid_index ON playlistdata(fid)" > /dev/console
   qdbc -d mme "CREATE INDEX IF NOT EXISTS playlistdata_fid_index ON playlistdata(fid)"
   touch /HBPersistence/mme/PLAYLISTDATA_FID_INDEX_CREATED
fi

exit $EXIT_OK
