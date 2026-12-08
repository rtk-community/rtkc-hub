import importlib.util
import socket
import unittest
from pathlib import Path
from unittest.mock import MagicMock, patch

spec = importlib.util.spec_from_file_location("frontal", Path(__file__).with_name("banc-frontal.py"))
frontal = importlib.util.module_from_spec(spec)
spec.loader.exec_module(frontal)


class LectureHTTP(unittest.TestCase):
    def lire(self, morceaux):
        connexion = MagicMock()
        connexion.recv.side_effect = morceaux
        with patch.object(frontal.socket, "create_connection"), patch.object(frontal.ssl, "create_default_context") as ctx:
            ctx.return_value.wrap_socket.return_value.__enter__.return_value = connexion
            return frontal.tls(443, frontal.API, b"GET / HTTP/1.1\r\nConnection: close\r\n\r\n")[0]

    def test_fragmentee(self):
        morceaux = [b"HTTP/1.1 200 OK\r\nContent-Length: 2\r", b"\n\r", b"\n{", b"}"]
        self.assertEqual(self.lire(morceaux + [b""]), b"".join(morceaux))

    def test_reponse_vide(self):
        with self.assertRaisesRegex(SystemExit, "vide"):
            self.lire([b""])

    def test_entete_coupe(self):
        with self.assertRaisesRegex(SystemExit, "en-tête incomplet"):
            self.lire([b"HTTP/1.1 200 OK\r\n", b""])

    def test_delai(self):
        with self.assertRaisesRegex(SystemExit, "délai"):
            self.lire([b"HTTP/", socket.timeout()])

    def test_corps_coupe(self):
        with self.assertRaisesRegex(SystemExit, "corps incomplet"):
            self.lire([b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{", b""])

    def test_chunk_coupe(self):
        with self.assertRaisesRegex(SystemExit, "corps incomplet"):
            self.lire([b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nab", b""])

    def test_delai_total_malgre_les_fragments(self):
        with patch.object(frontal.time, "monotonic", side_effect=[100, 101, 109, 111]):
            with self.assertRaisesRegex(SystemExit, "délai"):
                self.lire([b"H", b"T"])

    def test_entete_de_flux_preserve_le_premier_octet(self):
        client, serveur = socket.socketpair()
        with client, serveur:
            head = b"HTTP/1.1 200 OK\r\n\r\n"
            serveur.sendall(head + b"X")
            self.assertEqual(frontal.read_http(client, header_only=True), head)
            self.assertEqual(client.recv(1), b"X")


if __name__ == "__main__":
    unittest.main()
