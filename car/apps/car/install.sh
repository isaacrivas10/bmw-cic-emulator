# install.sh -- the Car app's own step of an install (contract: car/platform/README.md "install.sh"): the names and fault texts, catalog/,
# out of catalog.tar.gz.  Runs in the app's new directory.  Not `tar -z`: it looks for gzip in PATH, which is empty on the unit.
[ ! -d catalog ] || /usr/bin/rm -r catalog </dev/null || exit 1
{ /bin/gzip -dc catalog.tar.gz || echo "the catalog cannot be read" > catalog.failed; } | /mnt/EFS_RO/opt/bin/tar -xf - || exit 1
[ ! -f catalog.failed ] || { /bin/cat catalog.failed; exit 1; }
[ -s catalog/ecus.tsv ] || { echo "no catalog/ecus.tsv in the catalog"; exit 1; }
echo "catalog unpacked"
