# A registry over HTTPS for tests/project.ps1's section https: the files of a directory served as kpp.net's Apache
# serves its store (GET and HEAD, no listings; /moved/ answers a redirect, which kpp does not follow), and a stand-in
# for registry.cgi's publish that keeps what kpp publish sends and answers what the test asks. Each request is a line
# of the log.
#
# usage: python -I registry_https.py ROOT CERT KEY LOG ANSWER PORT
#   ROOT is the directory served; CERT and KEY the server's certificate and key (PEM); LOG gets "METHOD PATH STATUS"
#   for each request; ANSWER is a file whose first line is the status a publish gets, the rest its body; PORT a file
#   the port it listens on is written to once it listens. A publish's parts are written to ROOT/posted/N/NAME, N
#   counting from 1.
import http.server
import os
import re
import ssl
import sys
import threading

root, cert, key, log, answer, port = sys.argv[1:7]
lock = threading.Lock()
posts = 0


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *args):
        pass

    def reply(self, status, body, headers=()):
        self.send_response(status)
        for name, value in headers:
            self.send_header(name, value)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        if self.command != 'HEAD':
            self.wfile.write(body)
        with lock, open(log, 'a', encoding='utf-8') as f:
            f.write(f'{self.command} {self.path} {status}\n')

    def do_GET(self):
        path = self.path.split('?')[0]
        if path.startswith('/moved/'):
            return self.reply(301, b'moved\n', [('Location', '/registry/' + path[len('/moved/'):])])
        parts = [p for p in path.split('/') if p]
        file = os.path.join(root, *parts) if parts and '..' not in parts else ''
        if not file or not os.path.isfile(file):
            return self.reply(404, b'not found\n', [('Content-Type', 'text/plain')])
        with open(file, 'rb') as f:
            self.reply(200, f.read())

    do_HEAD = do_GET

    def do_POST(self):
        global posts
        body = self.rfile.read(int(self.headers.get('Content-Length', '0')))
        boundary = re.search(r'boundary=("?)([^";]+)\1', self.headers.get('Content-Type', ''))
        if not self.path.endswith('/publish') or not boundary:
            return self.reply(404, b'error: no such thing\n')
        with lock:
            posts += 1
            directory = os.path.join(root, 'posted', str(posts))
        os.makedirs(directory)
        # Each part: CRLF, its headers, an empty line, its bytes, CRLF, then the next boundary.
        for chunk in body.split(b'--' + boundary.group(2).encode())[1:]:
            if chunk.startswith(b'--'):
                break
            head, _, data = chunk[2:].partition(b'\r\n\r\n')
            name = re.search(rb'name="([^"]*)"', head).group(1).decode()
            with open(os.path.join(directory, name), 'wb') as f:
                f.write(data[:-2])
        with open(answer, 'rb') as f:
            status, _, text = f.read().partition(b'\n')
        self.reply(int(status), text, [('Content-Type', 'text/plain; charset=utf-8')])


server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
context.load_cert_chain(cert, key)
server.socket = context.wrap_socket(server.socket, server_side=True)
with open(port + '.partial', 'w', encoding='utf-8') as f:
    f.write(str(server.server_address[1]))
os.replace(port + '.partial', port)
server.serve_forever()
