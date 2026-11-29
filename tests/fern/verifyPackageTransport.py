"""Verify the shipped package transport over loopback HTTPS."""

import argparse
import http.server
import os
from pathlib import Path
import ssl
import subprocess
import tempfile
import threading
import zipfile
from urllib.parse import urlsplit


def command(args, cwd, **kwargs):
    result = subprocess.run(args, cwd=cwd, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, timeout=20, **kwargs)
    if result.returncode:
        raise AssertionError(result)
    return result.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("transport", type=Path)
    parser.add_argument("git")
    parser.add_argument("openssl")
    parser.add_argument("--fern", type=Path)
    parser.add_argument("--compiler", type=Path)
    parser.add_argument("--registry", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="joyeer-package-tls-") as directory:
        root = Path(directory)
        git_env = {name: value for name, value in os.environ.items()
                   if not name.startswith("GIT_")}
        git_env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull)
        repository = root / "repo"
        repository.mkdir()
        git_exec_path = Path(command([args.git, "--exec-path"], root, env=git_env).decode().strip())
        command([args.git, "init", "--template="], repository, env=git_env)
        git_files = {
            "hello": b"hello world\n",
            "project.toml": (b'schema-version = 1\n[module]\nname = "remote.git"\n'
                             b'kind = "source"\nsources = ["main.joyeer"]\ndependencies = []\n'),
            "main.joyeer": b"public func answer(): Int { return 62 }\n",
        }
        for name, content in git_files.items():
            (repository / name).write_bytes(content)
        command([args.git, "-c", "core.autocrlf=false", "add", "--", *git_files], repository, env=git_env)
        command([args.git, "-c", "user.email=fixture@example.invalid", "-c", "user.name=fixture",
                 "-c", "commit.gpgSign=false", "commit", "-m", "fixture"], repository, env=git_env)
        commit = command([args.git, "rev-parse", "HEAD"], repository, env=git_env).decode().strip()
        command([args.git, "clone", "--bare", str(repository), str(root / "repo.git")], root, env=git_env)

        cert = root / "cert.pem"
        key = root / "key.pem"
        command([args.openssl, "req", "-new", "-x509", "-nodes", "-newkey", "rsa:2048",
                 "-days", "1", "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost",
                 "-keyout", str(key), "-out", str(cert)], root)
        requests = []
        fixture_zip = root / "registry.zip"
        with zipfile.ZipFile(fixture_zip, "w", compression=zipfile.ZIP_DEFLATED) as writer:
            writer.writestr("project.toml", 'schema-version = 1\n[module]\nname = "remote.lib"\n'
                           'kind = "source"\nsources = ["main.joyeer"]\ndependencies = []\n')
            writer.writestr("main.joyeer", "public func answer(): Int { return 73 }\n")
        archive = fixture_zip.read_bytes()

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_POST(self):
                self.respond(self.rfile.read(int(self.headers["Content-Length"])))

            def do_GET(self):
                self.respond(b"")

            def respond(self, request_body):
                requests.append(self.path)
                parsed = urlsplit(self.path)
                path = parsed.path
                if path == "/v1/packages/redirect/1.2.3.zip":
                    self.send_response(302)
                    self.send_header("Location", "/v1/packages/fixture/1.2.3.zip")
                    self.end_headers()
                    return
                if path.startswith("/repo.git/"):
                    cgi = str(git_exec_path / ("git-http-backend.exe" if os.name == "nt" else "git-http-backend"))
                    env = dict(git_env, GIT_PROJECT_ROOT=str(root), GIT_HTTP_EXPORT_ALL="1",
                               PATH_INFO=path, REQUEST_METHOD=self.command, QUERY_STRING=parsed.query,
                               CONTENT_TYPE=self.headers.get("Content-Type", ""),
                               CONTENT_LENGTH=str(len(request_body)))
                    if "Git-Protocol" in self.headers:
                        env["HTTP_GIT_PROTOCOL"] = self.headers["Git-Protocol"]
                    response = command([cgi], root, env=env, input=request_body)
                    headers, data = response.split(b"\r\n\r\n", 1)
                    self.send_response(200)
                    for header in headers.splitlines():
                        name, _, value = header.partition(b": ")
                        self.send_header(name.decode(), value.decode())
                    self.send_header("Content-Length", str(len(data)))
                    self.end_headers()
                    self.wfile.write(data)
                    return
                elif path == "/v1/packages/fixture/1.2.3.zip":
                    data = archive
                    mime = "application/zip"
                else:
                    self.send_error(404)
                    return
                self.send_response(200)
                self.send_header("Content-Type", mime)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def log_message(self, *args):
                pass

        with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(cert, key)
            server.socket = context.wrap_socket(server.socket, server_side=True)
            serving = threading.Thread(target=server.serve_forever)
            serving.start()
            try:
                origin = f"https://localhost:{server.server_port}"
                env = dict(os.environ, FERN_PACKAGE_CA_BUNDLE=str(cert))
                if os.name == "nt":
                    env["FERN_PACKAGE_GIT"] = args.git
                    env.pop("FERN_PACKAGE_CURL", None)

                def invoke(kind, source, first, second, base, expected):
                    parent = root / base
                    parent.mkdir()
                    output = parent / "payload"
                    result = subprocess.run([args.transport, "fern-package-v1", kind, source, first, second, output],
                                            env=env, cwd=root, capture_output=True, timeout=30)
                    if result.returncode != expected:
                        raise AssertionError(result)
                    if expected != 0:
                        assert not output.exists()
                        return b""
                    return output.read_bytes()

                assert invoke("registry", origin, "fixture", "1.2.3", "zip", 0) == archive
                before = len(requests)
                invoke("registry", origin, "redirect", "1.2.3", "redirect", 1)
                assert requests[before:] == ["/v1/packages/redirect/1.2.3.zip"]
                payload = invoke("git", origin + "/repo.git", commit, ".", "git", 0)
                def framed(value):
                    return len(value).to_bytes(8, "little") + value
                entries = b"".join(framed(name.encode("ascii")) + framed(git_files[name])
                                   for name in sorted(git_files))
                assert payload == b"fern-git-tree-v1\0" + len(git_files).to_bytes(8, "little") + entries
                if args.fern:
                    env.pop("FERN_PACKAGE_TRANSPORT", None)
                    cases = [("git", f"{origin}/repo.git|{commit}|.", "remote.git", b"62\n")]
                    if args.registry:
                        cases.append(("registry", f"{origin}|fixture|1.2.3", "remote.lib", b"73\n"))
                    for kind, source, module, expected in cases:
                        workspace = root / f"{kind} workspace with spaces"
                        workspace.mkdir()
                        (workspace / "project.toml").write_text(
                            'schema-version = 1\n[module]\nname = "test.app"\nkind = "bin"\noutput = "app"\n'
                            'sources = ["main.joyeer"]\ndependencies = []\n'
                            f'{kind}-dependencies = ["{source}"]\n', encoding="ascii")
                        (workspace / "main.joyeer").write_text(
                            f"import {module}\nfunc main() {{ print(value: {module}.answer()) }}\n", encoding="ascii")
                        command([args.fern, "lock", "--compiler", args.compiler], workspace, env=env)
                        calls = len(requests)
                        out = command([args.fern, "run", "--release", "--offline", "--compiler", args.compiler],
                                      workspace, env=env)
                        assert out.replace(b"\r\n", b"\n") == expected and len(requests) == calls
            finally:
                server.shutdown()
                serving.join()


if __name__ == "__main__":
    main()
