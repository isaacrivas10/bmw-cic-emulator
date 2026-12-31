#!/bin/sh

EXIT_OK=0
EXIT_ERROR=1

echo "run pre starting QDB script" > /dev/console

if [ ! -f /HBPersistence/mme/SECOND_BACKUP_DELETED ] ; then
   echo "delete old backup files in bks2 (we only use one mme backup)" > /dev/console        
   rm -R /HBPersistence/mme/bks2
   touch /HBPersistence/mme/SECOND_BACKUP_DELETED
fi

if [ ! -f /HBPersistence/mme/FIRST_BACKUP_DELETED ] ; then
   echo "delete old backup files in bks1 (now we use single db)" > /dev/console
   rm /HBPersistence/mme/bks1/*
   touch /HBPersistence/mme/FIRST_BACKUP_DELETED
fi

if [ ! -f /HBPersistence/mme/LIMIT_DB_TO_26000TRACKS_8MB ]
then
   echo "DB Update: removing database (with at most 36.000 entries)" > /dev/console
   rm -vf /HBPersistence/mme/bks1/mme.bz
   rm -vf /HBPersistence/mme/UPDATED_MAX_LIB_ENTRIES_TO_36000
   touch /HBPersistence/mme/LIMIT_DB_TO_26000TRACKS_8MB
fi

exit $EXIT_OK
