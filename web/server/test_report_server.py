import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
import report_server as server

def payload():
    return {"consent":True,"report":{"schema":3,"diagnostic_mode":"deep","web_version":"0.4.0","created_at":"2026-12-28T12:00:00Z","environment":{"secure":True},
    "browser_ble":{"selected":True,"name":"PRIVATE_NAME","probe_results":[{"kind":"uart_brightness","status":"ok","tx_hex":"fa550011010601010100000000016b0d0a","raw":"KEY"}]},
    "firmware_serial":{"scan_devices":[{"index":0,"model":"PavoTube II 6C","bearer":"BLE-UART","mac":"AA:BB:CC:DD:EE:FF"}]},"notes":"foo@example.com, 13800000000, AA:BB:CC:DD:EE:FF","raw":"SECRET"}}

class IngestionTests(unittest.TestCase):
    def test_consent_required(self):
        with self.assertRaises(ValueError):server.validate({"consent":False,"report":payload()["report"]})
    def test_no_private_fields(self):
        out=json.dumps(server.validate(payload()))
        for secret in ("PRIVATE_NAME","KEY","foo@example.com","13800000000","AA:BB:CC:DD:EE:FF","SECRET"): self.assertNotIn(secret,out)
        self.assertIn("BLE-UART",out)
    def test_chinese_text_does_not_hide_addresses(self):
        p = payload()
        p["report"]["notes"] = "邮箱user@example.com电话13800000000地址192.168.1.1蓝牙AA:BB:CC:DD:EE:FF密钥" + "a" * 32
        self.assertEqual(server.validate(p)["notes"],
                         "邮箱[email redacted]电话[phone redacted]地址[IP redacted]蓝牙[address redacted]密钥[hex redacted]")

    def test_arbitrary_hex_rejected(self):
        p=payload();p["report"]["browser_ble"]["probe_results"][0]["tx_hex"]="a"*32
        with self.assertRaises(ValueError): server.validate(p)
    def test_schema_and_empty_rejected(self):
        p=payload();p["report"]["schema"]=99
        with self.assertRaises(ValueError):server.validate(p)
        p=payload();p["report"]["browser_ble"]["selected"]=False;p["report"]["notes"]=""
        with self.assertRaises(ValueError):server.validate(p)
    def test_identity_fields_whitelisted(self):
        p=payload();p["report"]["browser_ble"]["identity"]={"status":"candidate","brand":"Amaran 艾蒙拉","model":"Ace 25c","source":"sidus-product-code","device_information":{"model_status":"unavailable","firmware":"v1.2.3","raw_model":"private"},"advertisement":{"status":"observed","sidus_product_codes":["400U5"],"sidus_hint":True,"mesh_proxy":False,"raw_uuid":"PRIVATE_UUID","address":"PRIVATE_MAC"}}
        result=server.validate(p)["browser_ble"]["identity"]
        self.assertEqual(result["advertisement"]["sidus_product_codes"],["400U5"])
        self.assertNotIn("raw_uuid",result["advertisement"])
        self.assertNotIn("raw_model",result["device_information"])
        p["report"]["browser_ble"]["identity"]["device_information"]["firmware"]="PRIVATE_SERIAL"
        with self.assertRaises(ValueError):server.validate(p)
    def test_control_result_only_not_raw_commands(self):
        p=payload();p["report"]["browser_ble"]["control_test"]={"status":"verified","original":50,"reduced":25,"restore_sent":True,"restore_verified":True,"dim_verified":True,"visual":"yes","raw_write":"secret"}
        r=server.validate(p)["browser_ble"]["control_test"]
        self.assertTrue(r["restore_verified"]);self.assertNotIn("raw_write",r)
    def test_storage_private_and_cap(self):
        with tempfile.TemporaryDirectory() as d,patch.object(server,"DB",Path(d)/"reports.sqlite3"),patch.object(server,"MAX_REPORTS",1):
            rid=server.store(server.validate(payload()))
            self.assertEqual(len(rid),36)
            with server.connect_db() as con:self.assertEqual(con.execute("SELECT count(*) FROM reports").fetchone()[0],1)
            self.assertEqual(os.stat(server.DB).st_mode&0o777,0o600)
            with self.assertRaises(OverflowError):server.store(server.validate(payload()))
if __name__=="__main__":unittest.main()
