# script for starting applications located in the EFS
# start.sh
#
# autor: H. Enderle
# date: 11.04.06

export ENV=

cd /HBPersistence

export PS1='Combox:$PWD> '
alias ll='ls -l'

# for NetAccessService / NADCntrl
echo '\0' > /tmp/NadStatus
echo '\0' > /tmp/NadOe

/proc/boot/TestMenu

