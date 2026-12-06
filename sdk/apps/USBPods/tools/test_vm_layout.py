"""Check the generated downloader INIs, not just a source macro.

Run after a USBPods make. VM must not start at the growing firmware end.
"""
from pathlib import Path
import re

sdk=Path(__file__).resolve().parents[3]
for name in ("isd_config.ini","isd_config_loader.ini"):
    text=(sdk/"cpu/wl83/tools"/name).read_text(encoding="utf-8")
    values=dict(re.findall(r"^\s*(VM_ADR|VM_LEN|VM_OPT)\s*=\s*([^;]+);",text,re.M))
    start=int(values["VM_ADR"],0)
    length=int(values["VM_LEN"],0)
    assert start==0x700000 and length==0xfd000 and start+length==0x7fd000, values
    assert values["VM_OPT"].strip()=="1", "VM must be preserved on download"
print("PASS: generated app/loader INIs pin VM 0x700000..0x7fd000 and preserve it")
