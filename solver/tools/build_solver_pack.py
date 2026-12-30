"""Build a versioned solver-data release from the generated mobile tables and JSON policy.
No signing step. Print release metadata for an existing GitHub-compatible update endpoint.
"""
import argparse
import base64
import contextlib
import io
import json
import re
import runpy
import struct
import sys
import zlib
from pathlib import Path
from urllib.parse import urlsplit

def compile_master(utils, core):
    # Use the same compiler as the plugin's bundled tables without touching Tables.inc.
    compiler = utils / "compile_tables.py"
    args = sys.argv
    output = io.StringIO()
    try:
        sys.argv = [str(compiler), str(core)]
        with contextlib.redirect_stdout(output):
            runpy.run_path(str(compiler), run_name="__main__")
    finally:
        sys.argv = args
    return output.getvalue()

def build(text, policy, master, revision):
    if "rules 91, layout 27." not in text:
        raise ValueError("Regenerate using the compatible MainWheel layout")
    data = "".join(re.findall(r'^"([A-Za-z0-9+/=]+)",', text, re.M))
    raw = zlib.decompress(base64.b64decode(data, validate=True))
    if len(raw) != int(re.search(r"rawSize = (\d+)", text)[1]) or len(raw) > 6*1024*1024:
        raise ValueError("Bad table size")
    cursor = 0
    for _ in range(19):
        n = struct.unpack_from("<Q", raw, cursor)[0]
        cursor += 8 + (n + 7)//8*8
    if cursor != len(raw):
        raise ValueError("Unexpected table layout")
    cfg = json.loads(policy.read_text(encoding="utf-8-sig"))
    if set(cfg) != {"strategies","aliases"} or not isinstance(cfg["strategies"],list):
        raise ValueError("Expected strategies and aliases")
    if not 0 < revision <= 2147483647 or not master or len(master.encode())>128:
        raise ValueError("Bad revision/master")
    payload = dict(format=1, rules=91, layout=27, revision=revision, master=master,
                   rawSize=len(raw), tables=data, **cfg)
    out = json.dumps(payload, ensure_ascii=False, separators=(",",":")).encode("utf-8")
    if len(out)>768*1024:
        raise ValueError("Package too large")
    return out

if __name__=="__main__":
    here=Path(__file__).resolve().parent
    p=argparse.ArgumentParser(description=__doc__)
    source=p.add_mutually_exclusive_group(required=True)
    source.add_argument("--tables",type=Path,help="Existing compiled Tables.inc")
    source.add_argument("--from-master",action="store_true",help="Compile tables from the prepared local MainWheel master")
    p.add_argument("--core",type=Path,default=here.parents[1],help="Prepared GKMSMainWheel source tree")
    p.add_argument("--policy",type=Path,default=here/"solver_policy.json")
    p.add_argument("--master",required=True)
    p.add_argument("--revision",type=int,required=True)
    p.add_argument("--out",type=Path,required=True)
    p.add_argument("--asset-url",help="HTTPS address of solver-v1.json. Also emit latest.json for static mirrors")
    args=p.parse_args()
    if args.asset_url:
        u=urlsplit(args.asset_url)
        if u.scheme!="https" or not u.hostname or u.username or not u.path.endswith("/solver-v1.json"):
            p.error("Use an HTTPS asset URL ending in /solver-v1.json")
    text=compile_master(here,args.core) if args.from_master else args.tables.read_text(encoding="utf-8")
    encoded=build(text,args.policy,args.master,args.revision)
    args.out.mkdir(parents=True,exist_ok=True)
    dest=args.out/"solver-v1.json"
    latest=args.out/"latest.json"
    if args.asset_url and latest.exists():
        p.error("Use a new output directory")
    with dest.open("xb") as f:
        f.write(encoded)
    url=args.asset_url or f"https://cf.gakumas.cn/gkms_solver_data/v{args.revision}/{dest.name}"
    release=json.dumps({"tag_name":"v"+str(args.revision),"assets":[{"name":dest.name,"size":len(encoded),
          "browser_download_url":url}]},ensure_ascii=False)
    if args.asset_url:
        with latest.open("x",encoding="utf-8") as f:
            f.write(release)
    print(release)
