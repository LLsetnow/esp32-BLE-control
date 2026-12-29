#!/usr/bin/env python3
"""Private, write-only diagnostics ingestion. No public report listing or retrieval."""
import argparse
import datetime as dt
import json
import os
import re
import sqlite3
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

MAX_BYTES = 65536
MAX_REPORTS = 10000
KEEP_DAYS = 90
ORIGIN = os.environ.get("BLE_REPORT_ORIGIN", "https://blecontrol.akai.ink")
DB = Path(os.environ.get("BLE_REPORT_DB", "/var/lib/blecontrol/reports.sqlite3"))
UUID = re.compile(r"^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$", re.I)
HEX = re.compile(r"^[0-9a-f]+$", re.I)
PRIVATE = [
    (re.compile(r"(?<![0-9a-f])(?:[0-9a-f]{2}[:-]){5}[0-9a-f]{2}(?![0-9a-f])", re.I), "[address redacted]"),
    (re.compile(r"[0-9a-f]{32,}", re.I), "[hex redacted]"),
    (re.compile(r"\b[\w.+-]+@[\w.-]+\.[A-Za-z]{2,}\b", re.ASCII), "[email redacted]"),
    (re.compile(r"(?<!\d)(?:\d{1,3}\.){3}\d{1,3}(?!\d)"), "[IP redacted]"),
    (re.compile(r"(?<!\d)1[3-9]\d{9}(?!\d)"), "[phone redacted]"),
]
def field_text(value, maximum=64):
    if not isinstance(value, str): raise ValueError("string")
    value = re.sub(r"[\x00-\x1f\x7f]", " ", value)
    for pattern, replacement in PRIVATE: value = pattern.sub(replacement, value)
    return value[:maximum]

def fixed(*values):
    return lambda x: x if x in values and isinstance(x, str) else fail()
def fail(): raise ValueError("invalid value")
def boolean(x): return x if type(x) is bool else fail()
def integer(x): return x if type(x) is int and -10**12 <= x <= 10**12 else fail()
def nullable(fn): return lambda x: None if x is None else fn(x)
def arr(fn, maximum): return lambda x: [fn(v) for v in x] if isinstance(x, list) and len(x) <= maximum else fail()
def obj(fields):
    def validate(value):
        if not isinstance(value, dict): raise ValueError("object")
        # Unknown fields are never persisted.
        return {k: fn(value[k]) for k, fn in fields.items() if k in value}
    return validate
def uuid_text(x): return x.lower() if isinstance(x,str) and UUID.fullmatch(x) else fail()
def hex_text(x):
    # Permit only the documented 17-byte read-only brightness frame. No arbitrary hex payloads.
    if not isinstance(x,str) or not re.fullmatch(r"[0-9a-fA-F]{34}",x): return fail()
    frame=bytes.fromhex(x)
    if frame[:5]!=bytes([250,85,0,17,1]) or frame[6:13]!=bytes([1,1,1,0,0,0,0]) or frame[15:]!=bytes([13,10]): return fail()
    if int.from_bytes(frame[13:15],"big")!=sum(frame[:13])+1: return fail()
    return x.lower()
def timestamp(x):
    if not isinstance(x,str) or len(x)>40: raise ValueError("timestamp")
    dt.datetime.fromisoformat(x.replace("Z","+00:00"))
    return x

NUMBER = nullable(integer)
FLAG = nullable(boolean)
TRANSPORT = fixed("none","sidus","godox","nanlite-uart","nanlite-mesh","nanlite-mesh-full")
BRAND = fixed("amaran","sidus","godox","nanlite","unknown","conflict")
BEARER = fixed("PB-ADV","PB-GATT","BLE-UART","GATT","UART","-")
MODEL_EVIDENCE = fixed("unknown","catalog","legacy-no-direct-ble","documented-dual","documented-mesh","firmware-candidate","survey-only")
SERVICES = obj({"id":uuid_text,"status":fixed("found","unavailable","timeout"),"elapsed_ms":NUMBER,
    "characteristics":arr(obj({"uuid":uuid_text,"read":boolean,"write":boolean,"notify":boolean}),128)})
PROBE = obj({"kind":fixed("battery","uart_brightness","uart_feedback"),"status":fixed("ok","unavailable","timeout","error","skipped"),
    "elapsed_ms":NUMBER,"battery_percent":integer,"sequence":integer,"tx_dispatched":boolean,
    "tx_hex":hex_text,"brightness_percent":integer,"notification_count":integer})
STATE = obj({**{k:NUMBER for k in ("t_ms","frames","flips","reads","timeouts","vsync","psram_kb","sram_kb","min_k","max_k")},
    "transport":TRANSPORT,"model":field_text,"manual":boolean})
INFO_STATUS=fixed("ok","unavailable","timeout","skipped")
ID_BRAND=nullable(fixed("Amaran 艾蒙拉","Godox 神牛","Nanlite 南光","NANLUX 南光专业影视"))
def product_code(x): return x if isinstance(x,str) and re.fullmatch(r"[0-9A-Z]{5}",x) else fail()
def firmware_version(x): return x if isinstance(x,str) and re.fullmatch(r"[vV]?\d{1,4}(?:[._-]\d{1,6}){1,4}(?:[- ](?:beta|alpha|rc)\d{0,3})?",x,re.I) else fail()
CONTROL_TEST=obj({"status":fixed("sent","not_eligible","send_failed","restore_failed","state_changed","verified","unconfirmed","timeout"),
  "original":NUMBER,"reduced":NUMBER,"restore_sent":boolean,"restore_verified":boolean,"dim_verified":boolean,"visual":nullable(fixed("yes","no")),"slot":integer})
IDENTITY=obj({"status":fixed("device-reported","candidate","reported-unmapped","brand-only","conflict","unknown"),
    "brand":ID_BRAND,"model":nullable(field_text),"source":fixed("device-information","device-name","advertised-name","sidus-product-code","manufacturer-info","sidus-hint","conflict","none"),
    "device_information":obj({"model_status":INFO_STATUS,"manufacturer_status":INFO_STATUS,"firmware_status":INFO_STATUS,
      "model":nullable(field_text),"manufacturer":ID_BRAND,"firmware":nullable(firmware_version)}),
    "advertisement":obj({"status":fixed("unsupported","observed","timeout","error","skipped"),
      "services":arr(uuid_text,16),"sidus_product_codes":arr(product_code,16),"sidus_hint":boolean,"mesh_proxy":boolean})})
SCAN = obj({"index":integer,"brand":BRAND,"model":nullable(field_text),"bearer":BEARER,"rssi":NUMBER,"pairable":FLAG,
    "manual":FLAG,"network":nullable(fixed("same","other","-")),"restore":FLAG,
    "live_profile":nullable(obj({"min_k":integer,"max_k":integer,"kind":integer}))})
REPORT = obj({"schema":integer,"diagnostic_mode":fixed("deep"),"web_version":field_text,"source_base_commit":lambda x: x if isinstance(x,str) and re.fullmatch(r"[0-9a-f]{40}",x) else fail(),
    "created_at":timestamp,"environment":obj({k:boolean for k in ("secure","web_bluetooth","web_serial")}),
    "declared_brand":field_text,"declared_series":field_text,"declared_model":field_text,"declared_model_evidence":MODEL_EVIDENCE,
    "model_detail":field_text,"notes":lambda x:field_text(x,500),"firmware_label":field_text,
    "browser_ble":obj({"declared_at_connect":nullable(obj({"brand":field_text,"model":nullable(field_text)})),
      "selected":boolean,"connected":boolean,"ever_connected":boolean,"connect_ms":NUMBER,"services":arr(SERVICES,16),
      "protocol":fixed("uart","mesh","mesh-feasy","ambiguous","unknown"),"identity":IDENTITY,"control_test":nullable(CONTROL_TEST),"probe_results":arr(PROBE,12),"error":nullable(field_text)}),
    "firmware_serial":obj({"control_test":nullable(CONTROL_TEST),"opened":boolean,"ever_opened":boolean,"mesh":nullable(obj({k:NUMBER for k in ("bt","cfg","prov","local","scan","tx","tx_err","rx","paired","online")})),
      "state":nullable(STATE),"scan_count":NUMBER,"events":arr(obj({"command":fixed("STATE","MESH STATUS","MESH SCAN ON","MESH SCAN LIST","MESH SCAN OFF","MESH TEST LIST"),
        "status":fixed("sent","ok","error","timeout"),"at_ms":NUMBER}),30),"scan_devices":arr(SCAN,128)}),
    })
def validate(payload):
    if not isinstance(payload,dict) or payload.get("consent") is not True: raise ValueError("consent")
    report = REPORT(payload.get("report"))
    if report.get("schema") != 3 or report.get("diagnostic_mode") != "deep": raise ValueError("schema")
    if not all(k in report for k in ("created_at","web_version","browser_ble","firmware_serial","environment")): raise ValueError("required")
    b=report["browser_ble"];f=report["firmware_serial"]
    # Only accept a diagnostic attempt or an explicit problem description, not empty submissions.
    if not (b.get("selected") or b.get("error") or f.get("ever_opened") or report.get("notes")): raise ValueError("empty")
    return report

def connect_db():
    DB.parent.mkdir(parents=True,exist_ok=True)
    con=sqlite3.connect(DB,timeout=5)
    con.execute("PRAGMA busy_timeout=5000")
    con.execute("CREATE TABLE IF NOT EXISTS reports(id TEXT PRIMARY KEY, received_at TEXT NOT NULL, report TEXT NOT NULL)")
    os.chmod(DB,0o600)
    return con
def purge(con):
    cutoff=(dt.datetime.now(dt.timezone.utc)-dt.timedelta(days=KEEP_DAYS)).isoformat()
    con.execute("DELETE FROM reports WHERE received_at < ?",(cutoff,))
def store(report):
    now=dt.datetime.now(dt.timezone.utc).isoformat()
    rid=str(uuid.uuid4())
    with connect_db() as con:
        con.execute("BEGIN IMMEDIATE")
        purge(con)
        if con.execute("SELECT count(*) FROM reports").fetchone()[0]>=MAX_REPORTS: raise OverflowError
        con.execute("INSERT INTO reports VALUES(?,?,?)",(rid,now,json.dumps(report,ensure_ascii=False,separators=(",",":"))))
    return rid

class Handler(BaseHTTPRequestHandler):
    server_version="BLEReports"
    sys_version=""
    def log_message(self,*args): pass  # No IP, headers, body or identifiers in application logs.
    def reply(self, code, payload):
        data=json.dumps(payload,separators=(",",":")).encode()
        self.send_response(code)
        self.send_header("Content-Type","application/json; charset=utf-8")
        self.send_header("Cache-Control","no-store")
        self.send_header("X-Content-Type-Options","nosniff")
        self.send_header("Content-Length",str(len(data)))
        self.end_headers()
        self.wfile.write(data)
    def do_GET(self):
        if self.path=="/api/health": return self.reply(200,{"ok":True})
        self.reply(404,{"ok":False})
    def do_POST(self):
        if self.path!="/api/reports": return self.reply(404,{"ok":False})
        if self.headers.get("Origin")!=ORIGIN: return self.reply(403,{"ok":False})
        if self.headers.get_content_type()!="application/json" or self.headers.get("Transfer-Encoding"): return self.reply(415,{"ok":False})
        try: length=int(self.headers.get("Content-Length","0"))
        except ValueError: return self.reply(400,{"ok":False})
        if length <= 0: return self.reply(400,{"ok":False})
        if length > MAX_BYTES: return self.reply(413,{"ok":False})
        try:
            self.connection.settimeout(10)
            raw=self.rfile.read(length)
            if len(raw)!=length: raise ValueError("length")
            report=validate(json.loads(raw))
            rid=store(report)
        except (ValueError,TypeError,UnicodeError,RecursionError,TimeoutError): return self.reply(400,{"ok":False})
        except OverflowError: return self.reply(503,{"ok":False})
        except sqlite3.Error: return self.reply(503,{"ok":False})
        self.reply(201,{"ok":True,"id":rid})

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("action",choices=["serve","list","export","purge"])
    parser.add_argument("id",nargs="?")
    parser.add_argument("--port",type=int,default=18792)
    args=parser.parse_args()
    os.umask(0o077)
    with connect_db() as con:
        purge(con)
        if args.action=="list":
            for rid,received,body in con.execute("SELECT * FROM reports ORDER BY received_at DESC LIMIT 100"):
                r=json.loads(body); print(rid,received,repr(r.get("declared_brand","")),repr(r.get("declared_model","")))
            return
        if args.action=="export":
            rows=con.execute("SELECT id,received_at,report FROM reports WHERE id=?",(args.id,)) if args.id else con.execute("SELECT id,received_at,report FROM reports ORDER BY received_at")
            print(json.dumps([{"id":i,"received_at":t,"report":json.loads(b)} for i,t,b in rows],ensure_ascii=False,indent=2))
            return
        if args.action=="purge": return
    ThreadingHTTPServer(("127.0.0.1",args.port),Handler).serve_forever()
if __name__=="__main__": main()
