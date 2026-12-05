"""install_setup's TLS readiness check follows the gateway certificate's own name."""
import subprocess
import sys
import tempfile
import unittest
import urllib.error
from unittest import mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import install_setup  # noqa: E402


class CertificateNameTests(unittest.TestCase):
    def make_cert(self, folder, san):
        key, cert = Path(folder) / 'k.pem', Path(folder) / 'c.pem'
        subprocess.run(['openssl', 'req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes',
                        '-keyout', str(key), '-out', str(cert), '-days', '30', '-subj', '/CN=gateway',
                        '-addext', f'subjectAltName={san}'], check=True, capture_output=True)
        return str(cert)

    def test_uses_the_first_dns_name_of_a_renewed_certificate(self):
        with tempfile.TemporaryDirectory() as folder:
            cert = self.make_cert(folder, 'IP:192.168.50.10,DNS:arbor-gateway.studio.lan')
            self.assertEqual(install_setup.certificate_name(cert), 'arbor-gateway.studio.lan')

    def test_falls_back_to_the_original_name(self):
        self.assertEqual(install_setup.certificate_name('/nonexistent/cert.pem'), 'arbor.device.rit.edu')



class GatewayPollTests(unittest.TestCase):
    def test_retries_a_collision_with_the_running_setup_service(self):
        calls = []
        class Client:
            def poll(self, devices, updates):
                calls.append(1)
                if len(calls) == 1:
                    raise urllib.error.HTTPError('https://site', 409, 'Conflict', {}, None)
                return []
        with mock.patch.object(install_setup.time, 'sleep'):
            self.assertEqual(install_setup.gateway_poll(Client()), [])
        self.assertEqual(len(calls), 2)

    def test_other_refusals_are_not_retried(self):
        class Client:
            def poll(self, devices, updates):
                raise urllib.error.HTTPError('https://site', 401, 'Unauthorized', {}, None)
        with mock.patch.object(install_setup.time, 'sleep'), self.assertRaises(urllib.error.HTTPError):
            install_setup.gateway_poll(Client())


if __name__ == '__main__':
    unittest.main()
