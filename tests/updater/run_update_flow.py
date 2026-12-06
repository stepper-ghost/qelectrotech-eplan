#!/usr/bin/env python3
# Copyright 2006-2026 The QElectroTech Team
# This file is part of QElectroTech, GPL-2.0-or-later.
"""The program updater end to end, without GitHub: a local HTTPS server
answers like GitHub's API (latest release, its assets), tst_updateflow
runs the updater inside a real QElectroTech, and the helper replaces an
"AppImage" (a shell script) after the test program ended.

Scenarios: check (read only), other-repository (refused), skip (skip
this build), corrupt (SHA-256 wrong: nothing installed), cancel-save (a
modified project, save question cancelled: nothing installed), install
(installed, restarted with the open project, old version kept).

Usage: run_update_flow.py <tst_updateflow> <qet-updater>
Exit 77: this build has no update source (skipped).
"""
import hashlib
import http.server
import json
import os
import pathlib
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
import time

TEST = pathlib.Path(sys.argv[1]).resolve()
HELPER = pathlib.Path(sys.argv[2]).resolve()
# the repository the build updates from: whatever it asks for
REPO = None
results = {}


def check(name, ok, detail=""):
    results[name] = [bool(ok), str(detail)[:600]]


def text(path):
    return path.read_text() if path.exists() else "<missing>"


def script(text, code=0):
    return f"#!/bin/sh\necho \"{text} $@\" >> \"$QET_TEST_LOG\"\nexit {code}\n"


class Server:
    """GitHub's API for one repository, from a dict path -> bytes."""

    def __init__(self, root, cert, key):
        self.files = {}
        self.asked = []
        files = self.files
        server = self

        class H(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                path = self.path
                # the latest release of any repository: the one this
                # build was made for (QET_UPDATE_REPOSITORY)
                if path.startswith("/repos/") and path.endswith("/releases?per_page=30"):
                    server.asked.append(path[len("/repos/"):-len("/releases?per_page=30")])
                    path = "/repos/_/releases"
                body = files.get(path)
                if callable(body):
                    body = body()
                if body is None:
                    self.send_response(404)
                    self.end_headers()
                    return
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *a):
                pass

        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(cert, key)
        self.httpd.socket = ctx.wrap_socket(self.httpd.socket, server_side=True)
        self.base = f"https://127.0.0.1:{self.httpd.server_address[1]}"
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def publish(self, package, repository=None, corrupt=False):
        name = "QElectroTech-build-99999-x86_64.AppImage"
        data = package
        sha = hashlib.sha256(data).hexdigest()
        if corrupt:
            sha = hashlib.sha256(b"something else").hexdigest()
        manifest = {"format": 1, "repository": None, "build": 99999, "commit": "abc",
                    "version": "0.200.1", "notes": "",
                    "packages": {"linux-x86_64": {"file": name, "kind": "file", "sha256": sha, "size": len(data)}}}
        dl = f"{self.base}/download"
        release = {"tag_name": "build-99999", "html_url": f"{self.base}/release", "body": "* a change",
                   "assets": [{"name": "qet-update.json", "browser_download_url": f"{dl}/qet-update.json"},
                              {"name": name, "browser_download_url": f"{dl}/{name}"}]}
        self.files.clear()
        # newest first, as GitHub lists them: a nightly release (no
        # manifest) and a draft of a newer build come before the build
        nightly = {"tag_name": "nightly-qt6", "draft": False, "prerelease": False,
                   "assets": [{"name": "x.zip", "browser_download_url": f"{dl}/x.zip"}]}
        draft = dict(release, tag_name="build-100000", draft=True)
        self.files["/repos/_/releases"] = json.dumps([nightly, draft, release]).encode()

        def manifest_body():
            # for the repository asked for, or the one given
            m = dict(manifest, repository=repository or (self.asked[-1] if self.asked else "nobody/nothing"))
            return json.dumps(m).encode()
        self.files["/download/qet-update.json"] = manifest_body
        self.files[f"/download/{name}"] = data


def run(tmp, server, scenario):
    out = tmp / scenario
    out.mkdir()
    app = out / "QElectroTech.AppImage"
    app.write_text(script("old"))
    app.chmod(0o755)
    log = out / "started.log"
    log.touch()
    env = dict(os.environ, QET_UPDATE_FLOW=scenario, QET_UPDATE_FLOW_OUT=str(out),
               QET_UPDATE_FLOW_CA=str(tmp / "cert.pem"), QET_UPDATE_API=server.base,
               QET_UPDATE_TARGET=str(app), QET_NO_UPDATE_CHECK="1", QET_TEST_LOG=str(log),
               QT_QPA_PLATFORM=os.environ.get("QT_QPA_PLATFORM", "offscreen"))
    r = subprocess.run([str(TEST)], env=env, capture_output=True, text=True, timeout=300)
    return out, app, log, r


with tempfile.TemporaryDirectory() as t:
    tmp = pathlib.Path(t)
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", str(tmp / "key.pem"),
                    "-out", str(tmp / "cert.pem"), "-days", "2", "-subj", "/CN=127.0.0.1",
                    "-addext", "subjectAltName=IP:127.0.0.1"], check=True, capture_output=True)
    server = Server(tmp, str(tmp / "cert.pem"), str(tmp / "key.pem"))
    # the helper beside the program, where the updater looks for it
    helper_copy = TEST.parent / HELPER.name
    if helper_copy != HELPER:
        shutil.copy(HELPER, helper_copy)
    new_package = script("new").encode()

    for scenario in ("check", "other-repository", "skip", "corrupt", "cancel-save", "install"):
        server.publish(new_package, repository="qelectrotech/qelectrotech-source-mirror"
                       if scenario == "other-repository" else REPO, corrupt=scenario == "corrupt")
        out, app, log, r = run(tmp, server, scenario)
        if "this build has no update source" in r.stdout:
            print("SKIP: this build has no update source")
            sys.exit(77)
        check(f"{scenario}.test", r.returncode == 0, r.stdout[-1500:] + r.stderr[-500:])
        if scenario in ("corrupt", "cancel-save"):
            time.sleep(2)
            check(f"{scenario}.nothing_installed", "old" in app.read_text() and not (out / "QElectroTech.AppImage.old").exists()
                  and log.read_text() == "", log.read_text())
        if scenario == "install":
            workdir = pathlib.Path((out / "workdir.txt").read_text())
            result = workdir / "last-result.json"
            end = time.monotonic() + 60
            while time.monotonic() < end and not result.exists():
                time.sleep(0.3)
            res = json.loads(result.read_text()) if result.exists() else {}
            check("install.result_ok", res.get("ok") is True and res.get("build") == "99999", res)
            check("install.replaced", "new" in text(app), text(app))
            check("install.old_kept", "old" in text(out / "QElectroTech.AppImage.old"), "")
            check("install.restarted_with_project", log.read_text().strip() == f"new {out / 'open.qet'}", log.read_text())
            check("install.download_removed_from_target_dir", not (out / "QElectroTech.AppImage.new").exists(), "")

    if helper_copy != HELPER:
        helper_copy.unlink()

failed = [k for k, v in results.items() if not v[0]]
for k in sorted(results):
    print(("PASS " if results[k][0] else "FAIL ") + k + ("" if results[k][0] else "\n    " + results[k][1].replace("\n", "\n    ")))
print(f"\n{len(results) - len(failed)} passed, {len(failed)} failed")
sys.exit(1 if failed else 0)
