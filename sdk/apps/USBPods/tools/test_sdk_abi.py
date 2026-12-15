"""Audit the actual pi32v2 libraries used by USBPods, before replacing an SDK."""
from pathlib import Path
import hashlib
import os
import re
import subprocess
import tempfile

sdk = Path(__file__).resolve().parents[3]
tools = Path(os.environ.get("JL_PI32_BIN", "C:/JL/pi32/bin"))
btstack = sdk / "cpu/wl83/liba/btstack.a"
expected = "25a9e36f12d9bf624649d12a74e59104e3eddf943692a950fc943c33b3343e44"
actual = hashlib.sha256(btstack.read_bytes()).hexdigest()
assert actual == expected, "btstack.a changed: re-audit Source registration, media headers and internal ABI"
symbols = subprocess.check_output([str(tools / "llvm-nm.exe"), "--defined-only", str(btstack)], text=True)
for symbol in ("a2dp_send_cmd", "a2dp_sbc_encoder_get_param", "user_stack_configs",
               "bt_source_a2dp_send_media_packet", "l2cap_search_channel_exist_via_psm",
               "bt_read_remote_name_handle_register"):
    assert re.search(r"\b" + symbol + r"$", symbols, re.M), symbol + " missing"
assert not re.search(r"\bbt_emitter_cmd_prepare_for_addr$", symbols, re.M)

def function(ir, name):
    start = re.search(r"^define[^\n]*@" + name + r"\(", ir, re.M)
    assert start, name
    return ir[start.start():ir.index("\n}", start.start()) + 2]

with tempfile.TemporaryDirectory(prefix="usbpods-abi-") as directory:
    directory = Path(directory)
    ir = {}
    for name in ("a2dp.c.o", "a2dp_source.c.o", "user_interface.c.o"):
        obj = directory / name
        obj.write_bytes(subprocess.check_output([str(tools / "llvm-ar.exe"), "p", str(btstack), name]))
        output = directory / (name + ".ll")
        subprocess.run([str(tools / "opt.exe"), "-S", str(obj), "-o", str(output)], check=True)
        ir[name] = output.read_text()
    assert re.search(r'name: "support_profile"[^\n]*size: 16, offset: 80', ir["user_interface.c.o"])
    create = function(ir["a2dp.c.o"], "__create_a2dp_conn")
    source = create[create.index("@a2dp_source_media_codec_begin"):create.index("@a2dp_sink_media_codec_begin")]
    assert "@a2dp_sep_ind_sbc" in source
    assert not any("@a2dp_sep_ind_" + name in source for name in ("aac", "ldac", "lhdc", "lhdc_v5"))
    assert re.search(r"icmp eq i32 %\d+, 0", source), "Source codec registration filter changed"
    init = function(ir["a2dp_source.c.o"], "__source_codec_init")
    assert "@a2dp_sbc_encoder_init" in init and "%struct.sbc_param_str" in init
    media = function(ir["a2dp_source.c.o"], "bt_source_a2dp_send_media_packet")
    assert "@sbc_packet_head_buf" in media and "@l2cap_send_a2dp_source_internal" in media
    assert "getelementptr" in function(ir["a2dp_source.c.o"], "a2dp_sbc_encoder_get_param")
    controller = sdk / "cpu/wl83/liba/btctrler.a"
    lmp = directory / "lmp.c.o"
    lmp.write_bytes(subprocess.check_output([str(tools / "llvm-ar.exe"), "p", str(controller), lmp.name]))
    output = directory / "lmp.ll"
    subprocess.run([str(tools / "opt.exe"), "-S", str(lmp), "-o", str(output)], check=True)
    power = function(output.read_text(), "lmp_set_fix_power")
    assert re.search(r"define void @lmp_set_fix_power\(i8\*[^,]*, i8 zeroext\)", power)
    assert "@lmp_conn_for_address(i8* %0)" in power
    assert re.search(r"@bredr_pwr_set\(i8\* %\d+, i8 signext 0, i8 signext %1\)", power)
    print("PASS: WL83 addressed absolute transmit power update")
print("PASS: pinned btstack hash/exports, absent emitter-by-address API, support_profile "
      "offset 10, SBC-only Source SEP filter, sbc_t hook and native media wrapper")
