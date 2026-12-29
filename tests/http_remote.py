"""A git server on this machine only, that wants a name and a password. For the tests."""
import base64, http.server, os, subprocess, threading
def serve(folder, login):
    want = "Basic " + base64.b64encode(login.encode()).decode()
    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_GET(self):
            if self.headers.get("Authorization") != want:
                self.send_response(401); self.send_header("WWW-Authenticate", 'Basic realm="x"'); self.send_header("Content-Length", "0"); self.end_headers(); return
            path, _, query = self.path.partition("?")
            env = dict(os.environ, GIT_PROJECT_ROOT=folder, GIT_HTTP_EXPORT_ALL="1", PATH_INFO=path, QUERY_STRING=query, REQUEST_METHOD=self.command, REMOTE_USER="u",
                       CONTENT_TYPE=self.headers.get("Content-Type", ""), HTTP_CONTENT_ENCODING=self.headers.get("Content-Encoding", ""))
            n = int(self.headers.get("Content-Length") or 0)
            head, _, body = subprocess.run(["git", "http-backend"], env=env, input=self.rfile.read(n), stdout=subprocess.PIPE).stdout.partition(b"\r\n\r\n")
            lines = dict(l.split(": ", 1) for l in head.decode().split("\r\n"))
            self.send_response(int(lines.pop("Status", "200").split()[0]))
            for k, v in lines.items(): self.send_header(k, v)
            self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
        do_POST = do_GET
    s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H); threading.Thread(target=s.serve_forever, daemon=True).start()
    return s.server_address[1]
