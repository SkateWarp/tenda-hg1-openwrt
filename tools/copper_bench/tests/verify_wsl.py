"""Build the WSL bridge against the archived inputs and exercise its launch with inert file descriptors."""
import hashlib
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile
from unittest import mock

INPUTS = {"relay.c": "603971c07d2fe57aa9f79911619f124746665c0f54bd1c5b10f02061c38dc7e9",
          "host_link.py": "5bd6cdbf064fb6af5d6c7db5bfa35f92d844bd29ed54714ca127e7b94b004ae4"}

# GNU ld redirects the launcher's socket entry points to eventfd before program startup.
STUBS = """
#include <errno.h>
#include <stdlib.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <net/if.h>
int __wrap_socket(int d,int t,int p){return eventfd(0,EFD_CLOEXEC);}
unsigned __wrap_if_nametoindex(const char *n){return 1;}
int __wrap_setsockopt(int f,int l,int n,const void *p,socklen_t z){return 0;}
int __wrap_getsockopt(int f,int l,int n,void *p,socklen_t *z){return -1;}
int __wrap_bind(int f,const struct sockaddr *a,socklen_t z){
    if(getenv("FAIL_PORT")){errno=ENODEV;return -1;} return 0;
}
"""


def check_link_report(root):
    guid = "00000001-0000-0000-0000-000000000001"
    second = "00000002-0000-0000-0000-000000000002"
    def nic(value, name):
        return dict(InterfaceGuid=value, Name=name, Status="Up", FullDuplex=True,
                    TransmitLinkSpeed=10**9, ReceiveLinkSpeed=10**9)
    first, other = nic(guid, "first"), nic(second, "selected")
    for adapters, key, expected in (([first, other], second, "selected"), (first, guid, "first")):
        response = subprocess.CompletedProcess([], 0, json.dumps(adapters).encode(), b"")
        with mock.patch.object(subprocess, "run", return_value=response), mock.patch.dict(os.environ, HG1_BENCH_NIC=key):
            runpy.run_path(str(root/"src/host_link.py"), run_name="__main__")
        data = json.loads((root/"logs/physical-link.json").read_text())
        assert data["Name"] == expected and "InterfaceGuid" not in data


def main():
    source = Path(sys.argv[1]).resolve()
    patch = Path(__file__).resolve().parents[1]/"legacy-speedlink-relay.patch"
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        (root/"src").mkdir()
        (root/"logs").mkdir()
        for name, expected in INPUTS.items():
            assert hashlib.sha256((source/name).read_bytes()).hexdigest() == expected
            shutil.copy(source/name,root/"src"/name)
        shutil.copy(patch.with_name("host_link.py"),root/"src/host_link.py")
        subprocess.run(["git","apply",str(patch)],cwd=root,check=True)
        subprocess.run(["cc","-O2","-pthread","src/relay.c","-o","relay"],cwd=root,check=True)
        # Only a socket-free, statically wrapped fixture is ever invoked with valid arguments.
        (root/"stubs.c").write_text(STUBS)
        wrapped = ["socket","if_nametoindex","setsockopt","getsockopt","bind"]
        subprocess.run(["cc","-O2","-pthread","src/relay.c","stubs.c","-o","fixture"]+
                       ["-Wl,--wrap="+name for name in wrapped],cwd=root,check=True)
        child = root/"stand-in windows child"
        child.write_text("#!/usr/bin/env python3\nimport json,sys\nopen('argv.json','w').write(json.dumps(sys.argv[1:]))\n")
        child.chmod(0o755)
        key = "00000001-0000-0000-0000-000000000001"
        ready = r"C:\Lab job\session 1.ready"
        args = [root/"fixture",child,key,ready]
        subprocess.run(args,cwd=root,check=True,timeout=5,capture_output=True)
        assert json.loads((root/"argv.json").read_text()) == ["--relay","--nic",key,"--ready",ready]
        (root/"argv.json").unlink()
        result = subprocess.run(args,cwd=root,env={**os.environ,"FAIL_PORT":"1"},timeout=5,capture_output=True)
        assert result.returncode == 2 and not (root/"argv.json").exists()
        check_link_report(root)
    print("Verified WSL argument forwarding, socket setup failure and two physical-link metadata shapes")


if __name__ == "__main__":
    main()
