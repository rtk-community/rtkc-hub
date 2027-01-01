import importlib.util
import json
import shlex
import socket
import subprocess
import unittest
from pathlib import Path
from unittest.mock import MagicMock, patch

spec = importlib.util.spec_from_file_location("frontal", Path(__file__).with_name("banc-frontal.py"))
frontal = importlib.util.module_from_spec(spec)
spec.loader.exec_module(frontal)


class FrontalCI(unittest.TestCase):
    def test_programme_de_demarrage_de_l_image(self):
        lignes = (frontal.HERE / 'Dockerfile').read_text(encoding='utf-8').splitlines()
        commande, = [json.loads(l.split(' ', 1)[1]) for l in lignes if l.startswith('ENTRYPOINT ')]
        executable, = commande
        # Le script exercé par le banc doit être celui que l'image dépose puis démarre.
        source = 'deploy/frontal/entrypoint.sh'
        self.assertTrue((frontal.HERE / Path(source).name).is_file())
        copie, = [shlex.split(l) for l in lignes if l.startswith('COPY ') and source in shlex.split(l)]
        cible = str(Path(copie[-1]) / Path(source).name) if copie[-1].endswith('/') else copie[-1]
        self.assertEqual(executable, cible)
        self.assertIn(['RUN', 'chmod', '0755', cible], [shlex.split(l) for l in lignes if l.startswith('RUN ')])

    def test_limites_avant_demarrage(self):
        for cle, valeur, message in (
                ('HUB_FRONTAL_CONNECTIONS', '255', 'HUB_FRONTAL_CONNECTIONS'),
                ('HUB_FRONTAL_CONNECTIONS', '65473', 'HUB_FRONTAL_CONNECTIONS'),
                ('HUB_FRONTAL_CONNECTIONS', '512', 'nofile'),
                ('HUB_FRONTAL_CPUS', '0', 'HUB_FRONTAL_CPUS'),
                ('HUB_FRONTAL_CPUS', '1.5', 'HUB_FRONTAL_CPUS'),
                ('HUB_FRONTAL_WEB', '22', 'HUB_FRONTAL_WEB'),
                ('HUB_FRONTAL_WEB', 'abc', 'HUB_FRONTAL_WEB')):
            with self.subTest(cle=cle, valeur=valeur):
                env = dict(PATH='/usr/bin:/bin', PUBLIC_API_NAME=frontal.API,
                           PUBLIC_NTRIP_NAME=frontal.NTRIP, HUB_FRONTAL_CONNECTIONS='256')
                env[cle] = valeur
                r = subprocess.run(['sh', '-c', 'ulimit -n 512 && exec sh "$1" render', 'sh',
                                    str(frontal.HERE / 'entrypoint.sh')], env=env,
                                   capture_output=True, timeout=5, text=True)
                self.assertEqual(r.returncode, 2, r.stderr)
                self.assertIn(message, r.stderr)

    def test_outils_avant_frontal_simule(self):
        flux = Path(__file__).resolve().parents[2] / ".github/workflows/bascule-python.yml"
        avant, appel, _ = flux.read_text(encoding="utf-8").partition("python3 deploy/frontal/banc-frontal.py")
        self.assertTrue(appel)
        etape = avant.rsplit("- name:", 1)[-1]
        self.assertIn("apt-get update", etape)
        paquets = etape.partition("apt-get install")[2].splitlines()[0].split()
        for paquet in ("nginx-light", "libnginx-mod-stream", "gettext-base"):
            self.assertIn(paquet, paquets)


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
