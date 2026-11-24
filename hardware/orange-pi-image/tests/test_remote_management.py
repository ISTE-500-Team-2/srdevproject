import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


class RemoteManagementImageTests(unittest.TestCase):
    def test_sshd_is_key_only_and_disables_root(self):
        config = (ROOT / "image" / "90-arbor-remote.conf").read_text(encoding="utf-8")
        self.assertIn("PermitRootLogin no", config)
        self.assertIn("PasswordAuthentication no", config)
        self.assertIn("KbdInteractiveAuthentication no", config)
        self.assertIn("AllowUsers arbor-admin", config)

    def test_dashboard_proxy_remains_private(self):
        gateway = (ROOT / "systemd" / "arbor-gateway.service").read_text(encoding="utf-8")
        remote = (ROOT / "image" / "arbor-remote-configure").read_text(encoding="utf-8")
        self.assertIn("--host 127.0.0.1", gateway)
        self.assertIn("--yes --bg --https=443 http://127.0.0.1:8787", remote)
        self.assertNotIn("funnel", remote.lower())

    def test_build_requires_external_public_key(self):
        build = (ROOT / "image" / "build-orange-pi-image.sh").read_text(encoding="utf-8")
        customize = (ROOT / "image" / "customize-image.sh").read_text(encoding="utf-8")
        self.assertIn("ARBOR_ADMIN_SSH_PUBLIC_KEY_FILE", build)
        self.assertIn("arbor-admin.pub", build)
        self.assertNotIn("BEGIN OPENSSH PRIVATE KEY", build)
        self.assertNotIn("BEGIN OPENSSH PRIVATE KEY", customize)

    def test_demo_ssh_does_not_require_a_host_firewall_or_tun_device(self):
        customize = (ROOT / "image" / "customize-image.sh").read_text(encoding="utf-8")
        self.assertNotIn("ufw --force enable", customize)
        self.assertNotIn("tailscale ufw", customize)
        self.assertIn('FLAGS="--tun=userspace-networking"', customize)
        self.assertNotIn("arbor-remote-configure.service arbor-ssh-hostkeys.service", customize)

    def test_aws_and_esp32_tools_are_operator_enrolled(self):
        control = (ROOT / "image" / "arborctl").read_text(encoding="utf-8")
        self.assertIn("aws configure --profile arbor-device", control)
        self.assertIn("write-flash", control)
        self.assertNotIn("AWS_SECRET_ACCESS_KEY=", control)
        self.assertNotIn("TS_AUTHKEY=", control)


if __name__ == "__main__":
    unittest.main()
