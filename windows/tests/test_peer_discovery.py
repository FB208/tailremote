import hashlib
import http.server
import json
from pathlib import Path
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading


def main():
    openssl = shutil.which('openssl') or r'C:\Program Files\Git\usr\bin\openssl.exe'
    with tempfile.TemporaryDirectory(prefix='tailremote-peer-') as directory:
        cert = Path(directory) / 'cert.pem'
        key = Path(directory) / 'key.pem'
        subprocess.run([openssl, 'req', '-x509', '-newkey', 'rsa:2048', '-nodes',
                        '-keyout', str(key), '-out', str(cert), '-days', '1',
                        '-subj', '/CN=localhost', '-addext', 'subjectAltName=DNS:localhost',
                        '-addext', 'extendedKeyUsage=serverAuth'], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        fingerprint = hashlib.sha1(ssl.PEM_cert_to_DER_cert(cert.read_text())).hexdigest()
        subprocess.run(['certutil', '-f', '-addstore', 'Root', str(cert)], check=True,
                       stdout=subprocess.DEVNULL)
        online = threading.Event()
        entered = threading.Event()
        release = threading.Event()
        release.set()
        count = 0

        class Peer(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                nonlocal count
                status, body = 200, '{}'
                if self.path == '/fixture/hold':
                    release.clear()
                    online.set()
                elif self.path == '/fixture/entered':
                    status = 200 if entered.wait(5) else 500
                elif self.path == '/fixture/release':
                    release.set()
                elif self.path == '/fixture/count':
                    body = str(count)
                elif self.path == '/fixture/path':
                    body = 'direct' if count == 2 else ('relay:nyc' if count >= 3 else '')
                elif self.path == '/api/device':
                    count += 1
                    if not online.is_set():
                        status = 503
                    else:
                        entered.set()
                        if not release.wait(5):
                            status = 500
                        body = json.dumps({
                            'service': 'tailremote',
                            'deviceId': '0123456789abcdef0123456789abcdef',
                            'name': 'Relay',
                            'lan': [{
                                'mac': '02:AA:BB:CC:DD:EE', 'ip': '192.0.2.20',
                                'broadcast': '192.0.2.255', 'subnet': '192.0.2.0/24'}]})
                else:
                    status = 404
                self.send_response(status)
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body.encode())

            def do_POST(self):
                payload = json.loads(self.rfile.read(int(self.headers.get('Content-Length', '0'))))
                valid = (self.path == '/api/wake' and payload.get('mac') == '02:11:22:33:44:55'
                         and 'broadcast' not in payload)
                body = b'{"ok":true,"via":"Relay"}'
                self.send_response(200 if valid else 400)
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        server = None
        control = None
        try:
            server = http.server.ThreadingHTTPServer(('127.0.0.1', 7443), Peer)
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(cert, key)
            server.socket = context.wrap_socket(server.socket, server_side=True)
            control = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Peer)
            for instance in (server, control):
                threading.Thread(target=instance.serve_forever, daemon=True).start()
            return subprocess.run([sys.argv[1], str(control.server_port)], timeout=30).returncode
        finally:
            release.set()
            for instance in (server, control):
                if instance:
                    instance.shutdown()
                    instance.server_close()
            subprocess.run(['certutil', '-delstore', 'Root', fingerprint], check=True,
                           stdout=subprocess.DEVNULL)


if __name__ == '__main__':
    sys.exit(main())
