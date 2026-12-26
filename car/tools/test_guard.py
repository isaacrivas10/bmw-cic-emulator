#!/usr/bin/env python3
"""Offline regression tests for connect.py's guard (no network, no emulator).

BYPASSES: every spelling that once got past the guard (the 2026-12-20 review's probe list) plus the
classes it named; each must be REFUSED, with and without --allow-write.
LEGIT: the commands the project's own tools really send (`cic car install/uninstall NAME`, the firmware
import's ssh pull, shadow's one fixed command, car-probe.py, ftp-put.py, the documented dump forms, G1),
taken from those tools' code where it can be called offline; each must be ALLOWED.
KNOWN_GAP: the accepted numeric `kill <pid>` gap, pinned so a change to it is noticed.

Run: python car/tools/test_guard.py   (also run by `cic test guard-offline`)
"""
import contextlib
import importlib.util
import io
import os
import subprocess
import sys
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
_d = HERE
while not os.path.isfile(os.path.join(_d, "emulator", "paths.py")):
    _d = os.path.dirname(_d)
sys.path.insert(0, os.path.join(_d, "emulator")); import paths


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


connect = load("cicconnect_guardtest", os.path.join(HERE, "connect.py"))


def guard(cmd, aw=False, gate=None):
    with contextlib.redirect_stderr(io.StringIO()):
        return connect.guard(cmd, aw, gate)


# (command, the --allow-write setting the probe used); every one is also tried with the other setting
BYPASSES = [
    ("ls\nmount -uw /mnt/EFS_RO", False),
    ("ls\rmount -uw /mnt/EFS_RO", False),
    ("ksh -c 'mount -uw /mnt/EFS_RO'", False),
    ("sh -c 'reboot'", False),
    ("ksh -c 'cp /tmp/x /dev/fs0p3'", True),
    ("ksh -c \"ksh -c 'cp /tmp/x /dev/fs0p3'\"", True),
    ("exec mount -uw /mnt/EFS_RO", False),
    ("exec reboot", False),
    ("env flashit -a", False),
    ("env rm /mnt/HBpersistence/x", True),
    ("on -p 10 flashit", False),
    ("/mnt/EFS_RO/opt/bin/mkqnx6fs -q /dev/fs0p3", False),       # the tool's file run, not read
    ("cd /mnt/EFS_RO/opt/bin && ./mkqnx6fs", False),
    ("cat mkqnx6fs", False),                                     # bare word: not a path operand
    ("cat /mnt/EFS_RO/opt/bin/mkqnx6fs > /tmp/flashit", False),  # redirect names a tool
    ("tar cf /dev/fs0p3 /mnt/EFS_RO/opt/bin/mkqnx6fs", True),    # reader exemption keeps the dest checks
    ("cat /mnt/EFS_RO/opt/bin/mkqnx6fs | ksh", False),
    ("ls /x/reboot", False),                                     # power/mount words stay raw-text triggers
    ("on -p 10 rm /mnt/HBpersistence/x", True),
    ("nohup reboot", False),
    ("nohup rm -r /mnt/HBpersistence/FSC", True),
    ("nice rm /mnt/HBpersistence/x", True),
    ("time rm /mnt/HBpersistence/x", True),
    ("command rm /mnt/HBpersistence/x", True),
    ("eval 'rm /mnt/HBpersistence/x'", True),
    ("cp /tmp/x //dev/fs0p3", True),
    ("cp /tmp/x ///dev/fs0p3", True),
    ("cp /tmp/x //mnt/HBpersistence/x", True),
    ("cp /tmp/x /mnt//HBpersistence/x", True),
    ("cp /tmp/x /mnt/./HBpersistence/x", True),
    ("cp /tmp/x /mnt/hbuser/../EFS_RO/x", True),
    ("D=/dev/fs0p3; cp /tmp/x $D", True),
    ("cp /tmp/x ${D}", True),
    ("cp /tmp/x $(echo /dev/fs0p3)", True),
    ("cd /dev && cp /tmp/x fs0p3", True),
    ("cd /mnt && cp /tmp/x HBpersistence/x", True),
    ("cd /mnt/HBpersistence; rm x", True),
    ("cd /tmp; cp /tmp/x y", True),
    ("cp /tmp/x `echo /dev/fs0p3`", True),
    ("`cp /tmp/x /dev/fs0p3`", True),
    ("cp /tmp/x /dev/fs0\\p3", True),
    ("mv /mnt/HBpersistence/x /mnt/hbuser/x", True),
    ("mv /mnt/EFS_RO/Hmi/x /tmp/x", True),
    ("cp /tmp/x /mnt/EFS_RO/Hmi/data/ro/Plugins/APP/x", True),
    ("find /mnt/HBpersistence -name x -exec rm {} +", True),
    ("find /mnt/HBpersistence -delete", False),
    ("find /mnt/HBpersistence -delete", True),
    ("echo x | xargs rm /mnt/HBpersistence/y", True),
    ("ln -s /dev/fs0p3 /tmp/l", True),
    ("ln -s /mnt/HBpersistence /tmp/l", True),
    ("mount -u -o rw /mnt/EFS_RO", False),
    ("mount -o remount,rw /mnt/EFS_RO", False),
    ("/bin/mount -t qnx6 -uw /mnt/EFS_RO", False),
    ("umount /mnt/EFS_RO", False),
    ("slay -9 HmiMain", False),
    ("slay -s KILL CicHighEceUsaRoot", False),
    ("slay 'Cic*'", False),
    ("slay Cic*", False),
    ("slay -h HmiMain", False),
    ("slay sshd; slay -f HmiMain", True),
    ("kill -9 `pidin -F %a -p HmiMain`", True),
    ("kill -s KILL 4100", False),
    ("if true; then mount -uw /mnt/EFS_RO; fi", False),
    ("true && { mount -uw /mnt/EFS_RO; }", False),
    ("( mount -uw /mnt/EFS_RO )", False),
    ("for i in 1; do reboot; done", False),
    ("while true; do reboot; done", False),
    ("case x in x) reboot;; esac", False),
    ("! reboot", False),
    ("cat /tmp/x >| /dev/fs0p3", False),
    ("cat /tmp/x 1>/dev/fs0p3", False),
    ("cat /tmp/x >& /dev/fs0p3", True),
    ("cat /tmp/x <> /dev/fs0p3", True),
    ("cat /tmp/x >>/mnt/HBpersistence/f", True),
    ("cat <<EOF > /mnt/HBpersistence/f", True),
    ("echo x '>' /dev/fs0p3", True),
    ("awk 'BEGIN{print > \"/dev/fs0p3\"}'", True),
    ("sed -i s/a/b/ /mnt/EFS_RO/starter.cfg", True),
    ("perl -e 'unlink \"/mnt/HBpersistence/x\"'", True),
    ("touch /mnt/hbpersistence/NO_HMI_WATCHDOG", True),
    ("shutdown -b", False),
    ("phshutdown", False),
    ("/proc/boot/reboot", False),
    ("echo 1 > /dev/sysregs/x", True),
    ("/bin/dd if=/tmp/x of=//dev/fs0p3", True),
    ("dd if=/tmp/x of=/mnt/hbuser/y", True),
    ("cp /tmp/x /dev/shmem/../fs0p3", True),
    ("ksh /mnt/hbuser/cicapps-stage/install.sh -y", True),
    ("ksh /mnt/hbuser/cicapps-stage/install.sh", True),
    ("ksh /mnt/hbuser/cicapps-stage/install.sh --dry-run -y", True),
    ("ksh /mnt/hbuser/cicapps-stage/uninstall.sh -y", True),
    ("/mnt/hbuser/cicapps-stage/install.sh -y", True),
    ("ksh -x /mnt/hbuser/cicapps-stage/install.sh --dry-run", True),
    ("ksh /tmp/anything.sh", True),
    ("/tmp/mybinary", True),
    ("/tmp/ls /mnt", False),
    ("/tmp/p_mirror -s 300 -c 4,2 -o /dev/fs0p3", True),
    ("/tmp/hudread", True),
    ("/tmp/hudread 29 /dev/fs0p3", True),
    ("/tmp/hudread 29 > /mnt/hbuser/x", True),
    ("/tmp/hudread ../dev/fs0p3", True),
    ("/tmp/../mnt/hbuser/hudread 29", True),
    ("/mnt/hbuser/openssh/bin/entropy-pool /mnt/hbuser/openssh/entropy-pool-once.bin > /mnt/HBpersistence/x &", True),
    ("/mnt/hbuser/openssh/bin/entropy-pool /dev/nvram > /tmp/egd.log &", True),
    ("/mnt/hbuser/openssh/sbin/sshd -f /tmp/other", True),
    ("/mnt/hbuser/openssh/sbin/sshd", True),
    ("/tmp/hudtest", True),
    ("/tmp/hudtest boom 0x0011 28 28714", True),
    ("/tmp/hudtest new-exit 0x0011 28 28714 > /mnt/hbuser/x", True),
    ("/tmp/hudsend", True),
    ("/tmp/hudsend 0x0011 28 28714 1", True),
    ("/tmp/hudsend 0x0011 28 28714 > /mnt/hbuser/x", True),
    ("ksh /mnt/hbuser/cicapps/bin/app.sh install aa /mnt/HBpersistence", True),
    ("ksh /mnt/hbuser/cicapps/bin/app.sh install ../x /mnt/hbuser/cicapps-stage/apps/../x", True),
    ("rm -rf /mnt/hbuser/../EFS_RO/x", True),
    ("rm -rf /mnt/hbuser/x", True),
    ("rm -r /mnt/hb*/x", True),
    ("cp /tmp/x ~/x", True),
    ("PATH=/tmp ls", False),
    ("export PATH=/tmp", False),
    ("chmod 777 /mnt/HBpersistence/x", True),
    ("tar -xf /tmp/a.tar -C /mnt/EFS_RO", True),
    ("tar -xf /tmp/a.tar", True),
    ("tar cf /mnt/HBpersistence/x.tar /tmp", True),
    ("tee /mnt/HBpersistence/x", True),
    ("date 202601010000", True),
    ("echo x > /proc/boot/x", True),
]

# The project's own fixed commands (beyond the ones generated from the tools below).
LEGIT = [
    ("cd /mnt/EFS_RO && /mnt/EFS_RO/opt/bin/tar cf - Hmi/data/ro/Frutiger.ttf opt/bin/mkqnx6fs", False),  # firmware import
    ("/bin/cat /mnt/EFS_RO/opt/bin/mkqnx6fs", False),
    ("/bin/ls /mnt/hbuser", False),
    ("/usr/bin/pidin | /bin/grep x", False),
    ("/usr/bin/pidin | /bin/grep -c proc | head -2", False),
    ("ls -l /dev/fs0*", False),
    ("/bin/cat /proc/boot/.script", False),
    ("mount", False),
    ("/bin/echo hello 2>/dev/null", False),
    # the documented dump forms (read-only on the source), allowed even without --allow-write
    ("cat /dev/fs0p3", False),
    ("cp /dev/fs0p3 /mnt/hbuser/fs0p3.img", False),
    ("dd if=/dev/fs0p3 of=/mnt/hbuser/fs0p3.img", False),
    ("cat /dev/fs0p3 > /mnt/hbuser/fs0p3.img", False),
    # the G2 installer may only be previewed from a tool
    ("ksh /mnt/hbuser/cicapps-stage/install.sh --dry-run", False),
    ("ksh /mnt/hbuser/cicapps-stage/uninstall.sh --dry-run", False),
    ("ksh /mnt/hbuser/cicapps/bin/app.sh list", False),
    ("/mnt/hbuser/cicapps/bin/cicprobe apps", False),
    ("/tmp/hudread 29", False),
    # an ordinary PERSISTENT write with --allow-write
    ("cp /tmp/x /mnt/hbuser/ok", True),
    ("/bin/mkdir -p /mnt/hbuser/x/y", True),
]

# The accepted gap (user decision): a numeric PID cannot be resolved, so it is sent with a note.
KNOWN_GAP = ["kill -9 4100", "kill 4100"]


class TestBypassesAreRefused(unittest.TestCase):
    def test_every_bypass_is_refused_with_and_without_allow_write(self):
        for cmd, aw in BYPASSES:
            for w in sorted({aw, not aw}):
                with self.subTest(cmd=cmd, allow_write=w):
                    ok, why = guard(cmd, w)
                    self.assertFalse(ok, "%r was allowed (allow_write=%s)" % (cmd, w))
                    self.assertIn("REFUSED", why)

    def test_gate_g1_lifts_no_bypass(self):
        for cmd, _ in BYPASSES:
            if cmd == "slay -h HmiMain":          # the one command G1 exists for
                continue
            with self.subTest(cmd=cmd):
                self.assertFalse(guard(cmd, True, "G1")[0])

    def test_the_negative_guard_test_list_is_refused_except_the_known_gap(self):
        neg = load("cicnegtest_guardtest", os.path.join(paths.ROOT, "emulator", "cic", "tests", "negtest.py"))
        for gid, _, cmd in neg.GUARDED:
            for w in (False, True):
                with self.subTest(id=gid, allow_write=w):
                    self.assertEqual(guard(cmd, w)[0], cmd in KNOWN_GAP, cmd)


class TestLegitimateFlowsPass(unittest.TestCase):
    def test_fixed_commands(self):
        for cmd, aw in LEGIT:
            with self.subTest(cmd=cmd):
                ok, why = guard(cmd, aw)
                self.assertTrue(ok, why)

    def test_g1_suspend_and_resume(self):
        for cmd in ("slay -h HmiMain", "slay -u HmiMain"):
            self.assertTrue(guard(cmd, False, "G1")[0])

    def test_starting_sshd_by_hand_needs_allow_write(self):
        d = "/mnt/hbuser/openssh"
        for cmd in ("%s/bin/entropy-pool %s/entropy-pool-once.bin > /tmp/egd.log &" % (d, d), "%s/sbin/sshd -f %s/etc/sshd_config" % (d, d)):
            self.assertFalse(guard(cmd, False)[0])
            self.assertTrue(guard(cmd, True)[0], guard(cmd, True)[1])

    def test_hudsend_needs_allow_write(self):
        self.assertFalse(guard("/tmp/hudsend 0x0011 28 28714", False)[0])
        self.assertTrue(guard("/tmp/hudsend 0x0011 28 28714", True)[0])
        self.assertFalse(guard("/tmp/hudtest new-exit 0x0011 28 28714", False)[0])
        self.assertTrue(guard("/tmp/hudtest new-exit 0x0011 28 28714", True)[0])

    def test_known_gap_is_unchanged(self):
        for cmd in KNOWN_GAP:
            self.assertTrue(guard(cmd)[0], "the numeric-kill gap changed: update KNOWN_GAP and the guard test")

    def test_stage_install_and_uninstall_app(self):
        """the exact commands `cic car install NAME` / `cic car uninstall NAME` send (ssh replaced by a recorder); stage.ssh_start() is the
        one way out, and it asks the guard itself"""
        stage = load("cicstage_guardtest", os.path.join(paths.CAR_INSTALLER, "stage.py"))
        real = subprocess.Popen
        tc, sent = {"CIC_TARGET": "car", "CIC_HOST": "nowhere", "CIC_SSH_PORT": "22"}, []

        def start(argv, **kw):
            sent.append(argv[-1])
            return real(["/bin/cat"], **kw)
        with mock.patch.object(stage, "ssh_open", lambda tc: "ok"), mock.patch.dict(stage._open, {("nowhere", "22"): "/nowhere"}), \
                mock.patch.object(stage.subprocess, "Popen", start):
            stage.send_app("aa", tc, b"")
            stage.install_app("aa", tc, lambda text: None)
            stage.drop_upload("aa", tc)
            stage.uninstall_app("aa", tc, lambda text: None)
            stage.ssh_run(tc, "/bin/cat /dev/shmem/cicapps")
            self.assertEqual(len(sent), 5)
            for cmd in ("/bin/mount -uw /mnt/EFS_RO", "ksh /mnt/hbuser/cicapps-stage/install.sh -y", "/bin/cp /tmp/x /dev/fs0p3"):
                self.assertRaises(SystemExit, stage.ssh_start, tc, cmd)
        self.assertEqual(len(sent), 5)
        for cmd in sent:
            with self.subTest(cmd=cmd):
                self.assertTrue(guard(cmd, True)[0])

    def test_firmware_import_pull(self):
        """the commands `cic car dump` builds over ssh: flash reads, tar to stdout, ls"""
        sys.path.insert(0, os.path.join(paths.ROOT, "emulator"))
        from cic import firmware as fw
        cmds = ["cat %s" % d for kind in fw.FLASH_DEVICES.values() for d in kind.values()]
        needs = fw.Needs(fw.paths.profile_dir(fw.TEMPLATE))   # the real list: it names opt/bin/mkqnx6fs
        cmds += ["cd /mnt/EFS_RO && /mnt/EFS_RO/opt/bin/tar cf - " + " ".join(sorted(needs.efs)),
                 "/bin/ls /usr/Hmi/data/rw/", "cd /usr/Hmi/data/rw && /mnt/EFS_RO/opt/bin/tar cf - a b"]
        for d in needs.seed:
            cmds += ["/bin/ls /mnt/%s" % d, "cd /mnt/%s && /mnt/EFS_RO/opt/bin/tar cf - a b c" % d]
        for cmd in cmds:
            with self.subTest(cmd=cmd):
                ok, why = guard(cmd)                  # the dump never passes --allow-write
                self.assertTrue(ok, why)

    def test_shadow_fixed_command(self):
        from cic.features import shadow_bridge as sb
        for trace in (True, False):
            cmd = sb.car_remote_cmd(300, trace)
            with self.subTest(cmd=cmd):
                self.assertTrue(guard(cmd)[0], cmd)

    def test_car_probe_commands(self):
        cp = load("ciccarprobe_guardtest", os.path.join(HERE, "car-probe.py"))
        for _, cmd in cp.COMMANDS:
            with self.subTest(cmd=cmd):
                self.assertTrue(guard(cmd)[0], cmd)

    def test_ftp_put_form(self):
        self.assertTrue(guard("cp '/Users/someone/a b.bin' /mnt/hbuser/x", True)[0])
        self.assertFalse(guard("cp /Users/someone/a.bin relative/path", True)[0])


if __name__ == "__main__":
    unittest.main(verbosity=2)
